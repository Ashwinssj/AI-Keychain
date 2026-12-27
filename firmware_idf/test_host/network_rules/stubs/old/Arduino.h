// The part of the Arduino core that net.cpp and its libraries use. String, Print, Stream, IPAddress, WiFi,
// NetworkClient, Preferences ... are the real sources of the core; only the chip itself is replaced.
#pragma once
#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp32-hal.h"
#include "stdlib_noniso.h"

#define bit(b) (1UL << (b))
#define constrain(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))
typedef uint8_t byte;
typedef bool boolean;

#ifdef __cplusplus
#include <algorithm>
#include <cmath>

#include "WString.h"
#include "Stream.h"
#include "Printable.h"
#include "Print.h"
#include "IPAddress.h"
#include "Client.h"
#include "Server.h"
#include "Udp.h"

using std::abs;
using std::isinf;
using std::isnan;
using std::max;
using std::min;
using std::round;

void randomSeed(unsigned long seed);
long random(long below);
long random(long from, long below);

struct EspClass {
  uint32_t getFreeHeap();
  void restart();
};
extern EspClass ESP;
class NetworkClient;
#endif
