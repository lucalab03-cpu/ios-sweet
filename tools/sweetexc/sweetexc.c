/*
 * sweetexc.dylib: what an Objective-C exception says, and where it was thrown (ios-sweet, 2026-12-23, round 86).
 *
 * assetsd, the photo library's service, ends in an uncaught exception three times after each start of iOS, and with it go
 * Photos, the pickers and the photo wallpapers. The crash the kernel sees tells nothing of it: the exception was thrown in a
 * block that libdispatch runs, so by the time the program is ended the stack that threw it is gone, and iOS writes the text
 * only to its own log, which this phone does not keep.
 *
 * The kernel puts this library into the programs that die like that (patch 0221; without the file on the disk it does not).
 * It takes a place in the Objective-C runtime that every exception goes through as it is thrown (objc_setExceptionPreprocessor,
 * documented in objc-exception.h of Apple's open objc4), after CoreFoundation's own, and changes nothing about the exception.
 * It says the exception's name, its reason, what is in its userInfo by kind, and the callers; and once more when one ends the
 * program (objc_setUncaughtExceptionHandler). An exception thrown again from the same place is only counted.
 *
 * Lines begin with "sweetexc: ". They go to /dev/null, where this kernel takes them into its log whoever writes them, and to
 * /var/tmp/sweetexc.log if the program may write there.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <mach-o/loader.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PLACES 24               /* places that throw, told once each */
#define FRAMES 24               /* callers told of each */
#define SKIP 2                  /* ... after this library and objc_exception_throw */
#define PIECE 170               /* bytes of text in a line: the kernel cuts its own at 256, with the program named twice */
#define FILE_LIMIT (512 << 10)  /* a longer file starts anew */
#define FILE_NAME "/var/tmp/sweetexc.log"

typedef id (*preprocessor)(id exception);
typedef void (*uncaught_handler)(id exception);
extern preprocessor objc_setExceptionPreprocessor(preprocessor fn);
extern uncaught_handler objc_setUncaughtExceptionHandler(uncaught_handler fn);

static preprocessor before;
static uncaught_handler last_before;
static int out = -1, file = -1;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct { uint64_t hash; unsigned times; } places[PLACES];
static unsigned nplaces;
static __thread bool busy;      /* an exception thrown while one is being told */
static intptr_t (*image_slide)(const struct mach_header *);

/* one line, or as many as its text needs */
static void __attribute__((format(printf, 1, 2)))
say(const char *format, ...)
{
	char text[1600], line[PIECE + 80];
	va_list ap;

	va_start(ap, format);
	int n = vsnprintf(text, sizeof(text), format, ap);
	va_end(ap);
	if (n <= 0) {
		return;
	}
	const size_t all = (size_t)n < sizeof(text) ? (size_t)n : sizeof(text) - 1;
	for (size_t i = 0; i < all; i++) {
		if (text[i] == '\n' || text[i] == '\r') {
			text[i] = ' ';
		}
	}
	for (size_t at = 0; at < all; at += PIECE) {
		n = snprintf(line, sizeof(line), "sweetexc: %s[%d] %s%.*s\n", getprogname(), getpid(), at ? "... " : "", PIECE, text + at);
		if (n <= 0) {
			return;
		}
		if ((size_t)n >= sizeof(line)) {
			n = sizeof(line) - 1;
		}
		if (out >= 0) {
			(void)write(out, line, (size_t)n);
		}
		if (file >= 0) {
			(void)write(file, line, (size_t)n);
		}
	}
}

static bool
answers(id object, SEL what)
{
	return object != NULL && class_respondsToSelector(object_getClass(object), what);
}

static id
ask(id object, const char *what)
{
	SEL sel = sel_registerName(what);

	return answers(object, sel) ? ((id (*)(id, SEL))objc_msgSend)(object, sel) : NULL;
}

/* a string's text; of anything else its class, and of an error its domain and code. Nothing is asked to describe itself. */
static void
text_of(id object, char *to, size_t size)
{
	if (object == NULL) {
		strlcpy(to, "nothing", size);
		return;
	}
	if (answers(object, sel_registerName("UTF8String"))) {
		const char *text = ((const char *(*)(id, SEL))objc_msgSend)(object, sel_registerName("UTF8String"));

		strlcpy(to, text ? text : "(no text)", size);
		return;
	}
	if (answers(object, sel_registerName("domain")) && answers(object, sel_registerName("code"))) {
		char domain[128];

		text_of(ask(object, "domain"), domain, sizeof(domain));
		snprintf(to, size, "%s %s %ld", object_getClassName(object), domain,
		    ((long (*)(id, SEL))objc_msgSend)(object, sel_registerName("code")));
		return;
	}
	if (answers(object, sel_registerName("stringValue"))) {         /* a number */
		text_of(ask(object, "stringValue"), to, size);
		return;
	}
	if (answers(object, sel_registerName("path"))) {                /* a URL */
		char path[512];

		text_of(ask(object, "path"), path, sizeof(path));
		snprintf(to, size, "%s %s", object_getClassName(object), path);
		return;
	}
	snprintf(to, size, "a %s", object_getClassName(object));
}

static void
tell_info(id info)
{
	const void *keys[8], *values[8];

	if (info == NULL || CFGetTypeID(info) != CFDictionaryGetTypeID()) {
		return;
	}
	const CFIndex n = CFDictionaryGetCount((CFDictionaryRef)info);
	if (n <= 0) {
		return;
	}
	if (n > (CFIndex)(sizeof(keys) / sizeof(keys[0]))) {
		say("   its userInfo has %ld entries", (long)n);
		return;
	}
	CFDictionaryGetKeysAndValues((CFDictionaryRef)info, keys, values);
	for (CFIndex i = 0; i < n; i++) {
		char key[128], value[512];

		text_of((id)keys[i], key, sizeof(key));
		text_of((id)values[i], value, sizeof(value));
		say("   %s = %s", key, value);
	}
}

static void
tell(id exception, const char *how)
{
	char name[160], reason[1200];

	if (answers(exception, sel_registerName("reason"))) {
		text_of(ask(exception, "name"), name, sizeof(name));
		text_of(ask(exception, "reason"), reason, sizeof(reason));
	} else {
		text_of(exception, name, sizeof(name));
		strlcpy(reason, "(not an NSException)", sizeof(reason));
	}
	say("%s %s: %s", how, name, reason);
	tell_info(ask(exception, "userInfo"));
}

static void
tell_callers(void *const *frames, int n)
{
	char line[PIECE];
	size_t len = 0;

	for (int i = 0; i < n; i++) {
		Dl_info where;
		char one[180];

		if (dladdr(frames[i], &where) == 0 || where.dli_fbase == NULL) {
			snprintf(one, sizeof(one), " %p", frames[i]);
		} else {
			const char *image = where.dli_fname ? strrchr(where.dli_fname, '/') : NULL;
			const intptr_t slide = image_slide ? image_slide(where.dli_fbase) : 0;
			const uintptr_t in = (uintptr_t)frames[i] - (uintptr_t)where.dli_saddr;
			const bool named = where.dli_sname != NULL && where.dli_sname[0] != '<' && in < 0x4000;

			/* (the address as the crash lines have it, without the slide, for tools/air/sym) */
			snprintf(one, sizeof(one), " %.40s 0x%lx%s%.80s", image ? image + 1 : "?", (unsigned long)((uintptr_t)frames[i] - (uintptr_t)slide),
			    named ? " " : "", named ? where.dli_sname : "");
		}
		const size_t more = strlen(one);
		if (len + more >= sizeof(line)) {
			say("   by%s", line);
			len = 0;
		}
		memcpy(line + len, one, more + 1);
		len += more;
	}
	if (len > 0) {
		say("   by%s", line);
	}
}

/* every exception, as it is thrown */
static id
thrown(id exception)
{
	void *frames[FRAMES + SKIP];

	if (before != NULL) {
		exception = before(exception);
	}
	if (busy) {
		return exception;
	}
	busy = true;
	const int n = backtrace(frames, FRAMES + SKIP);
	uint64_t hash = UINT64_C(0xcbf29ce484222325);
	for (int i = SKIP; i < n && i < SKIP + 6; i++) {
		hash = (hash ^ (uint64_t)(uintptr_t)frames[i]) * UINT64_C(0x100000001b3);
	}
	unsigned times = 0;
	pthread_mutex_lock(&lock);
	unsigned i = 0;
	while (i < nplaces && places[i].hash != hash) {
		i++;
	}
	if (i < PLACES) {
		if (i == nplaces) {
			places[nplaces++].hash = hash;
		}
		times = ++places[i].times;
	}
	pthread_mutex_unlock(&lock);
	if (times == 1) {
		tell(exception, "throws");
		if (n > SKIP) {
			tell_callers(frames + SKIP, n - SKIP);
		}
	} else if (times == 10 || times == 100 || times == 1000) {
		char name[160];

		text_of(ask(exception, "name"), name, sizeof(name));
		say("throws %s for the %uth time from one place", name, times);
	}
	busy = false;
	return exception;
}

/* the one that ends the program */
static void
uncaught(id exception)
{
	if (!busy) {
		busy = true;
		tell(exception, "ENDS with an exception nobody catches,");
		busy = false;
	}
	if (last_before != NULL) {
		last_before(exception);
	}
}

static void __attribute__((constructor))
begin(void)
{
	struct stat st;

	out = open("/dev/null", O_WRONLY | O_CLOEXEC);
	file = open(FILE_NAME, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0666);
	if (file >= 0 && fstat(file, &st) == 0 && st.st_size > FILE_LIMIT) {
		(void)ftruncate(file, 0);
	}
	*(void **)&image_slide = dlsym(RTLD_DEFAULT, "_dyld_get_image_slide");
	before = objc_setExceptionPreprocessor(thrown);
	last_before = objc_setUncaughtExceptionHandler(uncaught);
	say("listens (v1), %s", file >= 0 ? "also in " FILE_NAME : "in the kernel's log only");
}
