#include "stack.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <deque>
#include <random>

#include "lwip/dns.h"
#include "lwip/ip4.h"
#include "lwip/netif.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/prot/ip.h"
#include "lwip/prot/tcp.h"
#include "lwip/sockets.h"
#include "lwip/tcpip.h"

namespace Stack {
const char* const kName = "lwIP";
const char* const kPhone = "10.0.0.2";
const char* const kNobody = "10.0.0.9";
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
netif radio;
struct Way { std::deque<std::pair<uint32_t, pbuf*>> queue; uint32_t busyUntil = 0; };
Way ways[2];
int inUse = 0;

// One lwIP plays both sides. The keychain is 10.0.0.1; what it sends to the phone, 10.0.0.2, comes back to it
// with the two addresses swapped, so the "phone" is a socket of the same stack that sees 10.0.0.2 as its peer.
// (Swapping leaves all checksums right.) Ports tell the direction: servers use ports below 0xC000.
err_t transmit(netif*, pbuf* p, const ip4_addr_t*) {
  pbuf* q = pbuf_clone(PBUF_RAW, PBUF_RAM, p);
  if (!q) return ERR_MEM;
  auto* ip = (ip_hdr*)q->payload;
  bool lost = air.dead || std::uniform_real_distribution<>(0, 1)(rng) < air.loss;
  bool up = true;
  if (IPH_PROTO(ip) == IP_PROTO_TCP) {
    auto* t = (tcp_hdr*)((char*)q->payload + IPH_HL_BYTES(ip));
    up = lwip_ntohs(t->dest) < 0xC000;
    air.log.push_back({Sim::now(), up, (uint8_t)TCPH_FLAGS(t),
                       (uint16_t)(lwip_ntohs(IPH_LEN(ip)) - IPH_HL_BYTES(ip) - TCPH_HDRLEN_BYTES(t)), lost});
    static const bool show = getenv("AIR");      // AIR=1 ./tests_lwip name: print the traffic
    if (show) {
      const Packet& k = air.log.back();
      printf("      %8u ms %s %5u -> %-5u %s%s%s%s%s len %-4u win %-5u seq %u ack %u%s\n", k.at, up ? "device" : " phone", lwip_ntohs(t->src),
             lwip_ntohs(t->dest), k.flags & 2 ? "S" : "-", k.flags & 1 ? "F" : "-", k.flags & 4 ? "R" : "-", k.flags & 8 ? "P" : "-",
             k.flags & 16 ? "A" : "-", k.length, lwip_ntohs(t->wnd), lwip_ntohl(t->seqno), lwip_ntohl(t->ackno), lost ? "  LOST" : "");
    }
  } else {
    lost = true;                                 // no name server and no ping on this network
  }
  ip4_addr_t phone;
  ip4addr_aton(kPhone, &phone);
  if (lost || ip->dest.addr != phone.addr) { pbuf_free(q); return ERR_OK; }
  ip4_addr_p_t a = ip->src;
  ip->src = ip->dest;
  ip->dest = a;
  Way& w = ways[up];
  if ((int32_t)(w.busyUntil - Sim::now()) < 0) w.busyUntil = Sim::now();
  w.busyUntil += p->tot_len / air.bytesPerMs;
  w.queue.push_back({w.busyUntil + air.delayMs, q});
  return ERR_OK;
}

void deliver(Way& w) {
  for (;;) {
    Sim::wait([&w] { return !w.queue.empty(); });
    int32_t left = w.queue.front().first - Sim::now();
    if (left > 0) { Sim::sleep(left); continue; }
    pbuf* p = w.queue.front().second;
    w.queue.pop_front();
    if (radio.input(p, &radio) != ERR_OK) pbuf_free(p);
  }
}

err_t setup(netif* n) {
  n->name[0] = 's'; n->name[1] = 't';
  n->mtu = 1500;
  n->flags = NETIF_FLAG_UP | NETIF_FLAG_LINK_UP;
  n->output = transmit;
  return ERR_OK;
}
bool mine() { return device && Sim::self() == device; }
}  // namespace

void begin() {
  bool ready = false;
  tcpip_init([](void* r) {
    ip4_addr_t ip, mask, gw;
    ip4addr_aton("10.0.0.1", &ip);
    ip4addr_aton("255.255.255.0", &mask);
    ip4addr_aton(kPhone, &gw);
    netif_add(&radio, &ip, &mask, &gw, nullptr, setup, tcpip_input);
    netif_set_default(&radio);
    netif_set_up(&radio);
    ip_addr_t dns;
    ipaddr_aton(kPhone, &dns);
    dns_setserver(0, &dns);
    *(bool*)r = true;
  }, &ready);
  Sim::wait([&] { return ready; });
  Sim::spawn("air up", 23, [] { deliver(ways[1]); });
  Sim::spawn("air down", 23, [] { deliver(ways[0]); });
}
void seed(uint32_t s) { rng.seed(s); }
int openFiles() { return inUse; }
int remembered() {
  int n = 0;
  static const bool show = getenv("AIR");
  for (tcp_pcb* list : {tcp_active_pcbs, tcp_tw_pcbs, tcp_bound_pcbs})
    for (tcp_pcb* t = list; t; t = t->next, n++) if (show) printf("      port %u -> %u is in state %d\n", t->local_port, t->remote_port, t->state);
  return n;
}
void reset(int fd) {                             // lwIP answers a close with unread data by a RST; wait until there is some
  char c;
  for (int i = 0; i < 1000 && lwip_recv(fd, &c, 1, MSG_PEEK | MSG_DONTWAIT) <= 0; i++) Sim::sleep(1);
  lwip_close(fd);
  inUse--;
}
void setRoute(bool on) {
  tcpip_callback([](void* up) { up ? netif_set_link_up(&radio) : netif_set_link_down(&radio); }, on ? &radio : nullptr);
}
}  // namespace Stack

using namespace Stack;
extern "C" {
uint32_t esp_random() { return rng(); }
u32_t lwip_hook_tcp_isn(const ip_addr_t*, u16_t, const ip_addr_t*, u16_t) { return rng(); }
// The chip's sockets hold at most 6 unread packets (CONFIG_LWIP_TCP_RECVMBOX_SIZE). A phone has no such limit.
int mailboxFor(int chip) { return mine() ? chip : 1000; }
void __assert_func(const char* file, int line, const char* func, const char* what) {
  fprintf(stderr, "lwIP assert %s:%d %s: %s\n", file, line, func, what);
  abort();
}
int pthread_key_create(unsigned* key, void (*)(void*)) { *key = 0; return 0; }
void* pthread_getspecific(unsigned) { return Sim::local(0); }
int pthread_setspecific(unsigned, const void* v) { Sim::local(0) = (void*)v; return 0; }

#define REAL(f) __real_lwip_##f
#define WRAP(f) __wrap_lwip_##f
int REAL(socket)(int, int, int);
int REAL(connect)(int, const sockaddr*, socklen_t);
int REAL(accept)(int, sockaddr*, socklen_t*);
int REAL(shutdown)(int, int);
ssize_t REAL(send)(int, const void*, size_t, int);
ssize_t REAL(recv)(int, void*, size_t, int);

int WRAP(socket)(int d, int t, int p) {
  if (mine()) {
    count.sockets++;
    int e = onSocket ? onSocket() : kPass;
    if (e != kPass) { errno = -e; return -1; }
  }
  int fd = REAL(socket)(d, t, p);
  if (fd >= 0) inUse++;
  return fd;
}
int WRAP(accept)(int s, sockaddr* a, socklen_t* n) {
  int fd = REAL(accept)(s, a, n);
  if (fd >= 0) inUse++;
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
  return REAL(shutdown)(s, how);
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

// These three have no lwIP name on the chip: they go through the file system layer (vfs.c) to lwIP.
int __real_close(int);
int __real_fcntl(int, int, ...);
int __wrap_usleep(unsigned us) { Sim::sleep((us + 999) / 1000); return 0; }
int __wrap_close(int s) {
  if (s < LWIP_SOCKET_OFFSET) return __real_close(s);
  if (mine()) count.closes++;
  int r = lwip_close(s);
  if (r == 0) inUse--;
  return r;
}
int __wrap_fcntl(int s, int cmd, ...) {
  va_list v;
  va_start(v, cmd);
  int arg = va_arg(v, int);
  va_end(v);
  return s < LWIP_SOCKET_OFFSET ? __real_fcntl(s, cmd, arg) : lwip_fcntl(s, cmd, arg);
}
int __wrap_select(int n, fd_set* r, fd_set* w, fd_set* e, timeval* t) {
  if (n > FD_SETSIZE) { errno = EINVAL; return -1; }                 // esp_vfs_select() does the same
  if (mine()) {
    count.selects++;
    int k = onSelect ? onSelect(t->tv_sec * 1000 + t->tv_usec / 1000) : kPass;
    if (k < 0 && k != kPass) { errno = -k; return -1; }
    if (k >= 0) { if (!k) FD_ZERO(w); return k; }
  }
  return lwip_select(n, r, w, e, t);
}
}  // extern "C"
