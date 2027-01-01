/*
 * sbfps: SpringBoard's frame rate requests raised to the 60 pictures a second that the G05's panel has.
 *
 * After sbfps.m of Scion-Project/scion-kernel (tools/ios27/metal/sbfps.m, docs/ios27/PACING.md section 7; MIT), written again in plain C, so that it is
 * built on Linux without Apple's headers. What they measured on a Galaxy S9 with iOS 27: SpringBoard asks CoreAnimation for 15 to 30 pictures a second for
 * much of its own motion (the home screen's display link: 15..120, 15 preferred; fades of 20 or 30), a power saving on an iPhone with ProMotion; on a panel
 * of 60 Hz a third of the pictures of a home screen flick is missing. Raised: flicks 43.8 -> 58.7 pictures a second, opening and closing apps 38.7 -> 53.8.
 *
 * In SpringBoard only: a range whose most is under 60 gets 60 as its most and as the preferred rate; one that prefers less than 60 gets 60 as preferred;
 * -[CADisplayLink setPreferredFramesPerSecond:] under 60 becomes 60. A method whose type is not the one known here is left alone.
 * Not raised (theirs does): who prefers less than 15. That is a clock, not motion: the Clock icon's second hand asks for 10..120, 10 preferred, for as long
 * as the home screen is there, and at 60 the GPU would draw 60 pictures a second of a screen that stands still.
 * Put there by the kernel: boot-arg sweetinject=/usr/local/lib/sbfps.dylib,SpringBoard. Off: boot-arg sb_fps=0. On the console: "SBFPS: ...".
 * It also brings in sbquick.dylib (../sbquick) and wallcolor.dylib (../wallcolor), because the boot line has no room for more names, and, where there is a file
 * /private/var/sweet/gputests.on, starts the GPU's own measures (mmcheck --bench, mmtest tails): /private/var/tmp/malitest-bench.log, mmtails.log.
 *
 * Copyright (c) 2025-2026 the HakiOS authors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to
 * deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
 * sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
 * IN THE SOFTWARE.
 */
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

#define PANEL 60.0f
#define MOTION 15.0f    /* who prefers less is a clock */

typedef struct { float minimum, maximum, preferred; } range;    /* CAFrameRateRange */

static unsigned raised, seen;
static struct { range asked; unsigned times; } kinds[24];       /* what was asked for, for the console */
static pthread_mutex_t kinds_lock = PTHREAD_MUTEX_INITIALIZER;

static void say(const char *format, ...)
{
	char line[400];
	va_list list;
	va_start(list, format);
	int n = vsnprintf(line, sizeof line, format, list), fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK);
	va_end(list);
	if (fd >= 0) {
		write(fd, line, n < (int)sizeof line ? n : (int)sizeof line - 1);
		close(fd);
	}
}

static void note(range r)
{
	pthread_mutex_lock(&kinds_lock);
	for (unsigned i = 0; i < sizeof kinds / sizeof kinds[0]; i++) {
		if (kinds[i].times && memcmp(&kinds[i].asked, &r, sizeof r))
			continue;
		kinds[i].asked = r;
		kinds[i].times++;
		break;
	}
	pthread_mutex_unlock(&kinds_lock);
	__atomic_fetch_add(&seen, 1, __ATOMIC_RELAXED);
}

static range raise_range(range r)
{
	int less = r.maximum >= MOTION && r.maximum < PANEL;
	note(r);
	if (r.preferred > 0 && r.preferred < MOTION)
		return r;
	if (less)
		r.maximum = PANEL;
	if (less || (r.preferred > 0 && r.preferred < PANEL)) {
		r.preferred = PANEL;
		__atomic_fetch_add(&raised, 1, __ATOMIC_RELAXED);
	}
	return r;
}

static void (*link_range)(void *, void *, range);
static void (*animation_range)(void *, void *, range);
static void (*link_rate)(void *, void *, long);
static void (*fluid_range)(void *, void *, range, unsigned);
static void (*settings_range)(void *, void *, range, unsigned);

static void my_link_range(void *self, void *sel, range r) { link_range(self, sel, raise_range(r)); }
static void my_animation_range(void *self, void *sel, range r) { animation_range(self, sel, raise_range(r)); }
static void my_fluid_range(void *self, void *sel, range r, unsigned why) { fluid_range(self, sel, raise_range(r), why); }
static void my_settings_range(void *self, void *sel, range r, unsigned why) { settings_range(self, sel, raise_range(r), why); }

static void my_link_rate(void *self, void *sel, long rate)
{
	note((range){ (float)rate, (float)rate, (float)rate });
	if (rate >= (long)MOTION && rate < (long)PANEL) {
		rate = (long)PANEL;
		__atomic_fetch_add(&raised, 1, __ATOMIC_RELAXED);
	}
	link_rate(self, sel, rate);
}

static void *(*get_class)(const char *), *(*selector)(const char *), *(*method_of)(void *, void *), *(*replace)(void *, void *);
static const char *(*types_of)(void *);

static const char *take(const char *class, const char *name, const char *types, void *mine, void *theirs)
{
	void *c = get_class(class), *m = c ? method_of(c, selector(name)) : NULL;
	const char *is = m ? types_of(m) : NULL;
	if (!m)
		return "is not there";
	if (!is || strcmp(is, types)) {
		say("SBFPS: -[%s %s] is %s, left alone\n", class, name, is ? is : "?");
		return "left alone";
	}
	void *was = replace(m, mine);
	memcpy(theirs, &was, sizeof was);
	return "yes";
}

static void measure_gpu(void)
{
	static char *const args[] = { "mmcheck", "--after", "150", "--once", "/private/var/mobile/Library/mmbench.done", "--bench", "/usr/local/bin/mmtest",
	                              "/private/var/tmp/malitest-bench.log", NULL };
	static char *const env[] = { "PATH=/usr/bin:/bin", NULL };
	pid_t pid;
	int error, status;
	if (access("/usr/local/bin/mmcheck", X_OK) || access("/usr/local/bin/mmtest", X_OK))
		return;
	if ((error = posix_spawn(&pid, "/usr/local/bin/mmcheck", NULL, NULL, args, env)) != 0)
		say("SBFPS: the GPU's measure does not start: %s\n", strerror(error));
	else
		waitpid(pid, &status, 0);       /* it goes on by itself */
}

/*
 * A minute after SpringBoard: may the GPU keep its caches between a pass's vertices and its pixels (kernel 0246)? `mmtest tails` draws the same
 * pictures both ways and sets sweetmali.pass. Two that never came to an end (the phone went down with them, or was switched off) are the last.
 */
static void try_tails(void)
{
	static char *const args[] = { "mmtest", "tails", NULL }, *const env[] = { "PATH=/usr/bin:/bin", NULL };
	static const char begun[] = "/private/var/mobile/Library/mmtails.begun", told[] = "/private/var/tmp/mmtails.log";
	posix_spawn_file_actions_t to;
	struct stat is = { 0 };
	pid_t pid;
	int error, status = -1, fd;
	if (access("/usr/local/bin/mmtest", X_OK))
		return;
	sleep(60);
	if (stat(begun, &is) == 0 && is.st_size >= 2) {
		say("SBFPS: mmtest tails did not end twice: not tried any more (%s)\n", begun);
		return;
	}
	if ((fd = open(begun, O_WRONLY | O_CREAT | O_APPEND, 0644)) >= 0) {
		if (write(fd, ".", 1) != 1 || fsync(fd))
			say("SBFPS: %s: %s\n", begun, strerror(errno));
		close(fd);
	}
	posix_spawn_file_actions_init(&to);
	posix_spawn_file_actions_addopen(&to, 1, told, O_WRONLY | O_CREAT | O_APPEND, 0644);
	posix_spawn_file_actions_adddup2(&to, 1, 2);
	error = posix_spawn(&pid, "/usr/local/bin/mmtest", &to, NULL, args, env);
	posix_spawn_file_actions_destroy(&to);
	if (error)
		say("SBFPS: mmtest tails does not start: %s\n", strerror(error));
	else
		waitpid(pid, &status, 0);
	unlink(begun);
	say("SBFPS: mmtest tails: %s (%s)\n", status == 0 ? "no flush between a pass's two chains from now on" : "the flush between a pass's two chains stays", told);
}

static void *count(void *unused)
{
	(void)unused;
	/* Both have given their answers on the G05 (1/1/2027); in the log of the eleventh package they took the GPU for up to 330 ms of a second and a core
	 * beside it, 60 and 150 s after the start, while the phone was being tried. Only where somebody asks for them. */
	if (access("/private/var/sweet/gputests.on", F_OK) == 0) {
		measure_gpu();
		try_tails();
	}
	for (unsigned said = 0;; sleep(60)) {
		unsigned now = __atomic_load_n(&seen, __ATOMIC_RELAXED);
		char line[260];
		int n = 0;
		if (now == said)
			continue;
		said = now;
		pthread_mutex_lock(&kinds_lock);
		for (unsigned i = 0; i < sizeof kinds / sizeof kinds[0] && kinds[i].times && n < 200; i++)
			n += snprintf(line + n, sizeof line - n, " %g..%g(%g) x%u", kinds[i].asked.minimum, kinds[i].asked.maximum, kinds[i].asked.preferred, kinds[i].times);
		pthread_mutex_unlock(&kinds_lock);
		say("SBFPS: %u of %u requests raised so far:%s\n", __atomic_load_n(&raised, __ATOMIC_RELAXED), now, line);
	}
	return NULL;
}

__attribute__((constructor)) static void start(void)
{
	char line[2048] = " ";
	size_t size = sizeof line - 2;
	if (strcmp(getprogname(), "SpringBoard"))
		return;
	if (access("/usr/local/lib/sbquick.dylib", R_OK) == 0 && !dlopen("/usr/local/lib/sbquick.dylib", RTLD_NOW | RTLD_LOCAL))
		say("SBFPS: sbquick.dylib: %.300s\n", dlerror());
	if (access("/usr/local/lib/wallcolor.dylib", R_OK) == 0 && !dlopen("/usr/local/lib/wallcolor.dylib", RTLD_NOW | RTLD_LOCAL))
		say("SBFPS: wallcolor.dylib: %.300s\n", dlerror());
	if (sysctlbyname("kern.bootargs", line + 1, &size, NULL, 0) == 0 && strstr(line, " sb_fps=0")) {
		say("SBFPS: off (sb_fps=0)\n");
		return;
	}
	get_class = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "objc_getClass");
	selector = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "sel_registerName");
	method_of = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "class_getInstanceMethod");
	replace = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "method_setImplementation");
	types_of = (const char *(*)(void *))dlsym(RTLD_DEFAULT, "method_getTypeEncoding");
	if (!get_class || !selector || !method_of || !replace || !types_of) {
		say("SBFPS: no Objective-C\n");
		return;
	}
	const char *one = "v28@0:8{CAFrameRateRange=fff}16", *two = "v32@0:8{CAFrameRateRange=fff}16I28";
	const char *a = take("CADisplayLink", "setPreferredFrameRateRange:", one, my_link_range, &link_range);
	const char *b = take("CADisplayLink", "setPreferredFramesPerSecond:", "v24@0:8q16", my_link_rate, &link_rate);
	const char *c = take("CAAnimation", "setPreferredFrameRateRange:", one, my_animation_range, &animation_range);
	const char *d = take("SBFFluidBehaviorSettings", "setFrameRateRange:highFrameRateReason:", two, my_fluid_range, &fluid_range);
	const char *e = take("SBFAnimationSettings", "setFrameRateRange:highFrameRateReason:", two, my_settings_range, &settings_range);
	say("SBFPS: SpringBoard's requests raised to 60: display link's range %s, rate %s, animation %s, fluid settings %s, animation settings %s\n", a, b, c, d, e);
	pthread_t t;
	if (pthread_create(&t, NULL, count, NULL) == 0)
		pthread_detach(t);
}
