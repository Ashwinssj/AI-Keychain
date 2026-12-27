// What time is it? The phone tells the keychain each time it connects. Without the phone an internet time
// server is asked. The time zone is the phone's; until a phone has said otherwise it is India.
// (Both firmware builds, Arduino and ESP-IDF, compile this file.)
#pragma once
#include <Arduino.h>

namespace Clock {

struct Reading {
  uint16_t year;
  uint8_t month, day, weekday;             // 1-12, 1-31, 0 = Sunday
  uint8_t hour, minute, second;            // 0-23
  bool sure;                               // false: carried through a switch-off on the chip's rough sleep clock
};

void begin();                              // last known time zone
void online();                             // Wi-Fi has just been joined: compare with the internet
void fromWelcome(const String& json);      // WELCOME {"server":"...","time":<unix seconds>}
void fromPhone(const String& body);        // TIME:<unix seconds>|<minutes ahead of UTC>|<12 or 24>
void goingToSleep();                       // about to be switched off: from now on the time is a guess (minutes per night)
bool read(Reading& r);                     // false = nobody has told us the time yet
bool is24h();
String describe();                         // one line for the console

}  // namespace Clock
