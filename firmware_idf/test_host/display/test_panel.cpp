// Both drivers' real I2C traffic into a model of the SH1106. After begin() both must leave the same registers;
// after every display() the glass must show the frame buffer; contrast and on/off must arrive.
//   test_panel original.so new.so <seed>
#include "bus.h"

namespace {

struct Side {
  const char* name;
  const DriverApi* d;
  Bus bus;
};

Op random2(Random& r) {                              // a quick drawing call; test_fuzz is the thorough one
  Op o = {};
  o.kind = r.of({kPixel, kVLine, kHLine, kLine, kFillRect, kFillRoundRect, kText, kFillCircle, kClear});
  for (int i = 0; i < 6; i++) o.a[i] = i & 1 ? r.in(-6, 66) : r.in(-6, 130);
  if (o.kind == kFillRoundRect) o.a[4] = r.in(0, 6);
  if (o.kind == kFillCircle) o.a[2] = r.in(0, 12);
  o.color = o.bg = r.in(0, 2);
  o.sizeX = o.sizeY = r.in(1, 2);
  o.cp437 = true;
  snprintf(o.text, sizeof(o.text), "%u", r.next());
  return o;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 4) return 2;
  Side side[2] = {{"original", loadDriver(argv[1]), {}}, {"new", loadDriver(argv[2]), {}}};
  Random r(strtoull(argv[3], nullptr, 0));

  // --- begin()
  std::string log[2];
  for (int i = 0; i < 2; i++) {
    Side& s = side[i];
    s.bus.random = Random(5);
    s.bus.dip();                                     // power has just come on
    s.d->attach(&s.bus);
    s.d->create();
    s.bus.tap = [&, i](const uint8_t* d, size_t n) {
      char t[8];
      for (size_t k = 0; k < n; k++) { snprintf(t, sizeof(t), " %02X", d[k]); log[i] += t; }
      log[i] += " |";
    };
    uint64_t t0 = s.bus.now;
    if (!s.d->begin()) fail("%s: begin() failed", s.name);
    s.bus.tap = nullptr;
    printf("%-8s begin(): %u writes, %u bytes, %.1f ms at %u Hz, address %02X\n   %s\n", s.name, s.bus.writes, s.bus.panel.bytes,
           (s.bus.now - t0) / 1000.0, s.bus.hz, s.bus.address, log[i].c_str());
  }
  if (!sameRegisters(side[0].bus.panel, side[1].bus.panel, true)) fail("registers after begin() differ (original / new)");
  if (side[0].bus.panel.page != side[1].bus.panel.page || side[0].bus.panel.column != side[1].bus.panel.column)
    fail("memory pointers after begin() differ");
  if (side[0].bus.address != side[1].bus.address) fail("different address");
  if (side[0].bus.panel.waiting || side[1].bus.panel.waiting) fail("a two-byte command was left unfinished");
  if (side[0].bus.panel.unknown != side[1].bus.panel.unknown) fail("different number of commands the SH1106 doesn't have");
  Op clear = {};
  clear.kind = kClear;
  for (Side& s : side) s.d->draw(clear);

  // --- drawing, contrast, on/off
  // While it is lit, display() may only send what the original sends there: page, column, picture. Registers that
  // are written again make a real panel blink.
  long registersWhileLit = 0;
  bool displaying = false;
  for (int i = 0; i < 2; i++)
    side[i].bus.tap = [&, i](const uint8_t* d, size_t n) {
      if (!displaying || !side[i].bus.panel.lit() || !n || d[0] != 0x00) return;
      for (size_t k = 1; k < n; k++)
        if (d[k] > 0x1F && (d[k] < 0xB0 || d[k] > 0xB7) && !registersWhileLit++) fail("%s: display() sent command %02X to a lit panel", side[i].name, d[k]);
    };
  long shown = 0, contrasts = 0, switches = 0, idle = 0;
  uint64_t start[2] = {side[0].bus.now, side[1].bus.now}, time[2] = {};
  uint32_t writes0[2] = {side[0].bus.writes, side[1].bus.writes}, bytes0[2] = {side[0].bus.panel.bytes, side[1].bus.panel.bytes};
  uint8_t level = 0xFF;
  bool on = true;
  for (int frame = 0; frame < 20000 && gFailures < 12; frame++) {
    if (r.chance(6)) { Op o = {}; o.kind = kRotation; o.a[0] = r.in(0, 3); for (Side& s : side) s.d->draw(o); }
    int n = r.chance(12) ? 0 : r.in(1, 12);
    if (r.chance(50)) for (Side& s : side) s.d->draw(clear);
    for (int i = 0; i < n; i++) { Op o = random2(r); for (Side& s : side) s.d->draw(o); }
    if (r.chance(10)) { level = r.next(); contrasts++; for (Side& s : side) s.d->contrast(level); }
    if (r.chance(6)) { on = !on; switches++; for (Side& s : side) s.d->command(on ? 0xAF : 0xAE); }
    if (r.chance(5)) idle++; else {
      displaying = true;
      for (int i = 0; i < 2; i++) { uint64_t t = side[i].bus.now; side[i].d->display(); time[i] += side[i].bus.now - t; }
      displaying = false;
      shown++;
      for (Side& s : side)
        if (!s.bus.panel.shows(s.d->buffer())) fail("frame %d, %s: the glass doesn't show the frame buffer", frame, s.name);
    }
    for (Side& s : side) {
      if (s.bus.panel.r.contrast != level) fail("frame %d, %s: contrast %02X, wanted %02X", frame, s.name, s.bus.panel.r.contrast, level);
      if (s.bus.panel.lit() != on) fail("frame %d, %s: panel is %s", frame, s.name, on ? "off, wanted on" : "on, wanted off");
      s.bus.wait(r.of({1, 7, 33, 40}));
    }
    if (!sameRegisters(side[0].bus.panel, side[1].bus.panel, true)) fail("frame %d: registers differ (original / new)", frame);
    if (memcmp(side[0].d->buffer(), side[1].d->buffer(), 1024)) fail("frame %d: frame buffers differ", frame);
  }
  printf("%ld frames shown (after %ld more the display was left alone), %ld contrast changes, %ld times on/off\n", shown, idle, contrasts, switches);
  for (int i = 0; i < 2; i++)
    printf("%-8s %u writes, %u bytes, %.2f ms per display() on average, longest write %u bytes, %.0f s virtual\n", side[i].name,
           side[i].bus.writes - writes0[i], side[i].bus.panel.bytes - bytes0[i], time[i] / 1000.0 / shown, side[i].bus.longest,
           (side[i].bus.now - start[i]) / 1e6);
  return finish("panel");
}
