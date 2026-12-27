// ui.cpp finds this header before the library's own. It adds a reporter around the three calls that reach the
// panel, so the test sees every frame ui.cpp displays (pushRaw() included) without touching ui.cpp.
#pragma once
#include_next <Adafruit_SH110X.h>

#include "host.h"

Host* host();

class ReportingSH1106G : public Adafruit_SH1106G {
 public:
  using Adafruit_SH1106G::Adafruit_SH1106G;
  void display() { host()->calling(); Adafruit_SH1106G::display(); host()->displayed(getBuffer()); }
  void setContrast(uint8_t level) { host()->calling(); Adafruit_SH1106G::setContrast(level); host()->contrast(level); }
  void oled_command(uint8_t c) { host()->calling(); Adafruit_SH1106G::oled_command(c); host()->command(c); }
};
#define Adafruit_SH1106G ReportingSH1106G
