// A small model of the SH1106: 132x64 bits of memory, the registers, and what the glass shows of them.
#pragma once
#include <stdint.h>
#include <string.h>

struct Sh1106 {
  struct Registers {                                // power-on values from the datasheet
    uint8_t contrast = 0x80, clock = 0x50, multiplex = 0x3F, offset = 0, startLine = 0, precharge = 0x22, comPins = 0x12,
            vcom = 0x35, pump = 0x32, dcdc = 0x8B, segments = 0xA0, scan = 0xC0, allOn = 0xA4, inverse = 0xA6, on = 0xAE;
    bool operator==(const Registers& o) const { return !memcmp(this, &o, sizeof(*this)); }
  };
  Registers r;
  uint8_t ram[8][132] = {};
  uint8_t page = 0, column = 0;
  int waiting = 0;                                  // first half of a two-byte command, until its value arrives
  bool stopEndsCommand = false;                     // the datasheet doesn't say whether a STOP forgets that half
  uint32_t transactions = 0, bytes = 0, commands = 0, dataBytes = 0, unknown = 0;

  // The supply dipped: registers as after power-on, memory undefined.
  template <class Random> void powerOn(Random random) {
    r = Registers();
    page = column = 0;
    waiting = 0;
    for (auto& p : ram) for (uint8_t& b : p) b = random();
  }

  void write(const uint8_t* d, size_t n) {          // the bytes after the address byte
    transactions++;
    bytes += n;
    for (size_t i = 0; i < n;) {
      uint8_t control = d[i++];
      bool more = control & 0x80, data = control & 0x40;          // Co: one byte then the next control byte
      for (; i < n; i++) {
        if (data) store(d[i]); else command(d[i]);
        if (more) { i++; break; }
      }
    }
    if (stopEndsCommand) waiting = 0;
  }

  void store(uint8_t b) {
    dataBytes++;
    if (column > 131) return;
    ram[page][column] = b;
    if (column < 131) column++;                     // it stops at the last column, the page never moves by itself
  }

  void command(uint8_t c) {
    commands++;
    if (waiting) {
      switch (waiting) {
        case 0x81: r.contrast = c; break;
        case 0xA8: r.multiplex = c & 0x3F; break;
        case 0xAD: r.dcdc = c; break;
        case 0xD3: r.offset = c & 0x3F; break;
        case 0xD5: r.clock = c; break;
        case 0xD9: r.precharge = c; break;
        case 0xDA: r.comPins = c; break;
        case 0xDB: r.vcom = c; break;
      }
      waiting = 0;
      return;
    }
    if (c <= 0x0F) column = (column & 0xF0) | c;
    else if (c <= 0x1F) column = (column & 0x0F) | (c & 0x0F) << 4;
    else if (c >= 0x30 && c <= 0x33) r.pump = c;
    else if (c >= 0x40 && c <= 0x7F) r.startLine = c & 0x3F;
    else if (c == 0x81 || c == 0xA8 || c == 0xAD || c == 0xD3 || c == 0xD5 || c == 0xD9 || c == 0xDA || c == 0xDB) waiting = c;
    else if (c == 0xA0 || c == 0xA1) r.segments = c;
    else if (c == 0xA4 || c == 0xA5) r.allOn = c;
    else if (c == 0xA6 || c == 0xA7) r.inverse = c;
    else if (c == 0xAE || c == 0xAF) r.on = c;
    else if (c >= 0xB0 && c <= 0xB7) page = c & 7;
    else if (c == 0xC0 || c == 0xC8) r.scan = c;
    else if (c == 0xE3) {}                          // no operation
    else unknown++;                                 // 0x20 (SSD1306 only) ends up here, from both drivers
  }

  uint8_t status() const { return (r.on == 0xAF ? 0x00 : 0x40) | 0x08; }     // bit 6: off; the low bits are the type

  bool lit() const { return r.on == 0xAF && r.dcdc == 0x8B; }

  // What the glass (columns 2..129, upright with A1/C8) shows when lit, in the frame buffer's format.
  void picture(uint8_t out[1024]) const {
    if (r.allOn == 0xA4 && r.inverse == 0xA6 && r.multiplex == 0x3F && !r.offset && !r.startLine && r.comPins == 0x12 &&
        r.segments == 0xA1 && r.scan == 0xC8) {     // the normal case, fast
      for (int p = 0; p < 8; p++) memcpy(out + p * 128, ram[p] + 2, 128);
      return;
    }
    memset(out, 0, 1024);
    for (int y = 0; y < 64; y++) {
      int line = r.scan == 0xC8 ? y : 63 - y;
      if (line > r.multiplex) continue;
      int row = (line + r.startLine + r.offset) & 63;
      if (r.comPins != 0x12) row = (row * 2 + row / 32) & 63;          // rows interleaved the wrong way
      for (int x = 0; x < 128; x++) {
        int column = r.segments == 0xA1 ? x + 2 : 129 - x;
        bool b = r.allOn == 0xA5 || (ram[row >> 3][column] >> (row & 7) & 1);
        if (b != (r.inverse == 0xA7)) out[x + (y >> 3) * 128] |= 1 << (y & 7);
      }
    }
  }
  bool shows(const uint8_t* buffer) const { uint8_t p[1024]; picture(p); return !memcmp(p, buffer, 1024); }
};
