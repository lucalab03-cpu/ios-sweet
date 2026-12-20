/*
 * sweetgrow: grows the iOS volume into the empty end of its partition. 2026-12-20, round 62.
 *
 * Round 62 (log-area62, drop-air40): the iOS volume (HFS+ "iOSRoot", /dev/ufsroot0) is 16 GiB, 4194304 blocks of
 * 4096, with ~1 GB free, so iOS sits at LowDisk and purges its caches (the flat materials, then no icons and no
 * wallpaper). Its partition "ios" is bigger: "SWEET UFS: "ios" on LUN 0: first block 0x343b4f8, 24576 MiB", and the
 * kernel's log ring is its last 1025 blocks of 4 KiB ("SWEET LOG: console log to the last 4100 KiB of the partition
 * (block 0x3a3b0f7)", patch 0047). So 8 GiB after the volume are unused. Luca chose to grow the volume (20/12 10:15).
 *
 * The growing is Apple's: fsctl(HFSIOC_RESIZE_VOLUME) on "/" runs hfs_extendfs (hfs-627.100.6 core/hfs_resize.c,
 * built into our kernel by patch 0026), the path diskutil resizeVolume uses: inside a journal transaction it adds the
 * new blocks to the allocation bitmap, writes the volume headers and frees the old alternate header; no file moves.
 * Its own checks: HFS+, journaled, not embedded, caller root, device block count * block size >= the new size, new
 * size a multiple of the device's logical and physical block sizes.
 *
 * Ours, before asking: "/" is hfs on /dev/ufsroot0, writable and journaled, blocks of 4096; /dev/rufsroot0 says 512-byte
 * sectors, 4 KiB physical, and exactly 24576 MiB (this phone's partition; anything else: stop); the volume is exactly
 * 16 GiB (as built by tools/mkiosroot.sh) or already the target (then nothing to do, every later boot: root.cmd
 * runs at every boot). Target: the partition minus the log ring minus 16 MiB, rounded down to 1 MiB = 24555 MiB, so
 * the log ring stays outside the volume. (HFS already writes a copy of the volume header 1024 bytes before the end of
 * the partition, inside the log ring's last block, because the partition is bigger than the volume: unchanged.)
 *
 *   sweetgrow          says what it would do (/var/tmp/sweetgrow.log), changes nothing.
 *   sweetgrow --grow   the same checks, then grows. Started by sweetroot (root.cmd "run"): forks, the parent returns
 *                      at once, the child waits 20 s for the boot to settle.
 *   sweetgrow --math   host check of the target arithmetic with this phone's numbers.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
int fsctl(const char *path, unsigned long request, void *data, unsigned int options);  /* <sys/fsctl.h> */
#endif

#define LOG            "/var/tmp/sweetgrow.log"
#define MIB            (1ull << 20)
#define PART_BYTES     (24576ull * MIB)          /* "ios" on lamu */
#define VOL_BYTES      (16384ull * MIB)          /* tools/mkiosroot.sh default */
#define LOG_RING_BYTES (1025ull * 4096)          /* patch 0047: SWEET_LOG_BLOCKS of UFS_BLOCK */
#define MARGIN_BYTES   (16ull * MIB)

/* from <sys/disk.h> (not in every SDK) and hfs-627.100.6 core/hfs_fsctl.h */
#ifndef DKIOCGETBLOCKSIZE
#define DKIOCGETBLOCKSIZE         _IOR('d', 24, uint32_t)
#endif
#ifndef DKIOCGETBLOCKCOUNT
#define DKIOCGETBLOCKCOUNT        _IOR('d', 25, uint64_t)
#endif
#ifndef DKIOCGETPHYSICALBLOCKSIZE
#define DKIOCGETPHYSICALBLOCKSIZE _IOR('d', 77, uint32_t)
#endif
#define HFSIOC_RESIZE_VOLUME      _IOW('h', 2, uint64_t)

static FILE *lf;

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

/* the size to grow to: the partition minus the log ring minus the margin, down to a whole MiB */
static uint64_t
target_of(uint64_t part_bytes)
{
	if (part_bytes < LOG_RING_BYTES + MARGIN_BYTES + MIB) {
		return 0;
	}
	return (part_bytes - LOG_RING_BYTES - MARGIN_BYTES) / MIB * MIB;
}

#ifdef __APPLE__
static void
show_volume(const char *when)
{
	struct statfs sf;

	if (statfs("/", &sf) == 0) {
		say("%s: %s on %s: %llu MB of %llu MB free (%llu of %llu blocks of %u)\n", when, sf.f_fstypename,
		    sf.f_mntfromname, (unsigned long long)sf.f_bavail * sf.f_bsize >> 20,
		    (unsigned long long)sf.f_blocks * sf.f_bsize >> 20, (unsigned long long)sf.f_bavail,
		    (unsigned long long)sf.f_blocks, (unsigned)sf.f_bsize);
	} else {
		say("%s: statfs /: %s\n", when, strerror(errno));
	}
}

/* 0 when "/" may grow to *target; 1 when it already has; -1 (said why) when not */
static int
check(uint64_t *target)
{
	struct statfs sf;
	uint32_t secsize = 0, physsize = 0;
	uint64_t count = 0, part, cur;
	int fd;

	if (statfs("/", &sf) != 0) {
		say("statfs /: %s\n", strerror(errno));
		return -1;
	}
	if (strcmp(sf.f_fstypename, "hfs") != 0 || strcmp(sf.f_mntfromname, "/dev/ufsroot0") != 0) {
		say("stop: / is %s on %s, not hfs on /dev/ufsroot0\n", sf.f_fstypename, sf.f_mntfromname);
		return -1;
	}
	if (sf.f_flags & MNT_RDONLY) {
		say("stop: / is read-only\n");
		return -1;
	}
	if (!(sf.f_flags & MNT_JOURNALED)) {
		say("stop: / is not journaled (hfs_extendfs needs the journal)\n");
		return -1;
	}
	if (sf.f_bsize != 4096) {
		say("stop: blocks of %u, not 4096\n", (unsigned)sf.f_bsize);
		return -1;
	}
	cur = (uint64_t)sf.f_blocks * sf.f_bsize;
	fd = open("/dev/rufsroot0", O_RDONLY);
	if (fd < 0) {
		say("stop: open /dev/rufsroot0: %s\n", strerror(errno));
		return -1;
	}
	if (ioctl(fd, DKIOCGETBLOCKSIZE, &secsize) != 0 || ioctl(fd, DKIOCGETBLOCKCOUNT, &count) != 0 ||
	    ioctl(fd, DKIOCGETPHYSICALBLOCKSIZE, &physsize) != 0) {
		say("stop: disk ioctls on /dev/rufsroot0: %s\n", strerror(errno));
		close(fd);
		return -1;
	}
	close(fd);
	part = count * secsize;
	*target = target_of(part);
	say("partition: %llu sectors of %u (physical %u) = %llu MiB; volume %llu MiB; target %llu MiB (log ring %llu KiB "
	    "and %llu MiB margin left after it)\n", (unsigned long long)count, secsize, physsize,
	    (unsigned long long)(part / MIB), (unsigned long long)(cur / MIB), (unsigned long long)(*target / MIB),
	    (unsigned long long)(LOG_RING_BYTES >> 10), (unsigned long long)((part - LOG_RING_BYTES - *target) / MIB));
	if (secsize != 512 || physsize != 4096) {
		say("stop: sectors of %u / physical %u, not 512 / 4096\n", secsize, physsize);
		return -1;
	}
	if (part != PART_BYTES) {
		say("stop: the partition is not this phone's 24576 MiB\n");
		return -1;
	}
	if (cur == *target) {
		say("the volume already fills the partition up to the log ring: nothing to do\n");
		return 1;
	}
	if (cur != VOL_BYTES) {
		say("stop: the volume is neither 16384 MiB nor the target\n");
		return -1;
	}
	if (*target <= cur || *target % physsize != 0 || *target + LOG_RING_BYTES > part) {
		say("stop: target %llu does not fit\n", (unsigned long long)*target);
		return -1;
	}
	return 0;
}
#endif

int
main(int argc, char **argv)
{
	int grow = argc > 1 && !strcmp(argv[1], "--grow");

	if (argc > 1 && !strcmp(argv[1], "--math")) {
		uint64_t t = target_of(PART_BYTES);

		lf = stdout;
		say("partition %llu MiB -> target %llu MiB = %llu bytes = %llu blocks of 4096 (+%llu MiB); the volume ends at "
		    "block %llu, the log ring starts at block %llu\n", (unsigned long long)(PART_BYTES / MIB),
		    (unsigned long long)(t / MIB), (unsigned long long)t, (unsigned long long)(t / 4096),
		    (unsigned long long)((t - VOL_BYTES) / MIB), (unsigned long long)(t / 4096),
		    (unsigned long long)((PART_BYTES - LOG_RING_BYTES) / 4096));
		return !(t > VOL_BYTES && t + LOG_RING_BYTES + MARGIN_BYTES <= PART_BYTES && t % MIB == 0);
	}
#ifdef __APPLE__
	uint64_t target = 0;
	int ok;

	if (fork() != 0) {
		return 0;               /* sweetroot goes on */
	}
	setsid();
	lf = fopen(LOG, "a");
	if (lf == NULL) {
		return 1;
	}
	say("=== sweetgrow%s, %ld\n", grow ? " --grow" : " (check only)", (long)time(NULL));
	sleep(20);
	show_volume("before");
	ok = check(&target);
	if (ok != 0) {
		return ok < 0;
	}
	if (!grow) {
		say("would grow / from %llu to %llu MiB (check only: run with --grow)\n",
		    (unsigned long long)(VOL_BYTES / MIB), (unsigned long long)(target / MIB));
		return 0;
	}
	sync();
	say("growing / to %llu bytes (fsctl HFSIOC_RESIZE_VOLUME)\n", (unsigned long long)target);
	time_t t0 = time(NULL);
	if (fsctl("/", HFSIOC_RESIZE_VOLUME, &target, 0) != 0) {
		say("fsctl: %s (%d), nothing changed by us; the kernel log says why (hfs_extendfs lines)\n", strerror(errno),
		    errno);
		return 1;
	}
	sync();
	say("grown in %ld s\n", (long)(time(NULL) - t0));
	show_volume("after");
	return 0;
#else
	(void)grow;
	fprintf(stderr, "sweetgrow: iOS only (--math works anywhere)\n");
	return 1;
#endif
}
