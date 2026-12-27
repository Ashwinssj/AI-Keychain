#include "boot_guard.h"

#include "app.h"
#include "buttons.h"
#include "config.h"
#include "power.h"
#include "power_native.h"
#include "settings.h"
#include "ui.h"
#include "wifi_sta.h"

#include "driver/usb_serial_jtag.h"
#include "esp_attr.h"
#include "esp_core_dump.h"
#include "esp_rom_crc.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/reset_reasons.h"

namespace {

constexpr uint32_t kGoodAfterMs = 60000;
constexpr int kDipsToOff = 3;          // voltage dips in a row
constexpr int kColdToOff = 5;          // ... or full power losses in a row (also what unplugging looks like)
constexpr int kCrashesToPause = 3, kCrashesToOff = 7;

enum class Kind { Neutral, Dip, Cold, Crash };

Kind gKind = Kind::Neutral;
esp_reset_reason_t gReason = ESP_RST_UNKNOWN;
int gDips = 0, gCold = 0, gCrashes = 0;   // failed starts in a row, of each sort
bool gOpen = false;                       // this start has not proved itself yet
uint32_t gStartedAt = 0;                  // when holdBack() let it go on: its pauses don't count as running well
String gLastCrash;

// Survives restarts and crashes (not a power loss): what the keychain was doing when it died.
struct Trace {
  uint32_t upSeconds;
  char screen[12];
  uint32_t check;
};
RTC_NOINIT_ATTR Trace gTrace;

// TEST DIPS / TEST CRASHES: lets the next start believe it was caused by a dip or a crash.
constexpr uint32_t kTestMagic = 0x7E57B008;
struct Pretend {
  uint32_t magic;
  esp_reset_reason_t reason;
  uint32_t batteryS;                       // > 0: act as on the battery, and switch on again after this many seconds
};
RTC_NOINIT_ATTR Pretend gTest;
bool gTesting = false;                     // this start is such a test
uint32_t gTestBatteryS = 0;

uint32_t traceCheck(const Trace& t) { return esp_rom_crc32_le(0x41494B43, (const uint8_t*)&t, offsetof(Trace, check)); }

Kind kindOf(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_BROWNOUT:
    case ESP_RST_PWR_GLITCH: return Kind::Dip;
    case ESP_RST_POWERON:
    case ESP_RST_UNKNOWN: return Kind::Cold;       // unknown: a clock or power glitch, on this chip
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
    case ESP_RST_CPU_LOCKUP: return Kind::Crash;
    default: return Kind::Neutral;                 // restart on purpose, USB, flashing tool
  }
}

const char* reasonName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_EXT: return "reset pin";
    case ESP_RST_SW: return "restart";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "hardware watchdog";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    case ESP_RST_BROWNOUT: return "voltage dip";
    case ESP_RST_USB: return "usb";
    case ESP_RST_JTAG: return "jtag";
    case ESP_RST_EFUSE: return "efuse";
    case ESP_RST_PWR_GLITCH: return "power glitch";
    case ESP_RST_CPU_LOCKUP: return "cpu lockup";
    default: return "unknown";
  }
}

void save() {
  Settings::putByte("bg_open", gOpen);
  Settings::putByte("bg_dip", min(gDips, 200));
  Settings::putByte("bg_cold", min(gCold, 200));
  Settings::putByte("bg_crash", min(gCrashes, 200));
}

// One line about the crash that caused this restart: where, why, what was on the screen.
String describeCrash() {
  String s = reasonName(gReason);
  // Only the panic handler writes a record, and it always ends in this kind of reset. After any other the record is old.
  bool fresh = !gTesting && esp_rom_get_reset_reason(0) == RESET_REASON_CPU0_SW;
  if (fresh && (gReason == ESP_RST_PANIC || gReason == ESP_RST_TASK_WDT || gReason == ESP_RST_INT_WDT)) {
    auto* sum = (esp_core_dump_summary_t*)calloc(1, sizeof(esp_core_dump_summary_t));
    if (sum && esp_core_dump_image_check() == ESP_OK && esp_core_dump_get_summary(sum) == ESP_OK) {
      char b[100];
      snprintf(b, sizeof(b), " in %s pc %08lx ra %08lx cause %lu addr %08lx", sum->exc_task, (unsigned long)sum->exc_pc,
               (unsigned long)sum->ex_info.ra, (unsigned long)sum->ex_info.mcause, (unsigned long)sum->ex_info.mtval);
      s += b;
      char why[80] = "";
      if (esp_core_dump_get_panic_reason(why, sizeof(why)) == ESP_OK && why[0]) s += String(": ") + why;
    }
    free(sum);
  }
  if (gTrace.check == traceCheck(gTrace)) {
    char b[48];
    snprintf(b, sizeof(b), " | %.11s, up %lu s", gTrace.screen, (unsigned long)gTrace.upSeconds);
    s += b;
  }
  s += " | fw " FW_VERSION;
  return s;
}

bool onComputer() {                                // a USB host is talking to us: that is not an empty battery
  if (gTestBatteryS) return false;
  return usb_serial_jtag_is_driver_installed() && usb_serial_jtag_is_connected();
}

// Keeps the screen and the buttons alive for a while. BOOT held = off, any other button = go on now (true).
bool pause(uint32_t ms, const char* line1, const char* line2) {
  bool dumped = !gTesting;
  for (uint32_t t0 = millis(), held = 0; millis() - t0 < ms; delay(50)) {
    Power::feed();
    UI::bootStep(((millis() - t0) / 1500) & 1 ? line2 : line1, 0);       // eyes shut, empty bar
    if (!dumped && millis() - t0 > 500) { dumped = true; App::serialCommand("SHOT"); }    // for the bench
    if (digitalRead(PIN_BTN_TALK) == LOW || digitalRead(PIN_BTN_SAVE) == LOW || digitalRead(PIN_BTN_NEXT) == LOW) return true;
    if (digitalRead(PIN_BTN_POWER) != LOW) held = 0;
    else if (!held) held = millis();
    else if (millis() - held > POWER_OFF_HOLD_MS) Power::off("button", "Powering off");
  }
  return false;
}

}  // namespace

namespace BootGuard {

void begin() {
  gReason = esp_reset_reason();
  if (gReason == ESP_RST_SW && gTest.magic == kTestMagic) {
    gTesting = true;
    gReason = gTest.reason;
    gTestBatteryS = gTest.batteryS;
  }
  gTest = {};
  gKind = kindOf(gReason);
  bool wasOpen = Settings::getByte("bg_open", 0);  // the start before this one never proved itself
  gDips = Settings::getByte("bg_dip", 0);
  gCold = Settings::getByte("bg_cold", 0);
  gCrashes = Settings::getByte("bg_crash", 0);
  gLastCrash = Settings::getText("bg_last", "");
  switch (gKind) {
    case Kind::Dip: gDips++; break;
    case Kind::Cold: gCold = wasOpen ? gCold + 1 : 0; break;
    case Kind::Crash: gCrashes++; break;
    case Kind::Neutral: break;
  }
  gOpen = true;
  save();                                          // first, in case reading the crash record goes wrong as well
  if (gKind == Kind::Crash) {
    gLastCrash = describeCrash();
    Settings::putText("bg_last", gLastCrash);
  }
  gTrace = {};
  Serial.printf("[boot] reset: %s%s\n", reasonName(gReason), wasOpen ? " (the start before did not last a minute)" : "");
  if (gDips || gCold || gCrashes) Serial.printf("[boot] in a row: %d voltage dips, %d power losses, %d crashes\n", gDips, gCold, gCrashes);
  if (gKind == Kind::Crash) Serial.printf("[boot] last crash: %s\n", gLastCrash.c_str());
}

void holdBack() {
  const int buttons[] = {PIN_BTN_TALK, PIN_BTN_SAVE, PIN_BTN_NEXT, PIN_BTN_POWER};
  for (int pin : buttons) pinMode(pin, INPUT_PULLUP);
  if ((gKind == Kind::Dip && gDips >= kDipsToOff) || (gKind == Kind::Cold && gCold + gDips >= kColdToOff)) {
    bool dips = gKind == Kind::Dip;                // power losses can also be a loose plug, or RESET pressed again and again
    Serial.printf("[boot] the voltage keeps %s\n", dips ? "collapsing: battery empty?" : "going away");
    bool pressed = pause(6000, dips ? "Battery low" : "Keeps losing power", "Please charge me");
    bool goOn = pressed || onComputer();
    if (!goOn && dips) gDips = kDipsToOff - 1;     // after switching on again: one more dip is enough
    gCold = 0;
    save();
    if (!goOn) {
      Power::wakeAfter(gTestBatteryS);
      Power::off("lowbat", dips ? "Battery low" : "Power problem");
    }
    Serial.printf("[boot] %s: starting anyway\n", pressed ? "button pressed" : "connected to a computer");
  } else if (gKind == Kind::Crash && gCrashes >= kCrashesToOff) {
    gCrashes = kCrashesToPause - 1;
    save();
    Power::off("crash", "Something broke");
  } else if (gKind == Kind::Crash && gCrashes >= kCrashesToPause) {
    uint32_t s = 15u << (gCrashes - kCrashesToPause);                    // 15, 30, 60, 120 s
    Serial.printf("[boot] crashed %d times in a row: waiting %lu s before the next try\n", gCrashes, (unsigned long)s);
    pause(s * 1000, "Something broke", "Trying again soon");
  }
  gStartedAt = millis();
}

bool waitForBootRelease() {
  // The radio is what makes a weak battery collapse, and a collapse while BOOT is down restarts the chip in its
  // flashing mode: a frozen screen that only the RESET button or an empty battery ends. So BOOT has to be up first.
  for (uint32_t t0 = millis(); digitalRead(PIN_BTN_POWER) == LOW && millis() - t0 < 8000; delay(50)) {
    Power::feed();
    UI::bootStep("Let go of BOOT", 8);
  }
  return digitalRead(PIN_BTN_POWER) == LOW;
}

void beforeRadio() {
  if (gDips <= 0) return;
  // Transmitting at full power draws ~350 mA in short bursts: too much for a tired or cold battery.
  int8_t quarterDbm = gDips == 1 ? 52 : 34;                              // 13 dBm, 8.5 dBm (normal: 20 dBm)
  WifiSta::setTxPower(quarterDbm);
  Serial.printf("[boot] after a voltage dip: radio at %d.%d dBm\n", quarterDbm / 4, (quarterDbm % 4) * 10 / 4);
  if (gDips > 1) vTaskDelay(pdMS_TO_TICKS(2000));                        // let the battery recover
}

void running(uint32_t now) {
  static uint32_t last = 0;
  if (now - last >= 1000) {
    last = now;
    Trace t = {};
    t.upSeconds = now / 1000;
    strlcpy(t.screen, UI::screenName(), sizeof(t.screen));
    t.check = traceCheck(t);
    gTrace = t;
  }
  if (gOpen && now - gStartedAt >= kGoodAfterMs) {
    if (gDips || gCold || gCrashes) Serial.println("[boot] running well again");
    if (gDips && gKind != Kind::Dip) WifiSta::setTxPower(80);            // charged meanwhile: full range (20 dBm) again
    gOpen = false;
    gDips = gCold = gCrashes = 0;
    save();
  }
}

void switchedOff() {
  // Started properly and ended in order: the voltage is fine again.
  if (gKind != Kind::Dip && gStartedAt && millis() - gStartedAt >= 20000) gDips = gCold = 0;
  gOpen = false;
  save();
}

String json() {
  String s = String("\"reset\":\"") + reasonName(gReason) + "\",\"dips\":" + String(gDips) + ",\"crashes\":" + String(gCrashes);
  if (gLastCrash.length()) {
    s += ",\"last_crash\":\"";
    for (size_t i = 0; i < gLastCrash.length(); i++) {
      char c = gLastCrash[i];
      if (c != '"' && c != '\\' && c >= 0x20 && c < 0x7F) s += c;       // damaged memory can end up in here
    }
    s += "\"";
  }
  return s;
}

void print() {
  Serial.printf("[bootinfo] started by: %s | up %lu s | this start %s\n", reasonName(gReason),
                (unsigned long)(millis() / 1000), gOpen ? "not proven yet" : "good");
  Serial.printf("[bootinfo] in a row: %d voltage dips, %d power losses, %d crashes\n", gDips, gCold, gCrashes);
  Serial.printf("[bootinfo] last crash: %s\n", gLastCrash.length() ? gLastCrash.c_str() : "none");
  Serial.printf("[bootinfo] heap free %u, lowest %u\n", (unsigned)esp_get_free_heap_size(), (unsigned)esp_get_minimum_free_heap_size());
}

void test(const String& what) {
  if (what == "PANIC") {
    Serial.println("[test] crashing now");
    delay(100);
    *(volatile int*)0 = 1;
  } else if (what == "HANG") {
    Serial.println("[test] hanging: the watchdog must restart me within 15 s");
    for (;;) {}
  } else if (what.startsWith("DIPS ") || what.startsWith("CRASHES ")) {
    // Pretend the last n starts ended that way, then start again as if this one had too.
    bool dips = what.startsWith("DIPS ");
    String args = what.substring(dips ? 5 : 8);
    int n = args.toInt(), space = args.indexOf(' ');
    if (n <= 0) {
      gDips = gCold = gCrashes = 0;
      save();
      gLastCrash = "";
      Settings::forget("bg_last");
      Serial.println("[test] counters and last crash cleared");
      return;
    }
    uint32_t battery = dips && space > 0 ? args.substring(space + 1).toInt() : 0;
    gTest = {kTestMagic, dips ? ESP_RST_BROWNOUT : ESP_RST_PANIC, battery};
    (dips ? gDips : gCrashes) = max(0, n - 1);
    save();
    Serial.printf("[test] restarting as if %d %s had happened in a row\n", n, dips ? "voltage dips" : "crashes");
    delay(100);
    esp_restart();
  } else {
    Serial.println("[test] PANIC | HANG | DIPS <n> [seconds, as on the battery] | CRASHES <n>");
  }
}

}  // namespace BootGuard
