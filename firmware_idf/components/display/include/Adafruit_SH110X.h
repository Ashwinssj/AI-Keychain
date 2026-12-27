// SH1106 128x64 OLED, native driver. It keeps the class and constant names the shared screen code uses,
// so ui.cpp compiles unchanged; the implementation is ours (src/sh1106.cpp) and is checked pixel by pixel
// against Adafruit's driver in test_host.
//
// Differences from the Arduino library, none of them visible in a picture:
//  - only the 128-byte rows ("pages") that changed are sent, so a frame takes up to 25 ms instead of always 25:
//    the eyes move more smoothly, and effects that show frames without a pause (switching on) are over sooner;
//  - rectangles and lines are drawn bytewise instead of pixel by pixel;
//  - twice a second the display is asked whether it is still on. One that restarted by itself (voltage dip) says
//    no and is set up again. One that stopped answering (loose wire) is tried twice a second until it is back.
// The registers of a display that is showing a picture are never written again: this makes it blink.
#pragma once
#include <Adafruit_GFX.h>
#include "Wire.h"

#define SH110X_BLACK 0
#define SH110X_WHITE 1
#define SH110X_INVERSE 2
#define SH110X_DISPLAYOFF 0xAE
#define SH110X_DISPLAYON 0xAF

struct PanelHealth {                        // for the console
  int saysOff = -1, saysOn = -1;            // its status byte at the start while off / on, -1 = it can't be read
  uint32_t errors = 0;                      // transfers that failed
  uint32_t setUps = 0;                      // times it was set up again after the start
};
extern PanelHealth gPanel;

class Adafruit_SH1106G : public Adafruit_GFX {
 public:
  Adafruit_SH1106G(uint16_t w, uint16_t h, TwoWire* bus, int16_t resetPin = -1, uint32_t hz = 400000, uint32_t = 0)
      : Adafruit_GFX(w, h), bus_(bus), hz_(hz) { (void)resetPin; }

  bool begin(uint8_t address = 0x3C, bool reset = true);
  void display() override;
  void clearDisplay() override;
  void drawPixel(int16_t x, int16_t y, uint16_t color) override;
  void drawFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) override;
  void drawFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) override;
  void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) override;
  bool getPixel(int16_t x, int16_t y) const;
  uint8_t* getBuffer() { return buf_; }
  void setContrast(uint8_t level);
  void oled_command(uint8_t c);

 private:
  static constexpr int kPages = 8, kCols = 128;
  TwoWire* bus_;
  uint32_t hz_;
  uint8_t address_ = 0x3C;
  uint8_t buf_[kPages * kCols] = {};
  uint8_t sent_[kPages * kCols] = {};       // what the display is showing
  bool touched_ = true;                     // something was drawn since the last display()
  bool stale_ = true;                       // it may not be showing sent_: send all of it
  bool lost_ = true;                        // its registers may be wrong too
  bool healthy_ = false, on_ = true;
  bool tells_ = false;                      // its status byte says whether it is on
  uint8_t contrast_ = 0xFF;
  uint32_t lastFull_ = 0, lastTry_ = 0, lastLook_ = 0;

  bool setUp();
  bool lightUp();
  void look();
  int status();
  bool send(const uint8_t* data, size_t n);
  void block(int x0, int y0, int x1, int y1, uint16_t color);   // inclusive, already on screen
  bool clip(int x, int y, int w, int h, uint16_t color);
};
