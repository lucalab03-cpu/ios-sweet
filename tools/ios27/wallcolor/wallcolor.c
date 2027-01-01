/*
 * wallcolor: the wallpaper's still picture shown with its numbers as they are.
 *
 * iOS 27 keeps the wallpaper as a compressed picture of the whole screen that calls itself Display P3. The screen here is sRGB for CoreAnimation, so the
 * window server converted each of its pixels at each picture (fixed_frag_lph_cph TimgA3Xhf_IxrgN3Oc3mtc4nlnlnl: power, matrix, power: 3.9 cycles, 2.7 ms of
 * the G05's GPU out of 16.7), for as long as the wallpaper is seen. Nobody has measured the G05's panel; the numbers go to it as they are, a little less
 * saturated than converted. Only pictures as large as the screen; all others are converted as before.
 *
 * Loaded into SpringBoard by sbfps.dylib. Off: /private/var/sweet/wallcolor.off. On the console: "WALLCOLOR: ...". No Apple headers, as sbfps.
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define WIDE 700        /* pixels: the screen has 750 x 1670 */
#define HIGH 1500

typedef const void *ref;

static void (*set_contents)(void *, void *, ref);
static unsigned long (*type_of)(ref), (*image_type)(void);
static size_t (*width)(ref), (*height)(ref);
static ref (*space_of)(ref), (*name_of)(ref), (*space_named)(ref), (*recoloured)(ref, ref);
static unsigned char (*same)(ref, ref);
static void (*let_go)(ref);
static ref p3, srgb;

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

static void my_set_contents(void *self, void *sel, ref picture)
{
	static unsigned told;
	ref mine = NULL;
	if (picture && !((unsigned long)picture >> 63) && type_of(picture) == image_type() && width(picture) >= WIDE && height(picture) >= HIGH) {
		ref space = space_of(picture), name = space ? name_of(space) : NULL;
		const int is = name && same(name, p3);
		if (is)
			mine = recoloured(picture, srgb);
		if (__atomic_fetch_add(&told, 1, __ATOMIC_RELAXED) < 12)
			say("WALLCOLOR: %s[%d]: a picture of %zux%zu, %s\n", getprogname(), getpid(), width(picture), height(picture),
			    mine ? "Display P3: its numbers go as they are" : is ? "Display P3, not copied: converted" : name ? "not Display P3" : "of no named space");
		if (name)
			let_go(name);
	}
	set_contents(self, sel, mine ? mine : picture);
	if (mine)
		let_go(mine);
}

__attribute__((constructor)) static void start(void)
{
	if (access("/private/var/sweet/wallcolor.off", F_OK) == 0)
		return;
#define TAKE(what, name) if (!(*(void **)&(what) = dlsym(RTLD_DEFAULT, name))) { say("WALLCOLOR: no %s\n", name); return; }
	void *(*get_class)(const char *), *(*selector)(const char *), *(*method_of)(void *, void *), *(*replace)(void *, void *);
	const char *(*types_of)(void *);
	void (*(*is_now)(void *))(void *, void *, ref);
	const ref *p3_name, *srgb_name;
	TAKE(get_class, "objc_getClass") TAKE(selector, "sel_registerName") TAKE(method_of, "class_getInstanceMethod")
	TAKE(replace, "method_setImplementation") TAKE(types_of, "method_getTypeEncoding")
	TAKE(type_of, "CFGetTypeID") TAKE(same, "CFEqual") TAKE(let_go, "CFRelease") TAKE(image_type, "CGImageGetTypeID")
	TAKE(width, "CGImageGetWidth") TAKE(height, "CGImageGetHeight") TAKE(space_of, "CGImageGetColorSpace") TAKE(name_of, "CGColorSpaceCopyName")
	TAKE(space_named, "CGColorSpaceCreateWithName") TAKE(recoloured, "CGImageCreateCopyWithColorSpace")
	TAKE(p3_name, "kCGColorSpaceDisplayP3") TAKE(srgb_name, "kCGColorSpaceSRGB")
	TAKE(is_now, "method_getImplementation")
	p3 = *p3_name;
	void *class = get_class("CALayer"), *method = class ? method_of(class, selector("setContents:")) : NULL;
	const char *types = method ? types_of(method) : NULL;
	if (!types || strcmp(types, "v24@0:8@16") || !(srgb = space_named(*srgb_name))) {
		say("WALLCOLOR: -[CALayer setContents:] is %s: left alone\n", types ? types : "not there");
		return;
	}
	set_contents = is_now(method);  /* (before it is replaced: other threads draw too) */
	replace(method, (void *)my_set_contents);
	say("WALLCOLOR: %s[%d]: on\n", getprogname(), getpid());
}
