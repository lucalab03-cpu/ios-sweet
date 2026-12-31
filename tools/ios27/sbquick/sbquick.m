// sbquick.dylib: SpringBoard with less to do at each gesture (iOS 27.0.1, 24A446, on the Moto G05: two A75 cores for the interface and a small GPU).
//
// Nearly all of it was found and first written by danstronics for the Galaxy S9+ (github.com/danstronics/ios27-s9plus-exynos, tools/ios27/s9plus/s9sb.m, MIT);
// left out here: what is about that phone's screen and its rounded status bar, the still picture of the App Library's background, and the key window put off.
//
//   m  materials: the blurred background of the App Library, of Spotlight and of the like was captured at half or full resolution, the whole screen in every
//      frame; a quarter of it each way looks the same once blurred
//   g  Control Centre keeps its buttons' glass between openings: UIKit drops and builds it again for a private trait that says nothing about how it looks
//   b  Control Centre keeps its two status bars between openings
//   c  Control Centre's modules build their buttons once, one at a time, while nobody looks, and not at the first pull after a start
//   w  the home screen's widget page stays built: iOS takes its widgets down on leaving and puts them back only when the slide has ended
//   p  no parallax: there is no gyroscope to feed it yet
//
// Off: /private/var/sweet/sbquick.off, empty = all of it, or the letters of the parts (read when SpringBoard starts).
// Two starts in a row that ended within 40 s: the next one goes without it, so that a fault here cannot keep the phone in a loop.
// Everything is looked for by name; what is not there is said in the log and left alone.
#import <UIKit/UIKit.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <fcntl.h>
#include <malloc/malloc.h>
#include <notify.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>

static void say(const char *format, ...)
{
	char line[400];
	va_list a;
	static int console = -1;

	va_start(a, format);
	int n = snprintf(line, sizeof line, "SBQUICK: ");
	n += vsnprintf(line + n, sizeof line - n - 1, format, a);
	va_end(a);
	if (n > (int)sizeof line - 2) n = sizeof line - 2;
	line[n++] = '\n';
	if (console < 0) console = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK);
	if (console >= 0) write(console, line, n);
}

static char gOff[16];
static bool on(char part) { return strchr(gOff, part) == NULL; }

static void after(double s, dispatch_block_t b)
{
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(s * NSEC_PER_SEC)), dispatch_get_main_queue(), b);
}

// The method NAME of K itself, never its parent's: a parent's is added to K first.
static bool hook(Class k, const char *name, void *ours, void *old)
{
	SEL s = sel_registerName(name);
	Method m = k ? class_getInstanceMethod(k, s) : NULL;

	if (!m) {
		say("no -[%s %s]", k ? class_getName(k) : "(no class)", name);
		return false;
	}
	*(IMP *)old = method_getImplementation(m);
	if (!class_addMethod(k, s, (IMP)ours, method_getTypeEncoding(m)))
		method_setImplementation(class_getInstanceMethod(k, s), (IMP)ours);
	return true;
}

#pragma mark m: materials

static void (*oScale)(id, SEL, double);
static void nScale(CALayer *l, SEL c, double v)
{
	if (v > .5 && l.bounds.size.width >= 370 && l.bounds.size.height >= 600) v = .25;
	oScale(l, c, v);
}

#pragma mark g: the glass

static Class gCentre;                    // Control Centre's window
static NSInteger gLook = 1;              // raised when transparency or the glass's look is changed: what was built before is built again
static int gDepth;
static unsigned gKept, gBuilt;
static char kBuilt;
static void (*oTraits)(void *, SEL, void **);
static void (*oBackground)(id, SEL);
static id object(void *p) { return p && !((uintptr_t)p & 7) && (uintptr_t)p >> 32 && malloc_size(p) ? (__bridge id)p : nil; }

static void nTraits(void *s, SEL c, void **x)
{
	if (NSThread.isMainThread && [((__bridge UIView *)s).window isKindOfClass:gCentre] &&
	    [objc_getAssociatedObject((__bridge id)s, &kBuilt) integerValue] == gLook) {
		id was = object(x[0]), is = object(x[1]);
		if ([was isKindOfClass:UITraitCollection.class] && [is isKindOfClass:UITraitCollection.class] &&
		    ![is changedTraitsFromTraitCollection:was].count) {
			gDepth++;
			oTraits(s, c, x);
			gDepth--;
			return;
		}
	}
	const int d = gDepth;
	gDepth = 0;
	oTraits(s, c, x);
	gDepth = d;
}
static void nBackground(id s, SEL c)
{
	if (gDepth && NSThread.isMainThread) {
		gKept++;
		return;
	}
	oBackground(s, c);
	if (NSThread.isMainThread && [((UIView *)s).window isKindOfClass:gCentre]) {
		gBuilt++;
		objc_setAssociatedObject(s, &kBuilt, @(gLook), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
	}
}

#pragma mark b: the status bars of Control Centre

static int gBegins, gInBar;
static long gUpright = 1;
static id gBar, gWrapper;
static __weak id gBarScene;
static bool again(UIView *v, CGRect f)
{
	if (!v || v.superview || gUpright != 1) return false;
	v.transform = CGAffineTransformIdentity;
	v.frame = f;
	v.alpha = 1;
	v.hidden = NO;
	return true;
}
static id (*oBar)(id, SEL, CGRect, id);
static __attribute__((ns_returns_retained)) id nBar(__attribute__((ns_consumed)) id s, SEL c, CGRect f, id scene)
{
	if (scene && gBarScene == scene && again(gBar, f)) return gBar;
	typedef void *(*Raw)(void *, SEL, CGRect, id);
	gInBar++;
	id r = (__bridge_transfer id)((Raw)oBar)((__bridge_retained void *)s, c, f, scene);
	gInBar--;
	if (gUpright == 1) {
		gBar = r;
		gBarScene = scene;
	}
	return r;
}
static id (*oWrapper)(id, SEL, CGRect, BOOL, BOOL, id);
static __attribute__((ns_returns_retained)) id nWrapper(__attribute__((ns_consumed)) id s, SEL c, CGRect f, BOOL a, BOOL b, id p)
{
	const bool mine = gBegins && !gInBar && NSThread.isMainThread;
	if (mine && again(gWrapper, f)) return gWrapper;
	typedef void *(*Raw)(void *, SEL, CGRect, BOOL, BOOL, id);
	id r = (__bridge_transfer id)((Raw)oWrapper)((__bridge_retained void *)s, c, f, a, b, p);
	if (mine && gUpright == 1) gWrapper = r;
	return r;
}
static void (*oPocket)(id, SEL, unsigned long, long);
static void nPocket(id s, SEL c, unsigned long mode, long orientation)
{
	if (mode) gUpright = orientation;
	oPocket(s, c, mode, orientation);
}
static id (*oBegin)(id, SEL, BOOL, BOOL);
static id nBegin(id s, SEL c, BOOL animated, BOOL interactive)
{
	gBegins++;
	id r = oBegin(s, c, animated, interactive);
	gBegins--;
	return r;
}

#pragma mark c: Control Centre's modules

static int appearState(id v)
{
	SEL s = sel_registerName("_appearState");
	return [v respondsToSelector:s] ? ((int (*)(id, SEL))objc_msgSend)(v, s) : -1;
}
static void modules(UIViewController *c, NSMutableArray *a)
{
	for (UIViewController *k in c.childViewControllers) {
		if ([k isKindOfClass:objc_getClass("CCUIContentModuleContainerViewController")]) [a addObjectsFromArray:k.childViewControllers];
		else modules(k, a);
	}
}
static void ready(NSMutableArray *a, UIWindow *w, double spent, unsigned n)
{
	if (!a.count || !w.hidden) {
		say("%u modules of Control Centre made ready in %.0f ms, %lu left", n, spent * 1e3, (unsigned long)a.count);
		return;
	}
	UIViewController *k = a.firstObject;
	const double t = CACurrentMediaTime();
	[a removeObjectAtIndex:0];
	@try {
		if (appearState(k) == 0 && k.isViewLoaded) {
			[k beginAppearanceTransition:YES animated:NO];
			[k.view setNeedsLayout];
			[k.view layoutIfNeeded];
			[k endAppearanceTransition];
			[k beginAppearanceTransition:NO animated:NO];
			[k endAppearanceTransition];
			n++;
		}
	} @catch (NSException *e) {
		say("module %s: %s", object_getClassName(k), e.reason.UTF8String);
	}
	const double d = CACurrentMediaTime() - t;
	after(.15, ^{ ready(a, w, spent + d, n); });
}
static void centreReady(void)
{
	for (UIScene *s in UIApplication.sharedApplication.connectedScenes) {
		if (![s isKindOfClass:UIWindowScene.class]) continue;
		for (UIWindow *w in ((UIWindowScene *)s).windows) {
			if (![w isKindOfClass:gCentre] || !w.hidden) continue;
			NSMutableArray *a = [NSMutableArray new];
			modules(w.rootViewController, a);
			ready(a, w, 0, 0);
			return;
		}
	}
	say("no hidden window of Control Centre: its modules wait for the first pull");
}

#pragma mark w: the home screen's widget page

// (A widget is shown in one place at a time: the home screen lends them to the lock screen's page while that one is up.)
static __weak UIViewController *gPage;
static bool gLent;
static char kHome, kToday;
static bool atHome(UIResponder *v)
{
	UIViewController *h = gPage;
	if (!h) return false;
	if (objc_getAssociatedObject(v, &kHome)) return true;
	for (UIResponder *x = v; x; ) {
		if (x == h) {
			objc_setAssociatedObject(v, &kHome, @1, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
			return true;
		}
		UIViewController *parent = [x isKindOfClass:UIViewController.class] ? ((UIViewController *)x).parentViewController : nil;
		x = parent ?: x.nextResponder;
	}
	return false;
}
static bool todayView(id s)
{
	SEL q = sel_registerName("iconLocation");
	id l = [s respondsToSelector:q] ? ((id (*)(id, SEL))objc_msgSend)(s, q) : nil;
	return [l isKindOfClass:NSString.class] && [l isEqualToString:@"SBIconLocationTodayView"];
}
static void (*oVisibility)(id, SEL, long long);
static void nVisibility(id s, SEL c, long long v)
{
	if (v) {
		NSNumber *t = objc_getAssociatedObject(s, &kToday);
		if (!t) {
			t = @(todayView(s));
			objc_setAssociatedObject(s, &kToday, t, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
		}
		if (t.boolValue && atHome(s)) v = 0;
	}
	oVisibility(s, c, v);
}
static BOOL (*oForces)(id, SEL);
static BOOL nForces(id s, SEL c)
{
	return oForces(s, c) || (!gLent && todayView(s) && atHome(s));
}
static bool seen(UIViewController *c)
{
	UIWindow *w = c.view.window;
	return w && CGRectIntersectsRect(CGRectInset([c.view convertRect:c.view.bounds toView:nil], 20, 20), w.bounds);
}
static void warm(UIViewController *c)
{
	if (!c.isViewLoaded || !c.view.window || seen(c)) return;
	const double t = CACurrentMediaTime();
	[c beginAppearanceTransition:YES animated:NO];
	[c.view layoutIfNeeded];
	[c endAppearanceTransition];
	say("the widget page built ahead in %.0f ms", (CACurrentMediaTime() - t) * 1e3);
	after(5, ^{
		if (seen(c)) return;
		[c beginAppearanceTransition:NO animated:NO];
		[c endAppearanceTransition];
	});
}
static void lend(bool yes)
{
	if (gLent == yes) return;
	gLent = yes;
	UIViewController *h = gPage;
	if (!h.isViewLoaded) return;
	if (!yes) {
		after(1.5, ^{
			UIViewController *v = gPage;
			if (!gLent && v) warm(v);
		});
		return;
	}
	SEL q = sel_registerName("_updateWidgetViewsWithAnimationUpdateMode:");
	Class k = objc_getClass("SBHWidgetStackViewController");
	int n = 0;
	for (UIViewController *w in h.childViewControllers) {
		if ([w isKindOfClass:k] && [w respondsToSelector:q]) {
			((void (*)(id, SEL, long))objc_msgSend)(w, q, 1);
			n++;
		}
	}
	static int m;
	if (m++ < 6) say("%d widget stacks lent to the lock screen", n);
}
static void (*oWill)(id, SEL, BOOL), (*oDid)(id, SEL, BOOL);
static void nWill(UIViewController *s, SEL c, BOOL a)
{
	if (gPage && s != gPage) {
		// (its stacks were made "already appeared" and would not ask for their widgets)
		for (UIViewController *w in s.childViewControllers) {
			if (appearState(w) == 2) {
				[w beginAppearanceTransition:NO animated:NO];
				[w endAppearanceTransition];
			}
		}
		lend(true);
	}
	oWill(s, c, a);
}
static void nDid(id s, SEL c, BOOL a)
{
	oDid(s, c, a);
	if (gPage && s != gPage) lend(false);
}
typedef id (*New)(id, SEL, id, id, id, long) __attribute__((ns_returns_retained));
static New oNew;
static __attribute__((ns_returns_retained)) id nNew(id s, SEL q, id m, id l, id r, long where)
{
	id c = oNew(s, q, m, l, r, where);
	if (c && where == 1) {
		gPage = c;
		__weak UIViewController *k = c;
		after(15, ^{
			UIViewController *v = k;
			if (v) warm(v);
		});
	}
	return c;
}
// The lock screen's widget page: each widget, already in its icon, was hung again on the page itself, all of them at 0,0: back into the icon.
static void (*oAdded)(id, SEL, id, id);
static void nAdded(UIViewController *s, SEL c, id list, UIView *icon)
{
	oAdded(s, c, list, icon);
	SEL q = sel_registerName("customIconImageViewController"), i = sel_registerName("_insertIconImageView:");
	UIViewController *w = [icon respondsToSelector:q] ? ((id (*)(id, SEL))objc_msgSend)(icon, q) : nil;
	UIView *v = w.viewIfLoaded;
	if (v && s.isViewLoaded && v.superview == s.view && ![v isDescendantOfView:icon] && [icon respondsToSelector:i]) {
		((void (*)(id, SEL, id))objc_msgSend)(icon, i, v);
		[icon setNeedsLayout];
	}
}

#pragma mark p: parallax

static BOOL (*oMotion)(id, SEL);
static BOOL nMotion(id s, SEL c) { return NO; }

static bool faulty(void)
{
	const char *p = "/private/var/mobile/Library/sbquick.starts";
	char b = '0';
	int fd = open(p, O_RDWR | O_CREAT, 0644);

	if (fd < 0) return false;
	if (read(fd, &b, 1) != 1 || b < '0' || b > '9') b = '0';
	const int n = b - '0';
	b = n < 9 ? '0' + n + 1 : '9';
	pwrite(fd, &b, 1, 0);
	close(fd);
	after(40, ^{
		int f = open(p, O_WRONLY);
		if (f >= 0) {
			pwrite(f, "0", 1, 0);
			close(f);
		}
	});
	if (n >= 2) say("%d short starts in a row: this one goes without it", n);
	return n >= 2;
}

__attribute__((constructor)) static void start(void)
{
	if (strcmp(getprogname(), "SpringBoard")) return;
	int fd = open("/private/var/sweet/sbquick.off", O_RDONLY);
	if (fd >= 0) {
		const ssize_t n = read(fd, gOff, sizeof gOff - 1);
		close(fd);
		if (n <= 0 || gOff[0] <= ' ') strcpy(gOff, "mgbcwp");
	}
	if (faulty()) return;
	Class today = objc_getClass("SBTodayViewController");
	int n = 0;
	if (on('m')) n += hook(objc_getClass("MTMaterialLayer"), "setScale:", nScale, &oScale);
	if (on('w')) {
		// all of it or nothing: the lock screen's page would stay empty with half of it
		static const char *const need[][2] = {
			{"SBTodayViewController", "iconListView:didAddIconView:"}, {"SBTodayViewController", "viewWillAppear:"},
			{"SBTodayViewController", "viewDidDisappear:"}, {"SBIconListView", "setContentVisibility:"},
			{"SBHWidgetStackViewController", "forcesVisible"}, {"SBHWidgetStackViewController", "_updateWidgetViewsWithAnimationUpdateMode:"},
			{"SBHomeScreenController", "_newTodayViewControllerWithIconManager:iconListModel:rootFolder:location:"},
		};
		bool all = true;
		for (unsigned i = 0; i < sizeof need / sizeof *need; i++) {
			Class k = objc_getClass(need[i][0]);
			if (!k || !class_getInstanceMethod(k, sel_registerName(need[i][1]))) {
				say("the widget page is left alone: no -[%s %s]", need[i][0], need[i][1]);
				all = false;
			}
		}
		if (all) {
			n += hook(today, "iconListView:didAddIconView:", nAdded, &oAdded);
			n += hook(today, "viewWillAppear:", nWill, &oWill);
			n += hook(today, "viewDidDisappear:", nDid, &oDid);
			n += hook(objc_getClass("SBHomeScreenController"), "_newTodayViewControllerWithIconManager:iconListModel:rootFolder:location:", nNew, &oNew);
			n += hook(objc_getClass("SBIconListView"), "setContentVisibility:", nVisibility, &oVisibility);
			n += hook(objc_getClass("SBHWidgetStackViewController"), "forcesVisible", nForces, &oForces);
		}
	}
	if (on('p')) n += hook(objc_getClass("_UIMotionEffectEngine"), "_shouldGenerateUpdates", nMotion, &oMotion);
	gCentre = objc_getClass("SBControlCenterWindow");
	say("%d methods taken at the start%s%s", n, gOff[0] ? ", off: " : "", gOff);
	if (!gCentre) {
		say("no window class of Control Centre");
		return;
	}
	dispatch_async(dispatch_get_main_queue(), ^{
		int k = 0;
		if (on('g')) {
			for (NSString *name in @[UIAccessibilityReduceTransparencyStatusDidChangeNotification, UIAccessibilityDarkerSystemColorsStatusDidChangeNotification])
				[NSNotificationCenter.defaultCenter addObserverForName:name object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *x) { gLook++; }];
			for (NSString *name in @[@"UIViewGlassLegibilityUpdateNotification", @"UIViewGlassTintAmountUpdateNotification"]) {
				int t;
				notify_register_dispatch(name.UTF8String, &t, dispatch_get_main_queue(), ^(int q) { gLook++; });
			}
			if (class_getInstanceMethod(UIView.class, sel_registerName("_updateBackground")) &&
			    class_getInstanceMethod(UIView.class, sel_registerName("_traitCollectionDidChangeInternal:"))) {
				k += hook(UIView.class, "_updateBackground", nBackground, &oBackground);
				k += hook(UIView.class, "_traitCollectionDidChangeInternal:", nTraits, &oTraits);
			} else {
				say("the glass is left alone: another UIKit");
			}
		}
		if (on('b')) {
			k += hook(objc_getClass("CCUIHeaderPocketView"), "setMode:orientationHint:", nPocket, &oPocket);
			k += hook(objc_getClass("CCUIMainViewController"), "_beginPresentationAnimated:interactive:", nBegin, &oBegin);
			k += hook(objc_getClass("CCUIStatusBar"), "initWithFrame:windowScene:", nBar, &oBar);
			k += hook(objc_getClass("STUIStatusBar_Wrapper"), "_initWithFrame:showForegroundView:wantsServer:inProcessStateProvider:", nWrapper, &oWrapper);
		}
		say("%d methods of Control Centre taken", k);
	});
	if (on('c')) after(20, ^{ centreReady(); });
	after(120, ^{ say("Control Centre's glass: kept %u times, built %u", gKept, gBuilt); });
}
