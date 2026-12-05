/*
 * air (ios-sweet): what HakiOS-MTK's compiler library (air_metal.c, inside libsweet-air.dylib) needs from our side.
 *
 * - panfrost's submit/compile counters that rwa_submit_profile reads. Their panfrost-darwin.patch defines them in pan_job.c
 *   and counts there; we take only their panfrost-hakios-perf.patch, whose pan_shader.c counts variant compiles, so the
 *   others stay 0.
 * - sweet_air_surface_fd: an IOSurface's own pages as a buffer the GPU can use (SweetMali IMPORT_HOST through the drm
 *   shim), for rwa_texture_from_surface -- where their kernel looked the surface up by its ID (kHakiosSurface), ours is
 *   given the pages, as libOSMesa's osmesa_surface_resource() does. The pages are cleaned and invalidated once here: what
 *   the processor wrote reaches memory before the GPU reads it, and nothing stale is left in the caches to be read back
 *   over what the GPU draws.
 */
#include <stddef.h>
#include <stdint.h>

typedef struct __IOSurface *SweetAirSurfaceRef;
extern SweetAirSurfaceRef IOSurfaceLookup(uint32_t csid);
extern void *IOSurfaceGetBaseAddress(SweetAirSurfaceRef buffer);
extern size_t IOSurfaceGetAllocSize(SweetAirSurfaceRef buffer);
extern void CFRelease(const void *cf);

int sweet_drm_import_host(void *address, uint64_t size);

uint64_t hakios_pan_submit_ns, hakios_pan_submits, hakios_pan_blend_compiles;
uint64_t hakios_pan_variant_compiles, hakios_pan_variant_ns;

int sweet_air_surface_fd(uint32_t surface, uint64_t *size_out);

static void sweet_air_clean(void *start, size_t len)
{
	uintptr_t a = (uintptr_t)start & ~(uintptr_t)63, end = (uintptr_t)start + len;

	for (; a < end; a += 64)
		__asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
	__asm__ volatile("dsb sy" ::: "memory");
}

int sweet_air_surface_fd(uint32_t surface, uint64_t *size_out)
{
	SweetAirSurfaceRef s = IOSurfaceLookup(surface);
	int fd = -1;

	if (s == NULL)
		return -1;
	void *base = IOSurfaceGetBaseAddress(s);
	size_t size = (IOSurfaceGetAllocSize(s) + 16383) & ~(size_t)16383;

	if (base != NULL && ((uintptr_t)base & 16383) == 0 && size > 0) {
		sweet_air_clean(base, size);
		fd = sweet_drm_import_host(base, size);
		if (fd >= 0 && size_out != NULL)
			*size_out = size;
	}
	CFRelease(s);
	return fd;
}
