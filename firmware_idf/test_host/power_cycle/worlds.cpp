// What happens to the keychain, and what has to come of it.
//   ./power scenarios                    hand-written, each with its expected course
//   ./power presses <seed> <n>           BOOT pressed at random, everything else healthy: never stuck, never by itself
//   ./power trouble <seed> <n>           crashes, voltage dips, power losses and presses: ends up on or off, and BOOT works
//                                        (BOOT down when the power comes back: only RESET helps then, no firmware can)
//   ./power left <seed> <n>              used at random, then left alone: must be off within 3 h 40 min
//   ./power_sketch scenarios, left       the same with the Arduino sketch, without what only the new firmware can do
//   ./power show <scenario>              the log of one scenario, with everything it prints and sends
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include <algorithm>
#include <functional>
#include <random>
#include <string>

#include "chip.h"
#include "esp_system.h"

namespace {
constexpr uint64_t S = 1000, MIN = 60 * S, H = 60 * MIN;
int gFailures = 0;
bool gBadWorld = false;

void fresh(uint64_t end) {
  bool verbose = W->verbose, sketch = W->sketch;
  memset(W, 0, sizeof(*W));
  W->verbose = verbose;
  W->sketch = sketch;
  W->end = W->quietFrom = W->healthyFrom = end;
  W->reason = ESP_RST_POWERON;
  W->rom = 1;
  memset(W->rtc, 0x5A, sizeof(W->rtc));
  W->wifi = W->phone = W->usbPullUp = true;
  W->wifiAfter = 2500;
  W->linkAfter = 3000;
  W->shutdownMs = 300;
  W->state = -1;
}
void press(ButtonId b, uint64_t at, uint64_t ms) { if (W->presses[b] < 420) W->press[b][W->presses[b]++] = {at, at + ms}; }
void say(uint64_t at, const char* t) {
  if (W->msgs >= 420) return;
  W->msg[W->msgs].at = at;
  snprintf(W->msg[W->msgs++].text, 80, "%s", t);
}
void type(uint64_t at, const char* t) {
  W->typed[W->typeds].at = at;
  strcpy(W->typed[W->typeds++].text, t);
}
void phone(uint64_t at, bool there) { if (W->links < 200) W->link[W->links++] = {at, there}; }
void dip(uint64_t at) { W->kill[W->kills++] = {at, ESP_RST_BROWNOUT, 3, false}; }
void crash(uint64_t at) { W->kill[W->kills++] = {at, ESP_RST_PANIC, 0x0C, false}; }
void powerLoss(uint64_t at) { W->kill[W->kills++] = {at, ESP_RST_POWERON, 1, true}; }

int stateAt(uint64_t t) {
  int s = -1;
  for (int i = 0; i < W->nHistory; i++) if (W->history[i].t <= t) s = W->history[i].s;
  return s;
}
// The first line of the log with this text in it, from a moment on: its time, or -1.
double seen(const char* text, uint64_t from = 0) {
  for (const char* l = W->log; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : nullptr) {
    double t = atof(l) * 1000;
    const char *hit = strstr(l, text), *end = strchr(l, '\n');
    if (t >= from && hit && (!end || hit < end)) return t;
  }
  return -1;
}

__attribute__((format(printf, 2, 3))) void want(bool ok, const char* what, ...) {
  if (ok) return;
  char b[200];
  va_list a;
  va_start(a, what);
  vsnprintf(b, sizeof(b), what, a);
  va_end(a);
  gBadWorld = true;
  printf("      wrong: %s\n", b);
}
void is(int state, uint64_t at) {
  static const char* const names[] = {"starting", "on", "off", "off until BOOT is let go", "in the flashing mode"};
  int s = stateAt(at);
  want(s == state, "at %.1f s it should be %s, but is %s", at / 1000.0, names[state], s < 0 ? "?" : names[s]);
}
void within(const char* text, uint64_t from, uint64_t a, uint64_t b) {
  double t = seen(text, from);
  want(t >= a && t <= b, "'%s' should come between %.1f and %.1f s, but: %.1f", text, a / 1000.0, b / 1000.0, t / 1000);
}
void not_(const char* text, uint64_t from, uint64_t to) {
  double t = seen(text, from);
  want(t < 0 || t > to, "'%s' at %.1f s", text, t / 1000);
}

struct Scenario { const char *name, *about; std::function<void()> setup, check; };
const Scenario kScenarios[] = {
    {"hold", "BOOT held 2.5 s: off. A tap and 0.9 s do nothing. 1.5 s: on. 2.5 s: off again",
     [] { fresh(60 * S); press(BOOT, 15000, 2500); press(BOOT, 25000, 300); press(BOOT, 27000, 900); press(BOOT, 30000, 1500); press(BOOT, 45000, 2500); },
     [] { is(RUNNING, 14 * S); is(OFF, 24 * S); is(OFF, 29 * S); is(RUNNING, 40 * S); is(OFF, 55 * S); }},
    {"long", "the hold that switches off lasts 20 s, the one that switches on 25 s",
     [] { fresh(90 * S); press(BOOT, 15000, 20000); press(BOOT, 40000, 25000); press(BOOT, 80000, 2500); },
     [] { is(OFF, 39 * S); is(RUNNING, 75 * S); is(OFF, 89 * S); }},
    {"stuck", "BOOT gets stuck for 40 min while switching off: sleeps until it is free, then works again",
     [] { fresh(2600 * S); press(BOOT, 15000, 40 * MIN); press(BOOT, 2500 * S, 1500); },
     [] { is(OFF_UNTIL_RELEASED, 60 * S); is(OFF, 2499 * S); is(RUNNING, 2520 * S); want(W->starts == 2, "%u starts instead of 2", W->starts); }},
    {"stuck_on", "BOOT gets stuck for 40 min while switching on: starts, switches itself off as always, works again",
     [] { fresh(2600 * S); press(BOOT, 15000, 2500); press(BOOT, 30000, 40 * MIN); press(BOOT, 2500 * S, 1500); press(BOOT, 2530 * S, 2500); },
     [] { is(OFF, 29 * S); is(RUNNING, 60 * S); is(OFF, 2499 * S); is(RUNNING, 2520 * S); is(OFF, 2550 * S); }},
    {"untouched", "dozes after 10 min, dark after 12, warns after 29:45, off after 30; then BOOT",
     [] { fresh(1900 * S); press(BOOT, 1850 * S, 1500); },
     [] { within("screen: SLEEP", 0, 600 * S, 610 * S); within("display off", 0, 720 * S, 730 * S); within("toast: Turning off soon", 0, 1785 * S, 1795 * S);
          is(RUNNING, 1799 * S); is(OFF, 1812 * S); is(RUNNING, 1870 * S); }},
    {"start_hold", "no Wi-Fi, so it takes 15 s to start: BOOT held meanwhile switches off",
     [] { fresh(80 * S); W->wifi = false; press(BOOT, 6000, 20000); press(BOOT, 35000, 1500); },
     [] { within("screen: power: Powering off", 0, 7900, 8400); is(OFF, 34 * S); is(RUNNING, 60 * S); }},
    {"start_find", "BOOT held while it looks for the phone: off",
     [] { fresh(40 * S); W->phone = false; press(BOOT, 3500, 2200); },
     [] { within("screen: power: Powering off", 0, 5400, 5900); is(OFF, 30 * S); }},
    {"start_end", "BOOT held for 2.3 s while the start is coming to its end: off",
     [] { fresh(40 * S); W->wifi = false; press(BOOT, 14900, 2300); },
     [] { within("screen: power: Powering off", 0, 16900, 17190); is(OFF, 30 * S); }},
    {"start_tap", "BOOT tapped just then: the start goes on, the display stays on",
     [] { fresh(40 * S); W->wifi = false; press(BOOT, 15600, 400); },
     [] { is(RUNNING, 39 * S); not_("display off", 0, W->end); }},
    {"start_short", "BOOT held for 1.7 s right after the power came: too short, it stays on",
     [] { fresh(40 * S); W->wifi = false; press(BOOT, 437, 1700); },
     [] { is(RUNNING, 39 * S); }},
    {"start_stuck", "BOOT goes down right after the power came, for 30 s: that is not a hold",
     [] { fresh(60 * S); press(BOOT, 5, 30000); press(BOOT, 40000, 2500); },
     [] { is(RUNNING, 25 * S); is(RUNNING, 39 * S); is(OFF, 55 * S); }},
    {"console", "POWEROFF 10 on the console: back after 10 s",
     [] { fresh(60 * S); type(20000, "POWEROFF 10"); },
     [] { is(OFF, 25 * S); is(RUNNING, 45 * S); }},
    {"test_off", "TEST OFF 10: only the next time off ends by itself",
     [] { fresh(120 * S); type(20000, "TEST OFF 10"); press(BOOT, 25000, 2500); press(BOOT, 60000, 2500); },
     [] { is(OFF, 33 * S); is(RUNNING, 55 * S); is(OFF, 65 * S); is(OFF, 119 * S); }},
    {"songs", "a playlist of 40 min, 1.5 s between two songs: in use all the time",
     [] { fresh(45 * MIN); say(10000, "MODE:music"); say(11000, "NP:1|0|200000|Spotify|Song A|X"); say(2411 * S, "NP:0|0|200000|Spotify|Song A|X");
          say(2412500, "NP:1|0|200000|Spotify|Song B|X"); },
     [] { is(RUNNING, W->end - 1); not_("display off", 0, W->end); }},
    {"song_ends", "music for 40 min, then nothing: dark 12 min later, off 30 min later",
     [] { fresh(75 * MIN); say(10000, "MODE:music"); say(11000, "NP:1|0|200000|Spotify|Song A|X"); say(2411 * S, "NP:0|0|200000|Spotify|Song A|X"); },
     [] { within("display off", 0, 2411 * S + 12 * MIN, 2411 * S + 12 * MIN + 5 * S); is(RUNNING, 2411 * S + 29 * MIN); is(OFF, 2411 * S + 30 * MIN + 20 * S); }},
    {"phone_leaves", "a song is playing when the phone leaves: rests like any unused keychain, doesn't empty the battery",
     [] { fresh(4 * H); W->quietFrom = 6 * MIN; say(10000, "MODE:music"); say(11000, "NP:1|0|200000|Spotify|Song A|X"); phone(5 * MIN, false); },
     [] { within("display off", 0, 17 * MIN, 17 * MIN + 5 * S); is(OFF, 35 * MIN + 20 * S); }},
    {"stay_on", "a tap after the warning: on for another 30 min, dark and warned again",
     [] { fresh(62 * MIN); press(NEXT, 29 * MIN + 50 * S, 100); },
     [] { uint64_t t = 29 * MIN + 50 * S; is(RUNNING, t + 29 * MIN); within("display off", t, t + 12 * MIN, t + 12 * MIN + 5 * S);
          within("toast: Turning off soon", t, t + 29 * MIN + 40 * S, t + 29 * MIN + 50 * S); is(OFF, t + 30 * MIN + 20 * S); }},
    {"pop_up", "a notification after 15 min without a touch can be read",
     [] { fresh(16 * MIN); say(15 * MIN, "NOTIF:WhatsApp|Mom|hello"); },
     [] { within("display on", 721 * S, 15 * MIN, 15 * MIN + 1 * S); within("display off", 15 * MIN, 15 * MIN + 6 * S, 15 * MIN + 8 * S); }},
    {"last_second", "a notification 2 s before it switches itself off: it can still be read",
     [] { fresh(31 * MIN); say(1798 * S, "NOTIF:WhatsApp|Mom|hello"); },
     [] { within("power: Unused - off", 0, 1804 * S, 1806 * S); is(OFF, W->end - 1); }},
    {"meeting", "a meeting of 20 min, then the phone is gone: the message about it can be read, rest later",
     [] { fresh(60 * MIN); press(TALK, 10000, 150); phone(20 * MIN, false); },
     [] { double t = seen("toast: Link lost", 20 * MIN); within("toast: Link lost", 20 * MIN, 21 * MIN, 22 * MIN); within("screen: SLEEP", 0, t + 10 * MIN - 1 * S, t + 10 * MIN + 5 * S);
          within("display off", 0, t + 12 * MIN - 1 * S, t + 12 * MIN + 5 * S); is(OFF, t + 30 * MIN + 20 * S); }},
    {"long_meeting", "the same after 40 min: it must not switch off the moment the meeting is over",
     [] { fresh(80 * MIN); press(TALK, 10000, 150); phone(40 * MIN, false); },
     [] { double t = seen("toast: Link lost", 40 * MIN); within("display off", 0, t + 12 * MIN - 1 * S, t + 12 * MIN + 5 * S);
          within("toast: Turning off soon", 0, t + 29 * MIN + 40 * S, t + 29 * MIN + 50 * S); is(RUNNING, t + 29 * MIN); is(OFF, t + 30 * MIN + 20 * S); }},
    {"longest", "a meeting that nobody ends: finished after 3 h, the phone is told to write the notes",
     [] { fresh(4 * H); W->quietFrom = 1 * MIN; press(TALK, 10000, 150); },
     [] { within("-> phone: REC:END", 0, 3 * H + 10 * S, 3 * H + 15 * S); not_("REC:CANCEL", 0, W->end); is(RUNNING, 3 * H + 25 * MIN); is(OFF, 3 * H + 35 * MIN); }},
    {"forgotten", "a meeting is paused after 5 min and forgotten: finished after 2 h, with its notes, then it rests",
     [] { fresh(4 * H); W->quietFrom = 6 * MIN; press(TALK, 10000, 150); press(TALK, 5 * MIN, 150); },
     [] { within("toast: Paused for 2 h", 0, 125 * MIN, 125 * MIN + 10 * S); within("-> phone: REC:END", 0, 125 * MIN, 125 * MIN + 10 * S);
          not_("REC:CANCEL", 0, W->end); is(RUNNING, 125 * MIN); is(OFF, 125 * MIN + 35 * MIN); }},
    {"two_breaks", "a meeting paused for a minute, two hours later for five: it goes on",
     [] { fresh(170 * MIN); W->quietFrom = 131 * MIN; for (int m : {0, 5, 6, 124, 129}) press(TALK, m * MIN + 10 * S, 150); },
     [] { not_("Paused for 2 h", 0, W->end); not_("REC:END", 0, W->end); not_("REC:CANCEL", 0, W->end); is(RUNNING, W->end - 1); }},
    {"app_buttons", "the buttons in the phone app: tap D10, hold D7",
     [] { fresh(130 * S); say(95000, "BTN:D10:tap"); say(100 * S, "BTN:D10:tap"); say(105 * S, "BTN:D10:tap"); say(110 * S, "BTN:D7:tap");
          say(112 * S, "BTN:D7:down"); say(116 * S, "BTN:D7:up"); },
     [] { within("screen: INFO", 0, 95 * S, 96 * S); within("screen: CLOCK", 0, 100 * S, 101 * S); within("screen: CHAT", 0, 110 * S, 111 * S);
          within("screen: CHAT_REC", 0, 112 * S, 113 * S); within("-> phone: REC:END", 0, 116 * S, 117 * S); }},
    {"app_let_go", "D7 goes down in the phone app and never up: let go after 90 s, the real D7 works again",
     [] { fresh(130 * S); say(10000, "BTN:D7:down"); press(SAVE, 110 * S, 500); },
     [] { within("screen: CHAT", 0, 100 * S, 102 * S); within("screen: CHAT_REC", 0, 110 * S, 111 * S); }},
    {"25_days", "switched on 24.9 days ago: the chip's clock passes its middle, nothing is pressed by itself, the buttons work",
     [] { fresh(120 * S); W->uptime = 0x80000000u - 40000; press(NEXT, 60000, 100); press(BOOT, 80000, 2500); },
     [] { not_("screen: REC", 0, W->end); within("screen: INFO", 0, 60 * S, 61 * S); is(RUNNING, 79 * S); within("screen: power: Powering off", 0, 82 * S, 83 * S); }},
    {"50_days", "switched on 49.7 days ago: the chip's clock starts again at 0",
     [] { fresh(120 * S); W->uptime = 0u - 40000; press(NEXT, 60000, 100); press(BOOT, 80000, 2500); },
     [] { not_("screen: REC", 0, W->end); within("screen: INFO", 0, 60 * S, 61 * S); is(RUNNING, 79 * S); within("screen: power: Powering off", 0, 82 * S, 83 * S); }},
    {"empty", "the battery can't take the radio (5 starts), then it was charged: says so, off, BOOT tries again",
     [] { fresh(4 * MIN); W->weakStarts = 5; W->weakAfter = 300; press(BOOT, 60000, 1500); press(BOOT, 110000, 1500); press(BOOT, 150000, 1500); },
     [] { within("Battery low", 0, 0, 30 * S); is(OFF, 50 * S); is(OFF, 100 * S); is(RUNNING, 239 * S); }},
    {"crashes", "crashes 6 s after every start: longer and longer breaks, then off; BOOT starts it again",
     [] { fresh(700 * S); W->crashStarts = 8; W->crashAfter = 6000; press(BOOT, 400 * S, 1500); },
     [] { is(OFF, 390 * S); is(RUNNING, 690 * S); want(W->starts < 14, "%u starts", W->starts); }},
    {"crash_break", "BOOT held during such a break: off",
     [] { fresh(200 * S); W->crashStarts = 3; W->crashAfter = 6000; press(BOOT, 28000, 2500); press(BOOT, 60000, 1500); },
     [] { is(OFF, 50 * S); is(RUNNING, 199 * S); }},
    {"break_tap", "BOOT tapped at the very moment such a break is over: that is no reason to switch off",
     [] { fresh(200 * S); W->crashStarts = 3; W->crashAfter = 6000; W->tapWhen = {"Microphone", 22000, 150}; },
     [] { want(!W->tapWhen.ms, "the tap never came"); is(RUNNING, 199 * S); not_("Powering off", 0, W->end); }},
    {"hang_start", "it hangs while starting: starts again within 16 s",
     [] { fresh(90 * S); W->hangWhen = {"boot: Microphone", 0}; },
     [] { want(W->hangs == 1, "it never hung"); is(RUNNING, 25 * S); }},
    {"hang_waking", "it hangs while BOOT is switching it on: starts within 16 s all the same",
     [] { fresh(120 * S); press(BOOT, 15000, 2500); press(BOOT, 40000, 1500); W->hangWhen = {"power: Starting...", 0}; },
     [] { want(W->hangs == 1, "it never hung"); is(OFF, 39 * S); is(RUNNING, 70 * S); }},
    {"loose_plug", "the power goes away six times in a row: off, BOOT starts it",
     [] { fresh(200 * S); for (int i = 1; i <= 6; i++) powerLoss(i * 5000); press(BOOT, 100 * S, 1500); },
     [] { is(OFF, 90 * S); is(RUNNING, 199 * S); }},
    {"empty_in_bed", "a voltage dip while it is off starts the chip: BOOT must work afterwards",
     [] { fresh(200 * S); press(BOOT, 15000, 2500); dip(60000); press(BOOT, 100 * S, 2500); },
     [] { is(OFF, 50 * S); is(RUNNING, 99 * S); is(OFF, 199 * S); }},
};

// ================================================================ random
std::mt19937 gR;
uint64_t between(uint64_t a, uint64_t b) { return a + gR() % (b - a + 1); }
bool chance(int percent) { return (int)(gR() % 100) < percent; }

void bootPresses(uint64_t& t, int n) {
  for (int i = 0; i < n; i++) {
    const uint64_t length[] = {between(5, 64), between(60, 760), between(900, 1200), between(1000, 2500), between(2000, 4500), between(3000, 25000)};
    const uint64_t gap[] = {between(5, 64), between(60, 760), between(700, 4700), between(5000, 30000)};
    uint64_t l = length[gR() % 6];
    press(BOOT, t, l);
    t += l + gap[gR() % 4];
  }
}
void complain(const char* mode, int world, const char* why) {
  if (++gFailures > 3) return;
  printf("---- %s, world %d: %s\n", mode, world, why);
  for (int b = 0; b < 4; b++) for (int i = 0; i < W->presses[b]; i++) printf("   %s %.3f - %.3f\n", b == BOOT ? "BOOT" : b == TALK ? "D6" : b == SAVE ? "D7" : "D10", W->press[b][i].a / 1000.0, W->press[b][i].b / 1000.0);
  size_t n = strlen(W->log);
  printf("%s\n", W->log + (n > 9000 ? n - 9000 : 0));
}
World* gKeep;

// The world runs up to 'settled' once to see whether it is on or off then, and again with one more hold of BOOT.
std::string endsWell(uint64_t settled) {
  W->end = W->healthyFrom = settled;
  memcpy(gKeep, W, sizeof(World));
  runWorld();
  int s = W->state;
  if (s != RUNNING && s != OFF) return "neither on nor off in the end";
  memcpy(W, gKeep, sizeof(World));
  press(BOOT, settled, s == RUNNING ? 2300 : 1300);
  W->end = settled + 40000;
  runWorld();
  if (W->trouble || W->watchdogs) return "trouble";
  if (s == RUNNING && W->state != OFF) return "a hold of 2.3 s did not switch it off";
  if (s == OFF && W->state != RUNNING) return "a hold of 1.3 s did not switch it on";
  return "";
}

void presses(int n) {
  int ons = 0, offs = 0;
  for (int i = 0; i < n; i++) {
    fresh(~0ull);
    W->wifi = chance(75);
    W->phone = chance(66);
    W->shutdownMs = between(0, 2900);
    W->wifiAfter = between(500, 6500);
    W->linkAfter = W->wifiAfter + between(0, 5000);
    uint64_t t = between(200, 25000);
    bootPresses(t, between(1, 25));
    std::string why = endsWell(t + 40000);
    for (int h = 1; h < W->nHistory && why.empty(); h++) {                    // on and off only after a hold that is long enough
      int from = W->history[h - 1].s, to = W->history[h].s;
      uint64_t at = W->history[h].t, need = to == STARTING ? 990 : 1900, back = to == STARTING ? 3600 : 16500;
      bool held = false;
      for (int b = 0; b < W->presses[BOOT]; b++) {
        uint64_t a = W->press[BOOT][b].a, e = W->press[BOOT][b].b;
        for (int q = b + 1; q < W->presses[BOOT] && W->press[BOOT][q].a - e <= 100; q++) e = W->press[BOOT][q].b;     // let go too briefly to notice
        e = std::min(e, at);
        held |= e > a && e - a >= need && e + back >= at;
      }
      if (from == OFF && to == STARTING) { ons++; if (!held) why = "switched itself on"; }
      if (from != OFF && from != OFF_UNTIL_RELEASED && to >= OFF) { offs++; if (!held) why = "switched itself off"; }
    }
    if (!why.empty()) complain("presses", i, why.c_str());
  }
  printf("  %d worlds: %d times switched on, %d times off\n", n, ons, offs);
}

void trouble(int n) {
  int kills = 0, starts = 0, flashing = 0;
  for (int i = 0; i < n; i++) {
    fresh(~0ull);
    W->wifi = chance(80);
    W->phone = chance(80);
    W->computer = chance(50);
    W->shutdownMs = between(0, 2900);
    uint64_t t = between(200, 25000), last = t;
    bootPresses(t, between(0, 12));
    int k = between(1, 14);
    for (int j = 0; j < k; j++) {
      last += chance(50) ? between(100, 9000) : between(5000, 90000);
      int what = gR() % 3;
      what == 0 ? dip(last) : what == 1 ? crash(last) : powerLoss(last);
    }
    if (chance(40)) { W->weakStarts = between(1, 6); W->weakAfter = between(0, 900); }
    if (chance(30)) { W->crashStarts = between(1, 9); W->crashAfter = between(100, 20000); }
    std::string why = endsWell(std::max(t, last) + 8 * MIN);
    if (!why.empty()) complain("trouble", i, why.c_str());
    kills += k;
    starts += W->starts;
    flashing += W->flashing;
  }
  printf("  %d worlds: %d crashes, dips and power losses, %d starts; %d times BOOT was down when the power came back and RESET had to help\n", n, kills, starts, flashing);
}

void left(int n) {
  int off = 0, playing = 0;
  double longest = 0;
  static const char* const kMessages[] = {
      "MODE:music", "MODE:music", "MODE:ai", "NP:1|0|200000|Spotify|Song A|X", "NP:1|5000|200000|Spotify|Song B|X", "NP:0|9000|200000|Spotify|Song B|X", "NP:",
      "REPLY:NOTE:Notes of a meeting", "REPLY:CHAT:An answer", "PUSH:CHAT:Something new", "NOTIF:WhatsApp|Mom|hello", "CHOICE:7|call|Asha~mobile|Ravi~home",
      "STAGE:transcribing", "PARTIAL:some words", "HEARD:a question", "ERR:did not work", "MOOD:3", "CHAT_RESET", "SAVED", "BTN:D6:tap", "BTN:D7:long", "BTN:D10:tap", "BTN:D7:down",
      "BTN:BOOT:tap", "TIME:1798370450|330|12", "LANG:en"};
  for (int i = 0; i < n; i++) {
    fresh(~0ull);
    W->wifi = chance(90);
    W->phone = chance(85);
    bool there = W->phone;
    uint64_t t = between(6000, 12000);
    for (int k = between(3, 60); k > 0; k--) {
      if (chance(45)) {
        ButtonId b = chance(15) ? BOOT : (ButtonId)between(TALK, NEXT);
        uint64_t l = b == BOOT ? (chance(80) ? between(60, 300) : between(1200, 3000)) : chance(70) ? between(60, 350) : chance(60) ? between(700, 1600) : between(2700, 6000);
        press(b, t, l);
        t += l;
      } else if (chance(85)) say(t, kMessages[gR() % (sizeof(kMessages) / sizeof(*kMessages))]);
      else phone(t, there = !there);
      t += chance(60) ? between(50, 3000) : chance(80) ? between(3000, 60000) : between(MIN, 14 * MIN);
    }
    if (there && chance(50)) phone(t, false);                                 // the owner goes, and takes the phone along
    W->quietFrom = t + 5000;
    W->end = t + 3 * H + 40 * MIN;                                            // the longest meeting, its notes, 30 min
    runWorld();
    double after = 0;
    for (int h = 0; h < W->nHistory; h++) if (W->history[h].s == OFF) after = (double)W->history[h].t - t;
    bool song = W->state == RUNNING && W->music && W->playing && W->linkUp;
    if (W->trouble || W->watchdogs) complain("left", i, "trouble");
    else if (song) playing++;                                                 // stays on for as long as the phone plays
    else if (W->state == OFF) { off++; longest = std::max(longest, after); }
    else complain("left", i, "left alone for 3 h 40 min and still not off");
  }
  printf("  %d worlds: %d switched themselves off (the last one after %.0f min), %d stay on because a song is playing\n", n, off, longest / MIN, playing);
}

// The sketch waits for a BOOT that is stuck for 3 or 10 s, not for ever, and has no boot guard and no test commands.
const char* const kNotInTheSketch[] = {"long", "stuck", "stuck_on", "start_hold", "console", "test_off", "empty", "crashes", "crash_break", "break_tap", "loose_plug"};

int scenarios(const char* only) {
  int n = 0;
  for (auto& s : kScenarios) {
    if (only && strcmp(only, s.name)) continue;
    if (!only && W->sketch && std::any_of(std::begin(kNotInTheSketch), std::end(kNotInTheSketch), [&](const char* x) { return !strcmp(x, s.name); })) continue;
    W->verbose = only != nullptr;
    s.setup();
    runWorld();
    gBadWorld = false;
    s.check();
    want(!W->trouble, "trouble, see '!!'");
    want(W->watchdogs == W->hangs, "the watchdog restarted it %u times, it hung %u times", W->watchdogs, W->hangs);
    printf("  %-4s %-13s %s\n", gBadWorld ? "FAIL" : "ok", s.name, s.about);
    if (only || (gBadWorld && gFailures < 3)) printf("%s\n", W->log);
    gFailures += gBadWorld;
    n++;
  }
  printf("  %d scenarios\n", n);
  return n;
}
}  // namespace

int main(int argc, char** argv) {
  auto shared = [] { return (World*)mmap(nullptr, sizeof(World), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0); };
  W = shared();
  gKeep = shared();
  W->sketch = strstr(argv[0], "sketch");
  std::string mode = argc > 1 ? argv[1] : "scenarios";
  if (argc > 3) gR.seed(atoi(argv[2]));
  int n = argc > 3 ? atoi(argv[3]) : 100;
  if (mode == "scenarios") scenarios(nullptr);
  else if (mode == "show") scenarios(argc > 2 ? argv[2] : "hold");
  else if (mode == "presses") presses(n);
  else if (mode == "trouble") trouble(n);
  else if (mode == "left") left(n);
  if (gFailures) printf("%s: %d FAILURES\n", mode.c_str(), gFailures);
  else printf("%s: ok\n", mode.c_str());
  return gFailures ? 1 : 0;
}
