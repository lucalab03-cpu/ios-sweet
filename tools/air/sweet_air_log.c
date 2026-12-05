/*
 * air (ios-sweet): rwm_print for HakiOS-MTK's Metal driver, in place of their src/metal/log.cpp. Theirs printed to standard
 * output (which launchd gives backboardd nowhere to send) and kept the first sentence of each kind that says something
 * failed in their kernel's ring. Here every sentence is a line of /var/tmp/sweetair.log (sweet_air_say.c), which the fetch
 * takes with the rest of /var/tmp/sweet*. The plug-in's few direct printf()s go to /var/tmp/sweetair-stdout.log when
 * standard output is not a terminal (set up when the library loads).
 */
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void sweet_air_line(const char *text, size_t len);
void rwm_print(const char *fmt, ...);

void rwm_print(const char *fmt, ...)
{
	char line[1024];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	sweet_air_line(line, strlen(line));
}

__attribute__((constructor)) static void sweet_air_stdout(void)
{
	if (isatty(1))
		return;
	int fd = open("/var/tmp/sweetair-stdout.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
	if (fd < 0)
		return;
	fchmod(fd, 0666);
	fflush(stdout);
	dup2(fd, 1);
	close(fd);
	setvbuf(stdout, NULL, _IOLBF, 0);
}
