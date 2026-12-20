/*
 * sweetrecent: what changed on the iOS volume in a time window (read only). 2026-12-20, round 66.
 *
 * Round 65: with 9 GB free (sweetgrow) the breakage stays: corner masks, vibrant text and badge numbers wrong from the
 * first minute, icons and wallpaper gone after SpringBoard's restart. Photos of 19/12 09:36 UTC were fine; the first
 * report of coloured squares is 19/12 20:49 UTC, after the iOS volume crossed LowDisk. Reinstalling the round 58 driver
 * (drop-air35) did not help, so something on the volume changed. This lists every file and directory on the root
 * volume whose mtime or ctime falls in the window (a directory's mtime moves when entries are removed, so purged
 * caches show up as their parent directories), oldest first.
 *
 *   sweetrecent OUT FROM TO DIR     FROM/TO in seconds since 1970 (UTC); skips /private/var/tmp and the unified log
 *                                   (/private/var/db/diagnostics, /private/var/db/uuidtext). Run by sweetroot.
 */
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAXHITS 30000

struct hit {
	time_t t;
	char kind;
	long long size;
	char *path;
};

static struct hit hits[MAXHITS];
static unsigned nhits, dropped;
static unsigned long seen;
static time_t from, to;
static dev_t dev0;

static int
skip(const char *p)
{
	static const char *const no[] = { "/private/var/tmp", "/private/var/db/diagnostics", "/private/var/db/uuidtext",
		"/private/var/vm", "/dev" };

	for (unsigned i = 0; i < sizeof(no) / sizeof(no[0]); i++) {
		size_t n = strlen(no[i]);

		if (!strncmp(p, no[i], n) && (p[n] == 0 || p[n] == '/')) {
			return 1;
		}
	}
	return 0;
}

static void
note(const char *path, const struct stat *st)
{
	time_t t = st->st_mtime > st->st_ctime ? st->st_mtime : st->st_ctime;

	if (!((st->st_mtime >= from && st->st_mtime <= to) || (st->st_ctime >= from && st->st_ctime <= to))) {
		return;
	}
	if (t > to) {
		t = st->st_mtime >= from && st->st_mtime <= to ? st->st_mtime : st->st_ctime;
	}
	if (nhits == MAXHITS) {
		dropped++;
		return;
	}
	hits[nhits].t = t;
	hits[nhits].kind = S_ISDIR(st->st_mode) ? 'd' : S_ISLNK(st->st_mode) ? 'l' : '-';
	hits[nhits].size = (long long)st->st_size;
	hits[nhits].path = strdup(path);
	if (hits[nhits].path != NULL) {
		nhits++;
	}
}

static void
walk(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *e;

	if (d == NULL) {
		return;
	}
	while ((e = readdir(d)) != NULL) {
		char p[2048];
		struct stat st;

		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) {
			continue;
		}
		snprintf(p, sizeof(p), "%s/%s", strcmp(dir, "/") ? dir : "", e->d_name);
		if (skip(p) || lstat(p, &st) != 0 || st.st_dev != dev0) {
			continue;
		}
		seen++;
		note(p, &st);
		if (S_ISDIR(st.st_mode)) {
			walk(p);
		}
	}
	closedir(d);
}

static int
by_time(const void *a, const void *b)
{
	const struct hit *x = a, *y = b;

	return x->t < y->t ? -1 : x->t > y->t ? 1 : strcmp(x->path, y->path);
}

int
main(int argc, char **argv)
{
	struct stat st;
	FILE *out;

	if (argc != 5) {
		fprintf(stderr, "usage: sweetrecent OUT FROM TO DIR\n");
		return 2;
	}
	from = (time_t)strtoll(argv[2], NULL, 10);
	to = (time_t)strtoll(argv[3], NULL, 10);
	if (stat(argv[4], &st) != 0) {
		return 1;
	}
	dev0 = st.st_dev;
	if (strcmp(argv[1], "-") && fork() != 0) {
		return 0;               /* sweetroot goes on at once (it waits for what it runs); the walk is in the child */
	}
	out = strcmp(argv[1], "-") ? fopen(argv[1], "w") : stdout;
	if (out == NULL) {
		return 1;
	}
	walk(argv[4]);
	qsort(hits, nhits, sizeof(hits[0]), by_time);
	for (unsigned i = 0; i < nhits; i++) {
		char ts[32];
		struct tm tm;

		gmtime_r(&hits[i].t, &tm);
		strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm);
		fprintf(out, "%s %c %10lld %s\n", ts, hits[i].kind, hits[i].size, hits[i].path);
	}
	fprintf(out, "sweetrecent: %lu entries looked at, %u changed between %lld and %lld UTC seconds%s\n", seen, nhits,
	    (long long)from, (long long)to, dropped ? " (list full, later ones dropped)" : "");
	if (out != stdout) {
		fclose(out);
	}
	return 0;
}
