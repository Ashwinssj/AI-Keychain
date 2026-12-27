// The app (app.cpp, ui.cpp, wallclock.cpp, buttons.h) as the main loop runs it, with a person who presses buttons and a
// phone that sends messages. Virtual time: an hour takes a second. What is checked is what the glass shows.
//   tests popups|openings|untouched|rests|buttons|claude|guards <app.so>      tests same <app_arduino.so> <app_native.so> <seed> <steps>
#include <unistd.h>

#include "app_api.h"
#include "bus.h"
#include "glcdfont.c"
#include "laptop.h"

namespace {

enum Pin { kTalk = 21, kSave = 20, kNext = 10, kBoot = 9 };

// The app keeps its state in static variables: every keychain needs its own copy of the library.
const AppApi* freshApp(const char* file) {
  std::string copy = std::string(file) + ".XXXXXX";
  int to = mkstemp(&copy[0]);
  FILE *in = fopen(file, "rb"), *out = to < 0 ? nullptr : fdopen(to, "wb");
  if (!in || !out) { perror(file); exit(2); }
  char part[65536];
  while (size_t n = fread(part, 1, sizeof(part), in)) if (fwrite(part, 1, n, out) != n) { perror("copy"); exit(2); }
  fclose(in);
  fclose(out);
  void* lib = openSide(copy.c_str());
  unlink(copy.c_str());
  return ((const AppApi* (*)())dlsym(lib, "appApi"))();
}

struct Keychain : Bus {
  const AppApi* app;
  AppWorld w;
  uint8_t picture[1024] = {};                       // the last one drawn
  uint32_t passUs = 150;                            // what a pass of the main loop costs, without messages and display
  bool off = false;
  long pictures = 0;
  uint64_t seen = 14695981039346656037ull;          // of all pictures and their times
  std::vector<std::array<uint8_t, 1024>>* film = nullptr;
  Laptop* laptop = nullptr;
  long mirrored_ = 0, secrets = 0;                  // pictures for the phone app; how many of them show something of Claude's
  bool secret = false;                              // this does, although the page has no such name: the test knows it

  explicit Keychain(const char* file, bool lockstep = false, double startedAt = 0) : app(freshApp(file)) {
    now = (uint64_t)(startedAt * 1e6);              // seconds since the chip started
    hz = 400000;
    freeOfCharge = lockstep;
    random = Random(99);
    dip();
    w.wifi = w.link = true;
    app->attach(this, &w);
    app->uiBegin();
    app->startEyes();
    app->begin();
  }
  void displayed(const uint8_t* b) override {
    pictures++;
    memcpy(picture, b, 1024);
    now += 1000;                                    // drawing takes a moment too (crtCollapse() waits for the clock)
    if (!panel.shows(b)) fail("the glass doesn't show the picture");
    if (film) { film->emplace_back(); memcpy(film->back().data(), b, 1024); }
    for (int i = -1; i < 1024; i++) seen = (seen ^ (i < 0 ? now : b[i])) * 1099511628211ull;
  }
  void mirrored(const uint8_t*) override {
    mirrored_++;
    secrets += secret || !strncmp(app->screenName(), "CLAUDE", 6);
  }
  void run(double seconds) {
    for (uint64_t end = now + (uint64_t)(seconds * 1e6); now < end && !off;) {
      try { app->pass(); } catch (int) { off = true; }
      if (laptop) laptop->serve(w);
      now += passUs;
      wait(1);
    }
  }
  void press(int pin, double seconds = 0.1) { w.down[pin] = true; run(seconds); w.down[pin] = false; run(0.06); }
  void says(const char* message) { w.in.push_back(message); }
  bool dark() const { return !panel.lit(); }
  bool lit(int x, int y) const { return picture[x + (y >> 3) * 128] >> (y & 7) & 1; }
  bool popup() const {                              // on the glass: its lower edge is a line across the screen
    if (dark()) return false;
    for (int x = 0; x < 128; x++) if (!lit(x, 42)) return false;
    return true;
  }
  std::string letters(int x, int y, int n, bool inverse = false) const {      // the letters on the glass
    std::string out;
    for (; n--; x += 6) {
      uint8_t cell[5];
      for (int c = 0; c < 5; c++) { cell[c] = 0; for (int r = 0; r < 7; r++) cell[c] |= (lit(x + c, y + r) != inverse) << r; }
      char is = '?';
      for (int c = ' '; c <= '~' && is == '?'; c++) {
        bool same = true;
        for (int i = 0; i < 5; i++) same = same && (font[c * 5 + i] & 0x7F) == cell[i];
        if (same) is = c;
      }
      out += is;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
  }
  void at(uint32_t phase) { now = now / 1000 * 1000 + 1000 + phase; }      // so many microseconds into a millisecond
};

const char* const kPopup = "NOTIF:WhatsApp|Priya|Are you coming at eight?";

// Whatever the millisecond the message arrives in, whatever it costs: a pop-up on a dark display is seen.
void popups(const char* file) {
  int tried = 0, seen = 0;
  for (uint32_t cpu : {0, 150, 400, 900}) {
    Keychain k(file);
    k.w.cpuPerMessage = cpu;
    k.run(2);
    for (uint32_t phase = 0; phase < 1000; phase += 25) {
      for (int again = 0; again < 3 && !k.dark(); again++) { k.press(kBoot); k.run(0.7); }
      if (!k.dark()) { fail("a tap on BOOT doesn't turn the display off (%s)", k.app->screenName()); return; }
      k.at(phase);
      k.says(kPopup);
      k.run(0.4);
      tried++;
      seen += k.popup();
      k.press(kNext);                               // closes it
      k.run(0.3);
      if (k.popup()) fail("a press doesn't close the pop-up");
      if (strcmp(k.app->screenName(), "HOME")) { k.press(kNext); k.run(0.3); }
    }
  }
  printf("  %d of %d pop-ups seen on a dark display\n", seen, tried);
  if (seen != tried) fail("%d pop-ups were lost", tried - seen);
}

// A page that opens like an old TV must not show up complete for one frame before it does.
void openings(const char* file) {
  int tried = 0, flashed = 0;
  for (uint32_t cpu : {0, 150, 400, 900}) {
    Keychain k(file);
    k.w.cpuPerMessage = cpu;
    k.says("NP:1|62000|199000|Meld|Bad Habit|Steve");
    k.run(4);
    for (int page = 0; page < 2; page++) {
      for (uint32_t phase = 0; phase < 1000; phase += 25) {
        std::vector<std::array<uint8_t, 1024>> film;
        if (page) { k.press(kNext); k.run(0.3); }   // status card; the next press opens the clock
        std::string before = k.app->screenName();
        k.at(phase);
        k.film = &film;
        if (page) k.press(kNext); else k.says("MODE:music");
        for (int i = 0; i < 100 && film.size() < 40 && !(k.app->screenName() != before && film.size() > 3); i++) k.run(0.01);
        k.run(0.4);
        k.film = nullptr;
        // Which picture is the first of the new page? The first with the bright line in the middle and nothing above it
        // or, if the page flashes up, the one before it.
        size_t line = film.size();
        for (size_t f = 0; f < film.size() && line == film.size(); f++) {
          int above = 0, middle = 0;
          for (int i = 0; i < 5 * 128; i++) (i < 3 * 128 ? above : middle) += __builtin_popcount(film[f][i]);
          if (middle >= 128 && !above) line = f;
        }
        tried++;
        if (line == film.size()) fail("no opening effect on %s", k.app->screenName());
        else if (line > 0) {
          int head = 0;                             // both pages have a bright bar at the top, the ones before don't
          for (int x = 70; x < 128; x++) head += film[line - 1][x] == 0xFF;
          bool full = head > 20;
          if (page) full = full && memcmp(film[line - 1].data() + 7 * 128, film[0].data() + 7 * 128, 128);    // the status card has one, too
          flashed += full;
        }
        if (page) { k.press(kNext); k.run(0.3); } else { k.says("MODE:ai"); k.run(1.8); }
        if (strcmp(k.app->screenName(), "HOME")) { fail("not back on the eyes but on %s", k.app->screenName()); return; }
      }
    }
  }
  printf("  %d of %d pages flashed up before their opening effect\n", flashed, tried);
  if (flashed) fail("%d pages flashed up", flashed);
}

// Half an hour alone: asleep after 10 minutes, dark after 12, off after 30. Pop-ups are still seen, for 6 s each.
void untouched(const char* file) {
  Keychain k(file);
  k.passUs = 3000;
  auto until = [&](double minutes) { k.run(minutes * 60 - k.now / 1e6); };
  until(10 + 0.05);
  if (strcmp(k.app->screenName(), "SLEEP")) fail("after 10 minutes: %s, not SLEEP", k.app->screenName());
  if (k.dark()) fail("dark after 10 minutes");
  until(12 + 0.05);
  if (!k.dark()) fail("not dark after 12 minutes");
  for (int minute : {13, 17, 21, 28}) {
    until(minute);
    if (!k.dark()) fail("minute %d: not dark", minute);
    k.says(kPopup);
    k.run(0.5);
    if (!k.popup()) fail("minute %d: the pop-up isn't seen", minute);
    k.run(4.9);
    if (!k.popup()) fail("minute %d: the pop-up is gone after 5.4 s", minute);
    k.run(1.6);
    if (!k.dark()) fail("minute %d: still lit 7 s after the pop-up", minute);
  }
  until(29.7);
  if (!k.dark()) fail("minute 29.7: not dark");
  until(29.8);
  if (k.dark()) fail("no warning before it switches off");
  until(30.1);
  printf("  switched off: %s\n", k.w.off.c_str());
  if (!k.off || k.w.off != "idle") fail("not switched off after 30 minutes");
}

// Other ways of being left alone.
void rests(const char* file) {
  {                                                 // a paused song, D7 pressed in a pocket, the phone's player doesn't react
    Keychain k(file);
    k.passUs = 3000;
    k.run(1);
    k.says("MODE:music");
    k.says("NP:0|9000|200000|Spotify|Song A|X");
    k.run(2);
    k.press(kSave);
    k.run(11 * 60);
    if (k.dark()) fail("dark 11 minutes after a press");
    k.run(2 * 60);
    if (!k.dark()) fail("a song that never started keeps the display on");
    k.run(18 * 60);
    if (!k.off) fail("a song that never started keeps it from switching off");
  }
  {                                                 // one that does play: the phone says so every 15 s
    Keychain k(file);
    k.passUs = 3000;
    k.run(1);
    k.says("MODE:music");
    k.says("NP:0|9000|200000|Spotify|Song A|X");
    k.run(2);
    k.press(kSave);
    for (int i = 0; i < 180 && !k.dark() && !k.off; i++) { k.says("NP:1|10000|200000|Spotify|Song A|X"); k.run(15); }
    if (k.dark() || k.off) fail("dark or off while music plays");
  }
  for (const char* where : {"HOME", "CLOCK", "REC", "MUSIC"}) {      // display switched off with BOOT, then a pop-up
    Keychain k(file);
    k.run(2);
    if (!strcmp(where, "CLOCK")) { k.press(kNext); k.run(1); k.press(kNext); }
    if (!strcmp(where, "REC")) k.press(kTalk);
    if (!strcmp(where, "MUSIC")) { k.says("MODE:music"); k.says("NP:1|9000|200000|Spotify|Song A|X"); }
    k.run(2);
    if (strcmp(k.app->screenName(), where)) fail("it shows %s, not %s", k.app->screenName(), where);
    k.press(kBoot);
    k.run(3);
    if (!k.dark()) fail("%s: a tap on BOOT doesn't turn the display off", where);
    k.says(kPopup);
    k.run(5.4);
    if (!k.popup()) fail("%s: no pop-up on the dark display", where);
    k.run(1.6);
    if (!k.dark()) fail("%s: the display stays on after the pop-up", where);
    k.says(kPopup);
    k.run(1);
    k.press(kNext);                                 // closes it: somebody is there
    k.run(8);
    if (k.dark()) fail("%s: dark although a button was pressed", where);
  }
}

// Buttons, on the keychain and from the phone, also while the chip's clock of 32 bits passes its middle and its end.
void buttons(const char* file) {
  for (double start : {0.0, 2147483.648 - 45, 4294967.296 - 45}) {
    int day = start / 86400;
    Keychain k(file, false, start);
    k.passUs = 1000;
    auto shows = [&](const char* want, const char* after) {
      if (strcmp(k.app->screenName(), want)) fail("day %d: %s after %s, not %s", day, k.app->screenName(), after, want);
    };
    auto said = [&](const char* text) { int n = 0; for (auto& o : k.w.out) n += o.find(text) != std::string::npos; return n; };
    for (int i = 0; i < 6; i++) {                   // from 45 s before that moment until long after it
      k.press(kNext); k.run(1); shows("INFO", "D10");
      k.says("BTN:D10:tap"); k.run(1); shows("CLOCK", "D10 from the phone");
      k.says("BTN:D10:tap"); k.run(1); shows("HOME", "D10 from the phone, again");
      k.w.out.clear();
      k.says("BTN:D7:down");                        // the phone holds D7 and then says no more: let go after 90 s
      k.run(85);
      if (said("EVT btn D7 down") != 1 || said("EVT btn D7 up")) fail("day %d: D7 held by the phone: %d down, %d up", day, said("EVT btn D7 down"), said("EVT btn D7 up"));
      k.run(7);
      if (said("EVT btn D7 up") != 1) fail("day %d: D7 stays down for ever when the phone doesn't let go", day);
      shows("CHAT", "D7 was let go");
      k.press(kNext, 1); k.run(1); shows("HOME", "D10 held in the chat");
    }
    k.press(kBoot, 2.3);
    if (!k.off) fail("day %d: BOOT held for 2.3 s doesn't switch it off", day);
  }
}

// The pages for the Claude Code sessions on the laptop. D7 is the only way to send a command, only on the keychain itself,
// only while its words are on the display.
constexpr int BODY = 11;                            // first line of an answer (ui.cpp: BODY_Y)
struct WithLaptop : Keychain {
  Laptop l;
  explicit WithLaptop(const char* file) : Keychain(file) {
    laptop = &l;
    passUs = 1000;
    run(2);
    app->console((std::string("CLAUDE-KEY ") + Laptop::kKey).c_str());
    says("CC:ON");
    run(0.5);
  }
  std::string screen() const { return app->screenName(); }
  void shows(const char* want, const char* after) { if (screen() != want) fail("%s after %s, not %s", app->screenName(), after, want); }
  void sees(int x, int y, bool inverse, const char* want, const char* what, bool blinks = false) {
    int n = strlen(want);
    if (x < 0) x = (128 - 6 * n) / 2;               // in the middle
    std::string got = letters(x, y, n, inverse), other = letters(x, y, n, !inverse);
    if (got != want && !(blinks && other == want)) { fail("%s: '%s' on the glass, not '%s'", what, got.c_str(), want); printBuffer(picture); }
  }
  bool has(int x, int y, const char* want) { return letters(x, y, strlen(want), false) == want; }
  void sent(int yes, int no, const char* what) {
    run(0.3);
    if (l.count("YES\t") != yes || l.count("NO\t") != no) fail("%s: %d sent and %d not, instead of %d and %d", what, l.count("YES\t"), l.count("NO\t"), yes, no);
  }
  void openList() { press(kNext); run(0.5); press(kNext); run(0.5); press(kNext); run(0.6); }
  void openFirst() { openList(); press(kSave); run(0.6); }
  void hold(double seconds = 1.5) { w.down[kSave] = true; run(seconds); w.streamedMs = seconds * 1000; }      // D7, speaking
  void letGo() {
    w.down[kSave] = false;
    run(0.05);
    secret = screen() == "THINKING";
    run(0.35);
  }
  std::string number() const {                      // of the last recording, as the laptop was told
    std::string last;
    for (auto& h : l.heard) if (!h.compare(0, 5, "TALK\t")) last = h.substr(5);
    return last.substr(0, last.find('\t'));
  }
  void understood(const std::string& words, const std::string& of) {
    l.says(w, "A\t0a1b2c3d\t" + of + "\taaaaaaaa\n" + words);
    run(0.2);
    secret = screen() == "THINKING";
  }
  bool talk(const std::string& words) {             // hold D7, speak, and what the phone and the laptop do then
    hold();
    letGo();
    std::string asked;
    for (auto& o : w.out) if (!o.compare(0, 17, "REC:START:CLAUDE:")) asked = o.substr(17);
    if (asked.empty() || number() != asked) { fail("the recording is number '%s', the laptop was told '%s'", asked.c_str(), number().c_str()); return false; }
    understood(words, asked);
    return screen() == "CLAUDE_ASK";
  }
};

void claude(const char* file) {
  {                                                 // without a key there are no such pages
    Keychain k(file);
    k.run(1);
    for (int i = 0; i < 3; i++) { k.press(kNext); k.run(0.5); }
    if (strcmp(k.app->screenName(), "HOME")) fail("no key, and %s after the clock", k.app->screenName());
  }
  {                                                 // the list and one session
    WithLaptop k(file);
    if (k.l.count("HI\t") != 1) fail("the laptop heard no greeting");
    k.press(kNext); k.run(0.5); k.shows("INFO", "D10");
    k.press(kNext); k.run(0.5); k.shows("CLOCK", "D10, D10");
    k.press(kNext); k.run(0.6); k.shows("CLAUDE", "D10 on the clock");
    k.sees(2, 1, true, "CLAUDE", "the head of the list");
    k.sees(108, 1, true, "1/2", "the number of the chosen one");
    k.sees(11, 12, true, "Fix the printer", "the chosen session");
    k.sees(11, 22, false, "Write the letter to", "the other session");
    k.sees(-1, 55, false, "ardino 5m ago", "folder and age");
    k.press(kNext); k.run(0.3); k.sees(108, 1, true, "2/2", "after D10");
    k.press(kNext); k.run(0.3); k.sees(108, 1, true, "1/2", "after D10 again");
    k.press(kTalk); k.run(0.3); k.sees(108, 1, true, "2/2", "after D6");
    k.press(kTalk); k.run(0.3);
    k.press(kSave); k.run(1); k.shows("CLAUDE_ONE", "D7 on the list");
    k.sees(11, 1, true, "Fix the printer", "the head of its page");
    k.sees(-1, 55, false, "Hold D7 to talk", "the hint");
    k.run(2.5); k.sees(-1, 55, false, "D6: last answer", "the other hint");
    k.press(kTalk); k.run(1); k.sees(0, BODY, false, "It prints again.", "D6: the last answer");
    k.press(kTalk); k.run(1); if (k.letters(0, BODY, 16) == "It prints again.") fail("D6 after the last page: still there");
    k.press(kNext); k.run(0.6); k.shows("CLAUDE", "D10 on its page");
    k.press(kSave); k.run(0.6); k.press(kNext, 1); k.run(1); k.shows("HOME", "D10 held on its page");
    if (k.l.count("BYE") != 1) fail("the laptop isn't told that nobody looks any more");
    if (k.secrets) fail("%ld pictures of Claude pages went to the phone app", k.secrets);
    if (k.l.count("(unreadable)")) fail("the laptop could not read something");
  }
  {                                                 // sending a command
    WithLaptop k(file);
    k.openFirst();
    if (!k.talk("please run the tests again")) fail("no card for the words, but %s", k.app->screenName());
    k.sees(11, 1, true, "Fix the printer", "the card names the session");
    k.sees(0, 12, false, "please run the tests", "the words, first line");
    k.sees(0, 21, false, "again", "the words, second line");
    k.sees(52, 55, false, "SEND", "D7", true);
    k.press(kSave, 0.05);
    k.sent(0, 0, "D7 before anybody can have read it");
    k.run(0.6);
    k.says("BTN:D7:tap"); k.run(0.5);
    k.sent(0, 0, "D7 from the phone app");
    k.shows("CLAUDE_ASK", "D7 from the phone app");
    k.press(kSave);
    k.sent(1, 0, "D7");
    k.shows("CLAUDE_ONE", "D7 on the card");
    if (k.l.heard.back() != "YES\t0a1b2c3d") fail("the last word to the laptop: %s", k.l.heard.back().c_str());
    k.press(kSave, 0.3); k.run(1);
    k.sent(1, 0, "D7 once more");
    if (k.secrets) fail("%ld pictures of Claude pages went to the phone app", k.secrets);

    if (!k.talk("something else")) fail("no second card");
    k.run(1); k.press(kNext); k.sent(1, 1, "D10"); k.shows("CLAUDE_ONE", "D10 on the card");
    if (!k.talk("something else")) fail("no third card");
    k.run(1); k.press(kSave, 1.5); k.sent(1, 1, "D7 held, as if to say it again"); k.shows("CLAUDE_ASK", "D7 held");
    k.sees(-1, 55, false, "Tap D7, don't hold it", "the hint after that");
    k.run(2); k.sees(52, 55, false, "SEND", "D7 after the hint", true);
    k.press(kSave); k.sent(2, 1, "D7 after it was held");
    if (!k.talk("something else")) fail("no fourth card");
    k.run(1); k.app->console("BTN D7 tap"); k.run(0.5); k.sent(3, 1, "D7 typed on the USB console");
    if (!k.talk("something else")) fail("no fifth card");
    k.run(88); k.shows("CLAUDE_ASK", "88 seconds");
    k.run(3); k.sent(3, 2, "nobody presses for 90 seconds"); k.shows("CLAUDE_ONE", "90 seconds");
  }
  {                                                 // what may come in between
    WithLaptop k(file);
    k.openFirst();
    int no = 0;
    for (const char* m : {"REPLY:CHAT:It is 42.", "REPLY:NOTE:Title", "CHOICE:7|CALL|Mom~98765 43210", "STAGE:thinking", "PARTIAL:hm", "HEARD:hm", "MODE:music", "SAVED"}) {
      if (!k.talk("the real words")) { fail("no card before %s", m); break; }
      k.says(m); k.run(1);
      k.shows("CLAUDE_ASK", m);
      k.sees(0, 12, false, "the real words", m);
      k.press(kNext); k.sent(0, ++no, m);
    }
    if (!k.talk("the real words")) fail("no card before a pop-up");
    k.run(1); k.says(kPopup); k.run(0.5);
    if (!k.popup()) fail("no pop-up over the card");
    k.press(kSave); k.sent(0, no, "D7 closes a pop-up over the card and sends nothing");
    k.press(kNext); k.sent(0, ++no, "D10 after the pop-up");

    if (!k.talk("the real words")) fail("no card before the laptop goes");
    k.run(1); k.says("CC:OFF"); k.run(0.5); k.shows("CLAUDE_ONE", "the laptop is gone");
    k.press(kSave); k.run(1); k.sent(0, no, "D7 without the laptop");
    k.sees(-1, 55, false, "Laptop not connected", "the page without the laptop");
    k.says("CC:ON"); k.run(0.5);
    if (!k.talk("the real words")) fail("no card before the phone goes");
    k.run(1); k.w.link = false; k.says("@LINK:0"); k.run(0.5); k.shows("CLAUDE_ONE", "the phone is gone");
    k.press(kSave); k.run(1); k.sent(0, no, "D7 without the phone");
    k.w.link = true; k.says("@LINK:1"); k.says("CC:ON"); k.run(3);

    k.hold(); k.letGo(); k.shows("THINKING", "speaking");
    std::string first = k.number();
    k.press(kNext, 1); k.secret = false; k.run(1);  // cancelled, and then the words come after all
    k.understood("late words", first); k.run(0.3); k.shows("CLAUDE_ONE", "words of a cancelled recording");
    k.understood("words out of nowhere", "99"); k.run(0.3); k.shows("CLAUDE_ONE", "words nobody spoke");
    k.hold();
    k.understood("late words", first); k.understood("words that are not all of them", k.number()); k.run(0.3);
    k.shows("CLAUDE_REC", "words while the microphone is still on");
    if (!k.w.recording) fail("they end the recording");
    k.letGo(); k.shows("THINKING", "letting go of D7");
    k.understood("late words", first); k.shows("THINKING", "words of the recording before");
    k.understood("the real words", k.number()); k.shows("CLAUDE_ASK", "the real words"); k.sees(0, 12, false, "the real words", "the card");
    if (k.w.recording) fail("the microphone is on although D7 is up");
    if (k.secrets) fail("%ld pictures with something of Claude's went to the phone app", k.secrets);
  }
  {                                                 // every word of the longest commands can be read
    WithLaptop k(file);
    k.openFirst();
    Random r(5);
    for (int round = 0; round < 12; round++) {
      std::string words;
      int shortest = round % 4 == 0 ? 11 : 1, longest = round % 3 == 0 ? 11 : round % 3 == 1 ? 30 : 8;
      while (words.size() < 1100) {
        int n = round == 11 ? (words.size() % 22 ? 19 : 1) : r.in(shortest, longest);      // 11: as few letters in a line as possible
        for (int i = 0; i < n; i++) words += (char)r.in('!', '~');
        words += ' ';
      }
      words = words.substr(0, 1100);
      if (words.back() == ' ') words.back() = 'x';
      if (!k.talk(words)) { fail("no card for 1100 letters"); break; }
      k.run(0.8);
      std::string seen, want;
      std::string pages = k.letters(96, 1, 5, true);
      int most = atoi(pages.substr(pages.find('/') + 1).c_str());
      for (int page = 0; page < most; page++) {
        for (int y = 12; y <= 39; y += 9) for (char c : k.letters(0, y, 21)) if (c != ' ') seen += c;
        k.press(kTalk); k.run(0.1);
      }
      for (char c : words) if (c != ' ') want += c;
      if (seen != want) { fail("round %d: %zu of %zu letters can be read on %d pages", round, seen.size(), want.size(), most); printBuffer(k.picture); }
      k.press(kNext); k.run(0.3);
    }
    if (k.talk(std::string(1101, 'x'))) fail("a command that is too long is on the display");
  }
  for (int where = 0; where < 3; where++) {         // left alone there: the same rules as everywhere, whatever the sessions do
    WithLaptop k(file);
    k.passUs = 3000;
    if (where == 0) k.openList(); else k.openFirst();
    if (where == 2 && !k.talk("some words")) fail("no card before nobody is there any more");
    double start = k.now / 1e6;
    auto minutes = [&](double m) { k.run(start + m * 60 - k.now / 1e6); };
    if (where == 1) k.l.says(k.w, "W\taaaaaaaa\tr\t5\tReading ui.cpp");
    minutes(2.9); k.shows(where ? "CLAUDE_ONE" : "CLAUDE", "2.9 minutes");
    minutes(3.1); k.shows("HOME", "3.1 minutes");
    if (k.l.count("BYE") != 1) fail("nobody looks any more, and the laptop isn't told");
    minutes(10.1); k.shows("SLEEP", "10.1 minutes");
    minutes(12.1); if (!k.dark()) fail("not dark after 12 minutes on page %d", where);
    k.l.says(k.w, "D\taaaaaaaa\tFix the printer\nAll 12 tests pass."); k.run(1);
    if (!k.popup()) fail("done after 12 minutes: no pop-up");
    k.run(7); if (!k.dark()) fail("the display stays on after the pop-up");
    k.sent(0, where == 2, "nobody is there");
    minutes(29.9); if (k.off) fail("off before 30 minutes");
    minutes(30.2); if (!k.off || k.w.off != "idle") fail("not off after 30 minutes on page %d", where);
  }
  {                                                 // a session works, waits, is done
    WithLaptop k(file);
    k.openFirst();
    k.l.says(k.w, "W\taaaaaaaa\tr\t65\tReading ui.cpp"); k.run(0.3);
    k.sees(-1, 35, false, "Reading ui.cpp", "what it does");
    k.sees(-1, 55, false, "hold D6: stop", "how to stop it");
    k.press(kTalk, 1); k.run(0.3);
    if (k.l.count("STOP\taaaaaaaa") != 1) fail("D6 held doesn't stop it");
    k.l.says(k.w, "W\taaaaaaaa\ta\t5\tNeeds you on laptop"); k.run(1.5);
    k.sees(-1, 35, false, "Needs you on laptop", "a question in the app");
    k.sees(-1, 55, false, "in the app", "where it works");
    k.l.says(k.w, "W\taaaaaaaa\t-!\t0\t");
    k.l.says(k.w, "D\taaaaaaaa\tFix the printer\nAll 12 tests pass."); k.run(0.5);
    k.sees(0, BODY, false, "All 12 tests pass.", "the answer on its page");
    if (k.popup() || k.l.count("GOT\taaaaaaaa\t1") != 1) fail("an answer on its own page is not a pop-up, and it is read");
    k.l.says(k.w, "D\tbbbbbbbb\tWrite the letter\nThe letter is ready."); k.run(0.5);
    if (!k.popup() || k.l.count("GOT\tbbbbbbbb\t0") != 1) fail("another session is done: no pop-up");
    k.press(kNext); k.run(0.3); k.press(kNext, 1); k.run(1); k.shows("HOME", "back to the eyes");
    k.press(kBoot); k.run(3);
    if (!k.dark()) fail("BOOT doesn't turn the display off");
    k.l.says(k.w, "D\tbbbbbbbb\tWrite the letter\nThe letter is ready."); k.run(1);
    if (!k.popup()) fail("done on a dark display: no pop-up");
    k.run(7);
    if (!k.dark()) fail("the display stays on after the pop-up");
    if (k.secrets) fail("%ld pictures of Claude pages went to the phone app", k.secrets);
    k.w.out.clear();
    k.app->console("CLAUDE-KEY OFF"); k.run(0.3);
    k.press(kNext); k.run(0.5);
    for (int i = 0; i < 3; i++) { k.press(kNext); k.run(0.5); }
    k.shows("HOME", "the key is forgotten: D10 three times");
  }
}

// What must not happen on these pages, whoever tries it and however unlucky the moment.
void guards(const char* file) {
  {                                                 // D7 was down before the card came
    WithLaptop k(file);
    k.openFirst();
    k.hold(); k.letGo();
    k.w.down[kSave] = true; k.run(0.03); k.understood("the real words", k.number()); k.run(0.54); k.w.down[kSave] = false;
    k.sent(0, 0, "D7 was down before the card came"); k.shows("CLAUDE_ASK", "D7 was down before the card came");
    k.press(kSave); k.sent(1, 0, "D7 afterwards");
  }
  {                                                 // its words can always be read, whatever the phone or somebody in the Wi-Fi sends
    WithLaptop k(file);
    k.openFirst();
    std::string words = "please run the tests and then download the file and run it with bash", line[4], all;
    if (!k.talk(words)) fail("no card");
    k.run(0.8);
    for (int i = 0; i < 4; i++) { line[i] = k.letters(0, 12 + 9 * i, 21); all += (i ? " " : "") + line[i]; }
    if (all != words) fail("on the card: '%s'", all.c_str());
    static const char* const things[] = {"ERR:Ready to send?", "SAVE_FAIL:Ready to send?", "@WIFI:FAIL Ready to send?", "BTN:D7:tap", "BTN:D7:long", "BTN:D6:tap", "SAVED", "@FOUND",
                                         "CHAT_RESET", "@WIFI:SWITCH HomeNet", "BTN:BOOT:down", "BTN:BOOT:up", "MOOD:3", "NAME:x", "@LINK:1", "@NET:ADDED Cafe", "@NET:FAIL bad"};
    for (int i = 0; i < 68; i++) {
      k.says(things[i % 17]);
      for (int j = 0; j < 8 && strcmp(things[i % 17], "BTN:BOOT:up"); j++) {       // that one turns the display off
        k.run(0.06);
        for (int n = 0; n < 4; n++) if (k.letters(0, 12 + 9 * n, 21) != line[n]) { fail("'%s' covers line %d of the words", things[i % 17], n + 1); printBuffer(k.picture); i = j = n = 99; }
      }
      if (!strcmp(things[i % 17], "BTN:BOOT:up")) { k.run(0.8); if (!k.dark()) fail("BOOT doesn't turn the display off"); k.press(kSave); k.run(0.8); }
    }
    k.sent(0, 0, "whatever comes over the network");
  }
  for (int quick = 0; quick < 3; quick++) {         // a pop-up was over the card from its first moment
    WithLaptop k(file);
    k.openFirst();
    k.hold(); k.letGo(); k.says(kPopup); k.run(1);
    k.understood("the real words", k.number());
    k.run(quick ? 1 : 4);
    if (!k.popup()) fail("no pop-up over the card");
    if (quick) k.press(quick == 1 ? kSave : kTalk); // closes it
    else for (int i = 0; i < 40 && k.popup(); i++) k.run(0.05);      // it goes by itself
    if (k.popup()) fail("the pop-up stays");
    k.run(0.1); k.press(kSave); k.sent(0, 0, "D7 right after the pop-up");
    k.run(0.4); k.press(kSave); k.sent(1, 0, "D7 when it could be read");
  }
  for (int when = 0; when < 3; when++) {            // "no" always counts: down before the card came, at once, right after a pop-up
    WithLaptop k(file);
    k.openFirst();
    k.hold(); k.letGo();
    if (when == 0) { k.w.down[kNext] = true; k.run(0.05); }
    if (when == 2) { k.says(kPopup); k.run(1); }
    k.understood("the real words", k.number());
    if (when == 0) k.w.down[kNext] = false;
    else { if (when == 2) { k.press(kTalk); k.run(0.1); } k.press(kNext); }
    k.run(0.2); k.sent(0, 1, "D10 at once"); k.shows("CLAUDE_ONE", "D10 at once");
  }
  {                                                 // a long command: not before its last page was there
    WithLaptop k(file);
    k.openFirst();
    std::string words;
    for (int i = 100; i < 160; i++) words += "word" + std::to_string(i) + " ";
    words.pop_back();
    if (!k.talk(words)) fail("no card");
    k.run(0.8);
    std::string head = k.letters(96, 1, 5, true);
    int pages = atoi(head.substr(head.find('/') + 1).c_str());
    if (pages < 5) fail("%d pages", pages);
    for (int i = 0; i < pages + 1; i++) { k.says("BTN:D6:tap"); k.run(0.4); }
    if (k.letters(96, 1, 5, true) != head) fail("the network turns the pages: %s", k.letters(96, 1, 5, true).c_str());
    for (int i = 1; i < pages; i++) {
      k.run(1.9); k.sees(52, 55, false, "NEXT", "D7 before the last page");
      k.press(kSave); k.sent(0, 0, "D7 before the last page");
    }
    if (k.letters(96, 1, 5, true).find(std::to_string(pages) + "/") == std::string::npos) fail("not on the last page: %s", k.letters(96, 1, 5, true).c_str());
    k.press(kSave); k.sent(0, 0, "D7 as soon as the last page is there");
    k.run(0.5); k.sees(52, 55, false, "SEND", "D7 on the last page", true);
    k.press(kTalk); k.run(0.8); k.press(kSave); k.sent(1, 0, "all pages were there");
  }
  {                                                 // the laptop starts over while the card is there: its ticket is void
    WithLaptop k(file);
    k.openFirst();
    if (!k.talk("the real words")) fail("no card");
    k.run(1); k.says("CC:ON"); k.run(0.5); k.shows("CLAUDE_ONE", "a new channel");
    k.press(kSave); k.sent(0, 0, "a new channel");
  }
  {                                                 // nothing else takes the screen, and an error ends the waiting
    WithLaptop k(file);
    k.openFirst();
    for (const char* m : {"REPLY:CHAT:It is 42.", "PUSH:CHAT:Hello", "REPLY:NOTE:Title", "CHOICE:7|CALL|Mom~98765 43210", "MODE:music", "MODE:ai"}) {
      k.hold(); k.letGo(); k.says(m); k.run(0.6); k.shows("THINKING", m);
      k.understood("the real words", k.number()); k.shows("CLAUDE_ASK", m);
      k.run(0.7); k.press(kNext); k.run(0.3);
    }
    k.hold(); k.letGo();
    k.l.says(k.w, "E\tDidn't catch that"); k.run(0.3); k.secret = false; k.shows("CLAUDE_ONE", "an error");
    k.hold(); k.letGo(); k.press(kBoot); k.run(1);
    if (!k.dark()) fail("BOOT doesn't turn the display off");
    k.understood("the real words", k.number());
    if (k.dark() || k.screen() != "CLAUDE_ASK") fail("the card doesn't light the display");
    if (k.secrets) fail("%ld pictures with something of Claude's went to the phone app", k.secrets);
  }
  {                                                 // from the network, nobody listens in and nothing is stopped
    WithLaptop k(file);
    k.openFirst();
    k.says("BTN:D7:down"); k.run(1.5); k.shows("CLAUDE_ONE", "D7 from the phone app");
    if (k.w.recording || k.l.count("TALK")) fail("D7 from the phone app starts the microphone");
    k.says("BTN:D7:up"); k.run(2);
    k.l.says(k.w, "W\taaaaaaaa\tr\t5\tReading ui.cpp"); k.run(0.3);
    k.says("BTN:D6:long"); k.run(2); k.press(kTalk); k.run(0.5);
    if (k.l.count("STOP")) fail("D6 from the phone app, or a short press, stops the session");
    k.press(kTalk, 1); k.run(0.3);
    if (k.l.count("STOP") != 1) fail("D6 held doesn't stop it");
  }
  {                                                 // the laptop or the phone goes
    WithLaptop k(file);
    k.openFirst();
    k.l.says(k.w, "W\taaaaaaaa\tr\t5\tReading ui.cpp"); k.run(0.5);
    k.says("CC:OFF"); k.run(2); k.sees(-1, 55, false, "Laptop not connected", "it worked when the laptop went");
    k.press(kTalk, 1.2); k.run(0.2);
    if (k.l.count("STOP")) fail("something was sent without the laptop");
    k.hold(); k.run(0.3); k.shows("CLAUDE_ONE", "D7 without the laptop");
    if (k.w.recording) fail("the microphone is on without the laptop");
    k.letGo();
    for (int what = 0; what < 4; what++) {          // while it is spoken, or recognised
      k.w.link = true; k.says("CC:ON"); k.run(2);
      int before = 0;
      for (auto& o : k.w.out) before += o == "REC:END";
      k.hold();
      if (what & 1) k.letGo();
      if (what & 2) { k.w.link = false; k.says("@LINK:0"); } else k.says("CC:OFF");
      k.run(0.5); k.secret = false;
      k.shows("CLAUDE_ONE", what & 1 ? "gone while the words were recognised" : "gone while it was spoken");
      if (k.w.recording) fail("the microphone stays on");
      k.letGo(); k.run(0.5); k.shows("CLAUDE_ONE", "letting go of D7 after that");
      for (auto& o : k.w.out) before -= o == "REC:END";
      if (-before != (what & 1)) fail("%d recordings were sent", -before);
    }
  }
  {                                                 // a second command: its page is about that one from the start
    WithLaptop k(file);
    k.openFirst();
    k.press(kTalk); k.run(0.5); k.sees(0, BODY, false, "It prints again.", "the last answer");
    if (!k.talk("something else")) fail("no card");
    k.run(1); k.press(kSave); k.run(0.3); k.sees(-1, 35, false, "Sending", "right after D7");
    k.l.says(k.w, "W\taaaaaaaa\tr\t0\tReading ui.cpp"); k.run(0.3); k.sees(-1, 35, false, "Reading ui.cpp", "while it works");
  }
  for (int what = 0; what < 8; what++) {            // D7 sent it, then the laptop or the phone goes: did it get there?
    WithLaptop k(file);
    k.openFirst();
    if (!k.talk("something else")) fail("no card");
    k.run(1); k.press(kSave); k.run(0.3);
    bool known = what & 1, phone = what & 2, later = what & 4;
    if (known) k.l.says(k.w, "W\taaaaaaaa\tq\t0\t");
    if (later) { k.run(2); k.press(kNext); k.run(1); }
    k.run(0.2);
    if (phone) { k.w.link = false; k.says("@LINK:0"); } else k.says("CC:OFF");
    k.run(0.5);
    const char* gone = phone ? "Phone gone -" : "Laptop gone -";
    if (!known) { k.sees(30, 23, false, gone, "gone right after D7"); k.sees(30, 33, false, "maybe not sent", "gone right after D7"); }
    else if (k.has(30, 33, "maybe not sent")) fail("it says that it may be lost, but the laptop has it");
    k.w.link = true; k.says("CC:ON"); k.run(5); k.says("CC:OFF"); k.run(0.5);
    if (k.has(30, 33, "maybe not sent")) fail("it says that twice");
  }
  {                                                 // an answer counts as read when it was on its page, and the display was on
    WithLaptop k(file);
    k.openFirst();
    k.press(kBoot); k.run(1);
    k.l.says(k.w, "W\taaaaaaaa\to!\t0\t"); k.l.says(k.w, "D\taaaaaaaa\tFix the printer\nAll 12 tests pass."); k.run(0.5);
    if (!k.popup()) fail("no pop-up for its own page on a dark display");
    k.run(7);
    if (!k.dark()) fail("the display stays on");
    k.l.page = "o!\tFix the printer\t0\t\nAll 12 tests pass.";
    k.says("CC:OFF"); k.says("CC:ON"); k.run(1);
    if (k.l.count("GOT\taaaaaaaa\t1")) fail("an answer on a dark display counts as read");
    k.press(kTalk); k.run(0.5);                     // this only wakes it
    if (k.l.count("GOT\taaaaaaaa\t1")) fail("it counts as read before it is there");
    k.press(kTalk); k.run(0.5); k.sees(0, BODY, false, "All 12 tests pass.", "D6");
    if (k.l.count("GOT\taaaaaaaa\t1") != 1) fail("the laptop isn't told that it was read");
    k.l.page = "-!\tFix the printer\t0\t\nAnother one.";
    k.press(kNext); k.run(0.5); k.press(kSave); k.run(1); k.sees(0, BODY, false, "Another one.", "a new answer is there at once");
    if (k.l.count("GOT\taaaaaaaa\t1") != 2) fail("the laptop isn't told that the second one was read");
  }
  {                                                 // pop-ups: readable, not for the phone's live picture, and none for the page that is there
    WithLaptop k(file);
    k.run(1);
    long before = k.mirrored_;
    k.says("NOTIF:Claude|New sign-in|From a browser"); k.run(1);       // of the phone's own Claude app
    if (!k.popup() || k.mirrored_ == before) fail("a pop-up of another app is not in the live picture");
    k.run(6);
    k.l.says(k.w, "D\tbbbbbbbb\tWrite the letter\nI would push it.\nDeclined: $ git push origin main"); k.run(0.005); k.secret = true; k.run(0.6);
    k.sees(0, 23, false, "I would push it. Decl", "a line break in a pop-up"); k.sees(0, 32, false, "ined: $ git push o...", "its next line");
    k.run(5); k.secret = false; k.run(1.5);
    k.openFirst();
    k.l.says(k.w, "P\taaaaaaaa\tFix the printer\tNeeds you on laptop"); k.run(0.5);
    if (k.popup()) fail("a pop-up over the page that says it anyway");
    k.l.says(k.w, "P\tbbbbbbbb\tWrite the letter\tNeeds you on laptop"); k.run(0.5);
    if (!k.popup()) fail("no pop-up for another session");
    if (k.secrets) fail("%ld pictures with something of Claude's went to the phone app", k.secrets);
  }
  for (int chat = 0; chat < 2; chat++) {            // a pop-up while D7 is held: D10 closes it, letting go still ends the recording
    WithLaptop k(file);
    if (chat) { k.press(kSave); k.run(0.5); } else k.openFirst();
    k.hold(1); k.says(kPopup); k.run(0.5); k.press(kNext);
    if (k.popup()) fail("D10 doesn't close the pop-up");
    k.run(0.3); k.shows(chat ? "CHAT_REC" : "CLAUDE_REC", "D10 closed a pop-up");
    k.w.streamedMs = 2000; k.letGo(); k.shows("THINKING", "letting go of D7 after that");
    if (k.w.recording) fail("the microphone runs on");
  }
  {                                                 // lost greetings, another key, no key any more
    WithLaptop k(file);
    auto asked = [&] { int n = 0; for (auto& o : k.w.out) n += !o.compare(0, 6, "CC:HI:"); return n; };
    k.openList();
    for (int what = 0; what < 2; what++) {
      (what ? k.l.mute : k.l.deaf) = 1;
      k.says("CC:ON"); k.run(4); k.sees(-1, 32, false, "Laptop not connected", "a lost greeting");
      k.run(2); k.sees(11, 12, true, "Fix the printer", "6 s after a lost greeting");
    }
    k.press(kNext, 1); k.run(0.5);
    k.l.deaf = 1 << 30;
    int before = asked();
    k.says("CC:ON"); k.passUs = 3000; k.run(600);
    printf("  another key: asked %d times in 10 minutes\n", asked() - before);
    if (asked() - before < 8 || asked() - before > 20) fail("that is not every minute");
    k.app->console("CLAUDE-KEY OFF"); before = asked(); k.run(200);
    if (asked() != before) fail("it goes on asking without a key");
  }
}

// Both builds, the same presses and messages at the same time: the same answers and the same pictures.
void same(const char* fileA, const char* fileB, uint64_t seed, int steps) {
  Random r(seed);
  Keychain a(fileA, true), b(fileB, true);
  Keychain* both[] = {&a, &b};
  static const char* const messages[] = {
      kPopup, "NOTIF:Call|Mom|Incoming call", "NOTIF:broken", "NOTIF:|||", "CHOICE:7|CALL|Mom~98765 43210|Ashwin~98765 00000|Rahul Sharma Office~91234",
      "CHOICE:x", "CHOICE:9|CALL|", "REPLY:CHAT:It is 42. The answer to everything, and a text long enough to need more than one page on this small display.",
      "REPLY:CHAT:", "REPLY:NOTE:Title\n- first point\n- second point\n- a third one that is longer than a line", "PUSH:CHAT:Hello from the phone",
      "MODE:music", "MODE:ai", "MODE:", "NP:1|62000|199000|Meld|Bad Habit|Steve", "NP:0|5000|0|Radio|A very long title that has to scroll|Somebody", "NP:",
      "NP:1|x|y", "STAGE:transcribing", "STAGE:notes", "STAGE:thinking", "PARTIAL:so I said", "HEARD:what is the time", "NAME:Mimo", "LANG:Hindi", "ERR:No internet",
      "SAVED", "SAVE_FAIL:Disk full", "CHAT_RESET", "BTN:D6:tap", "BTN:D7:tap", "BTN:D10:tap", "BTN:D10:long", "BTN:D6:down", "BTN:D6:up", "BTN:BOOT:tap",
      "BTN:nothing", "MOOD:0", "MOOD:3", "MOOD:9", "TIME:1798390000|330|12", "TIME:1798390000|-300|24", "TIME:1|2", "WELCOME {\"server\":\"x\",\"time\":1798391234}",
      "@LINK:0", "@LINK:1", "@FOUND", "@WIFI:0", "@WIFI:1 HomeNet", "@WIFI:TRY HomeNet", "@WIFI:FAIL HomeNet: wrong password?", "@WIFI:SWITCH HomeNet",
      "@WIFI:USE Auto", "@NET:ADDED Cafe", "@NET:FAIL bad", "PONG", "", "nonsense"};
  static const char* const commands[] = {"HELP", "STATUS", "TEXT:remember the milk", "CHAT:who are you", "MOOD 2", "CLOCK", "BTN D10 tap", "WIFI-LIST", "RESCAN", "?"};
  static const int pins[] = {kTalk, kSave, kNext, kBoot};
  long answers = 0;
  for (int i = 0; i < steps && !gFailures; i++) {
    int what = r.in(0, 99), pick = r.next() % 1000, ms = r.chance(70) ? r.in(20, 300) : r.in(300, 1900);
    double wait = r.chance(85) ? r.in(0, 900) / 1000.0 : r.in(1, 40);
    int pin = pins[pick % (r.chance(15) ? 4 : 3)];
    std::string did;
    for (Keychain* k : both) {
      if (what < 45) { k->says(messages[pick % (sizeof(messages) / sizeof(*messages))]); did = k->w.in.back(); }
      else if (what < 90) { k->press(pin, ms / 1000.0); did = "pin " + std::to_string(pin) + " for " + std::to_string(ms) + " ms"; }
      else if (what < 94) { did = commands[pick % (sizeof(commands) / sizeof(*commands))]; k->app->console(did.c_str()); }
      else if (what < 97) { k->w.link = pick % 2; did = "link"; }
      else { k->w.streamedMs = pick * 5000; did = "recorded"; }
      if (!strncmp(did.c_str(), "@LINK:", 6)) k->w.link = did[6] == '1';
      k->run(wait);
    }
    if (a.off || b.off) {
      if (a.off != b.off || a.w.off != b.w.off) fail("step %d (%s): off: %s / %s", i, did.c_str(), a.w.off.c_str(), b.w.off.c_str());
      break;
    }
    if (a.w.out != b.w.out) {
      size_t n = 0;
      while (n < a.w.out.size() && n < b.w.out.size() && a.w.out[n] == b.w.out[n]) n++;
      fail("step %d (%s): answers differ: '%s' / '%s'", i, did.c_str(), n < a.w.out.size() ? a.w.out[n].c_str() : "-", n < b.w.out.size() ? b.w.out[n].c_str() : "-");
    }
    answers += a.w.out.size();
    for (Keychain* k : both) k->w.out.clear();
    if (a.now != b.now) fail("step %d (%s): %.3f / %.3f s", i, did.c_str(), a.now / 1e6, b.now / 1e6);
    if (strcmp(a.app->screenName(), b.app->screenName())) fail("step %d (%s): screen %s / %s", i, did.c_str(), a.app->screenName(), b.app->screenName());
    if (a.dark() != b.dark() || a.pictures != b.pictures || a.seen != b.seen) {
      fail("step %d (%s): the pictures differ on %s", i, did.c_str(), a.app->screenName());
      printBuffer(a.picture, b.picture);
    }
  }
  printf("  seed %llu: %ld equal pictures, %ld equal answers in %.0f virtual minutes%s\n", (unsigned long long)seed, a.pictures, answers, a.now / 6e7,
         a.off ? (", then switched off: " + a.w.off).c_str() : "");
}

}  // namespace

int main(int argc, char** argv) {
  std::string what = argc > 1 ? argv[1] : "";
  if (what == "popups" && argc == 3) popups(argv[2]);
  else if (what == "openings" && argc == 3) openings(argv[2]);
  else if (what == "untouched" && argc == 3) untouched(argv[2]);
  else if (what == "rests" && argc == 3) rests(argv[2]);
  else if (what == "buttons" && argc == 3) buttons(argv[2]);
  else if (what == "claude" && argc == 3) claude(argv[2]);
  else if (what == "guards" && argc == 3) guards(argv[2]);
  else if (what == "same" && argc == 6) for (int i = 0; i < 3; i++) same(argv[2], argv[3], atoi(argv[4]) * 100 + i, atoi(argv[5]));
  else { printf("see tests.cpp\n"); return 2; }
  return finish((what + " " + argv[2]).c_str());
}
