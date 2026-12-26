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
	dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices", RTLD_NOW);
	void *(*cls)(const char *) = dlsym(RTLD_DEFAULT, "objc_getClass"), *(*sel)(const char *) = dlsym(RTLD_DEFAULT, "sel_registerName"), *send = dlsym(RTLD_DEFAULT, "objc_msgSend");
	if (!cls || !sel || !send) { say("WEBT: no way to open"); return 0; }
	void *(*s0)(void *, void *) = send, *(*s1)(void *, void *, const void *) = send;
	signed char (*open_url)(void *, void *, void *, void *, void **) = send;
	void *text = s1(cls("NSString"), sel("stringWithUTF8String:"), "http://127.0.0.1:8080/");
	void *url = s1(cls("NSURL"), sel("URLWithString:"), text), *ls = s0(cls("LSApplicationWorkspace"), sel("defaultWorkspace"));
	void *yes = ((void *(*)(void *, void *, int))send)(cls("NSNumber"), sel("numberWithBool:"), 1);
	void *how = ((void *(*)(void *, void *, void *, void *))send)(cls("NSDictionary"), sel("dictionaryWithObject:forKey:"), yes, s1(cls("NSString"), sel("stringWithUTF8String:"), "__UnlockDevice"));
	for (int i = 0; i < 12 && !asked; i++) {
		void *error = 0;
		int ok = open_url(ls, sel("openSensitiveURL:withOptions:error:"), url, how, &error);
		void *why = error ? s0(error, sel("description")) : 0;
		say("WEBT: opened the page: %d %s", ok, why ? ((const char *(*)(void *, void *))send)(why, sel("UTF8String")) : "");
		sleep(ok ? 60 : 20);
	}
	return 0;
}

int main(int c, char **v)
{
	/* a launchd job of the user "mobile" (AbandonProcessGroup): FrontBoard refuses what a program outside the user's session asks (the package's own --run) */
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
