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
 * Put there by the kernel: boot-arg sweetinject=/usr/local/lib/sbfps.dylib,SpringBoard. Off: boot-arg sb_fps=0. On the console: "SBFPS: ...".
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
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

#define PANEL 60.0f

typedef struct { float minimum, maximum, preferred; } range;    /* CAFrameRateRange */

static unsigned raised, seen;

static void say(const char *format, ...)
{
	char line[300];
	va_list list;
	va_start(list, format);
	int n = vsnprintf(line, sizeof line, format, list), fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK);
	va_end(list);
	if (fd >= 0) {
		write(fd, line, n < (int)sizeof line ? n : (int)sizeof line - 1);
		close(fd);
	}
}

static range raise_range(range r)
{
	int less = r.maximum > 0 && r.maximum < PANEL;
	__atomic_fetch_add(&seen, 1, __ATOMIC_RELAXED);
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
	__atomic_fetch_add(&seen, 1, __ATOMIC_RELAXED);
	if (rate > 0 && rate < (long)PANEL) {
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

static void *count(void *unused)
{
	(void)unused;
	for (unsigned said = 0;; sleep(60)) {
		unsigned now = __atomic_load_n(&raised, __ATOMIC_RELAXED);
		if (now != said)
			say("SBFPS: %u of %u requests raised so far\n", said = now, __atomic_load_n(&seen, __ATOMIC_RELAXED));
	}
	return NULL;
}

__attribute__((constructor)) static void start(void)
{
	char line[2048] = " ";
	size_t size = sizeof line - 2;
	if (strcmp(getprogname(), "SpringBoard"))
		return;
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
