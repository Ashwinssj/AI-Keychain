// Lightweight timing counters, printed by the STATUS console command.
#pragma once
#include <Arduino.h>

struct Perf {
  uint32_t loops = 0, loopUsSum = 0, loopUsMax = 0;      // main loop
  uint32_t pushes = 0, pushUsSum = 0, pushUsMax = 0;     // OLED display() pushes
  uint32_t windowStart = 0;
  void reset() { loops = loopUsSum = loopUsMax = pushes = pushUsSum = pushUsMax = 0; windowStart = millis(); }
};
extern Perf gPerf;
