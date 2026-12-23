/*
 * What sweetsbar.c and sweetexc.c take from CoreFoundation and CoreGraphics' geometry, declared here so that it can be built on Linux
 * without an iOS SDK (build.sh). Public calls, written from their documentation.
 */
#pragma once
#include <stdint.h>
#include <sys/types.h>

typedef const void *CFTypeRef;
typedef const struct __CFAllocator *CFAllocatorRef;
typedef const struct __CFString *CFStringRef;
typedef const struct __CFDictionary *CFDictionaryRef;
typedef const struct __CFArray *CFArrayRef;
typedef const struct __CFError *CFErrorRef;
typedef unsigned char Boolean;
typedef uint32_t CFStringEncoding;
typedef unsigned long CFTypeID;
typedef long CFIndex;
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
CFTypeID CFGetTypeID(CFTypeRef object);
CFTypeID CFDictionaryGetTypeID(void);
CFIndex CFDictionaryGetCount(CFDictionaryRef dictionary);
void CFDictionaryGetKeysAndValues(CFDictionaryRef dictionary, const void **keys, const void **values);
Boolean CFEqual(CFTypeRef one, CFTypeRef other);
CFTypeID CFArrayGetTypeID(void);
CFIndex CFArrayGetCount(CFArrayRef array);
const void *CFArrayGetValueAtIndex(CFArrayRef array, CFIndex index);
