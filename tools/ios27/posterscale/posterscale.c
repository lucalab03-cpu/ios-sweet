/*
 * posterscale: iOS 27's own live wallpaper (MercuryPosterExtension) drawn with fewer pixels, so that the GPU of the G05 has time for the interface.
 *
 * Measured on the phone (26/12): the wallpaper's one render pass, 750x1670 with 4 samples a pixel, takes 12 to 13.5 ms of the Mali-G52 at 900 MHz, and it
 * is drawn 60 times a second whenever the lock screen wakes, is opened or is dragged; the window server needs 6 to 8 ms of the same 16.7 for its own
 * picture. Both do not fit, and a Bifrost job once started is not interrupted.
 *
 * The wallpaper asks for its size once: the view's bounds times -[UIScreen nativeScale], the drawable's size of its CAMetalLayer, whose gravity is
 * "resize"; everything after that is made from the drawable's size. So a smaller nativeScale, in this one program, is a picture of fewer pixels that
 * CoreAnimation stretches to the screen: at 60 % 450x1002, a third of the work (from 26/12); at 50 % 375x835, a quarter (from 01/01/2027: at 60 each picture still took 5.8 ms). It has no text and no hard edges.
 *
 * And 30 times a second instead of 60: measured on the phone (01/01/2027, the eleventh package) it still took 190 to 380 ms of the GPU in each of the worst
 * seconds, and the window server, which waits for its picture, up to 90 ms for a turn. Its CADisplayLink gets the range 30..30; its motion is made from the
 * link's times, so it goes as fast as before. That also halves its processor time (9 ms a picture).
 *
 * The link is not the only one who draws: each change of what the wallpaper follows (the finger that unlocks, the light) asks its layer for a new picture
 * (-setNeedsDisplay), and with the link at 30 the phone still drew 60 (the twelfth package: 69 pictures of 104 one refresh after the last, up to 396 ms of
 * GPU a second). So a drawable asked for less than a refresh and a half after the layer's last is refused, which the program takes as "no picture this
 * time", and the layer is asked again when the time has come: the last state is always drawn.
 *
 * Put there by the kernel: boot-arg sweetinject=/usr/local/lib/posterscale.dylib,MercuryPosterExtension. Boot-args posterscale=PERCENT (50; 100: off),
 * posterfps=PICTURES (30; 60: off).
 * On the console: "POSTERSCALE: ...". No Apple headers: built on Linux as tools/ios27/sbfps.
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dispatch/dispatch.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

static double part = 0.50;
static double (*native_scale)(void *, void *);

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

typedef struct { float minimum, maximum, preferred; } range;    /* CAFrameRateRange */
static float pictures = 30;
static void *(*make_link)(void *, void *, void *, void *);
static void (*link_range)(void *, void *, range);
static void (*link_rate)(void *, void *, long);
static void *range_name;

static void my_link_range(void *self, void *sel, range r)
{
	static int said;
	if (!__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED))
		say("POSTERSCALE: %s[%d]: %g pictures a second instead of %g..%g(%g)\n", getprogname(), getpid(), pictures, r.minimum, r.maximum, r.preferred);
	link_range(self, sel, (range){ pictures, pictures, pictures });
}

static void my_link_rate(void *self, void *sel, long rate)
{
	link_rate(self, sel, rate == 0 || rate > (long)pictures ? (long)pictures : rate);
}

static void *my_make_link(void *class, void *sel, void *target, void *action)
{
	void *link = make_link(class, sel, target, action);
	if (link)
		link_range(link, range_name, (range){ pictures, pictures, pictures });
	return link;
}

/* the layers' last drawables; the program has two or three layers, all drawn by its main thread */
static struct { void *layer; uint64_t at; int again; } drawn[8];
static uint64_t apart;  /* ns */
static void *(*next_drawable)(void *, void *);
static void (*send)(void *, void *);
static void *display_name, *(*keep)(void *);
static void (*let_go)(void *);

static void draw_again(void *layer)
{
	for (unsigned i = 0; i < 8; i++)
		if (drawn[i].layer == layer)
			drawn[i].again = 0;
	send(layer, display_name);
	let_go(layer);
}

static void *my_next_drawable(void *self, void *sel)
{
	static unsigned given, refused, oldest;
	unsigned i = 0;
	if (!pthread_main_np())
		return next_drawable(self, sel);
	while (i < 8 && drawn[i].layer != self)
		i++;
	if (i == 8) {
		i = oldest++ % 8;
		drawn[i].layer = self;
		drawn[i].at = 0;
		drawn[i].again = 0;
	}
	uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), since = now - drawn[i].at;
	if (drawn[i].at && since < apart) {
		refused++;
		if (!drawn[i].again) {
			drawn[i].again = 1;
			dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(apart - since)), dispatch_get_main_queue(), keep(self), draw_again);
		}
		return NULL;
	}
	void *is = next_drawable(self, sel);
	drawn[i].at = now;
	if (++given % 300 == 0)
		say("POSTERSCALE: %s[%d]: %u pictures, %u put off\n", getprogname(), getpid(), given, refused);
	return is;
}

static double my_native_scale(void *self, void *sel)
{
	static int said;
	double is = native_scale(self, sel);
	if (!__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED))
		say("POSTERSCALE: %s[%d]: drawn at %.3f pixels a point instead of %.3f\n", getprogname(), getpid(), is * part, is);
	return is * part;
}

static void *(*get_class)(const char *), *(*selector)(const char *), *(*method_of)(void *, void *), *(*class_method_of)(void *, void *);
static void *(*replace)(void *, void *);
static const char *(*types_of)(void *);

static void take(const char *class, const char *name, int of_class, const char *types, void *mine, void *theirs)
{
	void *c = get_class(class), *m = c ? (of_class ? class_method_of : method_of)(c, selector(name)) : NULL;
	const char *is = m ? types_of(m) : NULL;
	if (!is || strcmp(is, types)) {
		say("POSTERSCALE: %s %s is %s: left alone\n", class, name, is ? is : "not there");
		return;
	}
	void *was = replace(m, mine);
	memcpy(theirs, &was, sizeof was);
}

static int number(const char *line, const char *name, int otherwise)
{
	const char *at = strstr(line, name);
	return at ? atoi(at + strlen(name)) : otherwise;
}

/* What MobileGestalt answers a program about the screen's colours, once, for the log: with correzioni.txt's words no gamut and no extended colours (the Mali reads none
 * of the formats programs draw in otherwise) */
static void colours(void *nothing)
{
	(void)nothing;
	void *lib = dlopen("/usr/lib/libMobileGestalt.dylib", RTLD_LAZY);
	void *(*answer)(void *) = lib ? (void *(*)(void *))dlsym(lib, "MGCopyAnswer") : NULL;
	void *(*string)(void *, const char *, unsigned) = (void *(*)(void *, const char *, unsigned))dlsym(RTLD_DEFAULT, "CFStringCreateWithCString");
	void *(*describe)(void *) = (void *(*)(void *))dlsym(RTLD_DEFAULT, "CFCopyDescription");
	unsigned char (*text)(void *, char *, long, unsigned) = (unsigned char (*)(void *, char *, long, unsigned))dlsym(RTLD_DEFAULT, "CFStringGetCString");
	static const char *const names[] = {"HasExtendedColorDisplay", "ArtworkTraits"};
	for (int i = 0; answer && string && describe && text && i < 2; i++) {
		void *name = string(NULL, names[i], 0x08000100), *is = name ? answer(name) : NULL, *in_words = is ? describe(is) : NULL;
		char line[400] = "nothing";
		if (in_words)
			text(in_words, line, sizeof line, 0x08000100);
		for (char *c = line; *c; c++)
			if (*c == '\n')
				*c = ' ';
		say("POSTERSCALE: %s: %s\n", names[i], line);
	}
}

__attribute__((constructor)) static void start(void)
{
	char line[2048] = " ";
	size_t size = sizeof line - 2;
	if (sysctlbyname("kern.bootargs", line + 1, &size, NULL, 0))
		line[1] = 0;
	dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 10000000000ll), dispatch_get_global_queue(0, 0), NULL, colours);
	int percent = number(line, " posterscale=", 50), fps = number(line, " posterfps=", 30);
	get_class = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "objc_getClass");
	selector = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "sel_registerName");
	method_of = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "class_getInstanceMethod");
	class_method_of = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "class_getClassMethod");
	replace = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "method_setImplementation");
	types_of = (const char *(*)(void *))dlsym(RTLD_DEFAULT, "method_getTypeEncoding");
	if (!get_class || !selector || !method_of || !class_method_of || !replace || !types_of)
		return;
	if (percent >= 25 && percent < 100) {
		part = percent / 100.0;
		take("UIScreen", "nativeScale", 0, "d16@0:8", (void *)my_native_scale, &native_scale);
	}
	if (fps >= 10 && fps < 60) {
		pictures = (float)fps;
		range_name = selector("setPreferredFrameRateRange:");
		take("CADisplayLink", "setPreferredFrameRateRange:", 0, "v28@0:8{CAFrameRateRange=fff}16", (void *)my_link_range, &link_range);
		take("CADisplayLink", "setPreferredFramesPerSecond:", 0, "v24@0:8q16", (void *)my_link_rate, &link_rate);
		if (link_range)
			take("CADisplayLink", "displayLinkWithTarget:selector:", 1, "@32@0:8@16:24", (void *)my_make_link, &make_link);
		send = (void (*)(void *, void *))dlsym(RTLD_DEFAULT, "objc_msgSend");
		keep = (void *(*)(void *))dlsym(RTLD_DEFAULT, "objc_retain");
		let_go = (void (*)(void *))dlsym(RTLD_DEFAULT, "objc_release");
		display_name = selector("setNeedsDisplay");
		apart = (uint64_t)(1e9 / fps - 1e9 / 120);      /* half a refresh early: the refreshes are not even */
		if (send && keep && let_go)
			take("CAMetalLayer", "nextDrawable", 0, "@16@0:8", (void *)my_next_drawable, &next_drawable);
	}
}
