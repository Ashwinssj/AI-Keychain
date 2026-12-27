// What the Arduino version needs from the core besides the real sources: clock, chip, SHA-1.
#include <Arduino.h>

#include "kernel.h"
#include "log.h"
#include "world.h"
#include "nvs_flash.h"
#include "sha/sha_parallel_engine.h"

EspClass ESP;
uint32_t EspClass::getFreeHeap() { return 150000; }
void EspClass::restart() { logLine("X", "restart"); abort(); }

extern "C" {
unsigned long millis(void) { return sim::ms(); }
unsigned long micros(void) { return (uint32_t)sim::now; }
void delay(uint32_t ms) { vTaskDelay(ms); }
void yield(void) { sim::sleepUntil(sim::now); }
BaseType_t xTaskCreateUniversal(TaskFunction_t f, const char* name, uint32_t stack, void* arg, UBaseType_t prio, TaskHandle_t* out, BaseType_t) {
  return xTaskCreate(f, name, stack, arg, prio, out);
}
}
void randomSeed(unsigned long) {}
long random(long below) { return below > 0 ? rnd() % below : 0; }
long random(long from, long below) { return from + random(below - from); }

void sha1(const std::string& in, uint8_t out[20]);   // phones.cpp
extern "C" void esp_sha(esp_sha_type, const unsigned char* in, size_t n, unsigned char* out) { sha1(std::string((const char*)in, n), out); }

void glueBegin() { nvs_flash_init(); }               // the core does this before setup()
void glueReport() {}

// The access point half of the WiFi class (AP.cpp, WiFiAP.cpp) isn't used by the keychain.
#include <WiFi.h>
APClass::APClass() {}
APClass::~APClass() {}
bool APClass::onEnable() { logLine("X", "access point switched on"); return false; }
bool APClass::onDisable() { return true; }
size_t APClass::printDriverInfo(Print&) const { return 0; }

// from the chip's C library
extern "C" char* utoa(unsigned v, char* out, int base) {
  char t[40];
  int n = 0;
  do { t[n++] = "0123456789abcdefghijklmnopqrstuvwxyz"[v % base]; v /= base; } while (v);
  for (int i = 0; i < n; i++) out[i] = t[n - 1 - i];
  out[n] = 0;
  return out;
}
extern "C" char* itoa(int v, char* out, int base) {
  if (v < 0 && base == 10) { out[0] = '-'; utoa(0u - (unsigned)v, out + 1, base); return out; }
  return utoa((unsigned)v, out, base);
}
