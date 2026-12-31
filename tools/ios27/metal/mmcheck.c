/*
 * mmcheck: mali-metal's own tests (mmtest) one after the other on the phone, each in a process of its own, their output
 * and how each ended in one log. It needs no Metal, only the kernel's SweetMali: iOS 27's driver tried on the G05's GPU
 * under iOS 16, before iOS 27 is ever started there.
 *
 *   mmcheck [--after SECONDS] [--once FILE] [--bench] MMTEST LOG
 *
 * Without arguments: --after 240 --once /var/sweet/mmcheck.done /usr/local/bin/mmtest /var/tmp/malitest-mm.log.
 * --after: goes on by itself in the background and waits that long first (sweetroot's "run" waits for what it starts).
 * --once: nothing if FILE holds this mmtest's size and date already (written first: a test that takes the phone down is
 * not run a second time). A test that takes more than its time is ended. --bench: not the tests, but how fast the GPU fills
 * (mmtest bench), with textures laid out in rows and then packed (MM_AFBC=1): sbfps.dylib starts it once under iOS 27.
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

struct test {
	const char *name;
	int seconds;
	const char *env[2];
	const char *args[12];
};

static const struct test bench[] = {
	{ "how fast the GPU fills, textures in rows", 60, { "MM_AFBC=0" }, { "bench" } },
	{ "how fast the GPU fills, textures packed", 60, { "MM_AFBC=1" }, { "bench" } },
};

static const struct test all[] = {
	{ "the device", 20, { NULL }, { "device" } },
	{ "jobs that only write memory", 20, { NULL }, { "--verbose", "probe" } },
	{ "a clear, in the driver's memory", 20, { NULL }, { "--target", "texture", "clear", "256", "128", "0.25", "0.5", "0.75", "1" } },
	{ "a clear, in the program's memory", 20, { NULL }, { "clear", "256", "128", "0.25", "0.5", "0.75", "1" } },
	{ "a clear of the screen's size", 20, { NULL }, { "clear", "720", "1604", "0.25", "0.5", "0.75", "1" } },
	{ "a triangle, shaders made by hand", 30, { NULL }, { "--target", "texture", "--builtin", "triangle", "256", "128" } },
	{ "a triangle, Metal's shaders", 30, { NULL }, { "--target", "texture", "triangle", "256", "128" } },
	{ "the same in the program's memory", 30, { NULL }, { "triangle", "256", "128" } },
	{ "a draw as CoreAnimation's", 30, { NULL }, { "--m2", "triangle", "256", "128" } },
	{ "an attribute left out", 30, { NULL }, { "--hole", "triangle", "256", "128" } },
	{ "a large triangle", 30, { NULL }, { "--m2", "triangle", "1440", "720" } },
	{ "loads, several targets, levels, compute", 60, { NULL }, { "features", "256", "128" } },
	{ "depth and stencil", 60, { "MM_DEPTH=1" }, { "depth", "128", "64" } },
	{ "threadgroup memory, 16-bit sums", 30, { "MM_VISIBLE=1" }, { "more", "compute" } },
	{ "atomics", 30, { "MM_VISIBLE=1" }, { "more", "atomics" } },
	{ "kernels that read and write textures", 30, { "MM_VISIBLE=1" }, { "more", "images" } },
	{ "blends", 30, { "MM_VISIBLE=1" }, { "more", "blend" } },
	{ "four samples a pixel", 30, { "MM_MSAA=1" }, { "more", "msaa" } },
	{ "samplers", 30, { "MM_VISIBLE=1" }, { "more", "samplers" } },
	{ "cubes and 3D textures", 30, { "MM_VISIBLE=1" }, { "more", "shapes" } },
	{ "indices, points, clipping, linked functions", 30, { "MM_VISIBLE=1" }, { "more", "draws" } },
	{ "colour formats", 60, { "MM_VISIBLE=1" }, { "more", "formats" } },
	{ "copies and slices", 30, { "MM_VISIBLE=1" }, { "more", "copies" } },
	{ "slices, faces and planes written", 30, { "MM_DEPTH=1", "MM_VISIBLE=1" }, { "more", "targets" } },
	{ "a 3D scene, as mtltest3d draws it", 60, { "MM_DEPTH=1" }, { "scene", "/usr/local/share/sweet/mtltest3d.metallib", "240",
		"/var/tmp/malitest-scene.txt" } },
	{ "many passes in a row", 60, { NULL }, { "stress", "256", "128", "200", "300", "2000", "8", "1" } },
};

static FILE *out;

static void
say(const char *format, ...)
{
	va_list ap;

	va_start(ap, format);
	vfprintf(out, format, ap);
	va_end(ap);
	fflush(out);
}

static double
now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

int
main(int argc, char **argv)
{
	const char *once = NULL;
	unsigned after = 0;
	struct stat st;
	const struct test *tests = all;
	unsigned good = 0, count = sizeof(all) / sizeof(all[0]);

	static char *usual[] = { "mmcheck", "--after", "240", "--once", "/var/sweet/mmcheck.done", "/usr/local/bin/mmtest",
		"/var/tmp/malitest-mm.log", NULL };

	if (argc == 1) {
		argc = 7;
		argv = usual;
	}
	if (argc >= 3 && strcmp(argv[1], "--after") == 0) {
		after = (unsigned)atoi(argv[2]);
		argv += 2;
		argc -= 2;
	}
	if (argc >= 3 && strcmp(argv[1], "--once") == 0) {
		once = argv[2];
		argv += 2;
		argc -= 2;
	}
	if (argc >= 2 && strcmp(argv[1], "--bench") == 0) {
		tests = bench;
		count = sizeof(bench) / sizeof(bench[0]);
		argv++;
		argc--;
	}
	if (argc != 3 || stat(argv[1], &st) != 0) {
		fprintf(stderr, "usage: mmcheck [--after SECONDS] [--once FILE] [--bench] MMTEST LOG\n");
		return 2;
	}
	if (once != NULL) {
		char mine[64], there[64] = "";
		int fd = open(once, O_RDWR | O_CREAT, 0644);

		snprintf(mine, sizeof(mine), "%lld %lld\n", (long long)st.st_size, (long long)st.st_mtime);
		if (fd < 0 || (read(fd, there, sizeof(there) - 1) > 0 && strcmp(mine, there) == 0)) {
			return 0;
		}
		if (ftruncate(fd, 0) != 0 || pwrite(fd, mine, strlen(mine), 0) < 0 || fsync(fd) != 0) {
			return 1;
		}
		close(fd);
	}
	if (after != 0) {
		int null = open("/dev/null", O_RDWR);

		if (fork() != 0) {
			return 0;
		}
		setsid();
		for (int i = 0; i < 3; i++) {
			dup2(null, i);          /* or whoever reads our output waits for its end */
		}
		sleep(after);
	}
	out = fopen(argv[2], "w");
	if (out == NULL) {
		fprintf(stderr, "mmcheck: %s: %s\n", argv[2], strerror(errno));
		return 1;
	}
	say("MMCHECK: %u tests of iOS 27's Metal driver\n", count);
	for (unsigned i = 0; i < count; i++) {
		char *args[14] = { argv[1] }, *env[4] = { "PATH=/usr/bin:/bin", (char *)(uintptr_t)tests[i].env[0],
			(char *)(uintptr_t)tests[i].env[1] };
		posix_spawn_file_actions_t files;
		const double start = now();
		int status = 0, error;
		pid_t pid;

		for (unsigned k = 0; k < 12 && tests[i].args[k] != NULL; k++) {
			args[k + 1] = (char *)(uintptr_t)tests[i].args[k];
		}
		say("---- %u: %s\n", i + 1, tests[i].name);
		(void)fsync(fileno(out));       /* what was tried is on the disk, should the phone not come back */
		posix_spawn_file_actions_init(&files);
		posix_spawn_file_actions_adddup2(&files, fileno(out), 1);
		posix_spawn_file_actions_adddup2(&files, fileno(out), 2);
		error = posix_spawn(&pid, argv[1], &files, NULL, args, env);
		posix_spawn_file_actions_destroy(&files);
		if (error != 0) {
			say("MMCHECK %u: does not start: %s\n", i + 1, strerror(error));
			continue;
		}
		while (waitpid(pid, &status, WNOHANG) == 0) {
			if (now() - start > tests[i].seconds) {
				kill(pid, SIGKILL);
				waitpid(pid, &status, 0);
				break;
			}
			usleep(20000);
		}
		fseek(out, 0, SEEK_END);
		if (WIFSIGNALED(status)) {
			say("MMCHECK %u: ended by signal %d after %.2f s: %s\n", i + 1, WTERMSIG(status), now() - start, tests[i].name);
		} else {
			say("MMCHECK %u: %s (%d) in %.2f s: %s\n", i + 1, WEXITSTATUS(status) == 0 ? "ok" : "WRONG", WEXITSTATUS(status),
			    now() - start, tests[i].name);
			good += WEXITSTATUS(status) == 0;
		}
	}
	say("MMCHECK: %u of %u ok\n", good, count);
	fclose(out);
	return good == count ? 0 : 1;
}
