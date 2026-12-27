// WebSocket client for the link to the phone, on plain sockets (RFC 6455, client side, no TLS: the phone is
// on the same Wi-Fi).
//
// One task owns it: call loop() often. Connecting never blocks that task, so discovery and Wi-Fi handling go
// on while a server that isn't there times out (only looking up a host name does, up to 7 s per name server).
// Sending waits when the network is slower than the data: a message at most kSendTimeoutMs, and so do all of
// loop()'s own pings and answers together. After that the connection is given up.
//
// Plain POSIX sockets on purpose: test_host builds this very file on a computer and runs it against real
// servers.
#pragma once
#include <stddef.h>
#include <stdint.h>

class WsClient {
 public:
  enum class Event : uint8_t { Connected, Disconnected, Text, Binary };
  // data is only valid during the call; text is zero-terminated. It is fine to send, begin() or stop() here; if
  // such a send ends the connection, Disconnected follows after the call, never inside it.
  using Handler = void (*)(Event event, const uint8_t* data, size_t length);

  static constexpr uint32_t kConnectTimeoutMs = 5000, kSendTimeoutMs = 5000;
  static constexpr size_t kMaxMessage = 15 * 1024;     // anything longer closes the link (code 1009)

  void begin(const char* host, uint16_t port, const char* path, Handler handler);   // stop(), then connect in the next loop()
  void stop();                                          // say goodbye and stay disconnected until begin()
  void loop();
  bool open() const { return state_ == State::Open; }

  bool sendText(const char* text, size_t length) { waited_ = 0; return sendFrame(0x1, (const uint8_t*)text, length); }
  bool sendBinary(const uint8_t* data, size_t length) { waited_ = 0; return sendFrame(0x2, data, length); }

  void setReconnectInterval(uint32_t ms) { reconnectMs_ = ms; }
  // Ping every pingMs; no answer within pongMs counts as a miss, `misses` in a row end the connection.
  void setHeartbeat(uint32_t pingMs, uint32_t pongMs, uint8_t misses) { pingMs_ = pingMs; pongMs_ = pongMs; maxMisses_ = misses; }

 private:
  enum class State : uint8_t { Stopped, Waiting, Connecting, Handshake, Open };
  State state_ = State::Stopped;
  int sock_ = -1;
  char host_[64] = "", path_[32] = "/", key_[25] = "";
  uint16_t port_ = 0;
  Handler handler_ = nullptr;
  uint32_t reconnectMs_ = 2500, since_ = 0;
  bool now_ = false;                                    // connect without waiting for the interval
  bool busy_ = false, lost_ = false;                    // in the handler; Disconnected not reported yet

  uint32_t pingMs_ = 0, pongMs_ = 0, lastPing_ = 0;
  uint8_t maxMisses_ = 0, missed_ = 0;
  bool alive_ = true;                                   // something arrived since the last ping

  uint8_t tx_[1100];                                    // one frame with its header, sent in one piece
  uint32_t waited_ = 0;                                 // how long this message, or this loop(), took to send so far
  char head_[1024];                                     // the server's answer to the handshake
  size_t headLen_ = 0;

  // frame being received
  uint8_t fh_[14];
  uint8_t fhLen_ = 0;
  bool inPayload_ = false, fin_ = false, masked_ = false;
  uint8_t op_ = 0, mask_[4] = {};
  size_t need_ = 0, got_ = 0;
  uint8_t control_[126];
  uint8_t* msg_ = nullptr;                              // message being put together from one or more frames
  size_t msgLen_ = 0;
  uint8_t msgOp_ = 0;

  void startConnect();
  void checkConnect();
  void readHandshake();
  void readFrames();
  bool frameHeader();
  void frameDone();
  void heartbeat();
  bool sendFrame(uint8_t op, const uint8_t* data, size_t length);
  bool sendAll(const uint8_t* data, size_t length);
  int receive(void* to, size_t length);                 // >0 bytes, 0 nothing now, -1 connection over
  void closeWith(uint16_t code);
  void drop();                                          // close the socket, tell the owner, retry later
  void tell(Event event, const uint8_t* data = nullptr, size_t length = 0);
  void release();
};
