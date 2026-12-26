/*
 * posterscale: iOS 27's own live wallpaper (MercuryPosterExtension) drawn with fewer pixels, so that the GPU of the G05 has time for the interface.
 *
 * Measured on the phone (26/12): the wallpaper's one render pass, 750x1670 with 4 samples a pixel, takes 12 to 13.5 ms of the Mali-G52 at 900 MHz, and it
 * is drawn 60 times a second whenever the lock screen wakes, is opened or is dragged; the window server needs 6 to 8 ms of the same 16.7 for its own
 * picture. Both do not fit, and a Bifrost job once started is not interrupted.
 *
 * The wallpaper asks for its size once: the view's bounds times -[UIScreen nativeScale], the drawable's size of its CAMetalLayer, whose gravity is
 * "resize"; everything after that is made from the drawable's size. So a smaller nativeScale, in this one program, is a picture of fewer pixels that
 * CoreAnimation stretches to the screen: at 60 % 450x1002, a third of the work. It has no text and no hard edges.
 *
 * Put there by the kernel: boot-arg sweetinject=/usr/local/lib/posterscale.dylib,MercuryPosterExtension. Boot-arg posterscale=PERCENT (60; 100: off).
 * On the console: "POSTERSCALE: ...". No Apple headers: built on Linux as tools/ios27/sbfps.
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

static double part = 0.60;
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

static double my_native_scale(void *self, void *sel)
{
	static int said;
	double is = native_scale(self, sel);
	if (!__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED))
		say("POSTERSCALE: %s[%d]: drawn at %.3f pixels a point instead of %.3f\n", getprogname(), getpid(), is * part, is);
	return is * part;
}

__attribute__((constructor)) static void start(void)
{
	char line[2048] = " ", *at;
	size_t size = sizeof line - 2;
	if (sysctlbyname("kern.bootargs", line + 1, &size, NULL, 0) == 0 && (at = strstr(line, " posterscale=")) != NULL) {
		int percent = atoi(at + strlen(" posterscale="));
		if (percent < 25 || percent >= 100)
			return;
		part = percent / 100.0;
	}
	void *(*get_class)(const char *) = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "objc_getClass");
	void *(*selector)(const char *) = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "sel_registerName");
	void *(*method_of)(void *, void *) = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "class_getInstanceMethod");
	void *(*replace)(void *, void *) = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "method_setImplementation");
	const char *(*types_of)(void *) = (const char *(*)(void *))dlsym(RTLD_DEFAULT, "method_getTypeEncoding");
	void *screen = get_class ? get_class("UIScreen") : NULL;
	void *method = screen && selector && method_of ? method_of(screen, selector("nativeScale")) : NULL;
	const char *types = method && types_of ? types_of(method) : NULL;
	if (!types || strcmp(types, "d16@0:8") || !replace) {
		say("POSTERSCALE: -[UIScreen nativeScale] is %s: left alone\n", types ? types : "not there");
		return;
	}
	void *was = replace(method, (void *)my_native_scale);
	memcpy(&native_scale, &was, sizeof was);
}
