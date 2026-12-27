// The part of the Arduino core that the original WebSocket library and NetworkClient.cpp need, in virtual time.
// Their own files (WString, Print, Stream, IPAddress, NetworkClient ...) are the real ones, linked in by run.sh.
#pragma once
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp32-hal-log.h"
#include "esp_arduino_version.h"
#include "esp_system.h"
#include "pgmspace.h"
#include "sdkconfig.h"
#include "stdlib_noniso.h"

typedef uint8_t byte;
typedef bool boolean;
#define bit(b) (1UL << (b))

unsigned long millis();
unsigned long micros();
void delay(uint32_t ms);
extern "C" void yield(void);
long random(long top);
void randomSeed(unsigned long seed);

#ifdef __cplusplus
#undef INADDR_NONE                               // IPAddress.h has an object of that name
#include "WString.h"
#include "Print.h"
#include "Stream.h"
#include "IPAddress.h"
struct EspClass { uint32_t getFreeHeap() { return 90000; } };
extern EspClass ESP;
#endif
