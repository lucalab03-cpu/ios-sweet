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
 * Under the callers of an exception are the Objective-C methods they are in, and some of the code before the first of them (in the
 * file only, but for assetsd).
 *
 * Versions 2 and 3 (rounds 87 and 88). Round 86 had assetsd's text: "assetsd requires TCCPhotosService access", at every connection.
 * Round 87: its signature has that permission (com.apple.private.tcc.allow), and TCC answers no. The likely cause is the kernel's
 * (patch 0222: tccd could not give the extension that goes with a permission). In assetsd alone this library says what TCC answers
 * it; and should that still be no, the program's question about itself is answered yes, once it is found: it does not ask TCC but
 * an object of the photo library's own framework, in the one place of its code that asks for "7" and throws if the answer is not 0.
 *
 * Version 4 (round 89). Round 88: with 0222 TCC answers yes, assetsd stays, and Photos comes as far as its own Metal part, where it
 * ends: "Invalid parameter not satisfying: !PXPixelSizeAreaIsZero(roundedSize)", as -[PXGMetalTextureConverter _createTransparentTexture]
 * has a picture made into a texture and that picture has no size. In Photos that one texture, which is all transparent, is now made
 * from a transparent picture of ours, and what was there before is said.
 *
 * Version 5 (round 90). Round 89: the picture had a size (1x1) and ours went the same way. What has no size is the largest texture
 * the device allows: PhotosUICore reads it from the table that -[_MTLDevice limits] hands out, and the apps' driver left that
 * table empty. In Photos it is filled as it is first asked for, from the device's own answers (tools/metal2/sweet_limits.h, which the
 * driver itself has too since round 90: then nothing is left to do here). A picture that has no size still gets ours in its place.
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

#include "../metal2/sweet_limits.h"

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
static __thread bool to_file;   /* what is said now goes to the file only */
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
		if (out >= 0 && (!to_file || file < 0)) {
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

/* the method that begins last before an address, of the classes of its image; false: none near */
static bool
method_of(const void *at, char *to, size_t size)
{
	Dl_info where;
	unsigned classes = 0;
	uintptr_t nearest = 0;

	if (dladdr(at, &where) == 0 || where.dli_fname == NULL) {
		return false;
	}
	const char **names = objc_copyClassNamesForImage(where.dli_fname, &classes);
	for (unsigned i = 0; names != NULL && i < classes; i++) {
		Class class = (Class)objc_getClass(names[i]);

		for (unsigned meta = 0; class != NULL && meta < 2; meta++) {
			unsigned methods = 0;
			Method *list = class_copyMethodList(meta ? object_getClass((id)class) : class, &methods);

			for (unsigned m = 0; m < methods; m++) {
				const uintptr_t imp = (uintptr_t)method_getImplementation(list[m]);

				if (imp <= (uintptr_t)at && imp > nearest) {
					nearest = imp;
					snprintf(to, size, "%c[%s %s] + 0x%lx", meta ? '+' : '-', names[i], sel_getName(method_getName(list[m])),
					    (unsigned long)((uintptr_t)at - imp));
				}
			}
			free(list);
		}
	}
	free(names);
	return nearest != 0 && (uintptr_t)at - nearest < 0x8000;
}

/* the methods the first callers are in, and the code before some of them, for a disassembler */
static void
tell_methods(void *const *frames, int n)
{
	for (int i = 0; i < n && i < 7; i++) {
		char name[300];

		if (method_of(frames[i], name, sizeof(name))) {
			say("   caller %d in %s", i, name);
		}
	}
	if (strcmp(getprogname(), "contextstored") == 0) {      /* (it goes on, and throws a lot) */
		return;
	}
	const bool in_service = strcmp(getprogname(), "assetsd") == 0;
	to_file = !in_service;
	for (int i = 0; i < n && i < (in_service ? 3 : 6); i++) {
		const uint8_t *end = (const uint8_t *)((uintptr_t)frames[i] & ~UINT64_C(3)) + 32, *at = end - (i == 0 ? 640 : 384);

		/* (its text is there to be read: these are return addresses, far inside a function's image) */
		for (; at < end; at += 64) {
			char hex[2 * 64 + 1];

			for (unsigned b = 0; b < 64; b++) {
				snprintf(hex + 2 * b, 3, "%02x", at[b]);
			}
			say("   code %d %+ld %s", i, (long)(at - (const uint8_t *)frames[i]), hex);
		}
	}
	to_file = false;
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
			tell_methods(frames + SKIP, n - SKIP);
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

/* ---- assetsd's permission ---- */

typedef int (*preflight_fn)(CFStringRef service, CFDictionaryRef options);            /* 0 yes, 1 no, 2 not known */
typedef long (*own_fn)(id self, SEL what, int scope);                                  /* 0 yes */

static own_fn own_answer;
static unsigned yes_said;

static long
own_question(id self, SEL what, int scope)
{
	const long answer = own_answer(self, what, scope);

	if (answer != 0 && __atomic_fetch_add(&yes_said, 1, __ATOMIC_RELAXED) < 3) {
		say("its own permission (%d) answered %ld: taken as yes", scope, answer);
	}
	return 0;
}

/* the program in memory: its first and last byte, and its code */
static struct { uintptr_t from, to; const uint32_t *code, *code_end; } program;

static bool
in_it(uintptr_t at, size_t size)
{
	return at >= program.from && at < program.to && size <= program.to - at;
}

static int64_t
signed_bits(uint32_t word, unsigned at, unsigned bits)
{
	return (int64_t)((uint64_t)(word >> at) << (64 - bits)) >> (64 - bits);
}

/* the function a "bl" goes to; NULL: it is none, or leaves the program */
static const uint32_t *
called(const uint32_t *at)
{
	const uintptr_t to = (uintptr_t)at + (uintptr_t)(signed_bits(*at, 0, 26) * 4);

	return (*at & 0xfc000000) == 0x94000000 && in_it(to, 4 * sizeof(uint32_t)) ? (const uint32_t *)to : NULL;
}

/* what two instructions load into a register: "nop, ldr x, there" or "adrp x, page; ldr x, [x, #there]" */
static void *
loaded(const uint32_t *at, unsigned reg)
{
	uintptr_t from;

	if (at[0] == 0xd503201f && (at[1] & 0xff00001f) == (0x58000000 | reg)) {
		from = (uintptr_t)&at[1] + (uintptr_t)(signed_bits(at[1], 5, 19) * 4);
	} else if ((at[0] & 0x9f00001f) == (0x90000000 | reg) && (at[1] & 0xffc003ff) == (0xf9400000 | reg << 5 | reg)) {
		const int64_t pages = signed_bits(at[0], 5, 19) * 4 + ((at[0] >> 29) & 3);

		from = ((uintptr_t)at & ~(uintptr_t)4095) + (uintptr_t)(pages * 4096) + ((at[1] >> 10) & 0xfff) * 8;
	} else {
		return NULL;
	}
	return in_it(from, sizeof(void *)) && from % sizeof(void *) == 0 ? *(void **)from : NULL;
}

/*
 * The place: [[Class one] ask:7], and on if the answer is 0. ("mov w2, #7; bl; mov x20, x0; bl; cbnz x20", after "ldr x0, class; bl;
 * bl; mov x19, x0".) Found once in the code, or left alone. The two calls go to stubs that load the message's name into x1.
 */
static void
find_question(void)
{
	const uint32_t *place = NULL;
	unsigned places_found = 0;

	for (const uint32_t *w = program.code + 5; w != NULL && w + 5 <= program.code_end; w++) {
		if (w[0] == 0x528000e2 && w[2] == 0xaa0003f4 && (w[4] & 0xff00001f) == 0xb5000014 && w[-1] == 0xaa0003f3 &&
		    called(&w[1]) != NULL && called(&w[-3]) != NULL) {
			place = w;
			places_found++;
		}
	}
	if (places_found != 1) {
		say("the place that asks for its own permission was found %u times: left alone", places_found);
		return;
	}
	Class class = (Class)loaded(place - 5, 0);
	const SEL what = (SEL)loaded(called(&place[1]), 1), one = (SEL)loaded(called(&place[-3]), 1);
	Method method = class != NULL && what != NULL && one != NULL ? class_getInstanceMethod(class, what) : NULL;

	if (method == NULL) {
		say("the place that asks for its own permission does not read as expected: left alone");
		return;
	}
	own_answer = (own_fn)method_getImplementation(method);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	(void)method_setImplementation(method, (IMP)own_question);
	say("asks for its own permission by [[%s %s] %s7]", class_getName(class), sel_getName(one), sel_getName(what));
}

static void
in_program(void)
{
	const struct mach_header_64 *head = NULL;
	const struct mach_header *(*header)(uint32_t) = (const struct mach_header *(*)(uint32_t))dlsym(RTLD_DEFAULT, "_dyld_get_image_header");
	uint32_t (*count)(void) = (uint32_t (*)(void))dlsym(RTLD_DEFAULT, "_dyld_image_count");

	for (uint32_t i = 0; header != NULL && count != NULL && i < count() && head == NULL; i++) {
		const struct mach_header *h = header(i);

		if (h != NULL && h->filetype == MH_EXECUTE) {
			head = (const struct mach_header_64 *)h;
		}
	}
	if (head == NULL || image_slide == NULL) {
		say("the program's own image was not found");
		return;
	}
	const uintptr_t slide = (uintptr_t)image_slide((const struct mach_header *)head);
	const struct load_command *command = (const struct load_command *)(head + 1);
	program.from = (uintptr_t)head;
	for (uint32_t c = 0; c < head->ncmds; c++, command = (const struct load_command *)((const char *)command + command->cmdsize)) {
		const struct segment_command_64 *segment = (const struct segment_command_64 *)command;
		const struct section_64 *section = (const struct section_64 *)(segment + 1);

		if (command->cmd != LC_SEGMENT_64 || segment->initprot == 0) {
			continue;
		}
		if (segment->vmaddr + segment->filesize + slide > program.to) {
			program.to = segment->vmaddr + segment->filesize + slide;
		}
		for (uint32_t k = 0; k < segment->nsects; k++) {
			if (strncmp(segment->segname, "__TEXT", 16) == 0 && strncmp(section[k].sectname, "__text", 16) == 0) {
				program.code = (const uint32_t *)(section[k].addr + slide);
				program.code_end = program.code + section[k].size / sizeof(uint32_t);
			}
		}
	}
	if (program.code != NULL) {
		find_question();
	}
}

static void
tell_value(const char *what, CFTypeRef value)
{
	char text[200];

	if (value == NULL) {
		say("%s: not there", what);
	} else if (CFGetTypeID(value) == CFArrayGetTypeID()) {
		const CFIndex n = CFArrayGetCount((CFArrayRef)value);

		say("%s: %ld of them", what, (long)n);
		for (CFIndex i = 0; i < n && i < 16; i++) {
			text_of((id)CFArrayGetValueAtIndex((CFArrayRef)value, i), text, sizeof(text));
			say("   %s", text);
		}
	} else {
		text_of((id)value, text, sizeof(text));
		say("%s: %s", what, text);
	}
}

/* (a thread of its own: TCC's answer comes from another program) */
static void *
ask_permission(void *about)
{
	static const unsigned after[] = { 0, 1, 3, 8, 20 };
	const preflight_fn question = (preflight_fn)((void **)about)[0];
	const CFStringRef photos = (CFStringRef)((void **)about)[1];
	extern int csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);
	uint32_t flags = 0;
	const int failed = csops(getpid(), 0, &flags, sizeof(flags));

	say("its signature's flags are 0x%x%s", flags, failed ? " (not to be had)" : "");
	void *security = dlopen("/System/Library/Frameworks/Security.framework/Security", RTLD_LAZY);
	CFTypeRef (*self)(CFAllocatorRef) = security ? (CFTypeRef (*)(CFAllocatorRef))dlsym(security, "SecTaskCreateFromSelf") : NULL;
	CFTypeRef (*value)(CFTypeRef, CFStringRef, CFErrorRef *) =
	    security ? (CFTypeRef (*)(CFTypeRef, CFStringRef, CFErrorRef *))dlsym(security, "SecTaskCopyValueForEntitlement") : NULL;
	CFTypeRef task = self && value ? self(NULL) : NULL;
	static const char *const keys[] = { "com.apple.private.tcc.allow", "application-identifier", "platform-application" };
	for (unsigned i = 0; task != NULL && i < sizeof(keys) / sizeof(keys[0]); i++) {
		CFStringRef key = CFStringCreateWithCString(NULL, keys[i], kCFStringEncodingUTF8);
		CFErrorRef error = NULL;

		tell_value(keys[i], value(task, key, &error));
		if (error != NULL) {
			char text[200];

			text_of((id)error, text, sizeof(text));
			say("   %s", text);
		}
		CFRelease(key);
	}
	if (question == NULL || photos == NULL) {
		say("TCC cannot be asked");
		return NULL;
	}
	int last = -1;
	for (unsigned i = 0; i < sizeof(after) / sizeof(after[0]); i++) {
		sleep(after[i]);
		const int answer = question(photos, NULL);

		if (answer != last) {
			say("TCC says of its own Photos permission: %d (%s)", answer, answer == 0 ? "yes" : answer == 1 ? "no" : "not known");
		}
		last = answer;
	}
	return NULL;
}

static void
permission(void)
{
	void *tcc = dlopen("/System/Library/PrivateFrameworks/TCC.framework/TCC", RTLD_LAZY);
	pthread_t thread;

	if (tcc == NULL) {
		say("no TCC here");
		return;
	}
	const CFStringRef *service = (const CFStringRef *)dlsym(tcc, "kTCCServicePhotos");
	static const void *about[2];

	about[0] = dlsym(tcc, "TCCAccessPreflight");
	about[1] = service ? *service : NULL;
	in_program();
	if (pthread_create(&thread, NULL, ask_permission, about) == 0) {
		pthread_detach(thread);
	}
}

/* ---- the textures of Photos ---- */

#define CLEAR_SIDE 16           /* pixels of ours, each way */

typedef float quad __attribute__((vector_size(16)));
/* (what follows the picture is not known by type: every register an argument can be in is handed on as it came) */
typedef id (*texture_fn)(id self, SEL what, CFTypeRef picture, uintptr_t x3, uintptr_t x4, uintptr_t x5, uintptr_t x6, uintptr_t x7,
    quad q0, quad q1, quad q2, quad q3, quad q4, quad q5, quad q6, quad q7);

static texture_fn texture_before;
static unsigned pictures_said;

static struct {
	size_t (*width)(CFTypeRef), (*height)(CFTypeRef), (*bits)(CFTypeRef);
	uint32_t (*info)(CFTypeRef);
	CFTypeRef clear;        /* our picture */
} cg;

static void
make_clear(void)
{
	CFTypeRef (*named)(CFStringRef) = (CFTypeRef (*)(CFStringRef))dlsym(RTLD_DEFAULT, "CGColorSpaceCreateWithName");
	CFTypeRef (*context)(void *, size_t, size_t, size_t, size_t, CFTypeRef, uint32_t) =
	    (CFTypeRef (*)(void *, size_t, size_t, size_t, size_t, CFTypeRef, uint32_t))dlsym(RTLD_DEFAULT, "CGBitmapContextCreate");
	CFTypeRef (*picture)(CFTypeRef) = (CFTypeRef (*)(CFTypeRef))dlsym(RTLD_DEFAULT, "CGBitmapContextCreateImage");
	const CFStringRef *srgb = (const CFStringRef *)dlsym(RTLD_DEFAULT, "kCGColorSpaceSRGB");

	*(void **)&cg.width = dlsym(RTLD_DEFAULT, "CGImageGetWidth");
	*(void **)&cg.height = dlsym(RTLD_DEFAULT, "CGImageGetHeight");
	*(void **)&cg.bits = dlsym(RTLD_DEFAULT, "CGImageGetBitsPerPixel");
	*(void **)&cg.info = dlsym(RTLD_DEFAULT, "CGImageGetBitmapInfo");
	if (named == NULL || context == NULL || picture == NULL || srgb == NULL) {
		return;
	}
	const CFTypeRef space = named(*srgb);
	/* 8 bits a channel, alpha first and multiplied in, little-endian words: BGRA in memory; made of zeros */
	const CFTypeRef drawn = space ? context(NULL, CLEAR_SIDE, CLEAR_SIDE, 8, 0, space, 2 | 2 << 12) : NULL;

	cg.clear = drawn ? picture(drawn) : NULL;
	if (drawn != NULL) {
		CFRelease(drawn);
	}
	if (space != NULL) {
		CFRelease(space);
	}
}

static id
own_texture(id self, SEL what, CFTypeRef picture, uintptr_t x3, uintptr_t x4, uintptr_t x5, uintptr_t x6, uintptr_t x7,
    quad q0, quad q1, quad q2, quad q3, quad q4, quad q5, quad q6, quad q7)
{
	const size_t w = picture && cg.width ? cg.width(picture) : 0, h = picture && cg.height ? cg.height(picture) : 0;
	const bool ours = cg.clear != NULL && cg.width != NULL && cg.height != NULL && (w == 0 || h == 0);

	if (__atomic_load_n(&pictures_said, __ATOMIC_RELAXED) < 8 && __atomic_fetch_add(&pictures_said, 1, __ATOMIC_RELAXED) < 8) {
		say("a texture from a picture %p of %zux%zu, %zu bits, info 0x%x; then 0x%lx 0x%lx%s", picture, w, h,
		    picture && cg.bits ? cg.bits(picture) : 0, picture && cg.info ? cg.info(picture) : 0, (unsigned long)x3, (unsigned long)x4,
		    ours ? ": ours in its place" : "");
	}
	return texture_before(self, what, ours ? cg.clear : picture, x3, x4, x5, x6, x7, q0, q1, q2, q3, q4, q5, q6, q7);
}

/* false: the class is not there (yet) */
static bool
photos_texture(void)
{
	const Class class = (Class)objc_getClass("PXGMetalTextureConverter");

	if (class == NULL) {
		return false;
	}
	Method texture = class_getInstanceMethod(class, sel_registerName("createTextureFromCGImage:transform:options:"));
	if (texture == NULL) {
		say("its texture maker has other methods: left alone");
		return true;
	}
	make_clear();
	texture_before = (texture_fn)method_getImplementation(texture);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	(void)method_setImplementation(texture, (IMP)own_texture);
	say("its texture maker is watched (%s)", method_getTypeEncoding(texture) ? method_getTypeEncoding(texture) : "?");
	return true;
}

/* where PhotosUICore of 16.7.16 reads the largest 2D texture, two integers, and what this phone's GPU takes */
#define LARGEST_AT 132
#define LARGEST 16384

typedef void *(*limits_fn)(id self, SEL what);

static limits_fn limits_before;
static pthread_mutex_t limits_lock = PTHREAD_MUTEX_INITIALIZER;
static __thread bool in_limits;

/* a device's answer to the message of a limit's name; none from _MTLDevice's own methods, which read the table */
static bool
limit_of(void *device, const char *name, uint64_t *value)
{
	const Class base = (Class)objc_getClass("_MTLDevice"), class = object_getClass((id)device);
	const SEL sel = sel_registerName(name);

	if (!class_respondsToSelector(class, sel) || class_getMethodImplementation(class, sel) == class_getMethodImplementation(base, sel)) {
		return false;
	}
	*value = ((uint64_t (*)(id, SEL))objc_msgSend)((id)device, sel);
	return true;
}

static void
fill_limits(id device, uint8_t *table)
{
	const Class base = (Class)objc_getClass("_MTLDevice");
	const size_t all = class_getInstanceSize(base), at = (size_t)((uintptr_t)table - (uintptr_t)device);
	const Ivar ivar = class_getInstanceVariable(base, "_limits");
	const char *type = ivar != NULL && (size_t)ivar_getOffset(ivar) == at ? ivar_getTypeEncoding(ivar) : NULL;
	static char left[2048];
	uint32_t largest[2];
	size_t size = 0;

	if ((uintptr_t)table < (uintptr_t)device || at >= all || all - at < LARGEST_AT + sizeof(largest)) {
		say("the table of limits is not in the device (%zu of %zu): left alone", at, all);
		return;
	}
	const int filled = type != NULL ? sweet_limits_fill(table, all - at, type, limit_of, (void *)device, left, sizeof(left), &size) : -1;
	bool by_hand = false;

	memcpy(largest, table + LARGEST_AT, sizeof(largest));
	for (unsigned i = 0; i < 2; i++) {
		uint64_t value = 0;

		if (largest[i] == 0) {
			if (!limit_of((void *)device, i == 0 ? "maxTextureWidth2D" : "maxTextureHeight2D", &value) || value == 0 || value > LARGEST) {
				value = LARGEST;
			}
			largest[i] = (uint32_t)value;
			by_hand = true;
		}
	}
	if (by_hand) {
		memcpy(table + LARGEST_AT, largest, sizeof(largest));
	}
	say("the device's table of limits was empty: %d fields filled of %zu bytes; the largest texture is %ux%u%s", filled, size, largest[0],
	    largest[1], by_hand ? ", by hand" : "");
	say("   %s: %s", filled < 0 ? "its type" : "still zero", filled >= 0 ? left : type != NULL ? type : "(none)");
}

static void *
own_limits(id self, SEL what)
{
	static void *seen;      /* the table that needs no more looking at */
	uint8_t *const table = limits_before(self, what);

	if (table == NULL || in_limits || __atomic_load_n(&seen, __ATOMIC_ACQUIRE) == table) {
		return table;
	}
	in_limits = true;
	pthread_mutex_lock(&limits_lock);
	if (seen != table) {
		uint32_t largest[2];

		memcpy(largest, table + LARGEST_AT, sizeof(largest));
		if (largest[0] == 0 || largest[1] == 0) {
			fill_limits(self, table);
		}
		__atomic_store_n(&seen, table, __ATOMIC_RELEASE);
	}
	pthread_mutex_unlock(&limits_lock);
	in_limits = false;
	return table;
}

/* false: Metal is not there (yet) */
static bool
photos_limits(void)
{
	const Class class = (Class)objc_getClass("_MTLDevice");

	if (class == NULL) {
		return false;
	}
	Method limits = class_getInstanceMethod(class, sel_registerName("limits"));
	const char *type = limits != NULL ? method_getTypeEncoding(limits) : NULL;
	if (type == NULL || (type[0] != '^' && strncmp(type, "r^", 2) != 0)) {
		say("Metal's table of limits is not handed out as expected (%s): left alone", type != NULL ? type : "no such method");
		return true;
	}
	limits_before = (limits_fn)method_getImplementation(limits);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	(void)method_setImplementation(limits, (IMP)own_limits);
	say("the device's table of limits is looked at (%.60s)", type);
	return true;
}

/* true: both were found, now or before */
static bool
photos(void)
{
	static bool limits, texture;

	limits = limits || photos_limits();
	texture = texture || photos_texture();
	return limits && texture;
}

static void *
wait_for_photos(void *none)
{
	for (unsigned i = 0; i < 1000; i++) {
		usleep(10000);
		if (photos()) {
			return none;
		}
	}
	say("Metal or its texture maker never came");
	return none;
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
	say("listens (v5), %s", file >= 0 ? "also in " FILE_NAME : "in the kernel's log only");
	if (strcmp(getprogname(), "assetsd") == 0) {
		permission();
	}
	if (strcmp(getprogname(), "MobileSlideShow") == 0 || strcmp(getprogname(), "PhotosPosterProvider") == 0) {
		pthread_t thread;

		/* (as a rule both are there at once: the classes of all a program is linked with are known before any library begins) */
		if (!photos() && pthread_create(&thread, NULL, wait_for_photos, NULL) == 0) {
			pthread_detach(thread);
		}
	}
}
