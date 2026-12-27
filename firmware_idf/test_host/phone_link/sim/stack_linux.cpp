#include "stack.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/sockios.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <stdarg.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

#include <map>
#include <random>

namespace Stack {
const char* const kName = "Linux";
const char* const kPhone = "127.0.0.1";
const char* const kNobody = "127.0.0.1";         // tests use a listening socket with a full queue here
Sim::Task* device = nullptr;
Count count;
std::function<ssize_t(int, const void*, size_t)> onSend;
std::function<ssize_t(int, size_t)> onRecv;
std::function<int(uint32_t)> onSelect;
std::function<int()> onSocket, onConnect;
int sendBuffer = 0;
uint32_t lookupMs = 0;
Air air;

namespace {
std::mt19937 rng(1);
std::map<int, int> files;                        // open sockets -> bytes that were stuck at the last look
bool closing = false;                            // a FIN or RST may be under way

// The kernel delivers over the loopback at once, but not by contract: before virtual time moves on, give it
// real time while sent bytes have not arrived (unless they are stuck because nobody reads them).
void settle(uint32_t) {
  for (int tries = 0; tries < 200; tries++) {
    bool moving = false;
    for (auto& [fd, stuck] : files) {
      int n = 0;
      if (ioctl(fd, SIOCOUTQ, &n) || n == 0) { stuck = 0; continue; }
      if (n == stuck) continue;
      moving = true;
      if (tries > 20) stuck = n;
    }
    if (!moving && !closing) return;
    closing = false;
    timespec t = {0, 50000};                     // real time
    nanosleep(&t, nullptr);
  }
}
bool mine() { return device && Sim::self() == device; }
}  // namespace

void begin() { Sim::beforeJump = settle; }
void seed(uint32_t s) { rng.seed(s); }
int openFiles() { return files.size(); }
int remembered() { return 0; }
void setRoute(bool) {}
}  // namespace Stack

using namespace Stack;
extern "C" {
uint32_t esp_random() { return rng(); }

#define REAL(f) __real_##f
#define WRAP(f) __wrap_##f
int REAL(socket)(int, int, int);
int REAL(accept)(int, sockaddr*, socklen_t*);
int REAL(connect)(int, const sockaddr*, socklen_t);
int REAL(shutdown)(int, int);
int REAL(close)(int);
ssize_t REAL(send)(int, const void*, size_t, int);
ssize_t REAL(recv)(int, void*, size_t, int);
int REAL(select)(int, fd_set*, fd_set*, fd_set*, timeval*);

int WRAP(socket)(int d, int t, int p) {
  if (mine()) {
    count.sockets++;
    int e = onSocket ? onSocket() : kPass;
    if (e != kPass) { errno = -e; return -1; }
  }
  int fd = REAL(socket)(d, t, p);
  if (fd < 0) return fd;
  files[fd] = 0;
  if (mine() && sendBuffer) setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sendBuffer, sizeof(sendBuffer));
  return fd;
}
int WRAP(accept)(int s, sockaddr* a, socklen_t* n) {
  int fd = REAL(accept)(s, a, n);
  if (fd >= 0) files[fd] = 0;
  return fd;
}
int WRAP(connect)(int s, const sockaddr* a, socklen_t n) {
  if (mine()) {
    count.connects++;
    int e = onConnect ? onConnect() : kPass;
    if (e != kPass) { errno = -e; return -1; }
  }
  return REAL(connect)(s, a, n);
}
int WRAP(shutdown)(int s, int how) {
  if (mine()) count.shutdowns++;
  closing = true;
  return REAL(shutdown)(s, how);
}
int WRAP(close)(int s) {
  if (!files.erase(s)) return REAL(close)(s);
  if (mine()) count.closes++;
  closing = true;
  return REAL(close)(s);
}
ssize_t WRAP(send)(int s, const void* d, size_t n, int f) {
  if (mine()) {
    count.sends++;
    ssize_t k = onSend ? onSend(s, d, n) : kPass;
    if (k != kPass) {
      if (k < 0) { errno = -k; return -1; }
      n = k;
      if (!n) return 0;
    }
  }
  return REAL(send)(s, d, n, f);
}
ssize_t WRAP(recv)(int s, void* d, size_t n, int f) {
  if (mine()) {
    count.recvs++;
    ssize_t k = onRecv ? onRecv(s, n) : kPass;
    if (k != kPass) {
      if (k < 0) { errno = -k; return -1; }
      n = k;
    }
  }
  return REAL(recv)(s, d, n, f);
}
int WRAP(select)(int n, fd_set* r, fd_set* w, fd_set* e, timeval* t) {
  if (!mine()) return REAL(select)(n, r, w, e, t);
  count.selects++;
  uint32_t t0 = Sim::now(), ms = t->tv_sec * 1000 + t->tv_usec / 1000;
  int k = onSelect ? onSelect(ms) : kPass;
  if (k < 0 && k != kPass) { errno = -k; return -1; }
  if (k >= 0) { if (!k) FD_ZERO(w); return k; }
  fd_set asked = *w;                             // the client only ever waits for room to write
  for (;;) {
    timeval none = {};
    *w = asked;
    k = REAL(select)(n, r, w, e, &none);
    if (k || Sim::now() - t0 >= ms) return k;
    Sim::sleep(1);
  }
}
}  // extern "C"

extern "C" int __wrap_usleep(useconds_t us) { Sim::sleep((us + 999) / 1000); return 0; }

// "localhost..." is this computer, everything else unknown: the tests must not ask a name server on the network.
extern "C" int __real_getaddrinfo(const char*, const char*, const addrinfo*, addrinfo**);
extern "C" int __wrap_getaddrinfo(const char* host, const char* service, const addrinfo* hints, addrinfo** found) {
  if (lookupMs) Sim::sleep(lookupMs);
  return strncmp(host, "localhost", 9) ? EAI_NONAME : __real_getaddrinfo("127.0.0.1", service, hints, found);
}

void Stack::reset(int fd) {
  linger now = {1, 0};
  setsockopt(fd, SOL_SOCKET, SO_LINGER, &now, sizeof(now));
  close(fd);
}
