#include "app.h"

#include <stdarg.h>
#include "audio.h"
#include "buttons.h"
#include "claude.h"
#include "config.h"
#include "net.h"
#include "perf.h"
#include "power.h"
#include "ui.h"
#include "wallclock.h"

namespace {

Button bTalk(PIN_BTN_TALK, "D6");
Button bSave(PIN_BTN_SAVE, "D7");
Button bNext(PIN_BTN_NEXT, "D10");
Button* const kButtons[] = {&bTalk, &bSave, &bNext};
Button bPower(PIN_BTN_POWER, "BOOT");    // tap = screen off/on, hold = power off (handled on its own)
bool gBootWoke = false;                  // this BOOT press only woke the screen
bool gOffWarned = false;                 // "turning off soon" shown
uint8_t gLowBattery = 0;                 // consecutive low readings
int gChoiceId = -1;                      // call card from AI Chat waiting for D7 / D10
uint8_t gChoiceN = 0, gChoiceIdx = 0;
constexpr uint32_t CHOICE_MS = 25000;
constexpr uint32_t PAUSE_MAX_MS = 2 * 3600 * 1000;   // a meeting paused for this long was forgotten: finish it
constexpr uint32_t CLAUDE_ASK_MS = 90000;            // a command for Claude that nobody confirms is not sent

uint32_t gNow = 0;
uint32_t gLastInput = 0;       // last button press or incoming reply
uint32_t gScreenAt = 0;        // when the current screen was entered
uint32_t gCoveredAt = 0;       // when a pop-up or the dark display last hid it
uint32_t gTurnedAt = 0;        // when the card for Claude went on to its next page
uint32_t gThinkAt = 0;
uint32_t gMoodRepeatAt = 0;
uint32_t gLastBattery = 0;
Screen gOrigin = Screen::HOME; // where THINKING returns to
bool gRecChat = false;
bool gMusicMode = false;       // "music": the now-playing screen is home; buttons control the phone's music
String gMusicTitleSeen;
bool gLitForPopup = false;     // the display was dark and is on only for a pop-up: dark again after it
bool gLinkWait = false;        // meeting in progress but the phone link dropped
uint32_t gLinkLostAt = 0;
uint32_t gThinkTimeout = REPLY_TIMEOUT_MS;
uint16_t gChatTurns = 0;

// --------------------------------------------------------------------------
void evt(const char* fmt, ...) {
  char buf[120] = "EVT ";
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf + 4, sizeof(buf) - 4, fmt, ap);
  va_end(ap);
  Serial.println(buf + 4);
  Net::sendText(buf);
}

uint32_t gPressAtUs = 0;

void go(Screen s) {
  if (UI::screen() == Screen::SLEEP && s != Screen::SLEEP) UI::setSleeping(false);
  if (s == Screen::REPLY || s == Screen::CHAT || s == Screen::CHOICE || s == Screen::CLAUDE_ASK) {   // an answer arrived: show it
    UI::setPanel(true);
    gLitForPopup = false;
  }
  if (gPressAtUs) {
    Net::status().btnMs = (micros() - gPressAtUs) / 1000.0f;
    Serial.printf("[perf] button -> screen change %.1f ms\n", Net::status().btnMs);
    gPressAtUs = 0;
  }
  if (s != UI::screen()) {
    bool talking = s == Screen::CHAT_REC || s == Screen::THINKING;
    if (!talking) Claude::stopTalking();
    if (!talking && s != Screen::CLAUDE && s != Screen::CLAUDE_ONE && s != Screen::CLAUDE_ASK) Claude::leave();
    UI::setScreen(s);
    gScreenAt = gNow;
    evt("screen %s", UI::screenName());
  }
}

Screen homeScreen() { return gMusicMode ? Screen::MUSIC : Screen::HOME; }

void ignoreAll() {
  for (Button* b : kButtons) b->ignoreUntilRelease();
}

bool requireLink() {
  if (Net::linkUp()) return true;
  UI::toast(Net::wifiUp() ? "Phone server offline" : "No Wi-Fi", Icon::WIFI, 1800);
  UI::react(React::Sad, 1500);
  return false;
}

// A card over any screen for a few seconds. A dark display lights up for it.
void popup(const char* app, const char* title, const char* text, bool fromLaptop = false) {
  if (!UI::panelOn()) gLitForPopup = true;
  UI::setPanel(true);
  if (fromLaptop) UI::notifySecret(app, title, text);
  else UI::notify(app, title, text);
  evt("notification shown");
}

// --------------------------------------------------------------------------
// Power
// --------------------------------------------------------------------------
void powerOff(const char* why, const char* title) {
  Screen s = UI::screen();
  if (s == Screen::REC)                        // a meeting: let the phone write notes from what it has
    Net::sendText(Audio::streamedMs() >= MIN_MEETING_MS ? "REC:END" : "REC:CANCEL");
  else if (s == Screen::CHAT_REC)
    Net::sendText("REC:CANCEL");
  Audio::stop();
  evt("power off (%s)", why);
  Power::off(why, title);
}

void screenOff() {
  evt("screen off");
  UI::screenOffEffect();
}

void handlePower() {
  if (bPower.pressed()) {
    gLastInput = gNow;
    gLitForPopup = false;
    evt("btn BOOT down");
    if (!UI::panelOn()) {                      // dark screen: this press just wakes it
      UI::setPanel(true);
      gBootWoke = true;
      if (UI::screen() == Screen::SLEEP) go(homeScreen());
    }
  }
  if (bPower.isDown()) {
    uint32_t h = bPower.heldFor(gNow);
    if (h >= POWER_OFF_HOLD_MS) powerOff("button", "Powering off");
    if (h >= HOLD_HINT_MS) UI::setHold("power off", h, POWER_OFF_HOLD_MS);
  }
  if (bPower.released()) {
    evt("btn BOOT up %lums", (unsigned long)bPower.heldMs());
    if (!gBootWoke && bPower.heldMs() < LONG_PRESS_MS) screenOff();
    gBootWoke = false;
  }
}

// --------------------------------------------------------------------------
// Recording
// --------------------------------------------------------------------------
// Speaking to the assistant and speaking to Claude look and work the same.
Screen talkHome() { return Claude::state().one.key[0] ? Screen::CLAUDE_ONE : Screen::CHAT; }

bool startRecording(bool chat) {
  if (!requireLink()) return false;
  gRecChat = chat;
  if (chat && talkHome() == Screen::CLAUDE_ONE) {
    Claude::talk();
    Net::sendText(Claude::talkStart().c_str());
  } else {
    Net::sendText(chat ? "REC:START:CHAT" : "REC:START:NOTE");
  }
  Audio::start();
  go(chat ? Screen::CHAT_REC : Screen::REC);
  return true;
}

void finishRecording() {
  uint32_t ms = Audio::streamedMs();
  Audio::stop();
  UI::clearHold();
  gLinkWait = false;
  if (ms < (gRecChat ? MIN_TALK_MS : MIN_MEETING_MS)) {
    Net::sendText("REC:CANCEL");
    UI::toast(gRecChat ? "Hold D7 while you talk" : "Too short - nothing saved", Icon::MIC, 1700);
    go(gRecChat ? talkHome() : Screen::HOME);
    return;
  }
  Net::sendText("REC:END");
  Claude::talkOver();
  evt("sent %lu s of audio", (unsigned long)(ms / 1000));
  gOrigin = gRecChat ? talkHome() : Screen::HOME;
  gThinkAt = gNow;
  gThinkTimeout = gRecChat ? REPLY_TIMEOUT_MS : NOTES_TIMEOUT_MS;
  go(Screen::THINKING);
  UI::setStage(gRecChat ? "transcribing" : "notes");
}

void cancelRecording(const char* why) {
  Audio::stop();
  UI::clearHold();
  gLinkWait = false;
  Net::sendText("REC:CANCEL");
  UI::toast(why, Icon::CROSS, 1300);
  UI::react(React::Confused, 1200);
  go(gRecChat ? talkHome() : Screen::HOME);
}

void cancelThinking(const char* why) {
  Net::sendText("CANCEL");
  UI::toast(why, Icon::CROSS, 1600);
  UI::react(React::Confused, 1200);
  go(gOrigin);
}

void nextMood() {
  uint8_t m = (UI::mood() + 1) % 6;
  UI::setMood(m, true);
  evt("mood %s", UI::moodName(m));
}

// Hold-progress bar: shows what a long press will do before it happens.
void holdHint(Button& b, const char* label) {
  uint32_t h = b.heldFor(gNow);
  if (h >= HOLD_HINT_MS) UI::setHold(label, h, LONG_PRESS_MS);
}

// --------------------------------------------------------------------------
// Buttons, per screen
// --------------------------------------------------------------------------
void openClaude() {
  Claude::askList();
  go(Screen::CLAUDE);
}

void dropCard(const char* why) {                   // the command on the card is not sent
  Claude::answerCard(false);
  UI::toast(why, Icon::CROSS, 1500);
  go(Screen::CLAUDE_ONE);
}

void handleButtons() {
  const Claude::State& claude = Claude::state();
  bool any = false;
  for (Button* b : kButtons) {
    if (b->pressed()) { any = true; gPressAtUs = micros(); evt("btn %s down", b->name()); }
    if (b->released()) evt("btn %s up %lums", b->name(), (unsigned long)b->heldMs());
  }
  if (UI::notifyShowing() || !UI::panelOn()) gCoveredAt = gNow;
  if (any) {
    gLastInput = gNow;
    gLitForPopup = false;
  }
  UI::clearHold();
  if (any && !UI::panelOn()) {
    UI::setPanel(true);
    ignoreAll();
    if (UI::screen() == Screen::SLEEP) go(homeScreen());
    return;
  }
  if (any && UI::notifyShowing() && UI::screen() != Screen::CHOICE) {   // first press just closes the pop-up
    UI::dismissNotify();
    if (UI::screen() != Screen::CHAT_REC) ignoreAll();
    else for (Button* b : kButtons) if (b->pressed()) b->ignoreUntilRelease();   // letting go of D7 must still end the recording
    return;
  }

  switch (UI::screen()) {
    case Screen::SLEEP:
      if (any) {
        ignoreAll();
        go(homeScreen());
        UI::react(React::Surprised, 900);
      }
      break;

    case Screen::HOME:
      if (bTalk.pressed()) {
        startRecording(false);
        bTalk.ignoreUntilRelease();
      } else if (bSave.released()) {
        UI::setChatTurns(gChatTurns);
        go(Screen::CHAT);
      } else if (bNext.tapped()) {
        go(Screen::INFO);
      } else if (bNext.longReached()) {
        nextMood();
        gMoodRepeatAt = gNow + 900;
      } else if (bNext.isDown() && bNext.heldFor(gNow) >= LONG_PRESS_MS && gNow >= gMoodRepeatAt) {
        nextMood();               // keep holding to keep cycling
        gMoodRepeatAt = gNow + 900;
      } else if (bNext.isDown() && bNext.heldFor(gNow) < LONG_PRESS_MS) {
        holdHint(bNext, "mood");
      }
      break;

    case Screen::MUSIC:
      if (bTalk.tapped()) {
        Net::sendText("MEDIA:PREV");
        UI::musicButton(0);
      } else if (bSave.tapped()) {
        Net::sendText("MEDIA:TOGGLE");
        UI::musicButton(1);
      } else if (bNext.tapped()) {
        Net::sendText("MEDIA:NEXT");
        UI::musicButton(2);
      } else if (bNext.longReached()) {
        bNext.ignoreUntilRelease();
        go(Screen::INFO);
      } else if (bNext.isDown()) {
        holdHint(bNext, "status");
      }
      break;

    case Screen::CHOICE:
      if (bSave.tapped()) {                     // D7: call
        Net::sendText(("CHOICE:" + String(gChoiceId) + ":" + String(gChoiceIdx)).c_str());
        evt("call confirmed (%u)", (unsigned)gChoiceIdx);
        gChoiceId = -1;
        UI::toast("Calling...", Icon::CHECK, 1500);
        go(Screen::CHAT);
      } else if (bTalk.tapped() && gChoiceN > 1) {   // D6: next match
        gChoiceIdx = (gChoiceIdx + 1) % gChoiceN;
        UI::setChoiceIndex(gChoiceIdx);
      } else if (bNext.tapped()) {               // D10: cancel
        Net::sendText(("CHOICE:" + String(gChoiceId) + ":X").c_str());
        gChoiceId = -1;
        UI::toast("Cancelled", Icon::CROSS, 1200);
        go(Screen::CHAT);
      }
      break;

    case Screen::INFO:
      if (bTalk.pressed()) {                       // D6 on the status card: AI assistant <-> music player
        bTalk.ignoreUntilRelease();
        gMusicMode = !gMusicMode;
        UI::setMusicMode(gMusicMode);
        Net::sendText(gMusicMode ? "MODE:SET:music" : "MODE:SET:ai");
        UI::toast(gMusicMode ? "Music mode" : "AI assistant", Icon::INFO, 1300);
        evt("mode %s", gMusicMode ? "music" : "ai");
        go(homeScreen());
      } else if (bSave.pressed()) {                       // D7 on the status card: switch Wi-Fi
        bSave.ignoreUntilRelease();
        String next = Net::nextChoice();
        Net::useNetwork(next);
        gScreenAt = gNow;                          // keep the card up to watch it connect
        evt("wifi choice %s", next.length() ? next.c_str() : "Auto");
      } else if (any) {                            // D10: the clock
        ignoreAll();
        go(Screen::CLOCK);
      } else if (gNow - gScreenAt > INFO_SHOW_MS + 6000) {
        go(homeScreen());
      }
      break;

    case Screen::CLOCK:                            // stays until a button is pressed (or the screen goes dark)
      if (any) {
        ignoreAll();
        if (bNext.pressed() && Claude::paired()) openClaude();
        else go(homeScreen());
      }
      break;

    case Screen::CLAUDE:                           // the sessions on the laptop
      if (!claude.on || !claude.count) {           // nothing to choose from: as on the clock, any button leaves
        bool loading = claude.on && !claude.listed && gNow - gScreenAt < 1500;
        if (any && !loading) { ignoreAll(); go(homeScreen()); }
      } else if (bNext.tapped()) {
        Claude::choose(1);
      } else if (bTalk.tapped()) {
        Claude::choose(-1);
      } else if (bSave.released()) {
        Claude::open();
        go(Screen::CLAUDE_ONE);
      } else if (bNext.longReached()) {
        bNext.ignoreUntilRelease();
        go(homeScreen());
      } else if (bNext.isDown()) {
        holdHint(bNext, "exit");
      }
      break;

    case Screen::CLAUDE_ONE: {                     // one session: hold D7 to talk, D6 = last answer, D10 = back
      bool works = Claude::works(claude.one);
      if (bSave.pressed()) {
        bool ready = false;
        if (!bSave.byHand()) UI::toast("Press D7 on the keychain", Icon::INFO, 1800);      // it came over the network
        else if (Net::linkUp() && !claude.on) UI::toast("Laptop not connected", Icon::WIFI, 1800);
        else ready = startRecording(true);
        if (!ready) bSave.ignoreUntilRelease();
      } else if (bTalk.tapped()) {
        uint8_t pages = UI::claudePages();
        if (!pages) UI::toast(claude.loaded ? "No answer yet" : "Loading...", Icon::INFO, 1200);
        else Claude::setPage(claude.page < pages ? claude.page + 1 : 0);
      } else if (works && bTalk.longReached()) {
        bTalk.ignoreUntilRelease();
        if (!bTalk.byHand()) UI::toast("Press D6 on the keychain", Icon::INFO, 1800);
        else if (!Claude::stopWork()) UI::toast("Not connected", Icon::WIFI, 1800);
        else if (claude.one.mark != 'a') UI::toast("Stop requested", Icon::CROSS, 1200);   // its page says "Stopping" when the laptop does it
      } else if (works && bTalk.isDown()) {
        holdHint(bTalk, "stop");
      } else if (bNext.tapped()) {
        openClaude();
      } else if (bNext.longReached()) {
        bNext.ignoreUntilRelease();
        go(homeScreen());
      } else if (bNext.isDown()) {
        holdHint(bNext, "exit");
      }
      break;
    }

    case Screen::CLAUDE_ASK:                       // what was understood: nothing is sent before D7, nor before all of it was there to read
      if (bNext.released()) {                      // "no" always counts, and at once
        dropCard("Not sent");
      } else if (gNow - gScreenAt < 700) {         // pressed before anybody can have read it
        bTalk.ignoreUntilRelease();
        bSave.ignoreUntilRelease();
      } else if (bSave.pressed() && (gNow - gCoveredAt < 700 || (UI::claudeAllSeen() && gNow - gTurnedAt < 700))) {
        bSave.ignoreUntilRelease();                // the same: a pop-up was over it, or this is its last page
      } else if ((bSave.tapped() && !bSave.byHand()) || (bTalk.tapped() && !bTalk.byHand())) {     // it came over the network
        UI::claudeHint("Use its own buttons");
      } else if (bSave.longReached()) {            // to say it again, as on the page before? These words must not go then
        bSave.ignoreUntilRelease();
        UI::claudeHint("Tap D7, don't hold it");
      } else if (bTalk.tapped() || (bSave.tapped() && !UI::claudeAllSeen())) {
        UI::claudeMore();
        gTurnedAt = gNow;
      } else if (bSave.tapped()) {
        if (Claude::answerCard(true)) evt("claude: sent");
        else UI::toast("Not sent", Icon::CROSS, 1500);
        go(Screen::CLAUDE_ONE);
      }
      break;

    case Screen::REC:   // meeting recording
      if (bTalk.longReached()) {
        bTalk.ignoreUntilRelease();
        finishRecording();
        break;
      } else if (bTalk.tapped()) {
        bool p = !Audio::paused();
        Audio::setPaused(p);
        Net::sendText(p ? "REC:PAUSE" : "REC:RESUME");
        evt(p ? "recording paused" : "recording resumed");
      } else if (bTalk.isDown()) {
        holdHint(bTalk, "finish");
      }
      if (bNext.vlongReached()) {            // deliberate 3 s hold: a meeting is never lost by accident
        bNext.ignoreUntilRelease();
        cancelRecording("Discarded");
      } else if (bNext.longReached()) {
        UI::toast("Keep holding to discard", Icon::CROSS, 2000);
      } else if (bNext.tapped() || bSave.tapped()) {
        UI::toast("Hold D6 to finish", Icon::INFO, 1300);
      }
      break;

    case Screen::CHAT_REC:
      if (bSave.released()) finishRecording();
      else if (bNext.pressed()) {
        bNext.ignoreUntilRelease();
        bSave.ignoreUntilRelease();
        cancelRecording("Cancelled");
      }
      break;

    case Screen::THINKING:
      if (bNext.tapped() || bNext.longReached()) {
        bNext.ignoreUntilRelease();
        cancelThinking("Cancelled");
      }
      break;

    case Screen::REPLY:   // meeting notes summary (already saved on the phone)
      if (bTalk.pressed()) {
        startRecording(false);
        bTalk.ignoreUntilRelease();
      } else if (bSave.tapped() || bSave.longReleased()) {
        UI::toast("Already saved", Icon::CHECK, 1200);
      } else if (bNext.tapped()) {
        if (UI::nextPage()) UI::toast("Top", Icon::INFO, 500);
      } else if (bNext.longReached()) {
        bNext.ignoreUntilRelease();
        Net::sendText("CLEAR");
        UI::clearReply();
        go(homeScreen());
      } else if (bNext.isDown()) {
        holdHint(bNext, "close");
      }
      break;

    case Screen::CHAT:
      if (bSave.pressed()) {
        if (!startRecording(true)) bSave.ignoreUntilRelease();
      } else if (bTalk.tapped()) {
        if (!Net::sendText("CHAT:RESET")) requireLink();
      } else if (bNext.tapped()) {
        if (UI::hasReply()) {
          if (UI::nextPage()) UI::toast("Top", Icon::INFO, 500);
        } else {
          UI::toast("Hold D7 to talk", Icon::MIC, 1200);
        }
      } else if (bNext.longReached()) {
        bNext.ignoreUntilRelease();
        go(homeScreen());
      } else if (bNext.isDown()) {
        holdHint(bNext, "exit");
      }
      break;

    case Screen::BOOT:
      break;
  }
}

// --------------------------------------------------------------------------
// Timers
// --------------------------------------------------------------------------
void handleTimers() {
  if (UI::screen() == Screen::CHOICE && gNow - gScreenAt > CHOICE_MS) {
    Net::sendText(("CHOICE:" + String(gChoiceId) + ":X").c_str());
    gChoiceId = -1;
    UI::toast("No call made", Icon::CROSS, 1500);
    go(Screen::CHAT);
  }
  if (UI::screen() == Screen::CLAUDE_ASK && gNow - gScreenAt > CLAUDE_ASK_MS) dropCard("Not sent");
  // Untouched for a while: dark screen, later switch off. Never mid-meeting, while waiting for an
  // answer, or while the music screen is showing a song that is playing.
  Screen sc = UI::screen();
  bool busy = sc == Screen::REC || sc == Screen::CHAT_REC || sc == Screen::THINKING || gLinkWait ||
              (gMusicMode && UI::musicPlaying() && Net::linkUp());     // phone gone: nobody says when the song ends
  static uint32_t busyAt = 0;
  if (busy) busyAt = gNow;                       // "untouched" begins when this is over, not with the last press before it
  uint32_t idle = min(gNow - gLastInput, gNow - busyAt);
  if (busy || idle < AUTO_OFF_MS - 15000) gOffWarned = false;
  if (gLitForPopup && !UI::notifyShowing()) {
    gLitForPopup = false;
    if (UI::panelOn() && !gOffWarned) screenOff();
  }
  if (!busy && !gOffWarned && UI::panelOn() && idle > PANEL_OFF_MS && !UI::notifyShowing()) screenOff();
  if (!busy && !gOffWarned && idle > AUTO_OFF_MS - 15000) {
    gOffWarned = true;
    UI::setPanel(true);
    UI::toast("Turning off soon tap to stay on", Icon::INFO, 15000);
  }
  if (!busy && idle > AUTO_OFF_MS && !UI::notifyShowing()) powerOff("idle", "Unused - off");
  Screen s = UI::screen();
  if (s == Screen::REC || s == Screen::CHAT_REC) {
    UI::setRecording(gRecChat, Audio::paused(), Audio::streamedMs());
    if (Audio::streamedMs() >= (gRecChat ? (uint32_t)MAX_RECORD_MS : (uint32_t)MAX_MEETING_MS)) {
      UI::toast("Max length - finishing", Icon::MIC, 1200);
      finishRecording();
    }
    static uint32_t pausedAt = 0;
    if (!Audio::paused()) pausedAt = gNow;
    if (Audio::paused() && gNow - pausedAt > PAUSE_MAX_MS) {
      UI::toast("Paused for 2 h - finishing", Icon::MIC, 1200);
      finishRecording();
    }
    if (gLinkWait && gNow - gLinkLostAt > LINK_WAIT_MS) {     // the phone saves what it already has
      gLinkWait = false;
      Audio::stop();
      UI::toast("Link lost - notes saved so far", Icon::WIFI, 3000);
      go(homeScreen());
    }
  }
  if (s == Screen::THINKING && gNow - gThinkAt > gThinkTimeout) {
    Net::sendText("CANCEL");
    UI::toast("No answer - try again", Icon::CROSS, 2200);
    UI::react(React::Sad, 2000);
    go(gOrigin);
  }
  if ((s == Screen::REPLY || s == Screen::CHAT || s == Screen::CLAUDE || s == Screen::CLAUDE_ONE) && gNow - gLastInput > SCREEN_IDLE_MS)
    go(homeScreen());
  if (s == Screen::HOME && idle > SLEEP_AFTER_MS) {
    UI::setSleeping(true);
    go(Screen::SLEEP);
  }

  // Battery (only if a divider is wired, see config.h)
  if (gNow - gLastBattery > 10000 || gLastBattery == 0) {
    gLastBattery = gNow;
#if PIN_BATTERY >= 0
    uint32_t mv = 0;
    for (int i = 0; i < 8; i++) mv += analogReadMilliVolts(PIN_BATTERY);
    float v = mv / 8 * BATTERY_DIVIDER / 1000.0f;
    // Protect the cell: switch off before it is drained to the cut-off (> 2.5 V = a real reading).
    gLowBattery = (v > 2.5f && v < LOW_BATTERY_V) ? gLowBattery + 1 : 0;
    if (gLowBattery >= 3) powerOff("battery", "Battery low");
    // LiPo: 3.30 V = 0 %, 4.15 V = 100 % (roughly linear in the useful range)
    int pct = (int)((v - 3.30f) / (4.15f - 3.30f) * 100.0f);
    Net::status().batteryV = v;
    Net::status().batteryPct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
#endif
  }
  DeviceStatus& st = Net::status();
  st.screen = UI::screenName();
  st.mood = UI::mood();
  st.drops = Audio::drops();
}

// --------------------------------------------------------------------------
// Messages from the phone server
// --------------------------------------------------------------------------
bool busyRecording() {
  Screen s = UI::screen();
  return s == Screen::REC || s == Screen::CHAT_REC;
}
// A command for Claude is being recognised or waits for D7: nothing else may take the screen.
bool forClaude() { return UI::screen() == Screen::CLAUDE_ASK || Claude::state().talking; }
bool idleScreen() {
  Screen s = UI::screen();
  return s == Screen::HOME || s == Screen::MUSIC || s == Screen::CHAT || s == Screen::REPLY || s == Screen::INFO || s == Screen::SLEEP ||
         s == Screen::CLOCK;
}

void showChatReply(const String& text) {
  gChatTurns++;
  UI::setChatTurns(gChatTurns);
  UI::setReply(text.c_str(), true);
  go(Screen::CHAT);
}

void remoteButton(const String& spec, bool cable) {   // "D6:down"
  int c = spec.indexOf(':');
  String name = spec.substring(0, c), act = spec.substring(c + 1);
  Button* b = name == "D6" ? &bTalk : name == "D7" ? &bSave : name == "D10" ? &bNext : name == "BOOT" ? &bPower : nullptr;
  if (!b) return;
  if (act == "down") b->virtualDown(cable);
  else if (act == "up") b->virtualUp();
  else if (act == "tap") b->pulse(120, cable);
  else if (act == "long") b->pulse(1100, cable);
  else if (act == "vlong") b->pulse(3300, cable);
}

// From the laptop, through the phone.
void onClaude(const String& m) {
  Claude::News news = Claude::onPhone(m);
  Screen s = UI::screen();
  bool lit = UI::panelOn() && !gLitForPopup;       // somebody may be looking at the page itself
  switch (news.what) {
    case Claude::Event::None:
      break;
    case Claude::Event::Off: {                     // the pages say so themselves
      const char* why = "Laptop gone - not sent";
      if (Claude::lostCommand()) UI::toast("Laptop gone - maybe not sent", Icon::CROSS, 4000);
      if (s == Screen::CLAUDE_ASK) dropCard(why);
      else if (Claude::state().talking && s == Screen::CHAT_REC) cancelRecording(why);
      else if (Claude::state().talking && s == Screen::THINKING) cancelThinking(why);
      break;
    }
    case Claude::Event::Opened:
      if (Claude::state().one.fresh && s == Screen::CLAUDE_ONE && lit) Claude::setPage(1);
      break;
    case Claude::Event::Ask:
      bTalk.ignoreUntilRelease();
      bSave.ignoreUntilRelease();
      gLastInput = gNow;
      UI::setClaudeCard(CLAUDE_ASK_MS);
      go(Screen::CLAUDE_ASK);
      break;
    case Claude::Event::Done:
      if (news.open && s == Screen::CLAUDE_ONE && lit) {
        Claude::setPage(1);
        gLastInput = gNow;
      } else {
        popup("Claude", news.title, news.text, true);
        Claude::announced(news.key);
      }
      break;
    case Claude::Event::Popup:                     // its own page says it anyway
      if (!(news.open && s == Screen::CLAUDE_ONE && lit)) popup("Claude", news.title, news.text, true);
      break;
    case Claude::Event::Failed:
      UI::toast(news.text, Icon::CROSS, 2800);
      if (s == Screen::THINKING && Claude::state().talking) go(Screen::CLAUDE_ONE);
      break;
  }
}

void onServer(const String& m) {
  if (m.startsWith("WELCOME")) Clock::fromWelcome(m);
  if (m.startsWith("STAT") || m == "PONG" || m.startsWith("WELCOME")) return;
  if (m.startsWith("CC:")) { onClaude(m); return; }
  Serial.printf("[srv] %s\n", m.substring(0, 90).c_str());

  if (m == "@LINK:1") {
    if (gLinkWait && UI::screen() == Screen::REC) {
      gLinkWait = false;
      Net::sendText("REC:CONTINUE:NOTE");
      Net::sendText(Audio::paused() ? "REC:PAUSE" : "REC:RESUME");     // the phone can't know: D6 also works without the link
      UI::toast(Audio::paused() ? "Reconnected - still paused" : "Reconnected - still recording", Icon::WIFI, 1800);
      evt("meeting continues after reconnect");
      return;
    }
    UI::toast("Phone connected", Icon::WIFI, 1300);
    if (UI::screen() == Screen::HOME) UI::react(React::Joy, 1200);
  } else if (m == "@LINK:0") {
    Claude::linkDown();
    if (Claude::lostCommand()) UI::toast("Phone gone - maybe not sent", Icon::CROSS, 4000);
    if (UI::screen() == Screen::CLAUDE_ASK) dropCard("Connection lost - not sent");
    if (UI::screen() == Screen::REC) {           // meeting: keep going, continue when the phone is back
      gLinkWait = true;
      gLinkLostAt = gNow;
      UI::setLiveText("phone link lost - reconnecting...");
      return;
    }
    if (busyRecording()) Audio::stop();
    if (busyRecording() || UI::screen() == Screen::THINKING) {
      UI::toast("Connection lost", Icon::WIFI, 2000);
      UI::react(React::Sad, 1500);
      go(Claude::state().talking ? Screen::CLAUDE_ONE : homeScreen());
    }
  } else if (m == "@FOUND") {
    UI::toast("Found the phone", Icon::WIFI, 1300);
  } else if (m.startsWith("@WIFI:1 ")) {
    evt("wifi joined %s", m.c_str() + 8);
    Clock::online();
  } else if (m.startsWith("@WIFI:TRY ")) {
    Serial.printf("[wifi] trying %s\n", m.c_str() + 10);
  } else if (m.startsWith("@WIFI:FAIL ")) {
    String t = m.substring(11);                 // "ASHWIN: wrong password?"
    UI::toast(t.c_str(), Icon::WIFI, 2600);
    evt("wifi problem %s", t.c_str());
  } else if (m.startsWith("@WIFI:SWITCH ")) {
    String t = "No brain on " + m.substring(13) + " - trying others";
    UI::toast(t.c_str(), Icon::WIFI, 2200);
  } else if (m.startsWith("MODE:")) {
    bool music = m.substring(5) == "music";
    if (music != gMusicMode) {
      gMusicMode = music;
      UI::setMusicMode(music);
      Screen sc = UI::screen();
      if (sc == Screen::HOME || sc == Screen::MUSIC || sc == Screen::SLEEP || sc == Screen::INFO || sc == Screen::CLOCK) go(homeScreen());
      UI::toast(music ? "Music mode" : "AI assistant", Icon::INFO, 1300);
    }
  } else if (m.startsWith("NP:")) {
    // NP:<playing>|<pos>|<dur>|<app>|<title>|<artist>   (NP: alone = nothing playing)
    String body = m.substring(3);
    if (!body.length()) { UI::setMusic(false, false, 0, 0, "", "", ""); gMusicTitleSeen = ""; return; }
    String f[6];
    int start = 0;
    for (int i = 0; i < 6; i++) {
      int bar = i < 5 ? body.indexOf('|', start) : -1;
      f[i] = bar < 0 ? body.substring(start) : body.substring(start, bar);
      start = bar < 0 ? body.length() : bar + 1;
    }
    UI::setMusic(true, f[0] == "1", f[1].toInt(), f[2].toInt(), f[3].c_str(), f[4].c_str(), f[5].c_str());
    if (f[4] != gMusicTitleSeen) {               // a new song: a small note on the eyes in AI mode
      bool first = gMusicTitleSeen.length() == 0;
      gMusicTitleSeen = f[4];
      if (!first && !gMusicMode && f[0] == "1" && UI::screen() == Screen::HOME) {
        String t = "Now: " + f[4];
        UI::toast(t.c_str(), Icon::INFO, 2500);
      }
    }
  } else if (m.startsWith("TIME:")) {            // <unix seconds>|<minutes ahead of UTC>|<12 or 24>
    Clock::fromPhone(m.substring(5));
  } else if (m.startsWith("LANG:")) {
    UI::setLanguage(m.c_str() + 5);
  } else if (m.startsWith("@WIFI:USE ")) {
    String t = "Wi-Fi: " + m.substring(10);
    UI::toast(t.c_str(), Icon::WIFI, 1800);
  } else if (m.startsWith("@NET:ADDED ")) {
    String t = "Wi-Fi saved: " + m.substring(11);
    UI::toast(t.c_str(), Icon::WIFI, 1800);
  } else if (m.startsWith("@NET:FAIL")) {
    UI::toast("Wi-Fi not saved", Icon::CROSS, 1800);
  } else if (m.startsWith("STAGE:")) {
    if (UI::screen() != Screen::THINKING && idleScreen()) {   // a question sent from the phone app
      gOrigin = UI::screen() == Screen::CHAT ? Screen::CHAT : Screen::HOME;
      gThinkAt = gNow;
      gThinkTimeout = NOTES_TIMEOUT_MS;
      go(Screen::THINKING);
    }
    if (UI::screen() == Screen::THINKING) UI::setStage(m.c_str() + 6);
  } else if (m.startsWith("PARTIAL:")) {
    if (busyRecording() || UI::screen() == Screen::THINKING) UI::setLiveText(m.c_str() + 8);
    if (UI::screen() == Screen::THINKING) UI::setHeard(m.c_str() + 8);
  } else if (m.startsWith("HEARD:")) {
    UI::setHeard(m.c_str() + 6);
  } else if (m.startsWith("REPLY:NOTE:")) {
    if (busyRecording() || forClaude()) return;
    gLastInput = gNow;
    UI::setReply(m.c_str() + 11, false);
    go(Screen::REPLY);
  } else if (m.startsWith("REPLY:CHAT:")) {
    if (busyRecording() || forClaude()) return;
    gLastInput = gNow;
    showChatReply(m.substring(11));
  } else if (m.startsWith("NAME:")) {
    UI::setAiName(m.c_str() + 5);
  } else if (m.startsWith("NOTIF:")) {
    // NOTIF:<app>|<title>|<text>
    String b = m.substring(6);
    int p1 = b.indexOf('|'), p2 = p1 < 0 ? -1 : b.indexOf('|', p1 + 1);
    if (p1 < 0 || p2 < 0) return;
    popup(b.substring(0, p1).c_str(), b.substring(p1 + 1, p2).c_str(), b.substring(p2 + 1).c_str());
  } else if (m.startsWith("CHOICE:")) {
    // CHOICE:<id>|<kind>|<name>~<sub>|<name>~<sub>...   (from AI Chat: "call Rahul")
    if (busyRecording() || forClaude()) return;
    String b = m.substring(7);
    int bar = b.indexOf('|');
    if (bar < 0) return;
    gChoiceId = b.substring(0, bar).toInt();
    b = b.substring(bar + 1);
    bar = b.indexOf('|');
    String kind = bar < 0 ? b : b.substring(0, bar);
    String names[4], subs[4];
    uint8_t n = 0;
    while (bar >= 0 && n < 4) {
      int next = b.indexOf('|', bar + 1);
      String opt = next < 0 ? b.substring(bar + 1) : b.substring(bar + 1, next);
      int t = opt.indexOf('~');
      names[n] = t < 0 ? opt : opt.substring(0, t);
      subs[n] = t < 0 ? "" : opt.substring(t + 1);
      n++;
      bar = next;
    }
    if (!n) return;
    const char* np[4];
    const char* sp[4];
    for (uint8_t i = 0; i < n; i++) { np[i] = names[i].c_str(); sp[i] = subs[i].c_str(); }
    gChoiceN = n;
    gChoiceIdx = 0;
    UI::setChoice(kind.c_str(), n, np, sp, CHOICE_MS);
    gLastInput = gNow;
    go(Screen::CHOICE);
  } else if (m.startsWith("PUSH:CHAT:")) {
    if (!idleScreen()) return;
    gLastInput = gNow;
    showChatReply(m.substring(10));
    UI::toast("From your phone", Icon::CHAT, 1200);
  } else if (m.startsWith("ERR:")) {
    UI::toast(m.c_str() + 4, Icon::CROSS, 2800);
    UI::react(React::Sad, 2200);
    if (UI::screen() == Screen::THINKING) go(gOrigin);
  } else if (m == "SAVED") {
    UI::setSaved(true);
    UI::toast("Saved to notes", Icon::CHECK, 1500);
    UI::react(React::Joy, 1500);
  } else if (m.startsWith("SAVE_FAIL:")) {
    UI::toast(m.c_str() + 10, Icon::CROSS, 1800);
  } else if (m == "CHAT_RESET") {
    gChatTurns = 0;
    UI::setChatTurns(0);
    if (UI::screen() == Screen::CHAT) {
      UI::clearReply();
      UI::toast("New topic", Icon::CHAT, 1300);
    }
  } else if (m.startsWith("BTN:")) {
    remoteButton(m.substring(4), false);
  } else if (m.startsWith("MOOD:")) {
    if (UI::screen() == Screen::SLEEP) go(homeScreen());
    UI::setMood(m.substring(5).toInt(), UI::screen() == Screen::HOME);
    gLastInput = gNow;
  }
}

}  // namespace

// ============================================================================
namespace App {

void begin(bool bootHeld) {
  Clock::begin();
  Claude::begin();
  for (Button* b : kButtons) b->begin();
  bPower.begin(bootHeld);                  // still held from switching on: that must not switch off again
  gNow = millis();
  gLastInput = gNow;
  go(homeScreen());
}

void loop(uint32_t now) {
  gNow = now;
  for (Button* b : kButtons) b->update(now);
  bPower.update(now);
  String msg;
  for (int i = 0; i < 6 && Net::poll(msg); i++) onServer(msg);
  Claude::loop();
  handleButtons();
  handlePower();
  handleTimers();
}

void serialCommand(const String& raw) {
  String line = raw;
  line.trim();
  if (!line.length()) return;
  String up = line;
  up.toUpperCase();

  if (up == "HELP") {
    Serial.println(F("Commands:\n"
                     "  STATUS                 connection + state\n"
                     "  TEXT:<text>            turn typed text into saved notes\n"
                     "  CHAT:<message>         ask in AI Chat mode\n"
                     "  BTN D6|D7|D10 tap|long|vlong|down|up\n"
                     "  MOOD <0-5>             Neutral Happy Curious Annoyed Sad Sleepy\n"
                     "  SHOT                   dump the OLED buffer as hex\n"
                     "  CLOCK                  show the clock; prints the time, the zone and who set it\n"
                     "  CLAUDE                 the sessions on the laptop; prints whether it is connected\n"
                     "  CLAUDE-KEY <key>|OFF   used by laptop_helper/claude_helper.py pair\n"
                     "  WIFI <ssid>|<password> remember a Wi-Fi network (max 5)\n"
                     "  WIFI-DEL <ssid>        forget a network\n"
                     "  WIFI-LIST              saved networks\n"
                     "  RESCAN                 rejoin the strongest saved network\n"
                     "  WIFI-USE <ssid>        stick to this network (WIFI-USE alone = automatic)\n"
                     "  SERVER <ip>            save phone server IP and reconnect\n"
                     "  POWEROFF               switch off (hold BOOT 1 s to switch on)\n"
                     "  REBOOT"));
  } else if (up == "POWEROFF") {
    powerOff("console", "Powering off");
  } else if (up == "STATUS") {
    Serial.printf("[status] fw %s screen %s mood %s\n", FW_VERSION, UI::screenName(), UI::moodName(UI::mood()));
    Serial.printf("[status] wifi %s (%s) rssi %d ip %s\n", Net::wifiUp() ? "up" : "down", Net::wifiSsid().c_str(),
                  Net::rssi(), Net::ip().c_str());
    Serial.printf("[status] saved networks: %s | choice: %s\n", Net::networkList().c_str(),
                  Net::preferredNetwork().length() ? Net::preferredNetwork().c_str() : "Auto");
    Serial.printf("[status] server %s link %s mirror %s\n", Net::serverHost().c_str(), Net::linkUp() ? "up" : "down",
                  Net::mirrorOn() ? "on" : "off");
    Serial.printf("[status] heap %u mic level %u drops %lu\n", (unsigned)ESP.getFreeHeap(), Audio::level(),
                  (unsigned long)Audio::drops());
    uint32_t win = millis() - gPerf.windowStart;
    if (gPerf.loops && win) {
      Serial.printf("[perf] %.1f s window: loop avg %.1f ms max %.1f ms (%lu loops/s) | display %.1f fps, push avg %.1f ms max %.1f ms\n",
                    win / 1000.0, gPerf.loopUsSum / 1000.0 / gPerf.loops, gPerf.loopUsMax / 1000.0,
                    (unsigned long)(gPerf.loops * 1000UL / win), gPerf.pushes * 1000.0 / win,
                    gPerf.pushes ? gPerf.pushUsSum / 1000.0 / gPerf.pushes : 0.0, gPerf.pushUsMax / 1000.0);
    }
    gPerf.reset();
  } else if (up.startsWith("TEXT:") || up.startsWith("CHAT:")) {
    bool chat = up.startsWith("CHAT:");
    String q = line.substring(5);
    q.trim();
    if (!q.length()) return;
    if (!requireLink()) { Serial.println("[cmd] not connected to the phone server"); return; }
    String out = String(chat ? "ASK:CHAT:" : "ASK:NOTE:") + q;
    Net::sendText(out.c_str());
    gOrigin = chat ? Screen::CHAT : Screen::HOME;
    gThinkAt = gNow;
    gThinkTimeout = chat ? REPLY_TIMEOUT_MS : NOTES_TIMEOUT_MS;
    go(Screen::THINKING);
    UI::setStage(chat ? "thinking" : "notes");
    UI::setHeard(q.c_str());
  } else if (up.startsWith("BTN ")) {
    String rest = line.substring(4);
    rest.trim();
    rest.replace(' ', ':');
    rest.toUpperCase();
    int c = rest.indexOf(':');
    String spec = rest.substring(0, c + 1);
    String act = rest.substring(c + 1);
    act.toLowerCase();
    remoteButton(spec + act, true);
  } else if (up.startsWith("MOOD")) {
    UI::setMood(line.substring(4).toInt(), true);
  } else if (up == "CLOCK") {
    Serial.printf("[clock] %s\n", Clock::describe().c_str());
    if (idleScreen()) go(Screen::CLOCK);
  } else if (up == "CLAUDE") {
    Serial.printf("[claude] %s\n", Claude::describe().c_str());
    if (idleScreen() && Claude::paired()) { gLastInput = gNow; openClaude(); }
  } else if (up.startsWith("CLAUDE-KEY ")) {
    Serial.println(Claude::setKey(up.substring(11)) ? "[claude] key saved" : "[claude] that is not a key");
  } else if (up == "SHOT") {
    const uint8_t* b = UI::buffer();
    Serial.print("SHOT:");
    for (int i = 0; i < 1024; i++) Serial.printf("%02x", b[i]);
    Serial.println();
  } else if (up.startsWith("WIFI-DEL ")) {
    String ssid = line.substring(9);
    ssid.trim();
    Serial.println(Net::removeNetwork(ssid) ? "[cmd] network removed" : "[cmd] not found (or it is the last one)");
  } else if (up == "WIFI-LIST") {
    Serial.printf("[cmd] saved networks: %s\n", Net::networkList().c_str());
  } else if (up.startsWith("WIFI-USE")) {
    String ssid = line.substring(8);
    ssid.trim();
    Net::useNetwork(ssid);
    Serial.printf("[cmd] Wi-Fi choice: %s\n", ssid.length() ? ssid.c_str() : "Auto");
  } else if (up == "RESCAN") {
    Net::rescan();
    Serial.println("[cmd] rescanning Wi-Fi");
  } else if (up.startsWith("WIFI ")) {
    String rest = line.substring(5);
    int bar = rest.indexOf('|');
    if (bar < 0) { Serial.println("usage: WIFI ssid|password"); return; }
    bool ok = Net::addNetwork(rest.substring(0, bar), rest.substring(bar + 1));
    Serial.println(ok ? "[cmd] network saved - used whenever it is in range" : "[cmd] invalid ssid/password");
  } else if (up.startsWith("SERVER ")) {
    String host = line.substring(7);
    host.trim();
    Net::setServer(host);
    Serial.printf("[cmd] server set to %s\n", host.c_str());
  } else if (up == "REBOOT") {
    ESP.restart();
  } else {
    Serial.printf("[cmd] unknown: %s (try HELP)\n", line.c_str());
  }
}

}  // namespace App
