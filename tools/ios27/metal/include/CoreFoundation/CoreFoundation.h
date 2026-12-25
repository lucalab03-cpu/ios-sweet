/* What native-metal's trim.c and mali-metal's panel.c take from CoreFoundation: declarations written from Apple's public documentation, for the
 * build on Linux, which has no iOS SDK. */
#ifndef SWEET_COREFOUNDATION_H
#define SWEET_COREFOUNDATION_H

typedef long CFIndex;
typedef const struct __CFString *CFStringRef;
typedef CFStringRef CFNotificationName;
typedef const struct __CFDictionary *CFDictionaryRef;
typedef const struct __CFNumber *CFNumberRef;
typedef const struct __CFAllocator *CFAllocatorRef;
typedef CFIndex CFNumberType;
enum { kCFNumberSInt32Type = 3 };
typedef struct CFDictionaryKeyCallBacks CFDictionaryKeyCallBacks;       /* (only their addresses are taken) */
typedef struct CFDictionaryValueCallBacks CFDictionaryValueCallBacks;
extern const CFDictionaryKeyCallBacks kCFTypeDictionaryKeyCallBacks;
extern const CFDictionaryValueCallBacks kCFTypeDictionaryValueCallBacks;
typedef struct __CFNotificationCenter *CFNotificationCenterRef;
typedef CFIndex CFNotificationSuspensionBehavior;
enum { CFNotificationSuspensionBehaviorDeliverImmediately = 4 };
typedef void (*CFNotificationCallback)(CFNotificationCenterRef center, void *observer, CFNotificationName name,
    const void *object, CFDictionaryRef userInfo);

CFNotificationCenterRef CFNotificationCenterGetLocalCenter(void);
void CFNotificationCenterAddObserver(CFNotificationCenterRef center, const void *observer, CFNotificationCallback callback,
    CFStringRef name, const void *object, CFNotificationSuspensionBehavior behavior);
void CFNotificationCenterRemoveEveryObserver(CFNotificationCenterRef center, const void *observer);

CFNumberRef CFNumberCreate(CFAllocatorRef allocator, CFNumberType type, const void *value);
CFDictionaryRef CFDictionaryCreate(CFAllocatorRef allocator, const void **keys, const void **values, CFIndex count,
    const CFDictionaryKeyCallBacks *key_calls, const CFDictionaryValueCallBacks *value_calls);
void CFRelease(const void *object);

#define CFSTR(text) ((CFStringRef)__builtin___CFStringMakeConstantString("" text ""))

#endif
