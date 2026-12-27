// The same scenarios for the new client and for the original library, each on ESP-IDF's lwIP with the settings
// it is (was) used with. Prints one line per observation, "key = value"; compare.py puts the two side by side.
// Both ping right after connecting; the heartbeat part looks at that, everywhere else it is answered and left out.
#include <stdio.h>
#include <string.h>

#include "device.h"

static Bytes prefix;
static void say(const char* key, const Bytes& value) { printf("%s%s = %s\n", prefix.c_str(), key, value.c_str()); }
static void ms(const char* key, uint32_t from, uint32_t to) { say(key, std::to_string((int32_t)(to - from)) + " ms"); }

// What the client sent and what its handler was told, as short words.
static Bytes sentBy(Peer& p, uint32_t wait = 200) {
  Bytes s;
  Frame f;
  while (p.next(f, wait)) {
    if (!s.empty()) s += ", ";
    s += f.op == 1 ? "text" : f.op == 2 ? "binary" : f.op == 8 ? "close" : f.op == 9 ? "ping" : f.op == 10 ? "pong" : "op" + std::to_string(f.op);
    if (f.op == 8) s += f.data.size() == 2 ? " " + std::to_string((uint8_t)f.data[0] << 8 | (uint8_t)f.data[1]) : " (" + f.data + ")";
    else if (!f.data.empty()) s += " " + (f.data.size() < 20 ? f.data : std::to_string(f.data.size()) + " bytes");
  }
  if (s.empty()) s = "nothing";
  return s + (p.over ? p.error ? ", then a reset" : ", then hangs up" : "");
}
static Bytes told(Device& d, size_t from) {
  Bytes s;
  for (size_t i = from; i < d.log.size(); i++) {
    if (!s.empty()) s += ", ";
    const Bytes& m = d.log[i].data;
    s += d.log[i].type == Ev::Connected ? "Connected" : d.log[i].type == Ev::Disconnected ? "Disconnected" : d.log[i].type == Ev::Text ? "text" : "binary";
    if (d.log[i].type >= Ev::Text) s += " " + (m.size() < 20 ? "'" + m + "'" : std::to_string(m.size()) + " bytes");
  }
  return s.empty() ? "nothing" : s;
}

struct Link {
  Listener l;
  Device d;
  Peer p;
  explicit Link(bool answer = true) { d.strict = false; d.begin(l.port); p.open(l); d.openWithin(); if (answer) { p.greet(); Sim::sleep(20); } }
};

static void request() {
  Listener l;
  Device d;
  d.strict = false;
  uint32_t t0 = Sim::now();
  d.begin(l.port);
  Peer p;
  p.open(l);
  ms("first try after begin()", t0, p.acceptedAt);
  Bytes r = p.request;
  auto swap = [&](const Bytes& a, const Bytes& b) { size_t at = r.find(a); if (!a.empty() && at != Bytes::npos) r.replace(at, a.size(), b); };
  swap(p.header("Sec-WebSocket-Key"), "<24 letters>");
  swap(":" + std::to_string(l.port), ":<port>");
  Bytes order;
  for (size_t at = 0; at < r.size();) {
    size_t end = r.find("\r\n", at);
    Bytes line = r.substr(at, end - at), name = line.substr(0, line.find(':'));
    if (at && !line.empty()) { say(("request header " + name).c_str(), line); order += name + ", "; }
    else say(at ? "request ends with" : "request", line.empty() ? "an empty line" : line);
    at = end + 2;
  }
  say("request header order", order);
  d.openWithin();
  say("handler told", told(d, 0));
  t0 = Sim::now();
  p.end();
  d.closedWithin();
  ms("Disconnected after the server hung up", t0, Sim::now());
  t0 = d.log.back().at;
  p.accept(l);
  ms("next try after that", t0, p.acceptedAt);
}

static void retries() {
  uint16_t port;
  { Listener l; port = l.port; }
  {
    Device d;
    d.strict = false;
    uint32_t t0 = Sim::now();
    d.begin(port);
    d.eventsWithin(4, 30000);
    say("refused, handler told", told(d, 0));
    ms("refused, first Disconnected", t0, d.at(0));
    for (int i = 1; i < 4; i++) ms(("refused, Disconnected " + std::to_string(i + 1)).c_str(), d.at(i - 1), d.at(i));
  }
  {
    Device d;
    d.strict = false;
    uint32_t t0 = Sim::now();
    d.begin(port, Stack::kNobody);
    d.eventsWithin(3, 60000);
    say("nobody there, handler told", told(d, 0));
    ms("nobody there, first Disconnected", t0, d.at(0));
    ms("nobody there, second Disconnected", d.at(0), d.at(1));
    ms("nobody there, third Disconnected", d.at(1), d.at(2));
    ms("nobody there, longest loop()", 0, d.longest);
  }
  {
    Listener l;
    Device d;
    d.strict = false;
    d.begin(l.port);
    Peer p;
    for (int i = 0; i < 2; i++) {
      p.accept(l);
      d.eventsWithin(i + 1, 60000);
      ms(("no answer to the handshake, Disconnected " + std::to_string(i + 1)).c_str(), p.acceptedAt, d.at(i));
    }
    ms("no answer to the handshake, next try", d.at(0), p.acceptedAt);
  }
  {
    Listener l;
    Device d;
    d.strict = false;
    d.begin(l.port);
    Peer p;
    p.accept(l);
    p.readRequest();
    p.send("HTTP/1.1 503 Service Unavailable\r\n\r\n");
    uint32_t t0 = Sim::now();
    d.eventsWithin(1, 60000);
    ms("503 instead of 101, Disconnected", t0, d.at(0));
    p.accept(l);
    ms("503 instead of 101, next try", d.at(0), p.acceptedAt);
  }
  {
    Link k;
    Listener other;
    uint32_t t0 = Sim::now();
    k.d.begin(other.port);
    Peer q;
    q.open(other);
    k.d.openWithin();
    ms("begin() at another server, connects", t0, q.acceptedAt);
    say("begin() at another server, handler told", told(k.d, 1));
    say("begin() at another server, old one gets", sentBy(k.p));
  }
}

static void pings() {
  {
    Link k(false);
    uint32_t last = k.d.at(0);
    Frame f;
    for (int i = 1; i <= 5; i++) {
      if (!k.p.read(f, 30000)) break;
      ms(("answered, ping " + std::to_string(i)).c_str(), last, f.at);
      last = f.at;
      k.p.send(frame(10, f.data));
    }
  }
  for (int answers = 0; answers < 3; answers++) {  // then the phone stays silent
    Link k(false);
    uint32_t t0 = k.d.at(0);
    Frame f;
    for (int i = 0; i < answers; i++) { k.p.read(f, 30000); k.p.send(frame(10, f.data)); t0 = f.at; }
    prefix = "heartbeat: silent after " + std::to_string(answers) + " answers, ";
    Bytes s;
    for (int n = 1; k.p.read(f, 30000);) {
      s += f.op == 9 ? "ping " : f.op == 8 ? "close " : "? ";
      if (f.op == 9) ms(("unanswered ping " + std::to_string(n++)).c_str(), t0, f.at);
    }
    say("it gets", s);
    ms("Disconnected", t0, k.d.at(1));
    prefix = "heartbeat: ";
  }
  {
    Link k(false);
    uint32_t t0 = k.d.at(0);
    for (int i = 0; i < 60 && k.d.open(); i++) { k.p.send(text("tick")); Sim::sleep(1000); }
    say("no pongs but text every second", k.d.open() ? "stays connected" : "Disconnected after " + std::to_string((k.d.log.back().at - t0 + 500) / 1000) + " s");
  }
  {
    Link k;
    Frame f;
    k.p.next(f, 30000);
    k.p.send(frame(10, f.data));
    uint32_t t0 = Sim::now();
    Stack::air.dead = true;
    k.d.eventsWithin(2, 60000);
    ms("phone out of range, Disconnected", t0, k.d.at(1));
    ms("phone out of range, longest loop()", 0, k.d.longest);
    Stack::air.dead = false;
    k.p.end();
    k.p.accept(k.l, 60000);
    ms("phone back, connects", k.d.at(1), k.p.acceptedAt);
  }
}

static void frames() {
  auto one = [](const char* key, const Bytes& bytes) {
    Link k;
    k.p.send(bytes);
    Bytes s = sentBy(k.p);
    say((Bytes(key) + ", handler told").c_str(), told(k.d, 1));
    say((Bytes(key) + ", server gets").c_str(), s);
  };
  one("text", text("hello"));
  one("empty text", text(""));
  one("binary", binary("hello"));
  one("ping", frame(9, "abc"));
  one("empty ping", frame(9, ""));
  one("pong", frame(10, "abc"));
  one("five frames at once", text("1") + text("2") + frame(9, "p") + binary("3") + text("4"));
  one("text of 125", text(Bytes(125, 'a')));
  one("text of 126", text(Bytes(126, 'a')));
  one("text of 4000", text(Bytes(4000, 'a')));
  one("text of 15360", text(Bytes(15360, 'a')));
  one("text of 15361", text(Bytes(15361, 'a')));
  one("64-bit length", frame(1, "hello", true, 0, nullptr, 127));
  one("huge 64-bit length", Bytes("\x81\x7F\0\0\0\x01\0\0\0\0", 10));
  one("masked", frame(1, "hello", true, 0, "\x01\x02\x03\x04"));
  one("RSV1", frame(1, "hello", true, 4));
  one("opcode 3", frame(3, "x"));
  one("opcode 11", frame(11, "x"));
  one("two fragments", frame(1, "hel", false) + frame(0, "lo"));
  one("stray continuation", frame(0, "x"));
  one("ping of 200", frame(9, Bytes(200, 'a')));
  for (int code : {1000, 1001, 1011, 4000}) one(("close " + std::to_string(code)).c_str(), closeFrame(code, "why"));
  one("close without a code", frame(8, ""));
  one("last words", text("bye") + closeFrame(1000));
  {
    Link k;                                       // half a frame, then nothing
    k.p.send(text("incomplete").substr(0, 5));
    uint32_t t0 = Sim::now();
    k.d.eventsWithin(2, 60000);
    ms("half a frame, Disconnected", t0, k.d.at(1));
  }
  {
    Link k;                                       // and one that continues after 3 s
    k.p.send(text("incomplete").substr(0, 5));
    Sim::sleep(3000);
    k.p.send(text("incomplete").substr(5));
    k.d.eventsWithin(2, 6000);
    say("frame with a pause of 3 s", told(k.d, 1));
    k.d.run([] {});                               // that pass of loop() is over
    say("longest loop() meanwhile", k.d.longest < 20 ? "short" : std::to_string((k.d.longest + 50) / 100 * 100) + " ms");
  }
}

static void sending() {
  Link k;
  for (size_t n : {0, 1, 125, 126, 513, 1025, 1092, 1093, 1400, 4000, 15360}) {
    Stack::air.log.clear();
    Bytes m(n, 'a');
    k.d.post([&] { k.d.ws->sendBinary((const uint8_t*)m.data(), m.size()); });
    Frame f;
    bool ok = k.p.next(f, 5000) && f.data == m && f.op == 2;
    k.d.run([] {});                               // the send has returned
    int packets = 0;
    for (auto& a : Stack::air.log) packets += a.up && a.length;
    say(("binary of " + std::to_string(n)).c_str(), Bytes(ok ? "arrives" : "BROKEN") + ", " + std::to_string(packets) + " packets, " +
        (f.shortest ? "shortest length form" : "long length form"));
  }
  k.d.run([&] { k.d.ws->sendText("hello", 5); });
  say("text", sentBy(k.p));
  k.d.run([&] { k.d.ws->stop(); });
  say("disconnect, server gets", sentBy(k.p));
  say("disconnect, handler told", told(k.d, 1));
}

static void blocking() {
  Link k;                                         // the phone stops reading
  Bytes m(513, 'a');
  bool ok = true;
  uint32_t took = 0;
  int sent = 0;
  while (ok && sent < 1000) {
    k.d.run([&] { uint32_t t0 = Sim::now(); ok = k.d.ws->sendBinary((const uint8_t*)m.data(), m.size()); took = Sim::now() - t0; }, 100000);
    sent += ok;
  }
  ms("phone stops reading, the send that fails takes", 0, took);
  say("phone stops reading, handler told", told(k.d, 1));
}

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IOLBF, 0);
  Stack::begin();
  Sim::sleep(5000);
  struct { const char* name; void (*fn)(); } all[] = {{"connect", request}, {"retry", retries}, {"heartbeat", pings},
                                                      {"receive", frames}, {"send", sending}, {"send", blocking}};
  for (auto& s : all) {
    prefix = Bytes(s.name) + ": ";
    s.fn();
    Stack::air = {};
  }
  return 0;
}
