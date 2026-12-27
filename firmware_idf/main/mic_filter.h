// From raw 32-bit I2S words to the 16-bit samples the phone gets: DC removal, gain, clipping, loudness.
// Integer-exact copy of the Arduino version's chain (test_host/text_mic compares the two sample by sample).
#pragma once
#include <stdint.h>

class MicFilter {
 public:
  // Converts n samples, returns the loudest one.
  int32_t run(const int32_t* raw, int16_t* pcm, int n, int shift) {
    int32_t peak = 0;
    for (int i = 0; i < n; i++) {
      int32_t x = raw[i] >> 8;                               // 24-bit signed sample
      // DC blocker, pole ~0.996. At full scale the product wraps around, exactly as in the original.
      int32_t y = x - in_ + ((int32_t)((uint32_t)out_ * 255) >> 8);
      in_ = x;
      out_ = y;
      int32_t s = y >> shift;
      if (s > 32767) s = 32767;
      if (s < -32768) s = -32768;
      pcm[i] = (int16_t)s;
      int32_t a = s < 0 ? -s : s;
      if (a > peak) peak = a;
    }
    return peak;
  }

  // ~-60 dBFS .. -6 dBFS mapped to 0..100 using integer log2 steps
  static uint8_t level(int32_t peak) {
    if (peak < 32) return 0;
    int bits = 31 - __builtin_clz((uint32_t)peak);           // 5..15
    int frac = (peak >> (bits - 3)) & 7;                     // 3 extra bits of resolution
    int v = ((bits - 5) * 8 + frac) * 100 / 80;
    return v > 100 ? 100 : (uint8_t)v;
  }

 private:
  int32_t in_ = 0, out_ = 0;
};
