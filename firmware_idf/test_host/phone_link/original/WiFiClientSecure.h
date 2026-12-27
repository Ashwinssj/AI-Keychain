#pragma once
#include "WiFi.h"
struct WiFiClientSecure : WiFiClient {           // never used: the phone is reached without TLS
  void setCACert(const char*) {}
  void setCACertBundle(const uint8_t*, size_t = 0) {}
  void setCertificate(const char*) {}
  void setPrivateKey(const char*) {}
  void setInsecure() {}
  bool verify(const char*, const char*) { return true; }
};
