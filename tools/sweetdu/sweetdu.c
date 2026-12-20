/*
 * sweetdu: what fills the iOS volume (read only, changes nothing). 2026-12-20, round 60.
 *
 * Round 60 (metal33 + drop-air39, log-area60): "hfs: set NearLowDisk: vol:iOSRoot, freeblks:276641" at mount and
 * "set LowDisk: vol:iOSRoot, freeblks:261448, warninglimit:262144" about 19 minutes later (~1 GB free, ~60 MB used in
 * one session). At LowDisk iOS purges caches; the icons and the wallpaper went away at about that time. This says
 * where the space is, so the clean-up can be chosen (with Luca's OK) instead of guessed.
 *
 *   sweetdu            started by sweetroot (root.cmd "run /usr/local/bin/sweetdu"): forks, the parent returns at once.
 *                      The child waits 60 s, then walks the volume of "/" (never crossing into another file system),
 *                      adds up the blocks each file takes (st_blocks, hard links once), and writes the directories
 *                      down to depth 5 that hold at least 8 MB, biggest first, with the volume's free space; again 10
 *                      minutes later, with each directory's growth since the first walk. Log: /var/tmp/sweetdu.log
 *                      (the outbox fetches /var/tmp/sweet*).
 *
 * Round 62 (drop-air40, fetch62): walk 1 counted 14862 MB in 149515 directories, but listed only /Applications and
 * /Library at depth 1: slots were taken when a directory was done (children first), so /Applications' and /Library's
 * subdirectories used all 20000 before /System, /private and /usr were done. Now a directory gets its slot when the
 * walk enters it (parents before children), there are 300000 slots, and the 40 biggest files (>= 32 MB) are listed
 * too, since one big file (a swap file, a log, an image) would hide inside its directory's total.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#ifndef __APPLE__
#include <sys/vfs.h>               /* the host check only */
#endif
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define LOG       "/var/tmp/sweetdu.log"
#define MAXDEPTH  5
#define MINSHOW   (8ull << 20)
#define MAXDIRS   300000
#define MAXINODES 400000
#define NBIG      40
#define MINBIG    (32ull << 20)

struct dir {
	char *path;
	unsigned depth;
	uint64_t bytes[2];      /* first and second walk */
};

static struct dir dirs[MAXDIRS];
static unsigned ndirs;
static unsigned ninodes;
static FILE *lf;
static dev_t root_dev;
static unsigned long files_seen, dirs_seen, errors, noslot;

struct big {
	char path[2048];
	uint64_t bytes;
};

static struct big bigs[NBIG];           /* biggest files of the current walk, biggest first */
static unsigned nbig;

static void
big_file(const char *path, uint64_t bytes)
{
	unsigned i;

	if (bytes < MINBIG || (nbig == NBIG && bytes <= bigs[NBIG - 1].bytes)) {
		return;
	}
	i = nbig < NBIG ? nbig++ : NBIG - 1;
	while (i > 0 && bigs[i - 1].bytes < bytes) {
		bigs[i] = bigs[i - 1];
		i--;
	}
	snprintf(bigs[i].path, sizeof(bigs[i].path), "%s", path);
	bigs[i].bytes = bytes;
}

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void
say(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vfprintf(lf, fmt, ap);
	va_end(ap);
	fflush(lf);
}

#define DIRHASH 524288                   /* power of two, above MAXDIRS */
#define INOHASH 1048576                  /* power of two, above MAXINODES */
static int dirhash[DIRHASH];             /* index + 1 into dirs, 0 = empty */
static uint64_t inohash[INOHASH];        /* inode + 1, 0 = empty */

static uint32_t
fnv(const char *s)
{
	uint32_t h = 2166136261u;

	while (*s) {
		h = (h ^ (uint8_t)*s++) * 16777619u;
	}
	return h;
}

static struct dir *
dir_slot(const char *path, unsigned depth)
{
	uint32_t h = fnv(path) & (DIRHASH - 1);

	while (dirhash[h] != 0) {
		struct dir *d = &dirs[dirhash[h] - 1];

		if (!strcmp(d->path, path)) {
			return d;
		}
		h = (h + 1) & (DIRHASH - 1);
	}
	if (ndirs == MAXDIRS) {
		return NULL;
	}
	dirs[ndirs].path = strdup(path);
	if (dirs[ndirs].path == NULL) {
		return NULL;
	}
	dirs[ndirs].depth = depth;
	dirs[ndirs].bytes[0] = dirs[ndirs].bytes[1] = 0;
	dirhash[h] = (int)++ndirs;
	return &dirs[ndirs - 1];
}

/* a file with more than one link: 1 if it was counted already */
static int
seen_inode(uint64_t ino)
{
	uint64_t key = ino + 1;
	uint32_t h = (uint32_t)(key * 0x9e3779b97f4a7c15ull >> 46) & (INOHASH - 1);

	while (inohash[h] != 0) {
		if (inohash[h] == key) {
			return 1;
		}
		h = (h + 1) & (INOHASH - 1);
	}
	if (ninodes < MAXINODES) {
		inohash[h] = key;
		ninodes++;
	}
	return 0;
}

/* bytes taken under path (a directory on the root volume) */
static uint64_t
walk(const char *path, unsigned depth, int pass)
{
	DIR *d = opendir(path);
	struct dirent *e;
	uint64_t total = 0;
	struct dir *slot = NULL;

	if (d == NULL) {
		errors++;
		return 0;
	}
	dirs_seen++;
	if (depth <= MAXDEPTH) {
		slot = dir_slot(path, depth);   /* taken on the way in: parents always have one */
		if (slot == NULL) {
			noslot++;
		}
	}
	while ((e = readdir(d)) != NULL) {
		char child[2048];
		struct stat st;

		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) {
			continue;
		}
		snprintf(child, sizeof(child), "%s/%s", strcmp(path, "/") ? path : "", e->d_name);
		if (lstat(child, &st) != 0) {
			errors++;
			continue;
		}
		if (st.st_dev != root_dev) {
			continue;               /* another file system (devfs, a mounted volume) */
		}
		if (S_ISDIR(st.st_mode)) {
			total += (uint64_t)st.st_blocks * 512u + walk(child, depth + 1, pass);
		} else {
			files_seen++;
			if (st.st_nlink > 1 && seen_inode((uint64_t)st.st_ino)) {
				continue;
			}
			total += (uint64_t)st.st_blocks * 512u;
			big_file(child, (uint64_t)st.st_blocks * 512u);
		}
	}
	closedir(d);
	if (slot != NULL) {
		slot->bytes[pass] = total;
	}
	return total;
}

static int pass_sorted;
static const char *top = "/";            /* sweetdu DIR (a host check): that directory instead of "/" */

static int
by_size(const void *a, const void *b)
{
	const struct dir *x = a, *y = b;
	uint64_t bx = x->bytes[pass_sorted], by = y->bytes[pass_sorted];

	return bx < by ? 1 : bx > by ? -1 : 0;
}

static void
free_space(const char *when)
{
	struct statfs sf;

	if (statfs("/", &sf) == 0) {
#ifdef __APPLE__
		const char *from = sf.f_mntfromname;
#else
		const char *from = "/";
#endif
		say("%s: volume %s: %llu MB free of %llu MB (blocks of %u bytes: %llu free, %llu total)\n", when,
		    from, (unsigned long long)sf.f_bavail * sf.f_bsize >> 20,
		    (unsigned long long)sf.f_blocks * sf.f_bsize >> 20, (unsigned)sf.f_bsize,
		    (unsigned long long)sf.f_bavail, (unsigned long long)sf.f_blocks);
	} else {
		say("%s: statfs /: %s\n", when, strerror(errno));
	}
}

static void
report(int pass)
{
	time_t t0 = time(NULL);

	files_seen = dirs_seen = errors = noslot = 0;
	ninodes = 0;
	nbig = 0;
	memset(inohash, 0, sizeof(inohash));
	uint64_t all = walk(top, 0, pass);

	say("walk %d: %llu MB in %lu files and %lu directories on the root volume, %lu unreadable, %ld s\n", pass + 1,
	    (unsigned long long)(all >> 20), files_seen, dirs_seen, errors, (long)(time(NULL) - t0));
	if (noslot != 0) {
		say("walk %d: %lu directories down to depth %d got no slot (more than %d)\n", pass + 1, noslot, MAXDEPTH,
		    MAXDIRS);
	}
	say("walk %d: biggest files (>= %llu MB)\n", pass + 1, MINBIG >> 20);
	for (unsigned i = 0; i < nbig; i++) {
		say("  %8llu MB  file  %s\n", (unsigned long long)(bigs[i].bytes >> 20), bigs[i].path);
	}
	say("walk %d: directories (>= %llu MB)\n", pass + 1, MINSHOW >> 20);
	static struct dir sorted[MAXDIRS];

	memcpy(sorted, dirs, ndirs * sizeof(dirs[0]));     /* dirs stays in place: the hash points into it */
	pass_sorted = pass;
	qsort(sorted, ndirs, sizeof(sorted[0]), by_size);
	for (unsigned i = 0; i < ndirs; i++) {
		const struct dir *d = &sorted[i];

		if (d->bytes[pass] < MINSHOW) {
			continue;
		}
		if (pass == 0) {
			say("  %8llu MB  d%u  %s\n", (unsigned long long)(d->bytes[0] >> 20), d->depth, d->path);
		} else {
			long long grew = (long long)(d->bytes[1] >> 20) - (long long)(d->bytes[0] >> 20);

			say("  %8llu MB  %+6lld MB since walk 1  d%u  %s\n", (unsigned long long)(d->bytes[1] >> 20), grew,
			    d->depth, d->path);
		}
	}
}

int
main(int argc, char **argv)
{
	struct stat st;
	int now = argc > 1;

	if (now) {
		top = argv[1];          /* a host check: that directory, at once, to stdout */
	} else if (fork() != 0) {
		return 0;               /* sweetroot goes on; the walks happen in the child */
	}
	if (!now) {
		setsid();
	}
	lf = now ? stdout : fopen(LOG, "w");
	if (lf == NULL) {
		return 1;
	}
	if (stat(top, &st) != 0) {
		say("stat /: %s\n", strerror(errno));
		return 1;
	}
	root_dev = st.st_dev;
	say("sweetdu: what fills the iOS volume (read only); first walk in 60 s, second 10 min later\n");
	free_space("start");
	sleep(now ? 0 : 60);
	free_space("walk 1");
	report(0);
	sleep(now ? 0 : 10 * 60);
	free_space("walk 2");
	report(1);
	say("sweetdu: done\n");
	if (!now) {
		fclose(lf);
	}
	return 0;
}
