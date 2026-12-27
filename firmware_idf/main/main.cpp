// AI Keychain on native ESP-IDF: start-up order and main loop.
//
// app.cpp (behaviour) and ui.cpp (screens) are the same files the Arduino version compiles, from
// arduino/ai_keychain_note_taker. Everything below them is native: display bus, microphone, Wi-Fi, phone link,
// power, settings, console, watchdog and boot protection.
#include <Adafruit_SH110X.h>
#include "app.h"
#include "audio.h"
#include "boot_guard.h"
#include "config.h"
#include "net.h"
#include "perf.h"
#include "power.h"
#include "power_native.h"
#include "settings.h"
#include "ui.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

Perf gPerf;

namespace {

String gLine;

// How much of its stack every task has never used: the room left before an overflow.
void printTasks() {
  UBaseType_t n = uxTaskGetNumberOfTasks() + 2;
  auto* t = (TaskStatus_t*)calloc(n, sizeof(TaskStatus_t));
  if (!t) return;
  n = uxTaskGetSystemState(t, n, nullptr);
  for (UBaseType_t i = 0; i < n; i++)
    Serial.printf("[tasks] %-16s prio %2u  stack left %5u\n", t[i].pcTaskName, (unsigned)t[i].uxCurrentPriority,
                  (unsigned)t[i].usStackHighWaterMark);
  free(t);
}

// Commands only this build has; everything else goes to the shared console in app.cpp.
void command(const String& raw) {
  String line = raw;
  line.trim();
  String up = line;
  up.toUpperCase();
  if (up == "BOOTINFO") {
    BootGuard::print();
    Serial.printf("[bootinfo] display: says %02X off / %02X on, %u failed transfers, set up again %u times\n", gPanel.saysOff & 0xFFF,
                  gPanel.saysOn & 0xFFF, (unsigned)gPanel.errors, (unsigned)gPanel.setUps);
    return;
  }
  if (up == "TASKS") { printTasks(); return; }
  if (up.startsWith("TEST OFF ")) {              // the next switch-off, whatever causes it, ends by itself after n seconds
    Power::wakeAfter(up.substring(9).toInt());
    return;
  }
  if (up == "TEST" || up.startsWith("TEST ")) { BootGuard::test(up.substring(5)); return; }
  if (up.startsWith("POWEROFF ")) {              // switch off, and "hold BOOT" by itself after n seconds
    Power::wakeAfter(up.substring(9).toInt());
    App::serialCommand("POWEROFF");
    return;
  }
  App::serialCommand(line);
  if (up == "HELP")
    Serial.println("  POWEROFF <seconds>     switch off, back on by itself (test)\n"
                   "  BOOTINFO               why it started, failed starts, last crash\n"
                   "  TASKS                  stack room of every task\n"
                   "  TEST PANIC|HANG|DIPS <n> [s]|CRASHES <n>|OFF <s>");
}

void readConsole() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (gLine.length()) command(gLine);
      gLine = "";
    } else if (gLine.length() < 300) {
      gLine += c;
    }
  }
}

// BOOT also works while it is still starting (without Wi-Fi that takes 15 s): held for 2 s = switch off.
bool gBootHeld = true;                             // not let go since switching on: that is not a new press
void watchBoot() {
  static uint32_t held = 0;                        // since the first look that saw it down
  bool down = digitalRead(PIN_BTN_POWER) == LOW;
  if (!down) gBootHeld = false;
  if (!down || gBootHeld) held = 0;
  else if (!held) held = millis();
  else if (millis() - held >= POWER_OFF_HOLD_MS) Power::off("button", "Powering off");
}

void start() {
  Serial.begin(115200);
  delay(300);
  Serial.printf("\n[AI Keychain] firmware %s\n", FW_VERSION);

  Power::watchdogBegin();        // a hang anywhere from here on restarts the keychain within 15 s
  Settings::begin();
  BootGuard::begin();            // before the first thing that needs real power
  UI::begin();
  BootGuard::holdBack();         // keeps failing to start: explain on the screen instead of looping
  UI::bootStep("Starting", 8);
  gBootHeld = BootGuard::waitForBootRelease();

  Net::begin();
  UI::bootStep("Microphone", 25);
  Audio::begin();

  // Wait (bounded) for Wi-Fi and the phone server, animating the boot screen.
  uint32_t t0 = millis();
  while (!Net::wifiUp() && millis() - t0 < 15000) {
    Power::feed();
    watchBoot();
    UI::bootStep("Joining Wi-Fi", 30 + (millis() - t0) * 40 / 15000);
    delay(60);
  }
  t0 = millis();
  while (Net::wifiUp() && !Net::linkUp() && millis() - t0 < 4000) {
    watchBoot();
    UI::bootStep("Finding phone", 72 + (millis() - t0) * 26 / 4000);
    delay(60);
  }
  UI::bootStep(Net::linkUp() ? "Connected!" : (Net::wifiUp() ? "Phone offline" : "No Wi-Fi"), 100);
  for (uint32_t t = millis(); millis() - t < 350; delay(20)) watchBoot();

  Serial.printf("[boot] wifi %s ip %s server %s link %s\n", Net::wifiUp() ? "up" : "down", Net::ip().c_str(),
                Net::serverHost().c_str(), Net::linkUp() ? "up" : "down");
  Serial.println("[boot] type HELP for console commands");

  while (digitalRead(PIN_BTN_POWER) == LOW && !gBootHeld) { watchBoot(); delay(20); }    // a hold in progress: finish counting it
  UI::startEyes();
  App::begin(gBootHeld);
}

void loop() {
  Power::feed();
  uint32_t now = millis();
  uint32_t loopStart = micros();
  readConsole();
  App::loop(now);
  UI::frame(millis());   // not 'now': what App::loop() has just stamped would lie in the future, its age would wrap
  BootGuard::running(now);
  uint32_t us = micros() - loopStart;
  gPerf.loops++;
  gPerf.loopUsSum += us;
  if (us > gPerf.loopUsMax) gPerf.loopUsMax = us;
  if (us / 1000.0f > Net::status().loopMaxMs) Net::status().loopMaxMs = us / 1000.0f;
  delay(1);
}

}  // namespace

extern "C" void app_main() {
  start();
  for (;;) loop();
}
