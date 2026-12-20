/*
 * air (ios-sweet): the wrapper sweet_air_glue.h sends sysctlbyname to. Built into both images (libsweet-air.dylib and
 * libsweet-air-metal.dylib), each with its own copy; NOT built with the glue header, so the calls below are the real ones.
 *
 *   kern.hakios.*  (written)  a line of /var/tmp/sweetair.log: "[process pid] text"; the file stops at 16 MB
 *   kern.bootargs  (read)     the real boot arguments, then the words of /var/sweet/air.args
 *   anything else             the real sysctl
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#define SWEET_AIR_LOG "/var/tmp/sweetair.log"
#define SWEET_AIR_ARGS "/var/sweet/air.args"
#define SWEET_AIR_LOG_MAX (16 << 20)
/* air41: the log of the boots before this one (one file, replaced each boot; not "sweet...", so not fetched) */
#define SWEET_AIR_LOG_PREV "/var/tmp/air-prev.log"

int sweet_air_sysctlbyname(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen);
void sweet_air_line(const char *text, size_t len);

/* air41 (2026-12-20): a new log each boot. Until now the file only grew and stopped at 16 MB ("log full"), and the
 * fetch, which keeps the last 1 MB of a file, showed the same old lines boot after boot (fetch63-67: nothing of their
 * own boot). The first line a process writes checks the file: written before this boot (kern.boottime), it becomes
 * air-prev.log and this boot starts an empty one. rename() is atomic; a second process finds the new, fresh file. */
static void new_log_each_boot(void)
{
	struct timeval boot;
	size_t n = sizeof(boot);
	struct stat st;

	if (sysctlbyname("kern.boottime", &boot, &n, NULL, 0) != 0 || n != sizeof(boot) || boot.tv_sec <= 0)
		return;
	if (stat(SWEET_AIR_LOG, &st) == 0 && st.st_mtime < boot.tv_sec)
		rename(SWEET_AIR_LOG, SWEET_AIR_LOG_PREV);
}

/* one line into the log (also used by rwm_print in sweet_air_log.c) */
void sweet_air_line(const char *text, size_t len)
{
	static int full, checked;
	char buf[1024];
	int fd, n;

	if (full)
		return;
	if (!checked) {
		checked = 1;
		new_log_each_boot();
	}
	while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\0'))
		len--;
	n = snprintf(buf, sizeof(buf), "[%s %d] %.*s\n", getprogname(), getpid(), (int)(len > 900 ? 900 : len), text);
	if (n <= 0)
		return;
	if (n > (int)sizeof(buf) - 1)
		n = (int)sizeof(buf) - 1;
	fd = open(SWEET_AIR_LOG, O_WRONLY | O_CREAT | O_APPEND, 0666);
	if (fd < 0)
		return;
	/* the tests run as root, backboardd does not: whoever makes the file leaves it writable for the others */
	fchmod(fd, 0666);
	struct stat st;
	if (fstat(fd, &st) == 0 && st.st_size > SWEET_AIR_LOG_MAX) {
		static const char last[] = "[sweetair] log full (16 MB): nothing more is written\n";
		full = 1;
		write(fd, last, sizeof(last) - 1);
	} else {
		write(fd, buf, (size_t)n);
	}
	close(fd);
}

/* the words of /var/sweet/air.args, newlines and tabs made spaces; read once */
static const char *air_args(void)
{
	static char args[512];
	static int read_once;

	if (!read_once) {
		int fd = open(SWEET_AIR_ARGS, O_RDONLY);

		read_once = 1;
		if (fd >= 0) {
			ssize_t n = read(fd, args, sizeof(args) - 1);

			close(fd);
			if (n < 0)
				n = 0;
			args[n] = '\0';
			for (ssize_t i = 0; i < n; i++)
				if (args[i] == '\n' || args[i] == '\r' || args[i] == '\t')
					args[i] = ' ';
		}
	}
	return args;
}

int sweet_air_sysctlbyname(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen)
{
	if (name != NULL && strncmp(name, "kern.hakios.", 12) == 0) {
		if (newp != NULL && newlen > 0)
			sweet_air_line((const char *)newp, newlen);
		if (oldlenp != NULL)
			*oldlenp = 0;
		return 0;
	}
	if (name != NULL && strcmp(name, "kern.bootargs") == 0 && oldp != NULL && oldlenp != NULL && *oldlenp > 1) {
		size_t room = *oldlenp, have = room;
		char *out = (char *)oldp;

		if (sysctlbyname(name, oldp, &have, NULL, 0) != 0)
			out[0] = '\0';
		out[room - 1] = '\0';
		have = strlen(out);
		const char *extra = air_args();
		if (extra[0] != '\0' && have + 2 < room) {
			out[have++] = ' ';
			strncpy(out + have, extra, room - have - 1);
			out[room - 1] = '\0';
		}
		*oldlenp = strlen(out) + 1;
		return 0;
	}
	return sysctlbyname(name, oldp, oldlenp, newp, newlen);
}
