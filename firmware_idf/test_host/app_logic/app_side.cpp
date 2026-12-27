// Everything around the app: network, microphone, power, the chip's clock and its saved settings, all played by the
// test. Compiled into both builds (-DORIGINAL: with the Arduino libraries).
#include <Arduino.h>
#include <sys/time.h>
#include <time.h>

#include <map>

#include "app.h"
#include "app_api.h"
#include "audio.h"
#include "esp_random.h"
#include "esp_sntp.h"
#include "net.h"
#include "nvs.h"
#include "perf.h"
#include "power.h"
#include "ui.h"

void attachHost(Host*);                             // ../display/side.cpp
Host* host();
void spend(uint32_t us);

static AppWorld* w = nullptr;
Perf gPerf;

static int pin(int p) { return w && p >= 0 && p < 40 && w->down[p] ? LOW : HIGH; }
#ifdef ORIGINAL
int digitalRead(uint8_t p) { return pin(p); }
EspStub ESP;
#else
int digitalRead(int p) { return pin(p); }
EspChip ESP;
uint32_t EspChip::getFreeHeap() { return 100000; }
void EspChip::restart() { throw 2; }
#endif

namespace Net {
bool wifiUp() { return w->wifi; }
bool linkUp() { return w->link; }
int rssi() { return w->rssi; }
String ip() { return w->ip; }
String serverHost() { return w->server; }
String wifiSsid() { return w->ssid; }
String preferredNetwork() { return w->preferred; }
String nextChoice() { return ""; }
String networkList() { return "HomeNet"; }
bool addNetwork(const String&, const String&) { return true; }
bool removeNetwork(const String&) { return true; }
void useNetwork(const String&) {}
void setServer(const String&) {}
void rescan() {}
const uint8_t* musicArt() { return w->art; }
uint32_t musicArtVersion() { return w->artVersion; }
bool musicHasArt() { return w->hasArt; }
bool mirrorOn() { return false; }
void offerFrame(const uint8_t* b) { host()->mirrored(b); }
DeviceStatus& status() { static DeviceStatus s; return s; }
bool sendText(const char* t) {
  if (w->link) w->out.push_back(t);
  return w->link;
}
bool poll(String& out) {
  if (w->in.empty()) return false;
  out = w->in.front().c_str();
  w->in.pop_front();
  spend(w->cpuPerMessage);
  return true;
}
}  // namespace Net

namespace Audio {
void start() { w->recording = true; w->paused = false; w->streamedMs = 0; }
void stop() { w->recording = false; }
void setPaused(bool p) { w->paused = p; }
bool active() { return w->recording; }
bool paused() { return w->paused; }
uint32_t streamedMs() { return w->streamedMs; }
uint8_t level() { return w->level; }
uint32_t drops() { return 0; }
}  // namespace Audio

namespace Power {
void off(const char* why, const char* title) {
  w->off = why;
  UI::powerOffScreen(title);
  throw 1;
}
}  // namespace Power

static std::map<std::string, int> gSaved;
esp_err_t nvs_open(const char*, int, nvs_handle_t* h) { *h = 1; return ESP_OK; }
esp_err_t nvs_get_i16(nvs_handle_t, const char* k, int16_t* v) { if (!gSaved.count(k)) return 1; *v = gSaved[k]; return ESP_OK; }
esp_err_t nvs_get_u8(nvs_handle_t, const char* k, uint8_t* v) { if (!gSaved.count(k)) return 1; *v = gSaved[k]; return ESP_OK; }
esp_err_t nvs_set_i16(nvs_handle_t, const char* k, int16_t v) { gSaved[k] = v; return ESP_OK; }
esp_err_t nvs_set_u8(nvs_handle_t, const char* k, uint8_t v) { gSaved[k] = v; return ESP_OK; }
static std::string gBlob;                           // there is only one: the key for the Claude pages
esp_err_t nvs_get_blob(nvs_handle_t, const char*, void* to, size_t* n) {
  if (gBlob.empty() || gBlob.size() > *n) return ESP_ERR_NVS_NOT_FOUND;
  memcpy(to, gBlob.data(), *n = gBlob.size());
  return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t, const char*, const void* from, size_t n) { gBlob.assign((const char*)from, n); return ESP_OK; }
esp_err_t nvs_erase_key(nvs_handle_t, const char*) { gBlob.clear(); return ESP_OK; }
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
void esp_fill_random(void* to, size_t n) {          // the same in both builds
  static uint32_t r = 1;
  for (size_t i = 0; i < n; i++) ((uint8_t*)to)[i] = (r = r * 1664525 + 1013904223) >> 24;
}
void nvs_close(nvs_handle_t) {}
bool esp_sntp_enabled() { return true; }
bool esp_sntp_restart() { return true; }
void esp_sntp_setoperatingmode(int) {}
void esp_sntp_setservername(int, const char*) {}
void esp_sntp_set_time_sync_notification_cb(sntp_sync_time_cb_t) {}
void esp_sntp_init() {}

// run.sh: -Wl,--wrap. The chip's clock runs in virtual time, too.
extern "C" time_t __wrap_time(time_t* to) {
  time_t v = (w->wall + (int64_t)host()->us()) / 1000000;
  if (to) *to = v;
  return v;
}
extern "C" int __wrap_settimeofday(const struct timeval* t, const void*) {
  w->wall = t->tv_sec * 1000000ll + t->tv_usec - (int64_t)host()->us();
  return 0;
}

static void pass() {
#include "main_loop.inc"                            // run.sh takes these lines out of the real main loop
}

extern "C" __attribute__((visibility("default"))) const AppApi* appApi() {
  static const AppApi api = {
      [](Host* h, AppWorld* world) { attachHost(h); w = world; },
      UI::begin, UI::startEyes, [] { App::begin(false); }, pass,
      [](const char* s) { App::serialCommand(String(s)); },
      UI::screenName, UI::panelOn,
  };
  return &api;
}
#include "bus.h"
void spend(uint32_t us) { static_cast<Bus*>(host())->now += us; }
