// The I2C bus of the tests: a virtual clock that advances by what every transfer costs, a panel at the other
// end, and faults on demand.
#pragma once
#include <functional>
#include <vector>

#include "sh1106_model.h"
#include "test.h"

struct Bus : Host {
  enum How { kNoAnswer,                             // nobody acknowledges the address: fails at once
             kCutOff,                               // acknowledged for a while, then not: part of it arrived
             kStuck };                              // a line is held down: every call runs into its timeout
  struct Fault { uint64_t from, to; How how; };     // [from, to) in virtual microseconds
  enum Reading { kReads, kRefuses, kZeros, kOnes }; // what a panel does that is asked for its status byte

  static constexpr uint32_t kTimeoutUs = 50000;     // panel_bus.cpp's timeout, and ESP-IDF's own for freeing the bus

  uint64_t now = 0;
  uint32_t hz = 100000;
  bool freeOfCharge = false;                        // transfers take no time (the screens' lockstep test)
  Sh1106 panel;
  Random random{1};
  std::vector<Fault> faults;
  int failAt = -1;                                  // the n-th write from now fails once
  How failHow = kNoAnswer;
  uint64_t* failedAt = nullptr;                     // told the time of the first failure
  int noMemory = 0;                                 // so many allocations fail
  int room = 0;                                     // after so many that succeed
  uint32_t writes = 0, failed = 0, probes = 0, recoveries = 0, longest = 0, reads = 0;
  Reading reading = kReads;
  uint8_t address = 0;                              // last one used
  std::function<void(const uint8_t*, size_t)> tap;  // sees every write that arrived

  uint64_t us() override { return now; }
  void wait(uint32_t ms) override { now += ms * 1000ull; }
  long rnd(long from, long below) override { return from + random.next() % (uint32_t)(below - from); }
  void speed(uint32_t v) override { hz = v; }

  const Fault* fault() const {
    for (const Fault& f : faults) if (now >= f.from && now < f.to) return &f;
    return nullptr;
  }
  uint32_t cost(size_t n) const {                   // start, address byte, n bytes, stop; 25 us for the driver
    return freeOfCharge ? 0 : (uint32_t)(((n + 1) * 9 + 2) * 1000000ull / hz) + 25;
  }

  bool allocate() override {
    if (room > 0) { room--; return true; }
    if (!noMemory) return true;
    noMemory--;
    return false;
  }
  void stuck(int timeoutMs) {
    if (timeoutMs < 0) fail("an I2C call without a timeout");
    now += timeoutMs * 1000ull;
  }
  bool probe(uint8_t a, int timeoutMs) override {
    probes++;
    address = a;
    const Fault* f = fault();
    if (f && f->how == kStuck) { stuck(timeoutMs); return false; }
    now += cost(0);
    return !f;
  }
  bool write(uint8_t a, const uint8_t* d, size_t n, int timeoutMs) override {
    writes++;
    address = a;
    if (n > longest) longest = n;
    const Fault* f = fault();
    How how = f ? f->how : failHow;
    if (f || failAt == 0) {
      if (failAt >= 0) failAt--;
      failed++;
      if (failedAt && !*failedAt) *failedAt = now;
      if (how == kStuck) { stuck(timeoutMs); return false; }
      size_t arrived = how == kCutOff ? random.in(0, n) : 0;
      now += cost(arrived);
      if (arrived) { panel.write(d, arrived); if (tap) tap(d, arrived); }
      return false;
    }
    if (failAt > 0) failAt--;
    now += cost(n);
    panel.write(d, n);
    if (tap) tap(d, n);
    return true;
  }
  bool read(uint8_t a, uint8_t control, uint8_t* to, size_t n, int timeoutMs) override {
    reads++;
    address = a;
    const Fault* f = fault();
    How how = f ? f->how : failHow;
    bool broken = f || failAt == 0;
    if (failAt >= 0) failAt--;
    if (broken) {
      failed++;
      if (failedAt && !*failedAt) *failedAt = now;
      if (how == kStuck) stuck(timeoutMs); else now += cost(0);
      return false;
    }
    now += cost(1) + cost(n);
    if (reading == kRefuses) return false;
    for (size_t i = 0; i < n; i++) to[i] = reading == kZeros ? 0 : reading == kOnes || control ? 0xFF : panel.status();
    return true;
  }
  void recover() override {
    recoveries++;
    const Fault* f = fault();
    now += f && f->how == kStuck ? kTimeoutUs : freeOfCharge ? 0 : 100;
  }
  void dip() { panel.powerOn([this] { return (uint8_t)random.next(); }); }
};

inline const char* howName(Bus::How h) { return h == Bus::kNoAnswer ? "no answer" : h == Bus::kCutOff ? "cut off" : "stuck"; }

inline bool sameRegisters(const Sh1106& a, const Sh1106& b, bool report) {
  if (a.r == b.r) return true;
  if (report) {
    const uint8_t *p = (const uint8_t*)&a.r, *q = (const uint8_t*)&b.r;
    static const char* const names[] = {"contrast", "clock", "multiplex", "offset", "startLine", "precharge", "comPins", "vcom", "pump",
                                        "dcdc", "segments", "scan", "allOn", "inverse", "on"};
    static_assert(sizeof(names) / sizeof(names[0]) == sizeof(Sh1106::Registers), "one name per register");
    for (size_t i = 0; i < sizeof(a.r); i++) if (p[i] != q[i]) printf("    %s %02X / %02X\n", names[i], p[i], q[i]);
  }
  return false;
}
