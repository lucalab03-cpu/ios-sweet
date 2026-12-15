/*
 * sweetsbar.dylib: how UIKit picks SpringBoard's status bar at 720x1604, watched from inside (air27, 2026-12-15).
 *
 * Native 720x1604 (payload-metal22-720, fetch37) works, but the status bar is UIKit's red debug bar: there is no
 * visual provider for a 360-point screen at @2. UIKit names its providers by panel width
 * (_UIStatusBarVisualProvider_Split828, Split1080, Split1125, Split1170, Split1242, Split1284, FixedSplit,
 * CustomSplit: the list in HakiOS-MTK components/statusbar/inject_statusbar.c); at 828x1792 one of them fitted.
 * Before forcing one, this library only looks. The kernel puts it into SpringBoard alone (boot-arg
 * sweetenv=SpringBoard:DYLD_INSERT_LIBRARIES=/usr/local/lib/sweetsbar.dylib, patch 0162; dyld takes it in a platform
 * binary since 0153) and it writes /var/tmp/sweetsbar.log, which the outbox takes (/var/tmp/sweet*):
 *   - each class named *StatusBarVisualProvider* in UIKitCore, SpringBoard and the frameworks named *Status* or
 *     *SpringBoard*: its superclass, its own class methods with their types, its own instance methods by name;
 *   - the first calls of those class methods and of every method named *isualProvider* of a class named *StatusBar*
 *     (and of UIApplication, UIScreen, UIWindowScene, SpringBoard): receiver, arguments and result (class names,
 *     strings, numbers, dictionaries), nested calls indented. Only methods that take and give pointers and integers
 *     are wrapped; the others are listed and left alone;
 *   - 20, 60 and 180 s after launch: the calls of each wrapped method; at 20 and 60 s the main screen (bounds,
 *     nativeBounds, scale, nativeScale, _referenceBounds, ...); at 20 s MobileGestalt's ArtworkDeviceSubType,
 *     main-screen-* and a few more.
 * It changes nothing unless /var/sweet/sbar.args holds a line "force=CLASS" (a *StatusBarVisualProvider* class): then
 * every wrapped method named *isualProvider* that gives a Class gives CLASS instead, each change logged. That is for
 * the next step, so that it needs no new build. In any program but SpringBoard the library does nothing.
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
#include <pthread.h>
#include <stdarg.h>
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
#define MAX_WRAPS       1500
#define CALLS_LOGGED    6               /* calls logged for each wrapped method; the rest are only counted */
#define LOG_LIMIT       (4u << 20)      /* bytes one SpringBoard may write to the file */
#define CONSOLE_LIMIT   (64u << 10)     /* ... and to the console, when the file cannot be opened */

struct wrap {
	SEL sel;
	const char *holder;             /* the class that holds the method */
	char kind;                      /* '+' class method, '-' instance method */
	char ret;                       /* result type, one letter */
	char arg[4];                    /* argument types, one letter each */
	unsigned nargs;
	int force;                      /* gives a Class and is named *isualProvider* */
	IMP orig;
	uint32_t calls;
};

static struct wrap wraps[MAX_WRAPS];
static unsigned nwraps;
static int log_fd = -1;
static uint64_t log_bytes, log_limit = LOG_LIMIT;
static struct timespec started;
static Class forced;
static __thread int t_depth;            /* wrapped calls under way on this thread (indent) */
static __thread int t_busy;             /* > 0 while this library reads objects itself: nothing logged */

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
}

/* line ends and runs of spaces become one space (NSDictionary's description is indented over many lines) */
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
	Class target = objc_getClass(class_name);

	for (Class c = object_getClass(object); c != Nil && target != Nil; c = class_getSuperclass(c)) {
		if (c == target) {
			return 1;
		}
	}
	return 0;
}

static void
describe_object(char *out, size_t size, id object)
{
	static const char *const readable[] = { "NSString", "NSNumber", "NSValue", "NSDictionary", "NSArray", "NSSet",
		"NSNull", "UIScreen", "UITraitCollection" };

	if (object == nil) {
		snprintf(out, size, "nil");
		return;
	}
	if (object_isClass(object)) {
		snprintf(out, size, "class %s", class_getName((Class)object));
		return;
	}
	for (unsigned i = 0; i < sizeof(readable) / sizeof(readable[0]); i++) {
		if (is_a(object, readable[i])) {
			id text = ((id (*)(id, SEL))objc_msgSend)(object, sel_registerName("description"));
			const char *utf8 = text != nil ?
			    ((const char *(*)(id, SEL))objc_msgSend)(text, sel_registerName("UTF8String")) : NULL;

			snprintf(out, size, "%s", utf8 != NULL ? utf8 : "?");
			squeeze(out);
			return;
		}
	}
	snprintf(out, size, "<%s %p>", object_getClassName(object), (void *)object);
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

static uintptr_t
wrapped(struct wrap *w, id self, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
	const uintptr_t args[4] = { a0, a1, a2, a3 };
	uint32_t n = __atomic_add_fetch(&w->calls, 1, __ATOMIC_RELAXED);
	int logged = n <= CALLS_LOGGED && t_busy == 0 && log_fd >= 0;
	char text[1600], one[500];
	size_t used = 0;
	uintptr_t result;

	if (logged) {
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
	t_depth++;
	result = ((uintptr_t (*)(id, SEL, uintptr_t, uintptr_t, uintptr_t, uintptr_t))w->orig)(self, w->sel, a0, a1, a2,
	    a3);
	t_depth--;
	if (w->force && forced != Nil && result != (uintptr_t)forced) {
		static uint32_t changes;

		if (__atomic_add_fetch(&changes, 1, __ATOMIC_RELAXED) <= 50) {
			say("force: %c[%s %s] gave %s, gives %s", w->kind, w->holder, sel_getName(w->sel),
			    result != 0 ? class_getName((Class)result) : "Nil", class_getName(forced));
		}
		result = (uintptr_t)forced;
	}
	if (logged) {
		t_busy++;
		if (w->ret == 'v') {
			snprintf(one, sizeof(one), "void");
		} else {
			describe(one, sizeof(one), w->ret, result);
		}
		t_busy--;
		say("  -> %s   (%c[%s %s] #%u)", one, w->kind, w->holder, sel_getName(w->sel), n);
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
	const char *name = class_getName(cls);
	const char *image_name = strrchr(image, '/') != NULL ? strrchr(image, '/') + 1 : image;
	int provider = strstr(name, "StatusBarVisualProvider") != NULL;
	unsigned count = 0;
	Method *methods;
	char names[200];
	size_t used = 0;

	if (provider) {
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

			if (provider) {
				say("  +%s  %s  %s", sel, types != NULL ? types : "?", how);
			} else {
				say("%s (%s): +%s  %s  %s", name, image_name, sel, types != NULL ? types : "?", how);
			}
		}
	}
	free(methods);
	methods = class_copyMethodList(cls, &count);
	if (provider) {
		say("  %u instance methods:", count);
	}
	names[0] = '\0';
	for (unsigned i = 0; i < count; i++) {
		const char *sel = sel_getName(method_getName(methods[i]));
		const char *types = method_getTypeEncoding(methods[i]);

		if (strstr(sel, "isualProvider") != NULL) {
			const char *how = wrap(methods[i], name, '-', 1);

			say("%s%s (%s): -%s  %s  %s", provider ? "  " : "", name, image_name, sel,
			    types != NULL ? types : "?", how);
		} else if (provider) {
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
			cls = objc_getClass(names[k]);
			if (cls != Nil) {
				look_at_class(cls, path);
				classes++;
			}
		}
		free(names);
	}
	for (unsigned i = 0; i < sizeof(also) / sizeof(also[0]); i++) {
		Class cls = objc_getClass(also[i]);

		if (cls != Nil) {
			look_at_class(cls, class_getImageName(cls) != NULL ? class_getImageName(cls) : "?");
		}
	}
	say("looked at %u classes named *StatusBar* in %u images, wrapped %u methods", classes, images, nwraps);
}

static void
read_args(void)
{
	char text[512], *line, *next = NULL;
	int fd = open(ARGS_PATH, O_RDONLY | O_CLOEXEC);
	ssize_t got;

	if (fd < 0) {
		say("args: no %s: looking only", ARGS_PATH);
		return;
	}
	got = read(fd, text, sizeof(text) - 1);
	close(fd);
	text[got > 0 ? got : 0] = '\0';
	for (line = strtok_r(text, "\r\n", &next); line != NULL; line = strtok_r(NULL, "\r\n", &next)) {
		line += strspn(line, " \t");
		if (strncmp(line, "force=", 6) == 0) {
			line[strcspn(line, " \t#")] = '\0';
			forced = strstr(line + 6, "StatusBarVisualProvider") != NULL ? objc_getClass(line + 6) : Nil;
			say("args: %s: %s", line, forced != Nil ? "forced from now on" :
			    "no such *StatusBarVisualProvider* class, nothing forced");
		} else if (*line != '\0' && *line != '#') {
			say("args: \"%s\" not understood", line);
		}
	}
}

struct quad { double a, b, c, d; };     /* CGRect, UIEdgeInsets: returned in d0-d3 */
struct pair { double a, b; };           /* CGSize, CGPoint: d0-d1 */

static void
say_property(id object, const char *label, const char *name)
{
	SEL sel = sel_registerName(name);
	Method method = object != nil ? class_getInstanceMethod(object_getClass(object), sel) : NULL;
	char *type, value[500];
	char kind;

	if (method == NULL || method_getNumberOfArguments(method) != 2) {
		say("%s.%s: not there", label, name);
		return;
	}
	type = method_copyReturnType(method);
	kind = letter(type);
	if (strncmp(type, "{CGRect=", 8) == 0 || strncmp(type, "{UIEdgeInsets=", 14) == 0) {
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
	Class screen_class = objc_getClass("UIScreen");
	id screen;

	t_busy++;
	say("----- %ld s: the main screen", (long)(intptr_t)context);
	screen = screen_class != Nil ?
	    ((id (*)(id, SEL))objc_msgSend)((id)screen_class, sel_registerName("mainScreen")) : nil;
	for (unsigned i = 0; i < sizeof(properties) / sizeof(properties[0]); i++) {
		say_property(screen, "screen", properties[i]);
	}
	t_busy--;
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
}

static void
later(unsigned seconds, dispatch_queue_t queue, dispatch_function_t work)
{
	dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, (int64_t)seconds * (int64_t)NSEC_PER_SEC), queue,
	    (void *)(intptr_t)seconds, work);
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
	log_fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0666);
	if (log_fd >= 0) {
		(void)fchmod(log_fd, 0666);
	} else {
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
	say("===== sweetsbar: %s[%d] uid %u, %s, DYLD_INSERT_LIBRARIES=%s", getprogname(), getpid(), (unsigned)getuid(),
	    when, inserted != NULL ? inserted : "-");
	if (file_errno != 0) {
		say("sweetsbar: cannot open %s (errno %d): console, %u KB at most", LOG_PATH, file_errno,
		    CONSOLE_LIMIT >> 10);
	}
	read_args();
	scan();
	later(20, dispatch_get_main_queue(), screen_dump);
	later(60, dispatch_get_main_queue(), screen_dump);
	later(20, dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_LOW, 0), gestalt_dump);
	later(20, dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_LOW, 0), count_dump);
	later(60, dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_LOW, 0), count_dump);
	later(180, dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_LOW, 0), count_dump);
}
