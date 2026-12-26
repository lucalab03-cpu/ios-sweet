/* webt: a page of our own on 127.0.0.1:8080, opened in Safari after a delay; what the page finds out comes back as /log?text and goes to the console. A test in QEMU only. */
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdarg.h>

static void say(const char *f, ...)
{
	char b[600]; va_list l; va_start(l, f); int n = vsnprintf(b, sizeof b - 1, f, l); va_end(l);
	if (n > (int)sizeof b - 2) n = sizeof b - 2;
	b[n++] = '\n';
	int c = open("/dev/console", O_WRONLY | O_NOCTTY);
	if (c >= 0) { write(c, b, n); close(c); }
	write(1, b, n);
}

static const char page[] =
#include "page.h"
;

static volatile int asked;

static void *serve(void *p)
{
	int s = (int)(long)p, n = 0, k;
	char q[4096];
	while (n < (int)sizeof q - 1 && (k = (int)read(s, q + n, sizeof q - 1 - n)) > 0) { n += k; q[n] = 0; if (strstr(q, "\r\n\r\n")) break; }
	q[n] = 0;
	char *e = strpbrk(q, "\r\n"); if (e) *e = 0;
	const char *body = "", *type = "text/plain";
	if (!strncmp(q, "GET /log?", 9)) { char *h = strstr(q, " HTTP"); if (h) *h = 0; say("WEBT: %s", q + 9); }
	else { say("WEBT: asked: %s", q); if (!strncmp(q, "GET / ", 6)) { asked = 1; body = page; type = "text/html; charset=utf-8"; } }
	char h[256];
	int m = snprintf(h, sizeof h, "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", type, strlen(body));
	write(s, h, m); write(s, body, strlen(body));
	shutdown(s, SHUT_WR); usleep(200000); close(s);
	return 0;
}

static void *opener(void *a)
{
	sleep((unsigned)(long)a);
	void *sbs = dlopen("/System/Library/PrivateFrameworks/SpringBoardServices.framework/SpringBoardServices", RTLD_NOW);
	void *cf = dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_NOW);
	int (*open_url)(void *, int) = sbs ? dlsym(sbs, "SBSOpenSensitiveURLAndUnlock") : 0;
	void *(*str)(void *, const char *, unsigned) = cf ? dlsym(cf, "CFStringCreateWithCString") : 0;
	void *(*url)(void *, void *, void *) = cf ? dlsym(cf, "CFURLCreateWithString") : 0;
	if (!open_url || !str || !url) { say("WEBT: no way to open: %p %p %p", open_url, str, url); return 0; }
	for (int i = 0; i < 12 && !asked; i++) {
		int r = open_url(url(0, str(0, "http://127.0.0.1:8080/", 0x08000100), 0), 1);
		say("WEBT: opened the page: %d", r);
		sleep(60);
	}
	return 0;
}

int main(int c, char **v)
{
	/* started by the package itself (mkdrop.py --run), which waits for its end; a launchd job comes minutes later in QEMU */
	if (fork() > 0) return 0;
	setsid(); signal(SIGHUP, SIG_IGN); chdir("/");
	int s = socket(AF_INET, SOCK_STREAM, 0), on = 1;
	struct sockaddr_in a = { .sin_len = sizeof a, .sin_family = AF_INET, .sin_port = htons(8080), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
	if (bind(s, (void *)&a, sizeof a) || listen(s, 8)) { say("WEBT: no server: %s", strerror(errno)); return 1; }
	say("WEBT: serving, pid %d", getpid());
	pthread_t t; pthread_create(&t, 0, opener, (void *)(long)(c > 1 ? atoi(v[1]) : 270));
	for (;;) {
		int k = accept(s, 0, 0);
		if (k < 0) { say("WEBT: accept: %s", strerror(errno)); sleep(1); continue; }
		pthread_create(&t, 0, serve, (void *)(long)k); pthread_detach(t);
	}
}
