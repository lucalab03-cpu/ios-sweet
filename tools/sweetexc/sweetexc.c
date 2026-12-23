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
 * Version 2 (round 87). Round 86 had assetsd's text: "assetsd requires TCCPhotosService access", at every connection, all day. On a
 * phone of Apple's that program has the permission by its signature (com.apple.private.tcc.allow). So, in assetsd alone: what its
 * signature says, what TCC answers it, which of TCC's questions the program itself asks; where the program asks for its own
 * permission and is told no, it is told yes, as the phone would be (nothing is changed for anybody else's). And under the callers
 * of an exception now the Objective-C methods they are in, with some of the program's code before the first two.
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
#include <sys/mman.h>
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

/* the methods the first callers are in; and in assetsd the code before two of them, for a disassembler */
static void
tell_methods(void *const *frames, int n)
{
	for (int i = 0; i < n && i < 7; i++) {
		char name[300];

		if (method_of(frames[i], name, sizeof(name))) {
			say("   caller %d in %s", i, name);
		}
	}
	if (strcmp(getprogname(), "assetsd") != 0) {
		return;
	}
	for (int i = 0; i < n && i < 3; i++) {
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

typedef struct { uint32_t val[8]; } token_t;            /* (audit_token_t: passed by its address; val[5] is the program's number) */
typedef int (*preflight_fn)(CFStringRef service, CFDictionaryRef options);            /* 0 yes, 1 no, 2 not known */
typedef int (*preflight_token_fn)(CFStringRef service, token_t token, CFDictionaryRef options);
typedef Boolean (*check_token_fn)(CFStringRef service, token_t token, CFDictionaryRef options);

static struct { const char *name; void *own, *in_place; unsigned used; } questions[] = {
	{ "TCCAccessPreflight" }, { "TCCAccessPreflightWithAuditToken" }, { "TCCAccessCheckAuditToken" }, { "TCCAccessRequest" },
	{ "TCCAccessRestricted" }, { "TCCAccessCopyInformation" },
};
static CFStringRef photos;                              /* kTCCServicePhotos */
static unsigned yes_said;

static bool
own_photos(CFStringRef service, const token_t *token)
{
	return photos != NULL && service != NULL && CFEqual(service, photos) && (token == NULL || token->val[5] == (uint32_t)getpid());
}

static void
taken_as_yes(const char *question, int answer)
{
	if (__atomic_fetch_add(&yes_said, 1, __ATOMIC_RELAXED) < 3) {
		say("%s for its own Photos permission answered %d: taken as yes", question, answer);
	}
}

static int
preflight(CFStringRef service, CFDictionaryRef options)
{
	const int answer = ((preflight_fn)questions[0].own)(service, options);

	if (answer != 0 && own_photos(service, NULL)) {
		taken_as_yes(questions[0].name, answer);
		return 0;
	}
	return answer;
}

static int
preflight_token(CFStringRef service, token_t token, CFDictionaryRef options)
{
	const int answer = ((preflight_token_fn)questions[1].own)(service, token, options);

	if (answer != 0 && own_photos(service, &token)) {
		taken_as_yes(questions[1].name, answer);
		return 0;
	}
	return answer;
}

static Boolean
check_token(CFStringRef service, token_t token, CFDictionaryRef options)
{
	const Boolean answer = ((check_token_fn)questions[2].own)(service, token, options);

	if (!answer && own_photos(service, &token)) {
		taken_as_yes(questions[2].name, answer);
		return true;
	}
	return answer;
}

/* the program's own table of what it calls elsewhere: which of the questions are in it, and ours in the place of three */
static void
in_program(void)
{
	const struct mach_header_64 *program = NULL;
	const struct mach_header *(*header)(uint32_t) = (const struct mach_header *(*)(uint32_t))dlsym(RTLD_DEFAULT, "_dyld_get_image_header");
	uint32_t (*count)(void) = (uint32_t (*)(void))dlsym(RTLD_DEFAULT, "_dyld_image_count");
	const size_t page = (size_t)getpagesize();

	for (uint32_t i = 0; header != NULL && count != NULL && i < count() && program == NULL; i++) {
		const struct mach_header *h = header(i);

		if (h != NULL && h->filetype == MH_EXECUTE) {
			program = (const struct mach_header_64 *)h;
		}
	}
	if (program == NULL || image_slide == NULL) {
		say("the program's own image was not found");
		return;
	}
	const intptr_t slide = image_slide((const struct mach_header *)program);
	const struct load_command *command = (const struct load_command *)(program + 1);
	for (uint32_t c = 0; c < program->ncmds; c++, command = (const struct load_command *)((const char *)command + command->cmdsize)) {
		const struct segment_command_64 *segment = (const struct segment_command_64 *)command;

		if (command->cmd != LC_SEGMENT_64 || strncmp(segment->segname, "__DATA", 6) != 0) {
			continue;
		}
		const struct section_64 *section = (const struct section_64 *)(segment + 1);
		for (uint32_t k = 0; k < segment->nsects; k++) {
			if (strncmp(section[k].sectname, "__got", 16) != 0 && strncmp(section[k].sectname, "__auth_got", 16) != 0 &&
			    strncmp(section[k].sectname, "__la_symbol_ptr", 16) != 0) {
				continue;
			}
			void **slot = (void **)(section[k].addr + slide);
			for (size_t n = 0; n < section[k].size / sizeof(void *); n++) {
				for (unsigned q = 0; q < sizeof(questions) / sizeof(questions[0]); q++) {
					if (questions[q].own == NULL || slot[n] != questions[q].own) {
						continue;
					}
					questions[q].used++;
					if (questions[q].in_place == NULL) {
						continue;
					}
					void *base = (void *)((uintptr_t)&slot[n] & ~(page - 1));
					if (mprotect(base, page, PROT_READ | PROT_WRITE) != 0) {
						say("its table of calls cannot be written");
						continue;
					}
					slot[n] = questions[q].in_place;
					if (strcmp(segment->segname, "__DATA") != 0) {
						(void)mprotect(base, page, PROT_READ);
					}
				}
			}
		}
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
ask_permission(void *nothing)
{
	static const unsigned after[] = { 0, 1, 3, 8, 20 };
	const preflight_fn question = (preflight_fn)questions[0].own;
	extern int csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);
	uint32_t flags = 0;
	const int failed = csops(getpid(), 0, &flags, sizeof(flags));

	(void)nothing;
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
	for (unsigned q = 0; q < sizeof(questions) / sizeof(questions[0]); q++) {
		questions[q].own = dlsym(tcc, questions[q].name);
	}
	questions[0].in_place = (void *)preflight;
	questions[1].in_place = (void *)preflight_token;
	questions[2].in_place = (void *)check_token;
	const CFStringRef *service = (const CFStringRef *)dlsym(tcc, "kTCCServicePhotos");
	photos = service ? *service : NULL;
	in_program();
	for (unsigned q = 0; q < sizeof(questions) / sizeof(questions[0]); q++) {
		if (questions[q].own == NULL || questions[q].used != 0) {
			say("%s: %s", questions[q].name, questions[q].own ? "asked by the program itself" : "not in TCC");
		}
	}
	if (pthread_create(&thread, NULL, ask_permission, NULL) == 0) {
		pthread_detach(thread);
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
	say("listens (v2), %s", file >= 0 ? "also in " FILE_NAME : "in the kernel's log only");
	if (strcmp(getprogname(), "assetsd") == 0) {
		permission();
	}
}
