// The socket calls of both firmwares (and of their libraries), on the scripted phones. Defined in the program
// itself, so they take the place of the computer's own; anything that isn't one of our sockets goes on to the
// system. What each call returns follows lwIP (api/sockets.c, core/tcp*.c) with the settings of the firmware.
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

#include "kernel.h"
#include "log.h"
#include "net_model.h"
#include "world.h"

namespace {

constexpr int kFirstFd = 700, kMaxFds = 32;
constexpr size_t kSendBuffer = 5744, kLowWater = 2881;      // writable again when this much is free
#ifdef OLD_FIRMWARE
constexpr uint32_t kCallAgainMs = 3000;                     // CONFIG_LWIP_TCP_RTO_TIME of the Arduino core
#else
constexpr uint32_t kCallAgainMs = 1500;                     // and of sdkconfig.defaults
#endif

struct Datagram { std::string bytes, ip; int port; };
struct Sock {
  bool used = false, udp = false, nonblock = false;
  Tcp* tcp = nullptr;
  int port = 0;
  std::deque<Datagram> in;
};
Sock socks[kMaxFds];
std::vector<Tcp*> all;                                      // every connection of this run (never freed)

Sock* get(int fd) { return fd >= kFirstFd && fd < kFirstFd + kMaxFds ? &socks[fd - kFirstFd] : nullptr; }
Sock* mine(int fd, const char* call) {
  Sock* s = get(fd);
  if (s && !s->used) { logLine("X", "%s on a closed socket (task %s)", call, sim::taskName()); errno = EBADF; }
  return s && s->used ? s : nullptr;
}
int fail(int e) { errno = e; return -1; }

bool path(const Tcp* c) {                                   // does a packet get through right now?
  const Ap* a = joinedAp();
  return a && onAir() && c->phone && c->phone->on && !c->phone->quiet && c->phone->net == a->ssid && c->phone->ip == c->ip;
}
uint64_t us(int ms) { return (uint64_t)ms * 1000; }

// ---- keychain -> phone
void pumpUp(Tcp* c);
void acked(Tcp* c, size_t n) {
  sim::after(us(c->phone->downMs + (backgroundScan() ? 200 : 0)), [c, n] {
    c->unacked -= std::min(c->unacked, n);
    sim::wake(c);
  });
}
void arriveUp(Tcp* c, const Tcp::Piece& p) {
  if (!c->server || c->epoch != c->phone->epoch) {          // the phone knows nothing of it: "go away"
    if (!p.rst && !p.fin) tcpFromPhone(c, "", false, true);
    return;
  }
  if (!p.bytes.empty()) { acked(c, p.bytes.size()); serverData(c, p.bytes); }
  if ((p.fin || p.rst) && c->server) serverFin(c, p.rst);
}
void pumpUp(Tcp* c) {
  if (c->upBusy || c->up.empty()) return;
  if (!c->phone) return;
  if (path(c)) {
    c->upTries = 0;
    int ms = c->phone->upMs + (backgroundScan() ? 100 : 0);
    if (c->phone->slowMs) {                                 // one full packet at a time
      ms = c->phone->slowMs;
      c->upBusy = true;
      Tcp::Piece p;
      while (!c->up.empty() && !p.fin && !p.rst && p.bytes.size() < 1440) {
        Tcp::Piece& next = c->up.front();
        size_t take = std::min(next.bytes.size(), 1440 - p.bytes.size());
        p.bytes.append(next.bytes, 0, take);
        next.bytes.erase(0, take);
        if (!next.bytes.empty()) break;
        p.fin = next.fin;
        p.rst = next.rst;
        c->up.pop_front();
      }
      sim::after(us(ms), [c, p] { c->upBusy = false; arriveUp(c, p); pumpUp(c); });
      return;
    }
    while (!c->up.empty()) {
      Tcp::Piece p = std::move(c->up.front());
      c->up.pop_front();
      sim::after(us(ms), [c, p] { arriveUp(c, p); });
    }
    return;
  }
  if (c->upTries >= 12) { tcpDie(c, ECONNABORTED); c->up.clear(); return; }
  c->upBusy = true;
  sim::after(us(1500) << std::min(c->upTries++, 6), [c] { c->upBusy = false; if (c->state != Tcp::Dead || c->given) pumpUp(c); });
}
void sendUp(Tcp* c, std::string bytes, bool fin, bool rst = false) {
  c->up.push_back({std::move(bytes), fin, rst});
  pumpUp(c);
}

// ---- phone -> keychain
void arriveDown(Tcp* c, const Tcp::Piece& p) {
  if (c->state == Tcp::Dead) return;
  if (p.rst) { tcpDie(c, ECONNRESET); return; }
  if (c->given) {                                           // the firmware has closed its end
    if (!p.bytes.empty() && c->server) serverFin(c, true);
    return;
  }
  c->rx += p.bytes;
  if (p.fin) c->rxFin = true;
  sim::wake(c);
}
void pumpDown(Tcp* c) {
  if (c->downBusy || c->down.empty()) return;
  if (path(c)) {
    c->downTries = 0;
    int ms = c->phone->downMs + (backgroundScan() ? 200 : 0);
    while (!c->down.empty()) {
      Tcp::Piece p = std::move(c->down.front());
      c->down.pop_front();
      sim::after(us(ms), [c, p] { arriveDown(c, p); });
    }
    return;
  }
  if (c->downTries >= 15) { c->down.clear(); return; }
  c->downBusy = true;
  sim::after(us(200) << std::min(c->downTries++, 9), [c] { c->downBusy = false; if (c->state != Tcp::Dead) pumpDown(c); });
}

// ---- calling
void call(Tcp* c, int tries) {
  if (c->state != Tcp::Calling || c->given) return;
  const Ap* a = joinedAp();
  if (a && onAir()) {
    Phone* p = world.phoneAt(a->ssid, c->ip);
    int rtt = p ? p->upMs + p->downMs : 8;
    if (p && !p->quiet && (p->server == Phone::Listen || p->server == Phone::Hang)) {
      sim::after(us(rtt), [c, p] {
        if (c->state != Tcp::Calling || c->given) return;
        if (!p->on || (p->server != Phone::Listen && p->server != Phone::Hang)) return;
        c->phone = p;
        c->epoch = p->epoch;
        c->state = Tcp::Open;
        logLine("T", "open %s", c->ip.c_str());
        serverAccepted(c, p);
        sim::wake(c);
      });
      return;
    }
    if ((p && !p->quiet && p->server == Phone::Refuse) || (!p && c->ip == a->addr(a->gw) && a->gwRefuses)) {
      sim::after(us(rtt), [c] { if (c->state == Tcp::Calling && !c->given) { logLine("T", "refused %s", c->ip.c_str()); tcpDie(c, ECONNRESET); } });
      return;
    }
  }
  if (tries < 11) sim::after(us(kCallAgainMs), [c, tries] { call(c, tries + 1); });
}

bool readable(Sock* s) {
  if (s->udp) return !s->in.empty();
  return !s->tcp->rx.empty() || s->tcp->rxFin || s->tcp->state == Tcp::Dead;
}
bool writable(Sock* s) {
  if (s->udp) return true;
  Tcp* c = s->tcp;
  return c->state == Tcp::Dead || (c->state == Tcp::Open && kSendBuffer - c->unacked >= kLowWater);
}
int deadError(Tcp* c) { int e = c->err; c->err = ENOTCONN; return e ? e : ENOTCONN; }

}  // namespace

void tcpFromPhone(Tcp* c, const std::string& bytes, bool fin, bool rst) {
  c->down.push_back({bytes, fin, rst});
  pumpDown(c);
}
void tcpDie(Tcp* c, int err) {
  if (c->state == Tcp::Dead) return;
  c->state = Tcp::Dead;
  c->err = err;
  sim::wake(c);
}
void socketsNetifDown() {
  for (Tcp* c : all) if (c->state == Tcp::Calling || c->state == Tcp::Open) { tcpDie(c, ECONNABORTED); c->up.clear(); }
}
int socketsOpen() { int n = 0; for (Sock& s : socks) n += s.used; return n; }

// An answer to a discovery question, or any other UDP packet for us.
void udpToKeychain(const std::string& bytes, const std::string& ip, int port) {
  for (Sock& s : socks) if (s.used && s.udp && s.port == port && s.in.size() < 6) { s.in.push_back({bytes, ip, 8766}); sim::wake(&s); return; }
}

// ---------------------------------------------------------------- the calls
extern "C" {

int socket(int domain, int type, int proto) {
  if (domain != AF_INET || !sim::inTask()) return syscall(SYS_socket, domain, type, proto);
  if (socketsOpen() >= world.maxSockets) { logLine("X", "no free socket (task %s)", sim::taskName()); return fail(ENFILE); }
  for (int i = 0; i < kMaxFds; i++) {
    if (socks[i].used) continue;
    socks[i] = Sock();
    socks[i].used = true;
    socks[i].udp = type == SOCK_DGRAM;
    if (!socks[i].udp) { socks[i].tcp = new Tcp; all.push_back(socks[i].tcp); }
    return kFirstFd + i;
  }
  return fail(ENFILE);
}

int close(int fd) {
  if (!get(fd)) return syscall(SYS_close, fd);
  Sock* s = mine(fd, "close");
  if (!s) return -1;
  if (Tcp* c = s->tcp) {
    if (c->state == Tcp::Open && !c->finSent) { c->finSent = true; sendUp(c, "", c->rx.empty(), !c->rx.empty()); }
    c->given = true;
  }
  *s = Sock();
  if (world.closeUs) sim::burn(world.closeUs);
  return 0;
}

int shutdown(int fd, int how) {
  if (!get(fd)) return syscall(SYS_shutdown, fd, how);
  Sock* s = mine(fd, "shutdown");
  if (!s) return -1;
  if (s->tcp->state != Tcp::Open) return fail(ENOTCONN);
  if (!s->tcp->finSent) { s->tcp->finSent = true; sendUp(s->tcp, "", true); }
  return 0;
}

int bind(int fd, const sockaddr* a, socklen_t n) {
  if (!get(fd)) return syscall(SYS_bind, fd, a, n);
  Sock* s = mine(fd, "bind");
  if (!s) return -1;
  int port = ntohs(((const sockaddr_in*)a)->sin_port);
  for (Sock& o : socks) if (o.used && o.udp && o.port == port) { logLine("X", "port %d is taken", port); return fail(EADDRINUSE); }
  s->port = port;
  return 0;
}

int connect(int fd, const sockaddr* a, socklen_t n) {
  if (!get(fd)) return syscall(SYS_connect, fd, a, n);
  Sock* s = mine(fd, "connect");
  if (!s) return -1;
  sim::check(s->nonblock, "connect on a blocking socket");
  const sockaddr_in* to = (const sockaddr_in*)a;
  Tcp* c = s->tcp;
  c->ip = inet_ntoa(to->sin_addr);
  c->port = ntohs(to->sin_port);
  logLine("T", "call %s:%d", c->ip.c_str(), c->port);
  if (!joinedAp()) return fail(EHOSTUNREACH);
  c->state = Tcp::Calling;
  call(c, 0);
  return fail(EINPROGRESS);
}

int select(int n, fd_set* r, fd_set* w, fd_set* e, timeval* tv) {
  bool ours = false;
  for (int fd = kFirstFd; fd < n && fd < kFirstFd + kMaxFds; fd++) ours |= (r && FD_ISSET(fd, r)) || (w && FD_ISSET(fd, w)) || (e && FD_ISSET(fd, e));
  if (!ours) return syscall(SYS_select, n, r, w, e, tv);
  uint64_t until = tv ? sim::now + (uint64_t)tv->tv_sec * 1'000'000 + tv->tv_usec : sim::kForever;
  fd_set r0, w0;
  FD_ZERO(&r0);
  FD_ZERO(&w0);
  if (r) r0 = *r;
  if (w) w0 = *w;
  for (;;) {
    int ready = 0;
    const void* on = nullptr;
    if (r) FD_ZERO(r);
    if (w) FD_ZERO(w);
    if (e) FD_ZERO(e);
    for (int fd = kFirstFd; fd < n && fd < kFirstFd + kMaxFds; fd++) {
      bool ri = FD_ISSET(fd, &r0), wi = FD_ISSET(fd, &w0);
      if (!ri && !wi) continue;
      Sock* s = mine(fd, "select");
      if (!s) return -1;
      if (ri && readable(s)) { FD_SET(fd, r); ready++; }
      if (wi && writable(s)) { FD_SET(fd, w); ready++; }
      on = s->tcp ? (const void*)s->tcp : (const void*)s;
    }
    if (ready || sim::now >= until) return ready;
    sim::wait(on, until);
  }
}

int getsockopt(int fd, int level, int name, void* v, socklen_t* n) {
  if (!get(fd)) return syscall(SYS_getsockopt, fd, level, name, v, n);
  Sock* s = mine(fd, "getsockopt");
  if (!s) return -1;
  int out = 0;
  if (level == SOL_SOCKET && name == SO_ERROR && s->tcp && s->tcp->state == Tcp::Dead) { out = s->tcp->err; s->tcp->err = ENOTCONN; }
  memcpy(v, &out, sizeof(out));
  return 0;
}
int setsockopt(int fd, int level, int name, const void* v, socklen_t n) {
  if (!get(fd)) return syscall(SYS_setsockopt, fd, level, name, v, n);
  return mine(fd, "setsockopt") ? 0 : -1;
}

int fcntl(int fd, int cmd, ...) {
  va_list a;
  va_start(a, cmd);
  long arg = va_arg(a, long);
  va_end(a);
  if (!get(fd)) return syscall(SYS_fcntl, fd, cmd, arg);
  Sock* s = mine(fd, "fcntl");
  if (!s) return -1;
  if (cmd == F_GETFL) return O_RDWR | (s->nonblock ? O_NONBLOCK : 0);
  if (cmd == F_SETFL) { s->nonblock = arg & O_NONBLOCK; return 0; }
  return fail(EINVAL);
}
int ioctl(int fd, unsigned long what, ...) {
  va_list a;
  va_start(a, what);
  void* arg = va_arg(a, void*);
  va_end(a);
  if (!get(fd)) return syscall(SYS_ioctl, fd, what, arg);
  Sock* s = mine(fd, "ioctl");
  if (!s) return -1;
  if (what != FIONREAD) return fail(EINVAL);
  size_t n = 0;
  if (s->udp) for (Datagram& d : s->in) n += d.bytes.size();
  else n = s->tcp->rx.size();
  *(int*)arg = n;
  return 0;
}

ssize_t recv(int fd, void* to, size_t n, int flags) {
  if (!get(fd)) return syscall(SYS_recvfrom, fd, to, n, flags, nullptr, nullptr);
  Sock* s = mine(fd, "recv");
  if (!s) return -1;
  Tcp* c = s->tcp;
  if (!c->rx.empty()) {
    size_t got = std::min(n, c->rx.size());
    memcpy(to, c->rx.data(), got);
    if (!(flags & MSG_PEEK)) c->rx.erase(0, got);
    errno = 0;
    return got;
  }
  if (c->state == Tcp::Dead) return fail(deadError(c));
  if (c->rxFin) { errno = ENOTCONN; return 0; }
  sim::check(s->nonblock || (flags & MSG_DONTWAIT), "recv that would block");
  return fail(EAGAIN);
}
ssize_t send(int fd, const void* from, size_t n, int flags) {
  if (!get(fd)) return syscall(SYS_sendto, fd, from, n, flags, nullptr, 0);
  Sock* s = mine(fd, "send");
  if (!s) return -1;
  Tcp* c = s->tcp;
  if (c->state == Tcp::Dead) return fail(deadError(c));
  if (c->state != Tcp::Open || c->finSent) return fail(ENOTCONN);
  size_t room = kSendBuffer - c->unacked;
  if (!room) { sim::check(s->nonblock || (flags & MSG_DONTWAIT), "send that would block"); return fail(EAGAIN); }
  size_t take = std::min(n, room);
  c->unacked += take;
  sendUp(c, std::string((const char*)from, take), false);
  return take;
}

ssize_t sendto(int fd, const void* from, size_t n, int flags, const sockaddr* a, socklen_t len) {
  if (!get(fd)) return syscall(SYS_sendto, fd, from, n, flags, a, len);
  Sock* s = mine(fd, "sendto");
  if (!s) return -1;
  const sockaddr_in* to = (const sockaddr_in*)a;
  std::string ip = inet_ntoa(to->sin_addr), text((const char*)from, n);
  int port = ntohs(to->sin_port);
  const Ap* ap = joinedAp();
  logLine("D", "ask %s:%d \"%s\" from %d%s", ip.c_str(), port, text.c_str(), s->port, ap ? "" : " (no network)");
  if (!ap) return fail(EHOSTUNREACH);
  if (!onAir() || port != 8766 || text.compare(0, 5, "AIKC?")) return n;
  std::string net = ap->ssid;
  int back = s->port;
  for (Phone* p : world.phones) {
    if (!p->on || p->quiet || !p->answers || p->net != net || (ip != "255.255.255.255" && ip != p->ip)) continue;
    std::string from = p->ip;
    sim::after(us(p->upMs + p->answerMs + p->downMs), [p, net, from, back] {
      if (p->on && !p->quiet && p->net == net && joinedAp() && joinedAp()->ssid == net && onAir())
        udpToKeychain("AIKC! ws=8765 http=5000 name=phone", from, back);
    });
  }
  return n;
}
ssize_t recvfrom(int fd, void* to, size_t n, int flags, sockaddr* a, socklen_t* len) {
  if (!get(fd)) return syscall(SYS_recvfrom, fd, to, n, flags, a, len);
  Sock* s = mine(fd, "recvfrom");
  if (!s) return -1;
  if (s->in.empty()) { sim::check(s->nonblock || (flags & MSG_DONTWAIT), "recvfrom that would block"); return fail(EAGAIN); }
  Datagram d = s->in.front();
  s->in.pop_front();
  size_t got = std::min(n, d.bytes.size());
  memcpy(to, d.bytes.data(), got);
  sockaddr_in* from = (sockaddr_in*)a;
  memset(from, 0, sizeof(*from));
  from->sin_family = AF_INET;
  from->sin_port = htons(d.port);
  inet_aton(d.ip.c_str(), &from->sin_addr);
  *len = sizeof(*from);
  errno = 0;
  return got;
}

int getaddrinfo(const char* node, const char*, const addrinfo*, addrinfo** out) {
  auto it = world.names.find(node);
  bool ok = it != world.names.end() && onAir();
  logLine("T", "look up %s", node);
  sim::sleepUntil(sim::now + (ok ? 30'000 : us(world.dnsMs)));
  if (!ok) return EAI_FAIL;
  addrinfo* r = (addrinfo*)calloc(1, sizeof(addrinfo) + sizeof(sockaddr_in));
  sockaddr_in* a = (sockaddr_in*)(r + 1);
  a->sin_family = AF_INET;
  inet_aton(it->second.c_str(), &a->sin_addr);
  r->ai_family = AF_INET;
  r->ai_addr = (sockaddr*)a;
  r->ai_addrlen = sizeof(*a);
  *out = r;
  return 0;
}
void freeaddrinfo(addrinfo* r) { free(r); }

}  // extern "C"
