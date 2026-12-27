// What the new firmware needs from its other files: clock, console, chip, boot guard, and the watchdog.
#include <Arduino.h>

#include <map>
#include <string>

#include "boot_guard.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "kernel.h"
#include "link_port.h"
#include "log.h"
#include "settings.h"
#include "supervisor.h"
#include "world.h"

UsbConsole Serial;
EspChip ESP;

uint32_t millis() { return sim::ms(); }
uint32_t micros() { return (uint32_t)sim::now; }
void delay(uint32_t ms) { vTaskDelay(ms); }
long random(long below) { return below > 0 ? rnd() % below : 0; }
long random(long from, long below) { return from + random(below - from); }

bool UsbConsole::begin(unsigned long) { return true; }
int UsbConsole::available() { return 0; }
int UsbConsole::read() { return -1; }
size_t UsbConsole::write(const uint8_t* data, size_t n) {
  static std::string line;
  for (size_t i = 0; i < n; i++) {
    if (data[i] == '\n') { simDebug("console: %s", line.c_str()); line.clear(); }
    else if (data[i] != '\r') line += (char)data[i];
  }
  return n;
}
uint32_t EspChip::getFreeHeap() { return 150000; }
void EspChip::restart() { logLine("X", "restart"); abort(); }

uint32_t linkMillis() { return millis(); }
uint32_t linkRandom() { return rnd(); }

// The hardware watchdog: 15 s without a sign of life restarts the chip.
namespace {
struct Watched { uint64_t fed = 0; uint64_t longest = 0; bool on = false; };
std::map<std::string, Watched> watched;
void feed(const char* why) {
  Watched& w = watched[sim::taskName()];
  if (!w.on) return;
  uint64_t gap = sim::now - w.fed;
  if (gap > 15'000'000) logLine("X", "watchdog: task %s was silent for %.1f s (%s)", sim::taskName(), gap / 1e6, why);
  w.longest = std::max(w.longest, gap);
  w.fed = sim::now;
}
}  // namespace
namespace Supervisor {
void begin() {}
void watchThisTask() { Watched& w = watched[sim::taskName()]; w.on = true; w.fed = sim::now; }
void feedThisTask() { feed("then fed"); }
void releaseThisTask() { feed("then released"); watched[sim::taskName()].on = false; }
}  // namespace Supervisor

namespace BootGuard {
void beforeRadio() { logLine("W", "before radio"); }
String json() { return "\"reset\":\"power on\",\"dips\":0,\"crashes\":0"; }
}  // namespace BootGuard

void glueBegin() { Settings::begin(); }
void glueReport() {
  for (auto& kv : watched) {
    Watched& w = kv.second;
    if (w.on && sim::now - w.fed > 15'000'000) logLine("X", "watchdog: task %s silent for %.1f s at the end", kv.first.c_str(), (sim::now - w.fed) / 1e6);
    logLine("E", "task %s: longest silence %.1f s", kv.first.c_str(), w.longest / 1e6);
  }
}
