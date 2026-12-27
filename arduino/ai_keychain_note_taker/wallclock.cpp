#include "wallclock.h"

#include <esp_attr.h>
#include <esp_sntp.h>
#include <nvs.h>
#include <sys/time.h>
#include <time.h>

namespace {

constexpr int64_t kEarliest = 1767225600;    // 1 January 2026: a clock before that was never set
constexpr int64_t kLatest = 4102444800;      // 1 January 2100
constexpr int kIndia = 330;                  // minutes ahead of UTC

int gOffset = kIndia;
bool g24h = false;
const char* volatile gSource = "not set";

constexpr uint32_t kGuess = 0x7E57C10C;
RTC_NOINIT_ATTR uint32_t gGuess;             // survives the restart after a switch-off, like the time itself

bool plausible(int64_t t) { return t >= kEarliest && t < kLatest; }

// The phone's clock is good to a second or so: don't make ours jump back and forth for less.
void setTime(int64_t unixSeconds, const char* source) {
  if (!plausible(unixSeconds)) return;
  gSource = source;
  gGuess = 0;
  if (llabs((int64_t)time(nullptr) - unixSeconds) <= 2) return;
  timeval tv = {};
  tv.tv_sec = (time_t)unixSeconds;
  settimeofday(&tv, nullptr);
}

void remember() {
  nvs_handle_t h;
  if (nvs_open("aikc", NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_i16(h, "tz", gOffset);
  nvs_set_u8(h, "h24", g24h);
  nvs_commit(h);
  nvs_close(h);
}

}  // namespace

namespace Clock {

void begin() {
  if (!plausible(time(nullptr))) gGuess = 0;
  else gSource = gGuess == kGuess ? "a guess: it was switched off" : "kept from before the restart";
  nvs_handle_t h;
  if (nvs_open("aikc", NVS_READONLY, &h) != ESP_OK) return;
  int16_t offset = kIndia;
  uint8_t h24 = 0;
  nvs_get_i16(h, "tz", &offset);
  nvs_get_u8(h, "h24", &h24);
  nvs_close(h);
  if (offset >= -720 && offset <= 840) gOffset = offset;
  g24h = h24 == 1;
}

void online() {
  if (esp_sntp_enabled()) { esp_sntp_restart(); return; }
  esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
  esp_sntp_setservername(0, "pool.ntp.org");
  esp_sntp_set_time_sync_notification_cb([](timeval*) { gSource = "internet"; gGuess = 0; });
  esp_sntp_init();                           // asks now, then once an hour
}

void fromWelcome(const String& json) {
  int at = json.indexOf("\"time\":");
  if (at < 0) return;
  setTime(strtoll(json.c_str() + at + 7, nullptr, 10), "phone");
}

void fromPhone(const String& body) {
  char* p = nullptr;
  int64_t t = strtoll(body.c_str(), &p, 10);
  if (!plausible(t)) return;
  setTime(t, "phone");
  if (*p != '|') return;
  const char* zone = p + 1;
  long offset = strtol(zone, &p, 10);
  if (p == zone || offset < -720 || offset > 840) return;
  bool h24 = *p == '|' ? strtol(p + 1, nullptr, 10) == 24 : g24h;
  if (offset == gOffset && h24 == g24h) return;
  gOffset = offset;
  g24h = h24;
  remember();
}

void goingToSleep() { gGuess = kGuess; }

bool read(Reading& r) {
  int64_t t = time(nullptr);
  if (!plausible(t)) return false;
  time_t local = (time_t)(t + gOffset * 60);
  tm d = {};
  gmtime_r(&local, &d);
  r.year = d.tm_year + 1900;
  r.month = d.tm_mon + 1;
  r.day = d.tm_mday;
  r.weekday = d.tm_wday;
  r.hour = d.tm_hour;
  r.minute = d.tm_min;
  r.second = d.tm_sec;
  r.sure = gGuess != kGuess;
  return true;
}

bool is24h() { return g24h; }

String describe() {
  Reading r;
  char b[96];
  int m = abs(gOffset);
  if (!read(r)) snprintf(b, sizeof(b), "time not known yet (zone UTC%c%d:%02d)", gOffset < 0 ? '-' : '+', m / 60, m % 60);
  else snprintf(b, sizeof(b), "%04u-%02u-%02u %02u:%02u:%02u UTC%c%d:%02d %s-hour, set by: %s", r.year, r.month, r.day, r.hour,
                r.minute, r.second, gOffset < 0 ? '-' : '+', m / 60, m % 60, g24h ? "24" : "12", gSource);
  return b;
}

}  // namespace Clock
