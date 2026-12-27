// The phones: a discovery responder and a WebSocket server that behaves like the Android app
// (KeychainServer.java, Brain.java): greets with WELCOME, LANG, NAME, MODE, the album art and NP, answers
// pings, pings every 20 s itself, gives up after 45 s of silence, keeps one keychain connection at a time.
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <map>

#include "kernel.h"
#include "log.h"
#include "net_model.h"
#include "world.h"

struct Server {
  Tcp* tcp;
  Phone* phone;
  int id;
  std::string in;
  bool open = false;                              // handshake done
  bool over = false;
  uint64_t heard = 0;
  bool stat = false;                              // STAT seen: later ones are only counted
  int stats = 0, frames = 0;
  uint32_t audioN = 0, audioFirst = 0, audioLast = 0, audioLost = 0, audioBack = 0;
};

namespace {

int ids = 0;
std::map<Phone*, Server*> device;                 // the connection each phone talks to

}  // namespace
void sha1(const std::string& in, uint8_t out[20]) {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  std::string m = in + '\x80';
  while (m.size() % 64 != 56) m += '\0';
  for (int i = 7; i >= 0; i--) m += (char)((uint64_t)in.size() * 8 >> (8 * i));
  auto rol = [](uint32_t v, int s) { return v << s | v >> (32 - s); };
  for (size_t at = 0; at < m.size(); at += 64) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = (uint8_t)m[at + i * 4] << 24 | (uint8_t)m[at + i * 4 + 1] << 16 | (uint8_t)m[at + i * 4 + 2] << 8 | (uint8_t)m[at + i * 4 + 3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
      uint32_t f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
      uint32_t k = i < 20 ? 0x5A827999 : i < 40 ? 0x6ED9EBA1 : i < 60 ? 0x8F1BBCDC : 0xCA62C1D6;
      uint32_t t = rol(a, 5) + f + e + k + w[i];
      e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
  }
  for (int i = 0; i < 20; i++) out[i] = h[i / 4] >> (24 - 8 * (i % 4));
}

namespace {
std::string base64(const uint8_t* p, size_t n) {
  static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string o;
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
    o += A[v >> 18]; o += A[v >> 12 & 63];
    o += i + 1 < n ? A[v >> 6 & 63] : '=';
    o += i + 2 < n ? A[v & 63] : '=';
  }
  return o;
}

void audioReport(Server* s, const char* when) {
  if (!s->audioN) return;
  logLine("P", "%s#%d audio %s: %u chunks, %u..%u, %u missing, %u out of order", s->phone->name.c_str(), s->id, when, s->audioN,
          s->audioFirst, s->audioLast, s->audioLost, s->audioBack);
  s->audioN = s->audioLost = s->audioBack = 0;
}

void over(Server* s, const char* why) {           // the phone's end is finished
  if (s->over) return;
  s->over = true;
  if (s->open) {
    audioReport(s, "at the end");
    logLine("P", "%s#%d over: %s (%d STAT, %d frames)", s->phone->name.c_str(), s->id, why, s->stats, s->frames);
  }
  s->tcp->server = nullptr;
  if (device[s->phone] == s) device[s->phone] = nullptr;
}

void sendFrame(Server* s, int op, const std::string& d) {
  if (s->over) return;
  std::string f(1, (char)(0x80 | op));
  if (d.size() < 126) f += (char)d.size();
  else if (d.size() < 65536) { f += (char)126; f += (char)(d.size() >> 8); f += (char)d.size(); }
  else { f += (char)127; for (int i = 7; i >= 0; i--) f += (char)((uint64_t)d.size() >> (8 * i)); }
  tcpFromPhone(s->tcp, f + d);
}
void say(Server* s, const std::string& t) { sendFrame(s, 1, t); }

void pinger(Server* s) {
  sim::after(20'000'000, [s] { if (!s->over && s->tcp->server == s) { sendFrame(s, 9, ""); pinger(s); } });
}
void patience(Server* s) {                        // 45 s without a sign of life: dead link
  sim::after(1'000'000, [s] {
    if (s->over || s->tcp->server != s) return;
    if (sim::now - s->heard > (s->open ? 45'000'000u : 15'000'000u)) { over(s, "silent for too long"); tcpFromPhone(s->tcp, "", true); return; }
    patience(s);
  });
}

void onText(Server* s, const std::string& t) {
  Phone* p = s->phone;
  if (!t.compare(0, 5, "STAT ")) { s->stats++; if (s->stat) return; s->stat = true; }
  logLine("P", "%s#%d < %s", p->name.c_str(), s->id, t.c_str());
  if (t == "PING") say(s, "PONG");
  if (!t.compare(0, 7, "REC:END")) audioReport(s, "recorded");
  if (!t.compare(0, 9, "REC:START")) s->audioN = s->audioLost = s->audioBack = 0;
  if (!t.compare(0, 10, "WIFI:INFO ") && p->wants) {        // Brain.java: a choice can get lost, send it again
    size_t at = t.find("\"prefer\":\"");
    std::string now = at == std::string::npos ? "" : t.substr(at + 10, t.rfind('"') - at - 10);
    if (now == p->want) p->wants = false;
    else if (sim::now - p->wantAt < 180'000'000) say(s, "WIFI:USE:" + p->want);
    else p->wants = false;
  }
}
void onBinary(Server* s, const std::string& d) {
  if (d.size() == 1025 && d[0] == 2) { s->frames++; return; }
  if (d.size() >= 5 && d[0] == 1) {
    uint32_t n = 0;
    memcpy(&n, d.data() + 1, 4);
    if (d.size() != 513) logLine("X", "audio chunk of %zu bytes", d.size());
    if (!s->audioN++) s->audioFirst = n;
    else if (n <= s->audioLast) s->audioBack++;
    else s->audioLost += n - s->audioLast - 1;
    s->audioLast = n;
    return;
  }
  logLine("P", "%s#%d < binary, %zu bytes, first %d", s->phone->name.c_str(), s->id, d.size(), d.empty() ? -1 : d[0]);
}

void handshake(Server* s) {
  size_t end = s->in.find("\r\n\r\n");
  if (end == std::string::npos) return;
  std::string head = s->in.substr(0, end + 2);
  s->in.erase(0, end + 4);
  if (s->phone->server == Phone::Hang) return;
  auto value = [&](const char* name) {
    size_t at = head.find(std::string("\r\n") + name + ": ");
    if (at == std::string::npos) return std::string();
    at += strlen(name) + 4;
    return head.substr(at, head.find("\r\n", at) - at);
  };
  std::string key = value("Sec-WebSocket-Key"), host = value("Host");
  bool ok = !head.compare(0, 16, "GET / HTTP/1.1\r\n") && key.size() == 24 && value("Upgrade") == "websocket" &&
            value("Connection") == "Upgrade" && value("Sec-WebSocket-Version") == "13" && value("Origin") == "file://" &&
            host.size() > 5 && host.substr(host.size() - 5) == ":8765";
  if (!ok) { logLine("X", "bad handshake"); over(s, "bad handshake"); tcpFromPhone(s->tcp, "", true); return; }
  uint8_t digest[20];
  sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", digest);
  std::string answer = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
                       base64(digest, 20) + "\r\n\r\n";
  sim::after((uint64_t)s->phone->helloMs * 1000, [s, answer] {
    if (s->over || s->tcp->server != s) return;
    Phone* p = s->phone;
    s->open = true;
    s->heard = sim::now;
    tcpFromPhone(s->tcp, answer);
    logLine("P", "%s#%d open", p->name.c_str(), s->id);
    Server* old = device[p];
    device[p] = s;
    if (old && old != s) { Tcp* c = old->tcp; over(old, "replaced"); tcpFromPhone(c, "", true); }
    if (p->greets) {
      say(s, "WELCOME {\"server\":\"2.6\",\"time\":1790000000}");
      say(s, "LANG:auto");
      say(s, "NAME:Mimo");
      say(s, "MODE:ai");
      sendFrame(s, 2, std::string(1, 3));
      say(s, "NP:");
    }
    if (p->mirror) say(s, "MIRROR:1");
    pinger(s);
  });
}

void frames(Server* s) {
  while (!s->over) {
    const std::string& b = s->in;
    if (b.size() < 2) return;
    size_t n = b[1] & 127, at = 2;
    if (n == 126) { if (b.size() < 4) return; n = (uint8_t)b[2] << 8 | (uint8_t)b[3]; at = 4; }
    else if (n == 127) { logLine("X", "64-bit frame length"); return; }
    if (!(b[1] & 0x80)) { logLine("X", "unmasked frame"); over(s, "bad frame"); return; }
    if (b.size() < at + 4 + n) return;
    std::string d = b.substr(at + 4, n);
    for (size_t i = 0; i < n; i++) d[i] ^= b[at + (i & 3)];
    int op = b[0] & 15;
    bool whole = (b[0] & 0xF0) == 0x80;
    s->in.erase(0, at + 4 + n);
    if (!whole) logLine("X", "fragment or reserved bits: %02x", (uint8_t)b[0]);
    if (op == 9) { if (s->phone->pongs) sendFrame(s, 10, d); }
    else if (op == 8) {
      int code = d.size() >= 2 ? (uint8_t)d[0] << 8 | (uint8_t)d[1] : 0;
      Tcp* c = s->tcp;
      sendFrame(s, 8, "");
      std::string why = "goodbye " + std::to_string(code);
      over(s, why.c_str());
      tcpFromPhone(c, "", true);
      return;
    } else if (op == 1) onText(s, d);
    else if (op == 2) onBinary(s, d);
    else if (op != 10) logLine("X", "unknown frame %d", op);
  }
}

}  // namespace

void serverAccepted(Tcp* c, Phone* p) {
  Server* s = new Server;
  s->tcp = c;
  s->phone = p;
  s->id = ++ids;
  s->heard = sim::now;
  c->server = s;
  patience(s);
}
void serverData(Tcp* c, const std::string& bytes) {
  Server* s = c->server;
  s->heard = sim::now;
  s->in += bytes;
  if (!s->open) handshake(s);
  if (c->server == s && s->open) frames(s);
}
void serverFin(Tcp* c, bool rst) {
  over(c->server, rst ? "reset" : "closed by the keychain");
  if (!rst) tcpFromPhone(c, "", true);
}

// Its server program ends. "quiet": the phone itself is gone (switched off, out of range): nobody is told.
void phoneGone(Phone* p, bool quiet) {
  std::vector<Server*> mine;
  if (device[p]) mine.push_back(device[p]);
  for (Server* s : mine) {
    Tcp* c = s->tcp;
    over(s, quiet ? "phone gone" : "app ended");
    if (!quiet) tcpFromPhone(c, "", true);
  }
  p->epoch++;
}

void phonesReport() {                             // at the end of a run: connections still open
  for (auto& kv : device) {
    Server* s = kv.second;
    if (!s) continue;
    audioReport(s, "so far");
    logLine("E", "%s#%d still open (%d STAT, %d frames)", s->phone->name.c_str(), s->id, s->stats, s->frames);
  }
}

void phoneCommand(Phone* p, const std::vector<std::string>& w) {
  Server* d = device[p];
  for (size_t i = 2; i < w.size(); i++) {
    size_t eq = w[i].find('=');
    std::string k = w[i].substr(0, eq), v = eq == std::string::npos ? "" : w[i].substr(eq + 1);
    int n = atoi(v.c_str());
    if (k == "say") { if (d) say(d, w.at(i + 1)); else logLine("M", "%s has no connection to say %s", p->name.c_str(), w[i + 1].c_str()); return; }
    if (k == "bin") {                             // "bin 3 513" = 513 bytes, the first one is 3
      int size = atoi(w.at(i + 2).c_str());
      std::string b(size, 'x');
      for (int j = 0; j < size; j++) b[j] = (char)(j * 7);
      if (size) b[0] = (char)atoi(w[i + 1].c_str());
      if (d) sendFrame(d, 2, b);
      return;
    }
    if (k == "long") { if (d) say(d, "LONG:" + std::string(n, 'a')); return; }
    if (k == "close") {                           // a proper goodbye
      if (d) { Tcp* c = d->tcp; sendFrame(d, 8, std::string("\x03\xe8", 2)); over(d, "closed by the phone"); tcpFromPhone(c, "", true); }
      continue;
    }
    if (k == "kill") { phoneGone(p, false); p->server = Phone::Refuse; continue; }      // app ended, phone still there
    if (k == "reset") { if (d) { Tcp* c = d->tcp; over(d, "reset by the phone"); tcpFromPhone(c, "", false, true); } continue; }
    if (k == "off") { if (p->on) phoneGone(p, true); p->on = false; continue; }
    if (k == "on") { p->on = true; continue; }
    if (k == "quiet") { p->quiet = eq == std::string::npos ? true : n; continue; }
    if (k == "net") { if (p->net != v && !p->net.empty()) phoneGone(p, true); p->net = v; continue; }
    if (k == "ip") { if (p->ip != v && !p->ip.empty()) phoneGone(p, true); p->ip = v; continue; }
    if (k == "server") {
      Phone::Server s = v == "listen" ? Phone::Listen : v == "refuse" ? Phone::Refuse : v == "ignore" ? Phone::Ignore : Phone::Hang;
      p->server = s;
      continue;
    }
    if (k == "use") {                             // picked in the phone app
      p->want = v; p->wants = true; p->wantAt = sim::now;
      if (d) say(d, "WIFI:USE:" + v);
      continue;
    }
    if (k == "answers") p->answers = n;
    else if (k == "answerms") p->answerMs = n;
    else if (k == "helloms") p->helloMs = n;
    else if (k == "up") p->upMs = n;
    else if (k == "down") p->downMs = n;
    else if (k == "slow") p->slowMs = n;
    else if (k == "greets") p->greets = n;
    else if (k == "pongs") p->pongs = n;
    else if (k == "mirror") { p->mirror = n; if (d) say(d, n ? "MIRROR:1" : "MIRROR:0"); }
    else { fprintf(stderr, "scenario: phone: %s\n", w[i].c_str()); exit(2); }
  }
}
