#pragma once
typedef struct fake_mbuf { const unsigned char *data; } *mbuf_t;
static inline int mbuf_copydata(mbuf_t m, unsigned long off, unsigned long n, void *out){ __builtin_memcpy(out, m->data + off, n); return 0; }
