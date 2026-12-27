// Only so the WebSockets library compiles: the link to the phone isn't encrypted, this is never called.
#pragma once
#include "NetworkClient.h"
class WiFiClientSecure : public NetworkClient {
 public:
  void setCACert(const char*) {}
  void setCertificate(const char*) {}
  void setPrivateKey(const char*) {}
  void setCACertBundle(const uint8_t*, size_t = 0) {}
  void setInsecure() {}
  bool verify(const char*, const char*) { return false; }
};
