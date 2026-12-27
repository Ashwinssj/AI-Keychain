// The server's side of a test, written by hand on a raw socket so that it can misbehave in any way.
#pragma once
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <functional>
#include <string>

#include "sim/stack.h"

using Bytes = std::string;

inline Bytes sha1(Bytes m) {                     // a second implementation, to check the one in the client
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  uint64_t bits = m.size() * 8;
  m += (char)0x80;
  while (m.size() % 64 != 56) m += (char)0;
  for (int i = 7; i >= 0; i--) m += (char)(bits >> (8 * i));
  auto rol = [](uint32_t v, int s) { return v << s | v >> (32 - s); };
  for (size_t at = 0; at < m.size(); at += 64) {
    uint32_t w[80], v[5];
    for (int i = 0; i < 16; i++) { memcpy(&w[i], &m[at + i * 4], 4); w[i] = __builtin_bswap32(w[i]); }
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    memcpy(v, h, sizeof(v));
    for (int i = 0; i < 80; i++) {
      uint32_t f, k;
      if (i < 20) { f = v[3] ^ (v[1] & (v[2] ^ v[3])); k = 0x5A827999; }
      else if (i < 40) { f = v[1] ^ v[2] ^ v[3]; k = 0x6ED9EBA1; }
      else if (i < 60) { f = (v[1] & v[2]) + (v[3] & (v[1] ^ v[2])); k = 0x8F1BBCDC; }
      else { f = v[1] ^ v[2] ^ v[3]; k = 0xCA62C1D6; }
      uint32_t t = rol(v[0], 5) + f + v[4] + k + w[i];
      v[4] = v[3]; v[3] = v[2]; v[2] = rol(v[1], 30); v[1] = v[0]; v[0] = t;
    }
    for (int i = 0; i < 5; i++) h[i] += v[i];
  }
  Bytes out;
  for (uint32_t x : h) for (int i = 3; i >= 0; i--) out += (char)(x >> (8 * i));
  return out;
}

inline Bytes base64(const Bytes& in) {
  const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  Bytes out;
  uint32_t v = 0;
  int n = 0;
  for (uint8_t c : in) { v = v << 8 | c; n += 8; while (n >= 6) { n -= 6; out += A[v >> n & 63]; } }
  if (n) out += A[v << (6 - n) & 63];
  while (out.size() % 4) out += '=';
  return out;
}

inline Bytes acceptFor(const Bytes& key) { return base64(sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")); }

// One frame as a server sends it. form: how the length is written (0 = shortest, 126, 127)
inline Bytes frame(int op, const Bytes& data, bool fin = true, int rsv = 0, const char* mask = nullptr, int form = 0) {
  Bytes f;
  f += (char)((fin ? 0x80 : 0) | rsv << 4 | op);
  int m = mask ? 0x80 : 0;
  size_t n = data.size();
  if (form == 0) form = n < 126 ? 1 : n < 65536 ? 126 : 127;
  if (form == 1) f += (char)(m | n);
  else if (form == 126) { f += (char)(m | 126); f += (char)(n >> 8); f += (char)n; }
  else { f += (char)(m | 127); for (int i = 7; i >= 0; i--) f += (char)((uint64_t)n >> (8 * i)); }
  if (!mask) return f + data;
  f.append(mask, 4);
  for (size_t i = 0; i < n; i++) f += (char)(data[i] ^ mask[i & 3]);
  return f;
}
inline Bytes text(const Bytes& s) { return frame(1, s); }
inline Bytes binary(const Bytes& s) { return frame(2, s); }
inline Bytes closeFrame(int code, const Bytes& why = "") { return frame(8, Bytes{(char)(code >> 8), (char)code} + why); }

struct Listener {
  int fd = -1;
  uint16_t port = 0;
  explicit Listener(int backlog = 5, int rcvbuf = 0) {
    static uint16_t next = 20000 + getpid() % 1000 * 20;     // below 0xC000, see stack_lwip.cpp
    fd = socket(AF_INET, SOCK_STREAM, 0);
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    if (rcvbuf) setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    for (int i = 0; i < 2000; i++) {
      if (++next > 0xBF00) next = 20000;
      a.sin_port = htons(next);
      if (bind(fd, (sockaddr*)&a, sizeof(a)) == 0) { port = next; break; }
    }
    listen(fd, backlog);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
  }
  ~Listener() { if (fd >= 0) close(fd); }
};

struct Frame { bool fin; int rsv, op; bool masked, shortest; Bytes data, mask; uint32_t at; };

struct Peer {
  int fd = -1;
  Bytes in, request;
  bool over = false;                             // the client closed (or reset) the connection
  int error = 0;                                 // 0 = by a FIN
  uint32_t acceptedAt = 0, overAt = 0;
  bool greeted = false;                          // the client pings right after connecting; next() answers that
  uint32_t greetedAt = 0;                        // one by itself and does not show it

  Peer() = default;
  Peer(const Peer&) = delete;
  ~Peer() { end(); }
  void end() { if (fd >= 0) close(fd); fd = -1; }
  void reset() { if (fd >= 0) Stack::reset(fd); fd = -1; }
  void halfClose() { shutdown(fd, SHUT_WR); }

  bool accept(Listener& l, uint32_t ms = 60000) {
    end();
    in.clear(); request.clear(); over = greeted = false; error = 0;
    for (uint32_t t0 = Sim::now();; Sim::sleep(1)) {
      fd = ::accept(l.fd, nullptr, nullptr);
      if (fd >= 0) {
        int yes = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));    // both real servers do this
        acceptedAt = Sim::now();
        return true;
      }
      if (Sim::now() - t0 >= ms) return false;
    }
  }
  void pump() {
    char buf[16384];
    while (!over && fd >= 0) {
      ssize_t n = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
      if (n > 0) { in.append(buf, n); continue; }
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
      over = true;
      overAt = Sim::now();
      error = n < 0 ? errno : 0;
    }
  }
  bool until(const std::function<bool()>& ok, uint32_t ms) {
    for (uint32_t t0 = Sim::now();; Sim::sleep(1)) {
      pump();
      if (ok()) return true;
      if (over || Sim::now() - t0 >= ms) return false;
    }
  }
  bool gone(uint32_t ms) { until([] { return false; }, ms); return over; }

  void send(const Bytes& s) {                    // all of it, waiting for room if it must
    for (size_t at = 0; at < s.size();) {
      ssize_t n = ::send(fd, s.data() + at, s.size() - at, MSG_NOSIGNAL | MSG_DONTWAIT);
      if (n > 0) { at += n; continue; }
      if (errno != EAGAIN && errno != EWOULDBLOCK) return;
      pump();
      if (over) return;
      Sim::sleep(1);
    }
  }
  bool readRequest(uint32_t ms = 2000) {
    size_t end = 0;
    if (!until([&] { return (end = in.find("\r\n\r\n")) != Bytes::npos; }, ms)) return false;
    request = in.substr(0, end + 4);
    in.erase(0, end + 4);
    return true;
  }
  Bytes header(const Bytes& name) const {
    size_t at = request.find("\r\n" + name + ": ");
    if (at == Bytes::npos) return "";
    at += name.size() + 4;
    return request.substr(at, request.find("\r\n", at) - at);
  }
  Bytes answer() const {
    return "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
           acceptFor(header("Sec-WebSocket-Key")) + "\r\n\r\n";
  }
  bool open(Listener& l, uint32_t ms = 60000) {  // accept a client and shake hands
    if (!accept(l, ms) || !readRequest()) return false;
    send(answer());
    return true;
  }
  bool greet(uint32_t ms = 1000) {               // wait for that first ping, look at nothing else
    size_t at = in.size();
    if (!greeted && until([&] { return in.size() >= at + 6; }, ms) && in[at] == (char)0x89 && in[at + 1] == (char)0x80) {
      in.erase(at, 6);
      greeted = true;
      greetedAt = Sim::now();
      send(frame(10, ""));
    }
    return greeted;
  }
  bool next(Frame& f, uint32_t ms = 2000) {      // the next frame of the client
    uint32_t t0 = Sim::now();
    if (!read(f, ms)) return false;
    if (f.op != 9 || greeted) return true;
    greeted = true;
    greetedAt = Sim::now();
    send(frame(10, f.data));
    uint32_t gone = Sim::now() - t0;
    return next(f, gone < ms ? ms - gone : 0);
  }
  bool read(Frame& f, uint32_t ms) {
    size_t head = 0, n = 0;
    bool ok = until([&] {
      if (in.size() < 2) return false;
      const uint8_t* p = (const uint8_t*)in.data();
      n = p[1] & 127;
      head = 2 + (n == 126 ? 2 : n == 127 ? 8 : 0) + (p[1] & 128 ? 4 : 0);
      if (in.size() < head) return false;
      if (n == 126) n = p[2] << 8 | p[3];
      else if (n == 127) { n = 0; for (int i = 0; i < 8; i++) n = n << 8 | p[2 + i]; }
      return in.size() >= head + n;
    }, ms);
    if (!ok) return false;
    const uint8_t* p = (const uint8_t*)in.data();
    int form = p[1] & 127;
    f.fin = p[0] & 128; f.rsv = p[0] >> 4 & 7; f.op = p[0] & 15; f.masked = p[1] & 128; f.at = Sim::now();
    f.shortest = form < 126 || (form == 126 && n > 125) || (form == 127 && n > 65535);
    f.mask = f.masked ? in.substr(head - 4, 4) : "";
    f.data = in.substr(head, n);
    if (f.masked) { char* d = f.data.data(); const char* m = f.mask.data(); for (size_t i = 0; i < n; i++) d[i] ^= m[i & 3]; }
    in.erase(0, head + n);
    return true;
  }
};
