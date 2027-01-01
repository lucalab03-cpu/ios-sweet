#pragma once
#define _GNU_SOURCE
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#define EAUTH 80
#include <time.h>
#include <unistd.h>
#include <sys/types.h>
typedef uintptr_t vm_offset_t; typedef size_t vm_size_t; typedef int kern_return_t; typedef void *thread_t; typedef int wait_result_t; typedef void *event_t; typedef int errno_t;
#define KERN_SUCCESS 0
#define __printflike(a,b) __attribute__((format(printf,a,b)))
#define __unused __attribute__((unused))
#define NSEC_PER_MSEC 1000000ull
#define NSEC_PER_SEC 1000000000ull
#define NSEC_PER_USEC 1000ull
#define LCK_GRP_DECLARE(n,s) int n __attribute__((unused))
typedef struct { pthread_mutex_t m; pthread_cond_t c; } lck_mtx_t;
#define LCK_MTX_DECLARE(n,g) lck_mtx_t n = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER }
#define lck_mtx_lock(l) pthread_mutex_lock(&(l)->m)
#define lck_mtx_unlock(l) pthread_mutex_unlock(&(l)->m)
#define lck_mtx_try_lock(l) (pthread_mutex_trylock(&(l)->m) == 0)
#define LCK_SLEEP_DEFAULT 0
#define THREAD_UNINT 0
static pthread_cond_t sim_wake = PTHREAD_COND_INITIALIZER;
#define lck_mtx_sleep(l,a,e,w) pthread_cond_wait(&sim_wake, &(l)->m)
#define thread_wakeup(e) pthread_cond_broadcast(&sim_wake)
static inline uint64_t mach_absolute_time(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*NSEC_PER_SEC+t.tv_nsec; }
static inline void absolutetime_to_nanoseconds(uint64_t a, uint64_t *n){ *n=a; }
static inline void delay_for_interval(unsigned n, uint64_t scale){ usleep((useconds_t)(n*scale/1000)); }
#define kalloc_data(n,f) calloc(1,n)
#define kfree_data(p,n) free(p)
#define Z_WAITOK 0
#define Z_ZERO 0
struct kt { void (*f)(void*,wait_result_t); void *p; };
static void *kt_run(void *a){ struct kt k=*(struct kt*)a; free(a); k.f(k.p,0); return NULL; }
static inline int kernel_thread_start(void (*f)(void*,wait_result_t), void *p, thread_t *t){ pthread_t h; struct kt *k=malloc(sizeof*k); k->f=f;k->p=p; *t=NULL; return pthread_create(&h,NULL,kt_run,k); }
#define thread_set_thread_name(t,n) (void)0
#define thread_deallocate(t) (void)0
static inline bool PE_parse_boot_argn(const char*n,void*p,int s){ return false; }
static inline void read_random(void*p,unsigned n){ memset(p,7,n); }
size_t strlcat(char*,const char*,size_t);
