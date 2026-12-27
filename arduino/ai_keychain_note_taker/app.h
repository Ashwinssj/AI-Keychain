// Keychain behaviour: one state machine for buttons, server messages and timers.
#pragma once
#include <Arduino.h>

namespace App {
void begin(bool bootHeld);                  // after UI/Net/Audio are up; bootHeld: BOOT was not let go since switching on
void loop(uint32_t now);                    // call every main-loop pass
void serialCommand(const String& line);     // console / test commands
}
