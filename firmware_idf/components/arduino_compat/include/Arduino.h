// The few Arduino names the shared screen/app code uses, implemented directly on ESP-IDF.
//
// app.cpp and ui.cpp are the same files the Arduino build compiles (arduino/ai_keychain_note_taker),
// so both firmwares have one copy of the behaviour. Everything below them (display, microphone, Wi-Fi,
// WebSocket, power, console) is native ESP-IDF code; there is no Arduino core in this build.
#pragma once
#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <cmath>

#include "Print.h"
#include "WString.h"
#include "pgmspace.h"

typedef uint8_t byte;
typedef bool boolean;

#define LOW 0
#define HIGH 1
#define INPUT 0x01
#define OUTPUT 0x03
#define INPUT_PULLUP 0x05

#define constrain(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))
#define radians(deg) ((deg) * 0.017453292519943295)
using std::abs;
using std::isinf;
using std::isnan;
using std::max;
using std::min;
using std::round;

uint32_t millis();
uint32_t micros();
void delay(uint32_t ms);
inline void yield() {}
long random(long below);
long random(long from, long below);
void pinMode(int pin, int mode);
int digitalRead(int pin);
void digitalWrite(int pin, int level);

// Seeed XIAO ESP32C3: printed pin name -> GPIO
static constexpr uint8_t D0 = 2, D1 = 3, D2 = 4, D3 = 5, D4 = 6, D5 = 7, D6 = 21, D7 = 20, D8 = 8, D9 = 9, D10 = 10;
static constexpr uint8_t A0 = 2, A1 = 3, A2 = 4;

// USB serial console. Never waits: when nobody is reading, text is dropped (a blocking console used to
// freeze the keychain for seconds whenever it was plugged into a computer with no terminal open).
class UsbConsole : public Print {
 public:
  bool begin(unsigned long baud = 115200);
  void setTxTimeoutMs(uint32_t) {}
  int available();
  int read();
  using Print::write;
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* data, size_t n) override;
};
extern UsbConsole Serial;

struct EspChip {
  uint32_t getFreeHeap();
  [[noreturn]] void restart();
};
extern EspChip ESP;
