// The screens (ui.cpp, compiled from its place) behind a table of functions, with stubs for the modules it asks:
// Net::, Audio::, Clock:: and Claude:: answer from the test's World. Compiled once per side.
#include "ui.h"

#include "audio.h"
#include "net.h"
#include "perf.h"

#include "host.h"

void attachHost(Host* h);
Host* host();
static const World* gWorld = nullptr;

Perf gPerf;

namespace Net {
bool wifiUp() { return gWorld->wifi; }
bool linkUp() { return gWorld->link; }
int rssi() { return gWorld->rssi; }
String ip() { return gWorld->ip; }
String serverHost() { return gWorld->server; }
String wifiSsid() { return gWorld->ssid; }
String preferredNetwork() { return gWorld->preferred; }
void offerFrame(const uint8_t* buffer) { host()->mirrored(buffer); }
const uint8_t* musicArt() { return gWorld->art; }
uint32_t musicArtVersion() { return gWorld->artVersion; }
bool musicHasArt() { return gWorld->hasArt; }
DeviceStatus& status() {
  static DeviceStatus s;
  s.batteryPct = gWorld->batteryPct;
  s.batteryV = gWorld->batteryV;
  return s;
}
}  // namespace Net

namespace Audio {
uint8_t level() { return gWorld->level; }
}

#if __has_include("claude.h")
#include "claude.h"
namespace Claude {
template <size_t N> static void put(char (&to)[N], const char* from) { snprintf(to, N, "%s", from); }
static void put(Session& to, const ClaudeWorld::Row& from) {
  put(to.key, "0123abcd");
  put(to.title, from.title);
  put(to.info, from.info);
  to.mark = from.mark;
  to.fresh = from.fresh;
}
const State& state() {
  static State s;
  const ClaudeWorld& w = gWorld->claude;
  s.on = w.on, s.listed = w.listed, s.loaded = w.loaded, s.talking = w.talking;
  s.count = w.count, s.at = w.at, s.page = w.page, s.since = w.since;
  for (int i = 0; i < w.count; i++) put(s.list[i], w.list[i]);
  put(s.one, w.one);
  put(s.activity, w.activity);
  put(s.answer, w.answer);
  put(s.words, w.words);
  return s;
}
}  // namespace Claude
#endif

#if __has_include("wallclock.h")
#include <time.h>
#include "wallclock.h"
namespace Clock {
bool read(Reading& r) {
  if (!gWorld->timeKnown) return false;
  time_t t = gWorld->time0 + (time_t)(host()->us() / 1000000);
  tm d = {};
  gmtime_r(&t, &d);
  r.year = d.tm_year + 1900;
  r.month = d.tm_mon + 1;
  r.day = d.tm_mday;
  r.weekday = d.tm_wday;
  r.hour = d.tm_hour;
  r.minute = d.tm_min;
  r.second = d.tm_sec;
  return true;
}
bool is24h() { return gWorld->h24; }
}  // namespace Clock
#endif

extern "C" __attribute__((visibility("default"))) const UiApi* uiApi() {
  static const UiApi api = {
      [](Host* h, const World* w) { attachHost(h); gWorld = w; },
      UI::begin,
      UI::startEyes,
      UI::bootStep,
      [](int s) { UI::setScreen((Screen)s); },
      [] { return (int)UI::screen(); },
      UI::screenName,
      UI::frame,
      UI::setReply,
      UI::clearReply,
      UI::hasReply,
      UI::nextPage,
      UI::setSaved,
      UI::setChatTurns,
      UI::setLanguage,
      UI::setAiName,
      UI::setMusic,
      UI::setMusicMode,
      UI::musicButton,
      UI::setRecording,
      UI::setLiveText,
      UI::setStage,
      UI::setHeard,
      [](const char* t, int icon, uint16_t ms) { UI::toast(t, (Icon)icon, ms); },
      UI::setHold,
      UI::clearHold,
      UI::setMood,
      UI::mood,
      [](int r, uint16_t ms) { UI::react((React)r, ms); },
      UI::setSleeping,
      UI::setPanel,
      UI::panelOn,
      UI::screenOffEffect,
      UI::powerOffScreen,
      UI::powerOnSplash,
      UI::musicPlaying,
      UI::notify,
      UI::notifyShowing,
      UI::dismissNotify,
      UI::setChoice,
      UI::setChoiceIndex,
      UI::buffer,
      UI::setClaudeCard,
      UI::claudeMore,
      UI::claudeHint,
      UI::notifySecret,
  };
  return &api;
}
