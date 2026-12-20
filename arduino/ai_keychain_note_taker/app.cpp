#include "app.h"

#include <stdarg.h>
#include "audio.h"
#include "buttons.h"
#include "config.h"
#include "net.h"
#include "perf.h"
#include "ui.h"

namespace {

Button bTalk(PIN_BTN_TALK, "D6");
Button bSave(PIN_BTN_SAVE, "D7");
Button bNext(PIN_BTN_NEXT, "D10");
Button* const kButtons[] = {&bTalk, &bSave, &bNext};

uint32_t gNow = 0;
uint32_t gLastInput = 0;       // last button press or incoming reply
uint32_t gScreenAt = 0;        // when the current screen was entered
uint32_t gThinkAt = 0;
uint32_t gMoodRepeatAt = 0;
uint32_t gLastBattery = 0;
Screen gOrigin = Screen::HOME; // where THINKING returns to
bool gRecChat = false;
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
  if (gPressAtUs) {
    Net::status().btnMs = (micros() - gPressAtUs) / 1000.0f;
    Serial.printf("[perf] button -> screen change %.1f ms\n", Net::status().btnMs);
    gPressAtUs = 0;
  }
  if (s != UI::screen()) {
    UI::setScreen(s);
    gScreenAt = gNow;
    evt("screen %s", UI::screenName());
  }
}

void ignoreAll() {
  for (Button* b : kButtons) b->ignoreUntilRelease();
}

bool requireLink() {
  if (Net::linkUp()) return true;
  UI::toast(Net::wifiUp() ? "Phone server offline" : "No Wi-Fi", Icon::WIFI, 1800);
  UI::react(React::Sad, 1500);
  return false;
}

// --------------------------------------------------------------------------
// Recording
// --------------------------------------------------------------------------
bool startRecording(bool chat) {
  if (!requireLink()) return false;
  gRecChat = chat;
  Net::sendText(chat ? "REC:START:CHAT" : "REC:START:NOTE");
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
    go(gRecChat ? Screen::CHAT : Screen::HOME);
    return;
  }
  Net::sendText("REC:END");
  evt("sent %lu s of audio", (unsigned long)(ms / 1000));
  gOrigin = gRecChat ? Screen::CHAT : Screen::HOME;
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
  go(gRecChat ? Screen::CHAT : Screen::HOME);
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
void handleButtons() {
  bool any = false;
  for (Button* b : kButtons) {
    if (b->pressed()) { any = true; gPressAtUs = micros(); evt("btn %s down", b->name()); }
    if (b->released()) evt("btn %s up %lums", b->name(), (unsigned long)b->heldMs());
  }
  if (any) gLastInput = gNow;
  UI::clearHold();

  switch (UI::screen()) {
    case Screen::SLEEP:
      if (any) {
        ignoreAll();
        go(Screen::HOME);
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

    case Screen::INFO:
      if (bSave.pressed()) {                       // D7 on the status card: switch Wi-Fi
        bSave.ignoreUntilRelease();
        String next = Net::nextChoice();
        Net::useNetwork(next);
        gScreenAt = gNow;                          // keep the card up to watch it connect
        evt("wifi choice %s", next.length() ? next.c_str() : "Auto");
      } else if (any) {
        ignoreAll();
        go(Screen::HOME);
      } else if (gNow - gScreenAt > INFO_SHOW_MS + 6000) {
        go(Screen::HOME);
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
        go(Screen::HOME);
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
        go(Screen::HOME);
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
  Screen s = UI::screen();
  if (s == Screen::REC || s == Screen::CHAT_REC) {
    UI::setRecording(gRecChat, Audio::paused(), Audio::streamedMs());
    if (Audio::streamedMs() >= (gRecChat ? (uint32_t)MAX_RECORD_MS : (uint32_t)MAX_MEETING_MS)) {
      UI::toast("Max length - finishing", Icon::MIC, 1200);
      finishRecording();
    }
    if (gLinkWait && gNow - gLinkLostAt > LINK_WAIT_MS) {     // the phone saves what it already has
      gLinkWait = false;
      Audio::stop();
      UI::toast("Link lost - notes saved so far", Icon::WIFI, 3000);
      go(Screen::HOME);
    }
  }
  if (s == Screen::THINKING && gNow - gThinkAt > gThinkTimeout) {
    Net::sendText("CANCEL");
    UI::toast("No answer - try again", Icon::CROSS, 2200);
    UI::react(React::Sad, 2000);
    go(gOrigin);
  }
  if ((s == Screen::REPLY || s == Screen::CHAT) && gNow - gLastInput > SCREEN_IDLE_MS) go(Screen::HOME);
  if (s == Screen::HOME && gNow - gLastInput > SLEEP_AFTER_MS) {
    UI::setSleeping(true);
    go(Screen::SLEEP);
  }

  // Battery (only if a divider is wired, see config.h)
  if (gNow - gLastBattery > 10000 || gLastBattery == 0) {
    gLastBattery = gNow;
#if PIN_BATTERY >= 0
    float v = analogReadMilliVolts(PIN_BATTERY) * BATTERY_DIVIDER / 1000.0f;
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
bool idleScreen() {
  Screen s = UI::screen();
  return s == Screen::HOME || s == Screen::CHAT || s == Screen::REPLY || s == Screen::INFO || s == Screen::SLEEP;
}

void showChatReply(const String& text) {
  gChatTurns++;
  UI::setChatTurns(gChatTurns);
  UI::setReply(text.c_str(), true);
  go(Screen::CHAT);
}

void remoteButton(const String& spec) {   // "D6:down"
  int c = spec.indexOf(':');
  String name = spec.substring(0, c), act = spec.substring(c + 1);
  Button* b = name == "D6" ? &bTalk : name == "D7" ? &bSave : name == "D10" ? &bNext : nullptr;
  if (!b) return;
  if (act == "down") b->virtualDown();
  else if (act == "up") b->virtualUp();
  else if (act == "tap") b->pulse(120);
  else if (act == "long") b->pulse(1100);
  else if (act == "vlong") b->pulse(3300);
}

void onServer(const String& m) {
  if (m.startsWith("STAT") || m == "PONG" || m.startsWith("WELCOME")) return;
  Serial.printf("[srv] %s\n", m.substring(0, 90).c_str());

  if (m == "@LINK:1") {
    if (gLinkWait && UI::screen() == Screen::REC) {
      gLinkWait = false;
      Net::sendText("REC:CONTINUE:NOTE");
      UI::toast("Reconnected - still recording", Icon::WIFI, 1800);
      evt("meeting continues after reconnect");
      return;
    }
    UI::toast("Phone connected", Icon::WIFI, 1300);
    if (UI::screen() == Screen::HOME) UI::react(React::Joy, 1200);
  } else if (m == "@LINK:0") {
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
      go(Screen::HOME);
    }
  } else if (m == "@FOUND") {
    UI::toast("Found the phone", Icon::WIFI, 1300);
  } else if (m.startsWith("@WIFI:1 ")) {
    evt("wifi joined %s", m.c_str() + 8);
  } else if (m.startsWith("@WIFI:TRY ")) {
    Serial.printf("[wifi] trying %s\n", m.c_str() + 10);
  } else if (m.startsWith("@WIFI:FAIL ")) {
    String t = m.substring(11);                 // "ASHWIN: wrong password?"
    UI::toast(t.c_str(), Icon::WIFI, 2600);
    evt("wifi problem %s", t.c_str());
  } else if (m.startsWith("@WIFI:SWITCH ")) {
    String t = "No brain on " + m.substring(13) + " - trying others";
    UI::toast(t.c_str(), Icon::WIFI, 2200);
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
    if (busyRecording()) return;
    gLastInput = gNow;
    UI::setReply(m.c_str() + 11, false);
    go(Screen::REPLY);
  } else if (m.startsWith("REPLY:CHAT:")) {
    if (busyRecording()) return;
    gLastInput = gNow;
    showChatReply(m.substring(11));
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
    remoteButton(m.substring(4));
  } else if (m.startsWith("MOOD:")) {
    if (UI::screen() == Screen::SLEEP) go(Screen::HOME);
    UI::setMood(m.substring(5).toInt(), UI::screen() == Screen::HOME);
    gLastInput = gNow;
  }
}

}  // namespace

// ============================================================================
namespace App {

void begin() {
  for (Button* b : kButtons) b->begin();
  gNow = millis();
  gLastInput = gNow;
  go(Screen::HOME);
}

void loop(uint32_t now) {
  gNow = now;
  for (Button* b : kButtons) b->update(now);
  String msg;
  for (int i = 0; i < 6 && Net::poll(msg); i++) onServer(msg);
  handleButtons();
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
                     "  WIFI <ssid>|<password> remember a Wi-Fi network (max 5)\n"
                     "  WIFI-DEL <ssid>        forget a network\n"
                     "  WIFI-LIST              saved networks\n"
                     "  RESCAN                 rejoin the strongest saved network\n"
                     "  WIFI-USE <ssid>        stick to this network (WIFI-USE alone = automatic)\n"
                     "  SERVER <ip>            save phone server IP and reconnect\n"
                     "  REBOOT"));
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
    remoteButton(spec + act);
  } else if (up.startsWith("MOOD")) {
    UI::setMood(line.substring(4).toInt(), true);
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
