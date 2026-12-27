// As on the chip (ESP-IDF's newlib): 64 descriptors, the sockets are the last ones (56..63 with 8 sockets).
#pragma once
#include <bits/types/struct_timeval.h>
#include <bits/types/struct_timespec.h>
#include <bits/types/sigset_t.h>
#undef FD_SETSIZE
#define FD_SETSIZE 64
#define NFDBITS 32
typedef struct { unsigned fds_bits[FD_SETSIZE / NFDBITS]; } fd_set;
#define __FD_SAFE_SET(n, code) do { if ((unsigned)(n) < FD_SETSIZE) { code; } } while (0)
#define __FD_SAFE_GET(n, code) (((unsigned)(n) < FD_SETSIZE) ? (code) : 0)
#define FD_SET(n, p) __FD_SAFE_SET(n, ((p)->fds_bits[(n) / NFDBITS] |= (1u << ((n) % NFDBITS))))
#define FD_CLR(n, p) __FD_SAFE_SET(n, ((p)->fds_bits[(n) / NFDBITS] &= ~(1u << ((n) % NFDBITS))))
#define FD_ISSET(n, p) __FD_SAFE_GET(n, ((p)->fds_bits[(n) / NFDBITS] & (1u << ((n) % NFDBITS))))
#define FD_ZERO(p) __builtin_memset((p), 0, sizeof(*(p)))
#ifdef __cplusplus
extern "C"
#endif
int select(int n, fd_set* r, fd_set* w, fd_set* e, struct timeval* t);
