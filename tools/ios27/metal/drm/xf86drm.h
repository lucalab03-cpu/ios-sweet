/*
 * What mali-metal (Scion-Project/scion-kernel, src/drm_gpu.c) takes from libdrm, over the SweetMali service of this
 * port's kernel: sweet.mmdrm.c. Request numbers and structures are Linux's (Mesa's include/drm-uapi/panfrost_drm.h).
 * Not tools/panvk-ios/sweet-drm: that one carries PanVK, its fences as files and its measuring; this has only what one
 * driver that keeps its own buffers and its own cache maintenance needs.
 */
#ifndef SWEET_MM_XF86DRM_H
#define SWEET_MM_XF86DRM_H

#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "drm-uapi/drm.h"

#define DRM_NODE_PRIMARY        0
#define DRM_NODE_RENDER         2
#define DRM_CLOEXEC             O_CLOEXEC
#define DRM_RDWR                O_RDWR

int drmOpenWithType(const char *name, const char *busid, int type);
/* MMAP_BO answers the address the buffer is mapped at in this process (drm_gpu.c's MM_DRM_MMAP_IS_ADDRESS). */
int drmIoctl(int fd, unsigned long request, void *arg);
int drmCloseBufferHandle(int fd, uint32_t handle);

/* Declared for Mesa's pan_kmod.h (an inline function nothing here calls); there is no such thing on iOS. */
int drmPrimeHandleToFD(int fd, uint32_t handle, uint32_t flags, int *prime_fd);
int drmPrimeFDToHandle(int fd, int prime_fd, uint32_t *handle);

/* The kernel's syncobjs: signalled when the chain they were given to ends. */
int drmSyncobjCreate(int fd, uint32_t flags, uint32_t *handle);
int drmSyncobjDestroy(int fd, uint32_t handle);
/* timeout_nsec: absolute, CLOCK_MONOTONIC. 0, or -1 with errno (ETIME when the time ran out). */
int drmSyncobjWait(int fd, uint32_t *handles, unsigned num_handles, int64_t timeout_nsec, unsigned flags,
    uint32_t *first_signaled);

/* The caller's whole 16 KiB pages as a buffer of the GPU's (SweetMali's IMPORT_HOST); the caller keeps its mapping. */
int starbite_drm_import_host(int fd, void *address, uint64_t size, uint32_t *handle);

#endif
