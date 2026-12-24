/*
 * sweet_later.h (ios-sweet, 2026-12-24): a log written by a thread of its own, for programs that draw.
 *
 * Why. Kernel 0224 followed the late pictures of round 91 back to what they waited for: in 24 of its lines the window server's display
 * thread stood in close(), of a line for /var/tmp/sweetair.log. Each line was an open, a write and a close, and HFS gives the blocks a
 * file does not need back when it is closed: a change of the volume, behind whoever is changing it already (up to 46 ms in one picture).
 * Here a line is copied and handed on; the thread opens the file once, writes what has come together, and leaves it open.
 *
 * later_open    a file, by name; it is opened when the first piece for it is written
 * later_write   a piece of it: never waits, never fails. What does not fit in LATER_MOST any more is left out, and the file says so
 * later_stdio   the same as a FILE, for fprintf and ftell (its buffer is handed on when full, or at fflush)
 * later_wait    until all of it is written, at most so many ms: before something reads the files. At exit() that is done here
 *
 * What a program that crashes had just written may be lost: a few ms of it. One copy of all this for each file that includes it.
 */
#ifndef SWEET_LATER_H
#define SWEET_LATER_H

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/semaphore.h>
#include <pthread/qos.h>
#else
#include <semaphore.h>
#endif

#define LATER_MOST (2u << 20)                 /* bytes waiting to be written */
#define LATER_AT_ONCE (64u << 10)
#define LATER_UNUSED __attribute__((unused))

struct later_file {
	char name[128];
	int flags, fd;                          /* the thread's; -1: not opened yet, -2: cannot be */
	mode_t mode;
	void (*before)(void);                   /* called by the thread before it opens the file */
	off_t at;                               /* later_stdio: how long the file is, with what is still to be written */
	atomic_ulong left_out;
};

struct later_piece {
	struct later_piece *next;
	struct later_file *file;
	size_t n;                               /* 0: the file is done with */
	char bytes[];
};

static struct {
	pthread_once_t once;
	_Atomic(struct later_piece *) newest;   /* each names the one before it */
	atomic_size_t waiting;
	atomic_bool runs, ends;
#ifdef __APPLE__
	semaphore_t some;
#else
	sem_t some;
#endif
} later_ = { .once = PTHREAD_ONCE_INIT };

static void
later_put(struct later_file *f, const char *bytes, size_t n)
{
	const unsigned long left_out = atomic_exchange(&f->left_out, 0);

	if (f->fd == -1) {
		if (f->before != NULL) {
			f->before();
		}
		f->fd = open(f->name, f->flags | O_CLOEXEC, f->mode);
		if (f->fd < 0) {
			f->fd = -2;
		} else if (f->mode == 0666) {
			(void)fchmod(f->fd, 0666);      /* (written by programs of root and of others) */
		}
	}
	if (f->fd < 0) {
		return;
	}
	if (left_out != 0) {
		char line[64];
		const int m = snprintf(line, sizeof(line), "[sweet_later] %lu bytes left out here\n", left_out);

		(void)!write(f->fd, line, (size_t)m);
	}
	while (n > 0) {
		const ssize_t m = write(f->fd, bytes, n);

		if (m <= 0) {
			if (m < 0 && errno == EINTR) {
				continue;
			}
			return;
		}
		bytes += m;
		n -= (size_t)m;
	}
}

static void
later_done(struct later_file *f)
{
	if (f->fd >= 0) {
		close(f->fd);
	}
	free(f);
}

/* all that is there now, in the order it came; pieces that follow each other in a file are one write */
static void
later_take(char *room)
{
	struct later_piece *p = atomic_exchange(&later_.newest, NULL), *first = NULL;

	while (p != NULL) {
		struct later_piece *before = p->next;

		p->next = first;
		first = p;
		p = before;
	}
	while (first != NULL) {
		struct later_file *f = first->file;
		size_t have = 0, bytes = 0;

		p = first;
		if (p->n == 0) {
			first = p->next;
			free(p);
			later_done(f);
			continue;
		}
		if (p->next == NULL || p->next->file != f || p->next->n == 0 || p->n + p->next->n > LATER_AT_ONCE) {
			later_put(f, p->bytes, p->n);
			bytes = p->n;
			first = p->next;
			free(p);
		} else {
			while (p != NULL && p->file == f && p->n != 0 && have + p->n <= LATER_AT_ONCE) {
				memcpy(room + have, p->bytes, p->n);
				have += p->n;
				first = p->next;
				free(p);
				p = first;
			}
			later_put(f, room, have);
			bytes = have;
		}
		atomic_fetch_sub(&later_.waiting, bytes);
	}
}

static void *
later_main(void *unused)
{
	char *room = malloc(LATER_AT_ONCE);

	(void)unused;
#ifdef __APPLE__
	pthread_setname_np("sweet-later");
#endif
	while (room != NULL) {
#ifdef __APPLE__
		if (semaphore_wait(later_.some) != KERN_SUCCESS) {
			continue;                       /* (KERN_ABORTED) */
		}
#else
		if (sem_wait(&later_.some) != 0) {
			continue;
		}
#endif
		later_take(room);
	}
	return NULL;
}

/* until everything is in the files, or `ms` have gone; true: it is */
LATER_UNUSED static bool
later_wait(unsigned ms)
{
	for (unsigned i = 0; i < 2 * ms && atomic_load(&later_.waiting) != 0; i++) {
		usleep(500);
	}
	return atomic_load(&later_.waiting) == 0;
}

static void
later_ends(void)
{
	(void)later_wait(2000);
	atomic_store(&later_.ends, true);       /* (what comes after this is written by who writes it) */
}

static void
later_begins(void)
{
	pthread_attr_t attr;
	pthread_t thread;

#ifdef __APPLE__
	if (semaphore_create(mach_task_self(), &later_.some, SYNC_POLICY_FIFO, 0) != KERN_SUCCESS) {
		return;
	}
#else
	if (sem_init(&later_.some, 0, 0) != 0) {
		return;
	}
#endif
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
#ifdef __APPLE__
	(void)pthread_attr_set_qos_class_np(&attr, QOS_CLASS_UTILITY, 0);
#endif
	if (pthread_create(&thread, &attr, later_main, NULL) == 0) {
		atomic_store(&later_.runs, true);
		atexit(later_ends);
	}
	pthread_attr_destroy(&attr);
}

LATER_UNUSED static struct later_file *
later_open(const char *name, int flags, mode_t mode, void (*before)(void))
{
	struct later_file *f = calloc(1, sizeof(*f));

	if (f != NULL) {
		snprintf(f->name, sizeof(f->name), "%s", name);
		f->flags = flags;
		f->fd = -1;
		f->mode = mode;
		f->before = before;
	}
	return f;
}

static void
later_give(struct later_file *f, const void *bytes, size_t n)
{
	struct later_piece *p, *before;

	pthread_once(&later_.once, later_begins);
	if (!atomic_load(&later_.runs) || atomic_load(&later_.ends)) {
		static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;

		pthread_mutex_lock(&one);
		n != 0 ? later_put(f, bytes, n) : later_done(f);
		pthread_mutex_unlock(&one);
		return;
	}
	if (atomic_fetch_add(&later_.waiting, n) + n > LATER_MOST || (p = malloc(sizeof(*p) + n)) == NULL) {
		atomic_fetch_sub(&later_.waiting, n);
		atomic_fetch_add(&f->left_out, n);      /* (nothing for a file to be closed: it stays open) */
		return;
	}
	p->file = f;
	p->n = n;
	if (n != 0) {
		memcpy(p->bytes, bytes, n);
	}
	before = atomic_load(&later_.newest);
	do {
		p->next = before;
	} while (!atomic_compare_exchange_weak(&later_.newest, &before, p));
	/* `p` is the thread's from here on */
	if (before == NULL) {                          /* (else the one before it has been told of, and is not taken yet) */
#ifdef __APPLE__
		semaphore_signal(later_.some);
#else
		sem_post(&later_.some);
#endif
	}
}

LATER_UNUSED static void
later_write(struct later_file *f, const void *bytes, size_t n)
{
	if (f != NULL && n != 0) {
		later_give(f, bytes, n);
	}
}

/* `f` is not used after this */
LATER_UNUSED static void
later_close(struct later_file *f)
{
	if (f != NULL) {
		later_give(f, NULL, 0);
	}
}

#ifdef __APPLE__
static int
later_stdio_write(void *cookie, const char *bytes, int n)
{
	struct later_file *f = cookie;

	if (n > 0) {
		f->at += n;
		later_write(f, bytes, (size_t)n);
	}
	return n;
}

static fpos_t
later_stdio_seek(void *cookie, fpos_t to, int whence)
{
	struct later_file *f = cookie;

	if (to == 0 && whence != SEEK_SET) {
		return f->at;                           /* (ftell) */
	}
	errno = ESPIPE;
	return -1;
}

static int
later_stdio_close(void *cookie)
{
	later_close(cookie);
	return 0;
}

/* "a" goes on with the file, "w" begins it again; `buffer`: how many bytes are handed on at a time */
LATER_UNUSED static FILE *
later_stdio(const char *name, const char *mode, size_t buffer)
{
	struct later_file *f = later_open(name, O_WRONLY | O_CREAT | (mode[0] == 'a' ? O_APPEND : O_TRUNC), 0644, NULL);
	struct stat st;
	FILE *s;

	if (f == NULL) {
		return NULL;
	}
	if (mode[0] == 'a' && stat(name, &st) == 0) {
		f->at = st.st_size;
	}
	s = funopen(f, NULL, later_stdio_write, later_stdio_seek, later_stdio_close);
	if (s == NULL) {
		free(f);
		return NULL;
	}
	(void)setvbuf(s, NULL, _IOFBF, buffer);
	return s;
}
#endif

#endif
