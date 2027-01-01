/*
 * iosfile: iOS's volume as a file of Android's (2026-12-24). Runs on the phone, in Android, as root.
 *
 *   iosfile look [DIR]             says what userdata is and how much room it has; changes nothing
 *   iosfile test [DIR]             makes a 256 MiB file, finds its place on the card, proves it, deletes it
 *   iosfile make FILE MIB          makes the file: preallocated and pinned, so that f2fs never moves it
 *   iosfile prove FILE             proves that the runs are where the file is (see below)
 *   iosfile fill FILE IMAGE        IMAGE (or - for stdin) into the file, straight on the card, read back; then the last block
 *   iosfile fill FILE PART...      the same from the parts that tools/ios27/pack.py makes: compressed, only the volume's blocks in use
 *   iosfile check FILE             is the file still where it was when it was filled?
 *   iosfile put FILE PAYLOAD       check, then the list of runs into the payload's device tree, where the kernel looks for it, and the time
 *                                  (/sweet-ufs "map", bsd/dev/sweet_ufs.c; tools/payload-map.py makes the room). Before every start.
 *   iosfile get FILE TAR [PATH...] after a start: the kernel's log and iOS's own logs (or these files and folders) out of the volume, into a tar
 *   iosfile drop FILE PACKAGE      new files for iOS (tools/ios27/drop/mkdrop.py), which it takes at its next start
 *   iosfile poke FILE /IOS/PATH OFFSET OLD NEW... [/IOS/PATH OFFSET OLD NEW...]...   single words of files in the volume, only if all are the old ones; read back
 *   iosfile pack PACKAGE /IOS/PATH=FILE|+PACKAGE...   such a package made on the phone, of its own files (the radio's firmware) and of other packages
 *
 * Android's userdata is f2fs over dm-default-key: what goes through the file is encrypted on its way to the card. iOS's kernel knows nothing
 * of that and reads the card, so the image has to be written to the card itself, at the file's own blocks and nowhere else. Two things say
 * where that is: FIEMAP (offsets in the device f2fs sits on) and that device's place in the partition (0, all of it). "prove" does not take
 * them on trust: it writes through the file, as any program may, and looks with plain reads whether the card changed at the very blocks the
 * runs name, all of them and each time, and did not change in between. "fill" does that first and writes only then.
 *
 * Android does the same for its own "dynamic system updates": pinned files of userdata, used by their place on the card, below the
 * encryption (platform/system/core, fs_mgr/libfiemap: fiemap_writer.cpp, image_manager.cpp). The pinning, the repeated fallocate and the
 * flags refused here are those of libfiemap.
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

#include "zstddeclib.c" /* facebook/zstd v1.5.6, build/single_file_libs/create_single_file_decoder.sh (BSD) */

#define BLOCK 4096u
#define PIECE (1u << 20)
#define LOG_ROOM 2048u /* blocks at the file's end that are not the volume's: the kernel's log and the last block */
#define RUNS_MAX 4096u /* SWEET_MAP_MAX */
#define F2FS_MAGIC 0xf2f52010u
#define F2FS_SET_PIN _IOW(0xf5, 13, uint32_t)
#define F2FS_GET_PIN _IOR(0xf5, 14, uint32_t)
#ifndef FS_NOCOW_FL
#define FS_NOCOW_FL 0x00800000 /* how f2fs shows a pinned file */
#endif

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
static char fs_name[64];    /* what the file system sits on, as in /sys/block */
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
	static uint32_t table[256];
	const uint8_t *b = data;
	for (uint32_t i = 0; i < 256 && !table[255]; i++) {
		table[i] = i;
		for (int k = 0; k < 8; k++) table[i] = (table[i] >> 1) ^ (0xedb88320u & (0u - (table[i] & 1u)));
	}
	crc = ~crc;
	while (size--) crc = (crc >> 8) ^ table[(crc ^ *b++) & 255];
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
	snprintf(fs_name, sizeof fs_name, "%s", name);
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
			                     FIEMAP_EXTENT_DATA_TAIL | FIEMAP_EXTENT_SHARED | FIEMAP_EXTENT_UNWRITTEN;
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

/* f2fs lets go of a pinned file after its cleaner has met it too often (gc_pin_file_thresh, 2048 times): the limit goes up, and the count is said. */
static void still_pinned(int fd) {
	uint32_t met = 0;
	unsigned long flags = 0;
	char path[160];
	if (ioctl(fd, FS_IOC_GETFLAGS, &flags) || !(flags & FS_NOCOW_FL) || ioctl(fd, F2FS_GET_PIN, &met) < 0) die("the file is not pinned: f2fs may move it");
	snprintf(path, sizeof path, "/sys/fs/f2fs/%s/gc_pin_file_thresh", fs_name);
	int k = open(path, O_WRONLY);
	bool up = k >= 0 && write(k, "65535", 5) == 5;
	if (k >= 0) close(k);
	printf("pinned; the cleaner met it %u times, limit %s\n", met, up ? "65535" : "unchanged");
}

static int open_file(const char *path) {
	int fd = open(path, O_RDWR);
	if (fd < 0) die("%s: %s", path, strerror(errno));
	find_partition(fd);
	if (on_f2fs(fd)) still_pinned(fd);
	find_runs(fd);
	return fd;
}

static int make(const char *path, uint64_t mib, uint64_t leave) {
	int fd = open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
	if (fd < 0) die("%s: %s", path, strerror(errno));
	struct statfs s;
	if (fstatfs(fd, &s)) die("fstatfs: %s", strerror(errno));
	uint64_t room = (uint64_t)s.f_bavail * s.f_bsize >> 20;
	if (room < mib + leave) {
		unlink(path);
		die("%llu MiB free: too few for %llu and %llu left for Android", (unsigned long long)room, (unsigned long long)mib, (unsigned long long)leave);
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
	off_t had = -1;
	int e = 0;
	while (fallocate(fd, 0, 0, mib << 20)) { /* f2fs may stop half-way with EAGAIN: again, as long as it goes forward */
		struct stat st;
		e = errno;
		if (e != EAGAIN || fstat(fd, &st) || st.st_size <= had) break;
		had = st.st_size;
		e = 0;
	}
	if (e || fsync(fd)) {
		e = e ? e : errno;
		unlink(path);
		die("no room in a row for the file: %s", strerror(e));
	}
	if (!on_f2fs(fd)) { /* ext4 remembers what was never written; a pinned file of f2fs is given its blocks at once */
		memset(piece, 0, PIECE);
		for (uint64_t i = 0; i < mib; i++) whole(pwrite(fd, piece, PIECE, i * PIECE), PIECE, path);
		if (fsync(fd)) die("fsync: %s", strerror(errno));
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

/* What a part begins with, and each of its records. The image's id is the same in all its parts. */
struct part {
	char magic[8]; /* "SWEETPK1" */
	uint8_t id[16];
	uint32_t index, parts, records, reserved;
	uint64_t image_blocks, data_blocks;
};
struct record {
	uint32_t block, blocks, size, crc; /* where in the image, how many of 4096 bytes, compressed bytes that follow, crc32 of the plain ones */
};
#define RECORD_BLOCKS 2048u

static int open_part(const char *name, struct part *part) {
	int fd = open(name, O_RDONLY);
	if (fd < 0) die("%s: %s", name, strerror(errno));
	if (read(fd, part, sizeof *part) != sizeof *part || memcmp(part->magic, "SWEETPK1", 8)) return close(fd), -1;
	return fd;
}

/* Every record of the parts: checked (card < 0), or written to the card. Returns the blocks. */
static uint64_t parts(int count, char **names, int card) {
	struct part first, part;
	size_t room = ZSTD_COMPRESSBOUND(RECORD_BLOCKS * (size_t)BLOCK);
	uint8_t *in = malloc(room), *out = malloc(RECORD_BLOCKS * (size_t)BLOCK);
	uint64_t done = 0, next = 0;
	time_t t = time(NULL);
	if (!in || !out) die("memory");
	memset(&first, 0, sizeof first);
	for (int i = 0; i < count; i++) {
		int fd = open_part(names[i], &part);
		if (fd < 0) die("%s is not a part of an image", names[i]);
		if (i == 0) first = part;
		if (memcmp(part.id, first.id, 16) || part.parts != first.parts || part.image_blocks != first.image_blocks || part.data_blocks != first.data_blocks)
			die("%s is of another image than %s", names[i], names[0]);
		if (part.index != (uint32_t)i || part.parts != (uint32_t)count) die("%s is part %u of %u: give all of them, in order", names[i], part.index + 1, part.parts);
		if (part.image_blocks + LOG_ROOM > map.nblocks) die("the image is larger than the file: make it with at least %llu MiB", (unsigned long long)((part.image_blocks + LOG_ROOM + 255) >> 8));
		for (uint32_t r = 0; r < part.records; r++) {
			struct record rec;
			whole(read(fd, &rec, sizeof rec), sizeof rec, names[i]);
			if (rec.blocks == 0 || rec.blocks > RECORD_BLOCKS || rec.size > room || rec.block < next || (uint64_t)rec.block + rec.blocks > part.image_blocks)
				die("%s: record %u makes no sense", names[i], r);
			next = (uint64_t)rec.block + rec.blocks;
			for (size_t have = 0; have < rec.size;) {
				ssize_t n = read(fd, in + have, rec.size - have);
				if (n <= 0) die("%s is cut short", names[i]);
				have += n;
			}
			size_t bytes = rec.blocks * (size_t)BLOCK;
			if (ZSTD_decompress(out, bytes, in, rec.size) != bytes || crc32(0, out, bytes) != rec.crc) die("%s: record %u is damaged: copy this part again", names[i], r);
			for (uint32_t b = 0; card >= 0 && b < rec.blocks; b += PIECE / BLOCK) {
				uint32_t n = rec.blocks - b < PIECE / BLOCK ? rec.blocks - b : PIECE / BLOCK;
				memcpy(piece, out + b * (size_t)BLOCK, n * (size_t)BLOCK);
				write_card(card, (uint64_t)rec.block + b, n);
			}
			done += rec.blocks;
		}
		char more;
		if (read(fd, &more, 1) != 0) die("%s goes on after its end", names[i]);
		close(fd);
		printf("%s %s: %llu MiB, %ld s\n", names[i], card < 0 ? "is good" : "written", (unsigned long long)done >> 8, (long)(time(NULL) - t));
	}
	if (done != first.data_blocks) die("%llu blocks in the parts, not %llu", (unsigned long long)done, (unsigned long long)first.data_blocks);
	free(in);
	free(out);
	return done;
}

static uint64_t whole_image(const char *image, int card) {
	int in = strcmp(image, "-") ? open(image, O_RDONLY) : 0;
	if (in < 0) die("%s: %s", image, strerror(errno));
	uint64_t block = 0, written = 0;
	time_t t = time(NULL);
	for (;;) {
		size_t have = 0;
		off_t data = lseek(in, block * BLOCK, SEEK_DATA); /* the holes of tools/ios27/fromapple's file are blocks that the volume does not use */
		if (data < 0 && errno == ENXIO) return written;
		if (data > 0) {
			block = (uint64_t)data / PIECE * (PIECE / BLOCK);
			if (lseek(in, block * BLOCK, SEEK_SET) < 0) die("%s: %s", image, strerror(errno));
		}
		while (have < PIECE) {
			ssize_t n = read(in, piece + have, PIECE - have);
			if (n < 0) die("reading the image: %s", strerror(errno));
			if (n == 0) break;
			have += n;
		}
		if (!have) return written;
		uint32_t blocks = (have + BLOCK - 1) / BLOCK;
		memset(piece + have, 0, blocks * (size_t)BLOCK - have);
		if (block + blocks + LOG_ROOM > map.nblocks) die("the image is larger than the file");
		write_card(card, block, blocks);
		block += blocks;
		written += blocks;
		if (written % 262144 < blocks) printf("%llu GiB, %ld s\n", (unsigned long long)written >> 18, (long)(time(NULL) - t));
	}
}

static void fill(int file, const char *path, int count, char **names) {
	struct part part;
	int fd = strcmp(names[0], "-") ? open_part(names[0], &part) : -1;
	if (fd >= 0) {
		close(fd);
		parts(count, names, -1); /* all of them read and checked before the first write */
	} else if (count != 1) {
		die("%s is not a part of an image", names[0]);
	}
	prove(file, path);
	int card = open(part_path, O_RDWR | O_DIRECT);
	if (card < 0) die("%s: %s", part_path, strerror(errno));
	uint64_t blocks = fd >= 0 ? parts(count, names, card) : whole_image(names[0], card);
	memset(piece, 0, BLOCK);
	memcpy(piece, "SWEETEND", 8);
	memcpy(piece + 8, &map.crc, 4);
	write_card(card, map.nblocks - 1, 1);
	if (fsync(card)) die("fsync: %s", strerror(errno));
	printf("filled: %llu MiB written to the card and read back\n", (unsigned long long)blocks >> 8);
}

/* "fill" left the list's sum in the file's last block, on the card. */
static void check(void) {
	int card = open(part_path, O_RDONLY | O_DIRECT);
	if (card < 0) die("%s: %s", part_path, strerror(errno));
	read_card(card, map.nblocks - 1, 1, again);
	close(card);
	if (memcmp(again, "SWEETEND", 8)) die("not filled, or no longer where it was: do not start with it");
	if (memcmp(again + 8, &map.crc, 4)) die("the runs are not those it was filled with: do not start with it");
	printf("the file is where it was filled\n");
}

/* The payload's device tree (tools/mkpayload.py: its place at 0x20) has one property "map": a name of 32 bytes, a length, the data. */
static void put(const char *path) {
	int fd = open(path, O_RDWR);
	uint64_t head[6];
	if (fd < 0) die("%s: %s", path, strerror(errno));
	whole(pread(fd, head, sizeof head, 0), sizeof head, path);
	uint64_t at = head[4], size = head[5], found = 0;
	if (memcmp(head, "SWEETXNU", 8) || size < 64 || size > 16 << 20) die("%s is not a payload", path);
	uint8_t *tree = malloc(size), name[32] = "map";
	uint32_t room = 0;
	if (!tree) die("memory");
	whole(pread(fd, tree, size, at), size, path);
	for (uint64_t i = 0; i + 36 <= size; i += 4) {
		if (memcmp(tree + i, name, 32)) continue;
		if (found) die("two properties \"map\" in the payload");
		found = i + 36;
		memcpy(&room, tree + i + 32, 4);
	}
	if (!found) die("the payload has no room for the list: not one for a root in a file");
	if (room > size - found || room < map_size) die("the payload's room is %u bytes, the list %zu", room, map_size);
	memset(tree + found, 0, room);
	memcpy(tree + found, &map, map_size);
	whole(pwrite(fd, tree + found, room, at + found), room, path);

	/* iOS cannot read the phone's clock yet: "sweetepoch=0000000000" in the boot-args becomes Android's time, half a minute on */
	char args[608 + 1] = "", now[16], *epoch;
	whole(pread(fd, args, 608, 0x48), 608, path);
	if ((epoch = strstr(args, " sweetepoch=")) && strspn(epoch + 12, "0123456789") == 10) {
		snprintf(now, sizeof now, "%010lld", (long long)time(NULL) + 30);
		whole(pwrite(fd, now, 10, 0x48 + (epoch + 12 - args)), 10, path);
	}
	if (fsync(fd)) die("fsync: %s", strerror(errno));
	printf("%s: the list is in it (%zu of %u bytes)\n", path, map_size, room);
	free(tree);
	close(fd);
}

/* SHA-256 (FIPS 180-4) of what goes into a package. */
struct sha {
	uint32_t h[8];
	uint8_t block[64];
	uint64_t length;
};

static uint32_t ror(uint32_t x, int n) {
	return x >> n | x << (32 - n);
}

static void sha_block(struct sha *s) {
	static uint32_t k[64];
	uint32_t w[64], v[8];
	if (!k[0]) { /* the first 32 bits of the cube roots' fractions of the first 64 primes, by whole numbers: floor(cbrt(p * 2^96)) */
		for (unsigned p = 2, n = 0; n < 64; p++) {
			unsigned d = 2;
			while (d * d <= p && p % d) d++;
			if (d * d <= p) continue;
			uint64_t low = 0, high = 8ull << 32;
			while (high - low > 1) {
				uint64_t m = (low + high) / 2;
				/* m^3 <= p * 2^96? m < 2^35: m^2 < 2^70 */
				unsigned __int128 q = (unsigned __int128)m * m;
				unsigned __int128 top = (q >> 32) * m + (((q & 0xffffffff) * m) >> 32); /* m^3 / 2^32 */
				if (top < ((unsigned __int128)p << 64)) low = m;
				else high = m;
			}
			k[n++] = (uint32_t)low;
		}
	}
	for (int i = 0; i < 16; i++) w[i] = (uint32_t)s->block[4 * i] << 24 | s->block[4 * i + 1] << 16 | s->block[4 * i + 2] << 8 | s->block[4 * i + 3];
	for (int i = 16; i < 64; i++)
		w[i] = w[i - 16] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
	memcpy(v, s->h, sizeof v);
	for (int i = 0; i < 64; i++) {
		uint32_t t1 = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
		uint32_t t2 = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
		memmove(v + 1, v, 7 * sizeof v[0]);
		v[4] += t1, v[0] = t1 + t2;
	}
	for (int i = 0; i < 8; i++) s->h[i] += v[i];
}

static void sha_add(struct sha *s, const void *data, size_t n) {
	for (const uint8_t *d = data; n--; d++) {
		s->block[s->length++ % 64] = *d;
		if (s->length % 64 == 0) sha_block(s);
	}
}

/*
 * A package for "drop" as tools/ios27/drop/mkdrop.py makes it, of files that Android has: { path length, mode, size, path, data } each. +PACKAGE:
 * what another package has, whole: the volume has room for one only. Its number comes from what is in it: the same package made again is the
 * same one, and iOS does not take it twice.
 */
static void pack(const char *out, int count, char **what) {
	struct sha s = {.h = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}};
	uint8_t head[64] = "SWDROP01", end[72] = {0x80};
	uint64_t number, total;
	int to = open(out, O_RDWR | O_CREAT | O_TRUNC, 0600);
	if (to < 0) die("%s: %s", out, strerror(errno));
	whole(write(to, head, sizeof head), sizeof head, out);
	for (int i = 0; i < count; i++) {
		char *file = strchr(what[i], '=');
		struct stat st;
		if (what[i][0] == '+') {
			uint8_t other[64];
			uint64_t size, got = 0;
			int in = open(what[i] + 1, O_RDONLY);
			if (in < 0 || fstat(in, &st)) die("%s: %s", what[i] + 1, strerror(errno));
			if (read(in, other, sizeof other) != sizeof other || memcmp(other, "SWDROP01", 8)) die("%s is not a package", what[i] + 1);
			memcpy(&size, other + 16, 8);
			if (size + 64 != (uint64_t)st.st_size) die("%s is cut short: copy it again", what[i] + 1);
			for (ssize_t n; got < size && (n = read(in, piece, PIECE)) > 0; got += n) whole(write(to, piece, n), n, out), sha_add(&s, piece, n);
			if (got != size) die("%s: cut short", what[i] + 1);
			close(in);
			continue;
		}
		if (what[i][0] != '/' || !file) die("%s: not /IOS/PATH=FILE", what[i]);
		*file++ = 0;
		int in = open(file, O_RDONLY);
		if (in < 0 || fstat(in, &st) || !S_ISREG(st.st_mode)) die("%s: %s", file, errno ? strerror(errno) : "not a file");
		uint32_t length = strlen(what[i]), mode = 0644;
		uint64_t size = st.st_size, got = 0;
		uint8_t record[16];
		memcpy(record, &length, 4), memcpy(record + 4, &mode, 4), memcpy(record + 8, &size, 8);
		whole(write(to, record, 16), 16, out), sha_add(&s, record, 16);
		whole(write(to, what[i], length), length, out), sha_add(&s, what[i], length);
		for (ssize_t n; got < size && (n = read(in, piece, PIECE)) > 0; got += n) whole(write(to, piece, n), n, out), sha_add(&s, piece, n);
		if (got != size) die("%s: cut short", file);
		close(in);
	}
	total = s.length;
	uint64_t bits = total * 8, padding = (total % 64 < 56 ? 56 : 120) - total % 64;
	for (int i = 0; i < 8; i++) end[padding + i] = bits >> (56 - 8 * i);
	sha_add(&s, end, padding + 8);
	for (int i = 0; i < 32; i++) head[24 + i] = s.h[i / 4] >> (24 - 8 * (i % 4));
	memcpy(&number, head + 24, 8);
	memcpy(head + 8, &number, 8), memcpy(head + 16, &total, 8);
	whole(pwrite(to, head, sizeof head, 0), sizeof head, out);
	if (fsync(to) || close(to)) die("%s: %s", out, strerror(errno));
	printf("%s: package %llu, of %d, %llu KiB\n", out, (unsigned long long)number, count, (unsigned long long)total >> 10);
}

#include "hfsread.c"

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
			prove(make(path, 256, 1024), path);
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
		make(argv[2], mib, 8192);
	} else if (!strcmp(what, "prove") && argc == 3) {
		prove(open_file(argv[2]), argv[2]);
	} else if (!strcmp(what, "fill") && argc >= 4) {
		int fd = open_file(argv[2]);
		fill(fd, argv[2], argc - 3, argv + 3);
	} else if (!strcmp(what, "check") && argc == 3) {
		open_file(argv[2]);
		check();
	} else if (!strcmp(what, "put") && argc == 4) {
		open_file(argv[2]);
		check();
		put(argv[3]);
	} else if (!strcmp(what, "get") && argc >= 4) {
		open_file(argv[2]);
		check();
		get(argv[3], argc - 4, argv + 4);
	} else if (!strcmp(what, "drop") && argc == 4) {
		open_file(argv[2]);
		check();
		drop(argv[3]);
	} else if (!strcmp(what, "poke") && argc >= 7) {
		open_file(argv[2]);
		check();
		poke(argc - 3, argv + 3);
	} else if (!strcmp(what, "pack") && argc >= 4) {
		pack(argv[2], argc - 3, argv + 3);
	} else {
		die("look [DIR] | test [DIR] | make FILE MIB | prove FILE | fill FILE IMAGE|PART... | check FILE | put FILE PAYLOAD | get FILE TAR [PATH...] | drop FILE PACKAGE | poke FILE /IOS/PATH OFFSET OLD NEW... [/IOS/PATH...] | pack PACKAGE /IOS/PATH=FILE|+PACKAGE...");
	}
	return 0;
}
