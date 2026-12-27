// The pretend chip and everything around the code under test: sleep, watchdog, resets, buttons, flash settings, and
// simple stand-ins for the display, the microphone and the network.
#include "chip.h"

#include <Arduino.h>
#include <stdarg.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>

#include "Adafruit_SH110X.h"
#include "app.h"
#include "audio.h"
#include "claude.h"
#include "config.h"
#include "net.h"
#include "settings.h"
#include "ui.h"
#include "wallclock.h"
#include "wifi_sta.h"

#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_core_dump.h"
#include "esp_rom_crc.h"
#include "esp_rom_sys.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "freertos/task.h"
#include "hal/usb_serial_jtag_ll.h"

World* W;
extern "C" void app_main();
extern char __start_rtcnoinit[], __stop_rtcnoinit[];                // RTC_NOINIT_ATTR variables

void note(const char* format, ...) {
  char b[300];
  va_list a;
  va_start(a, format);
  int n = vsnprintf(b, sizeof(b), format, a);
  va_end(a);
  if (W->nLog + n + 40 < sizeof(W->log)) W->nLog += sprintf(W->log + W->nLog, "%9.3f  %s\n", W->T / 1000.0, b);
}
static void trouble(const char* what) { W->trouble++; note("!! %s", what); }

static void setState(int s) {
  static const char* const names[] = {"STARTING", "RUNNING", "OFF", "OFF, until BOOT is let go", "FLASHING MODE, only RESET helps"};
  if (s == W->state) return;
  W->state = s;
  if (W->nHistory < 3000) W->history[W->nHistory++] = {W->T, s};
  note("== %s", names[s]);
}

// ================================================================ time, resets
enum { RESTARTED = 0, TIME_IS_UP = 1 };                             // exit codes of a process
[[noreturn]] static void die(int code) {
  memcpy(W->rtc, __start_rtcnoinit, __stop_rtcnoinit - __start_rtcnoinit);
  _exit(code);
}
static bool down(int b, uint64_t t, uint64_t* since = nullptr) {
  for (int i = 0; i < W->presses[b]; i++) {
    if (t < W->press[b][i].a || t >= W->press[b][i].b) continue;
    while (since && i > 0 && W->press[b][i].a - W->press[b][i - 1].b <= 100) i--;      // let go too briefly to notice
    if (since) *since = W->press[b][i].a;
    return true;
  }
  return false;
}
[[noreturn]] static void reset(const char* what, int reason, int rom, bool powerLost = false) {
  note("** %s", what);
  if (powerLost && down(BOOT, W->T)) {
    // The chip reads BOOT when its power comes. Down: it doesn't start any firmware, it waits for a computer to send it a
    // new one. (After a crash and after a voltage dip that ESP-IDF has caught, it restarts without reading it again.)
    // Here the owner presses RESET 5 s after letting go of BOOT.
    W->flashing++;
    setState(FLASHING);
    while (down(BOOT, W->T)) W->T += 10;
    W->T += 5000;
    while (W->iKill < W->kills && W->kill[W->iKill].at <= W->T) W->iKill++;
    note("** RESET");
    reason = ESP_RST_POWERON, rom = 1, powerLost = true;
  }
  W->reason = reason;
  W->rom = rom;
  memcpy(W->rtc, __start_rtcnoinit, __stop_rtcnoinit - __start_rtcnoinit);
  if (powerLost) { memset(W->rtc, 0x5A, sizeof(W->rtc)); W->usbPullUp = true; }
  _exit(RESTARTED);
}

static uint64_t gRadioAt = 0, gFedAt = 0;
static bool gWatched = false;
static uint32_t gWatchdogMs = 15000;

static void happenings() {
  if (W->iKill < W->kills && W->kill[W->iKill].at <= W->T) {
    auto& k = W->kill[W->iKill++];
    reset(k.powerLost ? "POWER LOST and back" : k.reason == ESP_RST_BROWNOUT ? "VOLTAGE DIP" : "CRASH", k.reason, k.rom, k.powerLost);
  }
  if (W->T >= W->healthyFrom) return;
  if (gRadioAt && W->weakStarts > 0 && W->T - gRadioAt >= W->weakAfter) { W->weakStarts--; reset("VOLTAGE DIP (radio on)", ESP_RST_BROWNOUT, 3); }
  if (W->crashStarts > 0 && W->T - W->boot >= W->crashAfter && W->state == RUNNING) { W->crashStarts--; reset("CRASH", ESP_RST_PANIC, 0x0C); }
}
static void advance(uint32_t ms) {
  W->T += ms;
  happenings();
  if (gWatched && W->T - gFedAt > gWatchdogMs) { W->watchdogs++; reset("WATCHDOG", ESP_RST_TASK_WDT, 0x0C); }
  if (W->T >= W->end) die(TIME_IS_UP);
}
uint32_t millis() { return (uint32_t)(W->T - W->boot) + W->uptime; }
uint32_t micros() { return millis() * 1000; }
// The main loop ends with delay(1). A pass of it takes 1 to 25 ms on the keychain, with drawing and sending.
void delay(uint32_t ms) { advance(ms != 1 ? ms : W->T > W->quietFrom ? 25 : 1 + rand() % 25); }
void vTaskDelay(uint32_t ms) { advance(ms); }
long random(long n) { return n ? rand() % n : 0; }
long random(long a, long b) { return a + random(b - a); }

void runWorld() {
  for (int lives = 0; W->T < W->end && lives < 300; lives++) {
    W->starts++;
    fflush(stdout);
    pid_t p = fork();
    if (!p) {
      W->boot = W->T;
      memcpy(__start_rtcnoinit, W->rtc, __stop_rtcnoinit - __start_rtcnoinit);
      note("---- start (reason %d)", W->reason);
      W->music = W->playing = W->linkUp = false;
      setState(STARTING);
      app_main();
      _exit(9);
    }
    int s = 0;
    waitpid(p, &s, 0);
    if (!WIFEXITED(s)) { note("!! crashed with signal %d", WTERMSIG(s)); W->trouble++; return; }
    if (WEXITSTATUS(s) == TIME_IS_UP) return;
  }
}

// ================================================================ chip
UsbConsole Serial;
static std::string gIn, gOut;
static size_t gInPos = 0;
bool UsbConsole::begin(unsigned long) { return true; }
int UsbConsole::available() {
  if (gInPos >= gIn.size()) {
    gIn.clear();
    gInPos = 0;
    if (W->iTyped < W->typeds && W->typed[W->iTyped].at <= W->T) {
      note("console> %s", W->typed[W->iTyped].text);
      gIn = std::string(W->typed[W->iTyped++].text) + "\n";
    }
  }
  return gIn.size() - gInPos;
}
int UsbConsole::read() { return gInPos < gIn.size() ? gIn[gInPos++] : -1; }
size_t UsbConsole::write(const uint8_t* p, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (p[i] != '\n') { gOut += (char)p[i]; continue; }
    if (W->verbose && gOut.size()) note("   %s", gOut.c_str());
    gOut.clear();
  }
  return n;
}

static int gWakeLevel = 0;
void pinMode(int pin, int) { if (pin == PIN_BTN_POWER && !W->sketch) gWakeLevel = 0; }      // cleared by ours, kept by the Arduino core's
int digitalRead(int pin) {
  int b = pin == PIN_BTN_POWER ? BOOT : pin == PIN_BTN_TALK ? TALK : pin == PIN_BTN_SAVE ? SAVE : pin == PIN_BTN_NEXT ? NEXT : -1;
  return b < 0 || !down(b, W->T);
}
void digitalWrite(int, int) {}

EspChip ESP;
uint32_t EspChip::getFreeHeap() { return 1; }
void EspChip::restart() { esp_restart(); }
esp_reset_reason_t esp_reset_reason() { return (esp_reset_reason_t)W->reason; }
int esp_rom_get_reset_reason(int) { return W->rom; }
void esp_restart() { reset("restart", ESP_RST_SW, 0x0C); }
uint32_t esp_get_free_heap_size() { return 1; }
uint32_t esp_get_minimum_free_heap_size() { return 1; }
bool usb_serial_jtag_is_driver_installed() { return true; }
bool usb_serial_jtag_is_connected() { return W->computer && W->usbPullUp; }
void usb_serial_jtag_ll_phy_enable_pull_override(const usb_serial_jtag_pull_override_vals_t* v) { W->usbPullUp = v->dp_pu; }
void usb_serial_jtag_ll_phy_disable_pull_override() {}
uint32_t esp_rom_crc32_le(uint32_t c, const uint8_t* p, uint32_t n) { while (n--) c = c * 31 + *p++; return c; }
esp_err_t esp_core_dump_image_check() { return ESP_FAIL; }
esp_err_t esp_core_dump_get_summary(esp_core_dump_summary_t*) { return ESP_FAIL; }
esp_err_t esp_core_dump_get_panic_reason(char*, size_t) { return ESP_FAIL; }
unsigned uxTaskGetNumberOfTasks() { return 1; }
unsigned uxTaskGetSystemState(TaskStatus_t*, unsigned, void*) { return 0; }
PanelHealth gPanel;

esp_err_t esp_task_wdt_reconfigure(const esp_task_wdt_config_t* c) { gWatchdogMs = c->timeout_ms; return ESP_OK; }
esp_err_t esp_task_wdt_init(const esp_task_wdt_config_t*) { return ESP_OK; }
esp_err_t esp_task_wdt_status(TaskHandle_t) { return gWatched ? ESP_OK : ESP_FAIL; }
esp_err_t esp_task_wdt_add(TaskHandle_t) { gWatched = true; gFedAt = W->T; return ESP_OK; }
esp_err_t esp_task_wdt_reset() { gFedAt = W->T; return ESP_OK; }
esp_err_t esp_task_wdt_delete(TaskHandle_t) { gWatched = false; return ESP_OK; }

// ================================================================ light sleep
static bool gPanelOn = true, gPinWake = false, gGpioWake = false, gTimerWake = false, gByTimer = false;
static uint64_t gTimerMs = 0;
esp_err_t gpio_sleep_set_direction(gpio_num_t, int) { return ESP_OK; }
esp_err_t gpio_sleep_set_pull_mode(gpio_num_t, int) { return ESP_OK; }
esp_err_t gpio_wakeup_enable(gpio_num_t, gpio_int_type_t t) { gWakeLevel = t; gPinWake = true; return ESP_OK; }
esp_err_t esp_sleep_enable_gpio_wakeup() { gGpioWake = true; return ESP_OK; }
esp_err_t esp_sleep_enable_timer_wakeup(uint64_t us) { gTimerWake = true; gTimerMs = us / 1000; return ESP_OK; }
esp_err_t esp_sleep_disable_wakeup_source(esp_sleep_source_t) { gTimerWake = false; return ESP_OK; }
esp_sleep_wakeup_cause_t esp_sleep_get_wakeup_cause() { return gByTimer ? ESP_SLEEP_WAKEUP_TIMER : ESP_SLEEP_WAKEUP_GPIO; }

esp_err_t esp_light_sleep_start() {
  if (gWatched) trouble("asleep while the watchdog is on");
  if (gPanelOn) trouble("asleep with the display on");
  if (W->usbPullUp && !W->sketch) trouble("asleep while still telling a computer 'I am here'");
  if (!gPinWake || !gGpioWake || !gWakeLevel) { trouble("asleep, and nothing can wake it"); W->T = W->end; die(TIME_IS_UP); }
  bool low = gWakeLevel == GPIO_INTR_LOW_LEVEL;
  gByTimer = false;
  setState(low ? OFF : OFF_UNTIL_RELEASED);
  for (uint64_t since = W->T; down(BOOT, W->T) != low;) {
    if (gTimerWake && W->T - since >= gTimerMs) { gByTimer = true; break; }
    uint64_t next = W->end;                                          // straight to the next thing that happens
    auto soon = [&](uint64_t t) { if (t > W->T && t < next) next = t; };
    for (int i = 0; i < W->presses[BOOT]; i++) { soon(W->press[BOOT][i].a); soon(W->press[BOOT][i].b); }
    if (gTimerWake) soon(since + gTimerMs);
    if (W->iKill < W->kills) soon(W->kill[W->iKill].at);
    W->T = next;
    if (next >= W->end) die(TIME_IS_UP);
    happenings();
  }
  advance(1);
  return ESP_OK;
}

// ================================================================ flash settings, radio
namespace Settings {
static int find(const char* k) { for (int i = 0; i < W->nvsN; i++) if (!strcmp(W->nvs[i].key, k)) return i; return -1; }
bool begin() { return true; }
String getText(const char* k, const char* otherwise) { int i = find(k); return i < 0 ? String(otherwise) : String(W->nvs[i].value); }
void putText(const char* k, const String& v) {
  int i = find(k);
  if (i < 0) { i = W->nvsN++; strcpy(W->nvs[i].key, k); }
  snprintf(W->nvs[i].value, sizeof(W->nvs[i].value), "%s", v.c_str());
}
uint8_t getByte(const char* k, uint8_t otherwise) { int i = find(k); return i < 0 ? otherwise : atoi(W->nvs[i].value); }
void putByte(const char* k, uint8_t v) { putText(k, String((int)v)); }
void forget(const char*) {}
}  // namespace Settings
namespace WifiSta { void setTxPower(int8_t p) { note("radio power %d", p); } }
namespace BootGuard { void beforeRadio(); }

namespace Net {
static DeviceStatus gStatus;
void begin() {
  uint64_t since;
  if (!W->sketch && down(BOOT, W->T, &since) && W->T - since < 8000) trouble("the radio starts while BOOT is down: if the battery gives in now, that ends in the flashing mode");
  gRadioAt = W->T;
  BootGuard::beforeRadio();
  delay(120);
}
bool wifiUp() { return gRadioAt && W->wifi && W->T - gRadioAt >= W->wifiAfter; }
bool linkUp() {
  bool up = W->phone;
  for (int i = 0; i < W->links && W->link[i].at <= W->T; i++) up = W->link[i].up;
  return W->linkUp = up && wifiUp() && W->T - gRadioAt >= W->linkAfter;
}
bool sendText(const char* t) { if (W->verbose || !strncmp(t, "REC:", 4)) note("   -> phone: %s", t); return linkUp(); }
bool poll(String& out) {
  static bool was = false;                                           // the link itself: "@LINK:1", "@LINK:0"
  bool up = linkUp();
  if (up != was && millis() > 100) { was = up; out = up ? "@LINK:1" : "@LINK:0"; note("net> %s", out.c_str()); return true; }
  if (W->iMsg >= W->msgs || W->msg[W->iMsg].at > W->T) return false;
  out = W->msg[W->iMsg++].text;
  if (!up) return poll(out);                                         // the phone is gone: never arrives
  note("phone> %s", out.c_str());
  return true;
}
void shutdown(const char*) { if (gRadioAt) for (uint32_t i = 0; i < W->shutdownMs; i += 10) delay(10); }
DeviceStatus& status() { return gStatus; }
int rssi() { return -50; }
String ip() { return "192.0.2.1"; }
String serverHost() { return "phone"; }
String wifiSsid() { return "home"; }
uint32_t linkChanges() { return 0; }
bool sendAudio(const int16_t*, size_t) { return true; }
bool mirrorOn() { return false; }
void offerFrame(const uint8_t*) {}
bool addNetwork(const String&, const String&) { return true; }
bool removeNetwork(const String&) { return true; }
String networkList() { return ""; }
void rescan() {}
void useNetwork(const String&) {}
String preferredNetwork() { return ""; }
String nextChoice() { return ""; }
void setServer(const String&) {}
const uint8_t* musicArt() { return nullptr; }
uint32_t musicArtVersion() { return 0; }
bool musicHasArt() { return false; }
}  // namespace Net

// ================================================================ microphone, clock
namespace Audio {
static bool on = false, held = false;
static uint64_t since = 0, sum = 0;
void begin() { delay(30); }
void shutdown() { delay(20); }
void start() { on = true; held = false; since = W->T; sum = 0; }
void stop() { if (on && !held) sum += W->T - since; on = held = false; }
void setPaused(bool p) {
  if (p && !held) sum += W->T - since;
  if (!p && held) since = W->T;
  held = p;
}
bool active() { return on; }
bool paused() { return held; }
uint32_t streamedMs() { return sum + (on && !held ? W->T - since : 0); }
uint8_t level() { return 0; }
uint32_t drops() { return 0; }
}  // namespace Audio
namespace Clock {
void begin() {}
void online() {}
void fromWelcome(const String&) {}
void fromPhone(const String&) {}
void goingToSleep() {}
bool read(Reading&) { return false; }
bool is24h() { return false; }
String describe() { return ""; }
}  // namespace Clock

// ================================================================ display: what is on it, in words
namespace UI {
static Screen gScreen = Screen::BOOT;
static std::string gShown;
static uint8_t gMood = 0;
static uint64_t gNoticeUntil = 0, gHoldAt = 0;
static void show(const std::string& s) {
  if (gShown != s) { gShown = s; note("screen: %s", s.c_str()); }
  if (W->hangWhen.text[0] && W->T >= W->hangWhen.from && s == W->hangWhen.text) {
    W->hangWhen.text[0] = 0;
    W->hangs++;
    note("** hangs");
    for (;;) advance(50);
  }
}
void begin() {
  if (!gWatched) trouble("the display is started without the watchdog");
  delay(110);
  gPanelOn = true;
}
void startEyes() {}
void bootStep(const char* t, uint8_t) {
  delay(20);
  show(std::string("boot: ") + t);
  if (W->tapWhen.ms && W->T >= W->tapWhen.from && !strcmp(t, W->tapWhen.text)) {
    W->press[BOOT][W->presses[BOOT]++] = {W->T + 1, W->T + 1 + W->tapWhen.ms};
    W->tapWhen.ms = 0;
  }
}
void frame(uint32_t) { setState(RUNNING); }
void setScreen(Screen s) { gScreen = s; show(screenName()); }
Screen screen() { return gScreen; }
const char* screenName() {
  static const char* const n[] = {"BOOT", "HOME", "INFO", "REC", "THINKING", "REPLY", "CHAT", "CHAT_REC", "SLEEP", "MUSIC", "CHOICE", "CLOCK"};
  return n[(int)gScreen];
}
static bool inUse() {
  return gScreen == Screen::REC || gScreen == Screen::CHAT_REC || gScreen == Screen::THINKING || (W->music && W->playing && W->linkUp);
}
void setPanel(bool on) { if (on != gPanelOn) note("display %s", on ? "on" : "off"); gPanelOn = on; }
bool panelOn() { return gPanelOn; }
void screenOffEffect() { if (gPanelOn) { delay(300); setPanel(false); } }
void powerOffScreen(const char* t) {
  if (!strcmp(t, "Unused - off") && inUse()) trouble("switches itself off while it is in use");
  setPanel(true); show(std::string("power: ") + t); delay(1400); setPanel(false);
}
void powerOnSplash() { if (!gWatched) trouble("woken up without the watchdog"); setPanel(true); show("power: Starting..."); delay(250); }
void toast(const char* t, Icon, uint16_t) { note("toast: %s", t); }
void setHold(const char* l, uint32_t, uint32_t) { if (!gHoldAt || W->T - gHoldAt > 100) note("hold bar: %s", l); gHoldAt = W->T; }
void clearHold() {}
void notify(const char*, const char*, const char*) { gNoticeUntil = W->T + 6000; }
bool notifyShowing() { return W->T < gNoticeUntil; }
void dismissNotify() { gNoticeUntil = 0; }
static bool gSong = false;
void setMusic(bool active, bool playing, uint32_t, uint32_t, const char*, const char*, const char*) { gSong = active; W->playing = active && playing; }
bool musicPlaying() { return W->playing; }
void setMusicMode(bool m) { W->music = m; }
void musicButton(uint8_t which) { if (which == 1 && gSong) W->playing = !W->playing; }
void setMood(uint8_t m, bool) { gMood = m; }
uint8_t mood() { return gMood; }
const char* moodName(uint8_t) { return "mood"; }
void react(React, uint16_t) {}
void setSleeping(bool) {}
static bool gReply = false;
void setReply(const char*, bool) { gReply = true; }
void clearReply() { gReply = false; }
bool hasReply() { return gReply; }
bool nextPage() { return false; }
void setSaved(bool) {}
void setChatTurns(uint16_t) {}
void setLanguage(const char*) {}
void setAiName(const char*) {}
void setRecording(bool, bool, uint32_t) {}
void setLiveText(const char*) {}
void setStage(const char*) {}
void setHeard(const char*) {}
void setChoice(const char*, uint8_t, const char* const*, const char* const*, uint32_t) {}
void setChoiceIndex(uint8_t) {}
void setClaudeCard(uint32_t) {}
uint8_t claudePages() { return 0; }
bool claudeAllSeen() { return false; }
void claudeMore() {}
void claudeHint(const char*) {}
void notifySecret(const char*, const char*, const char*) {}
const uint8_t* buffer() { static uint8_t b[1024]; return b; }
}  // namespace UI

namespace Claude {                                  // no key: there are no such pages (../app_logic tests them)
static const State none = {};
void begin() {}
bool paired() { return false; }
bool setKey(const String&) { return false; }
News onPhone(const String&) { return News(); }
void loop() {}
void linkDown() {}
const State& state() { return none; }
void askList() {}
void choose(int) {}
void open() {}
void setPage(uint8_t) {}
void talk() {}
String talkStart() { return String(); }
void stopTalking() {}
void talkOver() {}
bool answerCard(bool) { return false; }
bool lostCommand() { return false; }
bool stopWork() { return false; }
void announced(const char*) {}
void leave() {}
String describe() { return String(); }
}  // namespace Claude
