// Just enough of the ESP32 Arduino core to compile the original display libraries on a computer. Print and
// String are the core's own files. Included before everything else (run.sh: -include), so the core's own
// Arduino.h and log header are skipped by their include guards.
#pragma once
#define Arduino_h
#define __ARDUHAL_LOG_H__
#define log_e(...) ((void)0)
#define log_w(...) ((void)0)

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pgmspace.h"
#include "stdlib_noniso.h"

typedef uint8_t byte;
typedef bool boolean;
#define LOW 0
#define HIGH 1
#define INPUT 0x01
#define OUTPUT 0x03
#define INPUT_PULLUP 0x05
#define radians(deg) ((deg) * 0.017453292519943295769236907684886)
#define constrain(amt, low, high) ((amt) < (low) ? (low) : ((amt) > (high) ? (high) : (amt)))

#ifdef __cplusplus
#include <algorithm>
#include <cmath>

#include "pins_arduino.h"                           // the board's own: D4, D5
#include "WString.h"
#include "Print.h"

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
void pinMode(uint8_t pin, uint8_t mode);
void digitalWrite(uint8_t pin, uint8_t level);

struct SerialPort : Print {
  size_t write(uint8_t) override { return 1; }
};
extern SerialPort Serial;
#endif
