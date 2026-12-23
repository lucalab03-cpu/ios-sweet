/*
 * What sweetsbar.c takes from CoreFoundation and CoreGraphics' geometry, declared here so that it can be built on Linux
 * without an iOS SDK (build.sh). Public calls, written from their documentation.
 */
#pragma once
#include <stdint.h>
#include <sys/types.h>

typedef const void *CFTypeRef;
typedef const struct __CFAllocator *CFAllocatorRef;
typedef const struct __CFString *CFStringRef;
typedef uint32_t CFStringEncoding;
typedef double CGFloat;
struct CGPoint { CGFloat x, y; };
struct CGSize { CGFloat width, height; };
struct CGRect { struct CGPoint origin; struct CGSize size; };
typedef struct CGPoint CGPoint;
typedef struct CGSize CGSize;
typedef struct CGRect CGRect;
#define kCFStringEncodingUTF8 0x08000100u

extern const CFAllocatorRef kCFAllocatorDefault;
CFStringRef CFStringCreateWithCString(CFAllocatorRef allocator, const char *text, CFStringEncoding encoding);
void CFRelease(CFTypeRef object);
