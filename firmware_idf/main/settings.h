// Settings kept in flash (NVS namespace "aikc"): the same names and types the Arduino firmware wrote, so
// saved networks and the phone's address survive the change of firmware in both directions.
#pragma once
#include <Arduino.h>

namespace Settings {
bool begin();
uint8_t getByte(const char* key, uint8_t fallback);
void putByte(const char* key, uint8_t value);
String getText(const char* key, const char* fallback);
void putText(const char* key, const String& value);
void forget(const char* key);
}
