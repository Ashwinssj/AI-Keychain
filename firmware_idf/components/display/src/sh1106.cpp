#include <Adafruit_SH110X.h>

#include "panel_bus.h"

namespace {
constexpr uint8_t kCommand = 0x00, kData = 0x40;   // first byte of every transfer
constexpr uint8_t kNop = 0xE3;                     // taken as the value of a command that was cut off halfway
constexpr uint8_t kColumnOffset = 2;               // the SH1106 has 132 columns, the glass shows 2..129
constexpr uint8_t kStatusOff = 0x40;               // status byte: set while the panel is off, as after a restart
constexpr uint32_t kFullEveryMs = 2000, kLookEveryMs = 500, kRetryMs = 500;
}

PanelHealth gPanel;

bool Adafruit_SH1106G::send(const uint8_t* data, size_t n) {
  if (PanelBus::write(data, n)) return true;
  gPanel.errors++;
  healthy_ = false;
  stale_ = true;
  if (!tells_) lost_ = true;                       // it may have restarted, and we can't ask it
  return false;
}

// What the panel says about itself; -1: nothing. This never shows on the glass.
int Adafruit_SH1106G::status() {
  uint8_t s = 0;
  return PanelBus::read(kCommand, &s, 1) ? s : -1;
}

void Adafruit_SH1106G::look() {
  int s = status();
  if (s < 0) {
    gPanel.errors++;
    healthy_ = false;
    stale_ = true;
  } else if (s & kStatusOff) {
    lost_ = stale_ = true;                         // off, although we switched it on: it has restarted
  }
}

// Register values as in Adafruit's driver for this panel, with the wanted contrast. On a panel that is showing a
// picture this is visible (it blinks), so: only at the start, after a restart of the panel, or while it is dark.
bool Adafruit_SH1106G::setUp() {
  const uint8_t registers[] = {
      kCommand, kNop,
      0xD5, 0x80,       // clock
      0xA8, 0x3F,       // 64 rows
      0xD3, 0x00, 0x40, // no vertical shift
      0xA1, 0xC8,       // orientation
      0xDA, 0x12,       // row wiring
      0x81, contrast_,
      0xD9, 0x1F, 0xDB, 0x40, 0x33,   // drive levels, 9 V
      0xA6,             // not inverted
      0xA4,             // show the memory, not "all on"
  };
  return send(registers, sizeof(registers));
}

bool Adafruit_SH1106G::begin(uint8_t address, bool) {
  address_ = address;
  clearDisplay();
  on_ = true;
  contrast_ = 0xFF;
  if (!PanelBus::open(bus_->sda(), bus_->scl(), hz_, address_)) {
    PanelBus::recover();                              // a restart mid-transfer can leave the bus held down
    if (!PanelBus::open(bus_->sda(), bus_->scl(), hz_, address_)) return false;
  }
  healthy_ = stale_ = lost_ = true;
  tells_ = false;
  // Not repeated later: the charge pump may only be set while the panel is off (after a voltage dip it is on by
  // itself), and 0x20 is a command of a similar chip that Adafruit's driver sends too.
  const uint8_t first[] = {kCommand, kNop, SH110X_DISPLAYOFF, 0xAD, 0x8B, 0x20, 0x10};
  if (!send(first, sizeof(first)) || !setUp()) return false;
  delay(100);           // the charge pump needs this before the panel is switched on
  lost_ = !lightUp();
  return healthy_;
}

// Switches it on. Can it be asked later whether it still is? Its status byte before and after this shows it. Each is
// read again if it got lost: this is decided once, for as long as the keychain runs.
bool Adafruit_SH1106G::lightUp() {
  int before = 0;
  if (!tells_) {
    const uint8_t off[] = {kCommand, kNop, SH110X_DISPLAYOFF};
    send(off, sizeof(off));                           // still lit if only the keychain restarted
    before = status();
    if (before < 0) before = status();
  }
  const uint8_t m[] = {kCommand, kNop, SH110X_DISPLAYON};
  if (!send(m, sizeof(m)) && !send(m, sizeof(m))) return false;
  if (!tells_) {
    int after = status();
    if (after < 0) after = status();
    tells_ = before >= 0 && before & kStatusOff && after >= 0 && !(after & kStatusOff);
    if (before < 0 || after < 0) PanelBus::recover();   // a panel that doesn't like to be read must not block the bus
    gPanel.saysOff = before;
    gPanel.saysOn = after;
  }
  return true;
}

void Adafruit_SH1106G::oled_command(uint8_t c) {
  if (c == SH110X_DISPLAYON) {
    if (on_ && tells_) look();
    if (!on_ || lost_) {                              // it is dark: nobody sees the registers being written, and
      on_ = stale_ = true;                            // it may have lost them meanwhile
      lost_ = !setUp();
    }
  }
  if (c == SH110X_DISPLAYOFF) on_ = false;
  const uint8_t m[] = {kCommand, kNop, c};
  if (!send(m, sizeof(m)) && !send(m, sizeof(m))) lost_ = true;       // once more: after "off" no display() repairs it
}

void Adafruit_SH1106G::setContrast(uint8_t level) {
  contrast_ = level;
  const uint8_t m[] = {kCommand, kNop, 0x81, level};
  if (!send(m, sizeof(m))) lost_ = true;
}

void Adafruit_SH1106G::display() {
  uint32_t now = millis();
  bool ask = tells_ && on_ && now - lastLook_ >= kLookEveryMs;
  if (!healthy_) {                                    // it stopped answering: try to bring it back
    if (now - lastTry_ < kRetryMs && lastTry_) return;
    lastTry_ = now ? now : 1;
    PanelBus::recover();
    if (!PanelBus::open(bus_->sda(), bus_->scl(), hz_, address_)) return;
    healthy_ = true;
    ask = tells_ && on_;                              // only a bad wire, or did it lose its power too?
  }
  if (ask) {
    lastLook_ = now;
    look();
    if (!healthy_) return;
  }
  bool all = lost_ || stale_ || now - lastFull_ >= kFullEveryMs;
  if (!touched_ && !all) return;                      // nothing was drawn since the last time
  if (lost_ && !setUp()) return;
  uint8_t packet[1 + kCols];
  packet[0] = kData;
  for (int p = 0; p < kPages; p++) {
    const uint8_t* row = buf_ + p * kCols;
    if (!all && !memcmp(row, sent_ + p * kCols, kCols)) continue;
    const uint8_t at[] = {kCommand, (uint8_t)(0xB0 + p), (uint8_t)(0x10 + (kColumnOffset >> 4)), kColumnOffset & 0xF};
    memcpy(packet + 1, row, kCols);
    if (!send(at, sizeof(at)) || !send(packet, sizeof(packet))) return;
    memcpy(sent_ + p * kCols, row, kCols);
  }
  if (lost_) {                                        // a panel that restarted is off: lit once the picture is there
    const uint8_t off[] = {kCommand, kNop, SH110X_DISPLAYOFF};
    if (on_ ? !lightUp() : !send(off, sizeof(off))) return;
    lost_ = false;
    gPanel.setUps++;
  }
  if (all) { stale_ = false; lastFull_ = now; }
  touched_ = false;
}

void Adafruit_SH1106G::clearDisplay() {
  memset(buf_, 0, sizeof(buf_));
  touched_ = true;
}

void Adafruit_SH1106G::drawPixel(int16_t x, int16_t y, uint16_t color) {
  if (x < 0 || y < 0 || x >= width() || y >= height()) return;
  switch (getRotation()) {
    case 1: { int16_t t = x; x = WIDTH - 1 - y; y = t; break; }
    case 2: x = WIDTH - 1 - x; y = HEIGHT - 1 - y; break;
    case 3: { int16_t t = x; x = y; y = HEIGHT - 1 - t; break; }
  }
  uint8_t& b = buf_[x + (y >> 3) * kCols];
  uint8_t bit = 1 << (y & 7);
  if (color == SH110X_WHITE) b |= bit;
  else if (color == SH110X_BLACK) b &= ~bit;
  else if (color == SH110X_INVERSE) b ^= bit;
  touched_ = true;
}

bool Adafruit_SH1106G::getPixel(int16_t x, int16_t y) const {
  if (x < 0 || y < 0 || x >= width() || y >= height()) return false;
  switch (getRotation()) {
    case 1: { int16_t t = x; x = WIDTH - 1 - y; y = t; break; }
    case 2: x = WIDTH - 1 - x; y = HEIGHT - 1 - y; break;
    case 3: { int16_t t = x; x = y; y = HEIGHT - 1 - t; break; }
  }
  return buf_[x + (y >> 3) * kCols] >> (y & 7) & 1;
}

// A rectangle in memory order: up to 8 rows of pixels per byte.
void Adafruit_SH1106G::block(int x0, int y0, int x1, int y1, uint16_t color) {
  for (int p = y0 >> 3; p <= y1 >> 3; p++) {
    uint8_t mask = 0xFF;
    if (p == y0 >> 3) mask &= 0xFF << (y0 & 7);
    if (p == y1 >> 3) mask &= 0xFF >> (7 - (y1 & 7));
    uint8_t* b = buf_ + p * kCols + x0;
    int n = x1 - x0 + 1;
    if (color == SH110X_WHITE) while (n--) *b++ |= mask;
    else if (color == SH110X_BLACK) while (n--) *b++ &= ~mask;
    else if (color == SH110X_INVERSE) while (n--) *b++ ^= mask;
  }
  touched_ = true;
}

// Draws the visible part of a normal rectangle. false: an odd case (zero/negative size, sideways
// rotation) that the caller leaves to the library's own pixel-by-pixel code, quirks included.
bool Adafruit_SH1106G::clip(int x, int y, int w, int h, uint16_t color) {
  if (w <= 0 || h <= 0 || getRotation() & 1) return false;
  int x0 = max(x, 0), y0 = max(y, 0), x1 = min(x + w, kCols) - 1, y1 = min(y + h, kPages * 8) - 1;
  if (x0 > x1 || y0 > y1) return true;
  if (getRotation() == 2) block(kCols - 1 - x1, kPages * 8 - 1 - y1, kCols - 1 - x0, kPages * 8 - 1 - y0, color);
  else block(x0, y0, x1, y1, color);
  return true;
}

void Adafruit_SH1106G::drawFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) {
  if (!clip(x, y, 1, h, color)) Adafruit_GFX::drawFastVLine(x, y, h, color);
}
void Adafruit_SH1106G::drawFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
  if (!clip(x, y, w, 1, color)) Adafruit_GFX::drawFastHLine(x, y, w, color);
}
void Adafruit_SH1106G::fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
  if (!clip(x, y, w, h, color)) Adafruit_GFX::fillRect(x, y, w, h, color);
}
