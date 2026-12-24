/* What native-metal's trim.c takes from CoreFoundation: declarations written from Apple's public documentation, for the
 * build on Linux, which has no iOS SDK. */
#ifndef SWEET_COREFOUNDATION_H
#define SWEET_COREFOUNDATION_H

typedef long CFIndex;
typedef const struct __CFString *CFStringRef;
typedef CFStringRef CFNotificationName;
typedef const struct __CFDictionary *CFDictionaryRef;
typedef struct __CFNotificationCenter *CFNotificationCenterRef;
typedef CFIndex CFNotificationSuspensionBehavior;
enum { CFNotificationSuspensionBehaviorDeliverImmediately = 4 };
typedef void (*CFNotificationCallback)(CFNotificationCenterRef center, void *observer, CFNotificationName name,
    const void *object, CFDictionaryRef userInfo);

CFNotificationCenterRef CFNotificationCenterGetLocalCenter(void);
void CFNotificationCenterAddObserver(CFNotificationCenterRef center, const void *observer, CFNotificationCallback callback,
    CFStringRef name, const void *object, CFNotificationSuspensionBehavior behavior);
void CFNotificationCenterRemoveEveryObserver(CFNotificationCenterRef center, const void *observer);

#define CFSTR(text) ((CFStringRef)__builtin___CFStringMakeConstantString("" text ""))

#endif
