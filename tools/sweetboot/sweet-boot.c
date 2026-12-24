/*
 * sweet-boot: the first program of every boot (a launchd job).
 *
 * 1. Applies the "dropbox": /var/sweet/dropbox.bin is a file that was made big and empty when the root image
 *    was written; new files are put into its blocks from the outside (Android side, raw writes, seconds
 *    instead of a 50 minute image write). If it holds a package newer than the one applied last time, its
 *    files are installed.
 * 2. Starts the programs listed in /usr/local/etc/sweet-boot.list, one after the other.
 *
 * Package format (all little endian): 64 byte header { "SWDROP01", u64 generation, u64 payload length,
 * u8 sha256[32], 8 bytes zero }, then the payload: entries { u32 path length, u32 mode, u64 size, path, data }.
 */
#include <CommonCrypto/CommonDigest.h>
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <pthread.h>
#include <signal.h>
#include <dirent.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

#define DROPBOX "/var/sweet/dropbox.bin"
#define APPLIED "/var/sweet/applied.gen"
#define LIST    "/usr/local/etc/sweet-boot.list"
#define MAXPAYLOAD (100ull << 20)
#define OUTBOX_OFFSET (128ull << 20)
#define OUTBOX_MAX (32ull << 20)
#define PROGRAM_TIMEOUT 420

static void
say(const char *fmt, ...)
{
	char line[400];
	__builtin_va_list ap;

	__builtin_va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	__builtin_va_end(ap);
	fputs(line, stdout);
	fflush(stdout);
	FILE *lf = fopen("/var/tmp/sweetboot.log", "a");     /* also in the outbox */
	if (lf) {
		fputs(line, lf);
		fclose(lf);
	}
}

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }

static int
make_parents(char *path)
{
	for (char *s = path + 1; *s; s++) {
		if (*s == '/') {
			*s = 0;
			if (mkdir(path, 0755) != 0 && errno != EEXIST) {
				*s = '/';
				return -1;
			}
			*s = '/';
		}
	}
	return 0;
}

static int
read_all(int fd, uint8_t *buf, size_t len)
{
	size_t done = 0;

	while (done < len) {
		ssize_t n = read(fd, buf + done, len - done);
		if (n <= 0) {
			return -1;
		}
		done += (size_t)n;
	}
	return 0;
}


#include "outbox.h"

static void *
outbox_thread(void *arg)
{
	(void)arg;
	/* behind the interface's own reads and writes */
	(void)setiopolicy_np(IOPOL_TYPE_DISK, IOPOL_SCOPE_THREAD, IOPOL_UTILITY);
	for (;;) {
		write_outbox();
		sleep(30);
	}
	return NULL;
}

/*
 * The payload is read in pieces of CHUNK bytes, never whole: a whole 60 MB payload in memory got sweet-boot killed
 * by jetsam (per-process limit, boot 2026-11-14 with PanVK's driver in the dropbox).
 */
#define CHUNK (1u << 20)
static uint8_t chunk[CHUNK];

/* What applying the dropbox is doing, for the watchdog in main() (boot 2026-11-14: 35 minutes at "checking"). */
static volatile const char *apply_phase = "starting";
static volatile uint64_t apply_bytes, apply_total;
static volatile int apply_finished;

static int
pread_all(int fd, void *buf, size_t len, uint64_t off)
{
	size_t done = 0;

	while (done < len) {
		time_t t0 = time(NULL);
		ssize_t n = pread(fd, (uint8_t *)buf + done, len - done, (off_t)(off + done));
		if (time(NULL) - t0 >= 5) {
			say("SWEETBOOT: slow read: %zu bytes at %llu took %ld s\n", len - done,
			    (unsigned long long)(off + done), (long)(time(NULL) - t0));
		}
		if (n <= 0) {
			say("SWEETBOOT: read at %llu: %s\n", (unsigned long long)(off + done), n == 0 ? "end of file" : strerror(errno));
			return -1;
		}
		done += (size_t)n;
	}
	return 0;
}

/* Copy `size` bytes at `off` of the dropbox to a new file at `path` (through path.sweettmp). */
static int
install_file(int fd, uint64_t off, uint64_t size, const char *path, uint32_t mode)
{
	char tmp[1040];
	int out;

	snprintf(tmp, sizeof(tmp), "%s.sweettmp", path);
	out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode & 0777);
	if (out < 0) {
		return -1;
	}
	for (uint64_t done = 0; done < size;) {
		size_t n = size - done > CHUNK ? CHUNK : (size_t)(size - done);
		if (pread_all(fd, chunk, n, off + done) != 0 || write(out, chunk, n) != (ssize_t)n) {
			close(out);
			unlink(tmp);
			return -1;
		}
		done += n;
		apply_bytes = off - 64 + done;  /* progress inside a big file too, for the watchdog */
	}
	if (fsync(out) != 0) {
		close(out);
		unlink(tmp);
		return -1;
	}
	close(out);
	chmod(tmp, mode & 0777);
	return rename(tmp, path);
}

static void
apply_dropbox(void)
{
	uint8_t head[64], digest[32], entry[16];
	uint64_t generation, length, applied = 0, pos = 0;
	CC_SHA256_CTX sha;
	int fd, files = 0, bad = 0;
	FILE *f;

	mkdir("/var/sweet", 0755);
	fd = open(DROPBOX, O_RDONLY);
	if (fd < 0) {
		say("SWEETBOOT: no dropbox (%s)\n", strerror(errno));
		return;
	}
	if (read_all(fd, head, sizeof(head)) != 0 || memcmp(head, "SWDROP01", 8) != 0) {
		say("SWEETBOOT: dropbox is empty\n");
		close(fd);
		return;
	}
	generation = rd64(head + 8);
	length = rd64(head + 16);
	f = fopen(APPLIED, "r");
	if (f) {
		unsigned long long a = 0;
		if (fscanf(f, "%llu", &a) == 1) {
			applied = a;
		}
		fclose(f);
	}
	if (generation <= applied) {
		say("SWEETBOOT: dropbox generation %llu already applied\n", (unsigned long long)generation);
		close(fd);
		return;
	}
	if (length == 0 || length > MAXPAYLOAD) {
		say("SWEETBOOT: dropbox length %llu is not valid\n", (unsigned long long)length);
		close(fd);
		return;
	}
	/* first the checksum of the whole payload, piece by piece; nothing is installed unless it matches */
	say("SWEETBOOT: dropbox generation %llu, %llu bytes: checking\n", (unsigned long long)generation,
	    (unsigned long long)length);
	CC_SHA256_Init(&sha);
	apply_phase = "checking";
	apply_total = length;
	for (uint64_t done = 0; done < length;) {
		size_t n = length - done > CHUNK ? CHUNK : (size_t)(length - done);
		if (pread_all(fd, chunk, n, 64 + done) != 0) {
			say("SWEETBOOT: cannot read the dropbox\n");
			close(fd);
			return;
		}
		CC_SHA256_Update(&sha, chunk, (CC_LONG)n);
		done += n;
		apply_bytes = done;
	}
	apply_phase = "installing";
	apply_bytes = 0;
	CC_SHA256_Final(digest, &sha);
	say("SWEETBOOT: checksum %s\n", memcmp(digest, head + 24, 32) == 0 ? "ok" : "wrong");
	if (memcmp(digest, head + 24, 32) != 0) {
		say("SWEETBOOT: dropbox checksum does not match, not applied\n");
		close(fd);
		return;
	}
	while (pos + 16 <= length) {
		uint32_t plen, mode;
		uint64_t size;
		char path[1024];

		if (pread_all(fd, entry, 16, 64 + pos) != 0) {
			say("SWEETBOOT: cannot read entry at %llu\n", (unsigned long long)pos);
			bad++;
			break;
		}
		plen = rd32(entry);
		mode = rd32(entry + 4);
		size = rd64(entry + 8);
		pos += 16;
		if (plen == 0 || plen >= sizeof(path) || pos + plen + size > length ||
		    pread_all(fd, path, plen, 64 + pos) != 0) {
			say("SWEETBOOT: damaged entry at %llu\n", (unsigned long long)pos);
			bad++;
			break;
		}
		path[plen] = 0;
		pos += plen;
		if (path[0] != '/' || strstr(path, "..") != NULL) {
			say("SWEETBOOT: refused path %s\n", path);
			bad++;
			pos += size;
			continue;
		}
		make_parents(path);
		apply_bytes = pos;
		if (install_file(fd, 64 + pos, size, path, mode) != 0) {
			say("SWEETBOOT: cannot install %s: %s\n", path, strerror(errno));
			bad++;
		} else {
			files++;
			say("SWEETBOOT: installed %s (%llu bytes)\n", path, (unsigned long long)size);
		}
		pos += size;
	}
	close(fd);
	say("SWEETBOOT: dropbox generation %llu: %d file(s) installed, %d problem(s)\n",
	    (unsigned long long)generation, files, bad);
	if (bad == 0) {
		f = fopen(APPLIED, "w");
		if (f) {
			fprintf(f, "%llu\n", (unsigned long long)generation);
			fclose(f);
		}
		sync();
	}
}

static void
run_list(void)
{
	FILE *f = fopen(LIST, "r");
	char line[512];

	if (!f) {
		say("SWEETBOOT: no list of programs to start\n");
		return;
	}
	while (fgets(line, sizeof(line), f)) {
		char *argv[2] = { line, NULL };
		pid_t pid;
		int status = 0;

		int background = 0;
		char *path = line;

		line[strcspn(line, "\r\n")] = 0;
		if (line[0] == '&') {           /* "&/path": start it and go on without waiting */
			background = 1;
			path = line + 1;
		}
		if (path[0] != '/') {
			continue;
		}
		argv[0] = path;
		say("SWEETBOOT: starting %s%s\n", path, background ? " (in the background)" : "");
		if (posix_spawn(&pid, path, NULL, NULL, argv, environ) != 0) {
			say("SWEETBOOT: cannot start %s\n", path);
			continue;
		}
		if (background) {
			continue;
		}
		for (int t = 0;; t++) {
			pid_t r = waitpid(pid, &status, WNOHANG);
			if (r == pid) {
				say("SWEETBOOT: %s finished, status %d\n", path, status);
				break;
			}
			if (t >= PROGRAM_TIMEOUT) {
				say("SWEETBOOT: %s did not finish in %d s, killed\n", path, PROGRAM_TIMEOUT);
				kill(pid, SIGKILL);
				waitpid(pid, &status, 0);
				break;
			}
			sleep(1);
		}
	}
	fclose(f);
}

/*
 * 2026-11-27: the first backboardd of a boot started before the dropbox was applied, so a new libsweet-gl or
 * glargs only took effect on the boot after (two boots a drop). backboardd-wrap now waits, when the dropbox holds a
 * generation not yet applied, for this file to name the present boot (kern.boottime's seconds): written when the
 * dropbox is done with, whatever came of it, or when it is given up on.
 */
#define READY "/var/tmp/sweetboot.ready"

static void
say_ready(const char *how)
{
	struct timeval tv = { 0, 0 };
	size_t len = sizeof(tv);
	int mib[2] = { CTL_KERN, KERN_BOOTTIME };
	FILE *f;

	if (sysctl(mib, 2, &tv, &len, NULL, 0) != 0) {
		return;
	}
	f = fopen(READY ".sweettmp", "w");
	if (f) {
		fprintf(f, "%ld %s\n", (long)tv.tv_sec, how);
		fclose(f);
		rename(READY ".sweettmp", READY);
	}
}

static void *
apply_thread(void *arg)
{
	(void)arg;
	apply_dropbox();
	apply_finished = 1;
	say_ready("applied");
	return NULL;
}

/*
 * The programs of the list wait for the dropbox as long as it makes progress: they start anyway after APPLY_STALL
 * seconds without a byte more, or after APPLY_DEADLINE seconds in all. (180 s flat was too short for a 40 MB drop at
 * 6-7 s per MB: the tests ran with the old files.)
 */
#define APPLY_STALL 60
#define APPLY_DEADLINE 1200

/*
 * "sweet-boot --install" (round 91): this program takes the place of the one launchd starts, and only by running here first. A
 * sweet-boot that iOS does not start would be the end of the dropbox, and with it of every later drop; so a new one comes under
 * another name, is run by root.cmd, reads the dropbox applied last and must find its checksum right, and copies itself. The old one
 * is kept as sweet-boot.was.
 */
#define SELF "/usr/local/bin/sweet-boot"

static int
copy_program(const char *from, const char *to)
{
	char tmp[300];
	const int in = open(from, O_RDONLY);

	snprintf(tmp, sizeof(tmp), "%s.sweettmp", to);
	const int out = in < 0 ? -1 : open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0755);
	ssize_t n = -1;
	while (out >= 0 && (n = read(in, chunk, CHUNK)) > 0) {
		if (write(out, chunk, (size_t)n) != n) {
			n = -1;
			break;
		}
	}
	const bool whole = out >= 0 && n == 0 && fsync(out) == 0;
	if (in >= 0) {
		close(in);
	}
	if (out >= 0) {
		close(out);
	}
	if (!whole || chmod(tmp, 0755) != 0 || rename(tmp, to) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static bool
same_files(const char *a, const char *b)
{
	static uint8_t other[CHUNK];
	const int x = open(a, O_RDONLY), y = open(b, O_RDONLY);
	bool same = x >= 0 && y >= 0;

	while (same) {
		const ssize_t n = read(x, chunk, CHUNK), m = read(y, other, CHUNK);

		same = n == m && n >= 0 && memcmp(chunk, other, (size_t)n) == 0;
		if (n <= 0) {
			break;
		}
	}
	if (x >= 0) {
		close(x);
	}
	if (y >= 0) {
		close(y);
	}
	return same;
}

static int
install_self(const char *me)
{
	uint8_t head[64], digest[32];
	CC_SHA256_CTX sha;
	const int fd = open(DROPBOX, O_RDONLY);

	if (same_files(me, SELF)) {
		say("SWEETBOOT: this one is installed already\n");
		return 0;
	}
	if (fd < 0 || read_all(fd, head, sizeof(head)) != 0 || memcmp(head, "SWDROP01", 8) != 0) {
		say("SWEETBOOT: the new one cannot read the dropbox: not installed\n");
		return 1;
	}
	const uint64_t length = rd64(head + 16);
	CC_SHA256_Init(&sha);
	for (uint64_t done = 0; done < length && length <= MAXPAYLOAD;) {
		const size_t n = length - done > CHUNK ? CHUNK : (size_t)(length - done);

		if (pread_all(fd, chunk, n, 64 + done) != 0) {
			break;
		}
		CC_SHA256_Update(&sha, chunk, (CC_LONG)n);
		done += n;
	}
	CC_SHA256_Final(digest, &sha);
	close(fd);
	if (length == 0 || memcmp(digest, head + 24, 32) != 0) {
		say("SWEETBOOT: the new one finds another checksum in the dropbox: not installed\n");
		return 1;
	}
	if ((access(SELF ".was", F_OK) != 0 && copy_program(SELF, SELF ".was") != 0) || copy_program(me, SELF) != 0) {
		say("SWEETBOOT: the new one is not installed: %s\n", strerror(errno));
		return 1;
	}
	say("SWEETBOOT: the new one is installed, from the next boot on\n");
	return 0;
}

int
main(int argc, char **argv)
{
	pthread_t th, ap;
	uint64_t last = (uint64_t)-1;

	if (argc == 2 && strcmp(argv[1], "--install") == 0) {
		return install_self(argv[0]);
	}
	say("SWEETBOOT: start\n");
	/*
	 * Reading the dropbox can be very slow or stall: boot 2026-11-14 spent about 3.5 minutes on an 18 MB drop, and
	 * the next boot stayed at "checking" for 35 minutes, so no program of the list ever started (no sweetaccel-d:
	 * backboardd crash loop; no tests; the outbox never refreshed). The dropbox is applied in its own thread; every
	 * 10 s this one logs where it is, and after APPLY_DEADLINE seconds the list starts anyway with the files that
	 * are there (a drop that finishes later takes effect for the programs started after it). The outbox thread
	 * waits for the dropbox too, but not beyond the deadline: the logs matter more than a clean first read.
	 */
	pthread_create(&ap, NULL, apply_thread, NULL);
	int stalled = 0;
	const char *seen_phase = NULL;
	for (int t = 0; !apply_finished && t < APPLY_DEADLINE && stalled < APPLY_STALL; t++) {
		sleep(1);
		uint64_t now = apply_bytes;
		const char *phase = (const char *)apply_phase;
		if (now != last || phase != seen_phase) {
			stalled = 0;
			last = now;
			seen_phase = phase;
		} else {
			stalled++;
		}
		if (t % 10 == 9 && !apply_finished) {
			say("SWEETBOOT: still %s after %d s: %llu of %llu bytes%s\n", phase, t + 1, (unsigned long long)now,
			    (unsigned long long)apply_total, stalled >= 10 ? " (no progress)" : "");
		}
	}
	if (!apply_finished) {
		say("SWEETBOOT: the dropbox is not applied (%s): starting the programs anyway\n",
		    stalled >= APPLY_STALL ? "no progress for a minute" : "20 minutes passed");
		say_ready("given-up");
	}
	pthread_create(&th, NULL, outbox_thread, NULL);
	run_list();
	say("SWEETBOOT: done\n");
	write_outbox();
	sleep(100000);          /* keeps the outbox thread going */
	return 0;
}
