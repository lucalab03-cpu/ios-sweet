/*
 * mali-metal's libdrm on this port (see xf86drm.h): one IOKit connection to SweetMali in a process, a request's number
 * being the selector, its structure going in and coming back.
 *
 * - Queued mode with imported pages kept coherent by this process (mode 3, kernel patches 0135 and 0151): a SUBMIT only
 *   queues its chain, its out_sync is signalled by the kernel, and the kernel cleans no imported page: drm_gpu.c does it,
 *   by address, for the ranges a pass names. A kernel that gives less is refused: the driver would read stale memory.
 * - Buffers are mapped write-combined, as PanVK's are (the G52 of the MT6768 does not look into the processors' caches).
 * - A mapping lives until GEM_CLOSE. Handles are the kernel's, 1 to 4096: the table is indexed by them.
 *
 * No GPU (the boot in QEMU): with boot-arg sweetmali=4 (the kernel then only names the plug-in), or SWEET_MALI_NOTHING=1, no kernel is asked. A Mali-G52 made
 * up here takes buffers and chains and draws nothing, each chain done as soon as it is sent. For the way there (loading,
 * memory, the shaders' compilation, what the driver refuses), not for pictures.
 */
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "drm-uapi/panfrost_drm.h"
#include "mm_sweet_drm.h"
#include "xf86drm.h"

#ifdef __APPLE__
#include <mach/mach.h>
#include <sys/ioccom.h>
#include <sys/sysctl.h>

typedef mach_port_t io_object_t, io_service_t, io_connect_t;
extern const mach_port_t kIOMasterPortDefault;
extern void *IOServiceMatching(const char *name);
extern io_service_t IOServiceGetMatchingService(mach_port_t, void *matching);
extern kern_return_t IOServiceOpen(io_service_t, task_t, uint32_t type, io_connect_t *);
extern kern_return_t IOObjectRelease(io_object_t);
extern kern_return_t IOConnectCallStructMethod(io_connect_t, uint32_t selector, const void *in, size_t in_size, void *out,
    size_t *out_size);
extern kern_return_t IOConnectMapMemory64(io_connect_t, uint32_t type, task_t, mach_vm_address_t *address,
    mach_vm_size_t *size, uint32_t options);
extern kern_return_t IOConnectUnmapMemory64(io_connect_t, uint32_t type, task_t, mach_vm_address_t address);
#else
#include <sys/ioctl.h>
#define IOCPARM_LEN(request) _IOC_SIZE(request)
#endif

#define NR_GEM_CLOSE            0x09
#define NR_SUBMIT               0x40
#define NR_CREATE_BO            0x42
#define NR_MMAP_BO              0x43
#define NR_GET_PARAM            0x44
#define NR_GET_BO_OFFSET        0x45
#define NR_SUBMIT_MANY          0x4d    /* SweetMali's (0235) */
#define NR_IMPORT_HOST          0x4e    /* SweetMali's (0128) */
#define NR_MODE                 0x4f    /* SweetMali's (0135, 0151) */
#define NR_SYNCOBJ_CREATE       0xbf
#define NR_SYNCOBJ_DESTROY      0xc0
#define NR_SYNCOBJ_WAIT         0xc3

#define MAP_ANYWHERE            1u
#define MAP_WRITE_COMBINED      0x400u  /* kIOMapWriteCombineCache */

#define HANDLES                 4097    /* SWEET_MALI_BUFFERS, and 0 */
static struct { void *address; uint64_t size, gpu; } maps[HANDLES];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

struct sweet_import { uint64_t address, size; uint32_t handle, pad; uint64_t offset; };

static int
fail(int error)
{
	errno = error;
	return -1;
}

/* ---- the GPU that is not there ---- */

static int nothing = -1;
static uint32_t nothing_buffers;        /* handles given out */
static uint32_t nothing_free[HANDLES], nothing_nfree;
static uint64_t nothing_next = 32ull << 20;
static atomic_uint nothing_syncobjs;

static int
nothing_param(struct drm_panfrost_get_param *p)
{
	/* the G05's: Mali-G52 r1p0 MC2, as SweetMali reads it from the registers */
	static const struct { uint32_t param; uint64_t value; } g52[] = {
		{ DRM_PANFROST_PARAM_GPU_PROD_ID, 0x7402 },
		{ DRM_PANFROST_PARAM_GPU_REVISION, 0x1000 },
		{ DRM_PANFROST_PARAM_SHADER_PRESENT, 0x3 },
		{ DRM_PANFROST_PARAM_TILER_PRESENT, 0x1 },
		{ DRM_PANFROST_PARAM_L2_PRESENT, 0x1 },
		{ DRM_PANFROST_PARAM_TILER_FEATURES, 0x209 },
		{ DRM_PANFROST_PARAM_MAX_THREADS, 768 },
		{ DRM_PANFROST_PARAM_THREAD_MAX_WORKGROUP_SZ, 384 },
		{ DRM_PANFROST_PARAM_THREAD_MAX_BARRIER_SZ, 384 },
		{ DRM_PANFROST_PARAM_TEXTURE_FEATURES0, 0xffffffff },
		{ DRM_PANFROST_PARAM_TEXTURE_FEATURES1, 0xffffffff },
		{ DRM_PANFROST_PARAM_TEXTURE_FEATURES2, 0xffffffff },
		{ DRM_PANFROST_PARAM_TEXTURE_FEATURES3, 0xffffffff },
		{ DRM_PANFROST_PARAM_NR_CORE_GROUPS, 1 },
		{ DRM_PANFROST_PARAM_THREAD_TLS_ALLOC, 1024 },
	};

	p->value = 0;
	for (size_t i = 0; i < sizeof(g52) / sizeof(g52[0]); i++) {
		if (g52[i].param == p->param) {
			p->value = g52[i].value;
		}
	}
	return 0;
}

/* With the lock held: a handle and a range of GPU addresses for `size` bytes at `address`. */
static uint32_t
nothing_add(void *address, uint64_t size)
{
	uint32_t handle = nothing_nfree != 0 ? nothing_free[--nothing_nfree] : ++nothing_buffers;

	if (handle >= HANDLES) {
		nothing_buffers--;
		return 0;
	}
	maps[handle].address = address;
	maps[handle].size = size;
	maps[handle].gpu = nothing_next;
	nothing_next += (size + 0x1ffffull) & ~0xffffull;       /* a page between two buffers belongs to neither */
	return handle;
}

/*
 * With the lock held: what the GPU writes when a chain is through, "done" in every job's header (the driver looks for
 * it). Mali's job header up to v9: exception status, first incomplete task, fault pointer, type and index, dependencies,
 * and at byte 24 the next job's GPU address.
 */
static void
nothing_done(uint64_t job)
{
	for (unsigned n = 0; job != 0 && n < 100000; n++) {
		uint32_t handle = 1;
		uint8_t *header;

		while (handle <= nothing_buffers && (maps[handle].gpu == 0 || job < maps[handle].gpu ||
		    job + 32 > maps[handle].gpu + maps[handle].size)) {
			handle++;
		}
		if (handle > nothing_buffers || maps[handle].address == NULL) {
			return;
		}
		header = (uint8_t *)maps[handle].address + (job - maps[handle].gpu);
		*(uint32_t *)header = 1;        /* DONE */
		memcpy(&job, header + 24, sizeof(job));
	}
}

static int
nothing_call(unsigned number, void *data)
{
	int error = 0;

	pthread_mutex_lock(&lock);
	switch (number) {
	case NR_GET_PARAM:
		error = nothing_param(data);
		break;
	case NR_CREATE_BO: {
		struct drm_panfrost_create_bo *c = data;
		const uint64_t size = ((uint64_t)c->size + 16383) & ~16383ull;
		void *memory = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);

		c->handle = memory != MAP_FAILED ? nothing_add(memory, size) : 0;
		if (c->handle == 0) {
			if (memory != MAP_FAILED) {
				munmap(memory, size);
			}
			error = ENOMEM;
			break;
		}
		c->offset = maps[c->handle].gpu;
		break;
	}
	case NR_IMPORT_HOST: {
		struct sweet_import *i = data;

		i->handle = nothing_add(NULL, i->size);
		i->offset = i->handle != 0 ? maps[i->handle].gpu : 0;
		error = i->handle != 0 ? 0 : ENOMEM;
		break;
	}
	case NR_GET_BO_OFFSET: {
		struct drm_panfrost_get_bo_offset *o = data;

		if (o->handle == 0 || o->handle >= HANDLES || maps[o->handle].gpu == 0) {
			error = ENOENT;
			break;
		}
		o->offset = maps[o->handle].gpu;
		break;
	}
	case NR_GEM_CLOSE: {
		const uint32_t handle = ((struct drm_gem_close *)data)->handle;

		if (handle == 0 || handle >= HANDLES || maps[handle].gpu == 0) {
			error = ENOENT;
			break;
		}
		if (maps[handle].address != NULL) {
			munmap(maps[handle].address, maps[handle].size);
		}
		maps[handle].address = NULL;
		maps[handle].gpu = 0;
		nothing_free[nothing_nfree++] = handle;
		break;
	}
	case NR_SYNCOBJ_CREATE:
		((struct drm_syncobj_create *)data)->handle = atomic_fetch_add(&nothing_syncobjs, 1) + 1;
		break;
	case NR_SUBMIT:
		nothing_done(((struct drm_panfrost_submit *)data)->jc);
		break;
	case NR_SUBMIT_MANY: {
		struct mm_sweet_submit_many *m = data;

		for (m->queued = 0; m->queued < m->chain_count; m->queued++) {
			nothing_done(((const struct mm_sweet_chain *)(uintptr_t)m->chains)[m->queued].jc);
		}
		break;
	}
	case NR_SYNCOBJ_DESTROY:
	case NR_SYNCOBJ_WAIT:
		break;
	default:
		error = ENOSYS;
	}
	pthread_mutex_unlock(&lock);
	return error;
}

/* ---- the kernel's ---- */

#ifdef __APPLE__
static io_connect_t connection;

static int
kernel_call(unsigned number, void *data, size_t size)
{
	size_t returned = size;

	switch ((uint32_t)IOConnectCallStructMethod(connection, number, data, size, data, &returned)) {
	case 0:
		return 0;
	case 0xe00002bdu:       /* kIOReturnNoMemory */
	case 0xe00002beu:       /* kIOReturnNoResources */
		return ENOMEM;
	case 0xe00002c2u:       /* kIOReturnBadArgument */
		return EINVAL;
	case 0xe00002d6u:       /* kIOReturnTimeout */
		return ETIMEDOUT;
	case 0xe00002d5u:       /* kIOReturnBusy */
		return EBUSY;
	case 0xe00002f0u:       /* kIOReturnNotFound */
		return ENOENT;
	case 0xe00002c7u:       /* kIOReturnUnsupported */
		return ENOSYS;
	default:
		return EIO;
	}
}

static int
kernel_open(void)
{
	struct { uint32_t mode, result; } mode = { 3, 0 };
	io_service_t service = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("SweetMali"));
	kern_return_t kr;

	if (service == 0) {
		fprintf(stderr, "sweet-mmdrm: no SweetMali in the kernel (the GPU did not come up, or sweetmali=0)\n");
		return ENODEV;
	}
	kr = IOServiceOpen(service, mach_task_self(), 0, &connection);
	IOObjectRelease(service);
	if (kr != 0) {
		fprintf(stderr, "sweet-mmdrm: SweetMali does not open: %#x\n", kr);
		connection = 0;
		return EACCES;
	}
	if (kernel_call(NR_MODE, &mode, sizeof(mode)) != 0 || mode.result != 3) {
		fprintf(stderr, "sweet-mmdrm: the kernel gives mode %u, 3 is needed (sweetmaliasync, sweetmaliself)\n", mode.result);
		return ENOTSUP;
	}
	return 0;
}

/* The buffer's address in this process, mapped at the first question. */
static int
kernel_map(uint32_t handle, uint64_t *address)
{
	mach_vm_address_t at = 0;
	mach_vm_size_t size = 0;
	int error = 0;

	if (handle == 0 || handle >= HANDLES) {
		return EINVAL;
	}
	pthread_mutex_lock(&lock);
	if (maps[handle].address == NULL) {
		if (IOConnectMapMemory64(connection, handle, mach_task_self(), &at, &size, MAP_ANYWHERE | MAP_WRITE_COMBINED) != 0) {
			error = ENOMEM;
		} else {
			maps[handle].address = (void *)(uintptr_t)at;
			maps[handle].size = size;
		}
	}
	*address = (uint64_t)(uintptr_t)maps[handle].address;
	pthread_mutex_unlock(&lock);
	return error;
}

/* Before the handle goes back to the kernel, which may give it to another thread's buffer at once. */
static void
kernel_unmap(uint32_t handle)
{
	void *address = NULL;

	if (handle == 0 || handle >= HANDLES) {
		return;
	}
	pthread_mutex_lock(&lock);
	address = maps[handle].address;
	maps[handle].address = NULL;
	pthread_mutex_unlock(&lock);
	if (address != NULL) {
		IOConnectUnmapMemory64(connection, handle, mach_task_self(), (mach_vm_address_t)(uintptr_t)address);
	}
}
#else
static int kernel_call(unsigned number, void *data, size_t size) { (void)number; (void)data; (void)size; return ENODEV; }
static int kernel_open(void) { return ENODEV; }
static int kernel_map(uint32_t handle, uint64_t *address) { (void)handle; (void)address; return ENODEV; }
static void kernel_unmap(uint32_t handle) { (void)handle; }
#endif

/* ---- what the driver calls ---- */

static pthread_once_t opened = PTHREAD_ONCE_INIT;
static int open_error;

static int
boot_arg_nothing(void)
{
#ifdef __APPLE__
	char args[1024] = "";
	size_t length = sizeof(args) - 1;

	return sysctlbyname("kern.bootargs", args, &length, NULL, 0) == 0 && strstr(args, "sweetmali=4") != NULL;
#else
	return 0;
#endif
}

static void
open_once(void)
{
	const char *env = getenv("SWEET_MALI_NOTHING");

	nothing = env != NULL ? env[0] == '1' : boot_arg_nothing();
	if (nothing) {
		fprintf(stderr, "sweet-mmdrm: a made-up Mali-G52: nothing will be drawn\n");
		return;
	}
	open_error = kernel_open();
}

static int
call(unsigned number, void *data, size_t size)
{
	pthread_once(&opened, open_once);
	if (open_error != 0) {
		return open_error;
	}
	return nothing ? nothing_call(number, data) : kernel_call(number, data, size);
}

int
drmOpenWithType(const char *name, const char *busid, int type)
{
	(void)busid;
	(void)type;
	if (name != NULL && strcmp(name, "panfrost") != 0) {
		return fail(ENODEV);
	}
	pthread_once(&opened, open_once);
	if (open_error != 0) {
		return fail(open_error);
	}
	return open("/dev/null", O_RDWR | O_CLOEXEC);   /* a descriptor to give back and close: it means nothing */
}

int
drmIoctl(int fd, unsigned long request, void *arg)
{
	const unsigned number = (unsigned)(request & 0xff);
	int error;

	(void)fd;
	if (number == NR_GEM_CLOSE) {
		return drmCloseBufferHandle(fd, ((struct drm_gem_close *)arg)->handle);
	}
	if (number == NR_MMAP_BO) {
		struct drm_panfrost_mmap_bo *m = arg;

		pthread_once(&opened, open_once);
		if (!nothing) {
			error = open_error != 0 ? open_error : kernel_map(m->handle, (uint64_t *)&m->offset);
		} else {
			error = m->handle != 0 && m->handle < HANDLES && maps[m->handle].address != NULL ? 0 : ENOENT;
			m->offset = error == 0 ? (uint64_t)(uintptr_t)maps[m->handle].address : 0;
		}
		return error == 0 ? 0 : fail(error);
	}
	error = call(number, arg, IOCPARM_LEN(request));
	return error == 0 ? 0 : fail(error);
}

int
drmCloseBufferHandle(int fd, uint32_t handle)
{
	struct drm_gem_close c = { .handle = handle };
	int error;

	(void)fd;
	if (!nothing) {
		kernel_unmap(handle);
	}
	error = call(NR_GEM_CLOSE, &c, sizeof(c));
	return error == 0 ? 0 : fail(error);
}

int
starbite_drm_import_host(int fd, void *address, uint64_t size, uint32_t *handle)
{
	struct sweet_import i = { (uint64_t)(uintptr_t)address, size, 0, 0, 0 };
	const int error = call(NR_IMPORT_HOST, &i, sizeof(i));

	(void)fd;
	if (error != 0) {
		return fail(error);
	}
	*handle = i.handle;
	return 0;
}

int
drmSyncobjCreate(int fd, uint32_t flags, uint32_t *handle)
{
	struct drm_syncobj_create c = { .handle = 0, .flags = flags };
	const int error = call(NR_SYNCOBJ_CREATE, &c, sizeof(c));

	(void)fd;
	if (error != 0) {
		return fail(error);
	}
	*handle = c.handle;
	return 0;
}

int
drmSyncobjDestroy(int fd, uint32_t handle)
{
	struct drm_syncobj_destroy d = { .handle = handle };
	const int error = call(NR_SYNCOBJ_DESTROY, &d, sizeof(d));

	(void)fd;
	return error == 0 ? 0 : fail(error);
}

int
drmSyncobjWait(int fd, uint32_t *handles, unsigned num_handles, int64_t timeout_nsec, unsigned flags, uint32_t *first_signaled)
{
	/* SweetMali's: Linux's structure, with a time from now (10 s at most a call) in the place of the absolute one */
	struct { uint64_t handles; int64_t left; uint32_t count, flags, first, pad; uint64_t deadline; } w;

	(void)fd;
	for (;;) {
		struct timespec ts;
		int64_t now, left = INT64_MAX;
		int error;

		if (timeout_nsec != INT64_MAX) {
			clock_gettime(CLOCK_MONOTONIC, &ts);
			now = (int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec;
			left = timeout_nsec > now ? timeout_nsec - now : 0;
		}
		memset(&w, 0, sizeof(w));
		w.handles = (uint64_t)(uintptr_t)handles;
		w.left = left;
		w.count = num_handles;
		w.flags = flags;
		error = call(NR_SYNCOBJ_WAIT, &w, sizeof(w));
		if (error == 0) {
			if (first_signaled != NULL) {
				*first_signaled = w.first;
			}
			return 0;
		}
		if (error != ETIMEDOUT) {
			return fail(error);
		}
		if (left == 0) {
			return fail(ETIME);
		}
	}
}
