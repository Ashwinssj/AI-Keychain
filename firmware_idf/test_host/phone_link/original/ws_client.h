// Stands in for components/link/include/ws_client.h: the same interface, with the original library behind it,
// called the way the Arduino net.cpp called it. So the same scenarios run on both.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <WebSocketsClient.h>

class WsClient {
 public:
  enum class Event : uint8_t { Connected, Disconnected, Text, Binary };
  using Handler = void (*)(Event event, const uint8_t* data, size_t length);
  static constexpr uint32_t kConnectTimeoutMs = 5000, kSendTimeoutMs = 5000;
  static constexpr size_t kMaxMessage = 15 * 1024;

  void begin(const char* host, uint16_t port, const char* path, Handler handler) {
    ws.disconnect();
    ws.begin(host, port, path);
    ws.onEvent([this, handler](WStype_t type, uint8_t* data, size_t n) {
      if (type == WStype_CONNECTED) { up = true; handler(Event::Connected, nullptr, 0); }
      if (type == WStype_DISCONNECTED) { up = false; handler(Event::Disconnected, nullptr, 0); }
      if (type == WStype_TEXT) handler(Event::Text, data, n);
      if (type == WStype_BIN) handler(Event::Binary, data, n);
    });
    ws.setReconnectInterval(reconnect);
    ws.enableHeartbeat(ping, pong, misses);
    run = true;
  }
  void stop() { ws.disconnect(); run = false; }  // net.cpp did not call loop() while the Wi-Fi was down
  void loop() { if (run) ws.loop(); }
  bool open() const { return up; }
  bool sendText(const char* s, size_t n) { return ws.sendTXT((uint8_t*)s, n); }
  bool sendBinary(const uint8_t* d, size_t n) { return ws.sendBIN(d, n); }
  void setReconnectInterval(uint32_t ms) { ws.setReconnectInterval(reconnect = ms); }
  void setHeartbeat(uint32_t a, uint32_t b, uint8_t c) { ping = a; pong = b; misses = c; ws.enableHeartbeat(a, b, c); }

 private:
  WebSocketsClient ws;
  bool up = false, run = false;
  uint32_t reconnect = 2500, ping = 0, pong = 0;
  uint8_t misses = 0;
};
