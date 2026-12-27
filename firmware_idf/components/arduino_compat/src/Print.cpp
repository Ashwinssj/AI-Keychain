#include "Print.h"

#include <math.h>
#include <stdio.h>

size_t Print::write(const uint8_t* data, size_t n) {
  size_t done = 0;
  while (n--) done += write(*data++);
  return done;
}

size_t Print::vprintf(const char* format, va_list args) {
  char small[96];
  va_list again;
  va_copy(again, args);
  int n = vsnprintf(small, sizeof(small), format, args);
  size_t done = 0;
  if (n > 0 && n < (int)sizeof(small)) {
    done = write((const uint8_t*)small, n);
  } else if (n > 0) {
    char* big = (char*)malloc(n + 1);
    if (big) {
      vsnprintf(big, n + 1, format, again);
      done = write((const uint8_t*)big, n);
      free(big);
    }
  }
  va_end(again);
  return done;
}

size_t Print::printf(const char* format, ...) {
  va_list args;
  va_start(args, format);
  size_t n = vprintf(format, args);
  va_end(args);
  return n;
}

size_t Print::print(long v, int base) {
  if (base == DEC && v < 0) { size_t n = write((uint8_t)'-'); return n + number(0UL - (unsigned long)v, DEC); }
  return number(v, base);
}

size_t Print::print(unsigned long v, int base) { return base == 0 ? write((uint8_t)v) : number(v, base); }

size_t Print::number(unsigned long v, uint8_t base) {
  if (base < 2) base = DEC;
  char t[8 * sizeof(v) + 1];
  char* p = t + sizeof(t) - 1;
  *p = 0;
  do { unsigned d = v % base; *--p = d < 10 ? '0' + d : 'A' + d - 10; v /= base; } while (v);
  return write(p);
}

size_t Print::print(double v, int digits) {
  if (isnan(v)) return write("nan");
  if (isinf(v)) return write("inf");
  if (v > 4294967040.0 || v < -4294967040.0) return write("ovf");
  size_t n = 0;
  if (v < 0.0) { n += write((uint8_t)'-'); v = -v; }
  uint8_t left = digits;
  double rounding = 0.5;
  for (int i = 0; i < left; i++) rounding /= 10.0;
  v += rounding;
  unsigned long whole = (unsigned long)v;
  double rest = v - (double)whole;
  n += print(whole);
  if (left) n += write((uint8_t)'.');
  while (left--) {
    rest *= 10.0;
    unsigned d = (unsigned)rest;
    n += write((uint8_t)('0' + d));
    rest -= d;
  }
  return n;
}
