/* The few calls of IOSurface the driver makes, for the build on Linux (build.sh): Apple's header is not there. */
#ifndef SWEET_IOSURFACEREF_H
#define SWEET_IOSURFACEREF_H
#include <stddef.h>
#include <stdint.h>

typedef struct __IOSurface *IOSurfaceRef;
typedef uint32_t IOSurfaceID;

extern void CFRelease(const void *cf);
extern IOSurfaceRef IOSurfaceLookup(IOSurfaceID csid);
extern IOSurfaceID IOSurfaceGetID(IOSurfaceRef buffer);
extern size_t IOSurfaceGetAllocSize(IOSurfaceRef buffer);
extern size_t IOSurfaceGetWidth(IOSurfaceRef buffer);
extern size_t IOSurfaceGetHeight(IOSurfaceRef buffer);
extern size_t IOSurfaceGetBytesPerRow(IOSurfaceRef buffer);
extern uint32_t IOSurfaceGetPixelFormat(IOSurfaceRef buffer);
extern size_t IOSurfaceGetPlaneCount(IOSurfaceRef buffer);
extern void *IOSurfaceGetBaseAddress(IOSurfaceRef buffer);
#endif
