// Keychain behaviour: one state machine for buttons, server messages and timers.
#pragma once
#include <Arduino.h>

namespace App {
void begin();                               // after UI/Net/Audio are up
void loop(uint32_t now);                    // call every main-loop pass
void serialCommand(const String& line);     // console / test commands
}
