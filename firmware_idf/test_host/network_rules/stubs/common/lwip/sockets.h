// lwIP's socket names on the computer's own headers; the calls end in sim/sockets.cpp.
#pragma once
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
static inline int lwip_ioctl(int fd, unsigned long what, void* arg) { return ioctl(fd, what, arg); }
static inline int lwip_connect(int fd, const struct sockaddr* to, socklen_t n) { return connect(fd, to, n); }
static inline const char* inet_ntoa_r(struct in_addr a, char* out, int size) { return inet_ntop(AF_INET, &a, out, size); }
