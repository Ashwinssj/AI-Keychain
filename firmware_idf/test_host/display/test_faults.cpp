// Faults on the wire and in the supply, on a virtual clock. After every fault the glass must show the right
// picture again with the wanted contrast and on/off state, and no call may block longer than its timeouts.
//   test_faults driver.so <seed> [report]        report: only print what happens (used for the original)
#include <stddef.h>

#include <algorithm>

#include "bus.h"

namespace {

// The longest one call may take: clear the bus, look for the panel, one write that times out (50 ms each),
// and up to one whole picture that was sent before the wire broke.
constexpr uint32_t kPictureUs = 30000, kCallLimitUs = 3 * Bus::kTimeoutUs + kPictureUs;
constexpr uint32_t kDipLimitUs = 700000;              // a silent dip is noticed when the panel is asked (0.5 s)
constexpr uint32_t kRetryLimitUs = 700000;            // a wire that works again is noticed by the next try (0.5 s)
constexpr uint32_t kOnceLimitUs = 200000;             // a single lost write is repaired by the next frame

const DriverApi* gDriver;
Sh1106::Registers gWanted;                            // what a healthy begin() leaves
bool gReport = false;
Bus::Reading gReading = Bus::kReads;                  // how the panel answers when it is asked for its status

struct Rig {
  Bus bus;
  Random r;
  uint8_t level = 0xFF;                               // what was asked for
  bool on = true;
  uint32_t longest = 0, beginTook = 0;
  uint64_t blocked = 0, rightSince = 0, darkSince = 0, dark = 0;
  bool wasRight = false, isDark = true, watching = false;
  bool drawing = true;                                // false: display() is called although nothing was drawn

  explicit Rig(uint64_t seed) : r(seed) {
    bus.hz = 400000;
    bus.random = Random(seed ^ 77);
    bus.panel.stopEndsCommand = seed & 1;             // both readings of the datasheet
    bus.reading = gReading;
    bus.dip();
    bus.tap = [this](const uint8_t*, size_t) { glass(); };
    gDriver->attach(&bus);
    gDriver->create();
  }
  void glass() {                                      // how long is it dark although it should be lit?
    bool now = on && !bus.panel.lit();
    if (now == isDark) return;
    if (now) darkSince = bus.now;
    else if (watching) dark += bus.now - darkSince;
    isDark = now;
  }
  void watch() { watching = true; dark = 0; darkSince = bus.now; }
  bool stateRight() const {                           // registers, contrast, on/off
    Sh1106::Registers w = gWanted;
    w.contrast = level;
    w.on = on ? 0xAF : 0xAE;
    if (!on) return bus.panel.r.on == 0xAE;           // dark is dark: the other registers don't show
    return bus.panel.r == w;
  }
  bool right() const { return stateRight() && (!on || bus.panel.shows(gDriver->buffer())); }
  void look() {
    glass();
    bool now = right();
    if (now && !wasRight) rightSince = bus.now;
    wasRight = now;
  }
  template <class F> void timed(F f) {
    uint64_t t = bus.now;
    f();
    uint32_t took = bus.now - t;
    longest = std::max(longest, took);
    blocked += took;
    look();
  }
  void begin() { uint64_t t = bus.now; gDriver->begin(); beginTook = bus.now - t; look(); }
  void contrast(uint8_t v) { level = v; timed([&] { gDriver->contrast(v); }); }
  void power(bool v) { on = v; glass(); timed([&] { gDriver->command(v ? 0xAF : 0xAE); }); }
  void draw() {                                       // as the screens do it: clear, draw
    Op o = {};
    o.kind = kClear;
    gDriver->draw(o);
    o.color = 1;
    for (int i = r.in(1, 5); i--;) {
      o.kind = kFillRoundRect;
      o.a[0] = r.in(0, 110); o.a[1] = r.in(0, 56); o.a[2] = r.in(1, 40); o.a[3] = r.in(1, 30); o.a[4] = r.in(0, 6);
      gDriver->draw(o);
    }
  }
  void frame() { if (drawing) draw(); timed([] { gDriver->display(); }); }
  void frames(int n, int ms = 33) { while (n--) { frame(); bus.wait(ms); } }
  void dip() { bus.dip(); look(); }
  // Three more seconds of frames, longer than any repair takes. Since when has everything been right, counted
  // from the moment the fault was over? -1 = never.
  int64_t healed(uint64_t faultOver) { return healedAfter(faultOver); }
  int64_t healedAfter(const uint64_t& faultOver) {    // a fault that may only happen in these frames
    frames(95);
    if (!wasRight) return -1;
    return rightSince > faultOver ? (int64_t)(rightSince - faultOver) : 0;
  }
};

struct Result {                                       // one line of the table
  std::string what;
  uint32_t limitUs;                                   // right again within this time
  long runs = 0, never = 0, late = 0;
  int64_t worst = 0, sum = 0;
  uint32_t longest = 0;
  uint64_t dark = 0;
  std::string first;
  void add(int64_t healed, const Rig& g, const std::string& detail) {
    runs++;
    longest = std::max(longest, g.longest);
    dark = std::max(dark, g.dark);
    if (healed < 0 || healed > limitUs) { if (first.empty()) first = detail; (healed < 0 ? never : late)++; }
    if (healed < 0) return;
    worst = std::max(worst, healed);
    sum += healed;
  }
  void print(uint32_t callLimit = kCallLimitUs) {
    printf("%-46s %4ld runs: right again after %6.1f ms on average, %6.1f at most; dark for %6.1f at most; longest call %5.1f ms",
           what.c_str(), runs, runs > never ? sum / 1000.0 / (runs - never) : 0.0, worst / 1000.0, dark / 1000.0, longest / 1000.0);
    if (never) printf("; %ld NEVER right", never);
    if (never || late) printf(" (%s)", first.c_str());
    printf("\n");
    fflush(stdout);
    if (gReport) return;
    if (never) fail("%s: %ld of %ld runs did not recover", what.c_str(), never, runs);
    if (late) fail("%s: %ld of %ld runs took longer than %.0f ms", what.c_str(), late, runs, limitUs / 1000.0);
    if (longest > callLimit) fail("%s: a call blocked for %.1f ms (limit %.0f)", what.c_str(), longest / 1000.0, callLimit / 1000.0);
  }
};

std::string text(const char* format, ...) __attribute__((format(printf, 1, 2)));
std::string text(const char* format, ...) {
  char t[120];
  va_list a;
  va_start(a, format);
  vsnprintf(t, sizeof(t), format, a);
  va_end(a);
  return t;
}

// What a day looks like to the driver: start, contrast, frames, dimmed for sleep, bright again.
void script(Rig& g) {
  g.begin();
  g.contrast(0xCF);
  g.frames(4);
  g.contrast(0x10);
  g.frames(3);
  g.contrast(0xCF);
  g.frames(1);
}

void singleFailures() {
  for (Bus::How how : {Bus::kNoAnswer, Bus::kCutOff, Bus::kStuck}) {
    Rig clean(2);
    script(clean);
    int writes = clean.bus.writes;                    // so many can fail
    Result res{text("one write fails (%s), any of %d", howName(how), writes), kOnceLimitUs};
    for (int k = 0; k < writes; k++)
      for (int variant = 0; variant < (how == Bus::kCutOff ? 8 : 2); variant++) {
        Rig g(2 + variant);
        g.bus.failAt = k;
        g.bus.failHow = how;
        uint64_t at = 0;
        g.bus.failedAt = &at;
        script(g);
        g.watching = k > 2;
        res.add(g.healedAfter(at), g, text("write %d", k));
      }
    res.print();
  }
}

// The command itself is lost, and nothing is drawn afterwards that could repair it: screen off for hours.
void lostSwitchOff() {
  for (Bus::How how : {Bus::kNoAnswer, Bus::kCutOff, Bus::kStuck}) {
    Result res{text("\"off\" is lost once (%s), then silence", howName(how)), 2 * Bus::kTimeoutUs + 1000};
    for (int i = 0; i < 40; i++) {
      Rig g(100 + i);
      g.begin();
      g.contrast(0xCF);
      g.frames(5);
      g.bus.failAt = 0;
      g.bus.failHow = how;
      uint64_t t = g.bus.now;
      g.power(false);
      int64_t took = g.wasRight ? (int64_t)(g.bus.now - t) : -1;
      g.bus.wait(3600 * 1000);                        // an hour in the dark
      g.power(true);                                  // and it must come back
      if (took >= 0 && g.healed(g.bus.now) < 0) took = -1;
      res.add(took, g, "the panel stays on");
    }
    res.print();
  }
}

// A lost contrast command is repaired by the next display(), even if nothing was drawn in between.
void lostContrast() {
  for (Bus::How how : {Bus::kNoAnswer, Bus::kCutOff, Bus::kStuck}) {
    Result res{text("contrast is lost once (%s), nothing is drawn", howName(how)), kOnceLimitUs};
    for (int i = 0; i < 40; i++) {
      Rig g(200 + i);
      g.begin();
      g.frames(5);
      g.drawing = false;
      g.bus.failAt = 0;
      g.bus.failHow = how;
      uint64_t t = g.bus.now;
      g.contrast(0x10 + i);
      res.add(g.healed(t), g, "contrast stays wrong");
    }
    res.print();
  }
}

void outages() {
  for (Bus::How how : {Bus::kNoAnswer, Bus::kCutOff, Bus::kStuck}) {
    Result res{text("no writes for 1 ms .. 60 s (%s)", howName(how)), kRetryLimitUs};
    for (int ms : {1, 3, 10, 30, 60, 100, 200, 350, 499, 501, 750, 1000, 1700, 3000, 10000, 60000})
      for (int i = 0; i < 12; i++) {
        Rig g(1000 + i * 7 + ms);
        g.begin();
        g.contrast(0x9A);
        for (int k = 0; k < 20; k++) g.frames(1, g.r.in(1, 40));
        g.watch();
        uint64_t from = g.bus.now + g.r.in(0, 60000), to = from + ms * 1000ull;
        g.bus.faults.push_back({from, to, how});
        bool changed = false;
        while (g.bus.now < to) {
          g.frames(1);
          if (!changed && g.bus.now > from + ms * 500ull) { g.contrast(0x20 + i); changed = true; }   // meanwhile dimmed
        }
        res.add(g.healed(to), g, text("%d ms, run %d", ms, i));
      }
    res.print();
  }
}

void dips() {
  // The panel restarts, the wire never notices.
  Result res{"voltage dip, every write acknowledged", kDipLimitUs};
  for (int i = 0; i < 400; i++) {
    Rig g(3000 + i);
    g.begin();
    g.contrast(0x9A);
    g.frames(g.r.in(1, 90));
    g.bus.now += g.r.in(0, 33000);
    g.watch();
    g.dip();
    res.add(g.healed(g.bus.now), g, "registers are never sent again");
  }
  res.print();

  Result still{"voltage dip while nothing is drawn", kDipLimitUs};
  for (int i = 0; i < 100; i++) {
    Rig g(3500 + i);
    g.begin();
    g.contrast(0x9A);
    g.frames(g.r.in(1, 90));
    g.drawing = false;
    g.watch();
    g.dip();
    still.add(g.healed(g.bus.now), g, "nothing is sent");
  }
  still.print();

  // The same in the middle of a transfer.
  Result middle{"voltage dip in the middle of a picture", kDipLimitUs};
  for (int i = 0; i < 400; i++) {
    Rig g(4000 + i);
    g.begin();
    g.contrast(0x9A);
    g.frames(g.r.in(1, 90));
    g.watch();
    int in = g.r.in(1, 12);
    uint64_t at = 0;
    g.bus.tap = [&](const uint8_t*, size_t) { if (in && !--in) { g.bus.dip(); at = g.bus.now; } g.glass(); };
    while (in) g.frames(1);
    middle.add(g.healed(at), g, text("run %d", i));
  }
  middle.print();

  // While the screen is dark: it must stay dark, and be right when it is switched on again.
  Result dark{"voltage dip while switched off, then on", kDipLimitUs};
  for (int i = 0; i < 100; i++) {
    Rig g(5000 + i);
    g.begin();
    g.contrast(0x9A);
    g.frames(10);
    g.power(false);
    g.bus.wait(g.r.in(10, 20000));
    g.dip();
    g.bus.wait(g.r.in(10, 20000));
    bool stayed = g.stateRight();
    g.watch();
    uint64_t t = g.bus.now;
    g.power(true);
    int64_t healed = g.healed(t);
    dark.add(stayed ? healed : -1, g, stayed ? "wrong after switching on" : "lit up by itself");
  }
  dark.print();

  // It needs a moment to restart and doesn't answer meanwhile.
  Result silent{"voltage dip, no answer for 1..200 ms", kDipLimitUs};
  for (int i = 0; i < 200; i++) {
    Rig g(6000 + i);
    g.begin();
    g.contrast(0x9A);
    g.frames(g.r.in(1, 90));
    g.watch();
    uint64_t to = g.bus.now + g.r.in(1, 200) * 1000ull;
    g.bus.faults.push_back({g.bus.now, to, Bus::kNoAnswer});
    g.dip();
    while (g.bus.now < to) g.frames(1, 10);
    silent.add(g.healed(to), g, text("run %d", i));
  }
  silent.print();

  // Electrical noise: one register changes by itself. Only "off" is noticed. The others are right again when the
  // screen is next switched on (the original: when the keychain is), except the charge pump: that one may only be
  // set while the panel is off, so it is left to the next start. Writing them all the time makes the panel blink.
  Result noise{"\"on\" lost by noise", kDipLimitUs}, later{"other register changed by noise, off and on again", kDipLimitUs};
  constexpr int kRegisters = sizeof(Sh1106::Registers), kPump = offsetof(Sh1106::Registers, dcdc), kOn = offsetof(Sh1106::Registers, on);
  int pumpStuck = 0;
  for (int i = 0; i < kRegisters * 20; i++) {
    Rig g(7000 + i);
    g.begin();
    g.contrast(0x9A);
    g.frames(g.r.in(1, 90));
    g.watch();
    size_t which = i % kRegisters;
    static const uint8_t other[] = {0x11, 0x00, 0x1F, 0x05, 0x08, 0xF1, 0x02, 0x00, 0x30, 0x8A, 0xA0, 0xC0, 0xA5, 0xA7, 0xAE};
    ((uint8_t*)&g.bus.panel.r)[which] = other[which];
    g.look();
    int64_t healed = g.healed(g.bus.now);
    if (which == kOn) { noise.add(healed, g, "stays off"); continue; }
    g.power(false);
    g.frames(3);
    g.power(true);
    healed = g.healed(g.bus.now);
    if (which == kPump) pumpStuck += healed < 0;
    else later.add(healed, g, text("register %zu", which));
  }
  noise.print();
  later.print();
  printf("    (the charge pump's own register, changed by noise: dark until the next start in %d of 20 runs)\n", pumpStuck);
}

void missingAtStart() {
  // No memory for ESP-IDF's bus (first allocation) or device (second)
  Result memory{"no memory for the bus or the device at begin()", kDipLimitUs};
  for (int i = 0; i < 40; i++) {
    Rig g(8500 + i);
    g.bus.room = i & 1;
    g.bus.noMemory = 1 + i / 10;
    g.begin();
    g.contrast(0x9A);
    g.frames(5);
    for (int k = 0; g.bus.noMemory && k < 200; k++) g.frames(1);
    memory.add(g.healed(g.bus.now), g, "never tried again");
  }
  memory.print();

  for (Bus::How how : {Bus::kNoAnswer, Bus::kStuck}) {
    Result res{text("missing at begin(), then plugged in (%s)", howName(how)), kDipLimitUs};
    uint32_t begin = 0;
    for (int ms : {120, 300, 700, 1500, 5000, 30000})
      for (int i = 0; i < 10; i++) {
        Rig g(8000 + i + ms);
        uint64_t to = ms * 1000ull;
        g.bus.faults.push_back({0, to, how});
        g.begin();
        begin = std::max(begin, g.beginTook);
        g.contrast(0x9A);
        while (g.bus.now < to) g.frames(1);
        g.dip();
        res.add(g.healed(g.bus.now), g, text("after %d ms", ms));
      }
    res.print();
    printf("    begin() without a panel took %.1f ms at most\n", begin / 1000.0);
    if (!gReport && begin > 3 * Bus::kTimeoutUs) fail("begin() blocked for %.1f ms", begin / 1000.0);
  }
}

void forGood() {
  for (Bus::How how : {Bus::kNoAnswer, Bus::kCutOff, Bus::kStuck}) {
    Rig g(9000);
    g.begin();
    g.contrast(0x9A);
    g.frames(20);
    g.bus.faults.push_back({g.bus.now, ~0ull, how});
    g.longest = 0;
    g.blocked = 0;
    uint64_t t = g.bus.now;
    uint32_t tries = g.bus.writes + g.bus.probes, frames = 0;
    while (g.bus.now - t < 600ull * 1000000) { g.frames(1); if (++frames % 500 == 0) g.contrast(frames); }
    double share = 100.0 * g.blocked / (g.bus.now - t);
    printf("broken for good (%s): 10 minutes, %u frames, %.1f tries a second, longest call %.1f ms, %.1f %% of the time spent waiting\n",
           howName(how), frames, (g.bus.writes + g.bus.probes - tries) / 600.0, g.longest / 1000.0, share);
    if (!gReport && g.longest > kCallLimitUs) fail("broken for good: a call blocked for %.1f ms", g.longest / 1000.0);
    if (!gReport && share > 35) fail("broken for good: the main loop is held up %.0f %% of the time", share);
  }
}

// Nothing wrong at all: for an hour, not one register may be written to the lit panel, except what was asked for.
void healthy() {
  long lit = 0;
  Rig g(12000 + gReading);
  g.begin();
  bool asked = false;
  g.bus.tap = [&](const uint8_t* d, size_t n) {
    if (asked || !g.bus.panel.lit() || d[0] != 0x00) return;
    for (size_t k = 1; k < n; k++) if (d[k] > 0x1F && (d[k] < 0xB0 || d[k] > 0xB7)) lit++;
  };
  for (int i = 0; i < 110000; i++) {
    asked = true;
    if (g.r.chance(1)) g.contrast(g.r.next());
    if (g.r.chance(1)) g.power(!g.on);
    asked = false;
    g.drawing = g.r.chance(80);
    if (g.on || g.r.chance(20)) g.frame();
    g.bus.wait(33);
    if (!g.right() && g.on && g.drawing) fail("healthy panel: wrong picture");
  }
  printf("nothing wrong for %.0f minutes: %ld register commands to the lit panel, asked for its status %u times, %u repairs\n",
         g.bus.now / 60e6, lit, g.bus.reads, g.bus.recoveries);
  if (!gReport && lit) fail("%ld register commands to a healthy, lit panel: it blinks", lit);
}

// Everything at once, with the screen switched on and off and dimmed at random.
void chaos(uint64_t seed, int rounds) {
  Result res{"random mix of all of them", kDipLimitUs};
  long faults = 0, dips = 0;
  for (int i = 0; i < rounds; i++) {
    Rig g(seed * 100000 + i);
    if (g.r.chance(10)) g.bus.faults.push_back({0, g.r.in(1, 900000) * 1ull, (Bus::How)g.r.in(0, 2)});
    g.begin();
    g.contrast(0x9A);
    for (int k = 0; k < 150; k++) {
      if (g.r.chance(6)) {
        uint64_t from = g.bus.now + g.r.in(0, 30000);
        g.bus.faults.push_back({from, from + (g.r.chance(70) ? g.r.in(1, 60) : g.r.in(60, 1500)) * 1000ull, (Bus::How)g.r.in(0, 2)});
        faults++;
      }
      if (g.r.chance(3)) { g.dip(); dips++; }
      if (g.r.chance(5)) { g.bus.failAt = g.r.in(0, 20); g.bus.failHow = (Bus::How)g.r.in(0, 2); faults++; }
      if (g.r.chance(5)) g.contrast(g.r.next());
      if (g.r.chance(4)) g.power(!g.on);
      if (g.on || g.r.chance(20)) g.frame();
      g.bus.wait(g.r.of({5, 33, 33, 33, 40, 250}));
    }
    g.bus.failAt = -1;                                // from here on nothing goes wrong any more
    g.bus.faults.clear();
    if (!g.on) g.power(true);
    res.add(g.healed(g.bus.now), g, text("seed %llu, round %d", (unsigned long long)seed, i));
  }
  res.print();
  printf("    (%ld outages and lost writes, %ld dips)\n", faults, dips);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  gDriver = loadDriver(argv[1]);
  uint64_t seed = strtoull(argv[2], nullptr, 0);
  gReport = argc > 3;
  {
    Rig g(1);
    g.begin();
    gWanted = g.bus.panel.r;
  }
  healthy();
  singleFailures();
  lostSwitchOff();
  lostContrast();
  outages();
  dips();
  missingAtStart();
  forGood();
  chaos(seed, 400);
  if (!gReport)
    for (Bus::Reading how : {Bus::kRefuses, Bus::kZeros, Bus::kOnes}) {     // panels that can't be asked
      gReading = how;
      printf("--- a panel that %s\n", how == Bus::kRefuses ? "refuses to be read" : how == Bus::kZeros ? "always answers 00" : "always answers FF");
      healthy();
      singleFailures();
      lostSwitchOff();
      lostContrast();
      outages();
      forGood();
    }
  return finish("faults");
}
