// What app.cpp needs of the Arduino core besides ../display/original_stubs.
#pragma once
#ifdef ORIGINAL
#include <Arduino.h>
int digitalRead(uint8_t pin);
struct EspStub {
  uint32_t getFreeHeap() { return 100000; }
  [[noreturn]] void restart() { throw 2; }
};
extern EspStub ESP;
#endif
