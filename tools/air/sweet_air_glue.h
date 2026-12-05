/*
 * air (ios-sweet): included first in every file of HakiOS-MTK's Metal driver and in its compiler library's air_metal.c
 * (tools/air/patch-air.py puts it there; the plug-in gets it with -include).
 *
 * Their kernel answers sysctlbyname("kern.hakios.say"/"kern.hakios.host_keep"/"kern.hakios.bind_cpu") and reads their
 * switches from the boot arguments. Ours has neither: those writes become lines of /var/tmp/sweetair.log, and
 * "kern.bootargs" is the real boot arguments plus the words of /var/sweet/air.args (rwm_finish=1, air_inplace=0, ...).
 * sys/sysctl.h comes first, so its declaration keeps the real name; every call after this point goes to the wrapper.
 */
#ifndef SWEET_AIR_GLUE_H
#define SWEET_AIR_GLUE_H

#include <stddef.h>
#include <sys/types.h>
#include <sys/sysctl.h>

#ifdef __cplusplus
extern "C" {
#endif
int sweet_air_sysctlbyname(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen);
#ifdef __cplusplus
}
#endif

#define sysctlbyname sweet_air_sysctlbyname

#endif
