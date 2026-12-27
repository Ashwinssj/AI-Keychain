// The real screens. ui.cpp on the original library and ui.cpp on the new driver get the same calls at the same
// virtual time, the same random numbers and the same answers from the other modules. After every single step all
// that can be seen from outside must be equal: every displayed frame and its time, every frame mirrored to the
// phone, contrast, on/off, the panel's registers, the frame buffer - and the glass must show each frame.
// Then ui.cpp on the new driver alone, with what the bus really costs and with faults on the wire.
//   test_screens ui_original.so ui_new.so <seed> <random steps> <steps with faults> [show]
#include <unistd.h>

#include <map>
#include <set>

#include "bus.h"

namespace {

constexpr uint32_t kHealUs = 2100000;               // well after the repair times of test_faults
constexpr uint32_t kCallLimitUs = 180000;

struct Frame { uint64_t at; uint8_t pixels[1024]; };
struct Event { uint64_t at; uint8_t what, value; };

// ui.cpp keeps its state in static variables, so every test needs its own copy of the library.
const UiApi* freshUi(const char* file) {
  std::string copy = std::string(file) + ".XXXXXX";
  int to = mkstemp(&copy[0]);
  FILE *in = fopen(file, "rb"), *out = to < 0 ? nullptr : fdopen(to, "wb");
  if (!in || !out) { perror(file); exit(2); }
  char part[65536];
  while (size_t n = fread(part, 1, sizeof(part), in)) if (fwrite(part, 1, n, out) != n) { perror("copy"); exit(2); }
  fclose(in);
  fclose(out);
  const UiApi* api = loadUi(openSide(copy.c_str()));
  unlink(copy.c_str());
  return api;
}

struct Side : Bus {
  const char* name;
  const UiApi* ui;
  bool lockstep;                                    // every display() takes the same time on both sides
  Random pace{4711};
  std::vector<Frame> frames, mirror;
  std::vector<Event> events;
  uint8_t level = 0xFF;                             // what ui.cpp asked for
  bool on = true;
  uint64_t began = 0, clean = 0;                    // clean: the last fault is over
  uint32_t longestCall = 0;
  long displays = 0, checked = 0, lostOff = 0;

  Side(const char* n, const char* file, const World* w, bool together) : name(n), ui(freshUi(file)), lockstep(together) {
    freeOfCharge = together;
    hz = 400000;
    random = Random(99);
    dip();
    ui->attach(this, w);
  }
  uint32_t ms() const { return (uint32_t)(now / 1000); }

  void calling() override { began = now; }
  void took() { longestCall = std::max<uint32_t>(longestCall, now - began); }
  void displayed(const uint8_t* buffer) override {
    took();
    displays++;
    if (lockstep || frames.empty()) frames.emplace_back();
    frames.back().at = now;
    memcpy(frames.back().pixels, buffer, 1024);
    now += lockstep ? pace.in(1, 30) * 1000 : 1000; // drawing takes a moment too (crtCollapse() waits for the clock)
    if (clean && now <= clean + kHealUs) return;    // may still be wrong: a fault was here
    checked++;
    if (panel.lit() == on && !on && !lockstep) return;     // dark: memory and registers don't show, switching on renews them
    if (!panel.shows(buffer)) fail("%s at %.3f s: the glass doesn't show the frame", name, now / 1e6);
    if (panel.r.contrast != level) fail("%s at %.3f s: contrast %02X instead of %02X", name, now / 1e6, panel.r.contrast, level);
    if (panel.lit() != on) fail("%s at %.3f s: the panel is %s", name, now / 1e6, on ? "dark" : "lit");
  }
  void contrast(uint8_t v) override { took(); level = v; events.push_back({now, 'c', v}); }
  void command(uint8_t c) override {
    took();
    on = c == 0xAF;
    events.push_back({now, 'p', c});
    if (panel.r.on == c) return;
    bool outage = false;                            // at any moment of this call: it can end during the last try
    for (const Fault& f : faults) outage |= f.from <= now && f.to > began;
    if (outage) lostOff += !on;                     // nothing is drawn any more, so nothing repairs it: known
    else fail("%s at %.3f s: %02X didn't reach the panel", name, now / 1e6, c);
  }
  void mirrored(const uint8_t* buffer) override {
    if (!lockstep) return;
    mirror.emplace_back();
    mirror.back().at = now;
    memcpy(mirror.back().pixels, buffer, 1024);
  }
};

struct Rig {
  World world;
  std::vector<Side*> sides;                         // both, or only the new driver
  Random r;                                         // the test's own choices
  int screens = 0;                                  // values of enum Screen, found by tour()
  std::map<std::string, int> number;                // ... by name
  long steps = 0, frames = 0, mirrored = 0, events = 0;
  std::set<uint64_t> pictures;
  std::map<std::string, long> byScreen;
  bool show = false;

  explicit Rig(uint64_t seed) : r(seed) {}
  Side& first() { return *sides[0]; }
  const UiApi* ui() { return sides[0]->ui; }

  template <class F> void step(const char* what, F f) {
    if (gFailures) return;                          // the first difference is the interesting one
    steps++;
    for (Side* s : sides) f(s->ui);
    count();
    if (sides.size() == 2) compare(what);
    if (sides.size() == 2) for (Side* s : sides) { s->frames.clear(); s->mirror.clear(); }
    for (Side* s : sides) s->events.clear();
  }
  void count() {
    Side& a = first();
    byScreen[a.ui->screenName()] += a.frames.size();
    frames += a.frames.size();
    mirrored += a.mirror.size();
    events += a.events.size();
    if (!a.lockstep) return;
    for (const Frame& f : a.frames) {
      uint64_t h = 1469598103934665603ull;
      for (uint8_t b : f.pixels) h = (h ^ b) * 1099511628211ull;
      pictures.insert(h);
    }
  }
  bool same(const char* what, const std::vector<Frame>& a, const std::vector<Frame>& b) {
    if (a.size() != b.size()) { fail("%s: %zu / %zu frames", what, a.size(), b.size()); return false; }
    for (size_t i = 0; i < a.size(); i++) {
      if (a[i].at != b[i].at) { fail("%s: frame %zu at %.3f / %.3f s", what, i, a[i].at / 1e6, b[i].at / 1e6); return false; }
      if (memcmp(a[i].pixels, b[i].pixels, 1024)) {
        fail("%s: frame %zu of %zu at %.3f s differs", what, i, a.size(), a[i].at / 1e6);
        printf("    1 = only the original, 2 = only the new driver\n");
        printBuffer(a[i].pixels, b[i].pixels);
        return false;
      }
    }
    return true;
  }
  void compare(const char* what) {
    Side &a = *sides[0], &b = *sides[1];
    std::string where = std::string(what) + " on " + a.ui->screenName();
    what = where.c_str();
    if (!same(what, a.frames, b.frames) || !same(what, a.mirror, b.mirror)) return;
    bool eq = a.events.size() == b.events.size();
    for (size_t i = 0; eq && i < a.events.size(); i++) eq = !memcmp(&a.events[i].what, &b.events[i].what, 2) && a.events[i].at == b.events[i].at;
    if (!eq) fail("%s: contrast or on/off commands differ", what);
    if (a.now != b.now) fail("%s: took until %.3f / %.3f s", what, a.now / 1e6, b.now / 1e6);
    if (a.random.s != b.random.s) fail("%s: a different number of random numbers", what);
    // begin() leaves Adafruit's logo in the original's buffer. Never shown: every screen clears the buffer first.
    if (steps > 1 && memcmp(a.ui->buffer(), b.ui->buffer(), 1024)) fail("%s: the frame buffers differ", what);
    if (!sameRegisters(a.panel, b.panel, true)) fail("%s: the panels' registers differ", what);
    const UiApi *u = a.ui, *v = b.ui;
    if (u->screen() != v->screen() || u->panelOn() != v->panelOn() || u->notifyShowing() != v->notifyShowing() || u->hasReply() != v->hasReply() ||
        u->musicPlaying() != v->musicPlaying() || u->mood() != v->mood())
      fail("%s: the screens' own state differs", what);
  }

  void wait(uint32_t ms) { for (Side* s : sides) s->wait(ms); }
  void run(int ms) {                                // the main loop
    uint64_t end = first().now + ms * 1000ull;
    while (first().now < end && !gFailures) {
      world.level = r.chance(30) ? r.in(0, 100) : world.level;
      uint32_t now = first().ms();
      step("frame", [&](const UiApi* u) { u->frame(now); });
      wait(r.in(1, 9));
    }
  }
  void section(const char* name) {
    if (!show || first().frames.size()) return;
    printf("--- %s\n", name);
    printBuffer(ui()->buffer());
  }
};

// ---- what is on the screens ----
const char* const kBoot[] = {"Starting", "Microphone", "Joining Wi-Fi", "Finding phone", "Connected!", "Phone offline", "No Wi-Fi"};
const char* const kToasts[] = {"Phone connected", "Phone server offline", "No Wi-Fi", "Hold D7 while you talk", "Too short - nothing saved", "Calling...",
                               "Turning off soon tap to stay on", "Link lost - notes saved so far", "Top", "", "Averyveryverylongwordwithoutanyspace",
                               "Reconnected - still recording", "Hold D6 to finish"};
const char* const kHolds[] = {"power off", "notes", "discard", "chat", "music mode", "new topic"};
const char* const kStages[] = {"transcribing", "notes", "thinking", "Listening", "Searching the web..."};
const char* const kNames[] = {"Mom", "Dad", "Aishwarya R", "Dr. Venkataraman Subramaniam", "Christopher Bartholomew-Montgomery Jr", "", "Ten letter", "Eleven lett"};
const char* const kSubs[] = {"mobile +91 98765 43210", "home", "", "work, the long one at the bank"};
const char* const kLong =
    "Meeting notes\n- Budget for the next quarter was agreed at 12,500, the final sheet follows on Monday\n- Ravi writes the test plan"
    " until Wednesday and sends it to everybody\n- The new display driver sends only the rows that changed\n\nOpen questions\n1. Who"
    " orders the batteries?\n2. Can the case be printed in one piece, or does Donaudampfschifffahrtselektrizitaetenhauptbetriebswerk"
    " need two?\n\nNext meeting: Thursday 10:30, same room. Bring the prototypes, the measuring sheet and the list of open orders."
    " Everybody who cannot come writes a short message before noon.";
const char* const kChat = "The capital of Australia is Canberra, not Sydney. It was chosen in 1908 as a compromise between Sydney and Melbourne.";

std::string randomText(Random& r, int longest) {
  std::string s;
  int n = r.chance(10) ? 0 : r.in(1, longest);
  while ((int)s.size() < n) {
    for (int k = r.chance(6) ? r.in(15, 40) : r.in(1, 9); k--;) s += r.chance(2) ? (char)r.in(1, 255) : (char)r.in('!', '~');
    s += r.chance(8) ? '\n' : ' ';
  }
  s.resize(n);
  return s;
}
void randomArt(Rig& t) {
  int kind = t.r.in(0, 2);
  for (int i = 0; i < 512; i++) t.world.art[i] = kind == 0 ? t.r.next() : kind == 1 ? ((i / 8) & 4 ? 0xF0 : 0x0F) : 0xFF >> (i % 8);
}

// Every screen and overlay in turn, a few virtual seconds each.
const ClaudeWorld::Row kRows[] = {
    {'-', false, "Fix the printer", "ardino 5m ago"}, {'o', true, "Write the letter to the landlord about", "documents 1d ago"},
    {'b', false, "3D casing design", "ardino now"}, {'r', false, "", ""}, {'a', true, "x", "a"}, {'q', false, "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW", "WWWWWWWWWWWWWWWWWWWWW"},
    {'?', true, "Mark the program doesn't know", "home 12h ago"}, {'-', false, "The eighth", "tmp 30d ago"}};

// The sessions on the laptop: without it, an empty list, every length of it, every mark, an answer, a command to confirm.
void claudePages(Rig& t) {
  ClaudeWorld& c = t.world.claude;
  auto show = [&](const char* screen, int ms) {
    int number = t.number[screen];
    if (!number) { fail("there is no screen %s", screen); return; }
    t.step(screen, [&](const UiApi* u) { u->setScreen(number); });
    t.run(ms);
    t.section(screen);
  };
  for (const char* screen : {"CLAUDE", "CLAUDE_ONE", "CLAUDE_ASK"}) show(screen, 1500);      // no laptop
  c.on = true;
  show("CLAUDE", 1500);                             // connected, no list yet
  c.listed = true;
  show("CLAUDE", 1500);                             // no sessions
  for (int i = 0; i < 8; i++) c.list[i] = kRows[i];
  for (c.count = 1; c.count <= 8; c.count++)
    for (c.at = 0; c.at < c.count; c.at++) show("CLAUDE", c.count == 8 ? 6000 : 300);        // long titles scroll
  c.count = 8;
  c.at = 3;
  for (const auto& row : kRows) {
    c.one = row;
    c.loaded = false;
    show("CLAUDE_ONE", 2000);                       // opening
    c.loaded = true;
    c.since = t.first().ms() - 65000;
    for (const char* doing : {"", "Reading ui.cpp", "Needs you on laptop!!"}) { c.activity = doing; show("CLAUDE_ONE", 2500); }
    for (const char* text : {"", "Done.", kChat, kLong}) {
      c.answer = text;
      for (c.page = 0; c.page < 9; c.page++) show("CLAUDE_ONE", c.page == 1 ? 1200 : 200);
    }
    c.page = 0;
  }
  std::string full;
  while (full.size() < 1100) full += "All work and no play makes the display a dull driver. ";
  full.resize(1100);
  for (const char* words : {"", "Yes.", "please run the tests again and tell me which ones fail", full.c_str()}) {
    c.words = words;
    t.step("setClaudeCard", [](const UiApi* u) { u->setClaudeCard(90000); });
    show("CLAUDE_ASK", 1500);
    for (int page = 0; page < 30; page++) { t.step("claudeMore", [](const UiApi* u) { u->claudeMore(); }); t.run(page < 2 ? 1000 : 120); }
    t.step("claudeHint", [](const UiApi* u) { u->claudeHint("Tap D7, don't hold it"); });
    t.run(2500);
    t.step("toast", [](const UiApi* u) { u->toast("Phone connected", 1, 1300); });      // not over the words
    t.run(1500);
  }
  c.talking = true;                                 // the recording page and the waiting page for a command
  show("CHAT_REC", 3000);
  show("THINKING", 3000);
  c.talking = false;
  t.step("notifySecret", [](const UiApi* u) { u->notifySecret("Claude", "Fix the printer", "All twelve tests pass now,\nand the printer prints again"); });
  show("HOME", 6500);
  c = ClaudeWorld();
}

void tour(Rig& t) {
  World& w = t.world;
  t.step("begin", [](const UiApi* u) { u->begin(); });
  for (int pct = 0; pct <= 100; pct += 4) {
    t.step("bootStep", [&](const UiApi* u) { u->bootStep(kBoot[pct / 16], pct); });
    t.run(40);
  }
  t.section("boot");
  t.step("startEyes", [](const UiApi* u) { u->startEyes(); u->setScreen(1); });
  t.run(5000);                                      // "no wifi"
  t.section("home, no wifi");
  w.wifi = true;
  t.run(4000);                                      // "phone offline"
  w.link = true;
  t.run(8000);

  for (int announce = 0; announce < 2; announce++)
    for (int m = 0; m < 7; m++) {
      t.step("setMood", [&](const UiApi* u) { u->setMood(m, announce); });
      t.run(4500);
      if (announce) t.section("mood");
    }
  for (int screen : {1, 4})
    for (int react = 0; react < 4; react++) {
      t.step("react", [&](const UiApi* u) { u->setScreen(screen); u->react(react, 1500); });
      t.run(3000);
    }

  // every value of enum Screen, bare, then with every overlay
  int& screens = t.screens;
  for (;; screens++) {
    t.step("setScreen", [&](const UiApi* u) { u->setScreen(screens); });
    if (!strcmp(t.ui()->screenName(), "?") || gFailures) break;
    t.number[t.ui()->screenName()] = screens;
    t.run(3000);
    for (bool h24 : {true, false}) { w.timeKnown = true; w.h24 = h24; w.time0 = h24 ? 1798329590 : 1798372795; t.run(3000); }
    t.section(t.ui()->screenName());
    w.timeKnown = false;
    for (int icon = 0; icon < 7; icon++) {
      t.step("toast", [&](const UiApi* u) { u->toast(kToasts[(screens + icon) % 13], icon, 700); });
      t.run(900);
    }
    for (int held = 0; held <= 1300; held += 100) {
      t.step("setHold", [&](const UiApi* u) { u->setHold(kHolds[screens % 6], held, 1000); });
      t.run(60);
    }
    t.section("hold");
    t.step("clearHold", [](const UiApi* u) { u->clearHold(); });
    t.step("notify", [](const UiApi* u) { u->notify("WhatsApp", "Priya", "Are you coming at eight? We have already ordered, bring drinks"); });
    t.run(6300);
    t.step("notify", [](const UiApi* u) { u->notify("Call", "Mom", "mobile"); });
    t.run(1500);
    t.section("call");
    t.step("dismissNotify", [](const UiApi* u) { u->dismissNotify(); });
    t.run(200);
  }
  t.step("setScreen", [](const UiApi* u) { u->setScreen(1); });
  if (screens < 15) fail("only %d screens", screens);

  claudePages(t);

  // status card
  t.step("info", [](const UiApi* u) { u->setScreen(2); });
  for (int rssi : {-40, -60, -70, -90})
    for (int battery : {-1, 0, 7, 50, 100}) {
      w.rssi = rssi;
      w.batteryPct = battery;
      w.batteryV = 3.3f + battery / 120.0f;
      w.wifi = battery != 7;
      w.link = battery != 50;
      w.preferred = battery == 100 ? "HomeNet" : "";
      t.step("setMusicMode", [&](const UiApi* u) { u->setMusicMode(rssi == -60); u->setLanguage(rssi == -70 ? "hi" : "en"); });
      t.run(300);
    }
  t.section("info");
  w.wifi = w.link = true;

  // notes and chat, all pages, twice around
  for (const char* text : {kLong, kChat, "Ok.", "", "\n\n\n", "x"})
    for (int chat = 0; chat < 2; chat++)
      for (const char* language : {"en", "hi"}) {
        t.step("setReply", [&](const UiApi* u) { u->setLanguage(language); u->setChatTurns(chat ? 12 : 0); u->setReply(text, chat); u->setScreen(chat ? 6 : 5); });
        t.run(300);
        for (int page = 0; page < 12; page++) {
          t.step("nextPage", [](const UiApi* u) { u->nextPage(); });
          t.run(page < 4 ? 500 : 120);              // some turned while still scrolling
        }
        t.step("setSaved", [](const UiApi* u) { u->setSaved(true); });
        t.run(200);
        if (text == kLong) t.section(chat ? "chat" : "notes");
      }
  std::string full;
  while (full.size() < 1200) full += "All work and no play makes the display a dull driver. ";
  t.step("setReply", [&](const UiApi* u) { u->setReply(full.c_str(), false); u->setScreen(5); });
  for (int page = 0; page < 26; page++) { t.step("nextPage", [](const UiApi* u) { u->nextPage(); }); t.run(250); }
  t.step("clearReply", [](const UiApi* u) { u->clearReply(); u->setLanguage("mr"); });
  t.run(300);
  for (const char* name : {"Mimo", "Jarvis the 2nd", "", "Al"}) {       // the idle chat screen
    t.step("setAiName", [&](const UiApi* u) { u->setAiName(name); u->setScreen(6); });
    t.run(1500);
  }
  t.section("chat, idle");

  // recording: times, pause, meter, live words
  for (int chat = 0; chat < 2; chat++) {
    t.step("rec", [&](const UiApi* u) { u->setScreen(chat ? 7 : 3); });
    for (uint32_t s : {0u, 9u, 59u, 60u, 754u, 3599u, 3600u, 45296u})
      for (int paused = 0; paused < 2; paused++) {
        t.step("setRecording", [&](const UiApi* u) { u->setRecording(chat, paused, s * 1000 + 400); });
        t.run(400);
      }
    std::string live;
    for (const char* word : {"so", "the", "first", "thing", "is", "the", "budget", "for", "Donaudampfschifffahrtsgesellschaft", "and", "then", "we", "talk",
                             "about", "the", "plan", "for", "the", "whole", "next", "year", "including", "holidays", "Llanfairpwllgwyngyllgogerychwyrndrobwll"}) {
      live += live.empty() ? word : std::string(" ") + word;
      t.step("setLiveText", [&](const UiApi* u) { u->setLiveText(live.c_str()); });
      t.run(220);
    }
    t.section("recording");
    t.step("setLiveText", [](const UiApi* u) { u->setLiveText(nullptr); });
    t.run(200);
  }

  // thinking
  t.step("thinking", [](const UiApi* u) { u->setScreen(4); });
  for (const char* stage : kStages) { t.step("setStage", [&](const UiApi* u) { u->setStage(stage); }); t.run(2000); }
  for (const char* heard : {"hello", "what is the weather going to be like in Pune tomorrow afternoon"}) {
    t.step("setHeard", [&](const UiApi* u) { u->setHeard(heard); });
    t.run(heard[5] ? 10000 : 1500);
  }
  t.section("thinking");

  // sleep: dim, eyes closed, and awake again
  t.step("sleep", [](const UiApi* u) { u->setSleeping(true); u->setScreen(8); });
  t.run(8000);
  t.section("sleep");
  t.step("wake", [](const UiApi* u) { u->setSleeping(false); u->setScreen(1); });
  t.run(3000);

  // music: nothing playing, record, covers and their wipe, long titles, live stream, buttons, pause
  t.step("music", [](const UiApi* u) { u->setMusic(false, false, 0, 0, "", "", ""); u->setScreen(9); });
  t.run(2500);
  t.section("music, nothing playing");
  struct Song { const char *app, *title, *artist; uint32_t at, length; int art; };
  const Song songs[] = {{"Spotify", "Yellow", "Coldplay", 0, 267000, 0},
                        {"Spotify", "Tum Hi Ho (From \"Aashiqui 2\")", "Mithoon & Arijit Singh", 60000, 262000, 1},
                        {"YouTube Music", "Interstellar Main Theme - Extended", "", 3599000, 7260000, 2},
                        {"Radio", "News", "BBC World Service", 0, 0, 0},
                        {"Spotify", "A", "B", 180500, 181000, 1}};
  for (const Song& s : songs) {
    if (s.art) randomArt(t);
    w.hasArt = s.art;
    w.artVersion++;
    t.step("setMusic", [&](const UiApi* u) { u->setMusic(true, true, s.at, s.length, s.app, s.title, s.artist); });
    t.run(7000);
    t.section("music");
    for (int button : {0, 1, 2, 1}) { t.step("musicButton", [&](const UiApi* u) { u->musicButton(button); }); t.run(1300); }
    if (s.art == 2) { randomArt(t); w.artVersion++; t.run(250); randomArt(t); w.artVersion++; t.run(700); }   // a new cover during the wipe
  }

  // whom to call
  for (int n : {1, 2, 3, 4, 5, 0}) {
    const char *names[5], *subs[5];
    for (int i = 0; i < 5; i++) { names[i] = kNames[(n * 3 + i) % 8]; subs[i] = kSubs[(n + i) % 4]; }
    t.step("setChoice", [&](const UiApi* u) { u->setChoice("call", n, names, subs, n == 3 ? 0 : 3000); u->setScreen(10); });
    for (int i = 0; i <= n; i++) { t.step("setChoiceIndex", [&](const UiApi* u) { u->setChoiceIndex(i); }); t.run(900); }
    if (n == 2) t.section("choice");
  }

  // the panel: off and on again, the old-TV effects from every screen, switching the keychain off and on
  t.step("setScreen", [](const UiApi* u) { u->setScreen(1); });
  for (int i = 0; i < 3; i++) {
    t.step("setPanel", [](const UiApi* u) { u->setPanel(false); });
    t.run(i * 2500 + 300);
    t.step("setPanel", [](const UiApi* u) { u->setPanel(true); });
    t.run(1000);
  }
  for (int s = 1; s < screens; s++) {
    t.step("setScreen", [&](const UiApi* u) { u->setScreen(s); });
    t.run(400);
    t.step("screenOffEffect", [](const UiApi* u) { u->screenOffEffect(); u->screenOffEffect(); });
    t.run(700);
    t.step("setPanel", [](const UiApi* u) { u->setPanel(true); });
    t.run(400);
  }
  for (const char* title : {"Power off", "Battery empty"}) {
    t.step("powerOffScreen", [&](const UiApi* u) { u->powerOffScreen(title); });
    t.run(1500);
    t.step("powerOnSplash", [](const UiApi* u) { u->powerOnSplash(); });
    t.section("power on");
    t.run(500);
    for (int pct : {8, 25, 60, 100}) { t.step("bootStep", [&](const UiApi* u) { u->bootStep("Starting", pct); }); t.run(100); }
  }
}

// One random thing that can happen to the screens.
void act(Rig& t) {
  Random& r = t.r;
  World& w = t.world;
  switch (r.in(0, 29)) {
    case 0: case 1: case 2: case 3: { int s = r.in(1, t.screens - 1); t.step("setScreen", [&](const UiApi* u) { u->setScreen(s); }); break; }
    case 4: { std::string s = r.chance(50) ? r.of(kToasts) : randomText(r, 60); int icon = r.in(0, 6), ms = r.in(100, 3000);
      t.step("toast", [&](const UiApi* u) { u->toast(s.c_str(), icon, ms); }); break; }
    case 5: { const char* s = r.of(kHolds); int held = r.in(0, 1500), of = r.of({0, 700, 1000, 3000}); t.step("setHold", [&](const UiApi* u) { u->setHold(s, held, of); }); break; }
    case 6: t.step("clearHold", [](const UiApi* u) { u->clearHold(); }); break;
    case 7: { std::string app = r.chance(30) ? "Call" : randomText(r, 20), title = randomText(r, 60), text = randomText(r, 160);
      t.step("notify", [&](const UiApi* u) { u->notify(app.c_str(), title.c_str(), text.c_str()); }); break; }
    case 8: t.step("dismissNotify", [](const UiApi* u) { u->dismissNotify(); }); break;
    case 9: { int m = r.in(0, 255); bool say = r.chance(50); t.step("setMood", [&](const UiApi* u) { u->setMood(m, say); }); break; }
    case 10: { int k = r.in(0, 3), ms = r.in(0, 2500); t.step("react", [&](const UiApi* u) { u->react(k, ms); }); break; }
    case 11: { bool s = r.chance(50); t.step("setSleeping", [&](const UiApi* u) { u->setSleeping(s); }); break; }
    case 12: { std::string s = randomText(r, r.chance(20) ? 1300 : 300); bool chat = r.chance(50); t.step("setReply", [&](const UiApi* u) { u->setReply(s.c_str(), chat); }); break; }
    case 13: case 14: t.step("nextPage", [](const UiApi* u) { u->nextPage(); }); break;
    case 15: { bool s = r.chance(50); int n = r.in(0, 65535); t.step("setSaved", [&](const UiApi* u) { u->setSaved(s); u->setChatTurns(n); }); break; }
    case 16: { bool c = r.chance(50), p = r.chance(30); uint32_t ms = r.chance(80) ? r.in(0, 400000) : r.next(); t.step("setRecording", [&](const UiApi* u) { u->setRecording(c, p, ms); }); break; }
    case 17: { std::string s = randomText(r, 230); t.step("setLiveText", [&](const UiApi* u) { u->setLiveText(s.c_str()); }); break; }
    case 18: { std::string s = r.chance(70) ? r.of(kStages) : randomText(r, 40), h = randomText(r, 250);
      t.step("setStage", [&](const UiApi* u) { u->setStage(s.c_str()); if (h.size() & 1) u->setHeard(h.c_str()); }); break; }
    case 19: case 20: { std::string app = randomText(r, 25), title = randomText(r, 80), artist = randomText(r, 80); bool active = r.chance(85), playing = r.chance(70);
      uint32_t length = r.chance(15) ? 0 : r.in(1000, 8000000), at = r.in(0, 8000000);
      if (r.chance(60)) { randomArt(t); w.hasArt = r.chance(80); w.artVersion++; }
      t.step("setMusic", [&](const UiApi* u) { u->setMusic(active, playing, at, length, app.c_str(), title.c_str(), artist.c_str()); }); break; }
    case 21: { int b = r.in(0, 2); t.step("musicButton", [&](const UiApi* u) { u->musicButton(b); }); break; }
    case 22: { int n = r.in(0, 5), ms = r.in(0, 9000), i = r.in(0, 5); std::string text[10]; const char *names[5], *subs[5];
      for (int k = 0; k < 5; k++) { names[k] = (text[k] = randomText(r, 50)).c_str(); subs[k] = (text[k + 5] = randomText(r, 40)).c_str(); }
      t.step("setChoice", [&](const UiApi* u) { u->setChoice("call", n, names, subs, ms); u->setChoiceIndex(i); }); break; }
    case 23: { bool s = r.chance(65); t.step("setPanel", [&](const UiApi* u) { u->setPanel(s); }); break; }
    case 24: if (r.chance(40)) t.step("screenOffEffect", [](const UiApi* u) { u->screenOffEffect(); }); break;
    case 25: { std::string s = randomText(r, 21); int what = r.in(0, 5);
      if (what == 0) t.step("powerOffScreen", [&](const UiApi* u) { u->powerOffScreen(s.c_str()); });
      if (what == 1) t.step("powerOnSplash", [](const UiApi* u) { u->powerOnSplash(); });
      if (what == 2) t.step("bootStep", [&](const UiApi* u) { u->bootStep(s.c_str(), s.size() * 4); });
      break; }
    case 26: { std::string s = randomText(r, 16); const char* l = r.of({"en", "hi", "mr", "", "deu"}); bool m = r.chance(50);
      t.step("setAiName", [&](const UiApi* u) { u->setAiName(s.c_str()); u->setLanguage(l); u->setMusicMode(m); }); break; }
    case 28: case 29: {
      ClaudeWorld& c = w.claude;
      static std::string keep[4];                   // the texts it points to
      if (r.chance(30)) c.on = r.chance(80), c.listed = r.chance(80), c.count = r.in(0, 8), c.at = r.in(0, 7) % (c.count ? c.count : 1);
      for (int i = 0; i < c.count; i++) if (r.chance(30)) c.list[i] = r.of(kRows);
      if (r.chance(40)) c.one = r.of(kRows), c.loaded = r.chance(70), c.page = r.in(0, 12), c.since = t.first().ms() - (r.chance(90) ? r.in(0, 9000000) : r.next());
      if (r.chance(20)) c.answer = (keep[0] = randomText(r, 600)).c_str(), c.activity = (keep[1] = randomText(r, 21)).c_str();
      if (r.chance(20)) c.words = (keep[2] = randomText(r, 1100)).c_str();
      c.talking = r.chance(20);
      break; }
    case 27:
      w.wifi = r.chance(75); w.link = w.wifi && r.chance(80); w.rssi = r.in(-95, -35); w.batteryPct = r.in(-1, 100); w.batteryV = r.in(300, 420) / 100.0f;
      w.preferred = r.of({"", "HomeNet", "A network with a long name"}); w.ssid = r.of({"HomeNet", "", "Cafe Milano Guests"});
      w.timeKnown = r.chance(80); w.h24 = r.chance(50); w.time0 = r.next();
      break;
  }
}

int together(const char* original, const char* fresh, uint64_t seed, int randomSteps, bool show) {      // returns the number of screens
  Rig t(seed);
  Side a("original", original, &t.world, true), b("new", fresh, &t.world, true);
  t.sides = {&a, &b};
  t.show = show;
  tour(t);
  long tourFrames = t.frames;
  double tourSeconds = a.now / 1e6;
  for (int i = 0; i < randomSteps && !gFailures; i++) { act(t); t.run(t.r.chance(70) ? t.r.in(0, 200) : t.r.in(0, 1500)); }
  printf("screens, seed %llu: %ld steps, %ld frames equal (tour %ld in %.0f virtual s, random walk %ld in %.0f s), %zu different pictures,"
         " %ld mirrored, %ld contrast and on/off commands\n  frames by screen:",
         (unsigned long long)seed, t.steps, t.frames, tourFrames, tourSeconds, t.frames - tourFrames, a.now / 1e6 - tourSeconds, t.pictures.size(), t.mirrored, t.events);
  for (auto& s : t.byScreen) printf(" %s %ld", s.first.c_str(), s.second);
  printf("\n  I2C: original %u writes, new %u writes; glass checked after each of %ld + %ld display() calls\n", a.writes, b.writes, a.checked, b.checked);
  if (!gFailures && (t.frames < 1000 || t.pictures.size() < 500)) fail("hardly anything was drawn");
  return t.screens;
}

// The new driver alone at real speed, on a bad day.
void withFaults(const char* fresh, uint64_t seed, int screens, int steps) {
  Rig t(seed);
  Side s("new, with faults", fresh, &t.world, false);
  t.sides = {&s};
  t.screens = screens;
  int outages = 0, dips = 0, single = 0;
  if (seed & 1) { s.faults.push_back({0, 1500000, Bus::kNoAnswer}); s.clean = 1500000; }     // plugged in late
  t.step("begin", [](const UiApi* u) { u->begin(); });
  for (int pct = 0; pct <= 100; pct += 10) { t.step("bootStep", [&](const UiApi* u) { u->bootStep("Starting", pct); }); t.run(100); }
  t.step("startEyes", [](const UiApi* u) { u->startEyes(); u->setScreen(1); });
  for (int i = 0; i < steps && !gFailures; i++) {
    if (t.r.chance(4)) {
      uint64_t from = s.now + t.r.in(0, 100000), to = from + (t.r.chance(60) ? t.r.in(1, 50) : t.r.in(50, 3000)) * 1000ull;
      s.faults.assign(1, {from, to, (Bus::How)t.r.in(0, 2)});
      s.clean = std::max(s.clean, to);
      outages++;
    }
    if (t.r.chance(2)) { s.dip(); s.clean = std::max(s.clean, s.now); dips++; }
    if (t.r.chance(2) && s.failAt < 0) { s.failAt = 0; s.failHow = (Bus::How)t.r.in(0, 2); s.clean = std::max(s.clean, s.now + 100000); single++; }
    act(t);
    t.run(t.r.chance(60) ? t.r.in(0, 300) : t.r.in(0, 3000));
    if (s.failAt >= 0) s.clean = std::max(s.clean, s.now + 100000);     // hasn't happened yet: nothing was sent
  }
  printf("screens with faults, seed %llu: %d outages, %d voltage dips, %d lost writes in %.0f virtual s; %ld of %ld display() calls more than %.1f s"
         " after a fault, all right; longest call %.1f ms; \"off\" lost in an outage %ld times\n",
         (unsigned long long)seed, outages, dips, single, s.now / 1e6, s.checked, s.displays, kHealUs / 1e6, s.longestCall / 1000.0, s.lostOff);
  if (s.longestCall > kCallLimitUs) fail("a call blocked for %.1f ms", s.longestCall / 1000.0);
  if (!gFailures && s.checked < s.displays / 4) fail("too little was checked");
}

// The effects that show frames as fast as the display takes them: how long do they last with either driver?
void durations(const char* original, const char* fresh) {
  printf("with real bus times (400 kHz):");
  for (const char* file : {original, fresh}) {
    Rig t(5);
    t.world.wifi = t.world.link = true;
    Side s(file == original ? "original" : "new", file, &t.world, false);
    t.sides = {&s};
    t.step("begin", [](const UiApi* u) { u->begin(); u->startEyes(); u->setScreen(1); });
    t.run(2000);
    auto timed = [&](const char* what, void (*f)(const UiApi*)) {
      uint64_t from = s.now;
      long frames = s.displays;
      t.step(what, f);
      printf(" %s %.0f ms (%ld frames)", what, (s.now - from) / 1000.0, s.displays - frames);
    };
    printf("\n  %-9s", s.name);
    timed("screenOffEffect", [](const UiApi* u) { u->screenOffEffect(); });
    timed("powerOnSplash", [](const UiApi* u) { u->powerOnSplash(); });
    timed("powerOffScreen", [](const UiApi* u) { u->powerOffScreen("Power off"); });
    t.step("setPanel", [](const UiApi* u) { u->setPanel(true); });
    uint64_t from = s.now;
    long before = s.displays;
    uint32_t bytes = s.panel.bytes;
    t.run(10000);
    printf(" eyes %.1f frames a second, %.0f bytes each", (s.displays - before) * 1e6 / (s.now - from), (double)(s.panel.bytes - bytes) / (s.displays - before));
  }
  printf("\n");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 6) return 2;
  uint64_t seed = strtoull(argv[3], nullptr, 0);
  int screens = together(argv[1], argv[2], seed, atoi(argv[4]), argc > 6);
  if (!gFailures) withFaults(argv[2], seed, screens, atoi(argv[5]));
  if (!gFailures) durations(argv[1], argv[2]);
  return finish("screens");
}
