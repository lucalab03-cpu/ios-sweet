/*
 * SweetMTLDriver.bundle: the Metal driver of the Moto G05's Mali-G52 (docs/METAL-PANVK.md, phase 3).
 *
 * Metal.framework loads it in every process that asks for a device (kernel patch 0126: SweetAccelerator names the bundle
 * SweetMTLDriver and the class SweetMTLDevice). -initWithAcceleratorPort: hands back the frontend's device
 * (NativeBridgeMetalFrontend.mm, NativeMetal via ios-flame, MIT), which runs the metal2vulkan runtime (bridge/, statically
 * linked) on PanVK (/usr/local/lib/libvulkan_panfrost.dylib) over the kernel's SweetMali service.
 *
 * Which processes get a device: the names in /var/sweet/metal.allow (one per line); without the file, metaltest and
 * mtltest. Every other process (backboardd, SpringBoard...) gets none: +alloc returns nil, so no object is made and
 * nothing is torn down (boot 2026-11-14: returning nil from init let ARC release a never-initialised _MTLDevice and
 * backboardd crashed in a loop). backboardd stays off until IOSurface import works (PanVK lacks
 * VK_EXT_external_memory_host).
 *
 * After ios-flame's phone/metal2/SweetMetal2.mm (MIT). Log: /var/tmp/sweetmtl2.log, lines "MTL2[pid name]: ...".
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <objc/runtime.h>
#import <objc/message.h>
#import <IOSurface/IOSurfaceRef.h>
#include <dirent.h>
#include <dlfcn.h>
#include <mach-o/getsect.h>
#include <zlib.h>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>
#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <mach/mach_time.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <sys/mman.h>
#include <sys/ucontext.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "NativeBridgeMetalFrontend.h"
#include "sweet_limits.h"
#include "bridge/NativeMetalObjects.h"

/* the iOS SDK has no IOKitLib.h */
extern "C" kern_return_t IORegistryEntryGetRegistryEntryID(mach_port_t entry, uint64_t *entryID);

#define DRIVER "/usr/local/lib/libvulkan_panfrost.dylib"

extern "C" void sm2_logs(const char *s)
{
	char buf[700];
	int n = snprintf(buf, sizeof(buf), "MTL2[%d %s]: %s\n", getpid(), getprogname(), s);
	if (n > (int)sizeof(buf) - 1)
		n = (int)sizeof(buf) - 1;
	int fd = open("/var/tmp/sweetmtl2.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
	if (fd >= 0) {
		/* the tests run as root, backboardd does not: whoever creates the file leaves it writable for the others */
		fchmod(fd, 0666);
		write(fd, buf, (size_t)n);
		close(fd);
	}
}

static void sm2_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void sm2_log(const char *fmt, ...)
{
	char buf[600];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	sm2_logs(buf);
}

/*
 * The Mali does not snoop the CPU caches: libSystem's sys_dcache_flush (a no-op where the GPU is coherent) must really clean
 * and invalidate here, from user space. This definition wins at link time for the bridge and the frontend (IOSurface paths).
 */
extern "C" void sys_dcache_flush(void *start, size_t len)
{
	uintptr_t a = (uintptr_t)start & ~(uintptr_t)63, end = (uintptr_t)start + len;
	for (; a < end; a += 64)
		__asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
	__asm__ volatile("dsb sy" ::: "memory");
}

/* air1 (2026-12-05): is `me` a line of `path`? */
static bool named_in(const char *path, const char *me)
{
	FILE *f = fopen(path, "r");
	bool yes = false;
	if (!f)
		return false;
	char line[256];
	while (!yes && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n \t")] = 0;
		yes = line[0] && !strcmp(line, me);
	}
	fclose(f);
	return yes;
}

/*
 * air1: the processes named in /var/sweet/air.allow get HakiOS-MTK's Metal driver (libsweet-air-metal.dylib: their AIR
 * frontend and Gallium panfrost, tools/air) instead of metal2; every other process keeps metal2. backboardd also takes it
 * in an abtest phase with the token "air" (SWEET_AIR, set by ab_apply), so a phase on air ends like any other and the
 * next one is metal2 again. Decided once.
 */
static bool air_listed(void)
{
	static int answer = -1;
	if (answer < 0)
		answer = named_in("/var/sweet/air.allow", getprogname());
	return answer;
}

/* Is this process to get a device? Decided once. */
static bool allowed(void)
{
	static int answer = -1;
	if (answer >= 0)
		return answer;
	const char *me = getprogname();
	if (air_listed() || !strcmp(me, "mtltest3d")) {   /* (metal.allow on the phone is older than that test) */
		answer = 1;
		return true;
	}
	/* 2026-11-25: the window server with our OpenGL ES (backboardd-wrap set SWEET_GL=1 and inserted libsweet-gl):
	 * no Metal device for it, so CoreAnimation takes its OpenGL ES renderer. */
	/* only where the library really came in (dyld may ignore DYLD_INSERT_LIBRARIES): else Metal, as before */
	if (getenv("SWEET_GL") != NULL && !strncmp(me, "backboardd", 10) && dlsym(RTLD_DEFAULT, "redwood_gl_function_refused") != NULL) {
		answer = 0;
		return false;
	}
	FILE *f = fopen("/var/sweet/metal.allow", "r");
	bool yes = false;
	if (!f) {
		yes = !strcmp(me, "metaltest") || !strcmp(me, "mtltest");
	} else {
		char line[256];
		while (!yes && fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\r\n \t")] = 0;
			yes = line[0] && !strcmp(line, me);
		}
		fclose(f);
	}
	answer = yes;
	return yes;
}

/* Selectors the frontend lacks, each logged once (the frontend then raises the usual unrecognised-selector exception). */
static void missing(const char *cls, const char *sel)
{
	static NSMutableSet *seen;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		seen = [NSMutableSet new];
	});
	NSString *k = [NSString stringWithFormat:@"%s %s", cls, sel];
	@synchronized(seen) {
		if ([seen containsObject:k])
			return;
		[seen addObject:k];
	}
	sm2_log("MISSING %s -%s", cls, sel);
}

/*
 * Core Animation's framebuffer: plain BGRA8 rows. With CAEnableDeepFramebuffer on, CA's framebuffer is BGRA10_XR ('b3a8'),
 * which only Apple GPUs scan out: CA logs "Unexpected framebuffer format" and draws nothing (ios-flame HANDOFF, stage 3).
 * Boot 2026-11-14 with backboardd on Metal: XR textures (formats 550-554) were made, 18 passes, 0 draws, 0 commits in
 * 520 s, black screen. Set for this process (the app domain) and for every app of this user (the global domain), before
 * CA asks: this runs when Metal loads the bundle, earlier than -initWithAcceleratorPort:. sweetsvc also writes them into
 * the global preferences of root and mobile, so they hold from the next boot on even if CA reads them first.
 */
static void ca_plain_framebuffer(void)
{
	setenv("CA_DISABLE_FRAMEBUFFER_COMPRESSION", "1", 1);
	CFStringRef keys[] = { CFSTR("CAEnableDeepFramebuffer"), CFSTR("CAEnableFramebufferCompression"),
			       CFSTR("CAEnableIOSurfaceCompression") };
	for (CFStringRef key : keys) {
		CFPreferencesSetAppValue(key, kCFBooleanFalse, kCFPreferencesCurrentApplication);
		CFPreferencesSetValue(key, kCFBooleanFalse, kCFPreferencesAnyApplication, kCFPreferencesCurrentUser,
				      kCFPreferencesAnyHost);
	}
	CFPreferencesSynchronize(kCFPreferencesAnyApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
	CFPropertyListRef deep = CFPreferencesCopyAppValue(CFSTR("CAEnableDeepFramebuffer"), kCFPreferencesCurrentApplication);
	sm2_log("CAEnableDeepFramebuffer now %s (uid %d)", deep == kCFBooleanFalse ? "off" : deep ? "ON" : "unset", getuid());
	if (deep)
		CFRelease(deep);
}

/*
 * metal14 (fetchult62): where a Metal process's start goes. AegirPoster is killed 5 s after exec ("extension check-in
 * timeout", 54 launches) and the Metal device took 2.7 s to open in it, 4-8 s in Settings, Messages and Safari; the GPU
 * was opened ~3 s after exec. Milliseconds since the process's exec (kern.proc's start time) when the bundle loads, when
 * the device is asked for, and how long loading PanVK takes before the runtime's own open.
 */
static double g_exec_ms = -1;           /* the process's exec, in CFAbsoluteTime milliseconds */
static double ms_since_exec(void)
{
	if (g_exec_ms < 0) {
		struct kinfo_proc kp;
		size_t size = sizeof(kp);
		int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid() };
		g_exec_ms = 0;
		if (sysctl(mib, 4, &kp, &size, NULL, 0) == 0 && size >= sizeof(kp)) {
			struct timeval t = kp.kp_proc.p_starttime;
			g_exec_ms = ((double)t.tv_sec - kCFAbsoluteTimeIntervalSince1970) * 1000.0 + t.tv_usec / 1000.0;
		}
	}
	return g_exec_ms > 0 ? CFAbsoluteTimeGetCurrent() * 1000.0 - g_exec_ms : -1;
}

/*
 * metal15 (fetchult63): "PanVK loaded in" 1.8-2.2 s in backboardd, 2.4-3.8 s in AegirPoster, 4.9 s in Settings, 5.5-7.8 s
 * in PosterBoard, while the device itself opened in ~0.2 s: the load is most of a Metal app's start. What it waits on:
 * this thread's CPU time (dyld and the library's initializers), the task's page faults and page-ins (reads from the
 * disk), and how much of the library's file was in memory before (mincore).
 */
static void task_events(int *faults, int *pageins, int *cow)
{
	task_events_info_data_t ev;
	mach_msg_type_number_t n = TASK_EVENTS_INFO_COUNT;
	*faults = *pageins = *cow = 0;
	if (task_info(mach_task_self(), TASK_EVENTS_INFO, (task_info_t)&ev, &n) == KERN_SUCCESS) {
		*faults = ev.faults;
		*pageins = ev.pageins;
		*cow = ev.cow_faults;
	}
}

static double thread_cpu_ms(void)
{
	thread_basic_info_data_t ti;
	mach_msg_type_number_t n = THREAD_BASIC_INFO_COUNT;
	mach_port_t self = mach_thread_self();
	double ms = 0;
	if (thread_info(self, THREAD_BASIC_INFO, (thread_info_t)&ti, &n) == KERN_SUCCESS)
		ms = (ti.user_time.seconds + ti.system_time.seconds) * 1000.0 +
		     (ti.user_time.microseconds + ti.system_time.microseconds) / 1000.0;
	mach_port_deallocate(mach_task_self(), self);
	return ms;
}

/* percent of the file's pages in memory (-1: unknown), and its size */
static int resident_percent(const char *path, size_t *kb)
{
	*kb = 0;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -1;
	struct stat st;
	if (fstat(fd, &st) != 0 || st.st_size <= 0) {
		close(fd);
		return -1;
	}
	*kb = (size_t)st.st_size / 1024;
	void *map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (map == MAP_FAILED)
		return -1;
	size_t page = (size_t)getpagesize(), pages = ((size_t)st.st_size + page - 1) / page, in = 0;
	char *vec = (char *)malloc(pages);
	int pct = -1;
	if (vec && mincore((caddr_t)map, (size_t)st.st_size, vec) == 0) {
		for (size_t i = 0; i < pages; i++)
			in += (vec[i] & 1) ? 1 : 0;
		pct = pages ? (int)(in * 100 / pages) : -1;
	}
	free(vec);
	munmap(map, (size_t)st.st_size);
	return pct;
}

/*
 * metal15: PanVK's and this driver's code held in memory (mlock of their __TEXT in backboardd, which lives as long as
 * the system), so a process that loads them later finds every page there instead of reading it again.
 * metal16 (fetchult65): mlock was refused (EPERM), and the load was not waiting on the disk anyway (this thread's CPU =
 * the load's time, page-ins 0 after the first process): only with /var/sweet/pin now.
 */
static void pin_images(void)
{
	if (strncmp(getprogname(), "backboardd", 10) != 0 || getenv("SWEET_NOPIN") || access("/var/sweet/pin", F_OK) != 0)
		return;
	for (uint32_t i = 0; i < _dyld_image_count(); i++) {
		const char *path = _dyld_get_image_name(i);
		if (!path || !(strstr(path, "SweetMTLDriver") || strstr(path, "libvulkan_panfrost")))
			continue;
		const struct mach_header_64 *mh = (const struct mach_header_64 *)_dyld_get_image_header(i);
		uint64_t text = 0;
		const struct load_command *lc = (const struct load_command *)(mh + 1);
		for (uint32_t k = 0; k < mh->ncmds; k++) {
			if (lc->cmd == LC_SEGMENT_64 && strcmp(((const struct segment_command_64 *)lc)->segname, "__TEXT") == 0)
				text = ((const struct segment_command_64 *)lc)->vmsize;
			lc = (const struct load_command *)((const char *)lc + lc->cmdsize);
		}
		int rc = text ? mlock(mh, (size_t)text) : -1;
		const char *name = strrchr(path, '/');
		sm2_log("metal15: %s: %llu KB of code held in memory: %s", name ? name + 1 : path, (unsigned long long)(text / 1024),
			rc == 0 ? "ok" : strerror(errno));
	}
}

/*
 * metal17 (fetchult66): the Pride wallpapers now get past their missing selector and draw, then die 16 times out of 16
 * on SIGSEGV at address 0x18 (a NULL returned to them, read at +0x18), inside shared-cache code whose local names the
 * kernel's backtrace cannot give. Two reporters, both writing to this log:
 *  - every process with the driver: an uncaught Objective-C exception is logged (name, reason, first frames) before the
 *    handler it had runs (Photos, Messages and Settings have died on exceptions before);
 *  - processes in /var/sweet/crashlog (one name a line; without the file: PridePosterExtension and MobileSlideShow):
 *    on SIGSEGV, SIGBUS, SIGILL, SIGTRAP or SIGABRT, the registers, the code around the crash and around the return
 *    address (the call that returned NULL: its target, or the selector loaded before it), and 32 frames named with
 *    dladdr (image and nearest exported symbol). Then the default action, so the crash goes on as before.
 */
static bool crashlog_process(void)
{
	const char *me = getprogname();
	FILE *f = fopen("/var/sweet/crashlog", "r");
	if (!f)
		return me && (!strcmp(me, "PridePosterExtension") || !strcmp(me, "MobileSlideShow"));
	char line[128];
	bool yes = false;
	while (!yes && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		yes = line[0] && me && !strcmp(line, me);
	}
	fclose(f);
	return yes;
}

static bool safe_read(uint64_t addr, void *out, size_t len)
{
	vm_size_t got = 0;
	return addr && vm_read_overwrite(mach_task_self(), (vm_address_t)addr, (vm_size_t)len, (vm_address_t)out, &got) == KERN_SUCCESS &&
	    got == len;
}

static void describe(uint64_t addr, char *out, size_t size)
{
	Dl_info info;
	if (addr && dladdr((const void *)addr, &info) && info.dli_fname) {
		const char *image = strrchr(info.dli_fname, '/');
		image = image ? image + 1 : info.dli_fname;
		if (info.dli_sname)
			snprintf(out, size, "%s+0x%llx (%s+0x%llx)", image, (unsigned long long)(addr - (uint64_t)info.dli_fbase),
			    info.dli_sname, (unsigned long long)(addr - (uint64_t)info.dli_saddr));
		else
			snprintf(out, size, "%s+0x%llx", image, (unsigned long long)(addr - (uint64_t)info.dli_fbase));
	} else {
		snprintf(out, size, "?");
	}
}

/* the code from `from` (16 words), and what a call at `call` went to: a bl's target, a blr's register, a selector in x1 */
static void crash_code(const char *what, uint64_t from, uint64_t call, const uint64_t regs[32])
{
	uint32_t words[16];
	if (!safe_read(from, words, sizeof(words))) {
		sm2_log("metal17 crash: %s: code at 0x%llx not readable", what, (unsigned long long)from);
		return;
	}
	char hex[16 * 9 + 1] = {};
	for (int i = 0; i < 16; i++)
		snprintf(hex + i * 9, 10, "%08x ", words[i]);
	sm2_log("metal17 crash: %s: code from 0x%llx: %s", what, (unsigned long long)from, hex);
	if (!call)
		return;
	/* registers worked out from adrp/add/ldr in the words before the call (x1 = the selector of an objc_msgSend) */
	uint64_t known[32] = {}, value[32] = {};
	char desc[200];
	for (uint64_t pc = from; pc < call; pc += 4) {
		uint32_t w = words[(pc - from) / 4];
		unsigned rd = w & 31, rn = (w >> 5) & 31;
		if ((w & 0x9f000000) == 0x90000000) {   /* adrp */
			int64_t imm = (int64_t)((((w >> 5) & 0x7ffff) << 2) | ((w >> 29) & 3));
			if (imm & (1 << 20))
				imm -= 1 << 21;
			value[rd] = (pc & ~0xfffULL) + (uint64_t)(imm << 12);
			known[rd] = 1;
		} else if ((w & 0xff800000) == 0x91000000 && known[rn]) {   /* add xd, xn, #imm{, lsl 12} */
			uint64_t imm = (w >> 10) & 0xfff;
			value[rd] = value[rn] + ((w & (1 << 22)) ? imm << 12 : imm);
			known[rd] = 1;
		} else if ((w & 0xffc00000) == 0xf9400000 && known[rn]) {   /* ldr xt, [xn, #imm*8] */
			uint64_t loaded = 0;
			known[rd] = safe_read(value[rn] + ((w >> 10) & 0xfff) * 8, &loaded, 8);
			value[rd] = loaded;
		} else {
			known[rd] = 0;
		}
	}
	/* metal18: every bl of the window, with its target, and the selector when the target is an objc_msgSend stub
	 * (adrp x1 / ldr x1 / adrp x16 / ldr x16 / br x16: iOS 16's frameworks call through those, so x1 is set inside) */
	for (int i = 0; i < 16; i++) {
		uint32_t b = words[i];
		if ((b & 0xfc000000) != 0x94000000)
			continue;
		int64_t imm = (int64_t)(b & 0x3ffffff);
		if (imm & (1 << 25))
			imm -= 1 << 26;
		const uint64_t at = from + (uint64_t)i * 4, target = at + (uint64_t)(imm * 4);
		char tdesc[160], sel[96] = "";
		describe(target, tdesc, sizeof(tdesc));
		uint32_t stub[2];
		if (safe_read(target, stub, sizeof(stub)) && (stub[0] & 0x9f00001f) == 0x90000001 && (stub[1] & 0xffc003ff) == 0xf9400021) {
			int64_t page = (int64_t)((((stub[0] >> 5) & 0x7ffff) << 2) | ((stub[0] >> 29) & 3));
			if (page & (1 << 20))
				page -= 1 << 21;
			const uint64_t ref = (target & ~0xfffULL) + (uint64_t)(page << 12) + ((stub[1] >> 10) & 0xfff) * 8;
			uint64_t name = 0;
			if (safe_read(ref, &name, 8) && safe_read(name, sel, sizeof(sel) - 1))
				sel[sizeof(sel) - 1] = 0;
			else
				sel[0] = 0;
		}
		sm2_log("metal17 crash: %s: bl at 0x%llx -> %s%s%s%s", what, (unsigned long long)at, tdesc, sel[0] ? " = objc_msgSend [x0 " : "",
		    sel, sel[0] ? "]" : "");
	}
	uint32_t w = words[(call - from) / 4];
	if ((w & 0xfc000000) == 0x94000000) {   /* bl */
		int64_t imm = (int64_t)(w & 0x3ffffff);
		if (imm & (1 << 25))
			imm -= 1 << 26;
		uint64_t target = call + (uint64_t)(imm * 4);
		describe(target, desc, sizeof(desc));
		sm2_log("metal17 crash: %s: the call at 0x%llx went to 0x%llx = %s", what, (unsigned long long)call,
		    (unsigned long long)target, desc);
	} else if ((w & 0xfffffc1f) == 0xd63f0000) {   /* blr xn */
		unsigned n = (w >> 5) & 31;
		describe(regs[n], desc, sizeof(desc));
		sm2_log("metal17 crash: %s: the call at 0x%llx went through x%u (now 0x%llx = %s)", what, (unsigned long long)call, n,
		    (unsigned long long)regs[n], desc);
	}
	if (known[1]) {
		char sel[96] = {};
		if (safe_read(value[1], sel, sizeof(sel) - 1) && sel[0] >= 'A' && sel[0] <= 'z')
			sm2_log("metal17 crash: %s: x1 before the call: \"%s\"", what, sel);
		else
			sm2_log("metal17 crash: %s: x1 before the call: 0x%llx", what, (unsigned long long)value[1]);
	}
}

static void crash_signal(int sig, siginfo_t *info, void *context)
{
	ucontext_t *uc = (ucontext_t *)context;
	uint64_t regs[32] = {}, pc = 0, lr = 0, fp = 0, sp = 0;
	if (uc && uc->uc_mcontext) {
		for (int i = 0; i < 29; i++)
			regs[i] = uc->uc_mcontext->__ss.__x[i];
		pc = (uint64_t)__darwin_arm_thread_state64_get_pc(uc->uc_mcontext->__ss);
		lr = (uint64_t)__darwin_arm_thread_state64_get_lr(uc->uc_mcontext->__ss);
		fp = (uint64_t)__darwin_arm_thread_state64_get_fp(uc->uc_mcontext->__ss);
		sp = (uint64_t)__darwin_arm_thread_state64_get_sp(uc->uc_mcontext->__ss);
		regs[29] = fp;
		regs[30] = lr;
	}
	char where[200], back[200];
	describe(pc, where, sizeof(where));
	describe(lr, back, sizeof(back));
	uint64_t tid = 0;
	pthread_threadid_np(NULL, &tid);
	sm2_log("metal17 crash: signal %d at 0x%llx (address 0x%llx), thread %llu%s: pc %s, lr %s", sig, (unsigned long long)pc,
	    (unsigned long long)(uintptr_t)(info ? info->si_addr : 0), (unsigned long long)tid, pthread_main_np() ? " (main)" : "", where, back);
	for (int i = 0; i < 32; i += 8)
		sm2_log("metal17 crash: x%d-x%d %llx %llx %llx %llx %llx %llx %llx %llx%s", i, i + 7, (unsigned long long)regs[i],
		    (unsigned long long)regs[i + 1], (unsigned long long)regs[i + 2], (unsigned long long)regs[i + 3], (unsigned long long)regs[i + 4],
		    (unsigned long long)regs[i + 5], (unsigned long long)regs[i + 6], (unsigned long long)regs[i + 7], i == 24 ? " (x29 fp, x30 lr)" : "");
	sm2_log("metal17 crash: sp 0x%llx", (unsigned long long)sp);
	if (pc)
		crash_code("at the crash", pc - 48, 0, regs);
	if (lr >= 64)
		crash_code("before the return address", lr - 60, lr - 4, regs);
	/* frames: the crash, its return address, then the frame-pointer chain */
	uint64_t frame[34] = {pc, lr};
	int n = 2;
	for (uint64_t f = fp; f && n < 34; n++) {
		uint64_t pair[2];
		if (!safe_read(f, pair, sizeof(pair)) || !pair[1])
			break;
		frame[n] = pair[1];
		if (pair[0] <= f)
			break;
		f = pair[0];
	}
	for (int i = 0; i < n; i++) {
		describe(frame[i], where, sizeof(where));
		sm2_log("metal17 crash: #%d 0x%llx %s", i, (unsigned long long)frame[i], where);
	}
	signal(sig, SIG_DFL);   /* the fault happens again on return, now with the default action: the crash as before */
	if (sig == SIGABRT || sig == SIGTRAP)
		raise(sig);
}

/*
 * metal17 (fps, fetchult66): where CoreAnimation's frame threads wait. While something moves, backboardd's
 * "com.apple.coreanimation.display.primary" thread runs ~50-75 % of the time (the kernel's profiler sees only that
 * part), the GPU is ~75 % busy, and frames come 17-50 ms apart: what the thread waits for between frames (a vsync, a
 * semaphore of CoreAnimation's own, this driver, the kernel) decides what to fix first. A thread of backboardd looks at
 * the display and render-server threads every 4 ms (metal19; 2 ms before): running, or waiting where (its stack: the pc,
 * the return address and the frame-pointer chain, 10 deep, read from the waiting thread's saved state). Every 10 s one
 * line a thread (running / waiting / other) and its 6 most frequent waiting stacks, each frame named by dladdr (image
 * and nearest exported symbol). /var/sweet/nowaitprof, or the abtest token "noprof" (SWEET_NOPROF): no sampler at all.
 */
namespace {
struct WaitStack { uint64_t key; uint32_t count; uint8_t depth; uint64_t frames[10]; };
struct WaitThread {
	const char *name;
	thread_act_t port;
	uint32_t running, waiting, other, lost;
	uint64_t stack_low, stack_high;         /* metal19: the thread's stack, for reading its frames in place */
	WaitStack stacks[256];
	uint32_t tick;                          /* air3: every other running sample is a CPU sample */
};
/*
 * air3: on air, the display thread hands its frame's work to a kept thread of 16 MB and waits (tools/air/
 * sweet_air_worker.cpp): "sweet-air-display" is watched too, and CPU-sampled like the display thread, so the CPU
 * profile is the frame's: CoreAnimation's own work and the driver's.
 */
WaitThread g_wait_threads[3] = {
	{ "com.apple.coreanimation.display.primary", MACH_PORT_NULL, 0, 0, 0, 0, 0, 0, {}, 0 },
	{ "com.apple.coreanimation.render-server", MACH_PORT_NULL, 0, 0, 0, 0, 0, 0, {}, 0 },
	{ "sweet-air-display", MACH_PORT_NULL, 0, 0, 0, 0, 0, 0, {}, 0 },
};
bool g_watch_air;                               /* air3: backboardd on air: the third is looked for */
/*
 * metal18 (fps, fetchult67): who uses the display thread's CPU. While it runs, it is stopped for a moment
 * (thread_suspend), its stack read (pc, lr, frame pointers) and it goes on.
 *
 * metal19 (fetchult68: the metal18 profile was flat -- the 10 commonest exact addresses held 9 % of the samples, so
 * it named nothing): samples by FUNCTION. Each image's function starts come from its LC_FUNCTION_STARTS (stripped
 * images keep it; the dyld cache's images too), so every frame is counted for the function it is in: "self" for the
 * innermost frame in this driver, PanVK, QuartzCore or Metal (system libraries below them -- memcpy, malloc, objc,
 * kernel calls -- count for their caller), "inclusive" for every such function anywhere on the stack, once a sample.
 * Every 10 s: the split by image as in metal18, then the functions with the most inclusive and self samples, as
 * offsets of their first instruction from the image's header (exactly the addresses in the unstripped binaries:
 * metal2-symbols, the panvk-ios symbols). One sample every 8 ms of running (4 ms in metal18), and the frames are read
 * from the stopped thread's own stack, not one vm_read_overwrite each: the thread is held for a few microseconds.
 */
enum { IMG_DRIVER, IMG_PANVK, IMG_QUARTZ, IMG_METAL, IMG_COUNT };
struct ImageRange { const char *name; uint64_t start, end; uint32_t *funcs; uint32_t nfuncs; };
ImageRange g_images[IMG_COUNT] = { { "SweetMTLDriver", 0, 0, NULL, 0 }, { "libvulkan_panfrost", 0, 0, NULL, 0 },
	{ "QuartzCore", 0, 0, NULL, 0 }, { "Metal.framework", 0, 0, NULL, 0 } };
struct FnCount { uint64_t key; uint32_t self, incl; };
const unsigned kFnTable = 8192;
FnCount g_fn_counts[kFnTable];
uint32_t g_cpu_samples, g_cpu_image[IMG_COUNT + 1], g_cpu_driver_anywhere, g_cpu_lost, g_cpu_deep;
}

/* the function starts of an image, from its LC_FUNCTION_STARTS: offsets from its header, ascending (NULL if none) */
static uint32_t *function_starts(const struct mach_header_64 *mh, intptr_t slide, uint32_t *count)
{
	const struct load_command *lc = (const struct load_command *)(mh + 1);
	const struct segment_command_64 *text = NULL, *linkedit = NULL;
	const struct linkedit_data_command *starts = NULL;
	for (uint32_t k = 0; k < mh->ncmds; k++) {
		if (lc->cmd == LC_SEGMENT_64) {
			const struct segment_command_64 *seg = (const struct segment_command_64 *)lc;
			if (!strcmp(seg->segname, "__TEXT"))
				text = seg;
			else if (!strcmp(seg->segname, "__LINKEDIT"))
				linkedit = seg;
		} else if (lc->cmd == LC_FUNCTION_STARTS) {
			starts = (const struct linkedit_data_command *)lc;
		}
		lc = (const struct load_command *)((const char *)lc + lc->cmdsize);
	}
	*count = 0;
	if (!text || !linkedit || !starts || starts->datasize == 0 || starts->datasize > (32u << 20))
		return NULL;
	/* where dyld itself finds __LINKEDIT content; copied with vm_read_overwrite, so a wrong guess cannot fault */
	const uint64_t at = linkedit->vmaddr + (uint64_t)slide - linkedit->fileoff + starts->dataoff;
	uint8_t *data = (uint8_t *)malloc(starts->datasize);
	if (!data)
		return NULL;
	if (!safe_read(at, data, starts->datasize)) {
		free(data);
		return NULL;
	}
	uint32_t n = 0;
	for (uint32_t i = 0; i < starts->datasize; i++)
		n += (data[i] & 0x80) == 0;     /* one ULEB128 a start (the final 0 too) */
	uint32_t *out = (uint32_t *)malloc(sizeof(uint32_t) * (n ? n : 1));
	if (!out) {
		free(data);
		return NULL;
	}
	uint64_t offset = 0;    /* the first delta is from the start of __TEXT, which is the header */
	uint32_t kept = 0;
	for (uint32_t i = 0; i < starts->datasize;) {
		uint64_t delta = 0;
		unsigned shift = 0;
		uint8_t byte;
		do {
			byte = data[i++];
			delta |= (uint64_t)(byte & 0x7f) << shift;
			shift += 7;
		} while ((byte & 0x80) && i < starts->datasize && shift < 64);
		if (delta == 0)
			break;
		offset += delta;
		if (offset > 0xffffffffull)
			break;
		out[kept++] = (uint32_t)offset;
	}
	free(data);
	*count = kept;
	return out;
}

static void cpuprof_images(void)
{
	for (uint32_t i = 0; i < _dyld_image_count(); i++) {
		const char *path = _dyld_get_image_name(i);
		const struct mach_header_64 *mh = (const struct mach_header_64 *)_dyld_get_image_header(i);
		if (!path || !mh)
			continue;
		for (ImageRange &r : g_images) {
			if (r.start || !strstr(path, r.name))
				continue;
			const struct load_command *lc = (const struct load_command *)(mh + 1);
			for (uint32_t k = 0; k < mh->ncmds; k++) {
				if (lc->cmd == LC_SEGMENT_64 && !strcmp(((const struct segment_command_64 *)lc)->segname, "__TEXT")) {
					r.start = (uint64_t)mh;
					r.end = (uint64_t)mh + ((const struct segment_command_64 *)lc)->vmsize;
				}
				lc = (const struct load_command *)((const char *)lc + lc->cmdsize);
			}
			r.funcs = function_starts(mh, _dyld_get_image_vmaddr_slide(i), &r.nfuncs);
			sm2_log("metal19 cpu: %s: %u function starts%s", r.name, r.nfuncs, r.funcs ? "" : " (none: exact addresses)");
		}
	}
}

static int image_of(uint64_t pc)
{
	for (int i = 0; i < IMG_COUNT; i++)
		if (pc >= g_images[i].start && pc < g_images[i].end)
			return i;
	return IMG_COUNT;
}

/* the start of the function holding `off` (an offset in the image), or `off` itself without a table */
static uint32_t function_of(const ImageRange &r, uint64_t off)
{
	if (!r.funcs || r.nfuncs == 0 || off < r.funcs[0])
		return (uint32_t)off;
	uint32_t lo = 0, hi = r.nfuncs - 1;
	while (lo < hi) {
		const uint32_t mid = (lo + hi + 1) / 2;
		if (r.funcs[mid] <= off)
			lo = mid;
		else
			hi = mid - 1;
	}
	return r.funcs[lo];
}

static FnCount *fn_slot(uint64_t key)
{
	uint64_t h = key * 0x9e3779b97f4a7c15ull;
	for (unsigned probe = 0; probe < 64; probe++) {
		FnCount &e = g_fn_counts[((h >> 51) + probe) & (kFnTable - 1)];
		if (e.key == 0)
			e.key = key;
		if (e.key == key)
			return &e;
	}
	g_cpu_lost++;
	return NULL;
}

/* metal20: 128 frames (metal19 read 40, and 80 % of the display thread's stacks were deeper) */
static const int kCpuDepth = 128;

/* the display thread is running: stop it for its stack (no allocation, no lock, no system call while it is stopped) */
static void cpuprof_sample(WaitThread &w)
{
	uint64_t frames[kCpuDepth];
	int depth = 0;
	if (thread_suspend(w.port) != KERN_SUCCESS)
		return;
	arm_thread_state64_t st;
	mach_msg_type_number_t sc = ARM_THREAD_STATE64_COUNT;
	if (thread_get_state(w.port, ARM_THREAD_STATE64, (thread_state_t)&st, &sc) == KERN_SUCCESS) {
		const uint64_t sp = (uint64_t)__darwin_arm_thread_state64_get_sp(st);
		frames[depth++] = (uint64_t)__darwin_arm_thread_state64_get_pc(st);
		frames[depth++] = (uint64_t)__darwin_arm_thread_state64_get_lr(st);
		/* frame records lie between the stopped thread's sp and its stack's top: read in place, nothing else */
		const bool inplace = w.stack_high != 0 && sp >= w.stack_low && sp < w.stack_high;
		for (uint64_t fp = (uint64_t)__darwin_arm_thread_state64_get_fp(st); fp && depth < kCpuDepth;) {
			uint64_t pair[2];
			if (inplace) {
				if (fp < sp || fp + 16 > w.stack_high || (fp & 7))
					break;
				memcpy(pair, (const void *)fp, sizeof(pair));
			} else if (!safe_read(fp, pair, sizeof(pair))) {
				break;
			}
			if (!pair[1])
				break;
			frames[depth++] = pair[1];
			if (pair[0] <= fp)
				break;
			fp = pair[0];
		}
	}
	thread_resume(w.port);
	if (depth == 0)
		return;
	g_cpu_samples++;
	g_cpu_deep += depth >= kCpuDepth;
	int innermost = IMG_COUNT;
	bool driver = false;
	uint64_t seen[kCpuDepth];
	int nseen = 0;
	for (int i = 0; i < depth; i++) {
		const int img = image_of(frames[i]);
		if (img == IMG_COUNT)
			continue;
		/* a return address points past its call: one byte back is in the calling function (the pc, frame 0, is not) */
		const uint64_t at = frames[i] - g_images[img].start - (i > 0 ? 1 : 0);
		const uint64_t key = ((uint64_t)(img + 1) << 32) | function_of(g_images[img], at);
		if (img == IMG_DRIVER)
			driver = true;
		if (innermost == IMG_COUNT) {
			innermost = img;
			if (FnCount *e = fn_slot(key))
				e->self++;
		}
		bool dup = false;
		for (int k = 0; k < nseen && !dup; k++)
			dup = seen[k] == key;
		if (!dup) {
			seen[nseen++] = key;
			if (FnCount *e = fn_slot(key))
				e->incl++;
		}
	}
	g_cpu_image[innermost]++;
	g_cpu_driver_anywhere += driver ? 1 : 0;
}

/* `rows` functions of image `img` with the most samples (inclusive or self), into lines of at most 30 entries */
static void cpuprof_top(const char *phase, int img, bool inclusive, int rows)
{
	char line[600];
	int len = 0, in_line = 0, part = 1;
	for (int rank = 0; rank < rows; rank++) {
		FnCount *best = NULL;
		uint32_t best_v = 0;
		for (FnCount &e : g_fn_counts) {
			if (e.key == 0 || (int)(e.key >> 32) != img + 1)
				continue;
			const uint32_t v = inclusive ? e.incl : e.self;
			if (v && !(v & 0x80000000u) && v > best_v) {
				best = &e;
				best_v = v;
			}
		}
		if (!best)
			break;
		if (in_line == 0)
			len = snprintf(line, sizeof(line), "metal19 cpu fn%s%s: %s %s %d (offset:samples):", phase[0] ? " ab=" : "", phase,
			    g_images[img].name, inclusive ? "inclusive" : "self", part);
		len += snprintf(line + len, sizeof(line) - (size_t)len, " 0x%x:%u", (uint32_t)best->key, best_v);
		/* taken: zero this count for the next rank, keep the other for its own list */
		if (inclusive)
			best->incl |= 0x80000000u;
		else
			best->self |= 0x80000000u;
		if (++in_line == 30 || len > (int)sizeof(line) - 40) {
			sm2_logs(line);
			in_line = 0;
			part++;
		}
	}
	if (in_line)
		sm2_logs(line);
	/* the taken marks off again */
	for (FnCount &e : g_fn_counts) {
		if (inclusive && (e.incl & 0x80000000u))
			e.incl &= 0x7fffffffu;
		if (!inclusive && (e.self & 0x80000000u))
			e.self &= 0x7fffffffu;
	}
}

static void cpuprof_report(const char *phase)
{
	if (!g_cpu_samples)
		return;
	const uint32_t n = g_cpu_samples;
	sm2_log("metal18 cpu%s%s: %s, %u samples while running: innermost in this driver %u%%, PanVK %u%%, QuartzCore %u%%, "
	    "Metal %u%%, other %u%%; this driver anywhere on the stack %u%% (metal20: %u stacks of %d frames or more, %u functions not counted)",
	    phase[0] ? " ab=" : "", phase, g_watch_air ? "display thread + sweet-air-display (air3)" : "display thread", n,
	    g_cpu_image[IMG_DRIVER] * 100 / n, g_cpu_image[IMG_PANVK] * 100 / n, g_cpu_image[IMG_QUARTZ] * 100 / n,
	    g_cpu_image[IMG_METAL] * 100 / n, g_cpu_image[IMG_COUNT] * 100 / n, g_cpu_driver_anywhere * 100 / n, g_cpu_deep, kCpuDepth, g_cpu_lost);
	cpuprof_top(phase, IMG_DRIVER, true, 60);
	cpuprof_top(phase, IMG_DRIVER, false, 40);
	cpuprof_top(phase, IMG_PANVK, true, 30);
	cpuprof_top(phase, IMG_PANVK, false, 30);
	cpuprof_top(phase, IMG_QUARTZ, true, 20);
	cpuprof_top(phase, IMG_QUARTZ, false, 20);
	memset(g_fn_counts, 0, sizeof(g_fn_counts));
	memset(g_cpu_image, 0, sizeof(g_cpu_image));
	g_cpu_samples = g_cpu_driver_anywhere = g_cpu_lost = g_cpu_deep = 0;
}

static void waitprof_find(void)
{
	thread_act_array_t list = NULL;
	mach_msg_type_number_t count = 0;
	if (task_threads(mach_task_self(), &list, &count) != KERN_SUCCESS)
		return;
	for (mach_msg_type_number_t i = 0; i < count; i++) {
		bool kept = false;
		thread_extended_info_data_t ei;
		mach_msg_type_number_t n = THREAD_EXTENDED_INFO_COUNT;
		if (thread_info(list[i], THREAD_EXTENDED_INFO, (thread_info_t)&ei, &n) == KERN_SUCCESS) {
			for (WaitThread &w : g_wait_threads) {
				if (w.port == MACH_PORT_NULL && !strcmp(ei.pth_name, w.name)) {
					/* metal19: its stack's range, for reading its frames in place */
					pthread_t pt = pthread_from_mach_thread_np(list[i]);
					/* air3: the kept thread of 16 MB names itself as the display thread for a moment (kernel 0170) */
					if (&w == &g_wait_threads[0] && pt && pthread_get_stacksize_np(pt) == (size_t)(16 << 20))
						continue;
					w.port = list[i];
					if (pt) {
						w.stack_high = (uint64_t)(uintptr_t)pthread_get_stackaddr_np(pt);
						w.stack_low = w.stack_high - (uint64_t)pthread_get_stacksize_np(pt);
					}
					kept = true;
					sm2_log("metal17 waits: watching \"%s\" (stack %#llx-%#llx)", w.name, (unsigned long long)w.stack_low,
					    (unsigned long long)w.stack_high);
					break;
				}
			}
		}
		if (!kept)
			mach_port_deallocate(mach_task_self(), list[i]);
	}
	vm_deallocate(mach_task_self(), (vm_address_t)list, count * sizeof(*list));
}

static void waitprof_sample(WaitThread &w)
{
	thread_basic_info_data_t bi;
	mach_msg_type_number_t n = THREAD_BASIC_INFO_COUNT;
	if (thread_info(w.port, THREAD_BASIC_INFO, (thread_info_t)&bi, &n) != KERN_SUCCESS) {
		mach_port_deallocate(mach_task_self(), w.port);
		w.port = MACH_PORT_NULL;
		w.stack_low = w.stack_high = 0;
		return;
	}
	if (bi.run_state == TH_STATE_RUNNING) {
		w.running++;
		/* the display thread's CPU, every other sample: 8 ms (/var/sweet/nocpuprof: off) */
		static int cpuprof = -1;
		if (cpuprof < 0) {
			cpuprof = access("/var/sweet/nocpuprof", F_OK) != 0;
			if (cpuprof)
				cpuprof_images();
		}
		if (cpuprof && (&w == &g_wait_threads[0] || &w == &g_wait_threads[2]) && (++w.tick & 1))
			cpuprof_sample(w);
		return;
	}
	if (bi.run_state != TH_STATE_WAITING && bi.run_state != TH_STATE_UNINTERRUPTIBLE) {
		w.other++;
		return;
	}
	w.waiting++;
	arm_thread_state64_t st;
	mach_msg_type_number_t sc = ARM_THREAD_STATE64_COUNT;
	if (thread_get_state(w.port, ARM_THREAD_STATE64, (thread_state_t)&st, &sc) != KERN_SUCCESS)
		return;
	uint64_t frames[10];
	int depth = 0;
	frames[depth++] = (uint64_t)__darwin_arm_thread_state64_get_pc(st);
	frames[depth++] = (uint64_t)__darwin_arm_thread_state64_get_lr(st);
	for (uint64_t fp = (uint64_t)__darwin_arm_thread_state64_get_fp(st); fp && depth < 10;) {
		uint64_t pair[2];
		if (!safe_read(fp, pair, sizeof(pair)) || !pair[1])
			break;
		frames[depth++] = pair[1];
		if (pair[0] <= fp)
			break;
		fp = pair[0];
	}
	uint64_t key = 1469598103934665603ULL;
	for (int i = 0; i < depth; i++)
		key = (key ^ frames[i]) * 1099511628211ULL;
	for (unsigned probe = 0; probe < 256; probe++) {
		WaitStack &e = w.stacks[(key + probe) & 255];
		if (e.count == 0) {
			e.key = key;
			e.depth = (uint8_t)depth;
			memcpy(e.frames, frames, sizeof(uint64_t) * depth);
		}
		if (e.key == key) {
			e.count++;
			return;
		}
	}
	w.lost++;
}

static void waitprof_report(const char *phase)
{
	for (WaitThread &w : g_wait_threads) {
		const uint32_t total = w.running + w.waiting + w.other;
		if (total == 0)
			continue;
		sm2_log("metal17 waits%s%s: \"%s\": %u samples: running %u%%, waiting %u%%, other %u%%", phase[0] ? " ab=" : "", phase,
		    w.name, total, w.running * 100 / total, w.waiting * 100 / total, w.other * 100 / total);
		for (int rank = 0; rank < 6; rank++) {
			WaitStack *best = NULL;
			for (WaitStack &e : w.stacks)
				if (e.count && (!best || e.count > best->count))
					best = &e;
			if (!best)
				break;
			char line[560];
			int len = snprintf(line, sizeof(line), "metal17 waits: #%d %u%% of the samples:", rank + 1, best->count * 100 / total);
			for (int i = 0; i < best->depth && len < (int)sizeof(line) - 60; i++) {
				char d[120];
				describe(best->frames[i], d, sizeof(d));
				len += snprintf(line + len, sizeof(line) - (size_t)len, " %s", d);
			}
			sm2_logs(line);
			best->count = 0;   /* taken: the next rank finds the next one */
		}
		memset(w.stacks, 0, sizeof(w.stacks));
		w.running = w.waiting = w.other = w.lost = 0;
	}
}

static NSUncaughtExceptionHandler *previous_exception_handler;
static void uncaught_exception(NSException *exception)
{
	sm2_log("metal17 exception: %s: %s", exception.name.UTF8String ?: "?", exception.reason.UTF8String ?: "(no reason)");
	NSArray<NSString *> *frames = exception.callStackSymbols;
	for (NSUInteger i = 0; i < frames.count && i < 24; i++)
		sm2_log("metal17 exception: %s", frames[i].UTF8String);
	if (previous_exception_handler)
		previous_exception_handler(exception);
}

static void install_reporters(void)
{
	previous_exception_handler = NSGetUncaughtExceptionHandler();
	NSSetUncaughtExceptionHandler(uncaught_exception);
	if (!crashlog_process())
		return;
	struct sigaction sa = {};
	sa.sa_sigaction = crash_signal;
	sa.sa_flags = SA_SIGINFO;
	sigemptyset(&sa.sa_mask);
	const int sigs[] = {SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGABRT};
	for (int s : sigs)
		sigaction(s, &sa, NULL);
	sm2_log("metal17: crashes of this process are described here (crashlog)");
}

/* Metal validation failures abort by default; in allowed processes they are logged (5 = NSLog), as in ios-flame. */
__attribute__((constructor)) static void sm2_loaded(void)
{
	if (!allowed())
		return;
	sm2_log("bundle loaded (allowed, uid %d), %.0f ms after exec", getuid(), ms_since_exec());
	install_reporters();   /* metal17 */
	ca_plain_framebuffer();
	void (*set)(unsigned, unsigned) = (void (*)(unsigned, unsigned))dlsym(RTLD_DEFAULT, "MTLFailureTypeSetErrorModeType");
	for (unsigned t = 0; set && t < 5; t++)
		set(t, 5);
}

/*
 * Device queries the runtime has no measured answer for: the frontend logs "no device answer" and returns 0 for them
 * (mtltest, 2026-11-14). The Mali-G52 r1 MC2's own values, so callers that size work by them get real numbers.
 */
static void answer_gaps(id device)
{
	static const struct { const char *sel; uint64_t value; } answers[] = {
		{ "gpuCoreCount", 2 },                          /* MC2: two shader cores */
		{ "maxComputeThreadgroupMemory", 16384 },       /* Metal's minimum; PanVK v7 shared memory is no smaller */
		{ "maxVertexAmplificationCount", 1 },           /* no vertex amplification */
		{ "isLargeMRTSupported", 0 },
		{ "supportsComputeCompressedTextureWrite", 0 },
		{ "supportsConditionalLoadStore", 0 },
	};
	Class cls = object_getClass(device);
	for (size_t i = 0; i < sizeof(answers) / sizeof(answers[0]); i++) {
		SEL sel = sel_registerName(answers[i].sel);
		uint64_t value = answers[i].value;
		Method m = class_getInstanceMethod(cls, sel);
		const char *types = m ? method_getTypeEncoding(m) : "Q16@0:8";
		/* integers and BOOLs come back in x0 alike */
		class_replaceMethod(cls, sel, imp_implementationWithBlock(^uint64_t(id me) {
			(void)me;
			return value;
		}), types);
	}
	sm2_log("answers: gpuCoreCount 2, maxComputeThreadgroupMemory 16384, and 4 more");
}

/* limits: the table -[_MTLDevice limits] hands out, from the device's own answers (sweet_limits.h) */
static bool limit_of(void *about, const char *name, uint64_t *value)
{
	id device = (__bridge id)about;
	Class base = objc_getClass("_MTLDevice"), cls = object_getClass(device);
	SEL sel = sel_registerName(name);

	/* (only what the bridge or answer_gaps answers: _MTLDevice's own reads the empty table) */
	if (!class_respondsToSelector(cls, sel) || class_getMethodImplementation(cls, sel) == class_getMethodImplementation(base, sel))
		return false;
	*value = ((uint64_t (*)(id, SEL))objc_msgSend)(device, sel);
	return true;
}

static void fill_limits(id device)
{
	Class base = objc_getClass("_MTLDevice");
	Ivar ivar = base ? class_getInstanceVariable(base, "_limits") : NULL;
	const char *type = ivar ? ivar_getTypeEncoding(ivar) : NULL;
	static char left[2048];
	size_t size = 0;

	if (!type || ![device isKindOfClass:base]) {
		sm2_log("limits: no table of limits in _MTLDevice");
		return;
	}
	const ptrdiff_t at = ivar_getOffset(ivar);
	const size_t all = class_getInstanceSize(base);
	uint8_t *table = (uint8_t *)(__bridge void *)device + at;
	const int filled = at > 0 && (size_t)at < all ? sweet_limits_fill(table, all - (size_t)at, type, limit_of, (__bridge void *)device, left, sizeof(left), &size) : -1;
	uint32_t side[2] = {};
	const char *by_hand = "";

	/* where PhotosUICore of 16.7.16 reads them; put there if the type did not lead to it */
	if (at > 0 && (size_t)at + 140 <= all) {
		uint64_t w = 0, h = 0;

		memcpy(side, table + 132, sizeof(side));
		if (side[0] == 0 && side[1] == 0 && limit_of((__bridge void *)device, "maxTextureWidth2D", &w) &&
			limit_of((__bridge void *)device, "maxTextureHeight2D", &h)) {
			side[0] = (uint32_t)w;
			side[1] = (uint32_t)h;
			memcpy(table + 132, side, sizeof(side));
			by_hand = " (by hand)";
		}
	}
	sm2_log("limits: Metal's table of limits: %d fields filled of %zu bytes at %td%s; at 132 (the largest 2D texture, for Photos): %u %u%s", filled, size, at,
		filled < 0 ? " (its type does not read as expected)" : "", side[0], side[1], by_hand);
	const char *rest = filled < 0 ? type : left;
	for (int n = 0; n < 5 && *rest; n++, rest += strnlen(rest, 500))
		sm2_log("limits: %s: %.500s", filled < 0 ? "its type" : "still zero", rest);
}

/*
 * metal6 (2026-12-01): several configurations in one boot, one after another, for backboardd only. /var/sweet/abtest
 * holds one phase a line, "SECONDS NAME" (NAME: base, or switches joined by '+': nomemless = the device answers
 * supportsMemorylessRenderTargets NO, so QuartzCore may leave its memoryless tile scratch; nofbfetch = PanVK offers no
 * rasterization-order attachment access, so metal2vulkan makes no pass an input-attachment one and refuses the
 * framebuffer-fetch pipelines). /var/tmp/sweetab.state keeps "HASH INDEX START": the file's hash (a new file starts
 * again at phase 0), the phase and when it began (wall clock, so a crash loop moves on too). A phase with SECONDS > 0
 * ends with SIGTERM to backboardd once they have passed (launchd starts it again, in the next phase); the last line
 * should have 0: it stays. Every switch is logged, and the telemetry rows carry the phase's name.
 */
static char g_ab_name[64] = "";

static unsigned long ab_hash(const char *s)
{
	unsigned long h = 5381;
	for (; *s; s++)
		h = h * 33 + (unsigned char)*s;
	return h;
}

/*
 * metal9 (2026-12-03): SpringBoard ends with backboardd. A backboardd started again under a SpringBoard that kept running
 * leaves SpringBoard's system gestures registered with the old one: the swipe up from the bottom (unlock, home) did
 * nothing while every other touch worked, in both boots of drop-metal9 (sweetroot's restart, then the phase change; the
 * second boot came 156 s into phase 1). As on an iPhone, where SpringBoard exits when backboardd dies: launchd starts
 * both again and SpringBoard registers with the new backboardd.
 */
static void
ab_end_springboard(void)
{
	int mib[3] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL };
	size_t size = 0;

	if (sysctl(mib, 3, NULL, &size, NULL, 0) != 0 || size == 0)
		return;
	size += size / 4;
	struct kinfo_proc *procs = (struct kinfo_proc *)malloc(size);
	if (!procs)
		return;
	if (sysctl(mib, 3, procs, &size, NULL, 0) == 0) {
		for (size_t i = 0; i < size / sizeof(struct kinfo_proc); i++) {
			if (strcmp(procs[i].kp_proc.p_comm, "SpringBoard") == 0) {
				int rc = kill(procs[i].kp_proc.p_pid, SIGTERM);
				sm2_log("abtest: SpringBoard[%d] ends too (SIGTERM): %s", procs[i].kp_proc.p_pid, rc == 0 ? "ok" : strerror(errno));
			}
		}
	}
	free(procs);
}

/*
 * metal14 (2026-12-04): Reduce Transparency (Settings > Accessibility > Display & Text Size) for one phase, token "rt".
 * fetchult62: every frame of the home screen holds ~4 full-screen passes, one per blurred backdrop (CoreAnimation ends
 * its pass at each one, samples what is under it and begins again, loading every tile), at ~4.5 ms each; with Reduce
 * Transparency the backdrops are plain colours (a21s-ios27 forces it on for 60 fps on a G52 MP1). Set through
 * libAccessibility here, as the switch in Settings does (its notification reaches SpringBoard and the apps); the
 * user's own value is kept in /var/sweet/rt.orig the first time a phase changes it and put back by the first phase
 * without the token, so a test leaves the setting as the user had it.
 */
static void ab_reduce_transparency(bool want)
{
	void *ax = dlopen("/usr/lib/libAccessibility.dylib", RTLD_LAZY);
	void (*set)(unsigned char) = ax ? (void (*)(unsigned char))dlsym(ax, "_AXSSetEnhanceBackgroundContrastEnabled") : NULL;
	unsigned char (*get)(void) = ax ? (unsigned char (*)(void))dlsym(ax, "_AXSEnhanceBackgroundContrastEnabled") : NULL;
	int orig = -1;
	FILE *f = fopen("/var/sweet/rt.orig", "r");
	if (f) {
		if (fscanf(f, "%d", &orig) != 1)
			orig = -1;
		fclose(f);
	}
	if (!want && orig < 0)
		return;                 /* nothing was changed: the user's setting is untouched */
	if (!set || !get) {
		sm2_log("abtest: Reduce Transparency: libAccessibility has no setter (%p, %p)", (void *)set, (void *)get);
		return;
	}
	int was = get();
	if (want) {
		if (orig < 0 && (f = fopen("/var/sweet/rt.orig", "w")) != NULL) {
			fprintf(f, "%d\n", was);
			fclose(f);
			orig = was;
		}
		if (!was)
			set(1);
	} else {
		if (was != orig)
			set((unsigned char)orig);
		unlink("/var/sweet/rt.orig");
	}
	sm2_log("abtest: Reduce Transparency %s: was %d, the user's %d, now %d", want ? "on for this phase" : "as the user had it",
		was, orig, (int)get());
}

static void ab_apply(void)
{
	if (strncmp(getprogname(), "backboardd", 10) != 0)
		return;
	char text[1024] = "";
	int fd = open("/var/sweet/abtest", O_RDONLY);
	if (fd < 0)
		return;
	ssize_t n = read(fd, text, sizeof(text) - 1);
	close(fd);
	if (n <= 0)
		return;
	text[n] = 0;
	unsigned long hash = ab_hash(text);
	int secs[16];
	char names[16][64];
	int count = 0;
	int replay_delay = 0, replay_rounds = 0;
	for (char *line = strtok(text, "\n"); line && count < 16; line = strtok(NULL, "\n")) {
		/* metal6b: "replay DELAY ROUNDS": DELAY s into each phase, the kernel's scripted touches (0177) */
		if (sscanf(line, "replay %d %d", &replay_delay, &replay_rounds) == 2)
			continue;
		if (sscanf(line, "%d %63s", &secs[count], names[count]) == 2)
			count++;
	}
	if (count == 0)
		return;
	unsigned long was_hash = 0;
	int index = 0;
	long start = 0;
	long now = (long)time(NULL);
	FILE *f = fopen("/var/tmp/sweetab.state", "r");
	if (f) {
		if (fscanf(f, "%lu %d %ld", &was_hash, &index, &start) != 3)
			was_hash = 0;
		fclose(f);
	}
	/*
	 * metal18 (fetchult66/67): the state outlives a boot (/var/tmp), so a drop with the same abtest text as the boot
	 * before went on from that boot's last phase, and its touch replay "was due 36399 s ago, not again": no replay at all.
	 * A phase begun before this boot started is from another boot: the phases begin again.
	 */
	struct timeval boot = {};
	size_t boot_size = sizeof(boot);
	const bool new_boot = sysctlbyname("kern.boottime", &boot, &boot_size, NULL, 0) == 0 && start < (long)boot.tv_sec;
	if (was_hash != hash || index < 0 || index >= count || new_boot) {
		if (new_boot && was_hash == hash)
			sm2_log("abtest: the phases begin again (the last began before this boot)");
		index = 0;
		start = now;
	} else if (secs[index] > 0 && now >= start + secs[index] && index + 1 < count) {
		index++;
		start = now;
	}
	f = fopen("/var/tmp/sweetab.state", "w");
	if (f) {
		fprintf(f, "%lu %d %ld\n", hash, index, start);
		fclose(f);
	}
	chmod("/var/tmp/sweetab.state", 0666);
	const char *name = names[index];
	snprintf(g_ab_name, sizeof(g_ab_name), "%d:%s", index, name);
	char phase[80];
	snprintf(phase, sizeof(phase), "%d-%s", index + 1, name);
	setenv("SWEET_AB_PHASE", phase, 1);
	{
		/*
		 * Kernel 0208 (2026-12-22): frames ready in the panel's blanking are shown in it (sysctl sweetmali.fbearly 1, its
		 * default); token "noearly": a refresh later, as before, for this phase. No sysctl on an older kernel.
		 */
		int want = strstr(name, "noearly") == NULL, is = -1;
		size_t size = sizeof(is);
		if (sysctlbyname("sweetmali.fbearly", &is, &size, NULL, 0) == 0 && is != want) {
			int rc = sysctlbyname("sweetmali.fbearly", NULL, NULL, &want, sizeof(want));
			sm2_log("abtest: frames ready in the blanking shown %s: %s", want ? "at once" : "a refresh later",
				rc == 0 ? "set" : strerror(errno));
		}
	}
	/* the name's '+'-joined switches (metal7: nomemless is the default now, "memless" turns memoryless back on; metal8: fp16 too, "nofp16"; metal10: "noshadow" turns the GPU-scaled panel frames off; metal11: "aheadN" sets the kernel's chains-ahead limit) */
	char tokens[64];
	bool want_rt = false, no_replay = false;        /* metal14: "rt" Reduce Transparency, "wait" no touch replay */
	snprintf(tokens, sizeof(tokens), "%s", name);
	for (char *save = NULL, *t = strtok_r(tokens, "+", &save); t; t = strtok_r(NULL, "+", &save)) {
		if (!strcmp(t, "rt"))
			want_rt = true;
		else if (!strcmp(t, "wait"))
			no_replay = true;
		else if (!strcmp(t, "nopin"))
			setenv("SWEET_NOPIN", "1", 1);  /* metal15: PanVK and the driver not held in memory this phase */
		else if (!strcmp(t, "seedskip"))
			setenv("SWEET_SEEDSKIP", "1", 1);  /* metal18: surfaces the CPU has not written since their last clean are not cleaned again */
		else if (!strcmp(t, "noprof"))
			setenv("SWEET_NOPROF", "1", 1);    /* metal19: no wait/CPU sampler this phase (what it costs) */
		else if (!strcmp(t, "passlog"))
			setenv("SWEET_PASSLOG", "1", 1);   /* metal19: PanVK's per-pass log (sweet.drm.c), off by default now */
		else if (!strcmp(t, "flushserial"))
			setenv("SWEET_FLUSH_SERIAL", "1", 1);   /* metal19: the commit's surface cleaning on one thread, as in metal18 */
		else if (!strcmp(t, "air"))
			setenv("SWEET_AIR", "1", 1);            /* air1: this phase's backboardd on HakiOS-MTK's driver (tools/air) */
		else if (!strcmp(t, "airsync"))
			setenv("SWEET_AIR_SYNC", "1", 1);       /* air2: on air, every commit waits for its GPU work (air1's way) */
		else if (!strcmp(t, "aircall"))
			setenv("SWEET_AIR_PERCALL", "1", 1);    /* air3: on air, a 16 MB thread made for each call (air2's way) */
		else if (!strcmp(t, "airnobind"))
			setenv("SWEET_AIR_NOBIND", "1", 1);     /* air3: the display thread's kept thread not bound to its core */
		else if (!strcmp(t, "aircleanall"))
			setenv("SWEET_AIR_CLEANALL", "1", 1);   /* air3: every surface cleaned at commit on one thread (air2's way) */
		else if (!strcmp(t, "airkclean"))
			setenv("SWEET_AIR_KCLEAN", "1", 1);     /* air4: on air, the kernel keeps imported pages coherent (mode 1, as air3) */
		else if (!strcmp(t, "airnoguard"))
			setenv("SWEET_AIR_NOGUARD", "1", 1);    /* air4: no pipeline quarantine, no wait for new pipelines */
		else if (!strcmp(t, "nomemless"))
			setenv("SWEET_NO_MEMORYLESS", "1", 1);
		else if (!strcmp(t, "memless"))
			unsetenv("SWEET_NO_MEMORYLESS");
		else if (!strcmp(t, "nofbfetch"))
			setenv("SWEET_NO_FBFETCH", "1", 1);
		else if (!strcmp(t, "fp16"))
			setenv("SWEET_FP16", "1", 1);
		else if (!strcmp(t, "nofp16"))
			unsetenv("SWEET_FP16");
		else if (!strcmp(t, "noshadow"))
			setenv("SWEET_NO_SHADOW", "1", 1);
		else if (!strcmp(t, "noflip"))
			setenv("SWEET_NO_FLIP", "1", 1);   /* air5: shadows not drawn into the panel's own frames (kernel 0204) */
		else if (!strcmp(t, "flip"))
			unsetenv("SWEET_NO_FLIP");
		else if (!strncmp(t, "ahead", 5) && t[5] >= '0' && t[5] <= '9') {
			/* metal11: kernel 0179's chains-ahead limit for this phase (sysctl sweetmali.ahead, 0..128) */
			int n = atoi(t + 5);
			int rc = sysctlbyname("sweetmali.ahead", NULL, NULL, &n, sizeof(n));
			sm2_log("abtest: chains ahead %d: %s", n, rc == 0 ? "set" : strerror(errno));
		}
		else if (!strcmp(t, "shadow"))
			unsetenv("SWEET_NO_SHADOW");
	}
	ab_reduce_transparency(want_rt);
	long left = secs[index] > 0 ? start + secs[index] - now : 0;
	sm2_log("abtest: phase %d of %d \"%s\" since %ld s ago, %s%ld s left (memoryless %s, framebuffer fetch %s, fp16 %s)", index + 1, count,
		name, now - start, secs[index] > 0 ? "" : "the last, stays; ", left, getenv("SWEET_NO_MEMORYLESS") ? "off" : "on",
		getenv("SWEET_NO_FBFETCH") ? "off" : "on", getenv("SWEET_FP16") ? "on" : "off");
	/* the mach clock in us, as the kernel's Mali and touch lines: where this phase begins on their time line */
	mach_timebase_info_data_t tb;
	mach_timebase_info(&tb);
	unsigned long long us = mach_absolute_time() * tb.numer / tb.denom / 1000;
	sm2_log("abtest: phase %d \"%s\" process start at %llu us (mach)", index + 1, name, us);
	long replay_at = start + replay_delay - now;
	if (no_replay && replay_rounds > 0) {
		sm2_log("abtest: phase \"%s\" waits: no touch replay (token \"wait\")", name);
	} else if (replay_rounds > 0 && replay_at >= -5 && (secs[index] == 0 || replay_delay < secs[index])) {
		if (replay_at < 0)
			replay_at = 0;
		int rounds = replay_rounds;
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)replay_at * NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
			int r = rounds;
			int rc = sysctlbyname("sweettouch.replay", NULL, NULL, &r, sizeof(r));
			sm2_log("abtest: phase \"%s\": touch replay of %d rounds asked: %s", g_ab_name, r, rc == 0 ? "ok" : strerror(errno));
		});
	} else if (replay_rounds > 0) {
		sm2_log("abtest: phase \"%s\": its touch replay was due %ld s ago, not again", name, -replay_at);
	}
	if (secs[index] > 0 && index + 1 < count) {
		if (left < 1)
			left = 1;
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)left * NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
			sm2_log("abtest: phase \"%s\" over, backboardd ends (SIGTERM) for the next, SpringBoard with it", g_ab_name);
			ab_end_springboard();
			kill(getpid(), SIGTERM);
		});
	}
}

static void start_waitprof(void)
{
	if (strncmp(getprogname(), "backboardd", 10) != 0 || access("/var/sweet/nowaitprof", F_OK) == 0)
		return;
	/* metal19: the abtest token "noprof" -- no sampler at all, to see what it costs */
	if (getenv("SWEET_NOPROF")) {
		sm2_log("metal19: no wait or CPU profile this phase (noprof)");
		return;
	}
	pthread_t t;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_create(&t, &attr, [](void *) -> void * {
		pthread_setname_np("sweet-waitprof");
		uint64_t last_find = 0, last_report = 0;
		mach_timebase_info_data_t tb;
		mach_timebase_info(&tb);
		for (;;) {
			usleep(4000);   /* metal19: 4 ms (2 ms in metal17-18) */
			const uint64_t now = mach_absolute_time() * tb.numer / tb.denom / 1000;   /* us */
			if (now - last_find > 2000000 && (g_wait_threads[0].port == MACH_PORT_NULL || g_wait_threads[1].port == MACH_PORT_NULL ||
			    (g_watch_air && g_wait_threads[2].port == MACH_PORT_NULL))) {
				waitprof_find();
				last_find = now;
			}
			for (WaitThread &w : g_wait_threads)
				if (w.port != MACH_PORT_NULL)
					waitprof_sample(w);
			if (!last_report)
				last_report = now;
			if (now - last_report >= 10000000) {
				waitprof_report(g_ab_name);
				cpuprof_report(g_ab_name);   /* metal18 */
				last_report = now;
			}
		}
		return NULL;
	}, NULL);
	pthread_attr_destroy(&attr);
	sm2_log("metal17 waits: CoreAnimation's frame threads looked at every 4 ms, the display thread's functions every 8 ms of running (metal19; /var/sweet/nowaitprof or token noprof: off)");
}

/*
 * backboardd's work, every 10 s into /var/tmp/sweetmtl2-telemetry.log (in the outbox), for the first 10 minutes:
 * passes, draws, pipelines made and refused, commits and their times (native_bridge_metal_telemetry).
 */
/*
 * metal19 (Pride, fetchult68): whether Metal Performance Shaders takes this device, logged where the legacy feature sets are
 * answered (NativeBridgeMetalFrontend.mm nb_legacy_feature_sets: PridePosterExtension unless /var/sweet/featuresets says
 * otherwise): supportsFeatureSet: for iOS_GPUFamily2_v1, MPSSupportsMTLDevice, and +[MPSCommandBuffer
 * commandBufferWithCommandBuffer:] over a command buffer of ours (what MPSAutoCache made, nil 16 of 16 times). 0.3 s after
 * the device opened, on another queue: Metal may still hold its device lock while the opening returns.
 */
extern "C" bool nb_legacy_feature_sets(void);
static void probe_mps(id<MTLDevice> device)
{
	if (!nb_legacy_feature_sets())
		return;
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)300 * NSEC_PER_MSEC), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
		@autoreleasepool {
			BOOL (*supports)(id) = (BOOL (*)(id))dlsym(RTLD_DEFAULT, "MPSSupportsMTLDevice");
			if (!supports) {
				void *mps = dlopen("/System/Library/Frameworks/MetalPerformanceShaders.framework/MetalPerformanceShaders", RTLD_LAZY);
				supports = mps ? (BOOL (*)(id))dlsym(mps, "MPSSupportsMTLDevice") : NULL;
			}
			const BOOL family2 = [device supportsFeatureSet:MTLFeatureSet_iOS_GPUFamily2_v1];
			sm2_log("metal19 mps: supportsFeatureSet iOS_GPUFamily2_v1 %s, MPSSupportsMTLDevice %s", family2 ? "YES" : "NO",
			    supports ? (supports(device) ? "YES" : "NO") : "(not found)");
			Class cls = NSClassFromString(@"MPSCommandBuffer");
			if (cls && [cls respondsToSelector:@selector(commandBufferWithCommandBuffer:)]) {
				id<MTLCommandQueue> queue = [device newCommandQueue];
				id<MTLCommandBuffer> cb = [queue commandBuffer];
				id wrapped = cb ? [cls performSelector:@selector(commandBufferWithCommandBuffer:) withObject:cb] : nil;
				sm2_log("metal19 mps: +[MPSCommandBuffer commandBufferWithCommandBuffer:] %s", wrapped ? "answered an object" : "answered nil");
			} else {
				sm2_log("metal19 mps: no MPSCommandBuffer class in this process");
			}
		}
	});
}

static void start_telemetry(void)
{
	if (strncmp(getprogname(), "backboardd", 10) != 0)
		return;
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
		static char text[8192];
		for (int i = 0; i < 60; i++) {
			sleep(10);
			size_t n = native_bridge_metal_telemetry(text, sizeof(text) - 1);
			text[n < sizeof(text) ? n : sizeof(text) - 1] = 0;
			char status[400] = "";
			native_bridge_metal_status(status, sizeof(status));
			int fd = open("/var/tmp/sweetmtl2-telemetry.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
			if (fd >= 0) {
				dprintf(fd, "MTL2[%d %s%s%s] +%d s: %s\n%s\n", getpid(), getprogname(), g_ab_name[0] ? " ab=" : "", g_ab_name, (i + 1) * 10, status, text);
				close(fd);
			}
		}
	});
}

@interface NBDeviceMethods : NSObject
@end

/* iOS 16's QuartzCore asks for its precompiled pipeline archive (Apple GPU code): none, it builds its pipelines itself. */
@interface NBDeviceMethods (SweetMTLDriver)
@end
@implementation NBDeviceMethods (SweetMTLDriver)
- (id)newPipelineLibraryWithFilePath:(NSString *)path error:(NSError **)error
{
	if (error)
		*error = [NSError errorWithDomain:@"SweetMTLDriver" code:1 userInfo:@{ NSLocalizedDescriptionKey : @"no pipeline libraries" }];
	return nil;
}
@end

/*
 * air2 (2026-12-05): two things metal2's frontend does for the window server, done here for the air driver at the
 * level of Metal's own calls (its command buffer class, HakiosMetalCommandBuffer, is swizzled in the air processes):
 *  - GPU-scaled panel frames (metal10, kernel 0156). air1's phase had the presenter scale every 828x1792 frame to the
 *    720x1604 panel on the CPU: "copy 15.3 ms average, scaled here" (fetch air_fetch1). A command buffer that drew a
 *    frame the display may show (an IOSurface of the presented size, BGRA8, the kernel's sweetmali.fbshadow sizes) gets
 *    one more pass before its commit: the frame sampled with a linear filter into a panel-sized surface of ours, in the
 *    same submission; then {frame, shadow} is named to the kernel, which copies the shadow one to one. Two shadows a
 *    surface, used in turn. Off as for metal2: /var/sweet/noshadow, SWEET_NO_SHADOW (abtest token "noshadow").
 *  - Snapshots, to see what air draws: every 20 s, at most 8 a process, a shown frame read once the GPU has finished
 *    it, one pixel in 4, into /var/tmp/sweetshot-air-<pid>-<n>.txt (BGRA rows top down, zlib, base64). Off:
 *    /var/sweet/air-nosnap.
 */
namespace airhook {
struct Entry {
	uint32_t src = 0;
	IOSurfaceRef surface[2] = {};
	id<MTLTexture> texture[2] = { nil, nil };
	unsigned next = 0;
	uint64_t used = 0;
};
static std::mutex g_lock;
static uint32_t g_info[8];              /* panel w, h, presented w, h, the last four surfaces swapped (the kernel's) */
static uint64_t g_info_us;
static int g_on = -1;
static id g_device;
static id<MTLRenderPipelineState> g_pipe[2];   /* [0] BGRA8Unorm, [1] BGRA8Unorm_sRGB */
static id<MTLSamplerState> g_sampler;
static Entry g_entries[4];
static IMP g_rce, g_commit;
static char g_sources_key;
static uint32_t (*g_in_place)(void *core);
static uint64_t g_drawn, g_made, g_snap_last_us;
static std::atomic<int> g_snaps{0};

static uint64_t now_us(void)
{
	return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
}

/* With g_lock held: the kernel's sizes and last swapped surfaces, read again every 50 ms */
static bool info_locked(void)
{
	const uint64_t now = now_us();
	if (now - g_info_us > 50000) {
		size_t size = sizeof(g_info);
		if (sysctlbyname("sweetmali.fbshadow", g_info, &size, NULL, 0) != 0 || size < sizeof(g_info))
			g_info[0] = 0;
		g_info_us = now;
	}
	return g_info[0] != 0 && g_info[2] != 0;
}

/* With g_lock held: the shadow pipelines made once, from the shader in this binary's __DATA,__sweetshadow */
static bool ready_locked(void)
{
	if (g_on < 0) {
		g_on = getenv("SWEET_NO_SHADOW") == NULL && access("/var/sweet/noshadow", F_OK) != 0;
		if (g_on) {
			Dl_info dl = {};
			unsigned long size = 0;
			const uint8_t *bytes = NULL;
			if (dladdr((const void *)&ready_locked, &dl) && dl.dli_fbase)
				bytes = getsectiondata((const struct mach_header_64 *)dl.dli_fbase, "__DATA", "__sweetshadow", &size);
			NSError *error = nil;
			id<MTLLibrary> library = nil;
			/* (the air driver opens a library from a file only) */
			NSString *path = @"/var/tmp/sweetshadow-air.metallib";
			if (bytes && size && [[NSData dataWithBytes:bytes length:size] writeToFile:path atomically:YES]) {
				chmod(path.UTF8String, 0666);
				library = [(id<MTLDevice>)g_device newLibraryWithURL:[NSURL fileURLWithPath:path] error:&error];
			}
			id<MTLFunction> v = [library newFunctionWithName:@"sweet_shadow_vertex"];
			id<MTLFunction> f = [library newFunctionWithName:@"sweet_shadow_fragment"];
			MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
			sd.minFilter = MTLSamplerMinMagFilterLinear;
			sd.magFilter = MTLSamplerMinMagFilterLinear;
			sd.sAddressMode = MTLSamplerAddressModeClampToEdge;
			sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
			g_sampler = v && f ? [(id<MTLDevice>)g_device newSamplerStateWithDescriptor:sd] : nil;
			const MTLPixelFormat formats[2] = { MTLPixelFormatBGRA8Unorm, MTLPixelFormatBGRA8Unorm_sRGB };
			for (int i = 0; i < 2 && g_sampler; i++) {
				MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
				pd.vertexFunction = v;
				pd.fragmentFunction = f;
				pd.colorAttachments[0].pixelFormat = formats[i];
				g_pipe[i] = [(id<MTLDevice>)g_device newRenderPipelineStateWithDescriptor:pd error:&error];
			}
			g_on = g_pipe[0] != nil && g_pipe[1] != nil;
			sm2_log("air2: GPU-scaled panel frames: %s (shader %lu bytes, library %s, functions %s%s%s)", g_on ? "on" : "OFF", size,
				library ? "made" : "NOT made", v && f ? "found" : "NOT found", error ? ": " : "",
				error ? error.localizedDescription.UTF8String : "");
		} else {
			sm2_log("air2: GPU-scaled panel frames: off (noshadow)");
		}
	}
	return g_on && info_locked();
}

/* the IOSurface a texture of the air driver lies over, or 0 */
static uint32_t surface_of(id texture)
{
	static SEL core_sel = sel_registerName("hakiosCore");
	if (!texture || !g_in_place || ![texture respondsToSelector:core_sel])
		return 0;
	void *core = ((void *(*)(id, SEL))objc_msgSend)(texture, core_sel);
	return core ? g_in_place(core) : 0;
}

static IOSurfaceRef shadow_surface(uint32_t width, uint32_t height)
{
	NSDictionary *properties = @{(__bridge NSString *)kIOSurfaceWidth : @(width), (__bridge NSString *)kIOSurfaceHeight : @(height),
				     (__bridge NSString *)kIOSurfaceBytesPerElement : @4, (__bridge NSString *)kIOSurfaceBytesPerRow : @(width * 4),
				     (__bridge NSString *)kIOSurfacePixelFormat : @(0x42475241)};   /* 'BGRA' */
	return IOSurfaceCreate((__bridge CFDictionaryRef)properties);
}

/*
 * air5 (2026-12-22, kernel 0204, sysctl sweetmali.fbscanout): the shadow drawn straight into one of the panel's own
 * frames -- the framebuffer reservation, the only memory the display can read -- and shown by switching the display's
 * layer address instead of the kernel's CPU copy (round 76: 2.6-2.9 ms a frame, 9 MB moved). The kernel hands out a
 * frame the display does not read and that is no shadow about to be shown; a texture over each frame's surface is made
 * once per pixel format and kept. Only frames the air driver draws in place (its texture over the surface's own pages)
 * are used: its other road, a CPU copy back after completion, would be shown before it is in. None free: the private
 * shadow and the copy, as before. Off: /var/sweet/noflip, SWEET_NO_FLIP (abtest token "noflip"), a kernel without
 * 0204 or with it off, or a frame not drawn in place.
 */
static int g_scan = -1;                 /* -1: not asked yet; 0: off; 1: on */
static uint32_t g_scan_id[3];
static IOSurfaceRef g_scan_surface[3];
static id<MTLTexture> g_scan_texture[3][2];     /* [frame][0 BGRA8Unorm, 1 BGRA8Unorm_sRGB] */
static uint64_t g_scan_used, g_scan_none;

/* With g_lock held: a texture over a frame handed out for `srcId`'s shadow (its surface in *frameId), or nil */
static id<MTLTexture> scan_target_locked(uint32_t srcId, MTLPixelFormat format, uint32_t pw, uint32_t ph, uint32_t *frameId)
{
	if (g_scan < 0) {
		uint32_t info[8] = {};
		size_t n = sizeof(info);
		const char *why = NULL;
		g_scan = 0;
		if (getenv("SWEET_NO_FLIP") || access("/var/sweet/noflip", F_OK) == 0)
			why = "noflip";
		else if (sysctlbyname("sweetmali.fbscanout", info, &n, NULL, 0) != 0 || n < sizeof(info))
			why = "no sweetmali.fbscanout (a kernel before 0204)";
		else if (info[0] < 2 || info[0] > 3)
			why = "the kernel offers no frames (0204 off)";
		if (!why) {
			for (uint32_t i = 0; i < info[0]; i++)
				g_scan_id[i] = info[1 + i];
			g_scan = 1;
		}
		sm2_log("air5: shadows drawn into the panel's own frames: %s%s%s (surfaces %u %u %u)", g_scan ? "on" : "off",
			why ? " -- " : "", why ? why : "", g_scan_id[0], g_scan_id[1], g_scan_id[2]);
	}
	if (g_scan != 1)
		return nil;
	const uint32_t ask[2] = { 1, srcId };
	uint32_t answer[8] = {};
	size_t n = sizeof(answer);
	if (sysctlbyname("sweetmali.fbscanout", answer, &n, (void *)ask, sizeof(ask)) != 0 || n < sizeof(answer) || !answer[6]) {
		const uint64_t none = ++g_scan_none;
		if ((none & (none - 1)) == 0)
			sm2_log("air5: %llu times no frame free (the private shadow, copied by the kernel)", (unsigned long long)none);
		return nil;
	}
	const uint32_t frame = answer[6];
	int i = -1;
	for (int j = 0; j < 3; j++)
		if (g_scan_id[j] == frame)
			i = j;
	const int f = format == MTLPixelFormatBGRA8Unorm_sRGB ? 1 : 0;
	id<MTLTexture> t = i >= 0 ? g_scan_texture[i][f] : nil;
	if (i >= 0 && !t) {
		if (!g_scan_surface[i])
			g_scan_surface[i] = IOSurfaceLookup(frame);
		if (g_scan_surface[i] && IOSurfaceGetWidth(g_scan_surface[i]) == pw && IOSurfaceGetHeight(g_scan_surface[i]) == ph) {
			MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:pw height:ph mipmapped:NO];
			d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
			d.storageMode = MTLStorageModeShared;
			t = [(id<MTLDevice>)g_device newTextureWithDescriptor:d iosurface:g_scan_surface[i] plane:0];
		}
		const uint32_t placed = t ? surface_of(t) : 0;
		sm2_log("air5: frame %u (%ux%u, format %lu): %s", frame, pw, ph, (unsigned long)format,
			!g_scan_surface[i] ? "NO surface" : !t ? "NO texture" : placed == frame ? "drawn in place" :
			"NOT drawn in place: frames off");
		if (t && placed != frame)
			t = nil;
		if (t)
			g_scan_texture[i][f] = t;
		else
			g_scan = 0;
	}
	if (!t) {
		const uint32_t back[2] = { 2, frame };
		(void)sysctlbyname("sweetmali.fbscanout", NULL, NULL, (void *)back, sizeof(back));
		return nil;
	}
	*frameId = frame;
	const uint64_t used = ++g_scan_used;
	if ((used & (used - 1)) == 0 || used % 4096 == 0)
		sm2_log("air5: %llu shadows drawn into the panel's frames, %llu times none free", (unsigned long long)used,
			(unsigned long long)g_scan_none);
	return t;
}

/* one more pass at the end of `cb`: `src` scaled into its next shadow; {src, shadow} added to `pairs` */
static void draw_shadow(id cb, id<MTLTexture> src, uint32_t srcId, std::vector<uint32_t> &pairs)
{
	id<MTLTexture> target = nil;
	id<MTLRenderPipelineState> pipe = nil;
	uint32_t shadowId = 0;
	{
		std::lock_guard<std::mutex> lock(g_lock);
		if (!ready_locked())
			return;
		const uint32_t pw = g_info[0], ph = g_info[1];
		bool swapped = false;
		for (int i = 4; i < 8; i++)
			swapped |= g_info[i] == srcId;
		Entry *entry = nullptr, *oldest = &g_entries[0];
		for (Entry &e : g_entries) {
			if (e.src == srcId)
				entry = &e;
			if (e.used < oldest->used)
				oldest = &e;
		}
		if (!entry && !swapped)
			return;         /* (a surface with a shadow keeps it; the kernel's list decides who gets one) */
		if (!entry) {
			entry = oldest;
			if (entry->src) {
				const uint32_t forget[2] = { entry->src, 0 };
				(void)sysctlbyname("sweetmali.fbshadow", NULL, NULL, (void *)forget, sizeof(forget));
				for (int k = 0; k < 2; k++) {
					entry->texture[k] = nil;
					if (entry->surface[k])
						CFRelease(entry->surface[k]);
					entry->surface[k] = NULL;
				}
			}
			entry->src = srcId;
			entry->next = 0;
		}
		entry->used = now_us();
		target = scan_target_locked(srcId, (MTLPixelFormat)src.pixelFormat, pw, ph, &shadowId);   /* air5 */
		pipe = g_pipe[src.pixelFormat == MTLPixelFormatBGRA8Unorm_sRGB ? 1 : 0];
		if (!target) {
			const unsigned k = entry->next;
			entry->next ^= 1;
			if (!entry->texture[k] || entry->texture[k].pixelFormat != src.pixelFormat) {
				entry->texture[k] = nil;
				if (entry->surface[k])
					CFRelease(entry->surface[k]);
				entry->surface[k] = shadow_surface(pw, ph);
				if (entry->surface[k]) {
					MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:(MTLPixelFormat)src.pixelFormat
														width:pw height:ph mipmapped:NO];
					d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
					d.storageMode = MTLStorageModeShared;
					entry->texture[k] = [(id<MTLDevice>)g_device newTextureWithDescriptor:d iosurface:entry->surface[k] plane:0];
				}
				if (++g_made <= 8)
					sm2_log("air2: surface %u (%lux%lu) gets a panel-sized shadow, surface %u (%ux%u)%s", srcId,
						(unsigned long)src.width, (unsigned long)src.height,
						entry->surface[k] ? IOSurfaceGetID(entry->surface[k]) : 0, pw, ph,
						entry->texture[k] ? "" : ": NOT a texture");
			}
			target = entry->texture[k];
			shadowId = entry->surface[k] ? IOSurfaceGetID(entry->surface[k]) : 0;
		}
	}
	if (!target || !shadowId || !pipe)
		return;
	MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
	pass.colorAttachments[0].texture = target;
	pass.colorAttachments[0].loadAction = MTLLoadActionDontCare;
	pass.colorAttachments[0].storeAction = MTLStoreActionStore;
	id<MTLRenderCommandEncoder> encoder = ((id (*)(id, SEL, id))g_rce)(cb, @selector(renderCommandEncoderWithDescriptor:), pass);
	if (!encoder) {
		const uint32_t back[2] = { 2, shadowId };   /* air5: a frame handed out and not drawn, named back */
		(void)sysctlbyname("sweetmali.fbscanout", NULL, NULL, (void *)back, sizeof(back));
		return;
	}
	[encoder setRenderPipelineState:pipe];
	[encoder setFragmentTexture:src atIndex:0];
	[encoder setFragmentSamplerState:g_sampler atIndex:0];
	[encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
	[encoder endEncoding];
	pairs.push_back(srcId);
	pairs.push_back(shadowId);
	const uint64_t drawn = ++g_drawn;
	if ((drawn & (drawn - 1)) == 0 || drawn % 1024 == 0)
		sm2_log("air2: %llu panel-sized shadows drawn", (unsigned long long)drawn);
}

/*
 * air4: this boot, for file names (the first 8 characters of kern.bootsessionuuid; "0" without one). air_fetch3 had no
 * snapshot of the two later air phases: sweet-boot's outbox (32 MB, /var/tmp in name order) was full before
 * "sweetshot-air-325-*", behind 30 old metal2 sweetshot-NN files. Now /var/tmp/sweetair-shot-<boot>-<pid>-<n>.txt (and
 * the driver's sweetair-nir-<boot>-...), early in that order, and the ones of earlier boots are removed.
 */
static const char *boot_tag(void)
{
	static char tag[16];
	if (!tag[0]) {
		char uuid[64] = "";
		size_t n = sizeof(uuid) - 1;
		if (sysctlbyname("kern.bootsessionuuid", uuid, &n, NULL, 0) != 0 || !uuid[0])
			strlcpy(tag, "0", sizeof(tag));
		else
			snprintf(tag, sizeof(tag), "%.8s", uuid);
	}
	return tag;
}

static void forget_other_boots(void)
{
	const char *tag = boot_tag();
	if (!strcmp(tag, "0"))
		return;
	DIR *d = opendir("/var/tmp");
	if (!d)
		return;
	unsigned gone = 0;
	for (struct dirent *e; (e = readdir(d)) != NULL;) {
		const char *rest = !strncmp(e->d_name, "sweetair-shot-", 14) ? e->d_name + 14
				   : !strncmp(e->d_name, "sweetair-nir-", 13) ? e->d_name + 13 : NULL;
		if (!rest || !strncmp(rest, tag, strlen(tag)))
			continue;
		char path[320];
		snprintf(path, sizeof(path), "/var/tmp/%s", e->d_name);
		gone += unlink(path) == 0;
	}
	closedir(d);
	if (gone)
		sm2_log("air4: %u snapshots and shader dumps of earlier boots removed from /var/tmp", gone);
}

/* a frame the GPU has finished, one pixel in 4, as text the fetch carries */
static void snapshot(uint32_t surfaceId, int n)
{
	IOSurfaceRef s = IOSurfaceLookup(surfaceId);
	if (!s)
		return;
	IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL);
	const uint8_t *base = (const uint8_t *)IOSurfaceGetBaseAddress(s);
	const size_t row = IOSurfaceGetBytesPerRow(s), w = IOSurfaceGetWidth(s), h = IOSurfaceGetHeight(s);
	const size_t ow = w / 4, oh = h / 4;
	std::vector<uint8_t> px(ow * oh * 4);
	if (base && row >= w * 4) {
		sys_dcache_flush((void *)base, row * h);        /* what the GPU wrote, not lines the CPU kept */
		for (size_t y = 0; y < oh; y++)
			for (size_t x = 0; x < ow; x++)
				memcpy(&px[(y * ow + x) * 4], base + y * 4 * row + x * 16, 4);
	}
	IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL);
	CFRelease(s);
	uLongf zlen = compressBound((uLong)px.size());
	std::vector<uint8_t> z(zlen);
	if (compress2(z.data(), &zlen, px.data(), (uLong)px.size(), 6) != Z_OK)
		return;
	static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string text;
	text.reserve(zlen * 4 / 3 + zlen / 57 + 8);
	for (size_t i = 0, col = 0; i < zlen; i += 3) {
		const uint32_t b = (uint32_t)z[i] << 16 | (i + 1 < zlen ? (uint32_t)z[i + 1] << 8 : 0) | (i + 2 < zlen ? z[i + 2] : 0);
		text += table[b >> 18 & 63];
		text += table[b >> 12 & 63];
		text += i + 1 < zlen ? table[b >> 6 & 63] : '=';
		text += i + 2 < zlen ? table[b & 63] : '=';
		if ((col += 4) == 76) {
			text += '\n';
			col = 0;
		}
	}
	char path[128];
	snprintf(path, sizeof(path), "/var/tmp/sweetair-shot-%s-%d-%d.txt", boot_tag(), getpid(), n);
	FILE *f = fopen(path, "w");
	if (!f)
		return;
	fprintf(f, "sweetshot-air %d: %s pid %d, surface %u %zux%zu (row %zu), one pixel in 4 (%zux%zu kept); BGRA rows top down, "
		   "zlib, %lu bytes, base64:\n%s\n", n, getprogname(), getpid(), surfaceId, w, h, row, ow, oh, (unsigned long)zlen,
		text.c_str());
	fclose(f);
	chmod(path, 0666);
}

/* the same pace line as metal2's (metal13), for a phase on air: frames shown per 10 s and how far apart */
static void pace(void)
{
	static std::mutex lock;
	static uint64_t window_us, last_us, frames, animated, animated_us, bands[7];
	std::lock_guard<std::mutex> guard(lock);
	const uint64_t now = now_us();
	if (!window_us)
		window_us = now;
	if (last_us) {
		const uint64_t gap = now - last_us;
		const int band = gap <= 17500 ? 0 : gap <= 34000 ? 1 : gap <= 50000 ? 2 : gap <= 67000 ? 3 : gap <= 100000 ? 4 : gap <= 200000 ? 5 : 6;
		bands[band]++;
		if (band < 6) {
			animated++;
			animated_us += gap;
		}
	}
	last_us = now;
	frames++;
	if (now - window_us >= 10000000) {
		sm2_log("air2: pace: %llu frames in %llu ms; apart <=17 ms %llu, <=34 %llu, <=50 %llu, <=67 %llu, <=100 %llu, <=200 %llu, "
			"idle %llu; moving %.1f fps (%llu frames over %llu ms)", frames, (now - window_us) / 1000, bands[0], bands[1],
			bands[2], bands[3], bands[4], bands[5], bands[6], animated_us ? animated * 1e6 / (double)animated_us : 0.0, animated,
			animated_us / 1000);
		window_us = now;
		frames = animated = animated_us = 0;
		for (uint64_t &b : bands)
			b = 0;
	}
}

static id rce_hook(id self, SEL cmd, MTLRenderPassDescriptor *d)
{
	id encoder = ((id (*)(id, SEL, id))g_rce)(self, cmd, d);
	id<MTLTexture> t = d.colorAttachments[0].texture;
	const uint32_t sid = encoder && t ? surface_of(t) : 0;
	if (!sid)
		return encoder;
	bool take = false;
	{
		std::lock_guard<std::mutex> lock(g_lock);
		take = info_locked() && t.width == g_info[2] && t.height == g_info[3] && t.textureType == MTLTextureType2D &&
		       t.sampleCount == 1 &&
		       (t.pixelFormat == MTLPixelFormatBGRA8Unorm || t.pixelFormat == MTLPixelFormatBGRA8Unorm_sRGB);
	}
	if (take) {
		NSMutableArray *sources = objc_getAssociatedObject(self, &g_sources_key);
		if (!sources) {
			sources = [NSMutableArray array];
			objc_setAssociatedObject(self, &g_sources_key, sources, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
		}
		if (![sources containsObject:t])
			[sources addObject:t];
	}
	return encoder;
}

static void commit_hook(id self, SEL cmd)
{
	NSArray *sources = objc_getAssociatedObject(self, &g_sources_key);
	std::vector<uint32_t> pairs;
	if (sources.count) {
		objc_setAssociatedObject(self, &g_sources_key, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
		bool scale = false;
		{
			std::lock_guard<std::mutex> lock(g_lock);
			scale = info_locked() && !(g_info[0] == g_info[2] && g_info[1] == g_info[3]);
		}
		for (id<MTLTexture> src in sources)
			if (scale)
				draw_shadow(self, src, surface_of(src), pairs);
		pace();
		/* a snapshot of this frame once the GPU has drawn it */
		const uint64_t now = now_us();
		bool snap = false;
		{
			std::lock_guard<std::mutex> lock(g_lock);
			if (now - g_snap_last_us >= 20000000ull && g_snaps.load() < 8 && access("/var/sweet/air-nosnap", F_OK) != 0) {
				g_snap_last_us = now;
				snap = true;
			}
		}
		const uint32_t sid = snap ? surface_of(sources.firstObject) : 0;
		if (sid) {
			const int n = g_snaps.fetch_add(1);
			[(id<MTLCommandBuffer>)self addCompletedHandler:^(id<MTLCommandBuffer> done) {
				(void)done;
				snapshot(sid, n);
			}];
		}
	}
	((void (*)(id, SEL))g_commit)(self, cmd);
	for (size_t i = 0; i + 1 < pairs.size(); i += 2) {   /* the kernel copies the shadow one to one at the src's next swap */
		const uint32_t pair[2] = { pairs[i], pairs[i + 1] };
		(void)sysctlbyname("sweetmali.fbshadow", NULL, NULL, (void *)pair, sizeof(pair));
	}
}

/* a method of `cls` itself (not inherited) replaced by `imp`; its old IMP, or NULL */
static IMP replace_own(Class cls, SEL sel, IMP imp)
{
	unsigned n = 0;
	IMP old = NULL;
	Method *methods = class_copyMethodList(cls, &n);
	for (unsigned i = 0; i < n && !old; i++)
		if (method_getName(methods[i]) == sel)
			old = method_setImplementation(methods[i], imp);
	free(methods);
	return old;
}

static void install(id device, void *lib)
{
	forget_other_boots();   /* air4 */
	g_device = device;
	g_in_place = (uint32_t (*)(void *))dlsym(lib, "rwm_texture_in_place");
	g_snap_last_us = now_us();
	Class cls = objc_getClass("HakiosMetalCommandBuffer");
	if (!cls || !g_in_place) {
		sm2_log("air2: no shadows or snapshots (HakiosMetalCommandBuffer %p, rwm_texture_in_place %p)", (__bridge void *)cls,
			(void *)g_in_place);
		return;
	}
	g_rce = replace_own(cls, @selector(renderCommandEncoderWithDescriptor:), (IMP)rce_hook);
	if (!g_rce) {
		sm2_log("air2: HakiosMetalCommandBuffer has no -renderCommandEncoderWithDescriptor: of its own: no shadows");
		return;
	}
	g_commit = replace_own(cls, @selector(commit), (IMP)commit_hook);
	if (!g_commit) {
		replace_own(cls, @selector(renderCommandEncoderWithDescriptor:), g_rce);
		sm2_log("air2: HakiosMetalCommandBuffer has no -commit of its own: no shadows");
		return;
	}
	sm2_log("air2: panel-sized shadows and snapshots hooked into HakiosMetalCommandBuffer");
}
} // namespace airhook

@interface _MTLDevice : NSObject
@end

@interface SweetMTLDevice : _MTLDevice
- (id)initWithAcceleratorPort:(mach_port_t)port;
@end

@implementation SweetMTLDevice

+ (instancetype)alloc
{
	return [self allocWithZone:NULL];
}

+ (instancetype)allocWithZone:(struct _NSZone *)zone
{
	if (!allowed())
		return nil;
	return [super allocWithZone:zone];
}

- (id)initWithAcceleratorPort:(mach_port_t)port
{
	/* this object is dropped for the frontend's device: initialised, so its -[_MTLDevice dealloc] has queues to release */
	if (!(self = [super init]))
		return nil;
	/* metal6: this phase's switches, before anything reads them (air1: here, so the token "air" can choose the driver) */
	static dispatch_once_t ab_once;
	dispatch_once(&ab_once, ^{
		/* metal7 (2026-12-02): no memoryless render targets by default. fetchult52, the same scripted touches: QuartzCore
		 * then drops its memoryless scratch target from every pass, and the GPU's fragment time fell from 13.8 s to
		 * 6.3 s in 79 s of replay, frames shown from ~37 to ~70 per 10 s. /var/sweet/memoryless gives it back. */
		if (access("/var/sweet/memoryless", F_OK) != 0)
			setenv("SWEET_NO_MEMORYLESS", "1", 1);
		/* metal8 (2026-12-03): half precision kept (PanVK 3k shaderFloat16 on v7) by default. fetchult53, the same scripted
		 * touches twice each: fragment time of the slow chains 6.1 s -> 2.5 s in 79 s of replay, chains > 5 ms 11.5 ->
		 * 6.0 ms on average, frames shown ~66-70 -> ~90-100 per 10 s, the presenter's GPU wait 35 -> 14 ms; no crash, the
		 * user saw no difference in blurs or colours. /var/sweet/nofp16 turns it off.
		 * metal8b (2026-12-03): backboardd only. With fp16 in every Metal process (metal8) SpringBoard crashed each time the
		 * app switcher opened after Settings (respring), never seen before; metal7 had it in backboardd only (abtest).
		 * /var/sweet/fp16all gives it to every process again. */
		if (access("/var/sweet/nofp16", F_OK) != 0 &&
		    (strncmp(getprogname(), "backboardd", 10) == 0 || access("/var/sweet/fp16all", F_OK) == 0))
			setenv("SWEET_FP16", "1", 1);
		ab_apply();
	});
	/* air1: HakiOS-MTK's device for the processes of /var/sweet/air.allow, or backboardd in a phase "air"; metal2's if
	 * it cannot be made */
	if (air_listed() || getenv("SWEET_AIR") != NULL) {
		static id air;
		static dispatch_once_t air_once;
		dispatch_once(&air_once, ^{
			const double asked_ms = ms_since_exec();
			const CFAbsoluteTime t0 = CFAbsoluteTimeGetCurrent();
			void *lib = dlopen("/usr/local/lib/libsweet-air-metal.dylib", RTLD_NOW);
			Class cls = lib ? objc_getClass("HakiosMetalDevice") : Nil;
			if (!lib)
				sm2_log("air1: no libsweet-air-metal.dylib: %s", dlerror());
			else if (!cls)
				sm2_log("air1: libsweet-air-metal.dylib has no HakiosMetalDevice");
			else {
				/* function constants kept for the compiler library, not specialized by Apple's service (their inject.c's
				 * camtl hooks, tools/air/patch-air.py): what QuartzCore needs; /var/sweet/air-nospecialize leaves them out */
				void (*specialize)(void) = (void (*)(void))dlsym(lib, "sweet_air_specialize");
				if (specialize && access("/var/sweet/air-nospecialize", F_OK) != 0)
					specialize();
				/* air4 (air_fetch3: 64 % of backboardd's samples in the kernel, set/way flushes of every imported page
				 * around every SUBMIT and every WAIT_BO that found its buffer idle): the driver keeps its imported
				 * pages coherent itself (tools/air/sweet_air_worker.cpp), as metal2's frontend does -- mode 3 (kernel
				 * 0151). The abtest token "airkclean" or /var/sweet/mali-kernel-clean: the kernel's way. */
				if (getenv("SWEET_AIR_KCLEAN") == NULL && access("/var/sweet/mali-kernel-clean", F_OK) != 0)
					setenv("SWEET_MALI_SELF_COHERENT", "1", 1);
				air = [[cls alloc] initWithAcceleratorPort:port];
				if (air)
					airhook::install(air, lib);     /* air2: shadows and snapshots */
			}
			sm2_log("air1: device %s (%s), asked %.0f ms after exec, made in %.0f ms; its log: /var/tmp/sweetair.log",
			    air ? [[air name] UTF8String] : "NOT MADE (metal2 instead)", air ? object_getClassName(air) : "-", asked_ms,
			    (CFAbsoluteTimeGetCurrent() - t0) * 1000.0);
			/* the display thread's wait and CPU profile (metal17-19) in an air phase too, by the air images */
			if (air && strncmp(getprogname(), "backboardd", 10) == 0) {
				g_images[IMG_DRIVER].name = "libsweet-air-metal";
				g_images[IMG_PANVK].name = "libsweet-air.dylib";
				g_watch_air = true;     /* air3 */
				start_waitprof();
			}
		});
		if (air)
			return air;
	}
	static id device;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		const double asked_ms = ms_since_exec();        /* metal14 */
		/* (metal7's and metal8's defaults and metal6's ab_apply ran above, before the choice of driver) */
		/* PanVK on Bifrost v7 (tools/panvk-ios/vktest.c): accept the GPU, and claim Vulkan 1.2 (metal2vulkan needs it) */
		setenv("PAN_I_WANT_A_BROKEN_VULKAN_DRIVER", "1", 1);
		setenv("MESA_VK_VERSION_OVERRIDE", "1.2", 0);
		/* metal50: switches of PanVK's and the runtime's for one phone, a KEY=VALUE a line (tools/panvk-ios/patch-panvk.py: SWEET_GPU_DESC=1,
		 * SWEET_NO_UAB=1, SWEET_NO_HOSTPITCH=1 give back Mesa's own ways), so a fault can be placed without another drop */
		if (FILE *env = fopen("/var/sweet/panvk.env", "r")) {
			char line[256];
			while (fgets(line, sizeof(line), env)) {
				line[strcspn(line, "\r\n")] = 0;
				char *value = strchr(line, '=');
				if (value == NULL || (strncmp(line, "SWEET_", 6) != 0 && strncmp(line, "PAN_", 4) != 0 &&
				    strncmp(line, "MESA_", 5) != 0 && strncmp(line, "METAL2VULKAN_", 13) != 0))
					continue;
				*value++ = 0;
				setenv(line, value, 1);
				sm2_log("metal50: %s=%s (/var/sweet/panvk.env)", line, value);
			}
			fclose(env);
		}
		char cache[256];
		mkdir("/var/sweet", 0755);
		mkdir("/var/sweet/m2v-cache", 0777);
		chmod("/var/sweet/m2v-cache", 0777);
		snprintf(cache, sizeof(cache), "/var/sweet/m2v-cache/%s", getprogname());
		mkdir(cache, 0777);
		/* metal14: a sandboxed process may pass access(W_OK) and still be refused a new file (AegirPoster compiled the same
		 * shaders at each of its 54 launches): a file made and removed is the test */
		char probe[300];
		snprintf(probe, sizeof(probe), "%s/.w%d", cache, getpid());
		int pfd = open(probe, O_CREAT | O_WRONLY | O_TRUNC, 0666);
		bool writable = pfd >= 0;
		if (pfd >= 0) {
			close(pfd);
			unlink(probe);
		}
		if (!writable) {
			char dir[256];
			if (confstr(_CS_DARWIN_USER_CACHE_DIR, dir, sizeof(dir) - 8)) {
				snprintf(cache, sizeof(cache), "%sm2v", dir);
				mkdir(cache, 0700);
			}
		}
		/* PanVK's own disk cache of compiled shaders (Mesa built with shader-cache, 2026-11-24): next to
		 * metal2vulkan's, so a boot does not compile again what the one before did. /var/sweet/no-mesa-cache
		 * turns it off. The runtime's VkPipeline log feeds the telemetry's "V vkpipe" row (they are made at draws);
		 * it wrote a 7 MB pipelines.log in one boot (2026-11-24 22:20) on a disk the CPU reads word by word, so it is
		 * on only while /var/sweet/m2v-pipelog exists. */
		if (access("/var/sweet/no-mesa-cache", F_OK) == 0) {
			setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
		} else {
			char mesa[300];
			snprintf(mesa, sizeof(mesa), "%s/mesa", cache);
			mkdir(mesa, 0777);
			setenv("MESA_SHADER_CACHE_DIR", mesa, 0);
			setenv("MESA_SHADER_CACHE_MAX_SIZE", "256M", 0);
		}
		if (access("/var/sweet/m2v-pipelog", F_OK) == 0) {
			setenv("METAL2VULKAN_LOG_PIPELINES", "1", 0);
		}
		/* The frontend cleans and invalidates each command's host pages itself (by address): the kernel (0151) stops
		 * cleaning all 14 MB of imported pages around every SUBMIT and wait, half of backboardd's kernel time in the
		 * 2026-11-25 profile. /var/sweet/mali-kernel-clean gives the cleaning back to the kernel. */
		if (access("/var/sweet/mali-kernel-clean", F_OK) != 0) {
			setenv("SWEET_MALI_SELF_COHERENT", "1", 0);
		}
		/* metal2 (2026-12-01): every shadowed texture named, with why no linear image aliases it (the bridge's
		 * SWEET_M2V_MESSAGES: distinct messages, at most 400 a process), in a file of this process's own (the tests
		 * run as root, backboardd does not). /var/sweet/no-m2v-messages turns it off. */
		if (access("/var/sweet/no-m2v-messages", F_OK) != 0) {
			char messages[300];
			snprintf(messages, sizeof(messages), "/var/tmp/sweetm2v-messages.%s.log", getprogname());
			setenv("SWEET_M2V_MESSAGES", messages, 0);
		}
		/* The shim's WAIT_BO table (fix44) was made for the OpenGL ES library's buffers: off under PanVK. */
		setenv("bo_idle", "0", 0);
		/* metal2's two changes, each with a file that takes it back (a drop of one empty file, no rebuild): the
		 * device's linear alignment 64 (bridge, sweet_linear_alignment) and PanVK's linear images 64-byte aligned in
		 * their memory (patch-panvk.py 3i). */
		if (access("/var/sweet/linear16", F_OK) == 0) {
			setenv("SWEET_LINEAR16", "1", 1);
		}
		if (access("/var/sweet/align4k", F_OK) == 0) {
			setenv("SWEET_IMAGE_ALIGN4K", "1", 1);
		}
		sm2_log("metal2: linear alignment %s, PanVK linear images aligned to %s, shadow log %s",
			getenv("SWEET_LINEAR16") ? "16 (linear16)" : "64", getenv("SWEET_IMAGE_ALIGN4K") ? "4096 (align4k)" : "64",
			getenv("SWEET_M2V_MESSAGES") ? getenv("SWEET_M2V_MESSAGES") : "off");
		uint64_t registryID = 0;
		IORegistryEntryGetRegistryEntryID(port, &registryID);
		/* metal14: PanVK loaded here first, timed apart from the runtime's open (which then finds it loaded);
		 * metal15: and what that load waited on */
		size_t panvk_kb = 0;
		const int resident = resident_percent(DRIVER, &panvk_kb);
		int f0, p0, c0, f1, p1, c1;
		task_events(&f0, &p0, &c0);
		const double cpu0 = thread_cpu_ms();
		CFAbsoluteTime tl = CFAbsoluteTimeGetCurrent();
		void *panvk = dlopen(DRIVER, RTLD_NOW | RTLD_GLOBAL);
		const double load_ms = (CFAbsoluteTimeGetCurrent() - tl) * 1000;
		const double cpu1 = thread_cpu_ms();
		task_events(&f1, &p1, &c1);
		sm2_log("metal15: PanVK load %.0f ms: this thread's CPU %.0f ms; the task's page faults %d, page-ins %d, "
			"copy-on-write %d; the file %zu KB, %d%% of it in memory before", load_ms, cpu1 - cpu0, f1 - f0, p1 - p0,
			c1 - c0, panvk_kb, resident);
		CFAbsoluteTime t0 = CFAbsoluteTimeGetCurrent();
		@try {
			device = native_bridge_metal_open(DRIVER, cache, registryID, missing);
		} @catch (NSException *e) {
			sm2_log("device: exception %s", e.reason.UTF8String);
			device = nil;
		}
		sm2_log("device %s in %.0f ms (cache %s)%s%s", device ? [[device name] UTF8String] : "refused",
			(CFAbsoluteTimeGetCurrent() - t0) * 1000, cache, device ? "" : ": ", device ? "" : nmb_last_error());
		sm2_log("metal14: start: device asked %.0f ms after exec, PanVK loaded in %.0f ms%s, device open in %.0f ms, ready %.0f ms after exec",
			asked_ms, load_ms, panvk ? "" : " (dlopen failed)", (CFAbsoluteTimeGetCurrent() - t0) * 1000, ms_since_exec());
		/* metal6b: where the driver and PanVK are in this process, for naming a crash's addresses (symbolize.yml) */
		for (uint32_t i = 0; i < _dyld_image_count(); i++) {
			const char *path = _dyld_get_image_name(i);
			if (path && (strstr(path, "SweetMTLDriver") || strstr(path, "libvulkan_panfrost")))
				sm2_log("image %s at %p (slide 0x%lx)", path, (const void *)_dyld_get_image_header(i), (unsigned long)_dyld_get_image_vmaddr_slide(i));
		}
		if (device) {
			pin_images();   /* metal15 */
			start_waitprof();   /* metal17 */
			probe_mps(device);   /* metal19 */
		}
		if (device) {
			answer_gaps(device);
			fill_limits(device);   /* round 90: Photos */
			start_telemetry();
		}
	});
	return device;
}

@end
