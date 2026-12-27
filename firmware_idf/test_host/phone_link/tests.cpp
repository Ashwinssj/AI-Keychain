// Tests of components/link/src/ws_client.cpp against servers that behave and servers that don't, in virtual
// time. Built twice: on Linux sockets and on ESP-IDF's lwIP (see sim/stack.h).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <random>

#include "device.h"
#if defined(__SANITIZE_ADDRESS__)
extern "C" size_t __sanitizer_get_current_allocated_bytes();
#define HEAP() __sanitizer_get_current_allocated_bytes()
#else
#define HEAP() 0
#endif

#if ON_LWIP
constexpr bool kLwip = true;
#else
constexpr bool kLwip = false;
#endif

static std::mt19937 rnd(7);
static Bytes noise(size_t n) { Bytes s(n, 0); for (auto& c : s) c = rnd(); return s; }
static Bytes letters(size_t n) { Bytes s(n, 0); for (auto& c : s) c = 'a' + rnd() % 26; return s; }

// ------------------------------------------------------------------------------------------ the clock
struct Link {                                     // a device with an open connection
  Listener l;
  Device d;
  Peer p;
  explicit Link(int rcvbuf = 0) : l(5, rcvbuf) {
    d.begin(l.port);
    CHECK(p.open(l));
    CHECK(d.openWithin());
    CHECK(p.greet());
  }
  bool again() { return p.open(l) && d.openWithin() && p.greet(); }
};

TEST(clock_wraps_around) {                        // comes first: lwIP starts its own timers right before the wrap
  std::vector<uint32_t> befores = {5000};
  if (!kLwip) befores = {1, 2000, 5000, 9000, 16000, 19000};
  for (uint32_t before : befores) {
    Sim::setNow(0u - before);
    if (kLwip) Stack::begin();
    Link k;
    Frame f;
    uint32_t t0 = k.p.greetedAt;
    CHECK(k.p.next(f, 11000) && f.op == 9);
    NEAR(f.at - t0, 10001, 8);
    CHECK(k.d.closedWithin(9000));
    NEAR(k.d.log.back().at - t0, 18003, 12);
    k.p.end();
    CHECK(k.p.accept(k.l));
    NEAR(k.p.acceptedAt - k.d.log.back().at, 2500, 10);
    CHECK(k.d.eventsWithin(3, 6000));             // no answer to the handshake
    NEAR(k.d.at(2) - k.p.acceptedAt, 5001, 10);
    CHECK(k.d.order() == "CDD");
  }
  if (!kLwip) Sim::setNow(5000000);
}

// ------------------------------------------------------------------------------------------ handshake
TEST(handshake_request) {
  CHECK(base64(sha1("abc")) == "qZk+NkcGgWq6PiVxeFDCbJzQ2J0=");
  CHECK(acceptFor("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");     // the example of RFC 6455
  Listener l;
  Device d;
  std::vector<Bytes> keys;
  uint32_t t0 = Sim::now();
  d.begin(l.port);
  for (int i = 0; i < 3; i++) {
    Peer p;
    if (!CHECK(p.open(l))) return;
    if (i == 0) NEAR(p.acceptedAt, t0, kLwip ? 12 : 4);           // at once
    keys.push_back(p.header("Sec-WebSocket-Key"));
    Bytes want = "GET / HTTP/1.1\r\nHost: " + Bytes(Stack::kPhone) + ":" + std::to_string(l.port) +
                 "\r\nConnection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " +
                 keys[i] + "\r\nOrigin: file://\r\nUser-Agent: ai-keychain\r\n\r\n";
    CHECK(p.request == want);
    CHECK(keys[i].size() == 24 && keys[i].substr(22) == "==");
    CHECK(d.openWithin());
    CHECK(p.greet());
    NEAR(p.greetedAt, d.log.back().at, kLwip ? 6 : 4);           // the first ping goes out at once
    CHECK(p.in.empty());
    p.end();
    CHECK(d.closedWithin());
  }
  CHECK(keys[0] != keys[1] && keys[1] != keys[2] && keys[0] != keys[2]);
  CHECK(d.order() == "CDCDCD");
}

TEST(handshake_long_names) {                      // the longest host and path that fit
  Listener l;
  Device d;
  Bytes path = "/abcdefghijklmnopqrstuvwxyz1234", host = kLwip ? Stack::kPhone : "localhost" + letters(54);
  d.begin(l.port, host.c_str(), path.c_str());
  Peer p;
  CHECK(p.open(l));
  CHECK(p.request.substr(0, 45) == "GET " + path + " HTTP/1.1\r");
  CHECK(p.header("Host") == host + ":" + std::to_string(l.port));
  CHECK(d.openWithin());
  p.send(text("ok"));
  CHECK(d.eventsWithin(2) && d.log[1].data == "ok");
}

TEST(handshake_in_single_bytes) {
  Listener l;
  Device d;
  d.begin(l.port);
  Peer p;
  CHECK(p.accept(l) && p.readRequest());
  for (char c : p.answer()) {
    CHECK(!d.open());
    p.send(Bytes(1, c));
    Sim::sleep(5);
  }
  CHECK(d.openWithin(20));
  for (char c : text("one by one")) { p.send(Bytes(1, c)); Sim::sleep(3); }
  CHECK(d.eventsWithin(2, 20) && d.log[1].data == "one by one");
}

TEST(handshake_and_first_frames_together) {
  Listener l;
  Device d;
  d.begin(l.port);
  Peer p;
  CHECK(p.accept(l) && p.readRequest());
  Bytes more = binary(noise(300));
  p.send(p.answer() + text("hello") + frame(9, "ping") + text("") + more.substr(0, 100));
  CHECK(d.eventsWithin(3));
  CHECK(d.order() == "CTT");
  CHECK(d.log[1].data == "hello");
  Frame f;
  CHECK(p.next(f) && f.op == 10 && f.data == "ping");
  p.send(more.substr(100));
  CHECK(d.eventsWithin(4) && d.log[3].type == Ev::Binary && d.log[3].data == more.substr(4));
}

TEST(handshake_variants_that_are_fine) {
  for (int i = 0; i < 6; i++) {
    Listener l;
    Device d;
    d.begin(l.port);
    Peer p;
    CHECK(p.accept(l) && p.readRequest());
    Bytes a = acceptFor(p.header("Sec-WebSocket-Key"));
    Bytes s = "HTTP/1.1 101 Switching Protocols\r\n";
    if (i == 0) s += "upgrade: WebSocket\r\nconnection: upgrade\r\nsec-websocket-accept: " + a;
    if (i == 1) s += "UPGRADE:websocket\r\nCONNECTION:Upgrade\r\nSEC-WEBSOCKET-ACCEPT:" + a;
    if (i == 2) s += "Upgrade: \t websocket \t\r\nConnection: keep-alive, Upgrade\r\nSec-WebSocket-Accept:   " + a + "  ";
    if (i == 3) s += "Date: Sat, 26 Dec 2026 18:00:00 GMT\r\nServer: Python/3.14 websockets/17.4\r\nUpgrade: websocket\r\n"
                     "X-Upgrade: no\r\nSec-WebSocket-Accept-X: no\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + a + "\r\nX: y";
    if (i == 4) s = "HTTP/1.1 101\r\nSec-WebSocket-Accept: " + a + "\r\nUpgrade: websocket\r\nConnection: Upgrade";
    if (i == 5) {                                 // the longest header that fits: 1023 bytes
      s += "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + a + "\r\nX: ";
      s += Bytes(1023 - 4 - s.size(), 'x');
    }
    p.send(s + "\r\n\r\n" + text("ok"));
    CHECK(d.eventsWithin(2, 100));
    CHECK(d.order() == "CT");
    CHECK(d.number(Ev::Text) == 1 && d.log.back().data == "ok");
  }
}

TEST(handshake_refused) {                         // wrong answers: no Connected, one Disconnected, next try after 2.5 s
  const char* answers[] = {
      "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n",
      "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n",
      "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept:\r\n\r\n",
      "HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: $A\r\n\r\n",
      "HTTP/1.1 101 Switching Protocols\r\nUpgrade: h2c\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: $A\r\n\r\n",
      "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: $A=\r\n\r\n",
      "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: $a\r\n\r\n",
      "HTTP/1.1 200 OK\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: $A\r\n\r\n",
      "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello",
      "HTTP/1.1 301 Moved Permanently\r\nLocation: http://10.0.0.7/\r\n\r\n",
      "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n",
      "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic\r\n\r\n",
      "HTTP/1.1 403 Forbidden\r\n\r\n",
      "HTTP/1.1 404 Not Found\r\nContent-Type: text/html\r\n\r\n<html></html>",
      "HTTP/1.1 426 Upgrade Required\r\nUpgrade: websocket\r\n\r\n",
      "HTTP/1.1 500 Internal Server Error\r\n\r\n",
      "HTTP/1.1 503 Service Unavailable\r\n\r\n",
      "HTTP/1.0 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: $A\r\n\r\n",
      "\r\n\r\n",
      "SSH-2.0-OpenSSH_9.9\r\n\r\n",
      "\x81\x02hi\r\n\r\n",
  };
  Listener l;
  Device d;
  d.begin(l.port);
  uint32_t ended = 0;
  size_t n = 0;
  for (const char* a : answers) {
    Peer p;
    if (!CHECK(p.accept(l) && p.readRequest())) return;
    if (ended) NEAR(p.acceptedAt - ended, 2500, kLwip ? 10 : 4);
    Bytes s = a, key = acceptFor(p.header("Sec-WebSocket-Key")), small = key;
    for (auto& c : small) c = tolower(c);
    if (size_t at = s.find("$A"); at != Bytes::npos) s.replace(at, 2, key);
    if (size_t at = s.find("$a"); at != Bytes::npos) s.replace(at, 2, small);
    p.send(s);
    CHECK(d.eventsWithin(++n, 50));
    CHECK(d.log.size() == n && d.log.back().type == Ev::Disconnected);
    ended = d.log.back().at;
    CHECK(p.gone(50));
  }
  CHECK(d.number(Ev::Connected) == 0);
}

TEST(handshake_endless_header) {
  Listener l;
  Device d;
  d.begin(l.port);
  Peer p;
  CHECK(p.accept(l) && p.readRequest());
  uint32_t t0 = Sim::now();
  p.send("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n");
  size_t sent = 0;
  while (!p.over && sent < 100000) { p.send("X-Header: 0123456789012345678901234567890123456789\r\n"); sent += 52; p.pump(); Sim::sleep(1); }
  CHECK(p.over);
  CHECK(sent < 20000);
  CHECK(Sim::now() - t0 < 500);
  CHECK(d.order() == "D");
  // exactly one byte too long (1024 with the empty line)
  CHECK(p.accept(l) && p.readRequest());
  Bytes s = p.answer();
  s.erase(s.size() - 4);
  s += "\r\nX: ";
  s += Bytes(1024 - 4 - s.size(), 'x') + "\r\n\r\n";
  CHECK(s.size() == 1024);
  p.send(s);
  CHECK(p.gone(100));
  CHECK(d.order() == "DD");
}

TEST(handshake_no_answer) {
  Listener l;
  Device d;
  uint32_t t0 = Sim::now();
  d.begin(l.port);
  Peer p;
  for (int i = 0; i < 3; i++) {
    CHECK(p.accept(l, 10000) && p.readRequest());
    if (i == 2) for (int k = 0; k < 45; k++) { p.send("H"); Sim::sleep(100); }        // drips: the limit is for all of it
    CHECK(d.eventsWithin(i + 1, 6000));
    NEAR(d.at(i) - p.acceptedAt, 5001, 10);
    if (i) NEAR(p.acceptedAt - d.at(i - 1), 2500, 10);
  }
  CHECK(d.at(0) - t0 < 5020);
  CHECK(d.order() == "DDD");
  CHECK(d.longest <= 2);
}

TEST(handshake_cut) {
  Listener l;
  Device d;
  d.begin(l.port);
  Peer p;
  for (int i = 0; i < 6; i++) {
    CHECK(p.accept(l));
    uint32_t t0 = Sim::now();
    if (i == 0) p.end();                                           // before the request arrived
    if (i == 1) { p.readRequest(); p.end(); }                      // after it
    if (i == 2) p.reset();                                         // RST with the request unread
    if (i == 3) { p.readRequest(); p.send("HTTP/1.1 101 Swi"); p.end(); }
    if (i == 4) { p.readRequest(); Bytes a = p.answer(); a.pop_back(); p.send(a); p.end(); }
    if (i == 5) { p.readRequest(); p.send("HTTP/1.1 101 Swi"); p.halfClose(); }
    CHECK(d.eventsWithin(i + 1, 100));
    NEAR(d.at(i), t0, 20);
  }
  CHECK(d.order() == "DDDDDD");
}

// ------------------------------------------------------------------------------------------ connecting
TEST(connection_refused) {
  Device d;
  uint16_t port;
  { Listener l; port = l.port; }                                   // nobody listens there any more
  uint32_t t0 = Sim::now();
  d.begin(port);
  CHECK(d.eventsWithin(5, 20000));
  CHECK(d.order() == "DDDDD");
  NEAR(d.at(0), t0, 20);
  for (int i = 1; i < 5; i++) NEAR(d.at(i) - d.at(i - 1), 2500, 10);
  CHECK(d.longest <= 2);
}

TEST(nobody_there) {                              // the address never answers: 5 s, and the loop goes on meanwhile
  Listener l(0);
  std::vector<int> fill;
  if (!kLwip) {                                   // Linux: a full accept queue drops every further SYN
    for (int i = 0; i < 4; i++) {
      int s = socket(AF_INET, SOCK_STREAM, 0);
      fcntl(s, F_SETFL, O_NONBLOCK);
      sockaddr_in a = {};
      a.sin_family = AF_INET;
      a.sin_port = htons(l.port);
      inet_pton(AF_INET, Stack::kPhone, &a.sin_addr);
      connect(s, (sockaddr*)&a, sizeof(a));
      fill.push_back(s);
    }
    usleep(20000);
  }
  Device d;
  uint32_t t0 = Sim::now();
  d.begin(l.port, Stack::kNobody);
  int before = d.passes;
  CHECK(d.eventsWithin(3, 30000));
  CHECK(d.order() == "DDD");
  NEAR(d.at(0) - t0, 5001, 6);
  NEAR(d.at(1) - d.at(0), 7501, 6);
  NEAR(d.at(2) - d.at(1), 7501, 6);
  CHECK(d.longest <= 2);
  CHECK(d.passes - before > 9000);
  // stop() while connecting: over at once, nothing more happens
  CHECK(Sim::wait([] { return Stack::count.sockets == 4; }, 3000));
  Sim::sleep(1000);
  d.run([&] { d.ws->stop(); });
  CHECK(d.order() == "DDDD");
  Sim::sleep(10000);
  CHECK(d.order() == "DDDD" && Stack::count.sockets == 4);
  for (int s : fill) close(s);
}

TEST(host_names) {                                // SERVER <name> on the console: a name instead of an address
  Listener l;
  Device d;
  d.begin(l.port, "localhost");
  Peer p;
  CHECK(p.open(l) && d.openWithin());
  CHECK(p.header("Host") == "localhost:" + std::to_string(l.port));
  CHECK(d.longest <= 2);
  p.end();
  CHECK(d.closedWithin());
  // a name nobody knows: one Disconnected per attempt, no socket used up
  size_t n = d.log.size();
  uint32_t t0 = Sim::now();
  d.strict = false;                               // it counts sockets
  d.begin(l.port, "no-such-phone");
  CHECK(d.eventsWithin(n + 2, 60000));
  CHECK(d.order() == "CDDD" && Stack::count.sockets == 1);
  NEAR(d.at(n + 1) - d.at(n), 2500 + (d.at(n) - t0), 20);
  if (kLwip) printf("    unknown name, no name server: loop() blocks for %u ms\n", d.longest);
  CHECK(d.longest < 15000);
  if (kLwip) return;
  Stack::lookupMs = 6000;                         // a slow name server: connecting still has its 5 s afterwards
  d.begin(l.port, "localhost");
  CHECK(p.open(l, 7000) && d.openWithin());
  CHECK(d.log.back().type == Ev::Connected && d.log.size() == n + 3);
  p.end();
  Stack::lookupMs = 0;
}

TEST(reconnect_timing) {
  Listener l;
  Device d;
  uint32_t t0 = Sim::now();
  d.begin(l.port);
  Peer p;
  uint32_t lost = 0;
  for (int i = 0; i < 4; i++) {
    CHECK(p.open(l));
    if (i == 0) NEAR(p.acceptedAt - t0, 0, kLwip ? 12 : 4);
    else NEAR(p.acceptedAt - lost, 2500, kLwip ? 10 : 4);
    CHECK(d.openWithin());
    Sim::sleep(700 * i);
    if (i == 0) p.end();
    if (i == 1) { p.send(closeFrame(1001)); p.end(); }
    if (i == 2) { p.send(closeFrame(1000)); }
    if (i == 3) break;
    CHECK(d.closedWithin());
    lost = d.log.back().at;
  }
  CHECK(d.order() == "CDCDCDC");
  // begin() again: at once, whatever happened before
  Listener other;
  d.run([&] { d.ws->stop(); });
  uint32_t t1 = Sim::now();
  d.begin(other.port);
  Peer q;
  CHECK(q.open(other));
  NEAR(q.acceptedAt - t1, 0, kLwip ? 12 : 4);
  // another interval
  CHECK(d.openWithin());
  d.run([&] { d.ws->setReconnectInterval(700); });
  q.end();
  CHECK(d.closedWithin());
  lost = d.log.back().at;
  CHECK(q.open(other));
  NEAR(q.acceptedAt - lost, 700, 10);
}

TEST(failing_system_calls) {
  Listener l;
  Device d;
  int n = 0;
  Stack::onSocket = [&] { return ++n <= 2 ? -ENFILE : (int)Stack::kPass; };
  uint32_t t0 = Sim::now();
  d.begin(l.port);
  CHECK(d.eventsWithin(2, 4000));
  NEAR(d.at(0), t0, 4);
  NEAR(d.at(1) - d.at(0), 2500, 4);
  Peer p;
  CHECK(p.open(l, 4000) && d.openWithin());
  for (int e : {EHOSTUNREACH, ENETUNREACH, ECONNRESET, ECONNREFUSED, ENOMEM, EADDRNOTAVAIL}) {
    int left = 1;
    Stack::onConnect = [&] { return left-- > 0 ? -e : (int)Stack::kPass; };
    p.end();
    CHECK(d.closedWithin());
    size_t before = d.log.size();
    CHECK(d.eventsWithin(before + 1, 2600) && d.log.back().type == Ev::Disconnected);
    CHECK(p.open(l, 2600) && d.openWithin());
    Stack::onConnect = nullptr;
  }
  for (int e : {ENOMEM, EBADF}) {                 // select() while connecting
    int left = 1;
    Stack::onSelect = [&](uint32_t) { return left-- > 0 ? -e : (int)Stack::kPass; };
    p.end();
    CHECK(d.closedWithin());
    size_t before = d.log.size();
    if (!kLwip) CHECK(p.accept(l, 2600) && p.gone(100));     // the server saw that attempt come and go
    CHECK(d.eventsWithin(before + 1) && d.log.back().type == Ev::Disconnected);
    CHECK(p.open(l, 2600) && d.openWithin());
    Stack::onSelect = nullptr;
  }
}

// ------------------------------------------------------------------------------------------ receiving
TEST(receive_sizes) {
  Link k;
  size_t n = 1;
  std::vector<size_t> sizes;
  for (size_t i = 0; i < 300; i++) sizes.push_back(i);
  for (size_t i = 1080; i < 1120; i++) sizes.push_back(i);
  for (size_t i : {1430, 1440, 1441, 1460, 4095, 4096, 4097, 5759, 5760, 5761, 8192, 14999, 15359, 15360}) sizes.push_back(i);
  for (size_t s : sizes)
    for (bool isText : {true, false}) {
      Bytes m = isText ? letters(s) : noise(s);
      k.p.send(frame(isText ? 1 : 2, m));
      if (!CHECK(k.d.eventsWithin(++n))) return;
      CHECK(k.d.log.back().type == (isText ? Ev::Text : Ev::Binary));
      CHECK(k.d.log.back().data == m);
    }
  for (int form : {126, 127}) for (size_t s : {0, 1, 125, 126, 300, 15360}) {   // longer length forms than needed
    Bytes m = noise(s);
    k.p.send(frame(2, m, true, 0, nullptr, form));
    CHECK(k.d.eventsWithin(++n) && k.d.log.back().data == m);
  }
  for (size_t s : {0, 1, 2, 3, 4, 5, 125, 126, 15360}) {                         // masked server frames are accepted
    Bytes m = noise(s);
    k.p.send(frame(2, m, true, 0, "\x12\x34\x56\x78") + frame(9, "abcdef", true, 0, "\xFF\x00\x80\x01"));
    CHECK(k.d.eventsWithin(++n) && k.d.log.back().data == m);
    Frame f;
    CHECK(k.p.next(f) && f.op == 10 && f.data == "abcdef");
  }
  CHECK(k.d.open());
}

// The server's frame must end the connection: a goodbye with this code, one Disconnected, a new try later.
static void ends(Link& k, const Bytes& bad, int code, const char* what) {
  size_t before = k.d.log.size();
  k.p.send(bad);
  Frame f;
  bool ok = k.p.next(f, 100) && f.op == 8 && f.fin && f.masked && f.data == Bytes({(char)(code >> 8), (char)code});
  T::check(ok, __FILE__, __LINE__, "closed with the expected code", Bytes(what) + ", want " + std::to_string(code));
  CHECK(k.p.gone(100));
  CHECK(k.d.log.size() == before + 1 && k.d.log.back().type == Ev::Disconnected);
  CHECK(k.again());
}

TEST(receive_too_big) {
  Link k;
  ends(k, frame(1, letters(15361)).substr(0, 4), 1009, "15361 bytes");
  ends(k, frame(2, noise(65535)).substr(0, 4), 1009, "65535 bytes");
  for (uint64_t n : {(uint64_t)15361, (uint64_t)65536, (uint64_t)1 << 32, ((uint64_t)1 << 32) + 5, (uint64_t)1 << 63, ~(uint64_t)0}) {
    Bytes h = "\x82\x7F";
    for (int i = 7; i >= 0; i--) h += (char)(n >> (8 * i));
    ends(k, h, 1009, "64-bit length");
  }
  Bytes a = letters(8000), b = letters(7360);
  size_t before = k.d.log.size();
  k.p.send(frame(1, a, false) + frame(0, b));                                   // exactly 15 KB in two parts is fine
  CHECK(k.d.eventsWithin(before + 1) && k.d.log.back().data == a + b);
  ends(k, frame(1, a, false) + frame(0, b + "x").substr(0, 4), 1009, "fragments of 15361 bytes");
  Bytes many = frame(2, noise(1000), false);
  for (int i = 0; i < 14; i++) many += frame(0, noise(1000), false);
  ends(k, many + frame(0, noise(361), false).substr(0, 4), 1009, "16 fragments");
  // all of a too long message, not only its header
  before = k.d.log.size();
  k.p.send(frame(1, letters(15361)));
  CHECK(k.d.closedWithin() && k.d.log.size() == before + 1);
  CHECK(k.again());
  k.p.send(text("next"));
  CHECK(k.d.eventsWithin(before + 3) && k.d.log.back().data == "next");
}

TEST(no_memory_for_a_message) {                   // 1011, and everything goes on with the next connection
  Link k;
  for (int i = 0; i < 3; i++) {
    Stack::noMemory = i == 2 ? 0 : 1;
    if (i == 0) ends(k, text("hello"), 1011, "no memory");
    if (i == 1) {                                 // the second part of a message does not fit; the first one is freed
      Stack::noMemory = 0;
      k.p.send(frame(1, "first", false));
      Sim::sleep(10);
      Stack::noMemory = 1;
      ends(k, frame(0, letters(3000)).substr(0, 4), 1011, "no memory");
    }
    CHECK(Stack::noMemory == 0);
    size_t n = k.d.log.size();
    k.p.send(text("fine"));
    CHECK(k.d.eventsWithin(n + 1) && k.d.log.back().data == "fine");
  }
}

TEST(receive_fragments) {
  Link k;
  size_t n = 1;
  auto want = [&](const Bytes& m, Ev type) { CHECK(k.d.eventsWithin(++n) && k.d.log.back().data == m && k.d.log.back().type == type); };
  k.p.send(frame(1, "Hel", false) + frame(0, "lo"));
  want("Hello", Ev::Text);
  k.p.send(frame(2, "", false) + frame(0, "", false) + frame(0, ""));
  want("", Ev::Binary);
  k.p.send(frame(1, "", false) + frame(0, "x", false) + frame(0, "", false) + frame(0, "y"));
  want("xy", Ev::Text);
  k.p.send(frame(1, "a", false));                                              // with pauses, pings and pongs in between
  Sim::sleep(30);
  k.p.send(frame(9, "one") + frame(10, "unasked"));
  Sim::sleep(30);
  k.p.send(frame(0, "b", false) + frame(9, noise(125)));
  Sim::sleep(30);
  CHECK(k.d.log.size() == n);
  k.p.send(frame(0, "c"));
  want("abc", Ev::Text);
  Frame f;
  CHECK(k.p.next(f) && f.op == 10 && f.data == "one");
  CHECK(k.p.next(f) && f.op == 10 && f.data.size() == 125);
  Bytes u = "caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80 \xE0\xA4\xA8\xE0\xA4\xAE";  // characters cut in the middle
  for (size_t i = 0; i <= u.size(); i++) { k.p.send(frame(1, u.substr(0, i), false) + frame(0, u.substr(i))); want(u, Ev::Text); }
  Bytes all, wire;                                                               // 300 parts
  for (int i = 0; i < 300; i++) { Bytes s = noise(i % 40); all += s; wire += frame(i ? 0 : 2, s, i == 299); }
  k.p.send(wire);
  want(all, Ev::Binary);
  k.p.send(frame(1, "bye", false) + closeFrame(1000));                         // closed in the middle of a message
  CHECK(k.p.next(f) && f.op == 8);
  CHECK(k.d.closedWithin() && k.d.log.size() == n + 1);
}

TEST(receive_invalid_frames) {
  Link k;
  for (int rsv = 1; rsv < 8; rsv++) ends(k, frame(1, "x", true, rsv), 1002, "RSV bits");
  ends(k, frame(9, "x", true, 4), 1002, "RSV bit in a ping");
  for (int op : {3, 4, 5, 6, 7, 11, 12, 13, 14, 15}) ends(k, frame(op, "x"), 1002, "unknown opcode");
  ends(k, frame(0, "x"), 1002, "continuation without start");
  ends(k, frame(0, "x", false), 1002, "continuation without start");
  ends(k, text("ok") .substr(0, 0) + frame(1, "a", false) + frame(1, "b"), 1002, "new message inside a message");
  ends(k, frame(1, "a", false) + frame(2, "b", false), 1002, "new message inside a message");
  for (int op : {8, 9, 10}) {
    ends(k, frame(op, "12", false), 1002, "control frame in parts");
    ends(k, frame(op, letters(126)).substr(0, 4), 1002, "long control frame");
    ends(k, frame(op, letters(300), true, 0, nullptr, 127).substr(0, 10), 1002, "control frame with a 64-bit length");
  }
}

TEST(receive_split_everywhere) {                  // the same stream cut at every byte, and one byte at a time
  Link k;
  Bytes b200 = noise(200), stream = text("split") + frame(9, "pin") + binary(b200) + frame(1, "ab", false) + frame(9, "") +
      frame(0, "cd") + frame(2, "long form", true, 0, nullptr, 127) + frame(1, "masked", true, 0, "\x01\x02\x03\x04");
  const Bytes want[] = {"split", b200, "abcd", "long form", "masked"};
  size_t n = 1;
  auto check = [&] {
    CHECK(k.d.eventsWithin(n + 5, 100));
    for (int i = 0; i < 5; i++) CHECK(k.d.log.size() > n + i && k.d.log[n + i].data == want[i]);
    n += 5;
    Frame f;
    CHECK(k.p.next(f) && f.op == 10 && f.data == "pin");
    CHECK(k.p.next(f) && f.op == 10 && f.data == "");
  };
  for (size_t cut = 1; cut < stream.size(); cut++) {
    k.p.send(stream.substr(0, cut));
    Sim::sleep(kLwip ? 6 : 3);
    k.p.send(stream.substr(cut));
    check();
  }
  for (char c : stream) { k.p.send(Bytes(1, c)); Sim::sleep(2); }
  check();
  CHECK(k.d.open() && k.d.log.size() == n);
}

TEST(receive_many_at_once) {
  Link k;
  Bytes s;
  for (int i = 0; i < 1000; i++) s += text(std::to_string(i));
  k.p.send(s);
  CHECK(k.d.eventsWithin(1001, 5000));
  bool right = true;
  for (int i = 0; i < 1000; i++) right = right && k.d.log[i + 1].data == std::to_string(i);
  CHECK(right);
  s.clear();
  for (int i = 0; i < 100; i++) s += frame(9, std::to_string(i));             // each ping gets its answer, in order
  k.p.send(s);
  Frame f;
  for (int i = 0; i < 100; i++) CHECK(k.p.next(f) && f.op == 10 && f.data == std::to_string(i) && f.masked);
  for (size_t n : {0, 1, 124, 125}) {
    Bytes m = noise(n);
    k.p.send(frame(9, m));
    CHECK(k.p.next(f) && f.op == 10 && f.data == m);
  }
  k.p.send(frame(10, "nobody asked"));
  Sim::sleep(50);
  CHECK(k.d.open());
}

TEST(close_from_the_server) {
  Link k;
  for (int code : {1000, 1001, 1002, 1003, 1007, 1008, 1009, 1010, 1011, 1012, 3000, 4000, 4999})
    for (const char* why : {"", "going home", "0123456789012345678901234567890123456789012345678901234567890123456789"
                            "01234567890123456789012345678901234567890123456789012"})
      ends(k, closeFrame(code, why), code, "server closes");
  ends(k, frame(8, ""), 1000, "close without a code");
  ends(k, frame(8, "x"), 1000, "close with half a code");
  ends(k, closeFrame(1000) + text("too late"), 1000, "data after the goodbye");
  size_t before = k.d.log.size();                                              // last words are still delivered
  k.p.send(text("last words") + closeFrame(1000));
  k.p.end();
  CHECK(k.d.eventsWithin(before + 2) && k.d.log[before].data == "last words" && k.d.log[before + 1].type == Ev::Disconnected);
}

TEST(link_cut) {
  Link k;
  Bytes half[] = {"", text("complete"), binary(noise(500)).substr(0, 1), binary(noise(500)).substr(0, 3), binary(noise(500)).substr(0, 300),
                  frame(1, "part", false), frame(1, "part", false) + frame(9, "x").substr(0, 2), frame(8, "").substr(0, 1)};
  for (int how = 0; how < 3; how++) for (const Bytes& h : half) {
    size_t before = k.d.log.size(), messages = h == half[1];
    uint32_t t0 = Sim::now();
    k.p.send(h);
    if (how == 2) Sim::sleep(10);
    if (how == 0) k.p.end();
    if (how == 1) k.p.halfClose();
    if (how == 2) {                               // a RST; lwIP only sends one when something is left unread
      k.d.post([&] { k.d.ws->sendText("unread", 6); });
      Sim::sleep(kLwip ? 1 : 5);
      k.p.reset();
    }
    CHECK(k.d.closedWithin(100));
    NEAR(k.d.log.back().at, t0, 60);
    CHECK(k.d.log.size() == before + 1 + messages);
    CHECK(k.again());
    k.p.send(text("clean start"));                // nothing of the old frame is left
    CHECK(k.d.eventsWithin(before + 3 + messages) && k.d.log.back().data == "clean start");
  }
}

// ------------------------------------------------------------------------------------------ sending
TEST(send_sizes) {
  Link k;
  Bytes last;
  std::vector<size_t> sizes;
  for (size_t i = 0; i < 300; i++) sizes.push_back(i);
  for (size_t i = 1080; i < 1110; i++) sizes.push_back(i);
  for (size_t i : {513, 1025, 1439, 1440, 2184, 2191, 2192, 2193, 3291, 3292, 3293, 4096, 15360, 40000, 65534, 65535}) sizes.push_back(i);
  int same = 0;
  for (size_t s : sizes)
    for (bool isText : {true, false}) {
      Bytes m = isText ? letters(s) : noise(s);
      int calls = Stack::count.sends;
      bool ok = false;
      k.d.post([&] { ok = isText ? k.d.ws->sendText(m.data(), m.size()) : k.d.ws->sendBinary((const uint8_t*)m.data(), m.size()); });
      Frame f;
      if (!CHECK(k.p.next(f, 5000))) return;
      CHECK(f.op == (isText ? 1 : 2) && f.fin && !f.rsv && f.masked && f.shortest && f.data == m);
      same += f.mask == last;
      last = f.mask;
      Sim::sleep(5);
      CHECK(ok);
      if (s <= 1092) EQ(Stack::count.sends - calls, 1);                       // one piece
    }
  CHECK(same < 2);                                                             // a new mask for every frame
  CHECK(k.d.open());
  Bytes m = noise(65536);
  k.d.run([&] {                                                                // does not fit the 16-bit length
    CHECK(!k.d.ws->sendBinary((const uint8_t*)m.data(), m.size()));
    CHECK(!k.d.ws->sendText(m.data(), 100000));
    CHECK(k.d.ws->sendText("still here", 10));
  });
  Frame f;
  CHECK(k.p.next(f) && f.data == "still here");
}

TEST(send_when_not_open) {
  auto refused = [](Device& d) {
    d.run([&] { CHECK(!d.ws->sendText("x", 1)); CHECK(!d.ws->sendBinary((const uint8_t*)"x", 1)); CHECK(!d.ws->open()); });
  };
  Listener l;
  Device d;
  refused(d);                                     // before begin()
  d.run([&] { d.ws->loop(); d.ws->stop(); d.ws->stop(); });
  CHECK(d.log.empty());
  d.begin(l.port);
  Peer p;
  CHECK(p.accept(l));
  refused(d);                                     // connecting / waiting for the answer
  CHECK(p.readRequest());
  refused(d);
  CHECK(p.in.empty());
  p.send(p.answer());
  CHECK(d.openWithin());
  p.end();
  CHECK(d.closedWithin());
  refused(d);                                     // waiting for the next try
  CHECK(p.open(l) && d.openWithin());
  d.run([&] { d.ws->stop(); });
  refused(d);
  Frame f;
  CHECK(p.next(f) && f.op == 8 && f.data == "\x03\xE8");                       // stop() says goodbye with 1000
  CHECK(p.gone(100));
  Sim::sleep(8000);
  CHECK(!p.accept(l, 0));                         // and stays away
  CHECK(d.order() == "CDCD");
}

TEST(send_in_small_pieces) {                      // the network takes only a few bytes at a time, with every harmless error
  Link k;
  for (int most : {1, 2, 3, 7, 100, 1099}) {
    int turn = 0;
    Stack::onSend = [&](int, const void*, size_t n) -> ssize_t {
      static const int errors[] = {EAGAIN, EWOULDBLOCK, EINTR, ENOMEM};
      if (++turn % 5 == 0) return -errors[turn / 5 % 4];
      if (turn % 11 == 0) return 0;
      return std::min((size_t)most, n);
    };
    for (size_t s : {0, 5, 125, 126, 513, 1025, 1092, 1093, 2300}) {
      Bytes m = noise(s);
      k.d.post([&] { CHECK(k.d.ws->sendBinary((const uint8_t*)m.data(), m.size())); });
      Frame f;
      CHECK(k.p.next(f, 5000) && f.data == m && f.masked);
    }
    Stack::onSend = nullptr;
  }
  CHECK(k.d.open());
}

TEST(send_fails) {
  Link k;
  for (int e : {ECONNRESET, EPIPE, ENOTCONN, EHOSTUNREACH, ECONNABORTED, EBADF, EIO}) {
    size_t before = k.d.log.size();
    Stack::onSend = [=](int, const void*, size_t) -> ssize_t { return -e; };
    k.d.run([&] {
      CHECK(!k.d.ws->sendText("x", 1));
      CHECK(k.d.log.size() == before + 1);        // told at once
      CHECK(!k.d.ws->sendText("x", 1));           // and only once
    });
    Stack::onSend = nullptr;
    CHECK(k.d.log.size() == before + 1);
    CHECK(k.again());
  }
  // the pong or the ping can't be sent
  size_t before = k.d.log.size();
  Stack::onSend = [=](int, const void*, size_t) -> ssize_t { return -EPIPE; };
  k.p.send(frame(9, "x") + text("not read any more"));
  CHECK(k.d.eventsWithin(before + 1) && k.d.log.back().type == Ev::Disconnected);
  Stack::onSend = nullptr;
  CHECK(k.again());
  before = k.d.log.size();
  Stack::onSend = [=](int, const void*, size_t) -> ssize_t { return -EPIPE; };
  CHECK(k.d.eventsWithin(before + 1, 10100) && k.d.log.back().type == Ev::Disconnected);
  Stack::onSend = nullptr;
  CHECK(k.again());
  CHECK(k.d.number(Ev::Connected) == k.d.number(Ev::Disconnected) + 1);
}

// The header promises that a send waits at most kSendTimeoutMs.
static uint32_t timed(Link& k, size_t bytes, bool* ok) {
  Bytes m = noise(bytes);
  uint32_t took = 0;
  k.d.run([&] {
    uint32_t t0 = Sim::now();
    *ok = k.d.ws->sendBinary((const uint8_t*)m.data(), m.size());
    took = Sim::now() - t0;
  }, 200000);
  return took;
}

TEST(server_stops_reading) {
  Stack::sendBuffer = 4608;
  Link k(2304);
  size_t before = k.d.log.size();
  uint32_t t0 = Sim::now();
  int sent = 0;
  bool ok = true;
  uint32_t took = 0;
  while (ok && sent < 2000) { took = timed(k, 513, &ok); sent += ok; }         // the microphone's stream
  CHECK(sent > 5);
  CHECK(!ok);
  NEAR(took, WsClient::kSendTimeoutMs, 5);
  CHECK(k.d.log.size() == before + 1 && k.d.log.back().type == Ev::Disconnected);
  if (kLwip) NEAR(Sim::now() - t0, 5000, 200);                                 // Linux finds room for a little more now and then
  k.p.end();
  CHECK(k.again());
  // the same for the answer to a ping, inside loop()
  before = k.d.log.size();
  k.d.longest = 0;
  Bytes pings;
  for (int i = 0; i < 400; i++) pings += frame(9, noise(125));
  Stack::sendBuffer = 0;
  int32_t left = pings.size(), at = 0;
  while (left > 0 && k.d.open() && Sim::now() - k.d.at(before - 1) < 20000) {   // send without reading
    ssize_t n = send(k.p.fd, pings.data() + at, left, MSG_DONTWAIT | MSG_NOSIGNAL);
    if (n > 0) { at += n; left -= n; }
    else Sim::sleep(1);
  }
  CHECK(k.d.closedWithin(20000));
  CHECK(k.d.longest <= WsClient::kSendTimeoutMs + 5);
  CHECK(k.d.longest >= 4900);
}

TEST(server_reads_slowly) {                       // some progress all the time, but too slow: still kSendTimeoutMs at most
  for (int part : {700, 60}) {
    Link k;
    uint32_t next = 0;
    Stack::onSend = [&](int, const void*, size_t n) -> ssize_t {
      if ((int32_t)(Sim::now() - next) < 0) return -EAGAIN;
      next = Sim::now() + 900;
      return std::min((size_t)part, n);
    };
    Stack::onSelect = [&](uint32_t ms) {
      uint32_t left = (int32_t)(next - Sim::now()) < 0 ? 0 : next - Sim::now();
      Sim::sleep(std::min(ms, left));
      return left <= ms ? 1 : 0;
    };
    bool ok = true;
    uint32_t took = timed(k, 1025, &ok);
    T::check(took <= WsClient::kSendTimeoutMs, __FILE__, __LINE__, "1025 bytes: took <= kSendTimeoutMs", std::to_string(took));
    CHECK(ok == (part == 700));
    if (!k.d.open()) { Stack::onSend = nullptr; Stack::onSelect = nullptr; CHECK(k.again()); next = 0; continue; }
    took = timed(k, 15000, &ok);
    T::check(took <= WsClient::kSendTimeoutMs, __FILE__, __LINE__, "15000 bytes: took <= kSendTimeoutMs", std::to_string(took));
    CHECK(!ok);
  }
}

TEST(select_fails_while_sending) {                // ESP-IDF's select() needs memory and fails at once without it
  Link k;
  int calls = 0;
  Stack::onSend = [](int, const void*, size_t) -> ssize_t { return -EAGAIN; };
  Stack::onSelect = [&](uint32_t ms) { if (++calls > 6000) Sim::sleep(ms); return -ENOMEM; };
  bool ok = true;
  uint32_t took = timed(k, 513, &ok);
  CHECK(!ok);
  CHECK(took <= WsClient::kSendTimeoutMs);
  T::check(calls < 6000, __FILE__, __LINE__, "waits instead of spinning", std::to_string(calls) + " calls");
}

// ------------------------------------------------------------------------------------------ heartbeat
TEST(heartbeat_answered) {
  Link k;
  uint32_t last = k.p.greetedAt;
  Frame f;
  for (int i = 0; i < 12; i++) {
    CHECK(k.p.next(f, 11000) && f.op == 9 && f.data.empty() && f.masked);
    NEAR(f.at - last, 10001, 6);
    last = f.at;
    Sim::sleep(i % 3 * 1900);                     // answers up to 3.8 s late are fine
    k.p.send(frame(10, f.data));
  }
  CHECK(k.d.open() && k.d.order() == "C");
}

TEST(heartbeat_silence) {                         // no answer any more: pings after 10 and 14 s, the end after 18 s
  Link k;
  Frame f;
  uint32_t t0 = k.p.greetedAt;
  CHECK(k.p.next(f, 11000) && f.op == 9);
  NEAR(f.at - t0, 10001, 8);
  CHECK(k.p.next(f, 5000) && f.op == 9);
  NEAR(f.at - t0, 14002, 10);
  CHECK(k.p.next(f, 5000) && f.op == 8 && f.data == "\x03\xE8");
  NEAR(f.at - t0, 18003, 12);
  CHECK(k.p.gone(50));
  CHECK(k.d.order() == "CD");
  NEAR(k.d.at(1) - t0, 18003, 12);
  // silent from the start: pings after 0 and 4 s, the end after 8 s
  CHECK(k.p.open(k.l) && k.d.openWithin());
  t0 = k.d.log.back().at;
  CHECK(k.p.read(f, 100) && f.op == 9);
  CHECK(k.p.read(f, 5000) && f.op == 9);
  NEAR(f.at - t0, 4002, 8);
  CHECK(k.p.read(f, 5000) && f.op == 8);
  NEAR(k.d.log.back().at - t0, 8003, 10);
  // one missed answer, then one in time: the count starts again
  CHECK(k.again());
  CHECK(k.p.next(f, 11000) && k.p.next(f, 5000) && f.op == 9);
  Sim::sleep(3000);
  k.p.send(frame(10, ""));
  uint32_t pinged = f.at;
  CHECK(k.p.next(f, 11000) && f.op == 9);
  NEAR(f.at - pinged, 10001, 8);
  CHECK(k.p.next(f, 5000) && f.op == 9);
  CHECK(k.d.open());
  CHECK(k.p.next(f, 5000) && f.op == 8);
  // any message counts as a sign of life
  CHECK(k.again());
  size_t n = k.d.log.size();
  for (int i = 0; i < 60; i++) { k.p.send(text("tick")); Sim::sleep(1000); }
  CHECK(k.d.open() && k.d.log.size() == n + 60);
}

TEST(heartbeat_off_and_other_settings) {
  Listener l;
  Device d;
  d.run([&] { d.ws->setHeartbeat(0, 0, 0); d.ws->begin(Stack::kPhone, l.port, "/", onWsEvent); });
  Peer p;
  CHECK(p.open(l) && d.openWithin());
  Sim::sleep(200000);
  p.pump();
  CHECK(d.open() && p.in.empty());
  d.run([&] { d.ws->setHeartbeat(1000, 300, 0); });                           // 0 misses = only ping, never give up
  Sim::sleep(30000);
  p.pump();
  CHECK(d.open() && p.in.size() >= 6 * 25);
  d.run([&] { d.ws->setHeartbeat(1000, 300, 5); });
  uint32_t t0 = Sim::now();
  CHECK(d.closedWithin(5000));
  CHECK(Sim::now() - t0 < 2700);
}

// ------------------------------------------------------------------------------------------ calls from the handler
TEST(handler_does_everything) {
  enum Act { SendText, SendBinary, Stop, BeginSame, BeginOther, StopBegin, BeginStop, BeginTwice, SendStop, SendBegin, StopStop, kActs };
  for (Ev on : {Ev::Connected, Ev::Text, Ev::Binary, Ev::Disconnected})
    for (int act = 0; act < kActs; act++)
      for (int cause = 0; cause < (on == Ev::Disconnected ? 4 : 1); cause++) {
        Listener l, other;
        Device d;
        bool acted = false, inside = false;
        int nested = 0, depth = 0;
        d.also = [&](Ev e, const uint8_t* data, size_t n) {
          depth++;
          nested = std::max(nested, depth);
          if (e == on && !acted) {
            acted = inside = true;
            Bytes copy = data ? Bytes((const char*)data, n) : "";
            WsClient& w = *d.ws;
            auto begin = [&](Listener& to) { w.begin(Stack::kPhone, to.port, "/", onWsEvent); };
            bool open = on != Ev::Disconnected;
            if (act == SendText) CHECK(w.sendText("from the handler", 16) == open);
            if (act == SendBinary) CHECK(w.sendBinary((const uint8_t*)"\0\1\2", 3) == open);
            if (act == Stop) w.stop();
            if (act == BeginSame) begin(l);
            if (act == BeginOther) begin(other);
            if (act == StopBegin) { w.stop(); begin(other); }
            if (act == BeginStop) { begin(other); w.stop(); }
            if (act == BeginTwice) { begin(l); begin(other); }
            if (act == SendStop) { w.sendText("last", 4); w.stop(); }
            if (act == SendBegin) { w.sendText("last", 4); begin(other); }
            if (act == StopStop) { w.stop(); w.stop(); }
            if (data) CHECK(copy == Bytes((const char*)data, n));             // still valid afterwards
            inside = false;
          }
          depth--;
        };
        uint32_t t0 = Sim::now();
        d.begin(l.port);
        Peer p;
        if (cause == 0) {
          CHECK(p.open(l) && d.eventsWithin(1));
          if (on == Ev::Text || on == Ev::Binary) p.send(text("t1") + binary("b1") + text("t2"));
          if (on == Ev::Disconnected) p.send(closeFrame(1000));
        }
        if (cause == 1) { CHECK(p.open(l) && d.openWithin()); p.end(); }       // cut
        if (cause == 2) { CHECK(p.accept(l) && p.readRequest()); p.send("HTTP/1.1 404 Not Found\r\n\r\n"); }
        if (cause == 3) { CHECK(p.open(l) && d.openWithin()); d.run([&] { d.ws->stop(); }); }
        CHECK(Sim::wait([&] { return acted && !inside; }, 3000));
        bool toOther = act == BeginOther || act == StopBegin || act == BeginTwice || act == SendBegin;
        bool silent = act == Stop || act == BeginStop || act == SendStop || act == StopStop ||
                      (cause == 3 && (act == SendText || act == SendBinary));  // stopped, and nothing starts it again
        Peer q;
        if (toOther) {
          CHECK(q.open(other, 200));                                          // at once, at the new address
          CHECK(d.openWithin(100));
          q.send(text("here"));
          CHECK(Sim::wait([&] { return d.log.back().data == "here"; }, 100));
        } else if (silent) {
          Sim::sleep(6000);
          CHECK(!d.open());
          CHECK(!q.accept(l, 0) && !q.accept(other, 0));
        } else if (act == BeginSame) {
          CHECK(q.open(l, 200) && d.openWithin(100));
        } else if (on == Ev::Disconnected) {                                  // only sent something: normal retry
          CHECK(q.open(l, 2600) && d.openWithin(100));
          NEAR(q.acceptedAt - d.at(cause == 2 ? 0 : 1), 2500, 10);
        } else {
          CHECK(d.open());
          Frame f;
          CHECK(p.next(f) && (f.data == "from the handler" || f.data == Bytes("\0\1\2", 3)));
          if (on != Ev::Connected) CHECK(Sim::wait([&] { return d.order() == "CTBT"; }, 100));
        }
        if (act != SendText && act != SendBinary && on != Ev::Disconnected) {  // the old server was told goodbye
          Frame f;
          bool bye = false;
          while (p.next(f, 100)) bye = bye || (f.op == 8 && f.data == "\x03\xE8");
          T::check(bye, __FILE__, __LINE__, "goodbye to the old server", "event " + std::to_string((int)on) + " action " + std::to_string(act));
          CHECK(p.over);
        }
        CHECK(nested <= 2);
        CHECK(Sim::now() - t0 < 20000);
      }
}

// The connection breaks during a send inside the handler. The handler must not be called a second time before it
// is done: net.cpp would tell the application "link down" first and "link up" afterwards.
TEST(handler_send_fails) {
  enum Then { Nothing, Stop, Begin, StopBegin, kThens };
  for (Ev on : {Ev::Connected, Ev::Text, Ev::Binary})
    for (int then = 0; then < kThens; then++) {
      Listener l, other;
      Device d;
      bool once = false, finished = false;
      int depth = 0;
      Bytes upTo = on == Ev::Connected ? "C" : on == Ev::Text ? "CT" : "CTB";
      d.also = [&](Ev e, const uint8_t* data, size_t n) {
        depth++;
        if (then == Nothing) CHECK(depth == 1);
        if (e == on && !once) {
          once = true;
          Bytes copy = data ? Bytes((const char*)data, n) : "";
          Stack::onSend = [](int, const void*, size_t) -> ssize_t { return -ECONNRESET; };
          CHECK(!d.ws->sendText("a", 1));
          Stack::onSend = nullptr;
          CHECK(!d.ws->open());
          CHECK(!d.ws->sendBinary((const uint8_t*)"b", 1));
          CHECK(d.order() == upTo);                                            // not told yet
          if (then == Stop || then == StopBegin) { d.ws->stop(); CHECK(d.order() == upTo + "D"); }
          if (then == Begin || then == StopBegin) { d.ws->begin(Stack::kPhone, other.port, "/", onWsEvent); CHECK(d.order() == upTo + "D"); }
          if (data) CHECK(copy == Bytes((const char*)data, n));
          finished = true;
        }
        depth--;
      };
      d.begin(l.port);
      Peer p, q;
      CHECK(p.open(l));
      p.send(text("one") + binary("two") + text("three"));
      CHECK(Sim::wait([&] { return finished; }, 1000));
      Sim::sleep(5);
      CHECK(d.order().substr(0, upTo.size() + 1) == upTo + "D");               // told once, right afterwards
      if (then == Nothing) CHECK(d.order() == upTo + "D" && p.open(l, 2600) && d.openWithin());
      if (then == Stop) { Sim::sleep(6000); CHECK(d.order() == upTo + "D" && !p.accept(l, 0)); }
      if (then >= Begin) CHECK(q.open(other, 200) && d.openWithin() && d.order() == upTo + "DC");
    }
}

static Bytes second;                              // what another handler was told
TEST(handler_changes) {                           // begin() with another handler: each one hears of its own connection only
  auto other = [](Ev e, const uint8_t*, size_t) { second += "CDTB"[(int)e]; };
  for (int how = 0; how < 3; how++) {
    Listener l, l2;
    Device d;
    Peer p, q;
    second.clear();
    d.also = [&](Ev e, const uint8_t*, size_t) {
      if (e != Ev::Text) return;
      if (how == 2) { Stack::onSend = [](int, const void*, size_t) -> ssize_t { return -EPIPE; }; d.ws->sendText("x", 1); Stack::onSend = nullptr; }
      d.ws->begin(Stack::kPhone, l2.port, "/", other);
    };
    d.begin(l.port);
    CHECK(p.open(l) && d.openWithin());
    if (how == 0) d.run([&] { d.ws->begin(Stack::kPhone, l2.port, "/", other); });
    else p.send(text("go"));
    CHECK(q.open(l2, 1000) && Sim::wait([] { return second == "C"; }, 100));
    CHECK(d.order() == (how ? "CTD" : "CD"));
    q.end();
    CHECK(Sim::wait([] { return second == "CD"; }, 100));
  }
}

TEST(chatty_handler) {                            // sends from every event, as net.cpp does with HELLO/STAT/INFO
  Link k;
  int got = 0;
  k.d.also = [&](Ev e, const uint8_t*, size_t n) {
    if (e == Ev::Connected) for (int i = 0; i < 3; i++) k.d.ws->sendText("HELLO", 5);
    if (e == Ev::Text) { Bytes m = noise(n); k.d.ws->sendText(m.data(), n); k.d.ws->sendBinary((const uint8_t*)m.data(), n); }
  };
  for (int i = 0; i < 100; i++) k.p.send(text(letters(i * 7)));
  Frame f;
  while (got < 200 && k.p.next(f, 1000)) { CHECK(f.data.size() == (size_t)(got / 2 * 7) && f.op == 1 + got % 2); got++; }
  CHECK(got == 200);
  k.p.end();
  CHECK(k.p.open(k.l));
  for (int i = 0; i < 3; i++) CHECK(k.p.next(f) && f.data == "HELLO");
}

// ------------------------------------------------------------------------------------------ many times
TEST(two_hundred_connections) {
  Listener l, other;
  Device d;
  int files = 0;
  size_t heap = 0;
  Peer p;
  for (int i = 0; i < 212; i++) {
    if (i == 12) { files = Stack::openFiles(); std::vector<Stack::Packet>().swap(Stack::air.log); heap = HEAP(); }
    Listener& to = i % 7 == 6 ? other : l;
    d.begin(to.port);
    if (!CHECK(p.open(to) && d.openWithin())) return;
    p.send(text("hi") + frame(1, letters(i * 20), false));                     // an unfinished message is in memory
    Sim::sleep(8);
    CHECK(d.number(Ev::Text) == 1);
    if (i % 5) p.pump();                                                       // nothing unread: FIN, otherwise RST
    switch (i % 6) {
      case 0: p.end(); break;
      case 1: p.send(closeFrame(1001)); break;
      case 2: d.run([&] { d.ws->stop(); }); break;
      case 3: d.post([&] { d.ws->sendText("x", 1); }); Sim::sleep(1); p.reset(); break;
      case 4: p.send(frame(3, "bad")); break;
      case 5: d.begin(to.port); CHECK(p.open(to) && d.openWithin()); d.run([&] { d.ws->stop(); }); break;
    }
    CHECK(d.closedWithin());
    CHECK(d.order() == (i % 6 == 5 ? "CTDCD" : "CTD"));
    p.end();
    Sim::sleep(20);
    d.log.clear();
    d.log.shrink_to_fit();
  }
  d.run([&] { d.ws->stop(); });
  Sim::sleep(kLwip ? 130000 : 10);                // lwIP remembers closed connections for 2 minutes (TIME_WAIT)
  EQ(Stack::openFiles(), files);
  EQ(Stack::remembered(), 0);
  p.in.shrink_to_fit(); p.request.shrink_to_fit();
  std::vector<Stack::Packet>().swap(Stack::air.log);
  long more = (long)HEAP() - (long)heap;
  T::check(more < 600, __FILE__, __LINE__, "no memory lost in 200 connections", std::to_string(more) + " bytes");
  EQ(Stack::count.closes, Stack::count.sockets);
}

TEST(random_streams) {                            // valid frames in random pieces, compared with what went in
  Link k;
  for (int round = 0; round < 60; round++) {
    size_t n = k.d.log.size();
    std::vector<std::pair<int, Bytes>> want;
    std::vector<Bytes> pongs;
    Bytes wire;
    auto control = [&] {
      while (rnd() % 4 == 0) {
        Bytes m = noise(rnd() % 126);
        if (rnd() % 2) { wire += frame(9, m); pongs.push_back(m); } else wire += frame(10, m);
      }
    };
    auto piece = [&](int op, const Bytes& m, bool fin) {
      char mask[4];
      for (auto& c : mask) c = rnd();
      int form = rnd() % 8 == 0 ? 127 : m.size() < 126 && rnd() % 8 == 0 ? 126 : 0;
      wire += frame(op, m, fin, 0, rnd() % 4 == 0 ? mask : nullptr, form);
    };
    for (int i = rnd() % 20 + 1; i > 0; i--) {
      int op = 1 + rnd() % 2, parts = rnd() % 3 ? 1 : 1 + rnd() % 5;
      Bytes all;
      for (int j = 0; j < parts; j++) {
        control();
        Bytes m = noise(rnd() % 4 == 0 ? rnd() % 3000 : rnd() % 200);
        piece(j ? 0 : op, m, j == parts - 1);
        all += m;
      }
      want.push_back({op, all});
    }
    for (size_t at = 0; at < wire.size();) {
      size_t m = rnd() % 3 == 0 ? rnd() % 6 + 1 : rnd() % 1500 + 1;
      k.p.send(wire.substr(at, m));
      at += m;
      if (rnd() % 3 == 0) Sim::sleep(rnd() % 4);
    }
    if (!CHECK(k.d.eventsWithin(n + want.size(), kLwip ? 60000 : 1000))) return;
    bool same = k.d.log.size() == n + want.size();
    for (size_t i = 0; same && i < want.size(); i++)
      same = k.d.log[n + i].data == want[i].second && k.d.log[n + i].type == (want[i].first == 1 ? Ev::Text : Ev::Binary);
    CHECK(same);
    Frame f;
    for (auto& m : pongs) {
      bool ok = k.p.next(f);
      if (ok && f.op == 9) { k.p.send(frame(10, f.data)); ok = k.p.next(f); }  // its own ping every 10 s
      CHECK(ok && f.op == 10 && f.data == m);
    }
  }
  CHECK(k.d.open());
}

TEST(garbage) {                                   // must never crash, hang or call the handler out of order
  Listener l;
  Device d;
  d.begin(l.port);
  for (int round = 0; round < 300; round++) {
    Peer p;
    if (!CHECK(p.accept(l) && p.readRequest())) return;
    Bytes s = p.answer();
    int kind = round % 4;
    if (kind == 0) s = noise(rnd() % 3000);
    if (kind == 1) for (int i = rnd() % 3 + 1; i > 0; i--) s[rnd() % s.size()] ^= 1 << rnd() % 8;
    if (kind >= 2) {
      Bytes w;
      for (int i = 0; i < 6; i++) w += frame(rnd() % 3 ? rnd() % 3 : rnd() % 16, noise(rnd() % 300), rnd() % 4, rnd() % 12 ? 0 : 1 + rnd() % 7);
      if (kind == 3) for (int i = 0; i < 10; i++) w[rnd() % w.size()] = rnd();
      s += w;
    }
    p.send(s);
    Sim::sleep(30);
    p.end();
    CHECK(d.closedWithin(100));
    d.run([&] { d.ws->begin(Stack::kPhone, l.port, "/", onWsEvent); });
  }
  CHECK(d.number(Ev::Connected) >= 150);
}

// ------------------------------------------------------------------------------------------ the radio (lwIP only)
#if ON_LWIP
TEST(one_message_one_packet) {                    // what net.cpp sends most must not be cut into two packets
  Link k;
  for (size_t n : {5, 513, 1025, 1092}) {
    Stack::air.log.clear();
    Bytes m = noise(n);
    k.d.run([&] { k.d.ws->sendBinary((const uint8_t*)m.data(), n); });
    Frame f;
    CHECK(k.p.next(f) && f.data == m);
    int packets = 0;
    for (auto& a : Stack::air.log) packets += a.up && a.length;
    EQ(packets, 1);
  }
}

TEST(phone_vanishes) {                            // out of range: nothing arrives any more, no FIN, no RST
  for (int streaming = 0; streaming < 2; streaming++) {
    Link k;
    uint32_t t0 = k.p.greetedAt;
    Sim::sleep(500);
    Stack::air.dead = true;
    uint32_t dead = Sim::now();
    if (!streaming) {
      CHECK(k.d.closedWithin(30000));
      NEAR(k.d.at(1) - t0, 18003, 10);
      CHECK(k.d.longest <= 2);
    } else {                                      // the microphone runs: 31 frames of 513 bytes a second
      bool ok = true;
      Bytes m = noise(513);
      while (ok && Sim::now() - dead < 30000) {
        k.d.run([&] { ok = k.d.ws->sendBinary((const uint8_t*)m.data(), m.size()); });
        Sim::sleep(32);
      }
      CHECK(!ok);
      NEAR(k.d.at(1) - dead, 5400, 300);          // 5760 bytes fit in the buffer, then 5 s
      CHECK(k.d.longest <= WsClient::kSendTimeoutMs + 5);
    }
    size_t n = k.d.log.size();
    Sim::sleep(20000);                            // tries go on: 5 s without an answer + 2.5 s pause
    CHECK(k.d.log.size() >= n + 2);
    NEAR(k.d.at(n) - k.d.at(n - 1), 7501, 10);
    Stack::air.dead = false;
    CHECK(k.d.openWithin(1) || k.p.open(k.l, 9000));
    CHECK(k.d.openWithin(200));
  }
}

TEST(wifi_lost) {                                 // no route: connect() fails at once, sends too
  Link k;
  Stack::setRoute(false);
  Sim::sleep(10);
  bool ok = true;
  uint32_t took = timed(k, 100, &ok);
  CHECK(!ok && took < 5);
  CHECK(k.d.order() == "CD");
  CHECK(k.d.eventsWithin(5, 9000));
  for (int i = 2; i < 5; i++) NEAR(k.d.at(i) - k.d.at(i - 1), 2500, 8);
  Stack::setRoute(true);
  CHECK(k.p.open(k.l, 2600) && k.d.openWithin());
  CHECK(k.d.longest <= 5);
}

TEST(goodbye_arrives) {                           // stop() with data still in the buffer: all of it gets there
  Link k;
  Stack::air.delayMs = 40;
  Bytes m = noise(5000);
  k.d.run([&] {
    CHECK(k.d.ws->sendBinary((const uint8_t*)m.data(), m.size()));
    uint32_t t0 = Sim::now();
    k.d.ws->stop();
    CHECK(Sim::now() - t0 < 2);
  });
  Frame f;
  CHECK(k.p.next(f) && f.data == m);
  CHECK(k.p.next(f) && f.op == 8);
  CHECK(k.p.gone(500) && k.p.error == 0);
  Stack::air.delayMs = 2;
}

// The microphone streams through net.cpp's loop (a queue of 28 frames, 12 sends per pass, a screen picture now
// and then) while the radio loses packets or breaks off. What arrives must be exactly what was sent, in order.
TEST(bad_radio) {
  struct { double loss; uint32_t gone; } cases[] = {{0, 0}, {0.02, 0}, {0.1, 0}, {0, 2000}, {0, 7000}, {0.03, 1000}};
  for (auto& c : cases) {
    Listener l;
    Device d;
    std::deque<int> queue;
    std::map<int, std::vector<int>> accepted, arrived;     // connection -> numbers of the messages
    int made = 0, texts = 0, refused = 0;
    uint32_t t0 = Sim::now(), nextFrame = t0, nextPicture = t0, slowest = 0;
    static Bytes abc;
    while (abc.size() < 1100) abc += 'a' + abc.size() % 26;
    auto message = [](int link, int n, size_t size) {
      Bytes s = std::to_string(link) + ":" + std::to_string(n) + ":";
      return s + abc.substr(n % 26, size - s.size());
    };
    auto put = [&](int n, size_t size) {
      int link = d.number(Ev::Connected);
      Bytes m = message(link, n, size);
      uint32_t t = Sim::now();
      if (d.ws->sendBinary((const uint8_t*)m.data(), m.size())) accepted[link].push_back(n); else refused++;
      slowest = std::max(slowest, Sim::now() - t);
    };
    bool stop = false;
    d.perPass = [&] {
      for (; !stop && (int32_t)(Sim::now() - nextFrame) >= 0; nextFrame += 16, made++) if (queue.size() < 28) queue.push_back(made);
      for (int i = 0; i < 12 && !queue.empty(); i++) { put(queue.front(), 513); queue.pop_front(); }
      if (!stop && Sim::now() - nextPicture > 200) { nextPicture = Sim::now(); put(1000000 + made, 1025); }
    };
    d.begin(l.port);
    Peer p;
    auto listen = [&] {
      if ((p.fd < 0 || p.over) && p.accept(l, 0)) { if (p.readRequest(8000)) p.send(p.answer()); else p.end(); }
      Frame f;
      while (p.fd >= 0 && p.next(f, 0)) {
        if (f.op == 9) p.send(frame(10, f.data));
        if (f.op != 2) continue;
        int link = atoi(f.data.c_str()), n = atoi(f.data.c_str() + f.data.find(':') + 1);
        CHECK(f.data == message(link, n, n < 1000000 ? 513 : 1025));
        arrived[link].push_back(n);
      }
    };
    uint32_t nextText = t0;
    while (Sim::now() - t0 < 60000) {
      uint32_t at = Sim::now() - t0;
      Stack::air.loss = c.loss;
      Stack::air.dead = c.gone && at > 15000 && at % 15000 < c.gone;
      listen();
      if ((int32_t)(Sim::now() - nextText) >= 0 && p.fd >= 0) {               // the live transcript
        nextText += 700;
        Bytes t = text("live transcript");
        texts += ::send(p.fd, t.data(), t.size(), MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)t.size();
      }
      Sim::sleep(5);
    }
    Stack::air.loss = 0;
    Stack::air.dead = false;
    stop = true;
    for (int i = 0; i < 6000; i++) { listen(); Sim::sleep(5); }                // everything in the pipe arrives
    CHECK(d.open());
    int links = d.number(Ev::Connected), got = 0, extra = 0;
    for (auto& [link, a] : arrived) {
      auto& b = accepted[link];
      bool prefix = a.size() <= b.size() && std::equal(a.begin(), a.end(), b.begin());
      CHECK(prefix);
      if (link == links) CHECK(a.size() == b.size());
      for (int n : a) (n < 1000000 ? got : extra)++;
    }
    CHECK(slowest <= WsClient::kSendTimeoutMs + 5);
    CHECK(d.longest < 15000);                                                  // the watchdog of the net task
    if (c.loss == 0 && !c.gone) CHECK(got >= made - refused && refused < 5 && links == 1 && d.longest <= 2);     // refused: before it was connected
    CHECK(got > made / 20 && d.number(Ev::Text) > 0 && d.number(Ev::Text) <= texts);
    printf("    %4.0f %% lost, away %u of 15 s: %4d of %d audio frames, %2d reconnects, slowest send %u ms, slowest pass %u ms\n",
           c.loss * 100, c.gone / 1000, got, made, links - 1, slowest, d.longest);
  }
}
#endif

// ------------------------------------------------------------------------------------------ main
namespace T {
struct Entry { const char* name; void (*fn)(); };
static std::vector<Entry>& all() { static std::vector<Entry> v; return v; }
Reg::Reg(const char* name, void (*fn)()) { all().push_back({name, fn}); }
}  // namespace T

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IOLBF, 0);
  if (!kLwip || (argc > 1 && !strstr("clock_wraps_around", argv[1]))) Stack::begin();
  int bad = 0, run = 0;
  for (auto& t : T::all()) {
    if (argc > 1 && !strstr(t.name, argv[1])) continue;
    T::current = t.name;
    int f0 = T::failed, c0 = T::checks, files = Stack::openFiles();
    uint32_t t0 = Sim::now(), spins = Sim::spins();
    timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    rnd.seed(7);
    Stack::seed(1);
    t.fn();
    Stack::air = {};
    Stack::sendBuffer = 0;
    CHECK(Sim::spins() == spins);
    EQ(Stack::openFiles(), files);
    clock_gettime(CLOCK_MONOTONIC, &b);
    run++;
    bad += T::failed != f0;
    printf("%-5s %-36s %6d checks, %7.1f s of device time in %.2f s\n", T::failed == f0 ? "ok" : "FAIL", t.name, T::checks - c0,
           (Sim::now() - t0) / 1000.0, b.tv_sec - a.tv_sec + (b.tv_nsec - a.tv_nsec) / 1e9);
  }
  printf("%s: %d tests, %d checks, %d tests failed\n", Stack::kName, run, T::checks, bad);
  fflush(stdout);
  return bad ? 1 : 0;
}
