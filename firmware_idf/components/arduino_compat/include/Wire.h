// The I2C bus as the shared code names it. It only carries the pins and speed: the display driver
// (components/display) owns the bus.
#pragma once
#include <stdint.h>

class TwoWire {
 public:
  bool begin(int sda, int scl, uint32_t hz = 0) { sda_ = sda; scl_ = scl; if (hz) hz_ = hz; return true; }
  bool setClock(uint32_t hz) { hz_ = hz; return true; }
  int sda() const { return sda_; }
  int scl() const { return scl_; }
  uint32_t clock() const { return hz_; }

 private:
  int sda_ = -1, scl_ = -1;
  uint32_t hz_ = 100000;
};
extern TwoWire Wire;
