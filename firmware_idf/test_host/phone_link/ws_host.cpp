// The real client in real time, for the servers in servers.py and java/: commands on stdin, events on stdout.
//   begin | stop | interval MS | heartbeat PING PONG MISSES
//   log 0|1       print messages as they arrive: type, length, CRC-32
//   echo 0|1      the handler sends back what it gets, from inside the call
//   talk FROM TO STEP      to a server that echoes: a text and a binary message of every size, compared with what comes back
//   stream COUNT SIZE OTHER EVERY PAUSE_US     numbered binary messages at this pace; every EVERY-th one has OTHER bytes
//   say HEX | bin HEX      send this text / these bytes
//   files         number of open files
//   quit
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <deque>
#include <random>
#include <string>

#include "link_port.h"
#include "ws_client.h"

using Bytes = std::string;
static WsClient ws;
static bool logging = true, echo = false;
static std::deque<Bytes> expected;                // what the echo server has to send back
static int echoed = 0, wrong = 0;

static uint64_t micros() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000ull + t.tv_nsec / 1000; }
uint32_t linkMillis() { static uint64_t t0 = micros(); return (micros() - t0) / 1000; }
uint32_t linkRandom() { static std::mt19937 r(std::random_device{}()); return r(); }

static uint32_t crc32(const uint8_t* p, size_t n) {
  uint32_t c = ~0u;
  while (n--) { c ^= *p++; for (int i = 0; i < 8; i++) c = c >> 1 ^ (c & 1 ? 0xEDB88320 : 0); }
  return ~c;
}
static Bytes message(int k, size_t n) {           // servers.py builds the same
  static const char* A = "abcdefghijklmnopqrstuvwxyz";
  Bytes s = std::to_string(k) + ":";
  for (size_t i = s.size(); i < n; i++) s += A[(k + i) % 26];
  s.resize(n);
  return s;
}
static Bytes unhex(const char* h) {
  Bytes s;
  for (unsigned v; sscanf(h, "%2x", &v) == 1; h += 2) s += (char)v;
  return s;
}

static void onEvent(WsClient::Event e, const uint8_t* data, size_t n) {
  using Ev = WsClient::Event;
  static bool up = false;
  if (e == Ev::Connected || e == Ev::Disconnected) {
    if (e == Ev::Connected && up) printf("BAD connected twice\n");
    up = e == Ev::Connected;
    printf("%u %s\n", linkMillis(), up ? "connected" : "disconnected");
    return;
  }
  if (!up || !ws.open()) printf("BAD message without a connection\n");
  if (e == Ev::Text && data[n]) printf("BAD text without a zero at the end\n");
  if (echo && !(e == Ev::Text ? ws.sendText((const char*)data, n) : ws.sendBinary(data, n))) printf("BAD echo failed\n");
  if (!expected.empty()) {
    Bytes got((e == Ev::Text ? "T" : "B") + Bytes((const char*)data, n));
    wrong += got != expected.front();
    expected.pop_front();
    echoed++;
  } else if (logging) {
    printf("%u %s %zu %08x\n", linkMillis(), e == Ev::Text ? "text" : "binary", n, crc32(data, n));
  }
}

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  setvbuf(stdout, nullptr, _IOLBF, 0);
  fcntl(0, F_SETFL, fcntl(0, F_GETFL) | O_NONBLOCK);
  ws.setReconnectInterval(2500);                  // as in net.cpp
  ws.setHeartbeat(10000, 4000, 2);
  Bytes line;
  struct { int count = 0, size, other, every, pause, at = 0, failed = 0; uint64_t next = 0; uint32_t slowest = 0; } st;
  struct { int size = 0, to = -1, step = 1; bool text = true; } talk;
  for (;;) {
    ws.loop();
    if (talk.size <= talk.to && ws.open() && expected.size() < 16) {
      Bytes m = message(talk.size, talk.size);
      expected.push_back((talk.text ? "T" : "B") + m);
      if (!(talk.text ? ws.sendText(m.data(), m.size()) : ws.sendBinary((const uint8_t*)m.data(), m.size()))) printf("BAD send failed\n");
      if (!talk.text) talk.size += talk.step;
      talk.text = !talk.text;
    } else if (talk.to >= 0 && talk.size > talk.to && expected.empty()) {
      printf("%u talk %d back, %d wrong\n", linkMillis(), echoed, wrong);
      talk.to = -1;
      echoed = wrong = 0;
    }
    for (int i = 0; i < 12 && st.at < st.count && micros() >= st.next; i++) {
      st.next = (st.at ? st.next : micros()) + st.pause;
      Bytes m = message(st.at, st.every && st.at % st.every == st.every - 1 ? st.other : st.size);
      uint32_t t0 = linkMillis();
      st.failed += !ws.sendBinary((const uint8_t*)m.data(), m.size());
      if (linkMillis() - t0 > st.slowest) st.slowest = linkMillis() - t0;
      if (++st.at == st.count) printf("%u stream %d sent, %d failed, slowest %u ms\n", linkMillis(), st.count, st.failed, st.slowest);
    }
    char c;
    ssize_t n;
    bool more = false;
    while ((n = read(0, &c, 1)) == 1) {
      if (c != '\n') { line += c; continue; }
      more = true;
      break;
    }
    if (n == 0) return 0;                         // the test is gone
    if (more) {
      const char* s = line.c_str();
      int a, b, d, e, f;
      if (line == "begin") ws.begin(argv[1], atoi(argv[2]), argc > 3 ? argv[3] : "/", onEvent);
      else if (line == "stop") ws.stop();
      else if (line == "quit") { ws.stop(); return 0; }
      else if (sscanf(s, "interval %d", &a) == 1) ws.setReconnectInterval(a);
      else if (sscanf(s, "heartbeat %d %d %d", &a, &b, &d) == 3) ws.setHeartbeat(a, b, d);
      else if (sscanf(s, "log %d", &a) == 1) logging = a;
      else if (sscanf(s, "echo %d", &a) == 1) echo = a;
      else if (sscanf(s, "talk %d %d %d", &a, &b, &d) == 3) { talk.size = a; talk.to = b; talk.step = d; talk.text = true; }
      else if (sscanf(s, "stream %d %d %d %d %d", &a, &b, &d, &e, &f) == 5) { st = {}; st.count = a; st.size = b; st.other = d; st.every = e; st.pause = f; }
      else if (!strncmp(s, "say ", 4)) { Bytes m = unhex(s + 4); printf("%u sent %d\n", linkMillis(), ws.sendText(m.data(), m.size())); }
      else if (!strncmp(s, "bin ", 4)) { Bytes m = unhex(s + 4); printf("%u sent %d\n", linkMillis(), ws.sendBinary((const uint8_t*)m.data(), m.size())); }
      else if (line == "files") {
        int open = 0;
        for (int i = 0; i < 1024; i++) open += fcntl(i, F_GETFD) >= 0;
        printf("%u files %d\n", linkMillis(), open);
      } else printf("BAD command %s\n", s);
      line.clear();
      continue;
    }
    usleep(expected.empty() && !echo ? 1000 : 50);
  }
}
