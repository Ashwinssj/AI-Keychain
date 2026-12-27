#include "ws_client.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include "link_port.h"      // linkMillis(), linkRandom()

namespace {

// SHA-1 and Base64, only used to check the server's handshake answer (not for security).
void sha1(const uint8_t* data, size_t n, uint8_t out[20]) {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  uint8_t block[64];
  uint64_t bits = (uint64_t)n * 8;
  size_t total = ((n + 8) / 64 + 1) * 64;
  for (size_t at = 0; at < total; at += 64) {
    for (size_t i = 0; i < 64; i++) {
      size_t k = at + i;
      block[i] = k < n ? data[k] : k == n ? 0x80 : k >= total - 8 ? (uint8_t)(bits >> (8 * (total - 1 - k))) : 0;
    }
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)block[i * 4] << 24 | block[i * 4 + 1] << 16 | block[i * 4 + 2] << 8 | block[i * 4 + 3];
    auto rol = [](uint32_t v, int s) { return v << s | v >> (32 - s); };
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

void base64(const uint8_t* in, size_t n, char* out) {
  static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
    *out++ = A[v >> 18];
    *out++ = A[v >> 12 & 63];
    *out++ = i + 1 < n ? A[v >> 6 & 63] : '=';
    *out++ = i + 2 < n ? A[v & 63] : '=';
  }
  *out = 0;
}

// Value of a header line in the server's answer (case-insensitive name), "" if missing.
void headerValue(const char* head, const char* name, char* out, size_t size) {
  out[0] = 0;
  size_t n = strlen(name);
  for (const char* line = strstr(head, "\r\n"); line; line = strstr(line, "\r\n")) {
    line += 2;
    if (strncasecmp(line, name, n) || line[n] != ':') continue;
    const char* v = line + n + 1;
    while (*v == ' ' || *v == '\t') v++;
    const char* end = strstr(v, "\r\n");
    size_t len = end ? (size_t)(end - v) : strlen(v);
    while (len && (v[len - 1] == ' ' || v[len - 1] == '\t')) len--;
    if (len >= size) len = size - 1;
    memcpy(out, v, len);
    out[len] = 0;
    return;
  }
}

}  // namespace

// ---------------------------------------------------------------- connecting
void WsClient::begin(const char* host, uint16_t port, const char* path, Handler handler) {
  stop();                                                 // the old connection, if any, ends properly
  snprintf(host_, sizeof(host_), "%s", host);
  snprintf(path_, sizeof(path_), "%s", path);
  port_ = port;
  handler_ = handler;
  state_ = State::Waiting;
  now_ = true;
}

void WsClient::stop() {
  if (state_ == State::Open) closeWith(1000);
  bool was = lost_ || (state_ != State::Stopped && state_ != State::Waiting);
  release();
  lost_ = false;
  state_ = State::Stopped;
  if (was && handler_) handler_(Event::Disconnected, nullptr, 0);
}

void WsClient::release() {
  if (sock_ >= 0) { shutdown(sock_, SHUT_RDWR); close(sock_); }
  sock_ = -1;
  free(msg_);
  msg_ = nullptr;
  msgLen_ = 0;
  fhLen_ = 0;
  inPayload_ = false;
  headLen_ = 0;
}

void WsClient::drop() {
  release();
  state_ = State::Waiting;
  since_ = linkMillis();
  now_ = false;
  lost_ = true;
  if (!busy_) tell(Event::Disconnected);                  // otherwise tell() does it when the handler is done
}

void WsClient::tell(Event event, const uint8_t* data, size_t length) {
  if (event == Event::Disconnected) lost_ = false;
  busy_ = true;
  if (handler_) handler_(event, data, length);
  busy_ = false;
  if (lost_) tell(Event::Disconnected);                   // a send in the handler failed
}

void WsClient::startConnect() {
  now_ = false;
  sockaddr_in to = {};
  to.sin_family = AF_INET;
  to.sin_port = htons(port_);
  if (inet_pton(AF_INET, host_, &to.sin_addr) != 1) {           // a name instead of an address
    addrinfo hints = {}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host_, nullptr, &hints, &found) || !found) { drop(); return; }
    to.sin_addr = ((sockaddr_in*)found->ai_addr)->sin_addr;
    freeaddrinfo(found);
  }
  sock_ = socket(AF_INET, SOCK_STREAM, 0);
  if (sock_ < 0) { drop(); return; }
  fcntl(sock_, F_SETFL, fcntl(sock_, F_GETFL, 0) | O_NONBLOCK);
  int yes = 1;
  setsockopt(sock_, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));   // small messages go out at once
  if (connect(sock_, (sockaddr*)&to, sizeof(to)) && errno != EINPROGRESS) { drop(); return; }
  since_ = linkMillis();                                  // not before the lookup: that can take longer than the limit
  state_ = State::Connecting;
}

void WsClient::checkConnect() {
  fd_set w;
  FD_ZERO(&w);
  FD_SET(sock_, &w);
  timeval none = {};
  int ready = select(sock_ + 1, nullptr, &w, nullptr, &none);
  if (ready == 0) {
    if (linkMillis() - since_ > kConnectTimeoutMs) drop();
    return;
  }
  int err = 0;
  socklen_t n = sizeof(err);
  if (ready < 0 || getsockopt(sock_, SOL_SOCKET, SO_ERROR, &err, &n) || err) { drop(); return; }

  uint8_t raw[16];
  for (int i = 0; i < 16; i += 4) { uint32_t r = linkRandom(); memcpy(raw + i, &r, 4); }
  base64(raw, 16, key_);
  char req[320];
  int len = snprintf(req, sizeof(req),
                     "GET %s HTTP/1.1\r\nHost: %s:%u\r\nConnection: Upgrade\r\nUpgrade: websocket\r\n"
                     "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: %s\r\nOrigin: file://\r\nUser-Agent: ai-keychain\r\n\r\n",
                     path_, host_, (unsigned)port_, key_);
  if (len <= 0 || len >= (int)sizeof(req) || !sendAll((const uint8_t*)req, len)) { drop(); return; }
  state_ = State::Handshake;
  since_ = linkMillis();
  headLen_ = 0;
}

void WsClient::readHandshake() {
  // Byte by byte up to the empty line: what follows already belongs to the first message.
  for (;;) {
    if (headLen_ >= sizeof(head_) - 1) { drop(); return; }
    int n = receive(head_ + headLen_, 1);
    if (n < 0) { drop(); return; }
    if (n == 0) {
      if (linkMillis() - since_ > kConnectTimeoutMs) drop();
      return;
    }
    headLen_ += n;
    if (headLen_ >= 4 && !memcmp(head_ + headLen_ - 4, "\r\n\r\n", 4)) break;
  }
  head_[headLen_] = 0;
  char want[29], text[64], accept[40], upgrade[20];
  uint8_t digest[20];
  int n = snprintf(text, sizeof(text), "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key_);
  sha1((const uint8_t*)text, n, digest);
  base64(digest, 20, want);
  headerValue(head_, "Sec-WebSocket-Accept", accept, sizeof(accept));
  headerValue(head_, "Upgrade", upgrade, sizeof(upgrade));
  bool ok = !strncmp(head_, "HTTP/1.1 101", 12) && !strcasecmp(upgrade, "websocket") && !strcmp(accept, want);
  if (!ok) { drop(); return; }
  state_ = State::Open;
  lastPing_ = linkMillis() - pingMs_ - 1;                 // the first ping goes out right away
  alive_ = true;
  missed_ = 0;
  tell(Event::Connected);
}

// ---------------------------------------------------------------- the loop
void WsClient::loop() {
  waited_ = 0;
  switch (state_) {
    case State::Stopped: return;
    case State::Waiting:
      if (now_ || linkMillis() - since_ >= reconnectMs_) startConnect();
      return;
    case State::Connecting: checkConnect(); return;
    case State::Handshake: readHandshake(); return;
    case State::Open:
      readFrames();
      if (state_ == State::Open) heartbeat();
      return;
  }
}

void WsClient::heartbeat() {
  if (!pingMs_) return;
  uint32_t age = linkMillis() - lastPing_;
  if (alive_) missed_ = 0;
  else if (age > pongMs_) {
    if (++missed_ >= maxMisses_ && maxMisses_) { closeWith(1000); drop(); return; }
    age = pingMs_ + 1;                                    // ask again right away
  }
  if (age > pingMs_) {
    lastPing_ = linkMillis();
    alive_ = false;
    if (!sendFrame(0x9, nullptr, 0) && state_ == State::Open) drop();
  }
}

int WsClient::receive(void* to, size_t length) {
  int n = recv(sock_, to, length, 0);
  if (n > 0) return n;
  if (n == 0) return -1;
  return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 0 : -1;
}

void WsClient::readFrames() {
  for (int frames = 0; frames < 8 && state_ == State::Open;) {
    if (!inPayload_) {
      size_t want = fhLen_ < 2 ? 2 : 2 + ((fh_[1] & 127) == 126 ? 2 : (fh_[1] & 127) == 127 ? 8 : 0) + (fh_[1] & 128 ? 4 : 0);
      if (fhLen_ < want) {
        int n = receive(fh_ + fhLen_, want - fhLen_);
        if (n < 0) { drop(); return; }
        if (n == 0) return;
        fhLen_ += n;
        continue;                                         // the second byte decides how long the header is
      }
      if (!frameHeader()) return;
    }
    if (got_ < need_) {
      uint8_t* to = op_ & 8 ? control_ : msg_ + msgLen_;
      int n = receive(to + got_, need_ - got_);
      if (n < 0) { drop(); return; }
      if (n == 0) return;
      if (masked_) for (int i = 0; i < n; i++) to[got_ + i] ^= mask_[(got_ + i) & 3];
      got_ += n;
      if (got_ < need_) continue;
    }
    frames++;
    inPayload_ = false;
    fhLen_ = 0;
    alive_ = true;
    frameDone();
  }
}

// A complete frame header arrived: check it and make room. false = the connection was closed.
bool WsClient::frameHeader() {
  fin_ = fh_[0] & 0x80;
  op_ = fh_[0] & 15;
  masked_ = fh_[1] & 0x80;
  uint64_t len = fh_[1] & 127;
  int at = 2;
  if (len == 126) { len = fh_[2] << 8 | fh_[3]; at = 4; }
  else if (len == 127) { len = 0; for (int i = 0; i < 8; i++) len = len << 8 | fh_[2 + i]; at = 10; }
  if (masked_) memcpy(mask_, fh_ + at, 4);
  bool control = op_ & 8;
  bool known = op_ == 0 || op_ == 1 || op_ == 2 || op_ == 8 || op_ == 9 || op_ == 10;
  bool inMessage = msg_ != nullptr;
  if (fh_[0] & 0x70 || !known || (control && (len > 125 || !fin_)) || (!control && (op_ == 0) != inMessage)) {
    closeWith(1002);                                      // not a valid frame at this point
    drop();
    return false;
  }
  if (!control) {
    if (len > kMaxMessage || msgLen_ + len > kMaxMessage) { closeWith(1009); drop(); return false; }
    if (op_) { msgOp_ = op_; msgLen_ = 0; }
    uint8_t* bigger = (uint8_t*)realloc(msg_, msgLen_ + len + 1);
    if (!bigger) { closeWith(1011); drop(); return false; }
    msg_ = bigger;
  }
  need_ = (size_t)len;
  got_ = 0;
  inPayload_ = true;
  return true;
}

void WsClient::frameDone() {
  if (op_ == 9) { sendFrame(0xA, control_, need_); return; }
  if (op_ == 10) return;                                  // pong: alive_ is set already
  if (op_ == 8) {                                         // goodbye: answer with the same code
    closeWith(need_ >= 2 ? control_[0] << 8 | control_[1] : 1000);
    drop();
    return;
  }
  msgLen_ += need_;
  if (!fin_) return;
  uint8_t* done = msg_;
  size_t n = msgLen_;
  msg_ = nullptr;                                         // the handler may close or restart this client
  msgLen_ = 0;
  done[n] = 0;
  tell(msgOp_ == 1 ? Event::Text : Event::Binary, done, n);
  free(done);
}

// ---------------------------------------------------------------- sending
bool WsClient::sendAll(const uint8_t* data, size_t length) {
  uint32_t last = linkMillis();
  while (length) {
    int n = send(sock_, data, length, MSG_NOSIGNAL);
    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR && errno != ENOMEM) return false;
    uint32_t now = linkMillis();
    waited_ += now - last;
    last = now;
    if (n > 0) { data += n; length -= n; continue; }
    if (waited_ >= kSendTimeoutMs) return false;
    int slice = kSendTimeoutMs - waited_ < 100 ? kSendTimeoutMs - waited_ : 100;
    fd_set w;                                             // the network is slower than us: wait for room
    FD_ZERO(&w);
    FD_SET(sock_, &w);
    timeval tv = {0, slice * 1000};
    if (select(sock_ + 1, nullptr, &w, nullptr, &tv) < 0) usleep(slice * 100);   // no memory for select(): don't spin
  }
  return true;
}

bool WsClient::sendFrame(uint8_t op, const uint8_t* data, size_t length) {
  if (state_ != State::Open || length > 0xFFFF) return false;
  size_t h = 0;
  tx_[h++] = 0x80 | op;
  if (length < 126) tx_[h++] = 0x80 | length;
  else { tx_[h++] = 0x80 | 126; tx_[h++] = length >> 8; tx_[h++] = length; }
  uint32_t m = linkRandom();
  uint8_t mask[4];
  memcpy(mask, &m, 4);
  memcpy(tx_ + h, mask, 4);
  h += 4;
  // Usually everything fits in one piece = one packet on the air.
  size_t done = 0;
  do {
    size_t part = length - done;
    if (part > sizeof(tx_) - h) part = sizeof(tx_) - h;
    for (size_t i = 0; i < part; i++) tx_[h + i] = data[done + i] ^ mask[(done + i) & 3];
    if (!sendAll(tx_, h + part)) { drop(); return false; }
    done += part;
    h = 0;
  } while (done < length);
  return true;
}

void WsClient::closeWith(uint16_t code) {
  if (state_ != State::Open) return;
  uint8_t f[8] = {0x88, 0x82};
  uint32_t m = linkRandom();
  memcpy(f + 2, &m, 4);
  f[6] = (code >> 8) ^ f[2];
  f[7] = (code & 0xFF) ^ f[3];
  send(sock_, f, sizeof(f), MSG_NOSIGNAL);                // best effort, never waits
}
