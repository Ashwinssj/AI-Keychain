// The boot protection (main/boot_guard.cpp) through thousands of failing starts, with a pretend chip.
#include "../../main/boot_guard.cpp"

#include <map>
#include <random>
#include <string>
#include <vector>

// ---------------------------------------------------------------- the pretend chip
static uint32_t T = 0;                                 // ms since the chip started
static esp_reset_reason_t R = ESP_RST_POWERON;
static int rom = 1;                                    // the raw reset code
static std::map<std::string, std::string> nvs;
static int nvsWrites = 0, radio = 0;                   // radio: last power set, 0 = chip default (full)
static bool usb = false, record = false;
static uint32_t pressAt = 0, bootFrom = 0, bootTo = 0; // a finger on D6 / on BOOT
static std::string text, lastDark;                     // everything on the boot screen; title when switching off
static std::string taskName = "net";
struct Off { std::string reason; };
struct Restart {};

UsbConsole Serial;                                     // printed text goes nowhere
bool UsbConsole::begin(unsigned long) { return true; }
int UsbConsole::available() { return 0; }
int UsbConsole::read() { return -1; }
size_t UsbConsole::write(const uint8_t*, size_t n) { return n; }
uint32_t millis() { return T; }
void delay(uint32_t ms) { T += ms; }
void vTaskDelay(uint32_t ms) { T += ms; }
void pinMode(int, int) {}
int digitalRead(int pin) {
  if (pin == PIN_BTN_TALK) return !(pressAt && T >= pressAt && T < pressAt + 200);
  if (pin == PIN_BTN_POWER) return !(T >= bootFrom && T < bootTo);
  return 1;
}
esp_reset_reason_t esp_reset_reason() { return R; }
int esp_rom_get_reset_reason(int) { return rom; }
void esp_restart() { throw Restart(); }
uint32_t esp_get_free_heap_size() { return 1; }
uint32_t esp_get_minimum_free_heap_size() { return 1; }
bool usb_serial_jtag_is_driver_installed() { return true; }
bool usb_serial_jtag_is_connected() { return usb; }
uint32_t esp_rom_crc32_le(uint32_t c, const uint8_t* p, uint32_t n) { while (n--) c = c * 31 + *p++; return c; }
esp_err_t esp_core_dump_image_check() { return record ? 0 : 1; }
esp_err_t esp_core_dump_get_summary(esp_core_dump_summary_t* s) { snprintf(s->exc_task, 16, "%s", taskName.c_str()); s->exc_pc = 0x42001234; return 0; }
esp_err_t esp_core_dump_get_panic_reason(char*, size_t) { return 1; }
namespace App { void serialCommand(const String&) {} }
namespace UI { void bootStep(const char* t, int) { if (text.find(t) == std::string::npos) text += std::string(t) + "|"; } const char* screenName() { return "HOME"; } }
namespace Power {
void feed() {}
void wakeAfter(uint32_t) {}
void off(const char* reason, const char* title) { lastDark = title; BootGuard::switchedOff(); throw Off{reason}; }
}
namespace Settings {
String getText(const char* k, const char* d) { return nvs.count(k) ? String(nvs[k].c_str()) : String(d); }
void putText(const char* k, const String& v) { nvs[k] = v.c_str(); nvsWrites++; }
void forget(const char* k) { nvs.erase(k); }
uint8_t getByte(const char* k, uint8_t d) { return nvs.count(k) ? atoi(nvs[k].c_str()) : d; }
void putByte(const char* k, uint8_t v) { std::string s = std::to_string(v); if (nvs[k] != s) { nvs[k] = s; nvsWrites++; } }
}
namespace WifiSta { void setTxPower(int8_t p) { radio = p; } }

// ---------------------------------------------------------------- one start
struct Life { std::string end; uint32_t radioAt = 0, ran = 0; int radioPower = 0; std::string shown; };

// Starts for reason r. The main loop then runs for `lives` ms (0 = dies when the radio starts).
static Life start(esp_reset_reason_t r, uint32_t lives, bool orderlyOff = false) {
  R = r;
  rom = r == ESP_RST_POWERON ? 1 : r == ESP_RST_UNKNOWN ? 0x13 : r == ESP_RST_BROWNOUT ? 3 : r == ESP_RST_USB ? 0x15 : 0x0C;
  if (r == ESP_RST_POWERON) { memset(&gTrace, 0x5A, sizeof(gTrace)); memset(&gTest, 0xA5, sizeof(gTest)); }   // that memory is lost
  T = 300;
  radio = 0;
  text.clear();
  gKind = Kind::Neutral; gReason = ESP_RST_UNKNOWN; gDips = gCold = gCrashes = 0; gOpen = false; gStartedAt = 0; gLastCrash = "";
  gTesting = false; gTestBatteryS = 0;
  Life l;
  try {
    BootGuard::begin();
    BootGuard::holdBack();
    BootGuard::waitForBootRelease();
    BootGuard::beforeRadio();
    l.radioAt = T;
    l.radioPower = radio;
    uint32_t t0 = T;
    T += lives ? 6000 : 0;                             // joining Wi-Fi: the main loop does not run yet
    while (T - t0 < lives) { BootGuard::running(T); T += 500; }
    l.ran = T - t0;
    if (orderlyOff) Power::off("button", "Powering off");
    l.end = "died";
  } catch (Off& o) { l.end = o.reason; } catch (Restart&) { l.end = "restart"; }
  l.shown = text;
  return l;
}
static void fresh() { nvs.clear(); usb = record = false; pressAt = bootFrom = bootTo = 0; }

static int bad = 0, runs = 0;
#define CHECK(x) do { runs++; if (!(x)) { bad++; printf("FAIL line %d: %s   [dips %d cold %d crashes %d, screen %s, end %s]\n", __LINE__, #x, gDips, gCold, gCrashes, text.c_str(), l.end.c_str()); } } while (0)

int main() {
  Life l;
  // everyday life: nothing is counted, hardly anything written
  fresh();
  start(ESP_RST_POWERON, 100000, true);
  nvsWrites = 0;
  for (int i = 0; i < 200; i++) {
    l = start(i % 3 ? ESP_RST_SW : ESP_RST_USB, 1000 + i * 1000, i % 2);
    CHECK(l.end == (i % 2 ? "button" : "died") && l.radioPower == 0 && l.radioAt < 400 && text.empty());
  }
  CHECK(nvsWrites <= 400);

  // empty battery: the voltage collapses each time the radio starts
  fresh();
  l = start(ESP_RST_POWERON, 0); CHECK(l.end == "died" && l.radioPower == 0);
  l = start(ESP_RST_BROWNOUT, 0); CHECK(l.end == "died" && l.radioPower == 52);
  l = start(ESP_RST_BROWNOUT, 0); CHECK(l.end == "died" && l.radioPower == 34 && l.radioAt >= 2300);
  l = start(ESP_RST_BROWNOUT, 0); CHECK(l.end == "lowbat" && text == "Battery low|Please charge me|" && lastDark == "Battery low");
  // BOOT without charging: once more, then off again
  l = start(ESP_RST_SW, 0); CHECK(l.end == "died" && l.radioPower == 34);
  l = start(ESP_RST_BROWNOUT, 0); CHECK(l.end == "lowbat");
  // charged: gentle for a minute, then full range, and all forgotten
  l = start(ESP_RST_SW, 50000); CHECK(l.radioPower == 34 && radio == 34 && gDips == 2);
  l = start(ESP_RST_SW, 70000); CHECK(l.radioPower == 34 && radio == 80 && gDips == 0);
  l = start(ESP_RST_SW, 1000); CHECK(l.radioPower == 0);
  // a session that began with a dip stays gentle, as in the Arduino version, but clears the count
  l = start(ESP_RST_BROWNOUT, 70000); CHECK(radio == 52 && gDips == 0);
  // short but orderly sessions after charging count as good too
  start(ESP_RST_BROWNOUT, 0); start(ESP_RST_BROWNOUT, 0);
  l = start(ESP_RST_SW, 10000, true); CHECK(l.end == "button" && gDips == 2);
  l = start(ESP_RST_SW, 30000, true); CHECK(l.end == "button" && gDips == 0);
  // on a computer it starts anyway
  fresh(); usb = true;
  for (int i = 0; i < 10; i++) { l = start(ESP_RST_BROWNOUT, 0); CHECK(l.end == "died"); }
  // a button during "Battery low" means: go on
  fresh();
  start(ESP_RST_BROWNOUT, 0); start(ESP_RST_BROWNOUT, 0);
  pressAt = 3000; l = start(ESP_RST_BROWNOUT, 5000); CHECK(l.end == "died" && l.radioAt < 6000); pressAt = 0;

  // RESET pressed again and again, or a loose plug
  fresh(); start(ESP_RST_POWERON, 70000);
  for (int i = 0; i < 5; i++) { l = start(ESP_RST_POWERON, 5000); CHECK(l.end == "died" && text.empty()); }
  l = start(ESP_RST_POWERON, 5000); CHECK(l.end == "lowbat" && text == "Keeps losing power|Please charge me|" && lastDark == "Power problem");
  l = start(ESP_RST_SW, 5000); CHECK(l.end == "died" && l.radioPower == 0);         // nothing weakens the radio afterwards
  // ... and once it was told to go on, by a button or a computer, it doesn't ask again at the very next start
  for (int how = 0; how < 2; how++) {
    fresh(); start(ESP_RST_POWERON, 5000);
    for (int i = 0; i < 4; i++) start(ESP_RST_POWERON, 5000);
    (how ? usb = true : pressAt = 3000);
    l = start(ESP_RST_POWERON, 5000); CHECK(l.end == "died" && text == "Keeps losing power|Please charge me|");
    pressAt = 0; usb = false;
    for (int i = 0; i < 4; i++) { l = start(ESP_RST_POWERON, 5000); CHECK(l.end == "died" && text.empty()); }
  }
  // unplugged after an orderly switch-off: not a failed start
  fresh();
  for (int i = 0; i < 30; i++) { l = start(ESP_RST_POWERON, 5000, true); CHECK(l.end == "button" && gCold == 0); }
  // glitches this chip can only call "unknown"
  fresh(); start(ESP_RST_UNKNOWN, 0);
  for (int i = 0; i < 4; i++) start(ESP_RST_UNKNOWN, 0);
  l = start(ESP_RST_UNKNOWN, 0); CHECK(l.end == "lowbat");

  // a crash that comes back 10 s after the start: the pauses grow, then it stays off
  fresh(); start(ESP_RST_POWERON, 10000);
  const uint32_t pauseS[] = {0, 0, 15, 30, 60, 120};
  for (uint32_t s : pauseS) {
    l = start(ESP_RST_PANIC, 10000);
    CHECK(l.end == "died" && l.radioAt / 1000 == s);
    CHECK(s ? text == "Something broke|Trying again soon|" : text.empty());
  }
  l = start(ESP_RST_PANIC, 10000); CHECK(l.end == "crash" && l.radioAt == 0 && lastDark == "Something broke");
  l = start(ESP_RST_SW, 10000); CHECK(l.end == "died" && l.radioAt < 400);          // BOOT: tries again at once
  l = start(ESP_RST_PANIC, 10000); CHECK(l.end == "died" && l.radioAt / 1000 == 15);
  // the pause itself is not "running well" (59 s of running after it are not enough, 61 are)
  l = start(ESP_RST_PANIC, 59000); CHECK(gCrashes == 4);
  l = start(ESP_RST_PANIC, 61000); CHECK(gCrashes == 0);
  // now and then a crash: never a pause
  for (int i = 0; i < 20; i++) { l = start(ESP_RST_TASK_WDT, 61000); CHECK(l.end == "died" && text.empty()); }
  // BOOT held during the pause: off. Any other button: go on now
  fresh(); start(ESP_RST_PANIC, 0); start(ESP_RST_PANIC, 0);
  bootFrom = 5000; bootTo = 9000; l = start(ESP_RST_PANIC, 0); CHECK(l.end == "button"); bootFrom = bootTo = 0;
  pressAt = 4000; l = start(ESP_RST_PANIC, 0); CHECK(l.end == "died" && l.radioAt < 5000); pressAt = 0;

  // BOOT still down: the radio waits for it, but not for ever
  fresh();
  bootTo = 4000; l = start(ESP_RST_SW, 1000); CHECK(l.radioAt >= 4000 && l.radioAt < 4100 && text == "Let go of BOOT|");
  bootTo = 90000; l = start(ESP_RST_SW, 1000); CHECK(l.radioAt > 8000 && l.radioAt < 8500); bootTo = 0;

  // crash reports
  fresh(); start(ESP_RST_SW, 20000); record = true;
  l = start(ESP_RST_PANIC, 1000);
  CHECK(gLastCrash.indexOf("crash in net pc 42001234") == 0 && gLastCrash.indexOf("| HOME, up 19 s | fw test") > 0);
  printf("a crash report: %s\n", gLastCrash.c_str());
  taskName = "n\xff\"\\\xc3t"; l = start(ESP_RST_PANIC, 1000);
  String j = BootGuard::json(); bool clean = true;
  for (size_t i = 0; i < j.length(); i++) clean &= j[i] >= 0x20 && j[i] < 0x7F;
  CHECK(clean && j.indexOf("\\") < 0);
  taskName = "net";
  R = ESP_RST_TASK_WDT; rom = 7; T = 0; gKind = Kind::Neutral; BootGuard::begin();  // reset by the watchdog alone: that record is an old one
  CHECK(gLastCrash.indexOf("task watchdog |") == 0 || gLastCrash.indexOf("task watchdog in") < 0);

  // whatever goes wrong, in whatever order: it never keeps restarting for long, and never stops for good while healthy
  std::mt19937 rnd(5);
  int longest = 0;
  for (int world = 0; world < 20000; world++) {
    fresh();
    const esp_reset_reason_t all[] = {ESP_RST_POWERON, ESP_RST_BROWNOUT, ESP_RST_PANIC, ESP_RST_TASK_WDT, ESP_RST_INT_WDT, ESP_RST_UNKNOWN, ESP_RST_WDT};
    int kinds = 1 + rnd() % 7, offset = rnd() % 7;
    start(ESP_RST_POWERON, rnd() % 55000);
    int n = 0;
    do { l = start(all[(offset + rnd() % kinds) % 7], rnd() % 55000); n++; } while (l.end == "died" && n < 100);
    CHECK(n < 100);
    if (n > longest) longest = n;
    for (int i = 0; i < 3; i++) { l = start(ESP_RST_SW, 70000); CHECK(l.end == "died" && !gDips && !gCold && !gCrashes); }   // healthy again
  }
  printf("boot guard: %d checks, %d failed; at most %d failing starts in a row before it switches off\n", runs, bad, longest);
  return bad ? 1 : 0;
}
