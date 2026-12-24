/*
 * libdrm for PanVK on iOS (see xf86drm.h).
 *
 * GPU requests: Linux's panfrost requests (0x40-0x4f) and GEM_CLOSE are calls of SweetMali's IOKit user client,
 * the request's number being the selector, its structure going in and coming back. Mesa knows the device by a
 * descriptor of /dev/null; there is one GPU and one connection to it in a process.
 *
 * Synchronisation objects, two ways:
 * - In the kernel (patch 0135, the job queue): the connection asks SweetMali for queued mode (request 0x4f). Then a
 *   SUBMIT only queues its chain and returns, the chain's out_sync is signalled by the kernel when the chain ends,
 *   and the syncobj requests go to SweetMali, waits included (they sleep there, with the service free for the
 *   process's other threads). Linux's waits take an absolute CLOCK_MONOTONIC time; the kernel takes a time from now,
 *   at most 10 s a call, so the waits here convert and go round again until the time is up.
 * - Here, in this process, when the kernel has no queue (an older kernel, boot-arg sweetmaliasync=0) or refuses, or
 *   with /var/sweet/mali-sync-off present or SWEET_MALI_SYNC=0: exact as long as SweetMali runs every job chain to
 *   its end before SUBMIT returns. So a syncobj is either signalled or has no fence at all, a SUBMIT signals its
 *   out_sync when it returns, and an unsignalled one can only become signalled by another thread of this process
 *   (a SUBMIT or a CPU signal), which a waiter with WAIT_FOR_SUBMIT waits for.
 * Sync files (PanVK moves fences between syncobjs through them) are descriptors of /dev/null standing for what they
 * carried: a state here, a kernel syncobj of their own there.
 * Not supported: opaque syncobj descriptors, dma-bufs, timelines (DRM_CAP_SYNCOBJ_TIMELINE is 0: Mesa's
 * vk_sync_timeline emulates them on binary syncobjs, as it does for PanVK on Bifrost anyway).
 *
 * The IOKit calls are declared here: the iOS SDK has no IOKitLib.h.
 */
#include <dlfcn.h>
#include <errno.h>
#include <execinfo.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <sys/ioccom.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysctl.h>

#include "xf86drm.h"
#include "sweet_later.h"

/* fix26: what libsweet-gl says is being drawn, written down with each SUBMIT while it is not empty */
static char chain_tag[160];
__attribute__((visibility("default"))) void sweet_drm_chain_tag(const char *tag);
__attribute__((visibility("default"))) void
sweet_drm_chain_tag(const char *tag)
{
	if (tag == NULL) {
		chain_tag[0] = 0;
	} else {
		snprintf(chain_tag, sizeof(chain_tag), "%s", tag);
	}
}

/*
 * fix33: the tag on every SUBMIT, not only while a trace runs (glchain=1 in /var/sweet/glargs): the kernel's 0172
 * names a slow chain by its address and says how long it took; this says what it draws into, of what size, and how
 * many draws it carries. No flush is forced here -- the chains are the ones the frames make anyway, so the times stay
 * the frames' own. One truncate a boot, two stores a draw, one line a SUBMIT.
 */
static int chain_watch;
static unsigned long chain_draws, chain_draws_logged;

/*
 * air53: a line a SUBMIT, but written to the file 64 KB at a time. Until now every line was flushed: 24 write()s a frame on
 * the thread that builds it, 6 % of the frame's CPU time in round 80's samples. A hang's report asks for the lines still
 * here first (sweet_drm_chain_flush); a program that dies takes its last second of them along.
 * 2026-12-24 (air73): and by a thread of its own (sweet_later.h): the drawing thread stood in the volume's locks for it.
 */
#define CHAIN_BUFFER            (64u << 10)
static FILE *chain_file;
static pthread_mutex_t chain_lock = PTHREAD_MUTEX_INITIALIZER;

static FILE *
chain_open(const char *name, const char *mode)
{
	return later_stdio(name, mode, CHAIN_BUFFER);
}

__attribute__((visibility("default"))) void sweet_drm_chain_flush(void);
__attribute__((visibility("default"))) void
sweet_drm_chain_flush(void)
{
	pthread_mutex_lock(&chain_lock);
	if (chain_file != NULL) {
		fflush(chain_file);
	}
	pthread_mutex_unlock(&chain_lock);
	(void)later_wait(500);
}

/*
 * fix34: the jc lines on the kernel's clock (mach_absolute_time in us: 0174 writes its slow chains on it, and libsweet-gl's
 * tl lines use it too; fix33's time_us() is CLOCK_MONOTONIC, which runs on while the phone sleeps: 100338 s apart), and
 * in CHAIN_PARTS files of CHAIN_PART_BYTES each, because the fetch keeps the last 1 MB of a file and fix33's single
 * 6.4 MB log lost its first 5 MB -- the minutes the kernel's slow chains were in. When the last part is full the log
 * stops: the boot's beginning is kept whole.
 */
#define CHAIN_PARTS             8
#define CHAIN_PART_BYTES        (900u << 10)

static uint64_t
chain_us(void)
{
	static mach_timebase_info_data_t base;

	if (base.denom == 0) {
		mach_timebase_info(&base);
	}
	return mach_absolute_time() * base.numer / base.denom / 1000;
}

static void
chain_part_name(char *name, size_t size, unsigned part)
{
	if (part == 0) {
		snprintf(name, size, "/var/tmp/sweetdrm-chains.log");
	} else {
		snprintf(name, size, "/var/tmp/sweetdrm-chains-%u.log", part);
	}
}

/*
 * metal3 (2026-12-01): PanVK's passes (patch-panvk.py 3j), a line each, on the kernel's clock like the jc lines: the first
 * jobs of the pass's vertex/tiler and fragment chains (what the kernel's slow-chain lines, patch 0174, name), the
 * framebuffer, render area, tile size, vertex/tiler jobs, colour targets, the first one's format, load and store, and
 * whether the pass is a spill (the second or later batch of a split pass). In parts of 900 KB like the chain log (the
 * fetch keeps a file's last 1 MB); the log stops when the last part is full, so the boot's first minutes are kept.
 */
#define PASS_PARTS 8
static pthread_mutex_t pass_lock = PTHREAD_MUTEX_INITIALIZER;

/*
 * metal19 (fps, fetchult68): the pass lines (an fprintf a pass) and the batch sites (a frame walk and a lock a batch) cost
 * the window server's display thread about 1 % of its CPU, on every frame, for what only a pass study needs. Off unless
 * the abtest token "passlog" (SWEET_PASSLOG) or /var/sweet/passlog asks for them.
 */
static int
pass_log_on(void)
{
	static int on = -1;

	if (on < 0) {
		on = getenv("SWEET_PASSLOG") != NULL || access("/var/sweet/passlog", F_OK) == 0;
	}
	return on;
}
__attribute__((visibility("default"))) void sweet_drm_note_pass(uint64_t vtc, uint64_t frag, unsigned jobs, unsigned w,
    unsigned h, unsigned aw, unsigned ah, unsigned tile, unsigned rts, unsigned fmt0, int load0, int store0, int spill,
    unsigned layers);
__attribute__((visibility("default"))) void
sweet_drm_note_pass(uint64_t vtc, uint64_t frag, unsigned jobs, unsigned w, unsigned h, unsigned aw, unsigned ah,
    unsigned tile, unsigned rts, unsigned fmt0, int load0, int store0, int spill, unsigned layers)
{
	static FILE *log;
	static unsigned part;
	static int full, opened;
	static long written;    /* metal10: counted here, not ftell (an lseek each pass) */

	if (!pass_log_on()) {
		return;         /* metal19 */
	}
	pthread_mutex_lock(&pass_lock);
	if (!opened) {
		/* the window server only (other processes' passes would clobber its parts) */
		opened = 1;
		if (strncmp(getprogname(), "backboardd", 10) != 0) {
			full = 1;
		} else {
			for (unsigned i = 0; i < PASS_PARTS; i++) {
				char name[64];

				snprintf(name, sizeof(name), i ? "/var/tmp/sweetpanvk-passes-%u.log" : "/var/tmp/sweetpanvk-passes.log", i);
				unlink(name);
			}
			log = fopen("/var/tmp/sweetpanvk-passes.log", "w");
			if (log != NULL) {
				setvbuf(log, NULL, _IOFBF, 1 << 16);
			}
			written = 0;
			full = log == NULL;
		}
	}
	if (log != NULL && written >= (long)CHAIN_PART_BYTES) {
		fclose(log);
		log = NULL;
		if (++part < PASS_PARTS) {
			char name[64];

			snprintf(name, sizeof(name), "/var/tmp/sweetpanvk-passes-%u.log", part);
			log = fopen(name, "w");
			if (log != NULL) {
				setvbuf(log, NULL, _IOFBF, 1 << 16);
			}
			written = 0;
		}
		full = log == NULL;
	}
	if (!full && log != NULL) {
		/*
		 * metal10: no fflush a line. fetchult56's profile of backboardd's display thread: fflush/write/lseek of this log
		 * in ~1.5 % of its samples, every pass, on the thread that draws. Written in 64 KB blocks now (a crash loses the
		 * last block at most).
		 */
		int n = fprintf(log, "pass %llu us vtc %#llx frag %#llx jobs %u fb %ux%u area %ux%u tile %u rts %u fmt %u load %d store %d spill %d layers %u\n",
		    (unsigned long long)chain_us(), (unsigned long long)vtc, (unsigned long long)frag, jobs, w, h, aw, ah, tile,
		    rts, fmt0, load0, store0, spill, layers);
		if (n > 0) {
			written += n;
		}
	}
	pthread_mutex_unlock(&pass_lock);
}

/*
 * metal7 (2026-12-02): which layout PanVK gives each image (patch-panvk.py 3l, after panvk_image_get_mod): size, VkFormat,
 * tiling, usage, create flags and the DRM modifier (0x08 in the top byte = ARM: AFBC has type 0 in bits 52-55 and its
 * flags below, 16x16 u-interleaved is 0x0810000000000001; linear 0). Counted by shape, the window server only, rewritten every 64 new images to
 * /var/tmp/sweetpanvk-images.<process>[.ab<phase>].log: whether CoreAnimation's render targets are AFBC-compressed.
 */
#define IMAGE_SHAPES 512
static struct {
	unsigned w, h, fmt, tiling, usage, flags, n;
	uint64_t mod;
} image_shapes[IMAGE_SHAPES];
static unsigned image_nshapes, image_seen;
static pthread_mutex_t image_lock = PTHREAD_MUTEX_INITIALIZER;

__attribute__((visibility("default"))) void sweet_drm_note_image(unsigned w, unsigned h, unsigned fmt, unsigned tiling,
    unsigned usage, unsigned flags, uint64_t mod);
__attribute__((visibility("default"))) void
sweet_drm_note_image(unsigned w, unsigned h, unsigned fmt, unsigned tiling, unsigned usage, unsigned flags, uint64_t mod)
{
	if (strncmp(getprogname(), "backboardd", 10) != 0) {
		return;
	}
	pthread_mutex_lock(&image_lock);
	unsigned i;
	for (i = 0; i < image_nshapes; i++) {
		if (image_shapes[i].w == w && image_shapes[i].h == h && image_shapes[i].fmt == fmt &&
		    image_shapes[i].tiling == tiling && image_shapes[i].usage == usage && image_shapes[i].flags == flags &&
		    image_shapes[i].mod == mod) {
			break;
		}
	}
	if (i == image_nshapes && image_nshapes < IMAGE_SHAPES) {
		image_shapes[image_nshapes].w = w;
		image_shapes[image_nshapes].h = h;
		image_shapes[image_nshapes].fmt = fmt;
		image_shapes[image_nshapes].tiling = tiling;
		image_shapes[image_nshapes].usage = usage;
		image_shapes[image_nshapes].flags = flags;
		image_shapes[image_nshapes].mod = mod;
		image_shapes[image_nshapes].n = 0;
		image_nshapes++;
	}
	if (i < IMAGE_SHAPES) {
		image_shapes[i].n++;
	}
	if ((++image_seen & 63) == 1) {
		char name[160];
		const char *phase = getenv("SWEET_AB_PHASE");
		snprintf(name, sizeof(name), "/var/tmp/sweetpanvk-images.%s%s%s.log", getprogname(), phase ? ".ab" : "", phase ? phase : "");
		FILE *f = fopen(name, "w");
		if (f != NULL) {
			fprintf(f, "%u images, %u shapes (w h vkformat tiling usage flags modifier count)\n", image_seen, image_nshapes);
			for (unsigned k = 0; k < image_nshapes; k++) {
				fprintf(f, "%ux%u fmt %u tiling %u usage %#x flags %#x mod %#llx  x%u\n", image_shapes[k].w, image_shapes[k].h,
				    image_shapes[k].fmt, image_shapes[k].tiling, image_shapes[k].usage, image_shapes[k].flags,
				    (unsigned long long)image_shapes[k].mod, image_shapes[k].n);
			}
			fclose(f);
		}
	}
	pthread_mutex_unlock(&image_lock);
}

__attribute__((visibility("default"))) void sweet_drm_chain_watch(int on);
__attribute__((visibility("default"))) void
sweet_drm_chain_watch(int on)
{
	if (on && !chain_watch) {
		char name[64];

		truncate("/var/tmp/sweetdrm-chains.log", 0);
		for (unsigned part = 1; part < CHAIN_PARTS; part++) {
			chain_part_name(name, sizeof(name), part);
			unlink(name);
		}
	}
	chain_watch = on;
}
__attribute__((visibility("default"))) void sweet_drm_chain_draws(unsigned long draws);
__attribute__((visibility("default"))) void
sweet_drm_chain_draws(unsigned long draws)
{
	chain_draws = draws;
}

/* OpenGL ES self-coherency (below, at the host imports) */
static int gl_self_coherent;
static void hosts_flush(const uint32_t *handles, uint32_t count);
static void host_forget(uint32_t handle);

typedef mach_port_t io_object_t, io_service_t, io_connect_t;
extern const mach_port_t kIOMasterPortDefault;
extern void *IOServiceMatching(const char *name);
extern io_service_t IOServiceGetMatchingService(mach_port_t, void *matching);
extern kern_return_t IOServiceOpen(io_service_t, task_t, uint32_t type, io_connect_t *);
extern kern_return_t IOObjectRelease(io_object_t);
extern kern_return_t IOConnectCallStructMethod(io_connect_t, uint32_t selector, const void *in, size_t inSize,
    void *out, size_t *outSize);
extern kern_return_t IOConnectMapMemory64(io_connect_t, uint32_t type, task_t, mach_vm_address_t *address,
    mach_vm_size_t *size, uint32_t options);
extern kern_return_t IOConnectUnmapMemory64(io_connect_t, uint32_t type, task_t, mach_vm_address_t address);
extern int pthread_cond_timedwait_relative_np(pthread_cond_t *, pthread_mutex_t *, const struct timespec *);

#define SWEET_SERVICE           "SweetMali"
#define SWEET_ANYWHERE          1u
#define SWEET_RETURN_NO_MEMORY  0xe00002bdu
#define SWEET_RETURN_BAD_ARG    0xe00002c2u
#define SWEET_RETURN_TIMEOUT    0xe00002d6u
#define SWEET_RETURN_BUSY       0xe00002d5u
#define SWEET_RETURN_NOT_FOUND  0xe00002f0u
#define SWEET_RETURN_UNSUPPORTED 0xe00002c7u

#define PANFROST_SUBMIT_NR      0x40
#define PANFROST_WAIT_BO_NR     0x41
#define SWEET_MODE_NR           0x4f    /* ours (0135): queued SUBMITs and the kernel's syncobjs */
#define SYNCOBJ_CREATE_NR       0xbf
#define SYNCOBJ_DESTROY_NR      0xc0
#define SYNCOBJ_WAIT_NR         0xc3
#define SYNCOBJ_RESET_NR        0xc4
#define SYNCOBJ_SIGNAL_NR       0xc5
#define SYNCOBJ_TRANSFER_NR     0xcc

/* 1 once SweetMali took this process into queued mode: the syncobjs are the kernel's. */
static int kernel_sync;

/* SUBMITs made (job chains sent to the GPU): read by the Metal driver for its telemetry's per-commit chain counts. */
static atomic_ullong sweet_submits;
__attribute__((visibility("default"))) unsigned long long sweet_drm_submits(void);
__attribute__((visibility("default"))) unsigned long long
sweet_drm_submits(void)
{
	return atomic_load_explicit(&sweet_submits, memory_order_relaxed);
}

/* fix46: waits for the GPU asked of the kernel (WAIT_BO, syncobj waits) and their time, for libsweet-gl's glcause=1 */
static atomic_ullong sweet_waits_bo, sweet_waits_sync, sweet_waits_us;
__attribute__((visibility("default"))) void sweet_drm_waits(unsigned long long out[3]);
__attribute__((visibility("default"))) void
sweet_drm_waits(unsigned long long out[3])
{
	out[0] = atomic_load_explicit(&sweet_waits_bo, memory_order_relaxed);
	out[1] = atomic_load_explicit(&sweet_waits_sync, memory_order_relaxed);
	out[2] = atomic_load_explicit(&sweet_waits_us, memory_order_relaxed);
}

/*
 * PanVK's closed batches by call site (patch-panvk.py 3h): (caller, caller's caller) -> batches, with a fragment
 * job, with vertex/tiler jobs. sweet_drm_batch_sites writes up to `max` sites, busiest first, five words each:
 * the two return addresses as offsets in this image, then the three counts; it returns how many it wrote.
 */
#include <dlfcn.h>
#define BATCH_DEPTH 4
struct batch_site { uintptr_t a[BATCH_DEPTH]; unsigned long long n, frag, vtc; };
static struct batch_site batch_sites[64];
static pthread_mutex_t batch_lock = PTHREAD_MUTEX_INITIALIZER;
__attribute__((visibility("default"))) void sweet_drm_note_batch(void *a0, void *a1, int frag, int vtc);
__attribute__((visibility("default"))) __attribute__((noinline)) void
sweet_drm_note_batch(void *a0, void *a1, int frag, int vtc)
{
	if (!pass_log_on()) {
		return;         /* metal19 */
	}
	uintptr_t a[BATCH_DEPTH] = { (uintptr_t)a0, (uintptr_t)a1 };
	/* two more callers up the frame-pointer chain (Darwin arm64 keeps it): fp -> [saved fp, return address] */
	uintptr_t *fp = (uintptr_t *)__builtin_frame_address(0);
	for (int d = 0; d < 3 && fp != NULL && ((uintptr_t)fp & 7) == 0; d++)
		fp = (uintptr_t *)fp[0];            /* note_batch's -> close_batch's -> its caller's -> ... */
	for (int k = 2; k < BATCH_DEPTH && fp != NULL && ((uintptr_t)fp & 7) == 0; k++) {
		a[k] = fp[1];
		fp = (uintptr_t *)fp[0];
	}
	pthread_mutex_lock(&batch_lock);
	for (int i = 0; i < 64; i++) {
		struct batch_site *b = &batch_sites[i];
		if (b->n == 0 || memcmp(b->a, a, sizeof(a)) == 0) {
			memcpy(b->a, a, sizeof(a));
			b->n++;
			b->frag += frag != 0;
			b->vtc += vtc != 0;
			break;
		}
	}
	pthread_mutex_unlock(&batch_lock);
}
/* Up to `max` sites, busiest first, seven words each: four return addresses as offsets in this image, then counts. */
__attribute__((visibility("default"))) int sweet_drm_batch_sites(unsigned long long *out, int max);
__attribute__((visibility("default"))) int
sweet_drm_batch_sites(unsigned long long *out, int max)
{
	struct batch_site copy[64];
	Dl_info info;
	uintptr_t base = 0;
	int n = 0;

	if (dladdr((const void *)sweet_drm_batch_sites, &info) != 0)
		base = (uintptr_t)info.dli_fbase;
	pthread_mutex_lock(&batch_lock);
	memcpy(copy, batch_sites, sizeof(copy));
	pthread_mutex_unlock(&batch_lock);
	for (; n < max; n++) {
		int best = -1;
		for (int i = 0; i < 64; i++)
			if (copy[i].n != 0 && (best < 0 || copy[i].n > copy[best].n))
				best = i;
		if (best < 0)
			break;
		for (int k = 0; k < BATCH_DEPTH; k++)
			out[7 * n + k] = copy[best].a[k] >= base ? copy[best].a[k] - base : 0;
		out[7 * n + 4] = copy[best].n;
		out[7 * n + 5] = copy[best].frag;
		out[7 * n + 6] = copy[best].vtc;
		copy[best].n = 0;
	}
	return n;
}

/* A short trace of what Mesa asks of the GPU: lines on stderr and in /var/tmp/sweetdrm.log. */
static atomic_int trace_lines;
static void
trace(const char *fmt, ...)
{
	char line[200];
	va_list ap;
	int n;

	if (atomic_fetch_add(&trace_lines, 1) >= 600) {
		return;
	}
	va_start(ap, fmt);
	n = vsnprintf(line, sizeof(line) - 1, fmt, ap);
	va_end(ap);
	if (n <= 0) {
		return;
	}
	if (n > (int)sizeof(line) - 2) {
		n = (int)sizeof(line) - 2;
	}
	line[n++] = '\n';
	(void)write(2, line, (size_t)n);
	static _Atomic(struct later_file *) log;        /* air73: 600 times an open, a write and a close as a program started */
	struct later_file *f = atomic_load(&log);

	if (f == NULL) {
		struct later_file *mine = later_open("/var/tmp/sweetdrm.log", O_WRONLY | O_CREAT | O_APPEND, 0644, NULL);

		if (atomic_compare_exchange_strong(&log, &f, mine)) {
			f = mine;
		} else {
			free(mine);
		}
	}
	later_write(f, line, (size_t)n);
}

static int
fail(int error)
{
	errno = error;
	return -1;
}

/* ---- the connection ---- */

static io_connect_t connection;
static pthread_mutex_t open_lock = PTHREAD_MUTEX_INITIALIZER;
static int call(unsigned number, void *data, size_t size);

/* Right after the connection opens, before any SUBMIT: queued mode, unless switched off. */
static void
choose_sync(void)
{
	struct { uint32_t mode, result; } m = { 1, 0 };
	const char *env = getenv("SWEET_MALI_SYNC");
	struct stat st;
	int error;

	if (env != NULL && strcmp(env, "0") == 0) {
		trace("sweetdrm: syncobjs in this process (SWEET_MALI_SYNC=0)");
		return;
	}
	if (stat("/var/sweet/mali-sync-off", &st) == 0) {
		trace("sweetdrm: syncobjs in this process (/var/sweet/mali-sync-off)");
		return;
	}
	/*
	 * Mode bit 2 (kernel patch 0151): this process cleans and invalidates the host pages it imported itself, so the
	 * kernel stops cleaning every imported page around every SUBMIT and wait. Only the Metal driver does that
	 * (it sets SWEET_MALI_SELF_COHERENT=1, its frontend flushes each command's host ranges by address); a kernel
	 * without 0151 refuses mode 3, and the request is repeated with mode 1.
	 */
	const char *self = getenv("SWEET_MALI_SELF_COHERENT");
	const char *gl = getenv("SWEET_GL_SELF_COHERENT");
	if ((self != NULL && strcmp(self, "1") == 0) || (gl != NULL && strcmp(gl, "1") == 0)) {
		m.mode = 3;
		error = call(SWEET_MODE_NR, &m, sizeof(m));
		if (error != 0 || (m.result & 1) == 0) {
			trace("sweetdrm: mode 3 refused (err %d, result %u): asking for mode 1", error, m.result);
			m.mode = 1;
			m.result = 0;
			error = call(SWEET_MODE_NR, &m, sizeof(m));
		}
	} else {
		error = call(SWEET_MODE_NR, &m, sizeof(m));
	}
	kernel_sync = error == 0 && (m.result & 1) != 0;
	gl_self_coherent = (m.result & 2) != 0 && gl != NULL && strcmp(gl, "1") == 0;
	if (gl_self_coherent) {
		trace("sweetdrm: OpenGL ES: this process cleans its host imports before each SUBMIT");
	}
	trace("sweetdrm: %s%s (mode request %u -> err %d, result %u)", kernel_sync ? "queued SUBMITs, the kernel's syncobjs" :
	    "every chain run to its end in SUBMIT, syncobjs in this process",
	    (m.result & 2) != 0 ? ", imported pages kept coherent by this process" : "", m.mode, error, m.result);
}

static int
connect_service(void)
{
	pthread_mutex_lock(&open_lock);
	if (connection == 0) {
		io_service_t service = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching(SWEET_SERVICE));
		if (service != 0) {
			kern_return_t kr = IOServiceOpen(service, mach_task_self(), 0, &connection);
			if (kr != 0) {
				connection = 0;
			}
			trace("sweetdrm: open %s -> %#x", SWEET_SERVICE, kr);
			IOObjectRelease(service);
			if (connection != 0) {
				choose_sync();
			}
		} else {
			trace("sweetdrm: no %s service", SWEET_SERVICE);
		}
	}
	pthread_mutex_unlock(&open_lock);
	return connection != 0 ? 0 : -1;
}

int
drmOpenWithType(const char *name, const char *busid, int type)
{
	(void)busid;
	(void)type;
	if ((name != NULL && strcmp(name, "panfrost") != 0) || connect_service() != 0) {
		return -1;
	}
	return open("/dev/null", O_RDWR | O_CLOEXEC);
}

/*
 * fix30: where the kernel calls' time goes, every 10 s into /var/tmp/sweetdrm-time.log: per request, the time spent
 * in it on CoreAnimation's render thread and on the others, and for the waits of a millisecond or more on the
 * render thread who waited (Mesa's stack, image+offset, symbolised on the PC). fix29 left the GPU 40 % busy while
 * the frames took 15 to 75 ms: the render thread waits for it somewhere.
 */
#define TIME_STACKS 48
#define TIME_DEPTH  9
struct time_stat { uint64_t us, n, max; };
static struct time_stat time_calls[2][256];
static struct { void *pc[TIME_DEPTH]; uint64_t n, us, max; } time_stacks[TIME_STACKS];
static pthread_mutex_t time_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t time_last_us;
/* air28: GEM_CLOSEs made on the closer's thread (below, before drmIoctl) or on the caller's, the closer's time in the kernel */
static atomic_ulong close_later_n, close_now_n, close_waiting_max;
static atomic_ullong close_us, close_us_max;
static __thread int time_render;             /* 0 not looked at, 1 the render thread, 2 another */
static int call_raw(unsigned number, void *data, size_t size);

static uint64_t now_ns(void);

static uint64_t
time_us(void)
{
	return now_ns() / 1000;
}

static int
time_is_render(void)
{
	char name[64] = { 0 };

	/* libsweet-gl names the thread again when it changes (fix16): looked at again every 4096 calls */
	static __thread unsigned looks;
	if (time_render == 0 || (++looks & 4095) == 0) {
		pthread_getname_np(pthread_self(), name, sizeof(name));
		time_render = strcmp(name, "com.apple.coreanimation.display.primary") == 0 ? 1 : 2;
	}
	return time_render == 1;
}

static void
time_stack_note(uint64_t us)
{
	void *pc[TIME_DEPTH + 3];
	int n = backtrace(pc, TIME_DEPTH + 3), free_at = -1;

	/* the first three are this function, call() and the wait in this file */
	if (n <= 3) {
		return;
	}
	for (int i = 0; i < TIME_STACKS; i++) {
		if (time_stacks[i].n == 0) {
			if (free_at < 0) {
				free_at = i;
			}
			continue;
		}
		int same = 1;
		for (int k = 0; k < TIME_DEPTH && same; k++) {
			same = time_stacks[i].pc[k] == (k + 3 < n ? pc[k + 3] : NULL);
		}
		if (same) {
			time_stacks[i].n++;
			time_stacks[i].us += us;
			if (us > time_stacks[i].max) {
				time_stacks[i].max = us;
			}
			return;
		}
	}
	if (free_at >= 0) {
		for (int k = 0; k < TIME_DEPTH; k++) {
			time_stacks[free_at].pc[k] = k + 3 < n ? pc[k + 3] : NULL;
		}
		time_stacks[free_at].n = 1;
		time_stacks[free_at].us = us;
		time_stacks[free_at].max = us;
	}
}

/*
 * fix44: WAIT_BO answered here when the answer is known. fix43's shim log: on the widgets page the display thread made
 * ~1350 WAIT_BOs a second at ~31 us each (an IOKit call is a whole Mach message here; Linux's ioctl is ~1 us), most of
 * them Mesa asking "is this buffer still the GPU's?" about a buffer it made. The GPU only touches a buffer through the
 * SUBMITs that list it (Mesa lists every buffer of a batch, as Linux needs). So for a buffer this process made
 * (CREATE_BO), with no SUBMIT listing it since the kernel last said it was idle (or none ever), "idle" is certain and
 * no kernel call is made. Imported buffers (surfaces, which the kernel itself may read) always ask the kernel. The
 * kernel's "idle" is kept only when no SUBMIT was on its way in, before or after the call (another thread's SUBMIT
 * could list the buffer before reaching the kernel). bo_idle=0 in the environment: off.
 */
#define BO_TABLE 65536
static _Atomic uint32_t bo_submit_seq, bo_submits_in_flight;
static _Atomic uint32_t bo_last_submit[BO_TABLE], bo_idle_upto[BO_TABLE];
static _Atomic uint8_t bo_own[BO_TABLE];
static _Atomic unsigned long bo_answered, bo_asked;
static int bo_cache_on = -1;

static bool
bo_cache(void)
{
	if (bo_cache_on < 0) {
		const char *off = getenv("bo_idle");

		bo_cache_on = !(off != NULL && strcmp(off, "0") == 0);
	}
	return bo_cache_on;
}

/*
 * air53 (2026-12-23, kernel 0212): "is this buffer still the GPU's?" answered here. fix44 answers it for buffers that were
 * never sent to the GPU; Mesa 25's cache does not ask about those, so on air fix44 answered none: 26 WAIT_BOs a frame, 16
 * us each (round 80). The kernel's own answer is a comparison -- the newest chain on each slot that named the buffer
 * against the newest that ended there, a slot runs its chains in order -- and 0212 puts both numbers into the replies:
 * every SUBMIT's, and a WAIT_BO's that found its buffer idle. SUBMITs go to the kernel one at a time, so that a buffer's
 * newest chain here is the kernel's. Only buffers made here and named by their SUBMITs; anything not known (an older
 * kernel, a failed SUBMIT, an imported buffer) is asked as before. bo_idle=0 in the environment turns this off too.
 */
#define TELL_SUBMIT     (1u << 31)              /* in SUBMIT's requirements: 0212's SWEET_TELL_SUBMIT */
#define TELL_WAIT       0x54454c4cu             /* in WAIT_BO's pad */
#define TOLD            0x544f4c44u             /* the kernel's answer, in the same places */
#define CHAIN_SEQ       ((1ull << 62) - 1)      /* of a fence: the chain's number on its slot */
#define CHAIN_UNKNOWN   UINT32_MAX
static pthread_mutex_t submit_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic uint32_t bo_chain[2][BO_TABLE];  /* by slot, the newest chain that names it; 0 none */
static _Atomic uint32_t chains_over[2];         /* by slot, the newest chain known to have ended */
static _Atomic bool bo_unnamed;                 /* a SUBMIT listed nothing: any chain may use any buffer */
static _Atomic unsigned long bo_told;           /* answered from the kernel's numbers */

static void
chain_over(unsigned slot, uint64_t seq)
{
	uint32_t known = atomic_load(&chains_over[slot]);

	while (seq < CHAIN_UNKNOWN && seq > known &&
	    !atomic_compare_exchange_weak(&chains_over[slot], &known, (uint32_t)seq)) {
	}
}

static bool
bo_over(uint32_t handle)
{
	return handle < BO_TABLE && atomic_load(&bo_own[handle]) && !atomic_load(&bo_unnamed) &&
	    atomic_load(&bo_chain[0][handle]) <= atomic_load(&chains_over[0]) &&
	    atomic_load(&bo_chain[1][handle]) <= atomic_load(&chains_over[1]);
}

static int call_raw(unsigned number, void *data, size_t size);

/* PANFROST_SUBMIT to the kernel; nothing of the reply goes back to Mesa (Linux writes nothing back either) */
static int
submit_told(const void *data, size_t size)
{
	struct {
		uint64_t jc, in_syncs;
		uint32_t in_sync_count, out_sync;
		uint64_t bo_handles;
		uint32_t bo_handle_count, requirements;
		uint32_t jm_ctx_handle, pad;
	} k = { 0 };
	int error;

	if (size < 40 || size > sizeof(k)) {
		return EINVAL;                          /* not the struct this file knows */
	}
	memcpy(&k, data, size);

	const uint32_t *list = (const uint32_t *)(uintptr_t)k.bo_handles, count = list != NULL ? k.bo_handle_count : 0;
	const unsigned slot = (k.requirements & 1) != 0 ? 0 : 1;        /* PANFROST_JD_REQ_FS: the fragment slot */

	if (count == 0) {
		atomic_store(&bo_unnamed, true);
	}
	k.requirements |= TELL_SUBMIT;
	pthread_mutex_lock(&submit_lock);
	for (uint32_t i = 0; i < count; i++) {
		if (list[i] < BO_TABLE) {
			atomic_store(&bo_chain[slot][list[i]], CHAIN_UNKNOWN);
		}
	}
	error = call_raw(PANFROST_SUBMIT_NR, &k, size);
	if (error == 0 && k.requirements == TOLD && (k.jc & CHAIN_SEQ) < CHAIN_UNKNOWN) {
		for (uint32_t i = 0; i < count; i++) {
			if (list[i] < BO_TABLE) {
				atomic_store(&bo_chain[slot][list[i]], (uint32_t)(k.jc & CHAIN_SEQ));
			}
		}
		chain_over(0, k.in_syncs);
		chain_over(1, k.bo_handles);
	}
	pthread_mutex_unlock(&submit_lock);
	return error;
}

static void
bo_made(uint32_t handle, bool own)
{
	if (handle < BO_TABLE) {
		atomic_store(&bo_chain[0][handle], 0);
		atomic_store(&bo_chain[1][handle], 0);
		atomic_store(&bo_last_submit[handle], 0);
		atomic_store(&bo_idle_upto[handle], 0);
		atomic_store(&bo_own[handle], own);
	}
}

static void
bo_submit_begin(const void *arg)
{
	/* struct drm_panfrost_submit: u64 bo_handles at 24, u32 bo_handle_count at 32 */
	uint64_t list;
	uint32_t count, seq;

	memcpy(&list, (const uint8_t *)arg + 24, sizeof(list));
	memcpy(&count, (const uint8_t *)arg + 32, sizeof(count));
	atomic_fetch_add(&bo_submits_in_flight, 1);
	seq = atomic_fetch_add(&bo_submit_seq, 1) + 1;
	for (uint32_t i = 0; i < count && list != 0; i++) {
		uint32_t handle = ((const uint32_t *)(uintptr_t)list)[i];

		if (handle < BO_TABLE) {
			atomic_store(&bo_last_submit[handle], seq);
		}
	}
}

static bool
bo_known_idle(uint32_t handle)
{
	return handle < BO_TABLE && atomic_load(&bo_own[handle]) &&
	    atomic_load(&bo_last_submit[handle]) <= atomic_load(&bo_idle_upto[handle]);
}

static void
time_report(uint64_t now)
{
	static FILE *f;         /* kept open (air73); the caller has time_lock */

	if (f == NULL) {
		f = later_stdio("/var/tmp/sweetdrm-time.log", "a", 32u << 10);
	}
	if (f == NULL) {
		return;
	}
	fprintf(f, "=== kernel calls in %llu ms (pid %d)\n", (unsigned long long)(now - time_last_us) / 1000, getpid());
	fprintf(f, "fix44: WAIT_BO answered here %lu, asked of the kernel %lu (since the start); air53: %lu more from the "
	    "chains the kernel says are over\n", atomic_load(&bo_answered), atomic_load(&bo_asked), atomic_load(&bo_told));
	if (atomic_load(&close_later_n) != 0 || atomic_load(&close_now_n) != 0) {
		fprintf(f, "air28: GEM_CLOSE on the closer's thread %lu (kernel %llu us, longest %llu us, at most %lu queued), "
		    "on the caller's %lu (since the start)\n", atomic_load(&close_later_n), atomic_load(&close_us),
		    atomic_load(&close_us_max), atomic_load(&close_waiting_max), atomic_load(&close_now_n));
	}
	for (int r = 0; r < 2; r++) {
		for (int i = 0; i < 256; i++) {
			struct time_stat *t = &time_calls[r][i];
			if (t->n != 0) {
				fprintf(f, "%s %#x: %llu calls, %llu us, longest %llu us\n", r == 0 ? "render" : "others", i,
				    (unsigned long long)t->n, (unsigned long long)t->us, (unsigned long long)t->max);
			}
		}
	}
	for (int done = 0; done < 10; done++) {
		int best = -1;
		for (int i = 0; i < TIME_STACKS; i++) {
			if (time_stacks[i].n != 0 && (best < 0 || time_stacks[i].us > time_stacks[best].us)) {
				best = i;
			}
		}
		if (best < 0) {
			break;
		}
		fprintf(f, "wait stack: %llu waits, %llu us, longest %llu us:", (unsigned long long)time_stacks[best].n,
		    (unsigned long long)time_stacks[best].us, (unsigned long long)time_stacks[best].max);
		for (int k = 0; k < TIME_DEPTH && time_stacks[best].pc[k] != NULL; k++) {
			Dl_info info;
			const char *image = "?";
			uintptr_t offset = (uintptr_t)time_stacks[best].pc[k];
			if (dladdr(time_stacks[best].pc[k], &info) != 0 && info.dli_fname != NULL) {
				image = strrchr(info.dli_fname, '/') != NULL ? strrchr(info.dli_fname, '/') + 1 : info.dli_fname;
				offset -= (uintptr_t)info.dli_fbase;
			}
			fprintf(f, " %s+%#lx", image, (unsigned long)offset);
		}
		fprintf(f, "\n");
		time_stacks[best].n = 0;
	}
	memset(time_calls, 0, sizeof(time_calls));
	memset(time_stacks, 0, sizeof(time_stacks));
	(void)fflush(f);
}

static int
call(unsigned number, void *data, size_t size)
{
	uint64_t began = time_us();
	int error;

	/* fix44: every kernel call passes here; the buffer table follows SUBMITs, buffers made and closed */
	if (number == PANFROST_SUBMIT_NR && bo_cache()) {
		bo_submit_begin(data);          /* the buffers it lists are the GPU's from now */
	}
	if (number == 0x09 && bo_cache() && size >= 4) {
		bo_made(*(const uint32_t *)data, false);
	}
	error = number == PANFROST_SUBMIT_NR && bo_cache() ? submit_told(data, size) : call_raw(number, data, size);
	if (number == PANFROST_SUBMIT_NR && bo_cache()) {
		atomic_fetch_sub(&bo_submits_in_flight, 1);
	}
	if (number == 0x42 && error == 0 && bo_cache() && size >= 12) {
		bo_made(((const uint32_t *)data)[2], true);     /* made here, never submitted: idle */
	}
	uint64_t now = time_us(), us = now - began;
	int render = time_is_render();

	if (number == PANFROST_WAIT_BO_NR || number == SYNCOBJ_WAIT_NR) {
		atomic_fetch_add_explicit(number == PANFROST_WAIT_BO_NR ? &sweet_waits_bo : &sweet_waits_sync, 1,
		    memory_order_relaxed);
		atomic_fetch_add_explicit(&sweet_waits_us, us, memory_order_relaxed);
	}

	pthread_mutex_lock(&time_lock);
	struct time_stat *t = &time_calls[render ? 0 : 1][number & 0xff];
	t->n++;
	t->us += us;
	if (us > t->max) {
		t->max = us;
	}
	if (render && us >= 1000 && (number == SYNCOBJ_WAIT_NR || number == PANFROST_WAIT_BO_NR ||
	    number == PANFROST_SUBMIT_NR || number == 0x09)) {          /* air28: GEM_CLOSE too */
		time_stack_note(us);
	}
	if (time_last_us == 0) {
		time_last_us = now;
	} else if (now - time_last_us >= 10000000) {
		time_report(now);
		time_last_us = now;
	}
	pthread_mutex_unlock(&time_lock);
	return error;
}

static int
call_raw(unsigned number, void *data, size_t size)
{
	size_t returned = size;
	kern_return_t result;

	if (connection == 0 && connect_service() != 0) {
		return ENODEV;
	}
	result = IOConnectCallStructMethod(connection, number, data, size, data, &returned);
	switch (result) {
	case 0:
		return 0;
	case SWEET_RETURN_NO_MEMORY:
		return ENOMEM;
	case SWEET_RETURN_BAD_ARG:
		return EINVAL;
	case SWEET_RETURN_TIMEOUT:
		return ETIMEDOUT;
	case SWEET_RETURN_BUSY:
		return EBUSY;
	case SWEET_RETURN_NOT_FOUND:
		return ENOENT;
	case SWEET_RETURN_UNSUPPORTED:
		return ENOSYS;
	default:
		return EIO;
	}
}

/* connect_service() once, for the syncobj calls, which may come before any request: then kernel_sync is known. */
static void
connected(void)
{
	if (connection == 0) {
		(void)connect_service();
	}
}

/* ---- synchronisation objects ---- */

#define SYNCOBJ_MAX 4096
static unsigned char sync_used[SYNCOBJ_MAX + 1], sync_signalled[SYNCOBJ_MAX + 1];
static pthread_mutex_t sync_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sync_changed = PTHREAD_COND_INITIALIZER;

#define SYNC_FILES 256
static struct { int fd; unsigned char signalled; uint32_t kernel; } sync_files[SYNC_FILES];

/* ---- the kernel's syncobjs (queued mode) ---- */

struct k_wait {                         /* SweetMali's SYNCOBJ_WAIT: Linux's, with a time to wait from now */
	uint64_t handles;
	int64_t timeout_nsec;
	uint32_t count_handles, flags, first_signaled, pad;
	uint64_t deadline_nsec;
};

static int
k_create(uint32_t flags, uint32_t *handle)
{
	struct { uint32_t handle, flags; } c = { 0, flags };
	int error = call(SYNCOBJ_CREATE_NR, &c, sizeof(c));

	if (error != 0) {
		trace("sweetdrm: kernel SYNCOBJ_CREATE -> err %d", error);
		return fail(error);
	}
	*handle = c.handle;
	return 0;
}

static int
k_destroy(uint32_t handle)
{
	struct { uint32_t handle, pad; } d = { handle, 0 };
	int error = call(SYNCOBJ_DESTROY_NR, &d, sizeof(d));
	return error == 0 ? 0 : fail(error);
}

static int
k_set(const uint32_t *handles, uint32_t count, int signal)
{
	struct { uint64_t handles; uint32_t count, pad; } a = { (uint64_t)(uintptr_t)handles, count, 0 };
	int error = call(signal ? SYNCOBJ_SIGNAL_NR : SYNCOBJ_RESET_NR, &a, sizeof(a));
	return error == 0 ? 0 : fail(error);
}

static int
k_transfer(uint32_t dst, uint32_t src)
{
	struct { uint32_t src, dst; uint64_t src_point, dst_point; uint32_t flags, pad; } t = { src, dst, 0, 0, 0, 0 };
	int error = call(SYNCOBJ_TRANSFER_NR, &t, sizeof(t));
	return error == 0 ? 0 : fail(error);
}

static uint64_t now_ns(void);

/* A Linux deadline (absolute CLOCK_MONOTONIC ns; INT64_MAX: none) as a time from now, for SweetMali. */
static int64_t
time_left(int64_t deadline)
{
	uint64_t t = now_ns();

	if (deadline == INT64_MAX) {
		return INT64_MAX;
	}
	return deadline > 0 && (uint64_t)deadline > t ? (int64_t)((uint64_t)deadline - t) : 0;
}

/* libdrm's convention: 0, or -errno (ETIME when the time ran out). */
static int
k_wait(const uint32_t *handles, unsigned count, int64_t timeout_nsec, unsigned flags, uint32_t *first)
{
	for (;;) {
		struct k_wait w = { (uint64_t)(uintptr_t)handles, time_left(timeout_nsec), count, flags, 0, 0, 0 };
		int error = call(SYNCOBJ_WAIT_NR, &w, sizeof(w));

		if (error == 0) {
			if (first != NULL) {
				*first = w.first_signaled;
			}
			return 0;
		}
		if (error == ETIMEDOUT) {
			/* SweetMali waits at most 10 s a call: again, until the caller's time is up */
			if (timeout_nsec != INT64_MAX && now_ns() >= (uint64_t)(timeout_nsec > 0 ? timeout_nsec : 0)) {
				errno = ETIME;
				return -ETIME;
			}
			continue;
		}
		errno = error;
		return -error;
	}
}

static int
valid(uint32_t h)
{
	return h != 0 && h <= SYNCOBJ_MAX && sync_used[h];
}

int
drmSyncobjCreate(int fd, uint32_t flags, uint32_t *handle)
{
	(void)fd;
	connected();
	if (kernel_sync) {
		return k_create(flags, handle);
	}
	pthread_mutex_lock(&sync_lock);
	for (uint32_t h = 1; h <= SYNCOBJ_MAX; h++) {
		if (!sync_used[h]) {
			sync_used[h] = 1;
			sync_signalled[h] = (flags & DRM_SYNCOBJ_CREATE_SIGNALED) != 0;
			pthread_mutex_unlock(&sync_lock);
			*handle = h;
			return 0;
		}
	}
	pthread_mutex_unlock(&sync_lock);
	trace("sweetdrm: out of syncobjs");
	return fail(ENOMEM);
}

int
drmSyncobjDestroy(int fd, uint32_t handle)
{
	int ok;

	(void)fd;
	if (kernel_sync) {
		return k_destroy(handle);
	}
	pthread_mutex_lock(&sync_lock);
	ok = valid(handle);
	if (ok) {
		sync_used[handle] = 0;
		sync_signalled[handle] = 0;
	}
	pthread_mutex_unlock(&sync_lock);
	return ok ? 0 : fail(EINVAL);
}

static int
set_state(const uint32_t *handles, uint32_t count, unsigned char state)
{
	if (kernel_sync) {
		return count == 0 ? 0 : k_set(handles, count, state);
	}
	pthread_mutex_lock(&sync_lock);
	for (uint32_t i = 0; i < count; i++) {
		if (!valid(handles[i])) {
			pthread_mutex_unlock(&sync_lock);
			return fail(EINVAL);
		}
	}
	for (uint32_t i = 0; i < count; i++) {
		sync_signalled[handles[i]] = state;
	}
	if (state) {
		pthread_cond_broadcast(&sync_changed);
	}
	pthread_mutex_unlock(&sync_lock);
	return 0;
}

int
drmSyncobjReset(int fd, const uint32_t *handles, uint32_t count)
{
	(void)fd;
	return set_state(handles, count, 0);
}

int
drmSyncobjSignal(int fd, const uint32_t *handles, uint32_t count)
{
	(void)fd;
	return set_state(handles, count, 1);
}

int
drmSyncobjTimelineSignal(int fd, const uint32_t *handles, uint64_t *points, uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		if (points != NULL && points[i] != 0) {
			return fail(EINVAL);
		}
	}
	return drmSyncobjSignal(fd, handles, count);
}

static uint64_t
now_ns(void)
{
	return clock_gettime_nsec_np(CLOCK_MONOTONIC);
}

/* libdrm's convention for the waits: 0, or -errno (ETIME when the time ran out). */
static int
wait_syncobjs(const uint32_t *handles, unsigned count, int64_t timeout_nsec, unsigned flags, uint32_t *first)
{
	int all = (flags & DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL) != 0;
	int for_submit = (flags & (DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT | DRM_SYNCOBJ_WAIT_FLAGS_WAIT_AVAILABLE)) != 0;
	int result;

	if (count == 0) {
		errno = EINVAL;
		return -EINVAL;
	}
	if (kernel_sync) {
		return k_wait(handles, count, timeout_nsec, flags, first);
	}
	pthread_mutex_lock(&sync_lock);
	for (;;) {
		unsigned done = 0, firstdone = count;

		for (unsigned i = 0; i < count; i++) {
			if (!valid(handles[i])) {
				pthread_mutex_unlock(&sync_lock);
				errno = EINVAL;
				return -EINVAL;
			}
			if (sync_signalled[handles[i]]) {
				done++;
				if (firstdone == count) {
					firstdone = i;
				}
			}
		}
		if (all ? done == count : done > 0) {
			if (first != NULL) {
				*first = firstdone == count ? 0 : firstdone;
			}
			result = 0;
			break;
		}
		/* No fence: without WAIT_FOR_SUBMIT Linux says EINVAL; with it, wait for this process to signal. */
		if (!for_submit) {
			result = -EINVAL;
			break;
		}
		uint64_t t = now_ns();
		if (timeout_nsec <= 0 || (uint64_t)timeout_nsec <= t) {
			result = -ETIME;
			break;
		}
		uint64_t left = (uint64_t)timeout_nsec - t;
		if (left > 3600ull * 1000000000ull) {
			left = 3600ull * 1000000000ull;
		}
		struct timespec rel = { .tv_sec = (time_t)(left / 1000000000ull), .tv_nsec = (long)(left % 1000000000ull) };
		pthread_cond_timedwait_relative_np(&sync_changed, &sync_lock, &rel);
	}
	pthread_mutex_unlock(&sync_lock);
	if (result != 0) {
		errno = -result;
	}
	return result;
}

int
drmSyncobjWait(int fd, uint32_t *handles, unsigned num_handles, int64_t timeout_nsec, unsigned flags,
    uint32_t *first_signaled)
{
	(void)fd;
	return wait_syncobjs(handles, num_handles, timeout_nsec, flags, first_signaled);
}

int
drmSyncobjTimelineWait(int fd, uint32_t *handles, uint64_t *points, unsigned num_handles, int64_t timeout_nsec,
    unsigned flags, uint32_t *first_signaled)
{
	(void)fd;
	for (unsigned i = 0; i < num_handles; i++) {
		if (points != NULL && points[i] != 0) {
			errno = EINVAL;
			return -EINVAL;
		}
	}
	return wait_syncobjs(handles, num_handles, timeout_nsec, flags, first_signaled);
}

int
drmSyncobjQuery2(int fd, uint32_t *handles, uint64_t *points, uint32_t handle_count, uint32_t flags)
{
	(void)fd;
	(void)flags;
	if (kernel_sync) {
		/* 1 for a signalled one: a wait that does not wait (WAIT_FOR_SUBMIT: one without a chain is not an error) */
		for (uint32_t i = 0; i < handle_count; i++) {
			struct k_wait w = { (uint64_t)(uintptr_t)&handles[i], 0, 1, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT, 0, 0, 0 };
			int error = call(SYNCOBJ_WAIT_NR, &w, sizeof(w));

			if (error != 0 && error != ETIMEDOUT) {
				return fail(error);
			}
			points[i] = error == 0;
		}
		return 0;
	}
	pthread_mutex_lock(&sync_lock);
	for (uint32_t i = 0; i < handle_count; i++) {
		if (!valid(handles[i])) {
			pthread_mutex_unlock(&sync_lock);
			return fail(EINVAL);
		}
		points[i] = sync_signalled[handles[i]];
	}
	pthread_mutex_unlock(&sync_lock);
	return 0;
}

int
drmSyncobjQuery(int fd, uint32_t *handles, uint64_t *points, uint32_t handle_count)
{
	return drmSyncobjQuery2(fd, handles, points, handle_count, 0);
}

int
drmSyncobjTransfer(int fd, uint32_t dst_handle, uint64_t dst_point, uint32_t src_handle, uint64_t src_point,
    uint32_t flags)
{
	(void)fd;
	(void)flags;
	if (dst_point != 0 || src_point != 0) {
		return fail(EINVAL);
	}
	if (kernel_sync) {
		return k_transfer(dst_handle, src_handle);
	}
	pthread_mutex_lock(&sync_lock);
	if (!valid(dst_handle) || !valid(src_handle)) {
		pthread_mutex_unlock(&sync_lock);
		return fail(EINVAL);
	}
	sync_signalled[dst_handle] = sync_signalled[src_handle];
	pthread_cond_broadcast(&sync_changed);
	pthread_mutex_unlock(&sync_lock);
	return 0;
}

int
drmSyncobjExportSyncFile(int fd, uint32_t handle, int *sync_file_fd)
{
	uint32_t carried = 0;

	(void)fd;
	if (kernel_sync) {
		/* the sync file's own kernel syncobj, holding what `handle` holds now */
		if (k_create(0, &carried) != 0) {
			return -1;
		}
		if (k_transfer(carried, handle) != 0) {
			int error = errno;
			(void)k_destroy(carried);
			return fail(error);
		}
	}
	pthread_mutex_lock(&sync_lock);
	if (!kernel_sync && !valid(handle)) {
		pthread_mutex_unlock(&sync_lock);
		return fail(EINVAL);
	}
	int f = open("/dev/null", O_RDONLY | O_CLOEXEC), slot = -1;
	if (f < 0) {
		pthread_mutex_unlock(&sync_lock);
		if (carried != 0) {
			(void)k_destroy(carried);
		}
		return -1;
	}
	/* an entry with this number is stale (its descriptor was closed without an import): replace it */
	for (int i = 0; i < SYNC_FILES && slot < 0; i++) {
		if (sync_files[i].fd == f) {
			slot = i;
			if (sync_files[i].kernel != 0) {
				(void)k_destroy(sync_files[i].kernel);
				sync_files[i].kernel = 0;
			}
		}
	}
	for (int i = 0; i < SYNC_FILES && slot < 0; i++) {
		if (sync_files[i].fd <= 0) {
			slot = i;
		}
	}
	if (slot < 0) {
		pthread_mutex_unlock(&sync_lock);
		close(f);
		if (carried != 0) {
			(void)k_destroy(carried);
		}
		trace("sweetdrm: out of sync files");
		return fail(ENOMEM);
	}
	sync_files[slot].fd = f;
	sync_files[slot].signalled = kernel_sync ? 0 : sync_signalled[handle];
	sync_files[slot].kernel = carried;
	pthread_mutex_unlock(&sync_lock);
	*sync_file_fd = f;
	return 0;
}

int
drmSyncobjImportSyncFile(int fd, uint32_t handle, int sync_file_fd)
{
	unsigned char state = 1;        /* -1: "already signalled" */
	uint32_t carried = 0;

	(void)fd;
	pthread_mutex_lock(&sync_lock);
	if (!kernel_sync && !valid(handle)) {
		pthread_mutex_unlock(&sync_lock);
		return fail(EINVAL);
	}
	if (sync_file_fd >= 0) {
		int found = 0;
		for (int i = 0; i < SYNC_FILES; i++) {
			if (sync_files[i].fd == sync_file_fd) {
				/* one import per export (PanVK closes the descriptor right after) */
				state = sync_files[i].signalled;
				carried = sync_files[i].kernel;
				sync_files[i].fd = 0;
				sync_files[i].kernel = 0;
				found = 1;
				break;
			}
		}
		if (!found) {
			pthread_mutex_unlock(&sync_lock);
			return fail(EINVAL);
		}
	}
	if (kernel_sync) {
		int r;

		pthread_mutex_unlock(&sync_lock);
		if (carried == 0) {
			return k_set(&handle, 1, 1);    /* -1, or a sync file from before queued mode: signalled */
		}
		r = k_transfer(handle, carried);
		int error = errno;
		(void)k_destroy(carried);
		return r == 0 ? 0 : fail(error);
	}
	sync_signalled[handle] = state;
	pthread_cond_broadcast(&sync_changed);
	pthread_mutex_unlock(&sync_lock);
	return 0;
}

int
drmSyncobjFDToHandle(int fd, int obj_fd, uint32_t *handle)
{
	(void)fd; (void)obj_fd; (void)handle;
	return fail(ENOSYS);
}

int
drmSyncobjHandleToFD(int fd, uint32_t handle, int *obj_fd)
{
	(void)fd; (void)handle; (void)obj_fd;
	return fail(ENOSYS);
}

/* ---- requests ---- */

static int
local_ioctl(unsigned long request, void *arg)
{
	switch (request) {
	case DRM_IOCTL_GET_CAP: {
		struct drm_get_cap *c = arg;
		return drmGetCap(-1, c->capability, &c->value);
	}
	case DRM_IOCTL_SYNCOBJ_CREATE: {
		struct drm_syncobj_create *c = arg;
		return drmSyncobjCreate(-1, c->flags, &c->handle);
	}
	case DRM_IOCTL_SYNCOBJ_DESTROY: {
		struct drm_syncobj_destroy *d = arg;
		return drmSyncobjDestroy(-1, d->handle);
	}
	case DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD: {
		struct drm_syncobj_handle *h = arg;
		if (!(h->flags & DRM_SYNCOBJ_HANDLE_TO_FD_FLAGS_EXPORT_SYNC_FILE)) {
			return fail(ENOSYS);
		}
		return drmSyncobjExportSyncFile(-1, h->handle, &h->fd);
	}
	case DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE: {
		struct drm_syncobj_handle *h = arg;
		if (!(h->flags & DRM_SYNCOBJ_FD_TO_HANDLE_FLAGS_IMPORT_SYNC_FILE)) {
			return fail(ENOSYS);
		}
		return drmSyncobjImportSyncFile(-1, h->handle, h->fd);
	}
	case DRM_IOCTL_SYNCOBJ_WAIT: {
		struct drm_syncobj_wait *w = arg;
		int r = wait_syncobjs((const uint32_t *)(uintptr_t)w->handles, w->count_handles, w->timeout_nsec,
		    w->flags, &w->first_signaled);
		return r == 0 ? 0 : fail(-r);
	}
	case DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT: {
		struct drm_syncobj_timeline_wait *w = arg;
		int r = drmSyncobjTimelineWait(-1, (uint32_t *)(uintptr_t)w->handles, (uint64_t *)(uintptr_t)w->points,
		    w->count_handles, w->timeout_nsec, w->flags, &w->first_signaled);
		return r == 0 ? 0 : fail(-r);
	}
	case DRM_IOCTL_SYNCOBJ_RESET:
	case DRM_IOCTL_SYNCOBJ_SIGNAL: {
		struct drm_syncobj_array *a = arg;
		return set_state((const uint32_t *)(uintptr_t)a->handles, a->count_handles,
		    request == DRM_IOCTL_SYNCOBJ_SIGNAL);
	}
	case DRM_IOCTL_SYNCOBJ_TIMELINE_SIGNAL: {
		struct drm_syncobj_timeline_array *a = arg;
		return drmSyncobjTimelineSignal(-1, (const uint32_t *)(uintptr_t)a->handles,
		    (uint64_t *)(uintptr_t)a->points, a->count_handles);
	}
	case DRM_IOCTL_SYNCOBJ_QUERY: {
		struct drm_syncobj_timeline_array *a = arg;
		return drmSyncobjQuery2(-1, (uint32_t *)(uintptr_t)a->handles, (uint64_t *)(uintptr_t)a->points,
		    a->count_handles, a->flags);
	}
	case DRM_IOCTL_SYNCOBJ_TRANSFER: {
		struct drm_syncobj_transfer *t = arg;
		return drmSyncobjTransfer(-1, t->dst_handle, t->dst_point, t->src_handle, t->src_point, t->flags);
	}
	default:
		trace("sweetdrm: unsupported request %#lx", request);
		return fail(ENOSYS);
	}
}

static void map_forget(uint32_t handle);     /* metal8c, below */

/*
 * air8 (air_fetch7): the kernel's 0182 line at a GPU hang showed AS0 page faults on instruction fetches ("execute",
 * translation fault, level 3) at the first byte of a 64 KB address slot. Which buffer was there, and when was it made
 * or closed: the last BO_HISTORY CREATE_BOs and GEM_CLOSEs of this process, with their GPU addresses, for the Metal
 * driver to copy into its hang file (sweet_drm_bo_history). Times: us of mach_absolute_time, the kernel's lines' clock.
 */
#define BO_HISTORY 2048
static struct { uint64_t us, gpu; uint32_t size, flags, handle; char op; } bo_history[BO_HISTORY];
static struct { uint64_t gpu; uint32_t size, flags; } bo_info[4096];
static unsigned long bo_history_at;
static pthread_mutex_t bo_history_lock = PTHREAD_MUTEX_INITIALIZER;

static void
bo_history_note(char op, uint32_t handle, uint64_t gpu, uint32_t size, uint32_t flags)
{
	pthread_mutex_lock(&bo_history_lock);
	if (op == 'C' && handle < 4096) {
		bo_info[handle].gpu = gpu;
		bo_info[handle].size = size;
		bo_info[handle].flags = flags;
	} else if (op == 'X' && handle < 4096) {
		gpu = bo_info[handle].gpu;
		size = bo_info[handle].size;
		flags = bo_info[handle].flags;
		bo_info[handle].gpu = 0;
	}
	bo_history[bo_history_at % BO_HISTORY].us = chain_us();      /* the kernel's clock, as its lines */
	bo_history[bo_history_at % BO_HISTORY].gpu = gpu;
	bo_history[bo_history_at % BO_HISTORY].size = size;
	bo_history[bo_history_at % BO_HISTORY].flags = flags;
	bo_history[bo_history_at % BO_HISTORY].handle = handle;
	bo_history[bo_history_at % BO_HISTORY].op = op;
	bo_history_at++;
	pthread_mutex_unlock(&bo_history_lock);
}

/* The history as text, oldest first ("C" made, "X" closed; flags: 1 NOEXEC, 2 HEAP), and the buffers alive now. */
__attribute__((visibility("default"))) size_t sweet_drm_bo_history(char *out, size_t size);
size_t
sweet_drm_bo_history(char *out, size_t size)
{
	size_t at = 0;
	int n;

	if (out == NULL || size == 0) {
		return 0;
	}
	out[0] = 0;
	pthread_mutex_lock(&bo_history_lock);
	for (unsigned long i = bo_history_at > BO_HISTORY ? bo_history_at - BO_HISTORY : 0; i < bo_history_at; i++) {
		const unsigned k = i % BO_HISTORY;

		n = snprintf(out + at, size - at, "%c %llu us handle %u gpu %#llx-%#llx size %#x flags %#x\n", bo_history[k].op,
		    (unsigned long long)bo_history[k].us, bo_history[k].handle, (unsigned long long)bo_history[k].gpu,
		    (unsigned long long)(bo_history[k].gpu + bo_history[k].size), bo_history[k].size, bo_history[k].flags);
		if (n < 0 || (size_t)n >= size - at) {
			break;
		}
		at += (size_t)n;
	}
	for (unsigned h = 0; h < 4096; h++) {
		if (bo_info[h].gpu == 0) {
			continue;
		}
		n = snprintf(out + at, size - at, "alive handle %u gpu %#llx-%#llx flags %#x\n", h,
		    (unsigned long long)bo_info[h].gpu, (unsigned long long)(bo_info[h].gpu + bo_info[h].size), bo_info[h].flags);
		if (n < 0 || (size_t)n >= size - at) {
			break;
		}
		at += (size_t)n;
	}
	pthread_mutex_unlock(&bo_history_lock);
	return at;
}

/*
 * air28 (air_fetch40): GEM_CLOSE waits in the kernel for the chains that named the buffer (SweetMaliUserClient::
 * freeBuffer, 0135): its pages must not go back to the system while the GPU may still use them. On air, Mesa closes
 * buffers on CoreAnimation's display thread and on the thread it waits for, often a buffer the frame still on the GPU
 * uses: "render 0x9" in sweetdrm-time.log, 1-7 every 10 s in the touch replay and ~50 used by hand, 10-14 ms each, a
 * frame late each time. Linux's GEM_CLOSE never waits (the jobs hold the buffer). Here this process's side is done at
 * once, as before (the mapping, the host record, the history line), and the kernel call goes to a thread of its own,
 * in order. Until it is made the handle is still the kernel's, so no new buffer can get its number, and nothing in
 * this process uses it any more. A full queue, or no thread: closed on the caller's thread, as before. Off (every
 * close on the caller's thread): /var/sweet/drm-syncclose, SWEET_DRM_SYNCCLOSE=1, or the abtest token "syncclose".
 */
#define CLOSE_QUEUE 256                 /* a queued handle is still the kernel's (it has 4096): a few at most */
static uint32_t close_queue[CLOSE_QUEUE];
static unsigned long close_taken, close_put;            /* with close_lock: the closer takes, callers put */
static pthread_mutex_t close_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t close_more = PTHREAD_COND_INITIALIZER;
static pthread_once_t close_once = PTHREAD_ONCE_INIT;
static int close_on_thread;                             /* set once (close_once): 1 the closer's thread, 0 the caller's */

/* a switch of this abtest phase (SWEET_AB_PHASE = "N-name", the name's switches joined by '+') */
static bool
phase_switch(const char *token)
{
	const char *phase = getenv("SWEET_AB_PHASE");
	const size_t n = strlen(token);

	for (const char *p = phase; p != NULL && (p = strstr(p, token)) != NULL; p += n) {
		if ((p == phase || p[-1] == '+' || p[-1] == '-') && (p[n] == 0 || p[n] == '+')) {
			return true;
		}
	}
	return false;
}

static void *
closer_main(void *unused)
{
	(void)unused;
	pthread_setname_np("sweet-drm-close");
	pthread_mutex_lock(&close_lock);
	for (;;) {
		while (close_taken == close_put) {
			pthread_cond_wait(&close_more, &close_lock);
		}
		struct drm_gem_close c = { .handle = close_queue[close_taken % CLOSE_QUEUE] };

		close_taken++;
		pthread_mutex_unlock(&close_lock);

		const uint64_t from = now_ns();
		const int error = call(0x09, &c, sizeof(c));
		const unsigned long long us = (now_ns() - from) / 1000;
		unsigned long long longest = atomic_load(&close_us_max);

		atomic_fetch_add(&close_us, us);
		while (us > longest && !atomic_compare_exchange_weak(&close_us_max, &longest, us)) {
		}
		if (error != 0) {
			trace("sweetdrm: GEM_CLOSE %u (closer's thread) -> err %d", c.handle, error);
		}
		pthread_mutex_lock(&close_lock);
	}
	return NULL;
}

static void
close_start(void)
{
	const char *env = getenv("SWEET_DRM_SYNCCLOSE");
	pthread_attr_t attr;
	pthread_t thread;

	if (access("/var/sweet/drm-syncclose", F_OK) == 0 || (env != NULL && strcmp(env, "0") != 0) ||
	    phase_switch("syncclose")) {
		trace("sweetdrm: air28: GEM_CLOSE on the caller's thread (syncclose)");
		return;
	}
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_attr_set_qos_class_np(&attr, QOS_CLASS_DEFAULT, 0);     /* not the display thread's: it only waits */
	close_on_thread = pthread_create(&thread, &attr, closer_main, NULL) == 0;
	pthread_attr_destroy(&attr);
	trace("sweetdrm: air28: GEM_CLOSE %s", close_on_thread ? "on a thread of its own (sweet-drm-close)" :
	    "on the caller's thread (no thread)");
}

/* true: queued for the closer; false: the caller makes the call */
static bool
close_later(uint32_t handle)
{
	(void)pthread_once(&close_once, close_start);
	if (close_on_thread) {
		pthread_mutex_lock(&close_lock);
		const unsigned long waiting = close_put - close_taken;

		if (waiting < CLOSE_QUEUE) {
			close_queue[close_put % CLOSE_QUEUE] = handle;
			close_put++;
			if (waiting + 1 > atomic_load(&close_waiting_max)) {
				atomic_store(&close_waiting_max, waiting + 1);
			}
			pthread_mutex_unlock(&close_lock);
			pthread_cond_signal(&close_more);
			atomic_fetch_add(&close_later_n, 1);
			return true;
		}
		pthread_mutex_unlock(&close_lock);
	}
	atomic_fetch_add(&close_now_n, 1);
	return false;
}

int
drmIoctl(int fd, unsigned long request, void *arg)
{
	unsigned number = (unsigned)(request & 0xff);
	uint32_t before[6] = { 0 };
	int error;

	(void)fd;
	if (number != 0x09 && (number < 0x40 || number > 0x4f)) {
		return local_ioctl(request, arg);
	}
	if (number == 0x42) {
		memcpy(before, arg, IOCPARM_LEN(request) < sizeof(before) ? IOCPARM_LEN(request) : sizeof(before));
	}
	/*
	 * MADVISE (struct drm_panfrost_madvise: u32 handle, madv, retained): Mesa marks every buffer it puts into its cache
	 * DONTNEED and every one it takes out WILLNEED, two kernel calls per reuse. SweetMali never takes a buffer's pages
	 * back, so a buffer is always retained: answered here (2026-11-26, after 0157 made the cache hit).
	 */
	if (number == 0x48 && IOCPARM_LEN(request) >= 12) {
		((uint32_t *)arg)[2] = 1;
		return 0;
	}
	if (number == PANFROST_SUBMIT_NR && chain_tag[0] != 0) {
		/* fix26: while libsweet-gl traces, which framebuffer each chain draws into (kernel 0172 names the slow ones) */
		static unsigned part;
		static int full;
		uint64_t jc;
		uint32_t req;
		unsigned long first;

		memcpy(&jc, arg, sizeof(jc));
		memcpy(&req, (const uint8_t *)arg + 36, sizeof(req));
		pthread_mutex_lock(&chain_lock);
		if (chain_file == NULL && !full) {
			chain_file = chain_open("/var/tmp/sweetdrm-chains.log", "a");
		}
		if (chain_file != NULL && chain_watch && ftell(chain_file) >= (long)CHAIN_PART_BYTES) {
			char name[64];

			fclose(chain_file);
			chain_file = NULL;
			if (part + 1 < CHAIN_PARTS) {
				part++;
				chain_part_name(name, sizeof(name), part);
				chain_file = chain_open(name, "w");
			}
			full = chain_file == NULL;
		}
		if (chain_file != NULL) {
			if (chain_watch) {
				/* fix46: and the GL call that sent it (libsweet-gl's sweet_gl_call_name, when it has one) */
				static const char *(*call_name)(void);
				static int call_name_tried;

				if (!call_name_tried) {
					call_name_tried = 1;
					call_name = (const char *(*)(void))dlsym(RTLD_DEFAULT, "sweet_gl_call_name");
				}
				first = chain_draws >= chain_draws_logged ? chain_draws_logged + 1 : chain_draws;
				fprintf(chain_file, "jc %#llx %llu us %s draws %lu..%lu %s by %s\n", (unsigned long long)jc,
				    (unsigned long long)chain_us(), (req & 1) ? "fragment" : "vertex/tiler", first, chain_draws,
				    chain_tag, call_name != NULL ? call_name() : "-");
			} else {
				fprintf(chain_file, "jc %#llx %s %s\n", (unsigned long long)jc,
				    (req & 1) ? "fragment" : "vertex/tiler", chain_tag);
			}
		}
		pthread_mutex_unlock(&chain_lock);
		chain_draws_logged = chain_draws;
	}
	if (gl_self_coherent && number == PANFROST_SUBMIT_NR) {
		/* struct drm_panfrost_submit: u64 bo_handles at 24, u32 bo_handle_count at 32 (fix15) */
		const uint8_t *submit = arg;
		uint64_t list;
		uint32_t count;

		memcpy(&list, submit + 24, sizeof(list));
		memcpy(&count, submit + 32, sizeof(count));
		hosts_flush((const uint32_t *)(uintptr_t)list, count);
	}
	if (number == 0x09) {
		map_forget(*(const uint32_t *)arg);     /* metal8c */
	}
	if (gl_self_coherent && number == 0x09) {
		host_forget(*(const uint32_t *)arg);
	}
	if (number == PANFROST_WAIT_BO_NR && kernel_sync) {
		/* struct drm_panfrost_wait_bo: u32 handle, pad; s64 timeout_ns, absolute -- SweetMali takes a time from now */
		struct { uint32_t handle, pad; int64_t timeout_ns; } *w = arg, k;
		int64_t deadline = w->timeout_ns;
		uint32_t seq_before = 0, in_flight_before = 1;

		if (bo_cache()) {
			if (bo_known_idle(w->handle)) {
				atomic_fetch_add_explicit(&bo_answered, 1, memory_order_relaxed);
				return 0;       /* fix44 */
			}
			if (bo_over(w->handle)) {
				atomic_fetch_add_explicit(&bo_told, 1, memory_order_relaxed);
				return 0;       /* air53 */
			}
			atomic_fetch_add_explicit(&bo_asked, 1, memory_order_relaxed);
			in_flight_before = atomic_load(&bo_submits_in_flight);
			seq_before = atomic_load(&bo_submit_seq);
		}
		for (;;) {
			k = *w;
			k.timeout_ns = time_left(deadline);
			k.pad = bo_cache() ? TELL_WAIT : 0;
			error = call(number, &k, sizeof(k));
			if (error == 0 && k.pad == TOLD) {      /* air53 */
				chain_over(0, (uint32_t)k.timeout_ns);
				chain_over(1, (uint64_t)k.timeout_ns >> 32);
			}
			if (error != ETIMEDOUT || deadline == INT64_MAX || now_ns() >= (uint64_t)(deadline > 0 ? deadline : 0)) {
				break;
			}
		}
		if (error == ETIMEDOUT && k.timeout_ns == 0) {
			error = EBUSY;                  /* Linux: EBUSY for a look that does not wait */
		}
		if (error == 0 && bo_cache() && in_flight_before == 0 && atomic_load(&bo_submits_in_flight) == 0 &&
		    w->handle < BO_TABLE) {
			uint32_t upto = atomic_load(&bo_idle_upto[w->handle]);

			if (seq_before > upto) {
				atomic_store(&bo_idle_upto[w->handle], seq_before);     /* fix44: idle as of seq_before */
			}
		}
		return error == 0 ? 0 : fail(error);
	}
	if (number == 0x09 && IOCPARM_LEN(request) >= 4) {
		bo_history_note('X', *(const uint32_t *)arg, 0, 0, 0);     /* air8 */
		if (close_later(*(const uint32_t *)arg)) {
			return 0;               /* air28: the kernel call is the closer's (Linux's GEM_CLOSE does not wait either) */
		}
	}
	error = call(number, arg, IOCPARM_LEN(request));
	if (number == 0x42) {
		const uint32_t *r = arg;
		trace("sweetdrm: CREATE_BO size %#x flags %#x -> err %d, handle %u gpu %#x%08x", before[0], before[1],
		    error, r[2], r[5], r[4]);
		if (error == 0) {
			bo_history_note('C', r[2], ((uint64_t)r[5] << 32) | r[4], before[0], before[1]);   /* air8 */
		}
	} else if (error != 0) {
		trace("sweetdrm: request %#x (%lu bytes) -> err %d", number, (unsigned long)IOCPARM_LEN(request), error);
	}
	if (error != 0) {
		return fail(error);
	}
	/*
	 * Without queued mode the job chain has run to its end: its out_sync is signalled here (struct
	 * drm_panfrost_submit: u32 at 20). In queued mode the kernel signals it when the chain ends.
	 */
	if (number == PANFROST_SUBMIT_NR) {
		/* chains sent, for the Metal driver's per-commit telemetry (sweet_drm_submits, looked up with dlsym) */
		atomic_fetch_add_explicit(&sweet_submits, 1, memory_order_relaxed);
	}
	if (number == PANFROST_SUBMIT_NR && !kernel_sync) {
		uint32_t out = ((const uint32_t *)arg)[5];
		if (out != 0) {
			(void)set_state(&out, 1, 1);
		}
	}
	return 0;
}

int
drmCommandWrite(int fd, unsigned long index, const void *data, unsigned long size)
{
	(void)fd;
	return -call((unsigned)(DRM_COMMAND_BASE + index), (void *)(uintptr_t)data, size);
}

int
drmCommandWriteRead(int fd, unsigned long index, void *data, unsigned long size)
{
	(void)fd;
	return -call((unsigned)(DRM_COMMAND_BASE + index), data, size);
}

/* panfrost 1.3: timestamps; no WB mappings, JM contexts or SYNC_BO (1.5/1.6), which SweetMali has not got. */
drmVersionPtr
drmGetVersion(int fd)
{
	drmVersionPtr version = calloc(1, sizeof(*version));

	(void)fd;
	if (version != NULL) {
		version->version_major = 1;
		version->version_minor = 3;
		version->name = strdup("panfrost");
		version->name_len = 8;
		version->date = strdup("");
		version->desc = strdup("Mali-G52 on Darwin");
		version->desc_len = (int)strlen(version->desc);
	}
	return version;
}

void
drmFreeVersion(drmVersionPtr version)
{
	if (version != NULL) {
		free(version->name);
		free(version->date);
		free(version->desc);
		free(version);
	}
}

int
drmGetCap(int fd, uint64_t capability, uint64_t *value)
{
	(void)fd;
	*value = capability == DRM_CAP_SYNCOBJ ? 1 : 0;
	return 0;
}

int
drmGetMagic(int fd, drm_magic_t *magic)
{
	(void)fd;
	(void)magic;
	return fail(EINVAL);
}

int
drmCloseBufferHandle(int fd, uint32_t handle)
{
	struct drm_gem_close close_request = { .handle = handle };

	return drmIoctl(fd, DRM_IOCTL_GEM_CLOSE, &close_request);
}

/* ---- the device ---- */

#define SWEET_NODE "/dev/null"

struct sweet_device {
	drmDevice device;               /* first: freeing it frees all of this */
	char *nodes[DRM_NODE_MAX];
	char render[16];
	drmPlatformBusInfo bus;
	drmPlatformDeviceInfo info;
	char *compatible[2];
	char compatible0[32];
};

static drmDevicePtr
make_device(void)
{
	struct sweet_device *s = calloc(1, sizeof(*s));

	if (s == NULL) {
		return NULL;
	}
	strcpy(s->render, SWEET_NODE);
	s->nodes[DRM_NODE_RENDER] = s->render;
	strcpy(s->bus.fullname, "/sweetmali");
	strcpy(s->compatible0, "arm,mali-bifrost");
	s->compatible[0] = s->compatible0;
	s->info.compatible = s->compatible;
	s->device.nodes = s->nodes;
	s->device.available_nodes = 1 << DRM_NODE_RENDER;
	s->device.bustype = DRM_BUS_PLATFORM;
	s->device.businfo.platform = &s->bus;
	s->device.deviceinfo.platform = &s->info;
	return &s->device;
}

int
drmGetDevices2(uint32_t flags, drmDevicePtr devices[], int max_devices)
{
	(void)flags;
	if (connect_service() != 0) {
		return 0;
	}
	if (devices == NULL) {
		return 1;
	}
	if (max_devices < 1) {
		return 0;
	}
	devices[0] = make_device();
	return devices[0] != NULL ? 1 : -ENOMEM;
}

int
drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *device)
{
	(void)fd;
	(void)flags;
	if (connect_service() != 0) {
		return -ENODEV;
	}
	*device = make_device();
	return *device != NULL ? 0 : -ENOMEM;
}

int
drmGetDeviceFromDevId(dev_t dev_id, uint32_t flags, drmDevicePtr *device)
{
	(void)dev_id;
	return drmGetDevice2(-1, flags, device);
}

void
drmFreeDevice(drmDevicePtr *device)
{
	if (device != NULL) {
		free(*device);
		*device = NULL;
	}
}

void
drmFreeDevices(drmDevicePtr devices[], int count)
{
	for (int i = 0; devices != NULL && i < count; i++) {
		drmFreeDevice(&devices[i]);
	}
}

int
drmDevicesEqual(drmDevicePtr a, drmDevicePtr b)
{
	return a != NULL && b != NULL && a->bustype == b->bustype && a->bustype == DRM_BUS_PLATFORM &&
	    strcmp(a->businfo.platform->fullname, b->businfo.platform->fullname) == 0;
}

char *
drmGetDeviceNameFromFd2(int fd)
{
	(void)fd;
	return strdup(SWEET_NODE);
}

char *
drmGetRenderDeviceNameFromFd(int fd)
{
	(void)fd;
	return strdup(SWEET_NODE);
}

int
drmGetNodeTypeFromFd(int fd)
{
	(void)fd;
	return DRM_NODE_RENDER;
}

/*
 * Host-pointer imports (VK_EXT_external_memory_host, patched into PanVK): SweetMali's IMPORT_HOST (kernel patch 0128)
 * wires the caller's pages and makes them a buffer. PanVK then takes the buffer through its dma-buf import
 * (pan_kmod_bo_import(fd)), so the buffer travels as a descriptor of /dev/null that stands for its handle and size:
 * drmPrimeFDToHandle and sweet_drm_fd_size answer for it, sweet_drm_forget_fd drops it.
 */
#define SWEET_IMPORT_HOST_NR 0x4e
#define IMPORTS 256

/*
 * 2026-11-26, the OpenGL ES library in the window server (libsweet-gl, Mesa Gallium Panfrost over this shim): mode 3
 * for it too. Round z's profile of backboardd on OpenGL ES: 60% of its time in the kernel, most of that cleaning
 * every imported page around every SUBMIT (clean_mmu_dcache, FlushPoC, CleanPoC) -- the cost 0151 took off the Metal
 * driver. With SWEET_GL_SELF_COHERENT=1 (set by libsweet-gl) this process does it instead, by address (DC CIVAC
 * reaches every core's caches): before a SUBMIT, every live host import is cleaned and invalidated -- the small ones
 * (glyph masks, icons, < 1 MB) at every SUBMIT, the big ones (window-sized surfaces, the frame's target) once a frame
 * (sweet_drm_frame_mark(), called by libsweet-gl when a frame has been handed on).
 */
#include <libkern/OSCacheControl.h>
#define HOSTS 512
#define HOST_BIG (1u << 20)
static struct { uint32_t handle; void *address; uint64_t size; unsigned gen; int gpu_only; } hosts[HOSTS];
/*
 * fix14: memory only the GPU writes and reads (the display's surfaces and CoreAnimation's offscreen ones, named by
 * libsweet-gl, sweet_drm_host_gpu_only()) is not cleaned: no processor writes it, so nothing of it is dirty in a cache.
 * fix13's profile: a quarter of CoreAnimation's render thread went to cleaning (DC CIVAC) window-sized surfaces once a
 * frame, the two display surfaces among them.
 */
#define GPU_ONLY 64
static void *gpu_only_at[GPU_ONLY];
static unsigned gpu_only_count;
static unsigned host_gen = 1, host_count;
static pthread_mutex_t host_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t host_flushed_bytes, host_flushes;

__attribute__((visibility("default"))) void sweet_drm_frame_mark(void);
__attribute__((visibility("default"))) void
sweet_drm_frame_mark(void)
{
	pthread_mutex_lock(&host_lock);
	host_gen++;
	pthread_mutex_unlock(&host_lock);
}

/* bytes cleaned by this process before SUBMITs, and how many SUBMITs (for libsweet-gl's frame lines) */
__attribute__((visibility("default"))) void sweet_drm_host_flush_stats(unsigned long long *bytes, unsigned long long *submits);
__attribute__((visibility("default"))) void
sweet_drm_host_flush_stats(unsigned long long *bytes, unsigned long long *submits)
{
	pthread_mutex_lock(&host_lock);
	*bytes = host_flushed_bytes;
	*submits = host_flushes;
	pthread_mutex_unlock(&host_lock);
}

__attribute__((visibility("default"))) void sweet_drm_host_gpu_only(void *address);
__attribute__((visibility("default"))) void
sweet_drm_host_gpu_only(void *address)
{
	unsigned i;

	if (address == NULL) {
		return;
	}
	pthread_mutex_lock(&host_lock);
	for (i = 0; i < gpu_only_count && gpu_only_at[i] != address; i++) {
	}
	if (i == gpu_only_count && gpu_only_count < GPU_ONLY) {
		gpu_only_at[gpu_only_count++] = address;
	}
	for (unsigned j = 0, seen = 0; j < HOSTS && seen < host_count; j++) {
		if (hosts[j].address != NULL) {
			seen++;
			if (hosts[j].address == address && !hosts[j].gpu_only) {
				/*
				 * fix19: cleaned once, now. A new surface is zeroed by a processor before CoreAnimation draws into
				 * it: dirty lines of those zeros stayed in the caches (fix14 stopped cleaning such surfaces) and
				 * were written back at any later time over what the GPU had drawn -- flashing squares, icons
				 * repeated along their way, a small home screen in a corner (user, 2026-11-27 22:46).
				 */
				sys_dcache_flush(hosts[j].address, (size_t)hosts[j].size);
				host_flushed_bytes += hosts[j].size;
				hosts[j].gpu_only = 1;
			}
		}
	}
	pthread_mutex_unlock(&host_lock);
}

static void
host_note(uint32_t handle, void *address, uint64_t size)
{
	pthread_mutex_lock(&host_lock);
	for (unsigned i = 0; i < HOSTS; i++) {
		if (hosts[i].address == NULL) {
			hosts[i].handle = handle;
			hosts[i].address = address;
			hosts[i].size = size;
			hosts[i].gen = 0;
			hosts[i].gpu_only = 0;
			for (unsigned k = 0; k < gpu_only_count; k++) {
				hosts[i].gpu_only |= gpu_only_at[k] == address;
			}
			if (hosts[i].gpu_only) {
				sys_dcache_flush(address, (size_t)size);        /* (fix19: once, as it comes) */
				host_flushed_bytes += size;
			}
			host_count++;
			break;
		}
	}
	pthread_mutex_unlock(&host_lock);
}

static void
host_forget(uint32_t handle)
{
	pthread_mutex_lock(&host_lock);
	for (unsigned i = 0; i < HOSTS && host_count != 0; i++) {
		if (hosts[i].address != NULL && hosts[i].handle == handle) {
			/* (memory that goes may come back as somebody else's, written by a processor: not taken for GPU-only) */
			for (unsigned k = 0; hosts[i].gpu_only && k < gpu_only_count; k++) {
				if (gpu_only_at[k] == hosts[i].address) {
					gpu_only_at[k] = gpu_only_at[--gpu_only_count];
					break;
				}
			}
			hosts[i].address = NULL;
			host_count--;
			break;
		}
	}
	pthread_mutex_unlock(&host_lock);
}

/*
 * fix15: fix14's frame lines said 4 GB cleaned every 20 frames (about 200 MB a frame, ~7 MB at each of ~28 SUBMITs):
 * every small import was cleaned at every SUBMIT, used by it or not. Now only the imports the SUBMIT names in its BO
 * list (what the job reads or writes: Panfrost lists every BO of the batch) are cleaned, and each once a frame
 * (sweet_drm_frame_mark()), whatever its size. A processor write into a picture after its first use in a frame
 * shows from the next frame. With no list given (count 0), every import is taken as named, as before.
 */
static uint8_t host_named[65536 / 8];

static void
hosts_flush(const uint32_t *handles, uint32_t count)
{
	pthread_mutex_lock(&host_lock);
	host_flushes++;
	if (handles != NULL && count != 0) {
		for (uint32_t k = 0; k < count; k++) {
			host_named[(handles[k] & 0xffff) >> 3] |= (uint8_t)(1u << (handles[k] & 7));
		}
	}
	for (unsigned i = 0, seen = 0; i < HOSTS && seen < host_count; i++) {
		if (hosts[i].address == NULL) {
			continue;
		}
		seen++;
		if (hosts[i].gpu_only || hosts[i].gen == host_gen) {
			continue;
		}
		if (handles != NULL && count != 0 &&
		    (host_named[(hosts[i].handle & 0xffff) >> 3] & (1u << (hosts[i].handle & 7))) == 0) {
			continue;
		}
		/* the same range imported again (a surface made a texture every frame): once */
		int again = 0;
		for (unsigned j = 0; j < i && hosts[i].size >= HOST_BIG; j++) {
			if (hosts[j].address == hosts[i].address && hosts[j].gen == host_gen) {
				again = 1;
				break;
			}
		}
		hosts[i].gen = host_gen;
		if (!again) {
			sys_dcache_flush(hosts[i].address, (size_t)hosts[i].size);
			host_flushed_bytes += hosts[i].size;
		}
	}
	if (handles != NULL && count != 0) {
		for (uint32_t k = 0; k < count; k++) {
			host_named[(handles[k] & 0xffff) >> 3] = 0;
		}
	}
	pthread_mutex_unlock(&host_lock);
}
static struct { int fd; uint32_t handle; uint64_t size; } imports[IMPORTS];
static pthread_mutex_t import_lock = PTHREAD_MUTEX_INITIALIZER;

int
sweet_drm_import_host(void *address, uint64_t size)
{
	struct { uint64_t address, size; uint32_t handle, pad; uint64_t offset; } r = { (uint64_t)(uintptr_t)address, size, 0, 0, 0 };
	int error = call(SWEET_IMPORT_HOST_NR, &r, sizeof(r));
	trace("sweetdrm: IMPORT_HOST %p size %#llx -> err %d, handle %u gpu %#llx", address, (unsigned long long)size, error,
	    r.handle, (unsigned long long)r.offset);
	if (error != 0) {
		errno = error;
		return -1;
	}
	if (gl_self_coherent) {
		host_note(r.handle, address, size);
	}
	int f = open("/dev/null", O_RDONLY | O_CLOEXEC);
	pthread_mutex_lock(&import_lock);
	for (int i = 0; f >= 0 && i < IMPORTS; i++) {
		if (imports[i].fd <= 0) {
			imports[i].fd = f;
			imports[i].handle = r.handle;
			imports[i].size = size;
			pthread_mutex_unlock(&import_lock);
			return f;
		}
	}
	pthread_mutex_unlock(&import_lock);
	if (f >= 0) {
		close(f);
	}
	struct drm_gem_close c = { .handle = r.handle };
	(void)call(0x09, &c, sizeof(c));
	errno = ENOMEM;
	return -1;
}

uint64_t
sweet_drm_fd_size(int fd)
{
	uint64_t size = 0;
	pthread_mutex_lock(&import_lock);
	for (int i = 0; i < IMPORTS; i++) {
		if (imports[i].fd == fd && fd > 0) {
			size = imports[i].size;
			break;
		}
	}
	pthread_mutex_unlock(&import_lock);
	return size;
}

void
sweet_drm_forget_fd(int fd)
{
	pthread_mutex_lock(&import_lock);
	for (int i = 0; i < IMPORTS; i++) {
		if (imports[i].fd == fd && fd > 0) {
			imports[i].fd = 0;
			break;
		}
	}
	pthread_mutex_unlock(&import_lock);
	close(fd);
}

/* Buffers as file descriptors, for other programs: not here. */
int
drmPrimeHandleToFD(int fd, uint32_t handle, uint32_t flags, int *prime_fd)
{
	(void)fd; (void)handle; (void)flags; (void)prime_fd;
	return fail(ENOSYS);
}

int
drmPrimeFDToHandle(int fd, int prime_fd, uint32_t *handle)
{
	(void)fd;
	pthread_mutex_lock(&import_lock);
	for (int i = 0; i < IMPORTS; i++) {
		if (imports[i].fd == prime_fd && prime_fd > 0) {
			*handle = imports[i].handle;
			pthread_mutex_unlock(&import_lock);
			return 0;
		}
	}
	pthread_mutex_unlock(&import_lock);
	return fail(ENOSYS);
}

/* ---- buffer mappings ---- */

/*
 * metal8c (2026-12-03): one mapping per buffer, shared, counted, kept until the buffer is closed. metal2vulkan maps every
 * host-visible block whole once and keeps it; PanVK's host image copies (panvk_host_copy.c mmap_plane/munmap_planes) map
 * the same buffer again and unmap it after each copy. IOConnectMapMemory64 of memory the task already maps answers the
 * same IOMemoryMap (IOMemoryDescriptor::makeMapping reuses a compatible mapping), so the copy's unmap took the block's
 * pages away under metal2vulkan, and a later copy was handed that dead mapping again: backboardd SIGSEGV in
 * pan_store_tiled_image writing into a hole (fetchult54, Settings then the app switcher). Now a second mmap of a mapped
 * buffer answers its address without a kernel call, munmap only counts down, and the pages go at GEM_CLOSE.
 */
#define MAP_TABLE 16384
static struct { uint64_t address; uint32_t type, refs; } map_table[MAP_TABLE];
static pthread_mutex_t map_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned long map_shared_count, map_kernel_count;

/* Is fd one of the device's descriptors, i.e. one of /dev/null? */
static int
device_fd(int fd)
{
	static dev_t null_rdev;
	static int known;
	struct stat st;

	if (!known) {
		if (stat(SWEET_NODE, &st) != 0) {
			return 0;
		}
		null_rdev = st.st_rdev;
		known = 1;
	}
	return fd >= 0 && fstat(fd, &st) == 0 && S_ISCHR(st.st_mode) && st.st_rdev == null_rdev;
}

/*
 * How buffers are mapped: write-combined, so that what this process writes reaches memory where the GPU reads it
 * with no cache maintenance; PanVK takes its memory to be host-coherent. The cache mode is the caller's to choose:
 * IOUserClient::mapClientMemory64 keeps the kIOMapUserOptionsMask bits (the cache mode among them) of these flags
 * over what clientMemoryForType answered, so the kernel's choice (patch 0127) alone did nothing (boot 2026-11-14:
 * the clear still faulted). boot-arg sweetmaliwc=0 (payload-wc0) keeps the cached mappings.
 */
#define SWEET_WRITE_COMBINE 0x400u      /* kIOMapWriteCombineCache = kIOWriteCombineCache (4) << kIOMapCacheShift (8) */

static uint32_t
map_options(void)
{
	static int wc = -1;

	if (wc < 0) {
		char args[1024] = "";
		size_t len = sizeof(args) - 1;
		wc = !(sysctlbyname("kern.bootargs", args, &len, NULL, 0) == 0 && strstr(args, "sweetmaliwc=0") != NULL);
		trace("sweetdrm: buffers are mapped %s", wc ? "write-combined" : "cached (sweetmaliwc=0)");
	}
	return SWEET_ANYWHERE | (wc ? SWEET_WRITE_COMBINE : 0);
}

/* MMAP_BO answered offset = handle << 12: the buffer is the service's client memory of type `handle`. */
static void *
map_buffer(size_t size, uint64_t offset)
{
	mach_vm_address_t address = 0;
	mach_vm_size_t mapped = 0;
	uint32_t type = (uint32_t)(offset >> 12);
	kern_return_t kr;

	if (connection == 0) {
		return MAP_FAILED;
	}
	pthread_mutex_lock(&map_lock);
	for (int i = 0; i < MAP_TABLE; i++) {
		if (map_table[i].address != 0 && map_table[i].type == type) {
			map_table[i].refs++;
			address = map_table[i].address;
			if (++map_shared_count <= 8 || (map_shared_count & (map_shared_count - 1)) == 0) {
				trace("sweetdrm: mapping of buffer %u shared (%u users; %lu shared, %lu kernel mappings so far)", type,
				    map_table[i].refs, map_shared_count, map_kernel_count);
			}
			pthread_mutex_unlock(&map_lock);
			return (void *)(uintptr_t)address;
		}
	}
	kr = IOConnectMapMemory64(connection, type, mach_task_self(), &address, &mapped, map_options());
	if (kr != 0 || mapped < size) {
		pthread_mutex_unlock(&map_lock);
		trace("sweetdrm: MMAP handle %u size %#zx -> %#x (mapped %#llx)", type, size, kr,
		    (unsigned long long)mapped);
		if (kr == 0) {
			IOConnectUnmapMemory64(connection, type, mach_task_self(), address);
		}
		errno = ENOMEM;
		return MAP_FAILED;
	}
	map_kernel_count++;
	for (int i = 0; i < MAP_TABLE; i++) {
		if (map_table[i].address == 0) {
			map_table[i].address = address;
			map_table[i].type = type;
			map_table[i].refs = 1;
			break;
		}
	}
	pthread_mutex_unlock(&map_lock);
	return (void *)(uintptr_t)address;
}

void *
sweet_os_mmap(void *address, size_t size, int prot, int flags, int fd, long long offset)
{
	if (!(flags & MAP_ANON) && device_fd(fd)) {
		if (address != NULL && (flags & MAP_FIXED)) {
			trace("sweetdrm: placed mapping at %p refused", address);
			errno = EINVAL;
			return MAP_FAILED;
		}
		return map_buffer(size, (uint64_t)offset);
	}
	return mmap(address, size, prot, flags, fd, (off_t)offset);
}

int
sweet_os_munmap(void *address, size_t size)
{
	uint32_t type = 0;
	int found = 0;

	(void)type;
	pthread_mutex_lock(&map_lock);
	for (int i = 0; i < MAP_TABLE; i++) {
		if (map_table[i].address == (uint64_t)(uintptr_t)address) {
			/* metal8c: the pages stay until GEM_CLOSE (map_forget), whoever else maps the buffer */
			if (map_table[i].refs > 0) {
				map_table[i].refs--;
			}
			found = 1;
			break;
		}
	}
	pthread_mutex_unlock(&map_lock);
	if (!found) {
		return munmap(address, size);
	}
	return 0;
}

/* metal8c: the buffer `handle` is being closed: its mapping goes now (its users have unmapped it, or never will). */
static void
map_forget(uint32_t handle)
{
	mach_vm_address_t address = 0;

	pthread_mutex_lock(&map_lock);
	for (int i = 0; i < MAP_TABLE; i++) {
		if (map_table[i].address != 0 && map_table[i].type == handle) {
			address = map_table[i].address;
			if (map_table[i].refs != 0) {
				trace("sweetdrm: buffer %u closed while %u users still map it", handle, map_table[i].refs);
			}
			map_table[i].address = 0;
			map_table[i].refs = 0;
			break;
		}
	}
	pthread_mutex_unlock(&map_lock);
	if (address != 0 && connection != 0) {
		IOConnectUnmapMemory64(connection, handle, mach_task_self(), address);
	}
}
