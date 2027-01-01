/*
 * sweet-drop: new files for iOS 27 from Android, before iOS starts anything (tools/ios27/README.md).
 *
 * It stands in for /usr/libexec/MSUEarlyBootTask, a boot task of launchd's own list that prepares Apple's updates, which this phone never
 * gets: launchd runs it right after the volumes are mounted, waits for it, and goes on whatever comes of it ("AllowCrash"). So what a drop
 * brings is in place before the first daemon, in the same boot.
 *
 * /private/var/sweet/dropbox.bin was made with the volume, empty. `iosfile drop` (tools/iosfile) writes a package into its blocks from
 * Android. A package newer than the one applied last is checked whole, then installed. Its format is iOS 16's (tools/sweetboot):
 * 64 bytes { "SWDROP01", u64 generation, u64 length, u8 sha256[32], 8 bytes zero }, then { u32 path length, u32 mode, u64 size, path, data }
 * for each file; here the mode may carry two more bits: DELETE (the path goes; of a directory all the files go, the directories stay, with
 * their owners) and RUN (a program to run once, after all).
 */
#include <CommonCrypto/CommonDigest.h>
#include <errno.h>
#include <fcntl.h>
#include <fts.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define BOX "/private/var/sweet/dropbox.bin"
#define APPLIED "/private/var/sweet/applied.gen"
#define LOG "/private/var/sweet/drop.log"
#define DELETE 0x80000000u
#define RUN 0x40000000u
#define CHUNK (1u << 20)
#define RUNS 16
#define LOG_SIZE (8 << 20)

extern char **environ;
static uint8_t chunk[CHUNK];

static void say(const char *fmt, ...) {
	char line[600] = "SWEET DROP: ";
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line + 12, sizeof line - 14, fmt, ap);
	va_end(ap);
	strcat(line, "\n");
	const char *to[] = {"/dev/console", LOG};
	for (int i = 0; i < 2; i++) {
		int fd = open(to[i], O_WRONLY | O_APPEND | (i ? O_CREAT : 0), 0644);
		if (fd >= 0) {
			(void)write(fd, line, strlen(line));
			close(fd);
		}
	}
}

static bool whole(int fd, void *to, size_t size, uint64_t at) {
	for (size_t done = 0; done < size;) {
		ssize_t n = pread(fd, (uint8_t *)to + done, size - done, (off_t)(at + done));
		if (n <= 0) return false;
		done += (size_t)n;
	}
	return true;
}

static void parents(char *path) {
	for (char *s = path + 1; (s = strchr(s, '/')) != NULL; s++) {
		*s = 0;
		mkdir(path, 0755);
		*s = '/';
	}
}

static bool install(int box, uint64_t at, uint64_t size, const char *path, uint32_t mode) {
	char tmp[1100];
	snprintf(tmp, sizeof tmp, "%s.sweettmp", path);
	int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode & 0777);
	bool good = out >= 0;
	for (uint64_t done = 0; good && done < size;) {
		size_t n = size - done < CHUNK ? (size_t)(size - done) : CHUNK;
		good = whole(box, chunk, n, at + done) && write(out, chunk, n) == (ssize_t)n;
		done += n;
	}
	good = good && fchmod(out, mode & 07777) == 0;
	if (out >= 0) close(out);
	if (good && rename(tmp, path) == 0) return true;
	int e = errno;
	unlink(tmp);
	errno = e;
	return false;
}

static bool drop(char *path) {
	struct stat st;
	if (lstat(path, &st) != 0) return errno == ENOENT;
	if (!S_ISDIR(st.st_mode)) return unlink(path) == 0;
	char *roots[] = {path, NULL};
	FTS *walk = fts_open(roots, FTS_PHYSICAL | FTS_NOCHDIR | FTS_XDEV, NULL);
	int gone = 0, stay = 0;
	for (FTSENT *e; walk && (e = fts_read(walk)) != NULL;) {
		if (e->fts_info == FTS_D || e->fts_info == FTS_DP) continue;
		if (unlink(e->fts_path) == 0) gone++;
		else stay++;
	}
	if (walk) fts_close(walk);
	say("%s: %d files gone, %d stay", path, gone, stay);
	return walk && stay == 0;
}

/* The Metal driver's log grows by about a megabyte a start: past LOG_SIZE it becomes the old one, and a new one begins. */
static void turn_log(const char *path, const char *old) {
	struct stat st;
	if (stat(path, &st) != 0 || st.st_size < LOG_SIZE || rename(path, old) != 0) return;
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
	if (fd < 0) return;
	fchmod(fd, 0666); /* every program that draws writes it */
	close(fd);
}

int main(void) {
	uint8_t head[64], sum[32];
	uint64_t generation, length, applied = 0, at = 64;
	struct stat st;
	CC_SHA256_CTX sha;
	char path[1024], *run[RUNS];
	int box = open(BOX, O_RDONLY), files = 0, bad = 0, runs = 0;

	turn_log("/private/var/local/mtl2.log", "/private/var/local/mtl2.old.log");
	if (box < 0 || fstat(box, &st) != 0 || !whole(box, head, sizeof head, 0) || memcmp(head, "SWDROP01", 8) != 0) return 0; /* empty */
	memcpy(&generation, head + 8, 8);
	memcpy(&length, head + 16, 8);
	FILE *f = fopen(APPLIED, "r");
	if (f) {
		unsigned long long was = 0;
		if (fscanf(f, "%llu", &was) == 1) applied = was;
		fclose(f);
	}
	if (generation == applied) return 0;
	if (length == 0 || length + 64 > (uint64_t)st.st_size) {
		say("a length of %llu: not applied", (unsigned long long)length);
		return 1;
	}
	CC_SHA256_Init(&sha);
	for (uint64_t done = 0; done < length;) {
		size_t n = length - done < CHUNK ? (size_t)(length - done) : CHUNK;
		if (!whole(box, chunk, n, 64 + done)) {
			say("the package cannot be read: %s", strerror(errno));
			return 1;
		}
		CC_SHA256_Update(&sha, chunk, (CC_LONG)n);
		done += n;
	}
	CC_SHA256_Final(sum, &sha);
	if (memcmp(sum, head + 24, 32) != 0) {
		say("package %llu is damaged: not applied", (unsigned long long)generation);
		return 1;
	}
	while (at < 64 + length) {
		uint32_t entry[4];
		uint64_t size;
		if (at + 16 > 64 + length || !whole(box, entry, 16, at)) break;
		memcpy(&size, entry + 2, 8);
		at += 16;
		if (entry[0] == 0 || entry[0] >= sizeof path || size > length || at + entry[0] + size > 64 + length || !whole(box, path, entry[0], at)) break;
		path[entry[0]] = 0;
		at += entry[0];
		bool good = path[0] == '/' && !strstr(path, "/../");
		if (good && (entry[1] & DELETE)) {
			good = drop(path);
		} else if (good) {
			parents(path);
			good = install(box, at, size, path, entry[1]);
			if (good && (entry[1] & RUN) && runs < RUNS) run[runs++] = strdup(path);
		}
		if (good) files++;
		else bad++, say("%s: %s", path, strerror(errno));
		at += size;
	}
	if (at != 64 + length) bad++, say("the package ends in the middle, at %llu", (unsigned long long)at);
	say("package %llu: %d files, %d problems", (unsigned long long)generation, files, bad);
	/* All files to the card at once, not one by one (28000 of them took a good part of a minute); before the number, so that an end in the middle
	 * has the package put in again. */
	if (sync_volume_np("/", SYNC_VOLUME_FULLSYNC | SYNC_VOLUME_WAIT) != 0) sync();
	/* written also with a problem: a file that cannot be installed would be tried at every boot */
	if ((f = fopen(APPLIED, "w")) != NULL) {
		fprintf(f, "%llu\n", (unsigned long long)generation);
		fflush(f);
		fsync(fileno(f));
		fclose(f);
	}
	for (int i = 0; i < runs; i++) {
		char *argv[] = {run[i], NULL};
		pid_t pid;
		int status = -1;
		int error = posix_spawn(&pid, run[i], NULL, NULL, argv, environ);
		if (error == 0) waitpid(pid, &status, 0);
		say("%s: %s %d", run[i], error ? "not started," : "ended,", error ? error : status);
	}
	sync();
	return 0;
}
