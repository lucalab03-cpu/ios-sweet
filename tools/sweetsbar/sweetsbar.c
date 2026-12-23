/*
 * sweetsbar.dylib: SpringBoard's status bar at native 720x1604 (air27, 2026-12-16, v2).
 *
 * At 720x1604 (360x802 points @2) UIKit has no visual provider for the status bar: in SpringBoard
 * +[_UIStatusBarVisualProvider_iOS visualProviderSubclassForScreen:visualProviderInfo:] asks Phone, Phone asks Split,
 * and all give Nil (v1, air_fetch39), so _UIStatusBar takes _UIStatusBarVisualProvider_Fallback: the red
 * rdar:45025538 bar. The kernel puts this library into SpringBoard alone (boot-arg
 * sweetenv=SpringBoard:DYLD_INSERT_LIBRARIES=/usr/local/lib/sweetsbar.dylib, patch 0162; dyld takes it in a platform
 * binary since 0153). In any other program it does nothing.
 *
 * What it changes comes from /var/sweet/sbar.args, read when SpringBoard starts (lines; '#' starts a comment):
 *   force=CLASS              a *StatusBarVisualProvider* class: every wrapped method named *isualProvider* that gives
 *                            a Class gives CLASS instead (each change logged);
 *   set=CLASS.SELECTOR=VALUE a method without arguments of a *StatusBar* class (class method if there is one, else
 *                            instance method) gives VALUE from now on: a number for double, BOOL and integer results,
 *                            "W,H" for CGSize and CGPoint. A method the class inherits is added to the class only.
 * No file, nothing changed: it only looks. If 3 SpringBoards in a row die within 60 s with the same sbar.args, the
 * next ones change nothing (safe mode, logged) until sbar.args changes: /var/tmp/sweetsbar.state keeps the count.
 *
 * What it writes, to /var/tmp/sweetsbar.log (the outbox takes /var/tmp/sweet*; v1's log is emptied once):
 *   - first run of v2 only: each class named *StatusBarVisualProvider* in UIKitCore, SpringBoard and the frameworks
 *     named *Status* or *SpringBoard*: superclass, own class methods with types, own instance methods by name;
 *   - the first calls of those class methods, of every method named *isualProvider* of a class named *StatusBar* (and
 *     of UIApplication, UIScreen, UIWindowScene, SpringBoard), and of the providers' init and setupInContainerView::
 *     receiver, arguments and result, nested calls indented. Objects are shown by class name, except strings, numbers,
 *     NSNull and screens; collections by class, count and the first keys or items. v1 sent -description to
 *     collections: a dictionary of _UIStatusBarDisplayItemState recursed until SpringBoard's main stack ran out
 *     (air_fetch39, 36 crashes). Nothing here sends -description to anything but those leaf classes.
 *   - 20 and 60 s after launch: the main screen (bounds, nativeBounds, scale, _referenceBounds, ...), and for each
 *     visual provider seen (up to 4, held weakly) its class constants (height, nativeDisplayWidth, notchSize, ...),
 *     its geometry (referenceWidth, notchRect, centering insets, ...) and its status bar's frame; the "set=" values
 *     with the ones they replaced; at 20 s MobileGestalt's ArtworkDeviceSubType, main-screen-* and a few more;
 *   - 20, 60 and 180 s: the calls of each wrapped method.
 * Only methods that take and give pointers and integers are wrapped; doubles and structs are listed and left alone.
 *
 * SpringBoard's own frame rate requests (air58, 2026-12-23; idea and which methods: Scion-Project/scion-kernel,
 * userland/src/inject_sb.c's sb_fps for iOS 16.5 and tools/ios27/metal/sbfps.m for iOS 27; written anew here). SpringBoard
 * asks CoreAnimation for 20 to 30 frames a second in some of its animations (the page dots and search pill that follow
 * every slide of the home screen: 20..30), which saves power on an iPhone and is a visible stutter on this 60 Hz panel.
 * A CAFrameRateRange whose most is under 60 gets 60 as its most and preferred rate, one that prefers less than 60 prefers
 * 60, setPreferredFramesPerSecond: under 60 becomes 60; in SpringBoard only. A method whose types are not the expected ones
 * is left alone and logged. Off: the line "fps=0" in sbar.args. Log lines "fps:": what was replaced, each distinct request
 * with the first caller, the counts at 20, 60 and 180 s; also in /var/tmp/sweetair-fps.log.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <os/lock.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef LOG_PATH
#define LOG_PATH        "/var/tmp/sweetsbar.log"
#endif
#ifndef ARGS_PATH
#define ARGS_PATH       "/var/sweet/sbar.args"
#endif
/* the "fps:" lines once more: this name comes early in the outbox, which ends at 32 MB */
#ifndef FPS_LOG_PATH
#define FPS_LOG_PATH    "/var/tmp/sweetair-fps.log"
#endif
#define FPS_LOG_LIMIT   (512u << 10)    /* bytes; a longer one starts anew */
#ifndef STATE_PATH
#define STATE_PATH      "/var/tmp/sweetsbar.state"
#endif
#define HEADER          "===== sweetsbar v2: "
#define MAX_WRAPS       1500
#define CALLS_LOGGED    6               /* calls logged for each wrapped method; the rest are only counted */
#define LOG_LIMIT       (4u << 20)      /* bytes one SpringBoard may write to the file */
#define CONSOLE_LIMIT   (64u << 10)     /* ... and to the console, when the file cannot be opened */
#define MAX_SETS        16
#define MAX_PROVIDERS   4               /* visual providers remembered (weakly) for the dumps */
#define SAFE_AFTER      3               /* SpringBoards in a row that died young with the same sbar.args */
#define YOUNG           60              /* seconds: a SpringBoard that lives this long was not killed by them */

struct wrap {
	SEL sel;
	const char *holder;             /* the class that holds the method */
	char kind;                      /* '+' class method, '-' instance method */
	char ret;                       /* result type, one letter */
	char arg[4];                    /* argument types, one letter each */
	unsigned nargs;
	int force;                      /* gives a Class and is named *isualProvider* */
	int watch;                      /* -[_UIStatusBar visualProvider]: its results are remembered */
	IMP orig;
	uint32_t calls;
};

struct pair { double a, b; };           /* CGSize, CGPoint: d0-d1 */
struct quad { double a, b, c, d; };     /* CGRect, UIEdgeInsets, NSDirectionalEdgeInsets: d0-d3 */

struct setting {
	char cls[128], sel[96], text[64];
	double value[2];
	unsigned nvalues;
	/* filled when applied */
	Class target;                   /* the class, never the metaclass */
	char kind;                      /* '+' or '-' */
	char ret;                       /* 'd', 'B', 'q', 'Q', 'i', 'I', or 'p' for a pair */
	IMP before;                     /* what the method was (own) or what the class inherited */
};

static struct wrap wraps[MAX_WRAPS];
static unsigned nwraps;
static struct setting settings[MAX_SETS];
static unsigned nsettings;
static int log_fd = -1;
static int listing;                     /* 1: the log was new or v1's: list the classes this time */
static uint64_t log_bytes, log_limit = LOG_LIMIT;
static struct timespec started;
static Class forced;
static uint32_t args_hash;              /* FNV-1a of sbar.args; 0 without one */
static int safe;
static id providers[MAX_PROVIDERS];     /* weak: only through store_weak and objc_loadWeak */
static id last_provider;                /* compared, never messaged */
static unsigned next_provider;
static id (*store_weak)(id *, id);      /* objc_storeWeakOrNil: nil for an object being deallocated */
static __thread int t_depth;            /* wrapped calls under way on this thread (indent) */
static __thread int t_busy;             /* > 0 while this library reads objects itself: nothing logged */
static int fps_fd = -1;
static int fps_on = 1;                  /* SpringBoard's frame rate requests under 60 raised to 60 (sbar.args "fps=0": no) */

static double
since_start(void)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)(now.tv_sec - started.tv_sec) + (double)(now.tv_nsec - started.tv_nsec) / 1e9;
}

/* snprintf at buf + *used, never past size - 1, the text always ended */
static void __attribute__((format(printf, 4, 5)))
append(char *buf, size_t size, size_t *used, const char *format, ...)
{
	va_list ap;
	int n;

	if (*used + 1 >= size) {
		return;
	}
	va_start(ap, format);
	n = vsnprintf(buf + *used, size - *used, format, ap);
	va_end(ap);
	if (n > 0) {
		*used += (size_t)n < size - *used ? (size_t)n : size - *used - 1;
	}
}

static void __attribute__((format(printf, 1, 2)))
say(const char *format, ...)
{
	char line[2048];
	size_t used = 0, room = sizeof(line) - 1;       /* the last byte is for the newline */
	va_list ap;
	int n;

	if (log_fd < 0) {
		return;
	}
	append(line, room, &used, "%8.3f %s %*s", since_start(), pthread_main_np() ? "main" : "thr ",
	    2 * (t_depth < 8 ? t_depth : 8), "");
	va_start(ap, format);
	n = vsnprintf(line + used, room - used, format, ap);
	va_end(ap);
	if (n > 0) {
		used += (size_t)n < room - used ? (size_t)n : room - used - 1;
	}
	line[used++] = '\n';
	if (__atomic_add_fetch(&log_bytes, used, __ATOMIC_RELAXED) <= log_limit) {
		(void)write(log_fd, line, used);
	}
	if (fps_fd >= 0 && strncmp(format, "fps:", 4) == 0) {
		(void)write(fps_fd, line, used);
	}
}

/* line ends and runs of spaces become one space (a screen's description can span lines) */
static void
squeeze(char *text)
{
	char *to = text;

	for (const char *from = text; *from != '\0'; from++) {
		char c = (*from == '\n' || *from == '\r' || *from == '\t') ? ' ' : *from;

		if (c == ' ' && to > text && to[-1] == ' ') {
			continue;
		}
		*to++ = c;
	}
	*to = '\0';
}

/* the runtime's answer, without sending the object a message */
static int
is_a(id object, const char *class_name)
{
	Class target = (Class)objc_getClass(class_name);

	for (Class c = object_getClass(object); c != Nil && target != Nil; c = class_getSuperclass(c)) {
		if (c == target) {
			return 1;
		}
	}
	return 0;
}

/* a message without arguments that gives an object, sent only if the class answers it */
static id
send(id object, const char *name)
{
	SEL sel = sel_registerName(name);

	if (object == nil || !class_respondsToSelector(object_getClass(object), sel)) {
		return nil;
	}
	return ((id (*)(id, SEL))objc_msgSend)(object, sel);
}

/*
 * Strings, numbers, NSNull and screens are read; any other object is its class name and address. Leaf classes only:
 * their -description never describes other objects.
 */
static void
describe_leaf(char *out, size_t size, id object)
{
	static const char *const readable[] = { "NSNumber", "NSValue", "NSNull", "UIScreen" };

	if (object == nil) {
		snprintf(out, size, "nil");
		return;
	}
	if (object_isClass(object)) {
		snprintf(out, size, "class %s", class_getName((Class)object));
		return;
	}
	if (is_a(object, "NSString")) {
		SEL sel = sel_registerName("UTF8String");
		const char *utf8 = class_respondsToSelector(object_getClass(object), sel) ?
		    ((const char *(*)(id, SEL))objc_msgSend)(object, sel) : NULL;

		snprintf(out, size, "\"%s\"", utf8 != NULL ? utf8 : "?");
		squeeze(out);
		return;
	}
	for (unsigned i = 0; i < sizeof(readable) / sizeof(readable[0]); i++) {
		if (is_a(object, readable[i])) {
			id text = send(object, "description");
			const char *utf8 = text != nil ?
			    ((const char *(*)(id, SEL))objc_msgSend)(text, sel_registerName("UTF8String")) : NULL;

			snprintf(out, size, "%s", utf8 != NULL ? utf8 : "?");
			squeeze(out);
			return;
		}
	}
	snprintf(out, size, "<%s %p>", object_getClassName(object), (void *)object);
}

/* class, count and the first keys (with their values' leaf form) or items: never the collection's -description */
static void
describe_collection(char *out, size_t size, id object, int dictionary)
{
	SEL count_sel = sel_registerName("count"), index_sel = sel_registerName("objectAtIndex:");
	SEL key_sel = sel_registerName("objectForKey:");
	Class cls = object_getClass(object);
	unsigned long count = class_respondsToSelector(cls, count_sel) ?
	    ((unsigned long (*)(id, SEL))objc_msgSend)(object, count_sel) : 0;
	id list = dictionary ? send(object, "allKeys") : is_a(object, "NSArray") ? object : send(object, "allObjects");
	size_t used = 0;
	char one[160], two[160];

	append(out, size, &used, "<%s %lu", object_getClassName(object), count);
	if (list != nil && class_respondsToSelector(object_getClass(list), index_sel)) {
		for (unsigned long i = 0; i < count && i < 8; i++) {
			id item = ((id (*)(id, SEL, unsigned long))objc_msgSend)(list, index_sel, i);

			describe_leaf(one, sizeof(one), item);
			if (dictionary && class_respondsToSelector(cls, key_sel)) {
				describe_leaf(two, sizeof(two), ((id (*)(id, SEL, id))objc_msgSend)(object, key_sel, item));
				append(out, size, &used, "%s %s=%s", i > 0 ? "," : ":", one, two);
			} else {
				append(out, size, &used, "%s %s", i > 0 ? "," : ":", one);
			}
		}
	}
	append(out, size, &used, "%s>", count > 8 ? ", ..." : "");
}

static void
describe_object(char *out, size_t size, id object)
{
	if (object != nil && !object_isClass(object)) {
		if (is_a(object, "NSDictionary")) {
			describe_collection(out, size, object, 1);
			return;
		}
		if (is_a(object, "NSArray") || is_a(object, "NSSet") || is_a(object, "NSOrderedSet")) {
			describe_collection(out, size, object, 0);
			return;
		}
	}
	describe_leaf(out, size, object);
}

static void
describe(char *out, size_t size, char type, uintptr_t value)
{
	switch (type) {
	case '@':
		describe_object(out, size, (id)value);
		break;
	case '#':
		if (value != 0) {
			snprintf(out, size, "class %s", class_getName((Class)value));
		} else {
			snprintf(out, size, "Nil");
		}
		break;
	case ':':
		snprintf(out, size, "@selector(%s)", value != 0 ? sel_getName((SEL)value) : "null");
		break;
	case 'B':
	case 'c':
		snprintf(out, size, "%d", (int)(signed char)value);
		break;
	case 'C':
		snprintf(out, size, "%u", (unsigned)(unsigned char)value);
		break;
	case 's':
		snprintf(out, size, "%d", (int)(short)value);
		break;
	case 'S':
		snprintf(out, size, "%u", (unsigned)(unsigned short)value);
		break;
	case 'i':
	case 'l':
		snprintf(out, size, "%d", (int)value);
		break;
	case 'I':
	case 'L':
		snprintf(out, size, "%u", (unsigned)value);
		break;
	case 'q':
		snprintf(out, size, "%lld", (long long)value);
		break;
	case 'Q':
		snprintf(out, size, "%llu", (unsigned long long)value);
		break;
	default:
		snprintf(out, size, "0x%lx", (unsigned long)value);
		break;
	}
}

/* the first letter of a type, past the qualifiers (const, in, out, ...) */
static char
letter(const char *type)
{
	while (type != NULL && *type != '\0' && strchr("rnNoORVA", *type) != NULL) {
		type++;
	}
	return type != NULL ? *type : '\0';
}

/* the logging of a call is kept out of wrapped(), so that a call that is not logged costs little stack */
static void __attribute__((noinline))
log_call(const struct wrap *w, id self, const uintptr_t *args, uint32_t n)
{
	char text[1600], one[500];
	size_t used = 0;

	t_busy++;
	append(text, sizeof(text), &used, "%c[%s %s]", w->kind, w->holder, sel_getName(w->sel));
	if (w->kind == '+' && strcmp(class_getName((Class)self), w->holder) != 0) {
		append(text, sizeof(text), &used, " on %s", class_getName((Class)self));
	} else if (w->kind == '-') {
		append(text, sizeof(text), &used, " on <%s %p>", object_getClassName(self), (void *)self);
	}
	append(text, sizeof(text), &used, " (");
	for (unsigned i = 0; i < w->nargs; i++) {
		describe(one, sizeof(one), w->arg[i], args[i]);
		append(text, sizeof(text), &used, "%s%s", i > 0 ? ", " : "", one);
	}
	append(text, sizeof(text), &used, ") #%u", n);
	t_busy--;
	say("%s", text);
}

static void __attribute__((noinline))
log_result(const struct wrap *w, uintptr_t result, uint32_t n)
{
	char one[500];

	t_busy++;
	if (w->ret == 'v') {
		snprintf(one, sizeof(one), "void");
	} else {
		describe(one, sizeof(one), w->ret, result);
	}
	t_busy--;
	say("  -> %s   (%c[%s %s] #%u)", one, w->kind, w->holder, sel_getName(w->sel), n);
}

static void __attribute__((noinline))
log_force(const struct wrap *w, uintptr_t result)
{
	static uint32_t changes;

	if (__atomic_add_fetch(&changes, 1, __ATOMIC_RELAXED) <= 50) {
		say("force: %c[%s %s] gave %s, gives %s", w->kind, w->holder, sel_getName(w->sel),
		    result != 0 ? class_getName((Class)result) : "Nil", class_getName(forced));
	}
}

/* -[_UIStatusBar visualProvider] gave this: remember it weakly for the dumps (the main thread asks, in practice) */
static void __attribute__((noinline))
note_provider(id provider)
{
	static uint32_t notes;

	if (store_weak == NULL || provider == last_provider) {
		return;
	}
	last_provider = provider;
	for (unsigned i = 0; i < MAX_PROVIDERS; i++) {
		if (providers[i] == provider) {
			return;
		}
	}
	store_weak(&providers[next_provider], provider);
	next_provider = (next_provider + 1) % MAX_PROVIDERS;
	if (__atomic_add_fetch(&notes, 1, __ATOMIC_RELAXED) <= 20) {
		say("provider: <%s %p> in use", object_getClassName(provider), (void *)provider);
	}
}

static uintptr_t
wrapped(struct wrap *w, id self, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
	uint32_t n = __atomic_add_fetch(&w->calls, 1, __ATOMIC_RELAXED);
	int logged = n <= CALLS_LOGGED && t_busy == 0 && log_fd >= 0;
	uintptr_t result;

	if (logged) {
		const uintptr_t args[4] = { a0, a1, a2, a3 };

		log_call(w, self, args, n);
	}
	t_depth++;
	result = ((uintptr_t (*)(id, SEL, uintptr_t, uintptr_t, uintptr_t, uintptr_t))w->orig)(self, w->sel, a0, a1, a2,
	    a3);
	t_depth--;
	if (w->force && forced != Nil && result != (uintptr_t)forced) {
		log_force(w, result);
		result = (uintptr_t)forced;
	}
	if (w->watch && result != 0) {
		note_provider((id)result);
	}
	if (logged) {
		log_result(w, result, n);
	}
	return result;
}

/*
 * Puts wrapped() in front of the method when its arguments and result are pointers or integers (x0-x5 and x0 on
 * arm64, whatever their number), else leaves it. Each wrapped method gets its own block, so a call to the
 * superclass's method of the same name reaches the superclass's original.
 */
static const char *
wrap(Method method, const char *holder, char kind, int named)
{
	static const char *const never[] = { "load", "initialize", "alloc", "allocWithZone:", "new", "class",
		"superclass", "description", "debugDescription", "respondsToSelector:", "conformsToProtocol:",
		"instancesRespondToSelector:", "resolveClassMethod:", "resolveInstanceMethod:", "dealloc", "retain",
		"release", "autorelease", "retainCount", "hash", "isEqual:", "copy", "mutableCopy", "copyWithZone:",
		"mutableCopyWithZone:", "methodSignatureForSelector:", "forwardingTargetForSelector:",
		"forwardInvocation:", "_tryRetain", "_isDeallocating", "allowsWeakReference", "retainWeakReference" };
	const char *name = sel_getName(method_getName(method));
	unsigned nargs = method_getNumberOfArguments(method);
	struct wrap *w;
	char *type;

	if (name[0] == '.') {
		return "left (runtime's)";
	}
	for (unsigned i = 0; i < sizeof(never) / sizeof(never[0]); i++) {
		if (strcmp(name, never[i]) == 0) {
			return "left (NSObject's)";
		}
	}
	if (nargs < 2 || nargs > 6) {
		return "left (arguments)";
	}
	if (method_getImplementation(method) == (IMP)_objc_msgForward) {
		return "left (forwarded)";
	}
	if (nwraps >= MAX_WRAPS) {
		return "left (table full)";
	}
	w = &wraps[nwraps];
	memset(w, 0, sizeof(*w));
	type = method_copyReturnType(method);
	w->ret = letter(type);
	free(type);
	if (w->ret == '\0' || strchr("v@#:BcCsSiIlLqQ^*", w->ret) == NULL) {
		return "left (result type)";
	}
	for (unsigned i = 2; i < nargs; i++) {
		type = method_copyArgumentType(method, i);
		w->arg[i - 2] = letter(type);
		free(type);
		if (w->arg[i - 2] == '\0' || strchr("@#:BcCsSiIlLqQ^*", w->arg[i - 2]) == NULL) {
			return "left (argument type)";
		}
	}
	w->nargs = nargs - 2;
	w->sel = method_getName(method);
	w->holder = holder;
	w->kind = kind;
	w->force = named && w->ret == '#';
	w->watch = kind == '-' && w->ret == '@' && strcmp(name, "visualProvider") == 0 &&
	    strcmp(holder, "_UIStatusBar") == 0;
	w->orig = method_getImplementation(method);     /* before the swap: a call in between finds it */
	nwraps++;
	{
		uintptr_t (^block)(id, uintptr_t, uintptr_t, uintptr_t, uintptr_t) =
		    ^uintptr_t (id self, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3) {
			return wrapped(w, self, a0, a1, a2, a3);
		};

		method_setImplementation(method, imp_implementationWithBlock((id)(void *)block));
	}
	return w->force ? "wrapped, can be forced" : "wrapped";
}

static void
look_at_class(Class cls, const char *image)
{
	static const char *const provider_too[] = { "init", "setupInContainerView:" };
	const char *name = class_getName(cls);
	const char *image_name = strrchr(image, '/') != NULL ? strrchr(image, '/') + 1 : image;
	int provider = strstr(name, "StatusBarVisualProvider") != NULL;
	unsigned count = 0;
	Method *methods;
	char names[200];
	size_t used = 0;

	if (provider && listing) {
		Class parent = class_getSuperclass(cls);

		say("class %s : %s (%s)", name, parent != Nil ? class_getName(parent) : "-", image_name);
	}
	methods = class_copyMethodList(object_getClass((id)cls), &count);
	for (unsigned i = 0; i < count; i++) {
		const char *sel = sel_getName(method_getName(methods[i]));
		const char *types = method_getTypeEncoding(methods[i]);
		int named = strstr(sel, "isualProvider") != NULL;

		if (provider || named) {
			const char *how = wrap(methods[i], name, '+', named);

			if (!listing) {
				continue;
			}
			if (provider) {
				say("  +%s  %s  %s", sel, types != NULL ? types : "?", how);
			} else {
				say("%s (%s): +%s  %s  %s", name, image_name, sel, types != NULL ? types : "?", how);
			}
		}
	}
	free(methods);
	methods = class_copyMethodList(cls, &count);
	if (provider && listing) {
		say("  %u instance methods:", count);
	}
	names[0] = '\0';
	for (unsigned i = 0; i < count; i++) {
		const char *sel = sel_getName(method_getName(methods[i]));
		const char *types = method_getTypeEncoding(methods[i]);
		int also = 0;

		for (unsigned k = 0; provider && k < sizeof(provider_too) / sizeof(provider_too[0]); k++) {
			also |= strcmp(sel, provider_too[k]) == 0;
		}
		if (strstr(sel, "isualProvider") != NULL || also) {
			const char *how = wrap(methods[i], name, '-', !also);

			if (listing) {
				say("%s%s (%s): -%s  %s  %s", provider ? "  " : "", name, image_name, sel,
				    types != NULL ? types : "?", how);
			}
		} else if (provider && listing) {
			if (used > 0 && used + strlen(sel) + 1 > 180) {
				say("    %s", names);
				used = 0;
				names[0] = '\0';
			}
			append(names, sizeof(names), &used, "%s%s", used > 0 ? " " : "", sel);
		}
	}
	if (used > 0) {
		say("    %s", names);
	}
	free(methods);
}

static int
image_wanted(const char *path, const struct mach_header *header)
{
	return header->filetype == MH_EXECUTE || strstr(path, "/UIKitCore") != NULL || strstr(path, "Status") != NULL ||
	       strstr(path, "SpringBoard") != NULL;
}

static void
scan(void)
{
	static const char *const also[] = { "UIApplication", "UIScreen", "UIWindowScene", "SpringBoard" };
	unsigned classes = 0, images = 0;

	for (uint32_t i = 0; i < _dyld_image_count(); i++) {
		const char *path = _dyld_get_image_name(i);
		const struct mach_header *header = _dyld_get_image_header(i);
		const char **names;
		unsigned count = 0;

		if (path == NULL || header == NULL || !image_wanted(path, header)) {
			continue;
		}
		images++;
		names = objc_copyClassNamesForImage(path, &count);
		for (unsigned k = 0; names != NULL && k < count; k++) {
			Class cls;

			/* Swift's own classes (mangled names) are not realized this early */
			if (strncmp(names[k], "_Tt", 3) == 0 || strstr(names[k], "StatusBar") == NULL) {
				continue;
			}
			cls = (Class)objc_getClass(names[k]);
			if (cls != Nil) {
				look_at_class(cls, path);
				classes++;
			}
		}
		free(names);
	}
	for (unsigned i = 0; i < sizeof(also) / sizeof(also[0]); i++) {
		Class cls = (Class)objc_getClass(also[i]);

		if (cls != Nil) {
			look_at_class(cls, class_getImageName(cls) != NULL ? class_getImageName(cls) : "?");
		}
	}
	say("looked at %u classes named *StatusBar* in %u images, wrapped %u methods%s", classes, images, nwraps,
	    listing ? "" : " (listed in the first run after v1's log)");
}

/* "720" or "100,30" */
static int
parse_values(const char *text, double *values, unsigned *count)
{
	char *end;

	*count = 0;
	while (*count < 2) {
		values[*count] = strtod(text, &end);
		if (end == text) {
			return 0;
		}
		(*count)++;
		end += strspn(end, " \t");
		if (*end == '\0') {
			return 1;
		}
		if (*end != ',') {
			return 0;
		}
		text = end + 1;
	}
	return 0;
}

static void
read_args(void)
{
	char text[4096], *line, *next = NULL;
	int fd = open(ARGS_PATH, O_RDONLY | O_CLOEXEC);
	ssize_t got;

	if (fd < 0) {
		say("args: no %s: nothing forced or set", ARGS_PATH);
		return;
	}
	got = read(fd, text, sizeof(text) - 1);
	close(fd);
	text[got > 0 ? got : 0] = '\0';
	args_hash = 2166136261u;
	for (const char *c = text; *c != '\0'; c++) {
		args_hash = (args_hash ^ (unsigned char)*c) * 16777619u;
	}
	args_hash |= 1;                 /* never 0, the value for "no file" */
	for (line = strtok_r(text, "\r\n", &next); line != NULL; line = strtok_r(NULL, "\r\n", &next)) {
		line += strspn(line, " \t");
		line[strcspn(line, "#")] = '\0';
		for (size_t n = strlen(line); n > 0 && (line[n - 1] == ' ' || line[n - 1] == '\t'); n--) {
			line[n - 1] = '\0';
		}
		if (*line == '\0') {
			continue;
		}
		if (strncmp(line, "force=", 6) == 0) {
			Class cls = strstr(line + 6, "StatusBarVisualProvider") != NULL ? (Class)objc_getClass(line + 6) : Nil;

			if (cls != Nil) {
				forced = cls;
			}
			say("args: %s: %s", line, cls != Nil ? "forced from now on" :
			    "no such *StatusBarVisualProvider* class, line left out");
		} else if (strncmp(line, "set=", 4) == 0) {
			struct setting *s = &settings[nsettings];
			char *dot = strchr(line + 4, '.'), *equal = dot != NULL ? strchr(dot, '=') : NULL;

			if (nsettings >= MAX_SETS || dot == NULL || equal == NULL || (size_t)(dot - line - 4) >= sizeof(s->cls) ||
			    (size_t)(equal - dot - 1) >= sizeof(s->sel) || strlen(equal + 1) >= sizeof(s->text)) {
				say("args: \"%s\" not understood (set=CLASS.SELECTOR=VALUE, at most %d)", line, MAX_SETS);
				continue;
			}
			memset(s, 0, sizeof(*s));
			memcpy(s->cls, line + 4, (size_t)(dot - line - 4));
			memcpy(s->sel, dot + 1, (size_t)(equal - dot - 1));
			snprintf(s->text, sizeof(s->text), "%s", equal + 1);
			if (strstr(s->cls, "StatusBar") == NULL || !parse_values(s->text, s->value, &s->nvalues)) {
				say("args: \"%s\" not understood (a *StatusBar* class; a number, or W,H)", line);
				continue;
			}
			say("args: %s", line);
			nsettings++;
		} else if (strcmp(line, "fps=0") == 0 || strcmp(line, "fps=1") == 0) {
			fps_on = line[4] == '1';
			say("args: %s: SpringBoard's frame rate requests %s", line, fps_on ? "raised to 60" : "left as they are");
		} else {
			say("args: \"%s\" not understood", line);
		}
	}
}

/* one line, "fails N args HASH": how many SpringBoards in a row died before YOUNG s with the sbar.args of that hash */
static void
read_state(unsigned *fails, uint32_t *hash)
{
	char text[64];
	int fd = open(STATE_PATH, O_RDONLY | O_CLOEXEC);
	ssize_t got = fd >= 0 ? read(fd, text, sizeof(text) - 1) : -1;

	if (fd >= 0) {
		close(fd);
	}
	*fails = 0;
	*hash = 0;
	text[got > 0 ? got : 0] = '\0';
	if (sscanf(text, "fails %u args %x", fails, hash) != 2) {
		*fails = 0;
		*hash = 0;
	}
}

static void
write_state(unsigned fails)
{
	char text[64];
	int fd = open(STATE_PATH, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
	int n = snprintf(text, sizeof(text), "fails %u args %08x\n", fails, args_hash);

	if (fd < 0) {
		say("state: cannot write %s (errno %d)", STATE_PATH, errno);
		return;
	}
	(void)fchmod(fd, 0666);
	(void)write(fd, text, (size_t)n);
	close(fd);
}

static void
check_safe(void)
{
	unsigned fails;
	uint32_t hash;

	if (forced == Nil && nsettings == 0 && !fps_on) {
		return;
	}
	if (fps_on) {
		args_hash = (args_hash ^ 0x66707331u) * 16777619u | 1;  /* another library than v2's: its count starts anew */
	}
	read_state(&fails, &hash);
	if (hash != args_hash) {
		fails = 0;
	}
	if (fails >= SAFE_AFTER) {
		safe = 1;
		say("SAFE MODE: the last %u SpringBoards died within %d s with this sbar.args: nothing forced or set until "
		    "sbar.args changes (%s)", fails, YOUNG, STATE_PATH);
		forced = Nil;
		nsettings = 0;
		fps_on = 0;
		return;
	}
	say("state: %u SpringBoards in a row died young with this sbar.args (safe mode at %d)", fails, SAFE_AFTER);
	write_state(fails + 1);
}

static int
own_method(Class holder, Method method)
{
	unsigned count = 0;
	Method *methods = class_copyMethodList(holder, &count);
	int own = 0;

	for (unsigned i = 0; i < count && !own; i++) {
		own = methods[i] == method;
	}
	free(methods);
	return own;
}

static void
apply_settings(void)
{
	for (unsigned i = 0; i < nsettings; i++) {
		struct setting *s = &settings[i];
		Class cls = (Class)objc_getClass(s->cls), holder;
		SEL sel = sel_registerName(s->sel);
		Method method = NULL;
		char *type;
		IMP imp = NULL;
		int own;

		if (cls == Nil) {
			say("set: no class %s", s->cls);
			continue;
		}
		holder = object_getClass((id)cls);
		method = class_getInstanceMethod(holder, sel);
		s->kind = '+';
		if (method == NULL) {
			holder = cls;
			method = class_getInstanceMethod(holder, sel);
			s->kind = '-';
		}
		if (method == NULL || method_getNumberOfArguments(method) != 2) {
			say("set: %s has no method %s without arguments", s->cls, s->sel);
			continue;
		}
		type = method_copyReturnType(method);
		s->ret = letter(type);
		if (strncmp(type, "{CGSize=dd}", 11) == 0 || strncmp(type, "{CGPoint=dd}", 12) == 0) {
			s->ret = 'p';
		}
		if (s->ret == 'p' && s->nvalues == 2) {
			struct pair value = { s->value[0], s->value[1] };

			imp = imp_implementationWithBlock((id)(void *)^struct pair (id self) {
				(void)self;
				return value;
			});
		} else if (s->ret == 'd' && s->nvalues == 1) {
			double value = s->value[0];

			imp = imp_implementationWithBlock((id)(void *)^double (id self) {
				(void)self;
				return value;
			});
		} else if (s->ret == 'B' && s->nvalues == 1) {
			bool value = s->value[0] != 0;

			imp = imp_implementationWithBlock((id)(void *)^bool (id self) {
				(void)self;
				return value;
			});
		} else if (strchr("qQiIlL", s->ret) != NULL && s->ret != '\0' && s->nvalues == 1) {
			long long value = (long long)s->value[0];

			imp = imp_implementationWithBlock((id)(void *)^long long (id self) {
				(void)self;
				return value;
			});
		}
		if (imp == NULL) {
			say("set: %c[%s %s] gives %s: \"%s\" does not fit (a number for d, B, q; W,H for CGSize, CGPoint)",
			    s->kind, s->cls, s->sel, type, s->text);
			free(type);
			continue;
		}
		own = own_method(holder, method);
		s->target = cls;
		if (own) {
			s->before = method_setImplementation(method, imp);
		} else {
			s->before = method_getImplementation(method);
			class_addMethod(holder, sel, imp, method_getTypeEncoding(method));
		}
		say("set: %c[%s %s] (%s) gives %s from now on (%s)", s->kind, s->cls, s->sel, type, s->text,
		    own ? "its own method, replaced" : "inherited, added to the class");
		free(type);
	}
}

/* ---- SpringBoard's own frame rate requests raised to the panel's 60 a second (the comment at the top) ---- */

#define FPS_PANEL       60.0f
#define FPS_ASKED_MAX   24              /* distinct requests remembered */

struct rate_range { float minimum, maximum, preferred; };       /* CAFrameRateRange: s0-s2 */

static struct asked {
	const char *who;                /* the method, by a short name */
	struct rate_range range;
	uint32_t calls;
} asked[FPS_ASKED_MAX];
static unsigned nasked, asked_seen, asked_raised;
static os_unfair_lock asked_lock = OS_UNFAIR_LOCK_INIT;

/* counted; the first of each kind logged with the class it was sent to and who asked */
static void
fps_asked(const char *who, id self, struct rate_range r, int raised, void *caller)
{
	unsigned i;
	int first = 0;

	os_unfair_lock_lock(&asked_lock);
	asked_seen++;
	asked_raised += raised != 0;
	for (i = 0; i < nasked && (asked[i].who != who || memcmp(&asked[i].range, &r, sizeof(r)) != 0); i++) {
	}
	if (i == nasked && nasked < FPS_ASKED_MAX) {
		asked[nasked].who = who;
		asked[nasked].range = r;
		nasked++;
		first = 1;
	}
	if (i < nasked) {
		asked[i].calls++;
	}
	os_unfair_lock_unlock(&asked_lock);
	if (first) {
		Dl_info where;
		int known = dladdr(caller, &where) != 0 && where.dli_fname != NULL;
		const char *image = known ? strrchr(where.dli_fname, '/') : NULL;

		say("fps: %s of a %s: %.0f..%.0f preferring %.0f%s, asked from %s+0x%lx", who, object_getClassName(self),
		    (double)r.minimum, (double)r.maximum, (double)r.preferred, raised ? ", raised to 60" : "",
		    image != NULL ? image + 1 : "?", known ? (unsigned long)((uintptr_t)caller - (uintptr_t)where.dli_fbase) : 0ul);
	}
}

static struct rate_range
fps_raise(const char *who, id self, struct rate_range r, void *caller)
{
	struct rate_range was = r;
	int raised = 0;

	if (r.maximum > 0.0f && r.maximum < FPS_PANEL) {
		r.maximum = r.preferred = FPS_PANEL;
		raised = 1;
	}
	if (r.preferred > 0.0f && r.preferred < FPS_PANEL) {
		r.preferred = FPS_PANEL;
		raised = 1;
	}
	fps_asked(who, self, was, raised, caller);
	return r;
}

typedef void (*range_imp)(id, SEL, struct rate_range);
typedef void (*range_why_imp)(id, SEL, struct rate_range, unsigned);
static range_imp link_range_was, animation_range_was;
static range_why_imp fluid_range_was, settings_range_was;
static void (*link_fps_was)(id, SEL, long);

static void
link_range(id self, SEL sel, struct rate_range r)
{
	link_range_was(self, sel, fps_raise("display link range", self, r, __builtin_return_address(0)));
}

static void
animation_range(id self, SEL sel, struct rate_range r)
{
	animation_range_was(self, sel, fps_raise("animation range", self, r, __builtin_return_address(0)));
}

static void
fluid_range(id self, SEL sel, struct rate_range r, unsigned why)
{
	fluid_range_was(self, sel, fps_raise("fluid settings range", self, r, __builtin_return_address(0)), why);
}

static void
settings_range(id self, SEL sel, struct rate_range r, unsigned why)
{
	settings_range_was(self, sel, fps_raise("animation settings range", self, r, __builtin_return_address(0)), why);
}

static void
link_fps(id self, SEL sel, long fps)
{
	struct rate_range r = { 0.0f, 0.0f, (float)fps };

	r = fps_raise("display link fps", self, r, __builtin_return_address(0));
	link_fps_was(self, sel, fps > 0 && fps < (long)FPS_PANEL ? (long)r.preferred : fps);
}

static void
fps_hooks(void)
{
	static const struct {
		const char *cls, *sel, *types;
		IMP imp;
		IMP *was;
	} hooks[] = {
		{ "CADisplayLink", "setPreferredFrameRateRange:", "v28@0:8{CAFrameRateRange=fff}16",
		  (IMP)link_range, (IMP *)&link_range_was },
		{ "CADisplayLink", "setPreferredFramesPerSecond:", "v24@0:8q16", (IMP)link_fps, (IMP *)&link_fps_was },
		{ "CAAnimation", "setPreferredFrameRateRange:", "v28@0:8{CAFrameRateRange=fff}16",
		  (IMP)animation_range, (IMP *)&animation_range_was },
		{ "SBFFluidBehaviorSettings", "setFrameRateRange:highFrameRateReason:",
		  "v32@0:8{CAFrameRateRange=fff}16I28", (IMP)fluid_range, (IMP *)&fluid_range_was },
		{ "SBFAnimationSettings", "setFrameRateRange:highFrameRateReason:",
		  "v32@0:8{CAFrameRateRange=fff}16I28", (IMP)settings_range, (IMP *)&settings_range_was },
	};

	if (!fps_on) {
		say("fps: SpringBoard's frame rate requests left as they are");
		return;
	}
	for (unsigned i = 0; i < sizeof(hooks) / sizeof(hooks[0]); i++) {
		Class cls = (Class)objc_getClass(hooks[i].cls);
		SEL sel = sel_registerName(hooks[i].sel);
		Method method = cls != Nil ? class_getInstanceMethod(cls, sel) : NULL;
		const char *types = method != NULL ? method_getTypeEncoding(method) : NULL;

		if (types == NULL || strcmp(types, hooks[i].types) != 0) {
			say("fps: -[%s %s] left alone: %s", hooks[i].cls, hooks[i].sel,
			    cls == Nil ? "no such class" : types == NULL ? "no such method" : types);
			continue;
		}
		if (own_method(cls, method)) {
			/* "was" is written first: another thread may already be in the method when it changes */
			*hooks[i].was = method_getImplementation(method);
			(void)method_setImplementation(method, hooks[i].imp);
		} else {
			*hooks[i].was = method_getImplementation(method);
			class_addMethod(cls, sel, hooks[i].imp, types);
		}
		say("fps: -[%s %s]: requests under 60 raised to 60", hooks[i].cls, hooks[i].sel);
	}
}

static void
fps_dump(void)
{
	struct asked copy[FPS_ASKED_MAX];
	unsigned n, seen, raised;

	os_unfair_lock_lock(&asked_lock);
	n = nasked;
	seen = asked_seen;
	raised = asked_raised;
	memcpy(copy, asked, sizeof(copy));
	os_unfair_lock_unlock(&asked_lock);
	say("fps: %u frame rate requests so far, %u raised to 60", seen, raised);
	for (unsigned i = 0; i < n; i++) {
		say("fps:   %7u x %s %.0f..%.0f preferring %.0f", copy[i].calls, copy[i].who, (double)copy[i].range.minimum,
		    (double)copy[i].range.maximum, (double)copy[i].range.preferred);
	}
}

static void
say_property(id object, const char *label, const char *name, int quiet)
{
	SEL sel = sel_registerName(name);
	Method method = object != nil ? class_getInstanceMethod(object_getClass(object), sel) : NULL;
	char *type, value[500];
	char kind;

	if (method == NULL || method_getNumberOfArguments(method) != 2) {
		if (!quiet) {
			say("%s.%s: not there", label, name);
		}
		return;
	}
	type = method_copyReturnType(method);
	kind = letter(type);
	if (strncmp(type, "{CGRect=", 8) == 0 || strncmp(type, "{UIEdgeInsets=", 14) == 0 ||
	    strncmp(type, "{NSDirectionalEdgeInsets=", 25) == 0) {
		struct quad q = ((struct quad (*)(id, SEL))objc_msgSend)(object, sel);

		say("%s.%s = %g %g %g %g", label, name, q.a, q.b, q.c, q.d);
	} else if (strncmp(type, "{CGSize=", 8) == 0 || strncmp(type, "{CGPoint=", 9) == 0) {
		struct pair p = ((struct pair (*)(id, SEL))objc_msgSend)(object, sel);

		say("%s.%s = %g %g", label, name, p.a, p.b);
	} else if (kind == 'd') {
		say("%s.%s = %g", label, name, ((double (*)(id, SEL))objc_msgSend)(object, sel));
	} else if (kind == 'f') {
		say("%s.%s = %g", label, name, (double)((float (*)(id, SEL))objc_msgSend)(object, sel));
	} else if (kind != '\0' && strchr("@#BcCsSiIlLqQ", kind) != NULL) {
		describe(value, sizeof(value), kind, ((uintptr_t (*)(id, SEL))objc_msgSend)(object, sel));
		say("%s.%s = %s", label, name, value);
	} else {
		say("%s.%s: type %s not read", label, name, type);
	}
	free(type);
}

/* on the main queue */
static void
screen_dump(void *context)
{
	static const char *const properties[] = { "bounds", "nativeBounds", "scale", "nativeScale", "_referenceBounds",
		"_nativeDisplayBounds", "_unjailedReferenceBounds", "_peripheryInsets", "_displayCornerRadius",
		"_isEmbeddedScreen", "_userInterfaceIdiom", "_artworkSubtype", "_screenType" };
	Class screen_class = (Class)objc_getClass("UIScreen");
	id screen;

	t_busy++;
	say("----- %ld s: the main screen", (long)(intptr_t)context);
	screen = screen_class != Nil ?
	    ((id (*)(id, SEL))objc_msgSend)((id)screen_class, sel_registerName("mainScreen")) : nil;
	for (unsigned i = 0; i < sizeof(properties) / sizeof(properties[0]); i++) {
		say_property(screen, "screen", properties[i], 0);
	}
	t_busy--;
}

/* on the main queue: the providers seen, their constants and geometry, their status bars; the "set=" values */
static void
provider_dump(void *context)
{
	static const char *const constants[] = { "height", "nativeDisplayWidth", "referenceScreenScale", "notchSize",
		"baseFontSize", "expandedFontSize", "pillFontSize", "expandedPillFontSize", "LTEAPlusFontSize",
		"leadingCenteringOffset", "trailingCenteringOffset", "pillCenteringOffset",
		"trailingEdgeInsetLeadingAdjustment", "additionalBottomLeadingMargin", "expandedEdgeInset",
		"leadingSmallPillSpacing", "cornerRadius", "scalesWithScreenNativeScale",
		"requiresIterativeOverflowLayout", "showsLargeBatteryChargingAnimation", "shrinksSingleCharacterTypes" };
	static const char *const geometry[] = { "referenceWidth", "nativeDisplayWidth", "notchSize", "notchRect",
		"leadingCenteringEdgeInset", "trailingCenteringEdgeInset", "pillCenteringEdgeInset", "leadingEdgeInsets",
		"trailingEdgeInsets", "expandedEdgeInsets", "itemSpacing", "leadingItemSpacing", "regionSpacing", "pillSize",
		"smallPillSize", "expandedPillSize", "normalIconScale", "normalIconSize", "expandedIconScale",
		"expandedIconSize", "baselineBottomInset", "bottomLeadingWidth", "bottomLeadingBaseline", "bottomLeadingSpace",
		"bottomLeadingTopOffset", "leadingPillInset", "leadingPillSpacing", "leadingSmallPillSpacing",
		"lowerExpandedBaselineOffset", "cornerRadius", "expanded", "onLockScreen" };
	static const char *const bar_properties[] = { "frame", "bounds", "intrinsicContentSize", "style", "mode",
		"orientation", "window", "regions" };
	unsigned seen = 0;
	char value[700];

	t_busy++;
	say("----- %ld s: visual providers in use", (long)(intptr_t)context);
	for (unsigned i = 0; i < MAX_PROVIDERS; i++) {
		id provider = objc_loadWeak(&providers[i]);
		id bar;
		char label[160];

		if (provider == nil) {
			continue;
		}
		seen++;
		snprintf(label, sizeof(label), "+%s", object_getClassName(provider));
		say("provider <%s %p>", object_getClassName(provider), (void *)provider);
		for (unsigned k = 0; k < sizeof(constants) / sizeof(constants[0]); k++) {
			say_property((id)object_getClass(provider), label, constants[k], 1);
		}
		for (unsigned k = 0; k < sizeof(geometry) / sizeof(geometry[0]); k++) {
			say_property(provider, "  provider", geometry[k], 1);
		}
		bar = send(provider, "statusBar");
		say("  provider.statusBar = <%s %p>", bar != nil ? object_getClassName(bar) : "nil", (void *)bar);
		for (unsigned k = 0; bar != nil && k < sizeof(bar_properties) / sizeof(bar_properties[0]); k++) {
			say_property(bar, "  bar", bar_properties[k], 1);
		}
	}
	if (seen == 0) {
		say("no visual provider in use seen (-[_UIStatusBar visualProvider] %s)",
		    store_weak != NULL ? "gave none that is still there" : "not followed: no objc_storeWeakOrNil");
	}
	for (unsigned i = 0; i < nsettings; i++) {
		const struct setting *s = &settings[i];

		if (s->target == Nil) {
			continue;
		}
		if (s->kind == '-') {
			say("set: -[%s %s] gives %s (an instance method: see the providers above)", s->cls, s->sel, s->text);
		} else if (s->ret == 'p') {
			struct pair now = ((struct pair (*)(id, SEL))objc_msgSend)((id)s->target, sel_registerName(s->sel));
			struct pair was = ((struct pair (*)(id, SEL))s->before)((id)s->target, sel_registerName(s->sel));

			say("set: +[%s %s] = %g %g, was %g %g", s->cls, s->sel, now.a, now.b, was.a, was.b);
		} else if (s->ret == 'd') {
			double now = ((double (*)(id, SEL))objc_msgSend)((id)s->target, sel_registerName(s->sel));
			double was = ((double (*)(id, SEL))s->before)((id)s->target, sel_registerName(s->sel));

			say("set: +[%s %s] = %g, was %g", s->cls, s->sel, now, was);
		} else {
			snprintf(value, sizeof(value), "%s", s->text);
			say("set: +[%s %s] = %s", s->cls, s->sel, value);
		}
	}
	t_busy--;
}

static void
main_dump(void *context)
{
	screen_dump(context);
	provider_dump(context);
	if ((intptr_t)context >= YOUNG && !safe && (forced != Nil || nsettings > 0 || fps_on)) {
		write_state(0);
		say("state: alive after %d s with this sbar.args, count back to 0", YOUNG);
	}
}

/* in the background: MobileGestalt may ask its server */
static void
gestalt_dump(void *context)
{
	static const char *const keys[] = { "ArtworkDeviceSubType", "ArtworkTraits", "main-screen-width",
		"main-screen-height", "main-screen-scale", "main-screen-pitch", "DeviceCornerRadius", "ProductType",
		"HWModelStr", "DeviceClass" };
	CFTypeRef (*copy_answer)(CFStringRef) = (CFTypeRef (*)(CFStringRef))dlsym(RTLD_DEFAULT, "MGCopyAnswer");
	char value[700];

	say("----- %ld s: MobileGestalt", (long)(intptr_t)context);
	if (copy_answer == NULL) {
		say("MobileGestalt: no MGCopyAnswer");
		return;
	}
	t_busy++;
	for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		CFStringRef key = CFStringCreateWithCString(kCFAllocatorDefault, keys[i], kCFStringEncodingUTF8);
		CFTypeRef answer = key != NULL ? copy_answer(key) : NULL;

		describe_object(value, sizeof(value), (id)(uintptr_t)answer);
		say("MobileGestalt %s = %s", keys[i], value);
		if (answer != NULL) {
			CFRelease(answer);
		}
		if (key != NULL) {
			CFRelease(key);
		}
	}
	t_busy--;
}

static void
count_dump(void *context)
{
	unsigned shown = 0;

	say("----- %ld s: calls of the wrapped methods", (long)(intptr_t)context);
	for (unsigned i = 0; i < nwraps; i++) {
		uint32_t calls = __atomic_load_n(&wraps[i].calls, __ATOMIC_RELAXED);

		if (calls > 0) {
			say("calls %7u  %c[%s %s]", calls, wraps[i].kind, wraps[i].holder, sel_getName(wraps[i].sel));
			shown++;
		}
	}
	say("----- %u of %u wrapped methods called", shown, nwraps);
	fps_dump();
}

static void
later(unsigned seconds, dispatch_queue_t queue, dispatch_function_t work)
{
	dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, (int64_t)seconds * (int64_t)NSEC_PER_SEC), queue,
	    (void *)(intptr_t)seconds, work);
}

/* the log of this version, emptied when it is v1's (or not ours): then this run lists the classes */
static int
open_log(void)
{
	char head[256];
	ssize_t got;
	int fd = open(LOG_PATH, O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0666);

	if (fd < 0) {
		return -1;
	}
	(void)fchmod(fd, 0666);
	got = pread(fd, head, sizeof(head) - 1, 0);
	head[got > 0 ? got : 0] = '\0';
	if (strstr(head, HEADER) == NULL) {
		(void)ftruncate(fd, 0);
		listing = 1;
	}
	return fd;
}

__attribute__((constructor)) static void
sweet_sbar(void)
{
	char when[32] = "";
	time_t now = time(NULL);
	const char *inserted = getenv("DYLD_INSERT_LIBRARIES");
	int file_errno = 0;

	if (strcmp(getprogname(), "SpringBoard") != 0) {
		return;
	}
	clock_gettime(CLOCK_MONOTONIC, &started);
	log_fd = open_log();
	if (log_fd < 0) {
		/* the persistent console log (0047) still shows a little */
		file_errno = errno;
		log_fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_CLOEXEC);
		log_limit = CONSOLE_LIMIT;
		if (log_fd < 0) {
			return;
		}
	}
	ctime_r(&now, when);
	when[strcspn(when, "\n")] = '\0';
	say(HEADER "%s[%d] uid %u, %s, DYLD_INSERT_LIBRARIES=%s", getprogname(), getpid(), (unsigned)getuid(), when,
	    inserted != NULL ? inserted : "-");
	if (file_errno != 0) {
		say("sweetsbar: cannot open %s (errno %d): console, %u KB at most", LOG_PATH, file_errno,
		    CONSOLE_LIMIT >> 10);
	}
	fps_fd = open(FPS_LOG_PATH, O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0666);
	if (fps_fd >= 0) {
		(void)fchmod(fps_fd, 0666);
		if (lseek(fps_fd, 0, SEEK_END) > (off_t)FPS_LOG_LIMIT) {
			(void)ftruncate(fps_fd, 0);
		}
	}
	say("fps: ===== SpringBoard[%d], %s", getpid(), when);
	store_weak = (id (*)(id *, id))dlsym(RTLD_DEFAULT, "objc_storeWeakOrNil");
	read_args();
	check_safe();
	fps_hooks();                    /* before main(): its settings objects are made with the replaced methods */
	scan();
	apply_settings();
	later(20, dispatch_get_main_queue(), main_dump);
	later(60, dispatch_get_main_queue(), main_dump);
	later(20, dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_LOW, 0), gestalt_dump);
	later(20, dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_LOW, 0), count_dump);
	later(60, dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_LOW, 0), count_dump);
	later(180, dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_LOW, 0), count_dump);
}
