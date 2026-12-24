/*
 * iosfile: iOS's volume as a file of Android's (2026-12-24). Runs on the phone, in Android, as root.
 *
 *   iosfile look [DIR]             says what userdata is and how much room it has; changes nothing
 *   iosfile test [DIR]             makes a 256 MiB file, finds its place on the card, proves it, deletes it
 *   iosfile make FILE MIB          makes the file: preallocated and pinned, so that f2fs never moves it
 *   iosfile prove FILE             proves that the runs are where the file is (see below)
 *   iosfile fill FILE IMAGE        IMAGE (or - for stdin) into the file, straight on the card, read back; then the last block
 *   iosfile map FILE OUT           the list of runs for the kernel (bsd/dev/sweet_ufs.c, struct sweet_map)
 *   iosfile check FILE MAP         is MAP still the file's? (before every start)
 *
 * Android's userdata is f2fs over dm-default-key: what goes through the file is encrypted on its way to the card. iOS's kernel knows nothing
 * of that and reads the card, so the image has to be written to the card itself, at the file's own blocks and nowhere else. Two things say
 * where that is: FIEMAP (offsets in the device f2fs sits on) and that device's place in the partition (0, all of it). "prove" does not take
 * them on trust: it writes through the file, as any program may, and looks with plain reads whether the card changed at the very blocks the
 * runs name, all of them and each time, and did not change in between. "fill" does that first and writes only then.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fiemap.h>
#include <linux/fs.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BLOCK 4096u
#define PIECE (1u << 20)
#define RUNS_MAX 4096u /* SWEET_MAP_MAX */
#define F2FS_MAGIC 0xf2f52010u
#define F2FS_SET_PIN _IOW(0xf5, 13, uint32_t)
#define F2FS_GET_PIN _IOR(0xf5, 14, uint32_t)

struct run {
	uint32_t phys, len;
};
struct map {
	char magic[8];
	uint32_t version, count;
	uint64_t part_first, part_blocks, nblocks;
	uint32_t crc, zero;
	struct run run[RUNS_MAX];
};

static struct map map;
static size_t map_size;
static char part_path[128]; /* the partition itself, under device-mapper */
static uint8_t *piece, *again;

static void die(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	fputs("iosfile: ", stderr);
	vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
	exit(1);
}

static uint32_t crc32(uint32_t crc, const void *data, size_t size) {
	const uint8_t *b = data;
	crc = ~crc;
	while (size--) {
		crc ^= *b++;
		for (int i = 0; i < 8; i++) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
	}
	return ~crc;
}

static uint64_t number_in(const char *path) {
	FILE *f = fopen(path, "r");
	unsigned long long v = 0;
	if (!f || fscanf(f, "%llu", &v) != 1) die("%s: cannot be read", path);
	fclose(f);
	return v;
}

/* The name in /sys/block/NAME/slaves, "" without exactly one. */
static void only_slave(const char *name, char *out, size_t size) {
	char path[128], first[64] = "";
	snprintf(path, sizeof path, "/sys/block/%s/slaves", name);
	DIR *d = opendir(path);
	int n = 0;
	for (struct dirent *e; d && (e = readdir(d));)
		if (e->d_name[0] != '.' && n++ == 0) snprintf(first, sizeof first, "%.63s", e->d_name);
	if (d) closedir(d);
	snprintf(out, size, "%s", n == 1 ? first : "");
}

/* From the file system's device down to the partition: its path, where it begins and how long it is (4 KiB blocks of the card). */
static void find_partition(int fd) {
	struct stat st;
	char link[64], target[256], name[64], under[64];
	if (fstat(fd, &st)) die("fstat: %s", strerror(errno));
	snprintf(link, sizeof link, "/sys/dev/block/%u:%u", major(st.st_dev), minor(st.st_dev));
	ssize_t n = readlink(link, target, sizeof target - 1);
	if (n <= 0) die("%s: %s", link, strerror(errno));
	target[n] = 0;
	snprintf(name, sizeof name, "%.63s", strrchr(target, '/') + 1);
	uint64_t top = 0, sectors;
	char path[256];
	while (strncmp(name, "dm-", 3) == 0) {
		snprintf(path, sizeof path, "/sys/block/%s/size", name);
		sectors = number_in(path);
		if (!top) top = sectors;
		only_slave(name, under, sizeof under);
		if (!under[0]) die("%s does not sit on one device: not a layout this program knows", name);
		snprintf(name, sizeof name, "%s", under);
	}
	snprintf(path, sizeof path, "/sys/class/block/%s/size", name);
	sectors = number_in(path);
	if (top && top > sectors) die("%s is larger than %s", target, name);
	map.part_blocks = sectors / 8;
	snprintf(path, sizeof path, "/sys/class/block/%s/start", name);
	uint64_t start = access(path, R_OK) == 0 ? number_in(path) : 0;
	if (start % 8 || sectors % 8) die("%s is not aligned to 4 KiB", name);
	map.part_first = start / 8;
	snprintf(part_path, sizeof part_path, "/dev/block/%s", name);
	if (access(part_path, F_OK)) snprintf(part_path, sizeof part_path, "/dev/%s", name);
	printf("file system on %s, partition %s: first block %#llx, %llu MiB\n", strrchr(target, '/') + 1, part_path,
	       (unsigned long long)map.part_first, (unsigned long long)map.part_blocks >> 8);
}

static bool on_f2fs(int fd) {
	struct statfs s;
	if (fstatfs(fd, &s)) die("fstatfs: %s", strerror(errno));
	return (uint32_t)s.f_type == F2FS_MAGIC;
}

static void find_runs(int fd) {
	struct stat st;
	union {
		struct fiemap h;
		char room[sizeof(struct fiemap) + 128 * sizeof(struct fiemap_extent)];
	} u;
	if (fstat(fd, &st) || st.st_size % BLOCK || st.st_size < 2 * BLOCK) die("not a file this program made");
	memcpy(map.magic, "SWEETMAP", 8);
	map.version = 1;
	map.count = 0;
	map.nblocks = st.st_size / BLOCK;
	uint64_t at = 0;
	while (at < (uint64_t)st.st_size) {
		memset(&u, 0, sizeof u);
		u.h.fm_start = at;
		u.h.fm_length = st.st_size - at;
		u.h.fm_flags = FIEMAP_FLAG_SYNC;
		u.h.fm_extent_count = 128;
		if (ioctl(fd, FS_IOC_FIEMAP, &u.h)) die("FIEMAP: %s", strerror(errno));
		if (!u.h.fm_mapped_extents) break;
		for (uint32_t i = 0; i < u.h.fm_mapped_extents && at < (uint64_t)st.st_size; i++) {
			const struct fiemap_extent *e = &u.h.fm_extents[i];
			const uint32_t bad = FIEMAP_EXTENT_UNKNOWN | FIEMAP_EXTENT_DELALLOC | FIEMAP_EXTENT_NOT_ALIGNED | FIEMAP_EXTENT_DATA_INLINE |
			                     FIEMAP_EXTENT_DATA_TAIL | FIEMAP_EXTENT_SHARED;
			if (e->fe_flags & bad) die("a run with flags %#x at %llu: no place on the card", e->fe_flags, (unsigned long long)at);
			if (e->fe_logical > at || e->fe_logical + e->fe_length <= at) die("a hole at %llu", (unsigned long long)at);
			uint64_t in = at - e->fe_logical, len = e->fe_length - in, phys = e->fe_physical + in;
			if (len > (uint64_t)st.st_size - at) len = st.st_size - at;
			if (phys % BLOCK || len % BLOCK || !phys) die("a run that is not aligned at %llu", (unsigned long long)at);
			if (phys / BLOCK + len / BLOCK > map.part_blocks) die("a run outside the partition");
			struct run *last = map.count ? &map.run[map.count - 1] : NULL;
			if (last && (uint64_t)last->phys + last->len == phys / BLOCK) {
				last->len += len / BLOCK;
			} else {
				if (map.count == RUNS_MAX) die("more than %u runs", RUNS_MAX);
				map.run[map.count++] = (struct run){phys / BLOCK, len / BLOCK};
			}
			at += len;
		}
	}
	if (at != (uint64_t)st.st_size) die("the runs end at %llu of %llu", (unsigned long long)at, (unsigned long long)st.st_size);
	map_size = offsetof(struct map, run) + map.count * sizeof(struct run);
	map.crc = 0;
	map.crc = crc32(0, &map, map_size);
	printf("the file: %llu MiB in %u runs, list %08x\n", (unsigned long long)map.nblocks >> 8, map.count, map.crc);
}

/* Block of the file -> block of the partition; *row = how many follow it there. */
static uint64_t place(uint64_t block, uint64_t *row) {
	for (uint32_t i = 0; i < map.count; i++) {
		if (block < map.run[i].len) {
			*row = map.run[i].len - block;
			return map.run[i].phys + block;
		}
		block -= map.run[i].len;
	}
	die("a block past the file");
	return 0;
}

static void whole(ssize_t n, size_t want, const char *what) {
	if (n != (ssize_t)want) die("%s: %zd of %zu bytes: %s", what, n, want, n < 0 ? strerror(errno) : "short");
}

/* The file's blocks as the card has them. */
static void read_card(int card, uint64_t block, uint32_t blocks, uint8_t *to) {
	while (blocks) {
		uint64_t row, at = place(block, &row);
		uint32_t n = row < blocks ? row : blocks;
		whole(pread(card, to, n * (size_t)BLOCK, at * BLOCK), n * (size_t)BLOCK, "reading the card");
		block += n, blocks -= n, to += n * (size_t)BLOCK;
	}
}

static void noise(uint8_t *to, size_t size) {
	int r = open("/dev/urandom", O_RDONLY);
	for (size_t n = 0; n < size;) {
		ssize_t k = read(r, to + n, size - n);
		if (k <= 0) die("/dev/urandom");
		n += k;
	}
	close(r);
}

/* Only for a file that holds nothing yet: what it writes stays in it. */
static void prove(int fd, const char *path) {
	int file = open(path, O_RDWR | O_DIRECT), card = open(part_path, O_RDONLY | O_DIRECT);
	if (file < 0) die("%s: %s", path, strerror(errno));
	if (card < 0) die("%s: %s", part_path, strerror(errno));
	const uint32_t n = 64; /* blocks at each place */
	uint8_t *was, *now, *data;
	if (posix_memalign((void **)&was, BLOCK, n * BLOCK) || posix_memalign((void **)&now, BLOCK, n * BLOCK) ||
	    posix_memalign((void **)&data, BLOCK, n * BLOCK))
		die("memory");
	uint32_t places = map.count < 24 ? map.count : 24, proven = 0;
	(void)fd;
	for (uint32_t k = 0; k < places; k++) {
		/* the first and the last blocks of runs spread over the file */
		uint32_t r = places > 1 ? (uint64_t)k * (map.count - 1) / (places - 1) : 0;
		uint64_t first = 0;
		for (uint32_t i = 0; i < r; i++) first += map.run[i].len;
		uint32_t c = map.run[r].len < n ? map.run[r].len : n;
		if (k & 1) first += map.run[r].len - c;
		read_card(card, first, c, was);
		for (int turn = 0; turn < 3; turn++) {
			read_card(card, first, c, now);
			if (memcmp(was, now, c * BLOCK)) die("block %llu changed on the card by itself: NOT proven", (unsigned long long)first);
			noise(data, c * BLOCK);
			whole(pwrite(file, data, c * BLOCK, first * BLOCK), c * BLOCK, "writing the file");
			if (fsync(file)) die("fsync: %s", strerror(errno));
			read_card(card, first, c, now);
			for (uint32_t b = 0; b < c; b++)
				if (!memcmp(was + b * BLOCK, now + b * BLOCK, BLOCK))
					die("block %llu was written and its place on the card did not change: NOT proven", (unsigned long long)first + b);
			memcpy(was, now, c * BLOCK);
		}
		proven += c;
	}
	printf("proven: %u blocks at %u places, written three times through the file, each time changed on the card where the list says\n", proven, places);
	close(file);
	close(card);
}

static int open_file(const char *path) {
	int fd = open(path, O_RDWR);
	if (fd < 0) die("%s: %s", path, strerror(errno));
	uint32_t pinned = 0;
	if (on_f2fs(fd) && ioctl(fd, F2FS_GET_PIN, &pinned) < 0) die("%s is not pinned: f2fs may move it", path);
	find_partition(fd);
	find_runs(fd);
	return fd;
}

static int make(const char *path, uint64_t mib) {
	int fd = open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
	if (fd < 0) die("%s: %s", path, strerror(errno));
	struct statfs s;
	if (fstatfs(fd, &s)) die("fstatfs: %s", strerror(errno));
	uint64_t room = (uint64_t)s.f_bavail * s.f_bsize >> 20;
	if (room < mib + 8192) {
		unlink(path);
		die("%llu MiB free: too few for %llu and 8 GiB left for Android", (unsigned long long)room, (unsigned long long)mib);
	}
	if (on_f2fs(fd)) {
		uint32_t on = 1;
		if (ioctl(fd, F2FS_SET_PIN, &on)) {
			int e = errno;
			unlink(path);
			die("f2fs does not pin the file: %s", strerror(e));
		}
	} else {
		printf("not f2fs: nothing to pin\n");
	}
	time_t t = time(NULL);
	if (fallocate(fd, 0, 0, mib << 20) || fsync(fd)) {
		int e = errno;
		unlink(path);
		die("no room in a row for the file: %s", strerror(e));
	}
	printf("%s: %llu MiB made in %ld s\n", path, (unsigned long long)mib, (long)(time(NULL) - t));
	find_partition(fd);
	find_runs(fd);
	return fd;
}

static void write_card(int card, uint64_t block, uint32_t blocks) {
	uint32_t done = 0;
	while (done < blocks) {
		uint64_t row, at = place(block + done, &row);
		uint32_t n = row < blocks - done ? row : blocks - done;
		if (at + n > map.part_blocks) die("outside the partition");
		whole(pwrite(card, piece + done * (size_t)BLOCK, n * (size_t)BLOCK, at * BLOCK), n * (size_t)BLOCK, "writing the card");
		done += n;
	}
	read_card(card, block, blocks, again);
	if (memcmp(piece, again, blocks * (size_t)BLOCK)) die("block %llu reads back differently", (unsigned long long)block);
}

static void fill(const char *path, const char *image) {
	int in = strcmp(image, "-") ? open(image, O_RDONLY) : 0, card = open(part_path, O_RDWR | O_DIRECT);
	if (in < 0) die("%s: %s", image, strerror(errno));
	if (card < 0) die("%s: %s", part_path, strerror(errno));
	uint64_t block = 0, last = map.nblocks - 1;
	time_t t = time(NULL);
	(void)path;
	for (;;) {
		size_t have = 0;
		while (have < PIECE) {
			ssize_t n = read(in, piece + have, PIECE - have);
			if (n < 0) die("reading the image: %s", strerror(errno));
			if (n == 0) break;
			have += n;
		}
		if (!have) break;
		uint32_t blocks = (have + BLOCK - 1) / BLOCK;
		memset(piece + have, 0, blocks * (size_t)BLOCK - have);
		if (block + blocks > last) die("the image is larger than the file");
		write_card(card, block, blocks);
		block += blocks;
		if (block % 262144 < blocks) printf("%llu GiB, %ld s\n", (unsigned long long)block >> 18, (long)(time(NULL) - t));
	}
	memset(piece, 0, BLOCK);
	memcpy(piece, "SWEETEND", 8);
	memcpy(piece + 8, &map.crc, 4);
	write_card(card, last, 1);
	if (fsync(card)) die("fsync: %s", strerror(errno));
	printf("filled: %llu MiB written to the card and read back\n", (unsigned long long)block >> 8);
}

int main(int argc, char **argv) {
	const char *what = argc > 1 ? argv[1] : "";
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (posix_memalign((void **)&piece, BLOCK, PIECE) || posix_memalign((void **)&again, BLOCK, PIECE)) die("memory");
	if (!strcmp(what, "look") && argc <= 3) {
		const char *dir = argc > 2 ? argv[2] : "/data";
		int fd = open(dir, O_RDONLY);
		struct statfs s;
		if (fd < 0 || fstatfs(fd, &s)) die("%s: %s", dir, strerror(errno));
		printf("%s: %s, %llu MiB, %llu free\n", dir, on_f2fs(fd) ? "f2fs" : "not f2fs", (unsigned long long)s.f_blocks * s.f_bsize >> 20,
		       (unsigned long long)s.f_bavail * s.f_bsize >> 20);
		find_partition(fd);
	} else if (!strcmp(what, "test") && argc <= 3) {
		char path[256];
		snprintf(path, sizeof path, "%s/iosfile-test.%d", argc > 2 ? argv[2] : "/data/local/tmp", (int)getpid());
		pid_t child = fork(); /* so that the file goes whatever happens */
		if (child == 0) {
			prove(make(path, 256), path);
			exit(0);
		}
		int status = 1;
		if (child < 0 || waitpid(child, &status, 0) < 0) die("fork: %s", strerror(errno));
		int gone = unlink(path);
		if (status) die("test NOT passed%s", gone ? "" : "; the test file is deleted");
		printf("test passed%s\n", gone ? "" : "; the test file is deleted");
	} else if (!strcmp(what, "make") && argc == 4) {
		uint64_t mib = strtoull(argv[3], NULL, 10);
		if (mib < 64 || mib > 131072) die("a size from 64 to 131072 MiB");
		make(argv[2], mib);
	} else if (!strcmp(what, "prove") && argc == 3) {
		prove(open_file(argv[2]), argv[2]);
	} else if (!strcmp(what, "fill") && argc == 4) {
		prove(open_file(argv[2]), argv[2]);
		fill(argv[2], argv[3]);
	} else if (!strcmp(what, "map") && argc == 4) {
		open_file(argv[2]);
		int out = open(argv[3], O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (out < 0) die("%s: %s", argv[3], strerror(errno));
		whole(write(out, &map, map_size), map_size, argv[3]);
		close(out);
	} else if (!strcmp(what, "check") && argc == 4) {
		static struct map old;
		int in = open(argv[3], O_RDONLY);
		ssize_t n = in < 0 ? -1 : read(in, &old, sizeof old);
		open_file(argv[2]);
		if (n != (ssize_t)map_size || memcmp(&old, &map, map_size)) die("the list is NOT the file's any more: do not start with it");
		printf("the list is the file's\n");
	} else {
		die("look [DIR] | test [DIR] | make FILE MIB | prove FILE | fill FILE IMAGE | map FILE OUT | check FILE MAP");
	}
	return 0;
}
