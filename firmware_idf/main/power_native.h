// Additions to the shared power.h that only the ESP-IDF build has.
#pragma once
#include <stdint.h>

namespace Power {
// Testing without a finger on the button: the next off() wakes up by itself after this many seconds and
// goes through the normal "BOOT was held" start.
void wakeAfter(uint32_t seconds);
}
