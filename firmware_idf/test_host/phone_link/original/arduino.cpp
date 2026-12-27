#include <Arduino.h>

#include "../peer.h"
#include "NetworkManager.h"
#include "sha/sha_parallel_engine.h"

EspClass ESP;
NetworkManager Network;
// Stream::readStringUntil() waits by reading the clock in a loop. On the chip that takes time and the more
// important tasks go on meanwhile; here 30 looks at the clock are one millisecond.
unsigned long millis() {
  static uint32_t last = 0, looks = 0;
  if (last != Sim::now()) looks = 0;
  if (++looks > 30) { looks = 0; Sim::sleep(1); }
  return last = Sim::now();
}
unsigned long micros() { return Sim::clockRead() * 1000ul; }
void delay(uint32_t ms) { Sim::sleep(ms); }
extern "C" void yield() { Sim::sleep(0); }
long random(long top) { return top > 0 ? esp_random() % top : 0; }
void randomSeed(unsigned long) {}
extern "C" char* utoa(unsigned v, char* s, int radix) { sprintf(s, radix == 16 ? "%x" : "%u", v); return s; }
extern "C" char* itoa(int v, char* s, int radix) { sprintf(s, radix == 16 ? "%x" : "%d", v); return s; }
void esp_sha(esp_sha_type, const unsigned char* in, size_t n, unsigned char* out) {
  memcpy(out, sha1(Bytes((const char*)in, n)).data(), 20);
}
