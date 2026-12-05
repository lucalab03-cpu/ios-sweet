/*
 * air3 (ios-sweet, tools/air): two pieces of HakiOS-MTK's Metal driver done again for this phone, in a file of ours that
 * patch-air.py puts beside their src/metal sources (compiled with them, sweet_air_glue.h first).
 *
 * 1. rwm_on_big_stack: the compiler library's calls on a stack of 16 MB (their worker.cpp says why), on a thread KEPT for
 *    each thread that calls, instead of one made and joined for every call. air_fetch2: backboardd made ~25 such threads
 *    a second, each on whichever Cortex-A55 was free (PRF: CPUs 0-5 held most of its samples, against CPU 6 for
 *    metal2), with a fresh stack (kernel 41 % of its time) and cold caches, while CoreAnimation's display thread -- bound
 *    to a Cortex-A75 by kernel 0170 -- waited in pthread_join; that work ("cpu 12.2 ms/cb") was most of a frame. Here
 *    the display thread's thread binds itself to the same core: 0170 binds a thread that NAMES itself
 *    com.apple.coreanimation.display.primary (to sweetbig_cpu, 6 by default), and the binding stays when it is named
 *    sweet-air-display just after. The two never run at once: the caller waits. Every call runs inside an autorelease
 *    pool (a kept thread drains none at exit); a call made on such a thread runs there directly (it has the stack).
 *    SWEET_AIR_PERCALL (abtest token "aircall") or air.args "air_percall=1": a thread a call, as in air1/air2;
 *    SWEET_AIR_NOBIND ("airnobind") or "air_nobind=1": kept but not bound.
 *
 * 2. sweet_air_clean_commit: at -commit, the surfaces the buffer reads or draws in place out of the processor's caches
 *    (the Mali does not snoop them), as air2 did, but by metal2's rules (metal14, metal19): the surfaces the display
 *    shows -- one of the kernel's last four swapped with the presented size, or a panel-sized shadow of SweetMTLDriver's
 *    -- are left alone where the kernel cleans each row itself before it reads it (0180, sweetmali.fbcaps bit 0): the
 *    CPU never writes them (each is cleaned once, the first time it is seen: its pages were zeroed through the caches).
 *    In air2 that was the frame (828x1792, 5.9 MB) twice -- drawn, then sampled for its shadow -- and the shadow
 *    (720x1604, 4.6 MB), every frame. The rest, from 2 MB a commit, in pieces of 1 MB shared among the cores
 *    (dispatch_apply, as metal19: a clean by address reaches every core's cache). SWEET_AIR_CLEANALL ("aircleanall") or
 *    "air_cleanall=1": every surface on the committing thread, as air2; "air_noclean=1": none.
 *
 * Every 10 s a line "air3 10s: ..." in sweetair.log: commits, what was cleaned and in how long, what was left to the
 * kernel, and the kept threads' calls.
 */
#include "rwm.h"

#include <algorithm>
#include <atomic>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/qos.h>
#include <time.h>
#include <unistd.h>
#include <vector>

extern "C" void *objc_autoreleasePoolPush(void);
extern "C" void objc_autoreleasePoolPop(void *pool);
/* their worker.cpp's rwm_on_big_stack, renamed by patch-air.py */
extern "C" void rwm_on_big_stack_percall(void (*fn)(void *context), void *context);
extern "C" void sweet_air_clean_commit(struct rwm_work *const *works, unsigned count);

namespace {

const char display_thread[] = "com.apple.coreanimation.display.primary";

uint64_t
now_ns(void)
{
	return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

bool
wanted(const char *env, const char *arg)
{
	return getenv(env) != nullptr || rwm_boot_arg(arg);
}

/* ---- 1. the kept threads ---- */

struct companion {
	pthread_mutex_t lock;
	pthread_cond_t work, done;
	void (*fn)(void *);
	void *context;
	bool pending, quit, bind;
};

pthread_key_t companion_key;
pthread_once_t companion_once = PTHREAD_ONCE_INIT;
__thread bool on_companion;
std::atomic<uint64_t> calls{0}, call_ns{0}, run_ns{0};
std::atomic<unsigned> made{0};

void *
companion_main(void *argument)
{
	companion *c = (companion *)argument;

	on_companion = true;
	if (c->bind) {
		/* kernel 0170: bound to sweetbig_cpu by this name; the binding outlives it */
		pthread_setname_np(display_thread);
		pthread_setname_np("sweet-air-display");
	} else {
		pthread_setname_np("sweet-air-big");
	}
	pthread_mutex_lock(&c->lock);
	for (;;) {
		while (!c->pending && !c->quit) {
			pthread_cond_wait(&c->work, &c->lock);
		}
		if (!c->pending) {
			break;
		}
		void (*fn)(void *) = c->fn;
		void *context = c->context;

		pthread_mutex_unlock(&c->lock);

		const uint64_t from = now_ns();
		void *pool = objc_autoreleasePoolPush();

		fn(context);
		objc_autoreleasePoolPop(pool);
		run_ns += now_ns() - from;
		pthread_mutex_lock(&c->lock);
		c->pending = false;
		pthread_mutex_unlock(&c->lock);
		pthread_cond_signal(&c->done);
		pthread_mutex_lock(&c->lock);
	}
	pthread_mutex_unlock(&c->lock);
	pthread_cond_destroy(&c->work);
	pthread_cond_destroy(&c->done);
	pthread_mutex_destroy(&c->lock);
	free(c);
	return nullptr;
}

/* the calling thread has ended: its kept thread ends too (it is waiting, as the caller never left a call open) */
void
companion_gone(void *value)
{
	companion *c = (companion *)value;

	pthread_mutex_lock(&c->lock);
	c->quit = true;
	pthread_mutex_unlock(&c->lock);
	pthread_cond_signal(&c->work);
}

void
companion_key_make(void)
{
	(void)pthread_key_create(&companion_key, companion_gone);
}

companion *
companion_make(void)
{
	char name[64] = { 0 };
	pthread_attr_t attr;
	pthread_t thread;
	companion *c = (companion *)calloc(1, sizeof(*c));

	if (c == nullptr) {
		return nullptr;
	}
	pthread_getname_np(pthread_self(), name, sizeof(name));
	pthread_mutex_init(&c->lock, nullptr);
	pthread_cond_init(&c->work, nullptr);
	pthread_cond_init(&c->done, nullptr);
	c->bind = strcmp(name, display_thread) == 0 && !wanted("SWEET_AIR_NOBIND", "air_nobind=1");

	qos_class_t qos = strcmp(name, display_thread) == 0 ? QOS_CLASS_USER_INTERACTIVE : qos_class_self();

	if (qos == QOS_CLASS_UNSPECIFIED) {
		qos = QOS_CLASS_DEFAULT;
	}
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 16 << 20);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_attr_set_qos_class_np(&attr, qos, 0);

	const int rc = pthread_create(&thread, &attr, companion_main, c);

	pthread_attr_destroy(&attr);
	if (rc != 0) {
		pthread_cond_destroy(&c->work);
		pthread_cond_destroy(&c->done);
		pthread_mutex_destroy(&c->lock);
		free(c);
		rwm_print("air3: no kept thread for \"%s\" (pthread_create %d): a thread a call\n", name, rc);
		return nullptr;
	}

	const unsigned n = ++made;

	if (n <= 12) {
		rwm_print("air3: a kept 16 MB thread for \"%s\"%s, qos 0x%x (%u so far)\n", name[0] ? name : "(no name)",
			  c->bind ? ", bound with it to its core (kernel 0170)" : "", (unsigned)qos, n);
	}
	return c;
}

/* ---- 2. the commit's cache maintenance ---- */

struct range {
	uintptr_t base;
	size_t size;
};

struct display_key {
	uint32_t id;
	uintptr_t base;
	size_t size;
};

std::atomic<uint64_t> c_commits{0}, c_surfaces{0}, c_bytes{0}, c_left{0}, c_left_bytes{0}, c_first{0}, c_ns{0},
	c_parallel{0}, c_over{0};
pthread_mutex_t report_lock = PTHREAD_MUTEX_INITIALIZER;
uint64_t report_ns;

pthread_mutex_t display_lock = PTHREAD_MUTEX_INITIALIZER;
uint32_t display_v[8];          /* panel w, h, presented w, h, the last four surfaces swapped (sweetmali.fbshadow) */
uint64_t display_at;
int display_caps = -1;          /* sweetmali.fbcaps: bit 0, the presenter cleans each row before it reads it */
bool display_backboardd;
display_key display_seen[16];
unsigned display_seen_next;

void
clean_range(uintptr_t base, size_t size)
{
	const uintptr_t end = base + size;

	for (uintptr_t a = base & ~(uintptr_t)63; a < end; a += 64) {
		__asm__ volatile("dc civac, %0" : : "r"(a) : "memory");
	}
	__asm__ volatile("dsb sy" : : : "memory");
}

void
clean_piece(void *context, size_t i)
{
	const range *pieces = (const range *)context;

	clean_range(pieces[i].base, pieces[i].size);
}

/* whether `s` is a surface the display shows (or a shadow it copies from): the CPU never writes those, and the kernel
 * cleans each row before it reads it. Not the first time one is seen: *first, and it is cleaned all the same. */
bool
display_surface(IOSurfaceRef s, uint32_t id, uintptr_t base, size_t size, bool *first)
{
	bool shown = false;

	pthread_mutex_lock(&display_lock);

	const uint64_t now = now_ns();

	if (display_caps < 0) {
		int caps = 0;
		size_t n = sizeof(caps);

		if (sysctlbyname("sweetmali.fbcaps", &caps, &n, nullptr, 0) != 0 || n != sizeof(caps)) {
			caps = 0;
		}
		display_caps = caps;
		display_backboardd = strncmp(getprogname(), "backboardd", 10) == 0;
		rwm_print("air3: the display %s what it shows (sweetmali.fbcaps %d)%s\n", (caps & 1) ? "cleans" : "does not clean",
			  caps, (caps & 1) ? ": its surfaces are not cleaned at commit, once seen" : "");
	}
	if (now - display_at > 50000000ull) {
		size_t n = sizeof(display_v);

		if (sysctlbyname("sweetmali.fbshadow", display_v, &n, nullptr, 0) != 0 || n < sizeof(display_v)) {
			memset(display_v, 0, sizeof(display_v));
		}
		display_at = now;
	}
	if ((display_caps & 1) && display_v[0] != 0 && display_v[2] != 0) {
		const uint32_t w = (uint32_t)IOSurfaceGetWidth(s), h = (uint32_t)IOSurfaceGetHeight(s);

		if (w == display_v[2] && h == display_v[3]) {
			for (int i = 4; i < 8; i++) {
				shown |= display_v[i] == id;
			}
		}
		/* SweetMTLDriver's shadows (airhook): panel-sized BGRA, which the window server makes no other way */
		if (!shown && display_backboardd && w == display_v[0] && h == display_v[1] &&
		    IOSurfaceGetPixelFormat(s) == 0x42475241u) {
			shown = true;
		}
	}
	if (shown) {
		bool known = false;

		for (const display_key &k : display_seen) {
			known |= k.id == id && k.base == base && k.size == size;
		}
		if (!known) {
			display_seen[display_seen_next++ % 16] = display_key{ id, base, size };
			*first = true;
			shown = false;
		}
	}
	pthread_mutex_unlock(&display_lock);
	return shown;
}

void
report_maybe(void)
{
	const uint64_t now = now_ns();

	pthread_mutex_lock(&report_lock);
	if (report_ns == 0) {
		report_ns = now;
	}
	if (now - report_ns < 10000000000ull) {
		pthread_mutex_unlock(&report_lock);
		return;
	}

	const double secs = (double)(now - report_ns) / 1e9;

	report_ns = now;
	pthread_mutex_unlock(&report_lock);

	const uint64_t commits = c_commits.exchange(0), surfaces = c_surfaces.exchange(0), bytes = c_bytes.exchange(0);
	const uint64_t left = c_left.exchange(0), left_bytes = c_left_bytes.exchange(0), first = c_first.exchange(0);
	const uint64_t ns = c_ns.exchange(0), parallel = c_parallel.exchange(0), over = c_over.exchange(0);
	const uint64_t n = calls.exchange(0), cns = call_ns.exchange(0), rns = run_ns.exchange(0);

	rwm_print("air3 %.0fs: %llu commits; cleaned %llu surfaces, %llu MB, in %.0f ms (%.2f ms a commit, %llu shared among "
		  "cores); the display's own left to the kernel %llu (%llu MB), cleaned when first seen %llu%s; kept threads: %llu "
		  "calls, %.2f ms each, %.3f ms of it handing over\n",
		  secs, (unsigned long long)commits, (unsigned long long)surfaces, (unsigned long long)(bytes >> 20), ns / 1e6,
		  commits ? ns / 1e6 / (double)commits : 0.0, (unsigned long long)parallel, (unsigned long long)left,
		  (unsigned long long)(left_bytes >> 20), (unsigned long long)first, over ? "; MORE THAN 64 SURFACES A COMMIT" : "",
		  (unsigned long long)n, n ? cns / 1e6 / (double)n : 0.0, n && cns > rns ? (cns - rns) / 1e6 / (double)n : 0.0);
}

} // namespace

extern "C" void
rwm_on_big_stack(void (*fn)(void *context), void *context)
{
	static int percall = -1;

	if (percall < 0) {
		percall = wanted("SWEET_AIR_PERCALL", "air_percall=1");
		if (percall) {
			rwm_print("air3: the compiler library on a thread made for each call (aircall / air_percall=1)\n");
		}
	}
	if (percall) {
		rwm_on_big_stack_percall(fn, context);
		return;
	}
	if (on_companion) {
		fn(context);
		return;
	}
	pthread_once(&companion_once, companion_key_make);

	companion *c = (companion *)pthread_getspecific(companion_key);

	if (c == nullptr) {
		c = companion_make();
		if (c == nullptr) {
			rwm_on_big_stack_percall(fn, context);
			return;
		}
		pthread_setspecific(companion_key, c);
	}

	const uint64_t from = now_ns();

	pthread_mutex_lock(&c->lock);
	c->fn = fn;
	c->context = context;
	c->pending = true;
	pthread_mutex_unlock(&c->lock);
	pthread_cond_signal(&c->work);
	pthread_mutex_lock(&c->lock);
	while (c->pending) {
		pthread_cond_wait(&c->done, &c->lock);
	}
	pthread_mutex_unlock(&c->lock);
	calls++;
	call_ns += now_ns() - from;
}

extern "C" void
sweet_air_clean_commit(struct rwm_work *const *works, unsigned count)
{
	static int mode = -1;   /* 0 none, 1 air3's, 2 every surface on this thread (air2's) */

	if (mode < 0) {
		mode = rwm_boot_arg("air_noclean=1") ? 0 : wanted("SWEET_AIR_CLEANALL", "air_cleanall=1") ? 2 : 1;
		rwm_print("air3: the commit's surface cleaning: %s\n",
			  mode == 0 ? "none (air_noclean=1)"
			  : mode == 2 ? "every surface, on the committing thread (air2's; aircleanall / air_cleanall=1)"
				      : "the display's own left to the kernel, the rest shared among the cores from 2 MB");
	}
	if (mode == 0) {
		return;
	}

	const uint64_t from = now_ns();
	uint32_t ids[64];
	range ranges[64];
	unsigned nids = 0, nranges = 0;
	uint64_t total = 0;
	bool over = false;

	auto take = [&](uint32_t id) {
		if (id == 0) {
			return;
		}
		for (unsigned j = 0; j < nids; j++) {
			if (ids[j] == id) {
				return;
			}
		}
		if (nids == 64) {
			over = true;
			return;
		}
		ids[nids++] = id;

		IOSurfaceRef s = IOSurfaceLookup(id);

		if (s == nullptr) {
			return;
		}

		const uintptr_t base = (uintptr_t)IOSurfaceGetBaseAddress(s);
		const size_t size = IOSurfaceGetAllocSize(s);
		bool first = false;

		if (base != 0 && size != 0) {
			if (mode == 1 && display_surface(s, id, base, size, &first)) {
				c_left++;
				c_left_bytes += size;
			} else {
				c_first += first ? 1 : 0;
				ranges[nranges++] = range{ base, size };
				total += size;
			}
		}
		CFRelease(s);
	};

	for (unsigned n = 0; n < count; n++) {
		for (unsigned k = 0; k < works[n]->sampled_count; k++) {
			take(works[n]->sampled[k]);
		}
		for (unsigned k = 0; k < works[n]->target_surface_count; k++) {
			take(works[n]->target_surface[k]);
		}
	}
	if (mode == 1 && total >= (2u << 20)) {
		std::vector<range> pieces;

		pieces.reserve((size_t)(total >> 20) + nranges + 1);
		for (unsigned i = 0; i < nranges; i++) {
			for (size_t done = 0; done < ranges[i].size; done += (1u << 20)) {
				pieces.push_back(range{ ranges[i].base + done, std::min<size_t>(1u << 20, ranges[i].size - done) });
			}
		}
		dispatch_apply_f(pieces.size(), DISPATCH_APPLY_AUTO, pieces.data(), clean_piece);
		c_parallel++;
	} else {
		for (unsigned i = 0; i < nranges; i++) {
			clean_range(ranges[i].base, ranges[i].size);
		}
	}
	c_commits++;
	c_surfaces += nranges;
	c_bytes += total;
	c_ns += now_ns() - from;
	c_over += over ? 1 : 0;
	report_maybe();
}
