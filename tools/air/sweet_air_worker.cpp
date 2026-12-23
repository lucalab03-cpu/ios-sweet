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
 * 3. air4, the other direction and the kernel's share. air_fetch3: backboardd on air asked the kernel for mode 1
 *    (queued, the kernel keeping imported pages coherent): every SUBMIT cleaned, and every WAIT_BO that found its buffer
 *    idle invalidated, ALL its imported pages -- set/way flushes (FlushPoC_Dcache, clean_mmu_dcache) from
 *    SweetMaliUserClient::waitBO and ::submit, 64 % of backboardd's samples in the kernel, Mesa's buffer cache asking
 *    WAIT_BO for every buffer it looked at (panfrost_bo_cache_fetch -> panfrost_kmod_bo_wait, half of the commit's
 *    work). SweetMTLDriver now asks for mode 3 for air as metal2 does (SWEET_MALI_SELF_COHERENT=1; abtest token
 *    "airkclean" or /var/sweet/mali-kernel-clean: the kernel's way), so this file keeps the pages coherent: the commit's
 *    cleaning above (processor -> GPU) and, when the GPU is done with a buffer, its targets that are not the display's
 *    invalidated (GPU -> processor; sweet_air_completed), and a texture's surface before -getBytes: reads it.
 *
 * 4. air4, pipelines that hang the GPU. air_fetch3 (and air_fetch2's airsync phase): the first draws of
 *    com.apple.coreanimation.draw.PBGRABsovXm_TmuaA2Xhf_Ixrg_Isqr (fixed_vert_lph_spc / fixed_frag_lph_cph) left a
 *    fragment chain running ("did not end in 2000 ms (status 0x8)"), the kernel reset the GPU, the next frame drew it
 *    again: 42 resets, 0.3 frames a second, pictures half drawn. A pipeline whose label is in /var/sweet/air-quarantine
 *    or /var/tmp/sweetair-quarantine.txt has its draws kept but not rasterized (an empty scissor: the pass's loads and
 *    clears still happen, the fragment shader never runs) -- that element of the picture is missing instead of the
 *    picture. A command buffer with a pipeline never seen finish in time (known: /var/tmp/sweetair-known.txt) is waited
 *    for right after it is sent off, up to 1.5 s; not done by then, its new pipelines are quarantined (the file
 *    remembers them for the next window server and the next boot). A quarantined pipeline's NIR, as panfrost gets it,
 *    goes to /var/tmp/sweetair-nir-<boot>-<pid>-<n>.txt when it is built (the reason is in the shader). A buffer that takes
 *    more than 1.5 s from -commit to done is named with its pipelines. SWEET_AIR_NOGUARD ("airnoguard") or
 *    "air_noguard=1": none of this.
 *
 * 5. air6 (air_fetch5: with the Isqr pipelines quarantined the second air window server of a boot still hung, on buffers
 *    whose pipelines all drew in the first one): a hung buffer's passes (target size and format, draws, pipelines) and
 *    the last 256 KB of the shim's chain log -- panfrost tags each batch it sends ("air b<seq> WxH f<format> d<draws>"),
 *    so the kernel's "chain 0x... did not end" names the pass -- go to /var/tmp/sweetair-hang-<boot>-<pid>-<n>.txt.
 *
 * 6. air7 (air_fetch6: all 10 hung batches had a batch pool past 64 KB, from constant buffers uploaded whole): the library
 *    binds such a buffer in place or uploads 64 KB (patch-air.py); "air7 10s" lines count them.
 *
 * 7. air8 (air_fetch7: kernel 0182 showed AS0 page faults on instruction fetches at the first byte of a 64 KB slot): panfrost
 *    writes eight blend descriptors (a shader writing a target past the framebuffer's read stale pool memory: an old
 *    blend shader's address) and keeps executable buffers; "air8 10s" lines count such draws; the hang file adds the
 *    shim's buffer history (sweet_drm_bo_history). All in patch-air.py and sweet-drm.
 *
 * 8. air10: the pipeline guard and quarantine off unless asked (SWEET_AIR_GUARD / air_guard=1): what they fenced was air8's
 *    stale blend descriptors. Frames (buffers drawing into the display's surfaces) more than 20 ms apart are put down to
 *    the late commit, our encoding, the GPU or the rest ("air10 10s" lines, frame_done_locked).
 *
 * 9. air11: the shipped quarantine applies without the guard (air10's Isqr draws hung the GPU 35 times), the guard's
 *    learned lists only with it; up to 4 quarantined pipelines' NIR dumped; the libraries' load addresses printed once
 *    for the profiler.
 *
 * 10. air12 (air_fetch11: 23 hangs, each an instruction fetch at 0x185e0000 right after a blend shader was made at
 *    0x1185e0000): a blend shader runs at its fragment shader's upper 32 address bits. Kernel 0185 gives executable
 *    buffers their own 4 GB; patch-air.py checks every draw and turns a target off where they differ; "air12 10s"
 *    lines count it. The shipped quarantine is empty again: the Isqr hangs were these.
 *
 * Every 10 s a line "air3 10s: ..." in sweetair.log: commits, what was cleaned and in how long, what was left to the
 * kernel, and the kept threads' calls; "air4 10s: ..." the guard's and the invalidation's.
 */
#include "rwm.h"

#include <algorithm>
#include <atomic>
#include <dirent.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <sys/qos.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>
#include <zlib.h>

extern "C" void *objc_autoreleasePoolPush(void);
extern "C" void objc_autoreleasePoolPop(void *pool);
/* their worker.cpp's rwm_on_big_stack, renamed by patch-air.py */
extern "C" void rwm_on_big_stack_percall(void (*fn)(void *context), void *context);
/* called from their cmdbuf.cpp, pipeline.cpp and texture.cpp (patch-air.py) */
extern "C" void sweet_air_commit(struct rwm_command *c, struct rwm_work *const *works, unsigned count,
				 const char *(*label)(void *pipeline));
extern "C" void sweet_air_begin(const struct rwm_command *c);
extern "C" void sweet_air_ran(struct rwm_command *c, bool sent);
extern "C" void sweet_air_completed(struct rwm_command *c);
extern "C" void sweet_air_before_cpu_read(const struct rwm_texture *texture);
extern "C" void sweet_air_compile_label(const char *label);
extern "C" void sweet_air_compile_dump(bool before);
/* texture.cpp (patch-air.py, air6) */
extern "C" void sweet_air_texture_shape(const struct rwm_texture *texture, unsigned *width, unsigned *height,
					unsigned *format);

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
	bool inherit;                   /* air43: runs at its caller's scheduling (policy, priority) */
	int policy, priority;           /* air43: the caller's, from pthread_getschedparam when the thread was made */
};

/* air43: an abtest token in this phase's name (SweetMTLDriver puts it in SWEET_AB_PHASE) */
bool
ab_token(const char *token)
{
	const char *phase = getenv("SWEET_AB_PHASE");

	return phase != nullptr && strstr(phase, token) != nullptr;
}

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
	if (c->inherit) {
		/*
		 * air43 (2026-12-20): the display thread's kept thread at the display thread's own scheduling. Its QoS
		 * (user-interactive) is clamped to user-initiated in a daemon: kernel 0194's "SWEET WAIT" lines of round 68
		 * gave it priority 37 against the display thread's 54, bound to the same core (6), so SpringBoard's and the
		 * apps' threads at 46-47 that landed on core 6 ran first while CoreAnimation's display thread waited for it:
		 * 40-130 ms runnable every 10 s, single waits up to 47 ms, and after a backboardd restart ~1 s every 10 s with
		 * waits up to 204 ms (the 32 % late frames there). The two never run at once (the caller waits), so the same
		 * priority costs nothing to the display thread.
		 */
		struct sched_param want = {}, now = {};
		int policy = 0;

		want.sched_priority = c->priority;

		const int rc = pthread_setschedparam(pthread_self(), c->policy, &want);

		(void)pthread_getschedparam(pthread_self(), &policy, &now);
		rwm_print("air43: the display thread's kept thread at its scheduling: policy %d priority %d asked, %s "
			  "(now policy %d priority %d)\n", c->policy, c->priority, rc == 0 ? "set" : "REFUSED", policy,
			  now.sched_priority);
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
	/* air43: the display thread's kept thread at its caller's scheduling, unless air.args "air_inherit=0" or the abtest
	 * token "noinherit" (then its QoS alone, as before) */
	if (strcmp(name, display_thread) == 0 && !rwm_boot_arg("air_inherit=0") && !ab_token("noinherit")) {
		struct sched_param param = {};

		c->inherit = pthread_getschedparam(pthread_self(), &c->policy, &param) == 0;
		c->priority = param.sched_priority;
	} else if (strcmp(name, display_thread) == 0) {
		rwm_print("air43: the display thread's kept thread at its QoS alone, as before (air_inherit=0 / noinherit)\n");
	}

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

/* ---- 3, 4. air4: coherency the other way, and the pipelines that hang the GPU ---- */

bool
self_coherent(void)
{
	static int on = -1;

	if (on < 0) {
		const char *e = getenv("SWEET_MALI_SELF_COHERENT");

		on = e != nullptr && strcmp(e, "1") == 0;
	}
	return on;
}

bool
guard_on(void)
{
	static int on = -1;

	if (on < 0) {
		/* air10: off unless asked (SWEET_AIR_GUARD / air_guard=1): the hangs it fenced were stale blend descriptors (air8) */
		on = wanted("SWEET_AIR_GUARD", "air_guard=1") && !wanted("SWEET_AIR_NOGUARD", "air_noguard=1");
	}
	return on;
}

/* air11: the shipped quarantine (air-quarantine.txt) applies whether or not the guard runs: air10 drew the Isqr
 * pipelines again and the GPU hung 35 times (AS0 page faults on instruction fetches at one address, 0x6970000).
 * SWEET_AIR_NOQUARANTINE / air_noquarantine=1: nothing quarantined. */
bool
quarantine_on(void)
{
	static int on = -1;

	if (on < 0) {
		on = !wanted("SWEET_AIR_NOQUARANTINE", "air_noquarantine=1");
	}
	return on;
}

const char quarantine_shipped[] = "/var/sweet/air-quarantine";
const char quarantine_learned[] = "/var/tmp/sweetair-quarantine.txt";
const char known_learned[] = "/var/tmp/sweetair-known.txt";
const uint64_t probe_ns = 1500000000ull;        /* the kernel resets a chain after 2 s */

enum { F_KNOWN = 1, F_QUARANTINED = 2, F_SAID = 4, F_DUMPED = 8 };

/* one command buffer from -commit to done: the pipelines it draws with and the surfaces it draws into in place that
 * the display does not clean itself */
/* air6: a pass of a command buffer as it was recorded (works drawing into the same first target, in a row) */
struct pass {
	unsigned kind, width, height, format, draws, nlabels;
	int labels[6];
};

struct record {
	const void *c;
	uint64_t committed_ns;
	unsigned nlabels, nfresh, ndrawn, npasses;
	int labels[32];
	int fresh[32];
	uint32_t drawn[8];
	uint32_t shown[4];              /* air44: the display's surfaces (and shadows) it draws into */
	unsigned nshown;
	pass passes[16];
	const void *last_target;
	bool frame;                     /* air10: draws into a surface the display shows */
	uint64_t ran_ns;                /* air10: its works executed (sweet_air_ran) */
	uint64_t born_ns;               /* air39: when CoreAnimation made it (their rwm_command_begin), same clock */
	unsigned road;                  /* air52: by which road it was made (1 + its place in g_roads), 0 not known */
};

/*
 * air52 (2026-12-22): by which road CoreAnimation starts a frame. Rounds 78 and 79: most late frames are CoreAnimation's
 * part and the GPU's in a row, and most of those are made 2-5 ms after the frame before's done -- something tells
 * CoreAnimation then. The calls that led to each command buffer (backtrace at -commandBuffer, on its own thread) say what:
 * the refresh (IOMobileFramebuffer's callback), a completed handler (a libdispatch block), a timer. Frames in motion are
 * counted by road and by air39's three times; a road's calls are written once, as image+offset. With q_lock.
 */
struct road {
	uint64_t key;                   /* of its outermost calls (road_calls of them) */
	int n;
	void *pc[48];
	uint64_t before, soon, later;
	bool told;
};
const int road_calls = 12;
road g_roads[12];
unsigned g_nroads;
struct { const void *c; unsigned road; } g_begun[64];   /* the last command buffers made */
unsigned g_begun_next;

pthread_mutex_t q_lock = PTHREAD_MUTEX_INITIALIZER;
std::unordered_map<std::string, int> *q_ids;
std::vector<std::string> *q_names;
std::vector<uint8_t> *q_flags;
std::vector<std::string> *q_patterns;   /* air5: "*TEXT" lines, every label containing TEXT */
record q_ring[128];
unsigned q_next;
bool q_loaded;
/* air10: frames and late frames (frame_done_locked, below) */
std::atomic<uint64_t> g_frames{0}, g_frames_late{0}, g_late_commit{0}, g_late_encode{0}, g_late_gpu{0}, g_late_other{0};
std::atomic<unsigned> g_late_told{0};
/* air39: frames in motion by when CoreAnimation made them, against the frame before's done */
std::atomic<uint64_t> g_made_before{0}, g_made_soon{0}, g_made_later{0};
std::atomic<uint64_t> g_probes{0}, g_probe_ns{0}, g_unrasterized{0}, g_slow{0}, g_quarantined{0}, g_invalidated{0},
	g_invalidated_bytes{0};
std::atomic<uint64_t> g_air44_shots{0};   /* air44: shots of the shadow */

/* air44: how many frames the library moved into AFBC (section 11 below) */
unsigned
air44_moved(void)
{
	static unsigned (*fn)(void);
	static std::atomic<int> looked{0};

	if (!looked.load(std::memory_order_acquire)) {
		fn = (unsigned (*)(void))dlsym(rwm_air()->handle, "sweet_air44_count");
		looked.store(1, std::memory_order_release);
	}
	return fn != nullptr ? fn() : 0;
}


/* with q_lock: a label's number */
int
intern_locked(const char *label)
{
	if (q_ids == nullptr) {
		q_ids = new std::unordered_map<std::string, int>();
		q_names = new std::vector<std::string>();
		q_flags = new std::vector<uint8_t>();
	}

	auto it = q_ids->find(label);

	if (it != q_ids->end()) {
		return it->second;
	}

	const int id = (int)q_names->size();
	uint8_t flags = 0;

	for (size_t i = 0; q_patterns != nullptr && i < q_patterns->size(); i++) {
		if (strstr(label, (*q_patterns)[i].c_str()) != nullptr) {
			flags |= F_QUARANTINED;
		}
	}
	q_ids->emplace(label, id);
	q_names->push_back(label);
	q_flags->push_back(flags);
	return id;
}

void
load_list_locked(const char *path, uint8_t flag)
{
	FILE *f = fopen(path, "r");
	char line[512];
	unsigned n = 0;

	if (f == nullptr) {
		return;
	}
	while (fgets(line, sizeof(line), f) != nullptr) {
		size_t len = strlen(line);

		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t')) {
			line[--len] = '\0';
		}
		if (len == 0 || line[0] == '#') {
			continue;
		}
		if (line[0] == '*' && line[1] != 0 && flag == F_QUARANTINED) {
			/* air5: a family, by what its labels contain (the ones known already, and any made later) */
			if (q_patterns == nullptr) {
				q_patterns = new std::vector<std::string>();
			}
			q_patterns->push_back(line + 1);
			for (size_t i = 0; i < q_names->size(); i++) {
				if ((*q_names)[i].find(line + 1) != std::string::npos) {
					(*q_flags)[i] |= F_QUARANTINED;
				}
			}
			n++;
			continue;
		}
		(*q_flags)[intern_locked(line)] |= flag;
		n++;
	}
	fclose(f);
	rwm_print("air4: %u pipelines %s from %s\n", n, flag == F_QUARANTINED ? "quarantined" : "known to finish", path);
}

/* with q_lock, once */
void
load_locked(void)
{
	if (q_loaded) {
		return;
	}
	q_loaded = true;
	(void)intern_locked("");
	if (quarantine_on()) {
		load_list_locked(quarantine_shipped, F_QUARANTINED);
	}
	if (guard_on()) {
		/* air11: what the guard learned, only with the guard (the learned lists of the hang era name pipelines that
		 * were never the cause) */
		load_list_locked(known_learned, F_KNOWN);
		load_list_locked(quarantine_learned, F_QUARANTINED);
	}
}

void
append_line(const char *path, const std::string &text)
{
	FILE *f = fopen(path, "a");

	if (f != nullptr) {
		fprintf(f, "%s\n", text.c_str());
		fclose(f);
		chmod(path, 0666);
	}
}

/* with q_lock */
record *
find_locked(const void *c)
{
	for (record &r : q_ring) {
		if (r.c == c) {
			return &r;
		}
	}
	return nullptr;
}

/* with q_lock: the labels of `ids` joined, for a line */
std::string
joined_locked(const int *ids, unsigned n)
{
	std::string out;

	for (unsigned i = 0; i < n; i++) {
		const std::string &name = (*q_names)[ids[i]];
		const size_t at = name.rfind('.');

		out += i ? ", " : "";
		out += at != std::string::npos ? name.substr(at + 1) : name;
	}
	return out;
}

/* a pipeline's draws kept, nothing rasterized: an empty scissor (the library's x1 = x0, y1 = y0; panfrost then culls the
 * draw whole, batch->scissor_culls_everything), the pass's load actions and clears untouched */
void
unrasterize(struct rwm_work *w)
{
	memset(w->scissor, 0, sizeof(w->scissor));
	w->draw.scissor = w->scissor;
}

/* the NIR dump for a quarantined pipeline being built: the compiler library's sweet_air_dump_next (patch-air.py) */
char dump_path[256];
unsigned dumps;

void (*dump_next(void))(const char *)
{
	static void (*fn)(const char *);
	static bool looked;

	if (!looked) {
		looked = true;
		fn = (void (*)(const char *))dlsym(rwm_air()->handle, "sweet_air_dump_next");
	}
	return fn;
}

/* air52: the roads' counts since the last time, and the calls of those not written yet */
void
tell_roads(double secs)
{
	static road copy[sizeof(g_roads) / sizeof(g_roads[0])];         /* (one thread at a time: the 10 s lines') */
	unsigned n;
	std::string counts;
	char text[200];

	pthread_mutex_lock(&q_lock);
	n = g_nroads;
	memcpy(copy, g_roads, sizeof(copy));
	for (unsigned i = 0; i < n; i++) {
		g_roads[i].before = g_roads[i].soon = g_roads[i].later = 0;
		g_roads[i].told |= copy[i].before + copy[i].soon + copy[i].later != 0;
	}
	pthread_mutex_unlock(&q_lock);
	for (unsigned i = 0; i < n; i++) {
		const road &w = copy[i];

		if (w.before + w.soon + w.later == 0) {
			continue;
		}
		snprintf(text, sizeof(text), "%s road %u: %llu before, %llu within 4 ms, %llu later", counts.empty() ? "" : ";", i + 1,
			 (unsigned long long)w.before, (unsigned long long)w.soon, (unsigned long long)w.later);
		counts += text;
		if (w.told) {
			continue;
		}

		std::string calls;

		for (int k = 0; k < w.n; k++) {
			Dl_info at = {};
			const char *image = "?";

			if (dladdr(w.pc[k], &at) != 0 && at.dli_fname != nullptr) {
				const char *slash = strrchr(at.dli_fname, '/');

				image = slash != nullptr ? slash + 1 : at.dli_fname;
			}
			snprintf(text, sizeof(text), " %s+%#llx", image,
				 (unsigned long long)((uintptr_t)w.pc[k] - (uintptr_t)at.dli_fbase));
			calls += text;
			if (calls.size() > 700 || k + 1 == w.n) {
				rwm_print("air52: road %u, from the inside out:%s\n", i + 1, calls.c_str());
				calls.clear();
			}
		}
	}
	if (!counts.empty()) {
		rwm_print("air52 %.0fs: frames in motion made, against the frame before's done:%s\n", secs, counts.c_str());
	}
}

/* air6/air9: earlier boots' hang files go, once a process (at its first 10 s line: a fetch shows this boot's only) */
void
forget_old_hangs(void)
{
	char uuid[64] = "", path[300], tag[16];
	size_t ulen = sizeof(uuid) - 1;

	if (sysctlbyname("kern.bootsessionuuid", uuid, &ulen, nullptr, 0) != 0 || uuid[0] == 0) {
		return;
	}
	snprintf(tag, sizeof(tag), "%.8s", uuid);

	DIR *d = opendir("/var/tmp");

	for (struct dirent *e; d != nullptr && (e = readdir(d)) != nullptr;) {
		if (strncmp(e->d_name, "sweetair-hang-", 14) == 0 && strncmp(e->d_name + 14, tag, strlen(tag)) != 0) {
			snprintf(path, sizeof(path), "/var/tmp/%s", e->d_name);
			unlink(path);
		}
	}
	if (d != nullptr) {
		closedir(d);
	}
}

/* air6: the shim's chain log (sweet-drm's chain_tag: panfrost's batches tag it, patch-air.py) */
const char chains_log[] = "/var/tmp/sweetdrm-chains.log";

void
write_hang(const std::string &text)
{
	static unsigned n;
	char uuid[64] = "", path[160];
	size_t ulen = sizeof(uuid) - 1;

	if (sysctlbyname("kern.bootsessionuuid", uuid, &ulen, nullptr, 0) != 0 || uuid[0] == 0) {
		strlcpy(uuid, "0", sizeof(uuid));
	}
	snprintf(path, sizeof(path), "/var/tmp/sweetair-hang-%.8s-%d-%u.txt", uuid, getpid(), n++);

	FILE *out = fopen(path, "w");

	if (out == nullptr) {
		return;
	}
	fputs(text.c_str(), out);

	/* air53: the shim writes its lines 64 KB at a time: the ones it still has first */
	if (void (*flush)(void) = (void (*)(void))dlsym(rwm_air()->handle, "sweet_drm_chain_flush"); flush != nullptr) {
		flush();
	}

	FILE *in = fopen(chains_log, "r");

	if (in != nullptr) {
		/* the last 256 KB: the hung chain was sent ~2 s before the buffer was done */
		fseek(in, 0, SEEK_END);

		const long size = ftell(in), from = size > (256 << 10) ? size - (256 << 10) : 0;
		char buffer[16384];
		size_t got;

		fprintf(out, "the last %ld bytes of %s:\n", size - from, chains_log);
		fseek(in, from, SEEK_SET);
		while ((got = fread(buffer, 1, sizeof(buffer), in)) > 0) {
			fwrite(buffer, 1, got, out);
		}
		fclose(in);
	}

	/* air8: the shim's last CREATE_BOs and GEM_CLOSEs with their GPU addresses (the kernel's 0182 line names a fault
	 * address: which buffer was there, made or closed when) */
	static size_t (*history)(char *, size_t);
	static bool looked;

	if (!looked) {
		looked = true;
		history = (size_t (*)(char *, size_t))dlsym(rwm_air()->handle, "sweet_drm_bo_history");
	}
	if (history != nullptr) {
		const size_t room = 512 << 10;
		char *text = (char *)malloc(room);

		if (text != nullptr) {
			const size_t got = history(text, room);

			fprintf(out, "\nthis process's buffers (sweet-drm, air8: C made, X closed, alive; flags 1 NOEXEC 2 HEAP; us "
				     "of the kernel's clock):\n");
			fwrite(text, 1, got, out);
			free(text);
		}
	}
	fclose(out);
	chmod(path, 0666);
	rwm_print("air6: a hung command buffer's passes and chains: %s\n", path);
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

	/* air6: the chain log kept small (the shim appends; a hang copies its last 256 KB) */
	struct stat st;

	if (stat(chains_log, &st) == 0 && st.st_size > (4 << 20) && truncate(chains_log, 0) != 0) {
		rwm_print("air6: %s not truncated\n", chains_log);
	}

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

	const uint64_t probes = g_probes.exchange(0), probe_wait = g_probe_ns.exchange(0), unrast = g_unrasterized.exchange(0);
	const uint64_t slow = g_slow.exchange(0), quarantined = g_quarantined.exchange(0);
	const uint64_t inval = g_invalidated.exchange(0), inval_bytes = g_invalidated_bytes.exchange(0);

	rwm_print("air4 %.0fs: imported pages kept coherent by %s; after the GPU %llu surfaces (%llu MB) invalidated; guard: %llu "
		  "buffers with new pipelines waited for (%.0f ms), %llu pipelines quarantined, %llu draws not rasterized, %llu "
		  "buffers over 1.5 s\n",
		  secs, self_coherent() ? "this process (mode 3)" : "the kernel (mode 1)", (unsigned long long)inval,
		  (unsigned long long)(inval_bytes >> 20), (unsigned long long)probes, probe_wait / 1e6,
		  (unsigned long long)quarantined, (unsigned long long)unrast, (unsigned long long)slow);

	{	/* air44 */
		const unsigned moved = air44_moved();

		if (moved != 0) {
			rwm_print("air44 %.0fs: %u frames moved into AFBC so far; %llu shots of the panel's shadow\n", secs, moved,
				  (unsigned long long)g_air44_shots.load());
		}
	}

	{
		const uint64_t frames = g_frames.exchange(0), late = g_frames_late.exchange(0);
		const uint64_t lc = g_late_commit.exchange(0), le = g_late_encode.exchange(0), lg = g_late_gpu.exchange(0),
			       lo = g_late_other.exchange(0);

		const uint64_t mb = g_made_before.exchange(0), ms = g_made_soon.exchange(0), ml = g_made_later.exchange(0);

		g_late_told = 0;
		if (frames != 0) {
			rwm_print("air10 %.0fs: %llu frames, %llu of them over 20 ms after the previous (%.0f%%): the commit late %llu, "
				  "our encoding %llu, the GPU %llu, the rest %llu; made before the frame before was done %llu, "
				  "within 4 ms after it %llu, later %llu (air39)\n",
				  secs, (unsigned long long)frames, (unsigned long long)late, 100.0 * late / frames,
				  (unsigned long long)lc, (unsigned long long)le, (unsigned long long)lg, (unsigned long long)lo,
				  (unsigned long long)mb, (unsigned long long)ms, (unsigned long long)ml);
		}
	}

	tell_roads(secs);       /* air52 */

	static bool forgot;

	if (!forgot) {
		forgot = true;
		forget_old_hangs();

		/* air11: where the two libraries are, for the kernel profiler's samples (PRF lines, sweetprof) */
		Dl_info lib = {}, plugin = {};
		void *draw = dlsym(rwm_air()->handle, "rwa_render_draw");

		if (draw != nullptr && dladdr(draw, &lib) != 0 && dladdr((const void *)&sweet_air_commit, &plugin) != 0) {
			rwm_print("air11: images: %s at %p, %s at %p (rwa_render_draw %p)\n", lib.dli_fname, lib.dli_fbase,
				  plugin.dli_fname, plugin.dli_fbase, draw);
		}
	}

	/* air7: constant buffers past the 64 KB a uniform buffer descriptor reaches (patch-air.py, air_metal.c) */
	static void (*ubo_stats)(unsigned long *, unsigned long *, unsigned long *);
	static bool ubo_looked;
	static unsigned long ubo_in_place, ubo_capped;

	if (!ubo_looked) {
		ubo_looked = true;
		ubo_stats = (void (*)(unsigned long *, unsigned long *, unsigned long *))dlsym(rwm_air()->handle,
											      "sweet_air_ubo_stats");
	}
	if (ubo_stats != nullptr) {
		unsigned long in_place, capped, largest;

		ubo_stats(&in_place, &capped, &largest);
		rwm_print("air7 %.0fs: constant buffers read at a run-time offset, past 64 KB: %lu bound in place, %lu "
			  "uploaded 64 KB (largest %lu KB; air6 uploaded all of it)\n", secs, in_place - ubo_in_place,
			  capped - ubo_capped, largest >> 10);
		ubo_in_place = in_place;
		ubo_capped = capped;
	}

	/* air8: draws whose fragment shader writes a colour target past the framebuffer's (patch-air.py, pan_cmdstream.c:
	 * their blend descriptor was whatever the pool memory held before air8) */
	static void (*blend_stats)(unsigned long *, unsigned long *);
	static bool blend_looked;
	static unsigned long blend_draws, blend_beyond;

	if (!blend_looked) {
		blend_looked = true;
		blend_stats = (void (*)(unsigned long *, unsigned long *))dlsym(rwm_air()->handle, "sweet_air_blend_stats");
	}
	if (blend_stats != nullptr) {
		unsigned long draws, beyond;

		blend_stats(&draws, &beyond);
		rwm_print("air8 %.0fs: %lu draws, %lu of them with a fragment shader writing a colour target past the "
			  "framebuffer's (now an \"off\" blend descriptor there, before air8 stale pool memory)\n", secs,
			  draws - blend_draws, beyond - blend_beyond);
		blend_draws = draws;
		blend_beyond = beyond;
	}

	/* air12: blend shaders against their fragment shader's upper 32 address bits (patch-air.py, pan_cmdstream.c; kernel
	 * 0185 gives executable buffers one 4 GB, from 0x700000000) */
	static void (*exec_stats)(unsigned long *, unsigned long *, uint64_t *, uint64_t *);
	static bool exec_looked, exec_said;
	static unsigned long exec_draws, exec_split;

	if (!exec_looked) {
		exec_looked = true;
		exec_stats = (void (*)(unsigned long *, unsigned long *, uint64_t *, uint64_t *))dlsym(rwm_air()->handle,
												      "sweet_air_exec_stats");
		if (exec_stats == nullptr) {
			rwm_print("air12: this libsweet-air has no sweet_air_exec_stats: no blend shader check\n");
		}
	}
	if (exec_stats != nullptr) {
		unsigned long draws, split;
		uint64_t first_blend, first_fs;

		exec_stats(&draws, &split, &first_blend, &first_fs);
		if (!exec_said && first_blend != 0) {
			exec_said = true;
			rwm_print("air12: the first blend shader at 0x%llx, its fragment shader at 0x%llx: %s\n",
				  (unsigned long long)first_blend, (unsigned long long)first_fs,
				  (first_blend >> 32) == (first_fs >> 32) ? "the same 4 GB" : "ANOTHER 4 GB (that target off)");
		}
		rwm_print("air12 %.0fs: %lu draws with a blend shader, %lu of them in another 4 GB than their fragment shader "
			  "(that target off; before air12 a GPU hang)\n", secs, draws - exec_draws, split - exec_split);
		exec_draws = draws;
		exec_split = split;
	}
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

/* air52: a command buffer made, on the thread that asked for it (their rwm_command_begin) */
extern "C" void
sweet_air_begin(const struct rwm_command *cmd)
{
	void *pc[64];
	const int n = backtrace(pc, 64);
	uint64_t key = 14695981039346656037ull;         /* FNV-1a */
	unsigned at;

	for (int k = n > road_calls ? n - road_calls : 0; k < n; k++) {
		key = (key ^ (uint64_t)(uintptr_t)pc[k]) * 1099511628211ull;
	}
	pthread_mutex_lock(&q_lock);
	for (at = 0; at < g_nroads && g_roads[at].key != key; at++) {
	}
	if (at == g_nroads && at < sizeof(g_roads) / sizeof(g_roads[0])) {
		road &w = g_roads[at];

		w.key = key;
		w.n = std::min(n, (int)(sizeof(w.pc) / sizeof(w.pc[0])));
		memcpy(w.pc, pc + (n - w.n), sizeof(pc[0]) * (size_t)w.n);
		g_nroads++;
	}

	unsigned slot = 0;

	/* (an address used again: its entry is this buffer's now) */
	while (slot < sizeof(g_begun) / sizeof(g_begun[0]) && g_begun[slot].c != cmd) {
		slot++;
	}
	if (slot == sizeof(g_begun) / sizeof(g_begun[0])) {
		slot = g_begun_next++ % (sizeof(g_begun) / sizeof(g_begun[0]));
	}
	g_begun[slot].c = cmd;
	g_begun[slot].road = at < g_nroads ? at + 1 : 0;
	pthread_mutex_unlock(&q_lock);
}

extern "C" void
sweet_air_commit(struct rwm_command *cmd, struct rwm_work *const *works, unsigned count, const char *(*label)(void *pipeline))
{
	static int mode = -1;   /* 0 none, 1 air3's, 2 every surface on this thread (air2's) */

	if (mode < 0) {
		mode = rwm_boot_arg("air_noclean=1") ? 0 : wanted("SWEET_AIR_CLEANALL", "air_cleanall=1") ? 2 : 1;
		rwm_print("air3: the commit's surface cleaning: %s\n",
			  mode == 0 ? "none (air_noclean=1)"
			  : mode == 2 ? "every surface, on the committing thread (air2's; aircleanall / air_cleanall=1)"
				      : "the display's own left to the kernel, the rest shared among the cores from 2 MB");
		rwm_print("air4: imported pages kept coherent by %s; pipeline guard %s\n",
			  self_coherent() ? "this process (kernel mode 3)" : "the kernel (mode 1: airkclean, or no SWEET_MALI_SELF_COHERENT)",
			  guard_on() ? "on (SWEET_AIR_GUARD / air_guard=1)" : "off (air10: SWEET_AIR_GUARD or air_guard=1 to have it)");
	}

	const uint64_t from = now_ns();
	uint32_t ids[64], drawn[8], shown[4];
	range ranges[64];
	unsigned nids = 0, nranges = 0, ndrawn = 0, nshown = 0;
	uint64_t total = 0;
	bool over = false, frame = false;

	/* a surface read or drawn in place: cleaned now unless it is the display's; `target`: drawn into, so invalidated
	 * when the GPU is done with the buffer (mode 3), unless it is the display's */
	auto take = [&](uint32_t id, bool target) {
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
			if (mode != 2 && display_surface(s, id, base, size, &first)) {
				c_left++;
				c_left_bytes += size;
				frame |= target;        /* air10 */
				if (target && nshown < 4) {
					shown[nshown++] = id;   /* air44 */
				}
			} else {
				c_first += first ? 1 : 0;
				if (mode != 0) {
					ranges[nranges++] = range{ base, size };
					total += size;
				}
				if (target && ndrawn < 8) {
					drawn[ndrawn++] = id;
				}
			}
		}
		CFRelease(s);
	};

	for (unsigned n = 0; n < count; n++) {
		for (unsigned k = 0; k < works[n]->target_surface_count; k++) {
			take(works[n]->target_surface[k], true);
		}
		for (unsigned k = 0; k < works[n]->sampled_count; k++) {
			take(works[n]->sampled[k], false);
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

	/* the buffer's record: its pipelines (quarantined ones not rasterized, new ones to be waited for) and its targets */
	pthread_mutex_lock(&q_lock);
	load_locked();

	record *r = find_locked(cmd);

	if (r == nullptr) {
		r = &q_ring[q_next++ % (sizeof(q_ring) / sizeof(q_ring[0]))];
	}
	*r = record{};
	r->c = cmd;
	r->committed_ns = from;
	r->born_ns = cmd->born;         /* air39 */
	for (const auto &b : g_begun) {
		if (b.c == cmd) {
			r->road = b.road;       /* air52 */
		}
	}
	r->frame = frame;
	r->ndrawn = self_coherent() ? ndrawn : 0;
	memcpy(r->drawn, drawn, sizeof(uint32_t) * r->ndrawn);
	r->nshown = nshown;
	memcpy(r->shown, shown, sizeof(uint32_t) * nshown);
	for (unsigned n = 0; n < count; n++) {
		struct rwm_work *w = works[n];
		const void *target = w->kind == RWM_WORK_DRAW && w->target_count ? (const void *)w->targets[0] : nullptr;

		/* air6: the buffer's passes, for the lines about it if the GPU hangs on it */
		if (w->kind != RWM_WORK_DRAW || target != r->last_target || r->npasses == 0) {
			if (r->npasses < 16) {
				pass &p = r->passes[r->npasses++];

				p = pass{};
				p.kind = w->kind;
				if (target != nullptr) {
					sweet_air_texture_shape(w->targets[0], &p.width, &p.height, &p.format);
				}
			}
			r->last_target = target;
		}

		pass *cur = r->npasses ? &r->passes[r->npasses - 1] : nullptr;

		if (cur != nullptr && w->kind == RWM_WORK_DRAW) {
			cur->draws++;
		}
		if (w->kind != RWM_WORK_DRAW || w->pipeline == nullptr || label == nullptr) {
			continue;
		}

		const char *l = label(w->pipeline);

		if (l == nullptr || *l == 0) {
			continue;
		}

		const int id = intern_locked(l);

		if (cur != nullptr && cur->nlabels < 6) {
			unsigned j;

			for (j = 0; j < cur->nlabels && cur->labels[j] != id; j++) {
			}
			if (j == cur->nlabels) {
				cur->labels[cur->nlabels++] = id;
			}
		}
		if (!quarantine_on()) {
			continue;
		}
		uint8_t &flags = (*q_flags)[id];

		if (flags & F_QUARANTINED) {
			unrasterize(w);
			g_unrasterized++;
			if (!(flags & F_SAID)) {
				flags |= F_SAID;
				rwm_print("air4: %s is quarantined: its draws are kept, not rasterized\n", l);
			}
			continue;
		}
		if (!guard_on()) {
			continue;               /* air11: new pipelines waited for only with the guard */
		}

		unsigned k;

		for (k = 0; k < r->nlabels && r->labels[k] != id; k++) {
		}
		if (k == r->nlabels && r->nlabels < 32) {
			r->labels[r->nlabels++] = id;
			if (!(flags & F_KNOWN) && r->nfresh < 32) {
				r->fresh[r->nfresh++] = id;
			}
		}
	}
	pthread_mutex_unlock(&q_lock);
	report_maybe();
}

/* after the buffer's work was sent off (their rwm_command_run): with pipelines never seen to finish, wait for it now */
extern "C" void
sweet_air_ran(struct rwm_command *cmd, bool sent)
{
	int fresh[32];
	unsigned nfresh = 0;

	pthread_mutex_lock(&q_lock);

	record *r = find_locked(cmd);

	if (r != nullptr) {
		r->ran_ns = now_ns();           /* air10 */
	}
	if (r != nullptr && r->nfresh != 0) {
		nfresh = r->nfresh;
		memcpy(fresh, r->fresh, sizeof(int) * nfresh);
		r->nfresh = 0;
	}
	pthread_mutex_unlock(&q_lock);
	if (nfresh == 0 || !sent || cmd->seq == 0 || rwm_air()->wait_seq == nullptr) {
		return;
	}

	const uint64_t from = now_ns();
	const int late = rwm_air()->wait_seq(cmd->seq, (int64_t)probe_ns);
	const uint64_t took = now_ns() - from;

	g_probes++;
	g_probe_ns += took;
	pthread_mutex_lock(&q_lock);
	for (unsigned i = 0; i < nfresh; i++) {
		uint8_t &flags = (*q_flags)[fresh[i]];
		const std::string &name = (*q_names)[fresh[i]];

		if (late == 0) {
			if (!(flags & F_KNOWN)) {
				flags |= F_KNOWN;
				append_line(known_learned, name);
			}
		} else if (!(flags & F_QUARANTINED)) {
			flags |= F_QUARANTINED;
			g_quarantined++;
			append_line(quarantine_learned, name);
		}
	}
	if (late != 0) {
		rwm_print("air4: GPU HANG? a command buffer with new pipelines was not done %.0f ms after it was sent; quarantined: "
			  "%s\n", took / 1e6, joined_locked(fresh, nfresh).c_str());
	}
	pthread_mutex_unlock(&q_lock);
}

/*
 * air10 (air_fetch7_1/8: 53-56 fps moving, yet 25% of frames a refresh late and 5% later still -- "fluid but it
 * stutters"): the frames, command buffers drawing into a surface the display shows, timed from -commit to done. One
 * more than 20 ms (and under 250 ms: not idle) after the previous is put down to the first of: the GPU (executed to
 * done, 14 ms or more, the queue's wait included), our encoding (-commit to executed, 8 ms or more), the commit came
 * late (CoreAnimation's own frame, 18 ms or more after the previous frame's commit), else the rest (the wait for
 * completion, the hand-over). Counted in "air10 10s" lines; up to 8 a 10 s with their times, on the kernel's clock (us) to set
 * beside its chain lines.
 */
static uint64_t f_prev_commit, f_prev_done;
/*
 * air39 (2026-12-19): where CoreAnimation waits between frames. Round 58: the late frames are commits 18-30 ms after the
 * one before, while its display thread idles in its run loop and -commit returns once our encoding is done -- yet the
 * next commit comes only after the frame before is done (round 51). A frame's command buffer is made when CoreAnimation
 * starts it (their rwm_command_begin: rwm_command.born, mach clock in ns like now_ns), so for each frame in motion:
 * made before the frame before was done (CoreAnimation runs a frame ahead: it waits for nothing of ours), made within
 * 4 ms after that done (it waits for it: the completion, or the surface), or later (it waits for something else, such as
 * the next vsync). Counted in the "air10 10s" lines; the late frames' lines say both times.
 */

/* with q_lock */
static void
frame_done_locked(const record &r, std::string &text)
{
	const uint64_t done = now_ns();
	const uint64_t gap = f_prev_done ? done - f_prev_done : 0, commit_gap = f_prev_commit ? r.committed_ns - f_prev_commit : 0;
	const uint64_t encode = r.ran_ns > r.committed_ns ? r.ran_ns - r.committed_ns : 0;
	const uint64_t gpu = r.ran_ns && done > r.ran_ns ? done - r.ran_ns : 0;

	g_frames++;
	/* air39: when this frame was made, against the frame before's done (frames in motion only) */
	const double made_ms = f_prev_done && r.born_ns ? ((double)(int64_t)(r.born_ns - f_prev_done)) / 1e6 : 0.0;
	const double recording_ms = r.born_ns && r.committed_ns > r.born_ns ? (r.committed_ns - r.born_ns) / 1e6 : 0.0;

	if (f_prev_done && r.born_ns && gap < 250000000ull) {
		if (made_ms < 0.0) {
			g_made_before++;
		} else if (made_ms < 4.0) {
			g_made_soon++;
		} else {
			g_made_later++;
		}
		if (r.road != 0) {      /* air52 */
			road &w = g_roads[r.road - 1];

			(made_ms < 0.0 ? w.before : made_ms < 4.0 ? w.soon : w.later)++;
		}
	}
	if (gap > 20000000ull && gap < 250000000ull) {
		const char *why;

		g_frames_late++;
		if (gpu >= 14000000ull) {
			g_late_gpu++;
			why = "the GPU";
		} else if (encode >= 8000000ull) {
			g_late_encode++;
			why = "our encoding";
		} else if (commit_gap >= 18000000ull) {
			g_late_commit++;
			why = "the commit came late";
		} else {
			g_late_other++;
			why = "the rest";
		}
		if (g_late_told++ < 8) {
			char line[420];
			unsigned draws = 0;

			for (unsigned i = 0; i < r.npasses; i++) {
				draws += r.passes[i].draws;
			}
			snprintf(line, sizeof(line),
				 "air10: a frame %.1f ms after the last, done at %llu us: commit %.1f ms after the last frame's, "
				 "encoding %.1f ms, GPU %.1f ms (queue included); %u passes, %u draws: %s; made %.1f ms after the last "
				 "frame's done, recording %.1f ms (air39)\n",
				 gap / 1e6, (unsigned long long)(done / 1000), commit_gap / 1e6, encode / 1e6, gpu / 1e6, r.npasses,
				 draws, why, made_ms, recording_ms);
			text += line;
		}
	}
	f_prev_commit = r.committed_ns;
	f_prev_done = done;
}

/*
 * ---- 11. air44 (2026-12-20): the window server's frame moved into AFBC (patch-air.py air44_mesa). The shots come from
 * the panel's shadow, which is what the kernel shows (round 73: taken from the buffer's display surfaces, which are not
 * in its invalidated list) (SweetMTLDriver's shots read the surface's memory, left at the frame before the move):
 * /var/tmp/sweetair-shot-<boot>-<pid>-<100+n>.txt, the same text as theirs, 5 s after the first move and then every
 * 20 s, 8 at most ----
 */
static void
air44_shot_write(uint32_t id, int n)
{
	IOSurfaceRef s = IOSurfaceLookup(id);

	if (s == nullptr) {
		return;
	}
	IOSurfaceLock(s, kIOSurfaceLockReadOnly, nullptr);

	const uint8_t *base = (const uint8_t *)IOSurfaceGetBaseAddress(s);
	const size_t row = IOSurfaceGetBytesPerRow(s), w = IOSurfaceGetWidth(s), h = IOSurfaceGetHeight(s);
	const size_t ow = w / 4, oh = h / 4;
	std::vector<uint8_t> px(ow * oh * 4);

	if (base != nullptr && row >= w * 4) {
		clean_range((uintptr_t)base, row * h);        /* what the GPU wrote, not lines the CPU kept */
		for (size_t y = 0; y < oh; y++) {
			for (size_t x = 0; x < ow; x++) {
				memcpy(&px[(y * ow + x) * 4], base + y * 4 * row + x * 16, 4);
			}
		}
	}
	IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, nullptr);
	CFRelease(s);

	uLongf zlen = compressBound((uLong)px.size());
	std::vector<uint8_t> z(zlen);

	if (compress2(z.data(), &zlen, px.data(), (uLong)px.size(), 6) != Z_OK) {
		return;
	}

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

	char uuid[64] = "", tag[16] = "0", path[160];
	size_t ulen = sizeof(uuid) - 1;

	if (sysctlbyname("kern.bootsessionuuid", uuid, &ulen, nullptr, 0) == 0 && uuid[0] != 0) {
		snprintf(tag, sizeof(tag), "%.8s", uuid);
	}
	snprintf(path, sizeof(path), "/var/tmp/sweetair-shot-%s-%d-%d.txt", tag, getpid(), n);

	FILE *f = fopen(path, "w");

	if (f == nullptr) {
		return;
	}
	fprintf(f, "sweetshot-air %d: %s pid %d, surface %u %zux%zu (row %zu), one pixel in 4 (%zux%zu kept); BGRA rows top down, "
		   "zlib, %lu bytes, base64:\n%s\n", n, getprogname(), getpid(), id, w, h, row, ow, oh, (unsigned long)zlen,
		text.c_str());
	fclose(f);
	chmod(path, 0666);
	g_air44_shots++;
}

static void
air44_shot(const uint32_t *drawn, unsigned ndrawn)
{
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	static uint64_t first_ns, last_ns;
	static uint32_t panel[2];
	static int shots;

	if (ndrawn == 0 || air44_moved() == 0) {
		return;
	}

	const uint64_t now = now_ns();
	uint32_t id = 0;
	int n = -1;

	pthread_mutex_lock(&lock);
	if (panel[0] == 0) {
		uint32_t v[8];
		size_t len = sizeof(v);

		if (sysctlbyname("sweetmali.fbshadow", v, &len, nullptr, 0) == 0 && len >= sizeof(v)) {
			panel[0] = v[0];
			panel[1] = v[1];
		}
	}
	if (first_ns == 0) {
		first_ns = now;
	}
	if (panel[0] != 0 && shots < 8 && now - first_ns >= 5000000000ull && (last_ns == 0 || now - last_ns >= 20000000000ull)) {
		for (unsigned i = 0; i < ndrawn && id == 0; i++) {
			IOSurfaceRef s = IOSurfaceLookup(drawn[i]);

			if (s != nullptr) {
				if (IOSurfaceGetWidth(s) == panel[0] && IOSurfaceGetHeight(s) == panel[1] &&
				    IOSurfaceGetPixelFormat(s) == 0x42475241u) {
					id = drawn[i];
				}
				CFRelease(s);
			}
		}
		if (id != 0) {
			last_ns = now;
			n = 100 + shots++;
		}
	}
	pthread_mutex_unlock(&lock);
	if (id != 0) {
		air44_shot_write(id, n);
	}
}

/*
 * ---- 12. air49 (2026-12-20): the status bar at full size, for the battery's double bolt (Luca 19/12; round 75's shots,
 * one pixel in 4, show a second white bolt right of the battery but too small to read). The top 100 rows of the window
 * server's own frame (a display surface of the buffer, BGRA, not the panel-sized shadow when presented scaled), every
 * pixel: /var/tmp/sweetair-shot-<boot>-<pid>-<200+n>.txt, the shots' text (tools/air/shot2png.py reads it), 10 s after
 * the first frame and then every 30 s, 6 at most ----
 */
static void
air49_crop_write(uint32_t id, int n)
{
	IOSurfaceRef s = IOSurfaceLookup(id);

	if (s == nullptr) {
		return;
	}
	IOSurfaceLock(s, kIOSurfaceLockReadOnly, nullptr);

	const uint8_t *base = (const uint8_t *)IOSurfaceGetBaseAddress(s);
	const size_t row = IOSurfaceGetBytesPerRow(s), w = IOSurfaceGetWidth(s), h = IOSurfaceGetHeight(s);
	const size_t ow = w, oh = h < 100 ? h : 100;
	std::vector<uint8_t> px(ow * oh * 4);

	if (base != nullptr && row >= w * 4) {
		clean_range((uintptr_t)base, row * oh);      /* what the GPU wrote, not lines the CPU kept */
		for (size_t y = 0; y < oh; y++) {
			memcpy(&px[y * ow * 4], base + y * row, ow * 4);
		}
	}
	IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, nullptr);
	CFRelease(s);

	uLongf zlen = compressBound((uLong)px.size());
	std::vector<uint8_t> z(zlen);

	if (compress2(z.data(), &zlen, px.data(), (uLong)px.size(), 6) != Z_OK) {
		return;
	}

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

	char uuid[64] = "", tag[16] = "0", path[160];
	size_t ulen = sizeof(uuid) - 1;

	if (sysctlbyname("kern.bootsessionuuid", uuid, &ulen, nullptr, 0) == 0 && uuid[0] != 0) {
		snprintf(tag, sizeof(tag), "%.8s", uuid);
	}
	snprintf(path, sizeof(path), "/var/tmp/sweetair-shot-%s-%d-%d.txt", tag, getpid(), n);

	FILE *f = fopen(path, "w");

	if (f == nullptr) {
		return;
	}
	fprintf(f, "sweetshot-air %d: %s pid %d, surface %u %zux%zu (row %zu), the top rows at full size (%zux%zu kept); BGRA rows "
		   "top down, zlib, %lu bytes, base64:\n%s\n", n, getprogname(), getpid(), id, w, h, row, ow, oh,
		   (unsigned long)zlen, text.c_str());
	fclose(f);
	chmod(path, 0666);
}

static void
air49_crop(const uint32_t *shown, unsigned nshown)
{
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	static uint64_t first_ns, last_ns;
	static uint32_t panel[2];
	static int looked, shots;

	if (nshown == 0) {
		return;
	}

	const uint64_t now = now_ns();
	uint32_t id = 0, fallback = 0;
	int n = -1;

	pthread_mutex_lock(&lock);
	if (!looked) {
		uint32_t v[8];
		size_t len = sizeof(v);

		looked = 1;
		if (sysctlbyname("sweetmali.fbshadow", v, &len, nullptr, 0) == 0 && len >= sizeof(v)) {
			panel[0] = v[0];
			panel[1] = v[1];
		}
	}
	if (first_ns == 0) {
		first_ns = now;
	}
	if (shots < 6 && now - first_ns >= 10000000000ull && (last_ns == 0 || now - last_ns >= 30000000000ull)) {
		for (unsigned i = 0; i < nshown && id == 0; i++) {
			IOSurfaceRef s = IOSurfaceLookup(shown[i]);

			if (s != nullptr) {
				const size_t w = IOSurfaceGetWidth(s), h = IOSurfaceGetHeight(s);

				if (w >= 600 && h >= 1200 && IOSurfaceGetPixelFormat(s) == 0x42475241u) {
					if (w == panel[0] && h == panel[1]) {
						fallback = shown[i];
					} else {
						id = shown[i];
					}
				}
				CFRelease(s);
			}
		}
		if (id == 0) {
			id = fallback;
		}
		if (id != 0) {
			last_ns = now;
			n = 200 + shots++;
		}
	}
	pthread_mutex_unlock(&lock);
	if (id != 0) {
		air49_crop_write(id, n);
	}
}

/* the GPU done with the buffer (their rwm_command_wait_completed, once): its own targets invalidated (mode 3) */
extern "C" void
sweet_air_completed(struct rwm_command *cmd)
{
	static unsigned told, hangs;
	std::string hang_text, late_text;
	uint32_t drawn[8], shown[4];
	unsigned ndrawn = 0, nshown = 0;

	pthread_mutex_lock(&q_lock);

	record *r = find_locked(cmd);

	if (r != nullptr && r->frame) {
		frame_done_locked(*r, late_text);       /* air10 */
	}
	if (r != nullptr) {
		const uint64_t took = now_ns() - r->committed_ns;

		ndrawn = r->ndrawn;
		memcpy(drawn, r->drawn, sizeof(uint32_t) * ndrawn);
		nshown = r->nshown;
		memcpy(shown, r->shown, sizeof(uint32_t) * nshown);
		if (took > probe_ns) {
			g_slow++;
			if (++told <= 12) {
				rwm_print("air4: a command buffer took %.0f ms from -commit to done (a GPU reset?): %s\n", took / 1e6,
					  joined_locked(r->labels, r->nlabels).c_str());
			}
			if (hangs < 3) {
				/* air6: its passes, and the shim's last chains (panfrost tags each batch: kernel's "chain 0x... did
				 * not end" is one of these jc lines) */
				char line[160];

				hang_text = "air6: a command buffer took " + std::to_string((unsigned long long)(took / 1000000)) +
					    " ms from -commit to done; its passes (kind 1 = draws; size, Metal pixel format, draws, "
					    "pipelines):\n";
				for (unsigned i = 0; i < r->npasses; i++) {
					const pass &p = r->passes[i];

					snprintf(line, sizeof(line), "  #%u kind %u %ux%u fmt %u, %u draws: ", i, p.kind, p.width,
						 p.height, p.format, p.draws);
					hang_text += line + joined_locked(p.labels, p.nlabels) + "\n";
				}
				hangs++;
			}
		}
		r->c = nullptr;
	}
	pthread_mutex_unlock(&q_lock);
	if (!late_text.empty()) {
		rwm_print("%s", late_text.c_str());
	}
	if (!hang_text.empty()) {
		write_hang(hang_text);
	}
	for (unsigned i = 0; i < ndrawn; i++) {
		IOSurfaceRef s = IOSurfaceLookup(drawn[i]);

		if (s != nullptr) {
			const uintptr_t base = (uintptr_t)IOSurfaceGetBaseAddress(s);
			const size_t size = IOSurfaceGetAllocSize(s);

			if (base != 0 && size != 0) {
				clean_range(base, size);
				g_invalidated++;
				g_invalidated_bytes += size;
			}
			CFRelease(s);
		}
	}
	air44_shot(shown, nshown);   /* air44: the display's surfaces are not in drawn (the kernel cleans them) */
	air49_crop(shown, nshown);   /* air49: the status bar at full size */
}

/* -getBytes: on a texture that lies over a surface (mode 3): the processor's lines of it invalidated first */
extern "C" void
sweet_air_before_cpu_read(const struct rwm_texture *texture)
{
	const uint32_t id = self_coherent() ? rwm_texture_in_place(texture) : 0;

	if (id == 0) {
		return;
	}

	IOSurfaceRef s = IOSurfaceLookup(id);

	if (s != nullptr) {
		const uintptr_t base = (uintptr_t)IOSurfaceGetBaseAddress(s);
		const size_t size = IOSurfaceGetAllocSize(s);

		if (base != 0 && size != 0) {
			clean_range(base, size);
		}
		CFRelease(s);
	}
}

/* air22: air.args "air_nirdump=SUB1,SUB2" -- whether `label` contains one of the words: its NIR is written out as a
 * quarantined one's is (8 a process), to read what QuartzCore's own pipelines compute (the shape pipelines Tcma...Lln,
 * Control Center's glyphs) */
static bool
nirdump_wants(const char *label)
{
	const char *at = strstr(rwm_boot_args(), "air_nirdump=");

	if (label == nullptr || at == nullptr) {
		return false;
	}
	at += 12;
	while (*at != '\0' && *at != ' ') {
		const char *end = at;

		while (*end != '\0' && *end != ' ' && *end != ',') {
			end++;
		}
		if (end > at) {
			std::string word(at, (size_t)(end - at));

			if (strstr(label, word.c_str()) != nullptr) {
				return true;
			}
		}
		at = *end == ',' ? end + 1 : end;
	}
	return false;
}

/* a render pipeline about to be built (their rwm_render_compile, under its compile lock): a quarantined one's NIR is
 * written out by the thread that builds it (sweet_air_compile_dump, in their compile_main); air22: so is one that
 * air_nirdump names */
extern "C" void
sweet_air_compile_label(const char *label)
{
	dump_path[0] = 0;
	const bool asked = nirdump_wants(label);

	if (label == nullptr || (!quarantine_on() && !asked)) {
		return;
	}

	std::string full = std::string("com.apple.coreanimation.") + label;
	bool quarantined = false, already = false;

	if (quarantine_on()) {         /* (air22: an air_nirdump with the quarantine off reads none of its tables) */
		pthread_mutex_lock(&q_lock);
		load_locked();
		for (const std::string &name : { std::string(label), full }) {
			const int id = intern_locked(name.c_str());     /* (a family pattern applies to a label met here first) */

			if ((*q_flags)[id] & F_QUARANTINED) {
				quarantined = true;
				already = ((*q_flags)[id] & F_DUMPED) != 0;
				(*q_flags)[id] |= F_DUMPED;
			}
		}
		pthread_mutex_unlock(&q_lock);
	}
	/* (one a window server: they sort early in sweet-boot's outbox) */
	if ((!(quarantined && !already) && !asked) || dumps >= (asked ? 8u : 4u) || dump_next() == nullptr) {
		return;     /* air11: the Isqr ones, 4; air22: 8 asked for by name */
	}
	/* (named by this boot, as SweetMTLDriver names its snapshots, which removes earlier boots' files) */
	char uuid[64] = "";
	size_t ulen = sizeof(uuid) - 1;

	if (sysctlbyname("kern.bootsessionuuid", uuid, &ulen, nullptr, 0) != 0 || uuid[0] == 0) {
		strlcpy(uuid, "0", sizeof(uuid));
	}
	snprintf(dump_path, sizeof(dump_path), "/var/tmp/sweetair-nir-%.8s-%d-%u.txt", uuid, getpid(), dumps++);

	FILE *f = fopen(dump_path, "w");

	if (f == nullptr) {
		dump_path[0] = 0;
		return;
	}
	fprintf(f, "air4: the NIR panfrost was given for %s (%s), the fragment stage first\n", label,
		asked ? "air_nirdump" : "quarantined");
	fclose(f);
	chmod(dump_path, 0666);
	rwm_print("air4: %s is built: its NIR goes to %s\n", label, dump_path);
}

extern "C" void
sweet_air_compile_dump(bool before)
{
	if (dump_path[0] == 0 || dump_next() == nullptr) {
		return;
	}
	if (before) {
		dump_next()(dump_path);
	} else {
		dump_next()(nullptr);
		dump_path[0] = 0;
	}
}
