// Arduino's I2C bus, as far as Adafruit_I2CDevice uses it. Every transaction goes to the test's Host.
#pragma once
#include <Arduino.h>

#define I2C_BUFFER_LENGTH 128                       // as in the ESP32 core's Wire.h

class TwoWire {
 public:
  bool begin() { return true; }
  bool begin(int, int, uint32_t = 0) { return true; }
  bool end() { return true; }
  bool setClock(uint32_t hz);
  void beginTransmission(uint8_t address) { address_ = address; n_ = 0; }
  size_t write(uint8_t b) { return write(&b, 1); }
  size_t write(const uint8_t* d, size_t n) {
    if (n > I2C_BUFFER_LENGTH - n_) n = I2C_BUFFER_LENGTH - n_;
    memcpy(buffer_ + n_, d, n);
    n_ += n;
    return n;
  }
  uint8_t endTransmission(bool stop = true);
  size_t requestFrom(uint8_t, uint8_t, uint8_t) { return 0; }
  int read() { return -1; }

 private:
  uint8_t address_ = 0, buffer_[I2C_BUFFER_LENGTH];
  size_t n_ = 0;
};
extern TwoWire Wire;
