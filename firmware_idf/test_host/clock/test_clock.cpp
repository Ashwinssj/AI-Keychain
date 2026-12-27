// The clock module (wallclock.cpp) with a pretend chip clock, settings memory and time server.
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <map>
#include <random>
#include <string>

#include "esp_sntp.h"
#include "nvs.h"
#include "wallclock.h"

static int64_t gChip = 0;                              // the chip's clock, seconds since 1970
static int gSets = 0, gInits = 0, gRestarts = 0, gWrites = 0;
static bool gSntp = false, gNvsThere = true;
static sntp_sync_time_cb_t gSynced = nullptr;
static std::map<std::string, int> gNvs;

extern "C" time_t __wrap_time(time_t* t) { if (t) *t = gChip; return gChip; }
extern "C" int __wrap_settimeofday(const struct timeval* tv, const void*) { gChip = tv->tv_sec; gSets++; return 0; }
bool esp_sntp_enabled() { return gSntp; }
bool esp_sntp_restart() { gRestarts++; return true; }
void esp_sntp_setoperatingmode(int) {}
void esp_sntp_setservername(int, const char*) {}
void esp_sntp_set_time_sync_notification_cb(sntp_sync_time_cb_t cb) { gSynced = cb; }
void esp_sntp_init() { gInits++; gSntp = true; }
esp_err_t nvs_open(const char* n, int mode, nvs_handle_t* h) { *h = 1; return !strcmp(n, "aikc") && (gNvsThere || mode == NVS_READWRITE) ? 0 : 1; }
esp_err_t nvs_get_i16(nvs_handle_t, const char* k, int16_t* v) { if (!gNvs.count(k)) return 1; *v = gNvs[k]; return 0; }
esp_err_t nvs_get_u8(nvs_handle_t, const char* k, uint8_t* v) { if (!gNvs.count(k)) return 1; *v = gNvs[k]; return 0; }
esp_err_t nvs_set_i16(nvs_handle_t, const char* k, int16_t v) { gNvs[k] = v; gWrites++; return 0; }
esp_err_t nvs_set_u8(nvs_handle_t, const char* k, uint8_t v) { gNvs[k] = v; return 0; }
esp_err_t nvs_commit(nvs_handle_t) { return 0; }
void nvs_close(nvs_handle_t) {}

static int gBad = 0, gRuns = 0;
#define CHECK(x) do { gRuns++; if (!(x)) { gBad++; printf("FAIL line %d: %s   [%s]\n", __LINE__, #x, Clock::describe().c_str()); } } while (0)

static std::string shown() {
  Clock::Reading r;
  if (!Clock::read(r)) return "unknown";
  char b[64];
  snprintf(b, sizeof(b), "%s%04d-%02d-%02d %d %02d:%02d:%02d", r.sure ? "" : "~", r.year, r.month, r.day, r.weekday, r.hour, r.minute, r.second);
  return b;
}

int main() {
  // nobody has told us the time
  Clock::begin();
  CHECK(shown() == "unknown");
  CHECK(!Clock::is24h());
  // the phone's greeting, before and without a TIME line: India is assumed
  Clock::fromWelcome("WELCOME {\"server\":\"2.6.13\",\"time\":1798391525}");        // 27 Dec 2026 17:12:05 UTC
  CHECK(shown() == "2026-12-27 0 22:42:05");
  Clock::fromWelcome("WELCOME {}");
  Clock::fromWelcome("WELCOME {\"time\":\"soon\"}");
  Clock::fromWelcome("WELCOME {\"time\":12}");
  CHECK(shown() == "2026-12-27 0 22:42:05");
  // small differences don't make it jump, larger ones do
  gSets = 0;
  Clock::fromPhone("1798391527|330|12"); CHECK(gSets == 0);
  Clock::fromPhone("1798391528|330|12"); CHECK(gSets == 1 && shown() == "2026-12-27 0 22:42:08");
  // other places
  Clock::fromPhone("1798391525|-300|12"); CHECK(shown() == "2026-12-27 0 12:12:05");
  Clock::fromPhone("1798391525|765|24"); CHECK(shown() == "2026-12-28 1 05:57:05" && Clock::is24h());
  Clock::fromPhone("1798391525|-720|24"); CHECK(shown() == "2026-12-27 0 05:12:05");
  Clock::fromPhone("1798391525|840|12"); CHECK(shown() == "2026-12-28 1 07:12:05" && !Clock::is24h());
  // remembered, and written only when it changes
  int before = gWrites;
  for (int i = 0; i < 50; i++) Clock::fromPhone("1798391525|345|24");
  CHECK(gWrites == before + 1 && gNvs["tz"] == 345 && gNvs["h24"] == 1);
  Clock::fromPhone("1798391525|330|12");
  // nonsense changes nothing
  std::string was = shown();
  const char* junk[] = {"", "|", "||", "x", "0", "-5|330|12", "1798391525", "1798391525|", "1798391525|9999|12", "1798391525|-721|24",
                        "99999999999999999999|330|12", "5|330|24", "1798391525|330", "1798391525|330|", "1798391525|330|13", "TIME:1", "1e9|1|1"};
  for (const char* j : junk) { Clock::fromPhone(j); CHECK(shown() == was); CHECK(!Clock::is24h()); }
  // switched off for a night: only a guess until somebody confirms it
  Clock::goingToSleep();
  gChip += 8 * 3600;
  Clock::begin();
  CHECK(shown() == "~2026-12-28 1 06:42:05");
  Clock::fromPhone("1798420325|330|12");
  CHECK(shown() == "2026-12-28 1 06:42:05");
  Clock::goingToSleep(); Clock::begin();
  Clock::online(); Clock::online();
  CHECK(gInits == 1 && gRestarts == 1);
  CHECK(shown()[0] == '~');
  gSynced(nullptr);                                              // the time server answered
  CHECK(shown() == "2026-12-28 1 06:42:05");
  // battery out: the chip's clock starts at 1970 again
  gChip = 3; Clock::goingToSleep(); Clock::begin();
  CHECK(shown() == "unknown");
  // damaged settings
  gNvs["tz"] = 20000; gNvs["h24"] = 7; Clock::begin();
  Clock::fromWelcome("{\"time\":1798391525}");
  CHECK(shown() == "2026-12-27 0 22:42:05" && !Clock::is24h());
  gNvsThere = false; Clock::begin();
  CHECK(shown() == "2026-12-27 0 22:42:05");
  // against the C library: any second of this century from 2026 on, any zone
  std::mt19937_64 rnd(7);
  for (int i = 0; i < 300000; i++) {
    int64_t t = 1767225600 + (int64_t)(rnd() % (4102444800LL - 1767225600LL));
    int zone = (int)(rnd() % 1561) - 720;
    Clock::fromPhone(String(std::to_string(t).c_str()) + "|" + String(zone) + "|24");
    if (llabs(gChip - t) > 2) { CHECK(!"time not taken"); break; }
    time_t local = gChip + zone * 60;
    tm d; gmtime_r(&local, &d);
    char want[64];
    snprintf(want, sizeof(want), "%04d-%02d-%02d %d %02d:%02d:%02d", d.tm_year + 1900, d.tm_mon + 1, d.tm_mday, d.tm_wday, d.tm_hour, d.tm_min, d.tm_sec);
    if (shown() != want) { printf("FAIL %s != %s\n", shown().c_str(), want); gBad++; break; }
    gRuns++;
  }
  printf("clock: %d checks, %d failed\n", gRuns, gBad);
  return gBad ? 1 : 0;
}
