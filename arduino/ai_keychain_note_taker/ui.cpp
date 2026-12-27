#include "ui.h"

#include "audio.h"
#include "claude.h"
#include "config.h"
#include "net.h"
#include "perf.h"
#include "wallclock.h"

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>

// ---------------------------------------------------------------------------
// Display with a frame hook. RoboEyes is a template over the display type, so
// its internal display() call lands here too: overlays + mirror for free.
// ---------------------------------------------------------------------------
static void drawOverlays();
static bool notForTheMirror();

class Oled : public Adafruit_SH1106G {
 public:
  Oled() : Adafruit_SH1106G(128, 64, &Wire, -1, 400000UL, 400000UL) {}
  void display() {
    drawOverlays();
    uint32_t t0 = micros();
    Adafruit_SH1106G::display();
    uint32_t us = micros() - t0;
    gPerf.pushes++;
    gPerf.pushUsSum += us;
    if (us > gPerf.pushUsMax) gPerf.pushUsMax = us;
    if (!notForTheMirror()) Net::offerFrame(getBuffer());
  }
};

static Oled oled;

// RoboEyes defines short macros (N, E, S, ON, OFF, DEFAULT...), so it is only
// ever included in this file, after everything else.
#include <FluxGarage_RoboEyes.h>
static RoboEyes<Oled> eyes(oled);

static constexpr uint16_t WHITE = SH110X_WHITE;
static constexpr uint16_t BLACK = SH110X_BLACK;
static constexpr uint16_t INVERT = SH110X_INVERSE;
static constexpr int EYES_H = 54;          // eyes live in the top 54 px; caption band below

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
static Screen gScreen = Screen::BOOT;
static uint32_t gNow = 0, gLastCustomFrame = 0, gScreenSince = 0;

// reply
static char gReply[1100];
static uint16_t gLineStart[140];
static uint8_t gLineLen[140];
static uint8_t gLines = 0, gPage = 0;
static bool gReplyChat = false, gSaved = false, gHasReply = false;
static float gScrollPx = 0;
static uint16_t gTurns = 0;
static constexpr int COLS = 20, LINES_PER_PAGE = 6, LINE_H = 9, BODY_Y = 11;

// music
static bool gMusicActive = false, gMusicPlaying = false, gMusicModeUi = false;
static bool gMusicAsked = false;                  // "playing" is only what D7 asked for, the phone has not said so yet
static uint32_t gMusicPos = 0, gMusicDur = 0, gMusicAt = 0, gMusicTitleAt = 0;
static char gMusicApp[18] = "", gMusicTitle[64] = "", gMusicArtist[64] = "";

// language tag ("" = English)
static char gLang[4] = "";

// the assistant's name ("Mimo"), and in capitals for headers
static char gAiName[13] = "Mimo", gAiCaps[13] = "MIMO";

// recording
static bool gRecChat = false, gRecPaused = false;
static uint32_t gRecMs = 0, gLastWaveAt = 0;
static uint8_t gWave[42];
static uint8_t gWaveHead = 0;
static char gLive[200] = "";

// thinking
static char gStage[24] = "Thinking";
static char gHeard[220] = "";
static uint32_t gHeardAt = 0, gLastGaze = 0;
static bool gGazeLeft = false;

// panel power
static bool gPanelOff = false;

// phone actions: notification pop-up + call confirmation
static char gNotifApp[16] = "", gNotifTitle[42] = "", gNotifText[124] = "";
static uint32_t gNotifAt = 0;
static bool gNotifOn = false, gNotifSecret = false;
static constexpr uint32_t NOTIF_MS = 6000;
static char gChoiceKind[8] = "";
static char gChoiceName[4][42], gChoiceSub[4][32];
static uint8_t gChoiceN = 0, gChoiceIdx = 0;
static uint32_t gChoiceAt = 0, gChoiceMs = 1;

// the command for Claude that waits for D7
static uint32_t gCardMs = 1;
static uint8_t gCardPage = 0, gCardPages = 1, gCardSeen = 1;      // the page shown, of how many, and how many were shown so far
static const char* gCardHint = nullptr;
static uint32_t gCardHintAt = 0;

// overlays
static char gToast[48] = "";
static Icon gToastIcon = Icon::NONE;
static uint32_t gToastAt = 0, gToastMs = 0;
static const char* gHoldLabel = nullptr;
static uint32_t gHoldMs = 0, gHoldTarget = 1;
static char gCaption[32] = "";
static uint32_t gCaptionUntil = 0;

// eyes
static uint8_t gMood = 0;
static bool gReacting = false, gSleeping = false;
static uint32_t gReactUntil = 0;

static const char* const kMoodNames[] = {"Neutral", "Happy", "Curious", "Annoyed", "Sad", "Sleepy"};

// ---------------------------------------------------------------------------
// Small drawing helpers
// ---------------------------------------------------------------------------
static void text(int x, int y, const char* s, uint16_t color = WHITE) {
  oled.setTextSize(1);
  oled.setTextColor(color);
  oled.setCursor(x, y);
  oled.print(s);
}
static int textW(const char* s) { return strlen(s) * 6; }
static void centerText(int y, const char* s, uint16_t color = WHITE) { text((128 - textW(s)) / 2, y, s, color); }
static void rightText(int xRight, int y, const char* s, uint16_t color = WHITE) { text(xRight - textW(s), y, s, color); }

static void headerBar(const char* left, const char* right) {
  oled.fillRect(0, 0, 128, 10, WHITE);
  text(2, 1, left, BLACK);
  if (right) rightText(126, 1, right, BLACK);
}

static void drawIcon(Icon ic, int x, int y, uint16_t c = WHITE) {  // 12x12 box at x,y
  switch (ic) {
    case Icon::CHECK:
      for (int i = 0; i < 2; i++) {
        oled.drawLine(x + 1, y + 6 + i, x + 4, y + 9 + i, c);
        oled.drawLine(x + 4, y + 9 + i, x + 10, y + 2 + i, c);
      }
      break;
    case Icon::CROSS:
      for (int i = 0; i < 2; i++) {
        oled.drawLine(x + 2 + i, y + 2, x + 9 + i, y + 9, c);
        oled.drawLine(x + 9 + i, y + 2, x + 2 + i, y + 9, c);
      }
      break;
    case Icon::INFO:
      oled.drawCircle(x + 6, y + 6, 5, c);
      oled.drawPixel(x + 6, y + 3, c);
      oled.drawFastVLine(x + 6, y + 5, 4, c);
      break;
    case Icon::MIC:
      oled.fillRoundRect(x + 4, y, 5, 8, 2, c);
      oled.drawLine(x + 2, y + 5, x + 2, y + 6, c);
      oled.drawLine(x + 10, y + 5, x + 10, y + 6, c);
      oled.drawLine(x + 3, y + 8, x + 9, y + 8, c);
      oled.drawFastVLine(x + 6, y + 9, 2, c);
      oled.drawFastHLine(x + 4, y + 11, 5, c);
      break;
    case Icon::CHAT:
      oled.drawRoundRect(x, y + 1, 12, 8, 2, c);
      oled.drawLine(x + 3, y + 9, x + 3, y + 11, c);
      oled.drawLine(x + 3, y + 11, x + 6, y + 9, c);
      break;
    case Icon::WIFI:
      for (int i = 0; i < 4; i++) oled.fillRect(x + i * 3, y + 9 - i * 3, 2, 3 + i * 3, c);
      break;
    default:
      break;
  }
}

static void wifiBars(int x, int y, int rssi, bool connected) {
  int n = !connected ? 0 : rssi > -55 ? 4 : rssi > -65 ? 3 : rssi > -75 ? 2 : 1;
  for (int i = 0; i < 4; i++) {
    int h = 2 + i * 2;
    if (i < n) oled.fillRect(x + i * 3, y + 8 - h, 2, h, WHITE);
    else oled.drawPixel(x + i * 3, y + 7, WHITE);
  }
}

static void batteryIcon(int x, int y, int pct) {
  oled.drawRect(x, y, 14, 7, WHITE);
  oled.fillRect(x + 14, y + 2, 2, 3, WHITE);
  if (pct >= 0) oled.fillRect(x + 2, y + 2, (pct * 10) / 100, 3, WHITE);
  else { oled.drawLine(x + 4, y + 1, x + 9, y + 5, WHITE); }
}

// ---------------------------------------------------------------------------
// Eyes
// ---------------------------------------------------------------------------
static void eyesBase() {
  eyes.setHFlicker(OFF, 0);
  eyes.setVFlicker(OFF, 0);
  eyes.setSweat(OFF);
  eyes.setCuriosity(OFF);
  eyes.setAutoblinker(ON, 3, 3);
  eyes.open();
}

static void applyMood(uint8_t m) {
  eyesBase();
  switch (m) {
    case 1:  // Happy
      eyes.setMood(HAPPY);
      eyes.setIdleMode(ON, 2, 2);
      break;
    case 2:  // Curious
      eyes.setMood(DEFAULT);
      eyes.setCuriosity(ON);
      eyes.setIdleMode(ON, 1, 2);
      break;
    case 3:  // Annoyed
      eyes.setMood(ANGRY);
      eyes.setIdleMode(ON, 3, 3);
      break;
    case 4:  // Sad
      eyes.setMood(TIRED);
      eyes.setSweat(ON);
      eyes.setIdleMode(OFF, 0, 0);
      eyes.setPosition(S);
      break;
    case 5:  // Sleepy
      eyes.setMood(TIRED);
      eyes.setIdleMode(OFF, 0, 0);
      eyes.setPosition(DEFAULT);
      eyes.setAutoblinker(ON, 1, 1);
      break;
    default:  // Neutral
      eyes.setMood(DEFAULT);
      eyes.setCuriosity(ON);
      eyes.setIdleMode(ON, 2, 3);
      break;
  }
}

static void applyThinkingEyes() {
  eyesBase();
  eyes.setMood(DEFAULT);
  eyes.setIdleMode(OFF, 0, 0);
  eyes.setCuriosity(ON);
  eyes.setAutoblinker(ON, 2, 2);
  eyes.setPosition(NE);
  gLastGaze = gNow;
}

static bool isEyeScreen(Screen s) { return s == Screen::HOME || s == Screen::THINKING || s == Screen::SLEEP; }

// ---------------------------------------------------------------------------
// Overlays (drawn on every frame, on top of everything)
// ---------------------------------------------------------------------------
static void drawCaption() {
  // Bottom band under the eyes.
  char buf[40] = "";
  bool blink = false;
  if (gScreen == Screen::THINKING) {
    if (gHeard[0]) {
      // Marquee of what the keychain heard.
      static char line[24];
      int len = strlen(gHeard);
      if (len <= 21) {
        centerText(56, gHeard);
        return;
      }
      int span = len + 6;
      int off = ((gNow - gHeardAt) / 140) % span;
      for (int i = 0; i < 21; i++) {
        int k = (off + i) % span;
        line[i] = k < len ? gHeard[k] : ' ';
      }
      line[21] = 0;
      text(1, 56, line);
      return;
    }
    int dots = (gNow / 350) % 4;
    snprintf(buf, sizeof(buf), "%s%.*s", gStage, dots, "...");
    text((128 - textW(gStage) - 18) / 2, 56, buf);
    return;
  }
  if (gScreen == Screen::SLEEP) {
    // drifting z z z
    int t = (gNow / 120) % 30;
    text(96 + t / 3, 40 - t, "z");
    text(106, 44 - ((t + 15) % 30), "Z");
    return;
  }
  if (gScreen != Screen::HOME) return;
  if (gCaptionUntil > gNow) {
    snprintf(buf, sizeof(buf), "%s", gCaption);
  } else if (!Net::wifiUp()) {
    snprintf(buf, sizeof(buf), "no wifi");
    blink = true;
  } else if (!Net::linkUp()) {
    snprintf(buf, sizeof(buf), "phone offline");
    blink = true;
  }
  if (!buf[0] || (blink && (gNow / 700) % 2)) return;
  int w = textW(buf) + 8;
  oled.fillRoundRect((128 - w) / 2, 55, w, 9, 3, WHITE);
  centerText(56, buf, BLACK);
}

static void drawToast() {
  if (!gToast[0] || gNow - gToastAt > gToastMs) return;
  uint32_t age = gNow - gToastAt;
  // split into two lines at a space if needed (max 16 chars each)
  char l1[20] = "", l2[20] = "";
  int len = strlen(gToast);
  if (len <= 16) strcpy(l1, gToast);
  else {
    int cut = 16;
    while (cut > 0 && gToast[cut] != ' ') cut--;
    if (cut == 0) cut = 16;
    strncpy(l1, gToast, cut);
    l1[cut] = 0;
    strncpy(l2, gToast + cut + (gToast[cut] == ' '), 16);
    l2[16] = 0;
  }
  int tw = max(textW(l1), textW(l2));
  int iconW = gToastIcon == Icon::NONE ? 0 : 16;
  int w = tw + iconW + 14, h = l2[0] ? 30 : 22;
  int x = (128 - w) / 2;
  int yTarget = (64 - h) / 2;
  int y = age < 120 ? yTarget + (int)(120 - age) / 8 : yTarget;   // slide up
  oled.fillRoundRect(x - 2, y - 2, w + 4, h + 4, 6, BLACK);
  oled.drawRoundRect(x, y, w, h, 5, WHITE);
  if (iconW) drawIcon(gToastIcon, x + 6, y + (h - 12) / 2);
  int tx = x + 7 + iconW;
  if (l2[0]) {
    text(tx, y + 6, l1);
    text(tx, y + 16, l2);
  } else {
    text(tx, y + 7, l1);
  }
}

static void drawHold() {
  if (!gHoldLabel) return;
  oled.fillRect(0, 54, 128, 10, BLACK);
  oled.drawRoundRect(0, 54, 128, 10, 3, WHITE);
  uint32_t w = (gHoldMs >= gHoldTarget) ? 124 : (gHoldMs * 124) / gHoldTarget;
  oled.fillRoundRect(2, 56, w, 6, 2, WHITE);
  char buf[28];
  snprintf(buf, sizeof(buf), "%s%s", gHoldMs >= gHoldTarget ? "release: " : "hold: ", gHoldLabel);
  oled.setTextColor(INVERT);
  oled.setCursor((128 - textW(buf)) / 2, 55);
  oled.print(buf);
}

// Notification pop-up: drops in from the top like an old pager, flashes once, stays 6 s.
static void drawNotify() {
  if (!gNotifOn) return;
  uint32_t age = gNow - gNotifAt;
  if (age > NOTIF_MS) { gNotifOn = false; return; }
  const int H = 42;
  int y0 = age < 160 ? -H + (int)(age * H / 160) : 0;               // slide down
  if (age > NOTIF_MS - 160) y0 = -(int)((age - (NOTIF_MS - 160)) * H / 160);   // and back up
  oled.fillRect(0, y0, 128, H + 1, BLACK);
  oled.drawFastHLine(0, y0 + H, 128, WHITE);
  // header: app name + an envelope (or a handset for calls)
  oled.fillRect(0, y0, 128, 10, WHITE);
  char app[16];
  int n = 0;
  for (; gNotifApp[n] && n < 15; n++) app[n] = toupper((unsigned char)gNotifApp[n]);
  app[n] = 0;
  bool call = !strcmp(gNotifApp, "Call");
  text(2, y0 + 1, call ? "INCOMING CALL" : app, BLACK);
  if (call) {
    oled.fillRoundRect(115, y0 + 2, 3, 6, 1, BLACK);
    oled.fillRoundRect(122, y0 + 2, 3, 6, 1, BLACK);
    oled.drawFastHLine(116, y0 + 2, 8, BLACK);
  } else {
    oled.drawRect(114, y0 + 2, 12, 7, BLACK);
    oled.drawLine(114, y0 + 2, 119, y0 + 6, BLACK);
    oled.drawLine(125, y0 + 2, 120, y0 + 6, BLACK);
  }
  // sender, then the message on two lines
  char line[22];
  snprintf(line, sizeof(line), "%.21s", gNotifTitle);
  text(0, y0 + 13, line);
  int len = strlen(gNotifText);
  for (int r = 0; r < 2; r++) {
    int start = r * 21;
    if (start >= len) break;
    snprintf(line, sizeof(line), "%.21s", gNotifText + start);
    if (r == 1 && len > 42) { line[18] = line[19] = line[20] = '.'; line[21] = 0; }
    text(0, y0 + 23 + r * 9, line);
  }
  if (age < 220 && (age / 70) % 2 == 0) oled.fillRect(0, y0 + 10, 128, H - 10, INVERT);   // a "ding" flash
}

static void drawOverlays() {
  if (isEyeScreen(gScreen)) drawCaption();
  drawHold();
  if (gScreen != Screen::CLAUDE_ASK) drawToast();       // the phone or the network can cause one: it must not hide what D7 is about to send
  drawNotify();                                         // D7 only closes this one
}

// ---------------------------------------------------------------------------
// Widget screens
// ---------------------------------------------------------------------------
static uint8_t wrapText(const char* t, uint16_t* lineStart, uint8_t* lineLen, uint8_t most) {   // COLS wide
  uint8_t lines = 0;
  int n = strlen(t), i = 0;
  while (i < n && lines < most) {
    while (i < n && t[i] == ' ') i++;
    if (i >= n) break;
    int start = i, lastSpace = -1, j = i;
    while (j < n && j - start < COLS && t[j] != '\n') {
      if (t[j] == ' ') lastSpace = j;
      j++;
    }
    int end;
    if (j >= n || t[j] == '\n' || t[j] == ' ') end = j;
    else if (lastSpace > start) end = lastSpace;
    else end = j;
    lineStart[lines] = start;
    lineLen[lines] = end - start;
    lines++;
    i = end;
    if (i < n && (t[i] == '\n' || t[i] == ' ')) i++;
  }
  return lines;
}

static void wrapReply() {
  gLines = wrapText(gReply, gLineStart, gLineLen, 140);
  if (!gLines) { gLineStart[0] = 0; gLineLen[0] = 0; gLines = 1; }
}

static uint8_t pageCount() { return (gLines + LINES_PER_PAGE - 1) / LINES_PER_PAGE; }

// Text below a header, scrolling softly to the page that is wanted.
static void drawPages(const char* t, const uint16_t* lineStart, const uint8_t* lineLen, int lines, int page, float& scroll) {
  float target = page * LINES_PER_PAGE * LINE_H;
  scroll += (target - scroll) * 0.45f;
  if (fabsf(target - scroll) < 0.6f) scroll = target;

  char line[COLS + 1];
  for (int i = 0; i < lines; i++) {
    int y = BODY_Y + i * LINE_H - (int)scroll;
    if (y < 3 || y > 63) continue;
    int n = lineLen[i];
    memcpy(line, t + lineStart[i], n);
    line[n] = 0;
    text(0, y, line);
  }
  // scrollbar
  uint8_t pages = (lines + LINES_PER_PAGE - 1) / LINES_PER_PAGE;
  if (pages > 1) {
    int trackY = 12, trackH = 52;
    int thumbH = max(6, trackH / pages);
    int thumbY = trackY + (trackH - thumbH) * page / (pages - 1);
    oled.drawFastVLine(126, trackY, trackH, WHITE);
    oled.fillRect(125, thumbY, 3, thumbH, WHITE);
  }
}

static void drawReplyView() {
  drawPages(gReply, gLineStart, gLineLen, gLines, gPage, gScrollPx);
  uint8_t pages = pageCount();
  char right[16];
  if (pages > 1) snprintf(right, sizeof(right), "%u/%u", gPage + 1, pages);
  else right[0] = 0;
  char left[20];
  if (gReplyChat) snprintf(left, sizeof(left), "%s #%u%s%s", gAiCaps, gTurns, gLang[0] ? " " : "", gLang);
  else snprintf(left, sizeof(left), "NOTES%s%s", gLang[0] ? " " : "", gLang);
  oled.fillRect(0, 0, 128, 11, BLACK);   // keep scrolled text out of the header
  headerBar(left, right);
  if (!gReplyChat && gSaved) drawIcon(Icon::CHECK, gLang[0] ? 52 : 34, -1, BLACK);
}

static void drawMic() {   // with expanding sound rings; room for a header and a footer
  int cx = 64, cy = 31;
  for (int k = 0; k < 2; k++) {
    int r = 11 + ((gNow / 40 + k * 15) % 30) / 2;
    if (r < 25) oled.drawCircle(cx, cy, r, WHITE);
  }
  oled.fillCircle(cx, cy, 10, BLACK);
  oled.fillRoundRect(cx - 3, cy - 8, 7, 11, 3, WHITE);
  oled.drawLine(cx - 6, cy - 1, cx - 6, cy + 1, WHITE);
  oled.drawLine(cx + 6, cy - 1, cx + 6, cy + 1, WHITE);
  oled.drawLine(cx - 5, cy + 3, cx + 5, cy + 3, WHITE);
  oled.drawFastVLine(cx, cy + 4, 3, WHITE);
  oled.fillRect(0, 0, 128, 11, BLACK);
  oled.fillRect(0, 52, 128, 12, BLACK);
}

static void drawChatIdle() {
  drawMic();
  char right[12];
  snprintf(right, sizeof(right), "#%u", gTurns);
  headerBar(gAiCaps, gTurns ? right : nullptr);
  char hint[22];
  snprintf(hint, sizeof(hint), "Hold D7, talk to %s", gAiName);
  centerText(55, !Net::linkUp() ? "phone offline" : strlen(hint) <= 21 ? hint : "Hold D7 & speak");
}

static void drawRecording() {
  // top bar
  if (gRecPaused) {
    oled.fillRect(2, 1, 2, 7, WHITE);
    oled.fillRect(6, 1, 2, 7, WHITE);
    text(12, 1, "PAUSED");
  } else {
    if ((gNow / 450) % 2 == 0) oled.fillCircle(4, 4, 3, WHITE);
    else oled.drawCircle(4, 4, 3, WHITE);
    text(12, 1, "REC");
  }
  char mode[12];
  const char* who = Claude::state().talking ? "CLAUDE" : gRecChat ? gAiCaps : "MEET";
  snprintf(mode, sizeof(mode), "%.6s%s%s", who, gLang[0] ? " " : "", gLang);
  text(gRecPaused ? 56 : 40, 1, mode);
  char t[14];
  uint32_t s = gRecMs / 1000;
  if (s >= 3600) snprintf(t, sizeof(t), "%lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)((s / 60) % 60), (unsigned long)(s % 60));
  else snprintf(t, sizeof(t), "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
  rightText(127, 1, t);
  oled.drawFastHLine(0, 10, 128, WHITE);

  // live waveform (mirrored level history)
  if (!gRecPaused && gNow - gLastWaveAt >= 50) {
    gLastWaveAt = gNow;
    gWave[gWaveHead] = Audio::level();
    gWaveHead = (gWaveHead + 1) % 42;
  }
  // With live words, the waveform shrinks to the top half and the words go below it.
  bool live = gLive[0] != 0;
  int cy = live ? 21 : 32, maxH = live ? 9 : 17;
  for (int i = 0; i < 42; i++) {
    uint8_t lv = gWave[(gWaveHead + i) % 42];
    int h = 1 + (lv * maxH) / 100;
    int x = 1 + i * 3;
    if (gRecPaused) {
      oled.drawPixel(x, cy - h, WHITE);
      oled.drawPixel(x, cy + h, WHITE);
    } else {
      oled.fillRect(x, cy - h, 2, h * 2 + 1, WHITE);
    }
  }
  if (live) {
    // last two lines of the running transcript, word-wrapped at 21 columns
    int len = strlen(gLive);
    int start = len > 42 ? len - 42 : 0;
    while (start > 0 && start < len && gLive[start - 1] != ' ') start++;   // begin on a word
    char l1[22] = "", l2[22] = "";
    const char* t = gLive + start;
    int n = strlen(t);
    if (n <= 21) { strncpy(l2, t, 21); }
    else {
      int cut = n - 21;
      while (cut < n && t[cut - 1] != ' ' && cut < 21) cut++;
      if (cut > 21) cut = 21;
      strncpy(l1, t, cut); l1[cut] = 0;
      strncpy(l2, t + cut, 21); l2[21] = 0;
    }
    text(0, 33, l1);
    text(0, 42, l2);
  }
  if (gRecChat) {   // remaining-time bar (chat turns are capped; meetings are not)
    uint32_t w = min<uint32_t>(128, gRecMs * 128 / MAX_RECORD_MS);
    oled.drawFastHLine(0, 52, w, WHITE);
  }
  centerText(56, Claude::state().talking ? "release D7 when done" : gRecChat ? "release D7 to send" : (gRecPaused ? "D6 resume|hold: done" : "D6 pause | hold: done"));
}

static void drawInfo() {
  char right[16];
  snprintf(right, sizeof(right), "%s%sv" FW_VERSION, gLang[0] ? gLang : "", gLang[0] ? " " : "");
  headerBar("STATUS", right);
  char buf[32];
  // wifi
  wifiBars(0, 12, Net::rssi(), Net::wifiUp());
  String pref = Net::preferredNetwork();
  if (Net::wifiUp()) snprintf(buf, sizeof(buf), "%.12s %s", Net::wifiSsid().c_str(), pref.length() ? "(set)" : "(auto)");
  else snprintf(buf, sizeof(buf), "joining %.12s", (pref.length() ? pref : Net::wifiSsid()).c_str());
  text(14, 13, buf);
  // server link
  if (Net::linkUp()) oled.fillCircle(4, 26, 3, WHITE);
  else oled.drawCircle(4, 26, 3, WHITE);
  snprintf(buf, sizeof(buf), "%s %s", Net::linkUp() ? "phone" : "no link", Net::serverHost().c_str());
  text(14, 23, buf);
  // ip
  snprintf(buf, sizeof(buf), "me %s", Net::ip().c_str());
  text(14, 33, buf);
  // battery
  DeviceStatus& st = Net::status();
  batteryIcon(0, 44, st.batteryPct);
  if (st.batteryPct >= 0) snprintf(buf, sizeof(buf), "%d%%  %.2fV", st.batteryPct, st.batteryV);
  else snprintf(buf, sizeof(buf), "no battery sensor");
  text(20, 44, buf);
  // hints: D6 switches the keychain mode, D7 switches Wi-Fi
  oled.fillRect(0, 54, 128, 10, WHITE);
  if (((gNow - gScreenSince) / 2500) % 2) centerText(55, "D10:Clock", BLACK);
  else centerText(55, gMusicModeUi ? "D6:AI mode D7:WiFi" : "D6:Music D7:WiFi", BLACK);
}

// Text that scrolls when it doesn't fit (width in characters).
static void marquee(int x, int y, int cols, const char* s, uint32_t since, uint16_t color = WHITE) {
  int len = strlen(s);
  char line[24];
  if (len <= cols) { text(x, y, s, color); return; }
  int span = len + 4;
  uint32_t t = gNow - since;
  int off = t < 1500 ? 0 : ((t - 1500) / 220) % span;          // pause at the start, then scroll
  for (int i = 0; i < cols; i++) { int k = (off + i) % span; line[i] = k < len ? s[k] : ' '; }
  line[cols] = 0;
  text(x, y, line, color);
}

// ---------------------------------------------------------------------------
// Music player - retro hi-fi look.
//   left  : 64x64 cover (Atkinson-dithered on the phone), revealed by a CRT
//           scan beam on every song change; a spinning record when there is no cover
//   right : app + state bar, typewriter title/artist, LED equaliser with peak
//           hold, segmented progress, tape-counter times (blink when paused),
//           pixel-exact transport icons that flash when their button is pressed
// ---------------------------------------------------------------------------
static uint8_t gArtNow[512], gArtOld[512];
static bool gArtNowOn = false, gArtOldOn = false;
static uint32_t gArtSeen = 0, gArtChangeAt = 0;
static uint8_t gEqLvl[10], gEqPeak[10];
static uint32_t gEqAt = 0, gPeakAt = 0;
static float gVinylAngle = 0;
static uint32_t gVinylAt = 0;
static uint32_t gBtnFlashAt = 0;
static uint8_t gBtnFlash = 255;
static constexpr int MX = 67;                // right panel x (10 columns of 6 px)
static constexpr uint32_t WIPE_MS = 480, TYPE_MS = 32;

static void syncArt() {
  uint32_t v = Net::musicArtVersion();
  if (v == gArtSeen) return;
  bool first = gArtSeen == 0;
  gArtSeen = v;
  memcpy(gArtOld, gArtNow, sizeof(gArtNow));
  gArtOldOn = gArtNowOn;
  gArtNowOn = Net::musicHasArt();
  if (gArtNowOn) memcpy(gArtNow, Net::musicArt(), sizeof(gArtNow));
  gArtChangeAt = first ? 0 : gNow;          // no wipe for the very first cover after boot
}

// Pixel-exact triangles: fillTriangle looks lumpy at this size. h is odd.
static void triRight(int x, int y, int h, uint16_t c) {
  int m = h / 2;
  for (int r = 0; r < h; r++) oled.drawFastHLine(x, y + r, m + 1 - abs(r - m), c);
}
static void triLeft(int x, int y, int h, uint16_t c) {   // x = left edge of the bounding box
  int m = h / 2;
  for (int r = 0; r < h; r++) { int w = m + 1 - abs(r - m); oled.drawFastHLine(x + m + 1 - w, y + r, w, c); }
}

static void drawVinyl(int cx, int cy, bool spinning) {
  if (spinning) gVinylAngle += (gNow - gVinylAt) * 0.0035f;     // ~33 rpm
  gVinylAt = gNow;
  oled.drawCircle(cx, cy, 30, WHITE);
  oled.drawCircle(cx, cy, 29, WHITE);
  oled.drawCircle(cx, cy, 25, WHITE);
  oled.drawCircle(cx, cy, 21, WHITE);
  oled.drawCircle(cx, cy, 17, WHITE);
  // a glint across the grooves that turns with the record
  for (int k = 0; k < 2; k++) {
    float a = gVinylAngle + k * 3.14159f;
    float ca = cosf(a), sa = sinf(a);
    for (int r = 15; r <= 28; r++) {
      int x = cx + (int)lroundf(ca * r), y = cy + (int)lroundf(sa * r);
      oled.drawPixel(x, y, BLACK);
      oled.drawPixel(x + 1, y, BLACK);
    }
  }
  oled.fillCircle(cx, cy, 11, WHITE);                   // label
  float a = gVinylAngle;
  oled.fillCircle(cx + (int)lroundf(cosf(a) * 6), cy + (int)lroundf(sinf(a) * 6), 2, BLACK);  // mark on the label
  oled.fillCircle(cx, cy, 2, BLACK);                    // spindle hole
}

// Cover (or record), with a CRT scan beam sweeping the new one in over the old one.
static void drawCover() {
  uint32_t t = gArtChangeAt ? gNow - gArtChangeAt : WIPE_MS;
  int beam = 64;
  if (t < WIPE_MS) { uint32_t r = WIPE_MS - t; beam = 64 - (int)(64 * r * r / (WIPE_MS * WIPE_MS)); }  // fast start, eases in at the bottom
  if (gArtNowOn) oled.drawBitmap(0, 0, gArtNow, 64, 64, WHITE);
  else drawVinyl(32, 32, gMusicActive && gMusicPlaying);
  if (beam >= 64) return;
  oled.fillRect(0, beam, 64, 64 - beam, BLACK);
  if (gArtOldOn) oled.drawBitmap(0, beam, gArtOld + beam * 8, 64, 64 - beam, WHITE);
  oled.drawFastHLine(0, beam, 64, WHITE);                                       // the beam
  if (beam + 1 < 64) oled.fillRect(0, beam + 1, 64, 1, BLACK);
  for (int x = (gNow / 40) & 1; x < 64; x += 2) if (beam + 2 < 64) oled.drawPixel(x, beam + 2, WHITE);  // its glow
}

// Title/artist typed out after a song change, then scrolled if too long.
static void typeLine(int y, const char* s, uint32_t startAt) {
  if ((int32_t)(gNow - startAt) < 0) return;            // not this line's turn yet
  int len = strlen(s);
  int shown = (gNow - startAt) / TYPE_MS;
  int cols = 10;
  if (shown < min(len, cols)) {
    char buf[12];
    snprintf(buf, sizeof(buf), "%.*s", shown, s);
    text(MX, y, buf);
    oled.fillRect(MX + shown * 6, y, 5, 7, WHITE);       // block cursor
    return;
  }
  marquee(MX, y, cols, s, startAt + cols * TYPE_MS);
}

static void tickEq() {
  if (gNow - gEqAt >= 70) {
    gEqAt = gNow;
    static uint32_t beat = 0;
    bool kick = gNow / 470 != beat;                     // a "beat" roughly every half second
    if (kick) beat = gNow / 470;
    for (int i = 0; i < 10; i++) {
      uint8_t target = 0;
      if (gMusicActive && gMusicPlaying) {
        int base = i < 2 ? 4 : (i < 5 ? 3 : 2);           // more energy in the bass bands
        target = constrain(base + (int)random(-3, 2), 0, 5);
        if (kick && i < 3) target = 5;
      }
      if (gEqLvl[i] < target) gEqLvl[i] = min<int>(target, gEqLvl[i] + 2);
      else if (gEqLvl[i] > target) gEqLvl[i]--;
      if (gEqLvl[i] > gEqPeak[i]) gEqPeak[i] = gEqLvl[i];
    }
  }
  if (gNow - gPeakAt >= 260) {                           // peaks fall slowly
    gPeakAt = gNow;
    for (int i = 0; i < 10; i++) if (gEqPeak[i] > gEqLvl[i]) gEqPeak[i]--;
  }
}

static void drawEq(int y0) {                             // 10 bars, 5 LED segments each, rows y0..y0+9
  tickEq();
  int bottom = y0 + 8;
  for (int i = 0; i < 10; i++) {
    int x = MX + i * 6;
    for (int s = 0; s < gEqLvl[i]; s++) oled.drawFastHLine(x, bottom - s * 2, 5, WHITE);
    if (gEqPeak[i] > gEqLvl[i]) oled.drawFastHLine(x + 1, bottom - (gEqPeak[i] - 1) * 2, 3, WHITE);
    if (!gEqLvl[i]) { oled.drawPixel(x + 1, bottom, WHITE); oled.drawPixel(x + 3, bottom, WHITE); }
  }
}

static void fmtTime(char* out, size_t n, uint32_t ms) {
  snprintf(out, n, "%lu:%02lu", (unsigned long)(ms / 60000), (unsigned long)((ms / 1000) % 60));
}

// Media buttons, rows y-1..y+9: |<<   ( > )   >>|
// The middle one is a solid pill with the play / pause glyph cut out, like a phone's music app.
// A pressed button flashes inverted for 180 ms.
static void drawTransport(int y) {
  bool flashing = gBtnFlash != 255 && gNow - gBtnFlashAt < 180;
  const int cx[3] = {MX + 6, MX + 30, MX + 54};
  for (int i = 0; i < 3; i++) {
    bool hot = flashing && gBtnFlash == i;
    int x = cx[i];
    if (i == 1) {
      // the pill: filled normally, outline while pressed
      if (hot) oled.drawRoundRect(x - 9, y - 1, 19, 11, 5, WHITE);
      else oled.fillRoundRect(x - 9, y - 1, 19, 11, 5, WHITE);
      uint16_t g = hot ? WHITE : BLACK;
      if (gMusicPlaying) { oled.fillRect(x - 3, y + 1, 2, 7, g); oled.fillRect(x + 1, y + 1, 2, 7, g); }
      else triRight(x - 1, y + 1, 7, g);
      continue;
    }
    uint16_t c = hot ? BLACK : WHITE;
    if (hot) oled.fillRoundRect(x - 8, y - 1, 17, 11, 4, WHITE);
    if (i == 0) {                                   // |<<
      oled.fillRect(x - 6, y + 1, 2, 7, c);
      triLeft(x - 4, y + 1, 7, c);
      triLeft(x, y + 1, 7, c);
    } else {                                        // >>|
      triRight(x - 4, y + 1, 7, c);
      triRight(x, y + 1, 7, c);
      oled.fillRect(x + 5, y + 1, 2, 7, c);
    }
  }
}

static void crtPowerOn() {                               // screen opens from a bright line
  uint32_t t = gNow - gScreenSince;
  if (t >= 220) return;
  int h = t * 32 / 220;
  oled.fillRect(0, 0, 128, 32 - h, BLACK);
  oled.fillRect(0, 32 + h, 128, 32 - h, BLACK);
  oled.drawFastHLine(0, 32 - h, 128, WHITE);
  oled.drawFastHLine(0, min(63, 32 + h), 128, WHITE);
}

static void drawMusic() {
  syncArt();
  drawCover();

  // state bar: app name + play/pause
  oled.fillRect(MX - 1, 0, 128 - MX + 1, 9, WHITE);
  char app[9];
  const char* src = gMusicActive && gMusicApp[0] ? gMusicApp : "MUSIC";
  int n = 0;
  for (; src[n] && n < 7; n++) app[n] = toupper((unsigned char)src[n]);
  app[n] = 0;
  text(MX + 1, 1, app, BLACK);
  if (gMusicActive && gMusicPlaying) triRight(122, 1, 7, BLACK);
  else if (gMusicActive) { oled.fillRect(120, 1, 2, 7, BLACK); oled.fillRect(124, 1, 2, 7, BLACK); }

  if (!gMusicActive) {
    text(MX, 13, "Nothing");
    text(MX, 22, "playing");
    text(MX, 38, "Start a");
    text(MX, 47, "song on");
    text(MX, 56, "phone");
    if ((gNow / 500) & 1) oled.fillRect(MX + 31, 56, 5, 7, WHITE);   // blinking cursor
    crtPowerOn();
    return;
  }

  typeLine(11, gMusicTitle, gMusicTitleAt);
  const char* sub = gMusicArtist[0] ? gMusicArtist : gMusicApp;
  typeLine(20, sub, gMusicTitleAt + min<int>(strlen(gMusicTitle), 10) * TYPE_MS + 60);
  drawEq(29);

  // segmented progress (20 blocks) - interpolated between updates from the phone
  uint32_t pos = gMusicPos + (gMusicPlaying ? gNow - gMusicAt : 0);
  if (gMusicDur && pos > gMusicDur) pos = gMusicDur;
  int filled = gMusicDur ? (int)((uint64_t)pos * 20 / gMusicDur) : 0;
  for (int i = 0; i < 20; i++) {
    int x = MX + i * 3;
    if (i < filled) oled.fillRect(x, 41, 2, 3, WHITE);
    else if (i == filled && gMusicDur && ((gNow / 300) & 1)) oled.fillRect(x, 41, 2, 3, WHITE);
    else oled.drawFastHLine(x, 43, 2, WHITE);
  }

  // tape counter: elapsed / remaining; blinks while paused, like an old deck
  if (gMusicPlaying || ((gNow / 500) & 1)) {
    char t[12];
    fmtTime(t, sizeof(t), pos);
    text(MX, 46, t);
    if (gMusicDur) { char r[12]; fmtTime(r + 1, sizeof(r) - 1, gMusicDur - pos); r[0] = '-'; rightText(128, 46, r); }
    else rightText(128, 46, "LIVE");
  }

  drawTransport(55);
  crtPowerOn();
}

// "Call Mom?" - who the phone found; D7 calls, D6 next match, D10 cancels. Nothing dials before D7.
static void drawChoice() {
  uint8_t i = gChoiceIdx < gChoiceN ? gChoiceIdx : 0;
  oled.fillRect(0, 0, 128, 10, WHITE);
  // a small handset that rings (wiggles)
  int wig = ((gNow / 90) % 4 == 1) ? -1 : ((gNow / 90) % 4 == 3) ? 1 : 0;
  int hx = 3 + wig;
  oled.fillRoundRect(hx, 2, 3, 6, 1, BLACK);
  oled.fillRoundRect(hx + 7, 2, 3, 6, 1, BLACK);
  oled.drawFastHLine(hx + 1, 2, 8, BLACK);
  text(17, 1, "CALL?", BLACK);
  if (gChoiceN > 1) {
    char k[8];
    snprintf(k, sizeof(k), "%u/%u", (unsigned)(i + 1), (unsigned)gChoiceN);
    rightText(126, 1, k, BLACK);
  }
  const char* name = gChoiceN ? gChoiceName[i] : "";
  int nl = strlen(name);
  if (nl <= 10) {                                   // big letters when it fits
    oled.setTextSize(2);
    oled.setTextColor(WHITE);
    oled.setCursor((128 - nl * 12) / 2, 15);
    oled.print(name);
    oled.setTextSize(1);
  } else {
    char l1[22], l2[22];
    snprintf(l1, sizeof(l1), "%.21s", name);
    snprintf(l2, sizeof(l2), "%.21s", nl > 21 ? name + 21 : "");
    centerText(14, l1);
    if (l2[0]) centerText(23, l2);
  }
  centerText(35, gChoiceN ? gChoiceSub[i] : "");
  // time left: a dotted fuse that burns down
  uint32_t el = gNow - gChoiceAt;
  int w = el >= gChoiceMs ? 0 : (int)(128 - (uint64_t)el * 128 / gChoiceMs);
  for (int x = 0; x < w; x += 2) oled.drawPixel(x, 46, WHITE);
  // button labels, under D6 / D7 / D10
  if (gChoiceN > 1) text(0, 55, "NEXT");
  bool pulse = (gNow / 450) & 1;
  if (pulse) { oled.fillRoundRect(46, 53, 36, 11, 3, WHITE); text(52, 55, "CALL", BLACK); }
  else { oled.drawRoundRect(46, 53, 36, 11, 3, WHITE); text(52, 55, "CALL"); }
  rightText(128, 55, "NO");
}

// ---------------------------------------------------------------------------
// Clock page - a bedside LED clock: seven-segment digits (unlit segments stay
// faintly visible), a blinking colon, and the seconds as a row of 60 LEDs.
// ---------------------------------------------------------------------------
static constexpr int SEG_W = 21, SEG_H = 35, SEG_T = 5;

static const char* const kDays[] = {"SUNDAY", "MONDAY", "TUESDAY", "WEDNESDAY", "THURSDAY", "FRIDAY", "SATURDAY"};
static const char* const kMonths[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};

static uint8_t hour12(uint8_t h) { return h % 12 ? h % 12 : 12; }

static void segment(int x, int y, int len, bool upright, bool lit) {   // x,y = start of the middle line
  for (int r = -(SEG_T / 2); r <= SEG_T / 2; r++) {
    int in = 1 + abs(r);
    if (lit) {
      if (upright) oled.drawFastVLine(x + r, y + in, len - 2 * in, WHITE);
      else oled.drawFastHLine(x + in, y + r, len - 2 * in, WHITE);
    } else if (r == 0) {                                               // the ghost of an LED that is off
      for (int i = in + 2; i < len - in - 1; i += 4) oled.drawPixel(upright ? x : x + i, upright ? y + i : y, WHITE);
    }
  }
}

static void segDigit(int x, int y, int v) {                            // 0-9, 10 = dash, 11 = all off
  static const uint8_t kOn[] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F, 0x40, 0x00};   // bits A..G
  uint8_t on = kOn[v];
  const int h = SEG_T / 2, wide = SEG_W - 2 * h, tall = (SEG_H - 2 * h) / 2;
  segment(x + h, y + h, wide, false, on & 0x01);                       // A
  segment(x + SEG_W - 1 - h, y + h, tall + 1, true, on & 0x02);        // B
  segment(x + SEG_W - 1 - h, y + h + tall, tall + 1, true, on & 0x04); // C
  segment(x + h, y + h + 2 * tall, wide, false, on & 0x08);            // D
  segment(x + h, y + h + tall, tall + 1, true, on & 0x10);             // E
  segment(x + h, y + h, tall + 1, true, on & 0x20);                    // F
  segment(x + h, y + h + tall, wide, false, on & 0x40);                // G
}

static void crtPowerOn();

static void drawClock() {
  Clock::Reading r = {};
  bool known = Clock::read(r);
  bool h24 = Clock::is24h();
  char right[16];
  snprintf(right, sizeof(right), "%u %s %u", r.day, kMonths[(r.month + 11) % 12], r.year);
  headerBar(known ? kDays[r.weekday % 7] : "CLOCK", known ? right : nullptr);

  int d[4] = {10, 10, 10, 10};
  if (known) {
    int h = h24 ? r.hour : hour12(r.hour);
    d[0] = h / 10 ? h / 10 : (h24 ? 0 : 11);
    d[1] = h % 10;
    d[2] = r.minute / 10;
    d[3] = r.minute % 10;
  }
  const int y = 16, gap = 4, step = SEG_W + gap, colonW = 10;
  int x = (128 - (4 * step - 2 * gap + colonW + (h24 ? 0 : 14))) / 2;
  segDigit(x, y, d[0]);
  segDigit(x + step, y, d[1]);
  int cx = x + 2 * step - gap + colonW / 2;
  if (!known || !(r.second & 1)) {
    oled.fillRect(cx - 2, y + 9, 4, 4, WHITE);
    oled.fillRect(cx - 2, y + 22, 4, 4, WHITE);
  }
  x += 2 * step - gap + colonW;
  segDigit(x, y, d[2]);
  segDigit(x + step, y, d[3]);
  if (known && !h24) text(x + 2 * step - 2, r.hour < 12 ? y : y + SEG_H - 7, r.hour < 12 ? "AM" : "PM");
  if (known && !r.sure) text(0, y + 14, "~");     // it was switched off, and nobody has confirmed the time since

  if (!known) {
    centerText(56, "waiting for the phone");
  } else {
    for (int i = 0; i < 60; i++) {
      if (i <= r.second) oled.drawFastVLine(4 + i * 2, 58, 4, WHITE);
      else oled.drawPixel(4 + i * 2, 61, WHITE);
    }
  }
  crtPowerOn();
}

// ---------------------------------------------------------------------------
// Claude pages: the sessions on the laptop. What they show is in Claude::state().
// ---------------------------------------------------------------------------
static void claudeMark(int x, int y, const Claude::Session& s, uint16_t c) {   // what it is doing, 7x7
  if (s.fresh && (gNow / 400) % 2) {                     // an answer nobody has read
    oled.fillRect(x + 2, y, 2, 4, c);
    oled.fillRect(x + 2, y + 5, 2, 2, c);
    return;
  }
  switch (s.mark) {
    case 'o':                                            // open on the laptop; its screen blinks while it is busy there
    case 'b':
      oled.drawRect(x + 1, y + 1, 5, 4, c);
      if (s.mark == 'b' && (gNow / 400) % 2) oled.fillRect(x + 1, y + 1, 5, 4, c);
      oled.drawFastHLine(x, y + 6, 7, c);
      break;
    case 'r':                                            // works for the keychain
    case 'a': {
      const char turn[2] = {"|/-\\"[(gNow / 150) % 4], 0};
      text(x + 1, y, turn, c);
      break;
    }
    case 'q':                                            // waits: an hourglass
      for (int r = 0; r < 7; r++) { int w = abs(r - 3); oled.drawFastHLine(x + 3 - w, y + r, 2 * w + 1, c); }
      break;
  }
}

static void drawClaudeList() {
  const Claude::State& c = Claude::state();
  const char* why = !Net::linkUp() ? "phone offline" : !c.on ? "Laptop not connected" : !c.count ? (c.listed ? "No sessions yet" : "Loading...") : nullptr;
  if (why) {
    headerBar("CLAUDE", nullptr);
    centerText(32, why);
    return;
  }
  char right[8];
  snprintf(right, sizeof(right), "%u/%u", c.at + 1, c.count);
  headerBar("CLAUDE", right);
  static uint8_t last = 0;
  static uint32_t since = 0;
  if (c.at != last || gScreenSince > since) { last = c.at; since = gNow; }
  int top = constrain(c.at - 1, 0, max(0, c.count - 4));
  for (int i = top; i < top + 4 && i < c.count; i++) {
    const Claude::Session& s = c.list[i];
    int y = 12 + (i - top) * 10;
    bool chosen = i == c.at;
    if (chosen) oled.fillRect(0, y - 1, 128, 10, WHITE);
    claudeMark(1, y, s, chosen ? BLACK : WHITE);
    char line[20];
    snprintf(line, sizeof(line), "%s", s.title);
    if (chosen) marquee(11, y, 19, s.title, since, BLACK);
    else text(11, y, line);
  }
  centerText(55, c.list[c.at].info);
}

static void claudeHeader(const char* right) {             // which session this is about
  const Claude::Session& s = Claude::state().one;
  oled.fillRect(0, 0, 128, 11, BLACK);
  headerBar("", right);
  if (Claude::state().on) claudeMark(1, 1, s, BLACK);
  marquee(11, 1, right[0] ? 18 - strlen(right) : 19, s.title, gScreenSince, BLACK);
}

static void drawClaudeOne() {
  const Claude::State& c = Claude::state();
  static float scroll = 0;
  uint8_t pages = UI::claudePages();
  char right[8] = "";
  if (c.page && pages) {                                 // its last answer
    uint16_t start[72];
    uint8_t len[72];
    uint8_t lines = wrapText(c.answer, start, len, 72);
    drawPages(c.answer, start, len, lines, min(c.page, pages) - 1, scroll);
    if (pages > 1) snprintf(right, sizeof(right), "%u/%u", min(c.page, pages), pages);
  } else {
    scroll = 0;
    if (Claude::works(c.one)) {
      if (c.one.mark != 'q') {
        char t[10];
        uint32_t s = (gNow - c.since) / 1000;
        snprintf(t, sizeof(t), "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
        oled.setTextSize(2);
        oled.setTextColor(WHITE);
        oled.setCursor((128 - (int)strlen(t) * 12) / 2, 16);
        oled.print(t);
        oled.setTextSize(1);
        int at = (gNow / 10) % 240;                      // a light that runs to and fro
        oled.drawFastHLine(0, 48, 128, WHITE);
        oled.fillRect(at < 120 ? at : 240 - at, 46, 8, 5, WHITE);
      } else {
        claudeMark(61, 20, c.one, WHITE);
      }
      centerText(35, c.activity[0] ? c.activity : c.one.mark == 'q' ? "Waits for its turn" : "Working");
      centerText(55, c.one.mark == 'a' ? "in the app" : "hold D6: stop");
    } else {
      drawMic();
      const char* hint = !Net::linkUp() ? "phone offline" : !c.on ? "Laptop not connected" : "Hold D7 to talk";
      if (c.on && pages && ((gNow - gScreenSince) / 2500) % 2) hint = "D6: last answer";
      centerText(55, hint);
    }
  }
  claudeHeader(right);
}

// What was understood, for which session. Four lines at a time; D7 goes on to the next ones and, when all have been
// there, sends. D10 doesn't send.
static constexpr int CARD_LINES = 4, CARD_MOST = Claude::kMaxWords / 11 + 2;   // two lines never hold less than 22 letters
static int cardLines(uint16_t* start, uint8_t* len) {
  int lines = wrapText(Claude::state().words, start, len, CARD_MOST);
  gCardPages = max(1, (lines + CARD_LINES - 1) / CARD_LINES);
  return lines;
}
static void drawClaudeCard() {
  const Claude::State& c = Claude::state();
  uint16_t start[CARD_MOST];
  uint8_t len[CARD_MOST];
  int lines = cardLines(start, len);
  char right[8] = "", line[COLS + 1];
  if (gCardPages > 1) snprintf(right, sizeof(right), "%d/%d", gCardPage + 1, gCardPages);
  claudeHeader(right);
  for (int i = 0; i < CARD_LINES && gCardPage * CARD_LINES + i < lines; i++) {
    int k = gCardPage * CARD_LINES + i;
    memcpy(line, c.words + start[k], len[k]);
    line[len[k]] = 0;
    text(0, 12 + i * 9, line);
  }
  // time left, and the labels under the buttons: like the call card
  uint32_t el = gNow - gScreenSince;
  int w = el >= gCardMs ? 0 : (int)(128 - (uint64_t)el * 128 / gCardMs);
  for (int x = 0; x < w; x += 2) oled.drawPixel(x, 49, WHITE);
  if (gCardHint && gNow - gCardHintAt < 1800) { centerText(55, gCardHint); return; }
  if (gCardPages > 1) text(0, 55, "MORE");
  bool all = UI::claudeAllSeen(), pulse = all && (gNow / 450) & 1;
  if (pulse) oled.fillRoundRect(46, 53, 36, 11, 3, WHITE);
  else oled.drawRoundRect(46, 53, 36, 11, 3, WHITE);
  text(52, 55, all ? "SEND" : "NEXT", pulse ? BLACK : WHITE);
  rightText(128, 55, "NO");
}

// The live picture in the phone app can be watched from the whole Wi-Fi. What Claude is told and answers is not in it.
static bool notForTheMirror() {
  return gScreen == Screen::CLAUDE || gScreen == Screen::CLAUDE_ONE || gScreen == Screen::CLAUDE_ASK ||
         Claude::state().talking || (gNotifOn && gNotifSecret);
}

static void drawCustom() {
  oled.clearDisplay();
  switch (gScreen) {
    case Screen::REC:
    case Screen::CHAT_REC: drawRecording(); break;
    case Screen::REPLY: drawReplyView(); break;
    case Screen::CHAT:
      if (gHasReply && gReplyChat) drawReplyView();
      else drawChatIdle();
      break;
    case Screen::INFO: drawInfo(); break;
    case Screen::MUSIC: drawMusic(); break;
    case Screen::CHOICE: drawChoice(); break;
    case Screen::CLOCK: drawClock(); break;
    case Screen::CLAUDE: drawClaudeList(); break;
    case Screen::CLAUDE_ONE: drawClaudeOne(); break;
    case Screen::CLAUDE_ASK: drawClaudeCard(); break;
    default: break;
  }
  oled.display();
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
namespace UI {

void begin() {
  Wire.begin(PIN_OLED_SDA, PIN_OLED_SCL);
  Wire.setClock(400000);
  if (!oled.begin(OLED_I2C_ADDR, true)) {
    Serial.println("[ui] SH1106 not found at 0x3C - check SDA=D4 SCL=D5 / try 0x3D");
  }
  oled.setRotation(OLED_ROTATION);
  oled.setContrast(OLED_CONTRAST);
  oled.cp437(true);
  oled.setTextWrap(false);
}

void bootStep(const char* step, uint8_t pct) {
  oled.clearDisplay();
  int eh = 4 + (pct * 18) / 100;  // eyes open as boot progresses
  oled.fillRoundRect(34, 14 + (22 - eh) / 2, 24, eh, 6, WHITE);
  oled.fillRoundRect(70, 14 + (22 - eh) / 2, 24, eh, 6, WHITE);
  centerText(2, "AI KEYCHAIN");
  oled.drawRoundRect(14, 42, 100, 6, 3, WHITE);
  oled.fillRoundRect(16, 44, (pct * 96) / 100, 2, 1, WHITE);
  centerText(54, step);
  oled.display();
}

void setScreen(Screen s) {
  Screen prev = gScreen;
  gScreen = s;
  gScreenSince = millis();
  gLastCustomFrame = 0;
  gHoldLabel = nullptr;
  if (s == Screen::THINKING && prev != Screen::THINKING) {
    gHeard[0] = 0;
    strcpy(gStage, "Listening");
    applyThinkingEyes();
  }
  if (s == Screen::HOME && (prev == Screen::THINKING || prev == Screen::BOOT || prev == Screen::SLEEP) && !gReacting)
    applyMood(gMood);
  if (s == Screen::REC || s == Screen::CHAT_REC) { memset(gWave, 0, sizeof(gWave)); gLive[0] = 0; }
  if (s == Screen::HOME && prev != Screen::HOME) eyes.open();
}

Screen screen() { return gScreen; }

const char* screenName() {
  switch (gScreen) {
    case Screen::BOOT: return "BOOT";
    case Screen::HOME: return "HOME";
    case Screen::INFO: return "INFO";
    case Screen::REC: return "REC";
    case Screen::THINKING: return "THINKING";
    case Screen::REPLY: return "REPLY";
    case Screen::CHAT: return "CHAT";
    case Screen::CHAT_REC: return Claude::state().talking ? "CLAUDE_REC" : "CHAT_REC";
    case Screen::SLEEP: return "SLEEP";
    case Screen::MUSIC: return "MUSIC";
    case Screen::CHOICE: return "CHOICE";
    case Screen::CLOCK: return "CLOCK";
    case Screen::CLAUDE: return "CLAUDE";
    case Screen::CLAUDE_ONE: return "CLAUDE_ONE";
    case Screen::CLAUDE_ASK: return "CLAUDE_ASK";
  }
  return "?";
}

void frame(uint32_t now) {
  gNow = now;
  if (gPanelOff) return;                 // screen is dark: draw nothing, push nothing
  if (gReacting && now > gReactUntil) {
    gReacting = false;
    if (gScreen == Screen::THINKING) applyThinkingEyes();
    else applyMood(gMood);
  }
  if (gScreen == Screen::THINKING && !gReacting && now - gLastGaze > 1400) {
    gLastGaze = now;
    gGazeLeft = !gGazeLeft;
    eyes.setPosition(gGazeLeft ? NW : NE);
  }
  if (isEyeScreen(gScreen)) {
    eyes.update();  // draws at its own frame rate, calls our display() hook
  } else if (gScreen != Screen::BOOT && now - gLastCustomFrame >= 40) {
    gLastCustomFrame = now;
    drawCustom();
  }
}

void setReply(const char* t, bool chat) {
  strncpy(gReply, t, sizeof(gReply) - 1);
  gReply[sizeof(gReply) - 1] = 0;
  gReplyChat = chat;
  gHasReply = true;
  gSaved = false;
  gPage = 0;
  gScrollPx = 0;
  wrapReply();
}
void clearReply() { gHasReply = false; gReply[0] = 0; gLines = 0; gPage = 0; }
bool hasReply() { return gHasReply; }
bool nextPage() {
  uint8_t pages = pageCount();
  if (pages <= 1) return false;
  gPage = (gPage + 1) % pages;
  return gPage == 0;   // true = wrapped back to the first page
}
void setSaved(bool s) { gSaved = s; }
void setChatTurns(uint16_t n) { gTurns = n; }

void setRecording(bool chat, bool paused, uint32_t ms) {
  gRecChat = chat;
  gRecPaused = paused;
  gRecMs = ms;
}

void setAiName(const char* name) {
  if (!name || !name[0]) return;
  snprintf(gAiName, sizeof(gAiName), "%s", name);
  for (int i = 0; i < 13; i++) gAiCaps[i] = toupper((unsigned char)gAiName[i]);
}

void setLanguage(const char* code) {
  if (!code || !strcmp(code, "en")) gLang[0] = 0;
  else { snprintf(gLang, sizeof(gLang), "%s", code); for (char* c = gLang; *c; c++) *c = toupper(*c); }
}

void setLiveText(const char* t) {
  snprintf(gLive, sizeof(gLive), "%s", t ? t : "");
}

void setMusic(bool active, bool playing, uint32_t posMs, uint32_t durMs, const char* app, const char* title, const char* artist) {
  if (strcmp(title, gMusicTitle) != 0 || strcmp(artist, gMusicArtist) != 0) gMusicTitleAt = millis();
  gMusicActive = active;
  gMusicPlaying = playing;
  gMusicAsked = false;
  gMusicPos = posMs;
  gMusicDur = durMs;
  gMusicAt = millis();
  snprintf(gMusicApp, sizeof(gMusicApp), "%s", app);
  snprintf(gMusicTitle, sizeof(gMusicTitle), "%s", title);
  snprintf(gMusicArtist, sizeof(gMusicArtist), "%s", artist);
}

void setMusicMode(bool music) { gMusicModeUi = music; }

void musicButton(uint8_t which) {
  gBtnFlash = which;
  gBtnFlashAt = millis();
  if (which == 1 && gMusicActive) {                 // flip at once; the phone confirms a moment later
    uint32_t now = millis();
    if (gMusicPlaying) gMusicPos += now - gMusicAt;
    gMusicAt = now;
    gMusicPlaying = !gMusicPlaying;
    gMusicAsked = gMusicPlaying;
  }
}

void setStage(const char* s) {
  if (!strcmp(s, "transcribing")) strcpy(gStage, "Transcribing");
  else if (!strcmp(s, "notes")) strcpy(gStage, "Writing notes");
  else if (!strcmp(s, "thinking")) snprintf(gStage, sizeof(gStage), "%s is thinking", gAiName);
  else snprintf(gStage, sizeof(gStage), "%s", s);
}
void setHeard(const char* t) {
  snprintf(gHeard, sizeof(gHeard), "\"%s\"", t);
  gHeardAt = millis();
}

void toast(const char* t, Icon icon, uint16_t ms) {
  snprintf(gToast, sizeof(gToast), "%s", t);
  gToastIcon = icon;
  gToastAt = millis();
  gToastMs = ms;
}

void setHold(const char* label, uint32_t heldMs, uint32_t targetMs) {
  gHoldLabel = label;
  gHoldMs = heldMs;
  gHoldTarget = targetMs ? targetMs : 1;
}
void clearHold() { gHoldLabel = nullptr; }

void setMood(uint8_t m, bool announce) {
  gMood = m % 6;
  gReacting = false;
  applyMood(gMood);
  if (gMood == 1) eyes.anim_laugh();
  if (gMood == 2) eyes.anim_confused();
  if (announce) {
    snprintf(gCaption, sizeof(gCaption), "%s", kMoodNames[gMood]);
    gCaptionUntil = millis() + 1500;
  }
}
uint8_t mood() { return gMood; }
const char* moodName(uint8_t m) { return kMoodNames[m % 6]; }

void react(React r, uint16_t ms) {
  gReacting = true;
  gReactUntil = millis() + ms;
  eyesBase();
  eyes.setIdleMode(OFF, 0, 0);
  switch (r) {
    case React::Joy:
      eyes.setMood(HAPPY);
      eyes.setPosition(DEFAULT);
      eyes.anim_laugh();
      break;
    case React::Sad:
      eyes.setMood(TIRED);
      eyes.setPosition(S);
      break;
    case React::Confused:
      eyes.setMood(DEFAULT);
      eyes.anim_confused();
      break;
    case React::Surprised:
      eyes.setMood(DEFAULT);
      eyes.setCuriosity(ON);
      eyes.setPosition(N);
      eyes.blink();
      break;
  }
}

// ---------------------------------------------------------------------------
// Panel power + old-TV effects
// ---------------------------------------------------------------------------
static void pushRaw() { oled.Adafruit_SH1106G::display(); }   // no overlays, no mirror

static void powerGlyph(int cx, int cy) {
  oled.drawCircle(cx, cy, 10, WHITE);
  oled.drawCircle(cx, cy, 9, WHITE);
  oled.fillRect(cx - 4, cy - 11, 9, 8, BLACK);
  oled.fillRect(cx - 1, cy - 13, 3, 12, WHITE);
}

// The picture squashes into a bright line, the line shrinks to a dot, the dot goes out.
static void crtCollapse(uint16_t squashMs, uint16_t lineMs) {
  static uint8_t orig[128 * 64 / 8];
  memcpy(orig, oled.getBuffer(), sizeof(orig));
  uint32_t t0 = millis();
  for (uint32_t t = 0; t < squashMs; t = millis() - t0) {
    int h = 32 - (int)(31 * t / squashMs);               // half height 32 -> 1
    oled.clearDisplay();
    for (int y = 32 - h; y < 32 + h; y++) {
      int sy = (y - (32 - h)) * 64 / (2 * h);
      const uint8_t* row = orig + (sy >> 3) * 128;
      uint8_t bit = 1 << (sy & 7);
      for (int x = 0; x < 128; x++) if (row[x] & bit) oled.drawPixel(x, y, WHITE);
    }
    if (h < 12) oled.drawFastHLine(0, 32, 128, WHITE);  // energy piles up in the middle
    pushRaw();
  }
  t0 = millis();
  for (uint32_t t = 0; t < lineMs; t = millis() - t0) {
    int w = 64 - (int)(61 * t / lineMs);
    oled.clearDisplay();
    oled.drawFastHLine(64 - w, 32, 2 * w, WHITE);
    if (w > 10) { oled.drawFastHLine(64 - w / 3, 31, 2 * w / 3, WHITE); oled.drawFastHLine(64 - w / 3, 33, 2 * w / 3, WHITE); }
    pushRaw();
  }
  oled.clearDisplay();
  oled.fillRect(63, 31, 3, 3, WHITE);
  pushRaw();
  delay(120);
  oled.clearDisplay();
  oled.drawPixel(64, 32, WHITE);
  pushRaw();
  delay(80);
  oled.clearDisplay();
  pushRaw();
}

void setPanel(bool on) {
  if (on == !gPanelOff) return;
  gPanelOff = !on;
  oled.oled_command(on ? SH110X_DISPLAYON : SH110X_DISPLAYOFF);
  if (on) gLastCustomFrame = 0;
}

bool panelOn() { return !gPanelOff; }

void screenOffEffect() {
  if (gPanelOff) return;
  gHoldLabel = nullptr;
  crtCollapse(170, 130);
  setPanel(false);
}

void powerOffScreen(const char* title) {
  gToast[0] = 0;
  gHoldLabel = nullptr;
  gCaption[0] = 0;
  setPanel(true);
  oled.setContrast(OLED_CONTRAST);
  oled.clearDisplay();
  powerGlyph(64, 22);
  centerText(42, title);
  pushRaw();
  delay(700);
  crtCollapse(260, 200);
  setPanel(false);
}

void powerOnSplash() {
  oled.clearDisplay();
  pushRaw();
  setPanel(true);
  oled.setContrast(OLED_CONTRAST);
  for (int h = 1; h <= 32; h += 4) {                    // old-TV switch-on: a line opens into the picture
    oled.clearDisplay();
    powerGlyph(64, 22);
    centerText(42, "Starting...");
    oled.fillRect(0, 0, 128, 32 - h, BLACK);
    oled.fillRect(0, 32 + h, 128, 32 - h, BLACK);
    oled.drawFastHLine(0, 32 - h, 128, WHITE);
    oled.drawFastHLine(0, min(63, 32 + h), 128, WHITE);
    pushRaw();
  }
  oled.clearDisplay();
  powerGlyph(64, 22);
  centerText(42, "Starting...");
  pushRaw();
}

// The phone says "playing" again every 15 s. Nothing 20 s after D7: its player did not start.
bool musicPlaying() {
  if (gMusicAsked && millis() - gMusicAt > 20000) gMusicPlaying = gMusicAsked = false;
  return gMusicActive && gMusicPlaying;
}

void notify(const char* app, const char* title, const char* text) {
  snprintf(gNotifApp, sizeof(gNotifApp), "%s", app);
  snprintf(gNotifTitle, sizeof(gNotifTitle), "%s", title);
  snprintf(gNotifText, sizeof(gNotifText), "%s", text);
  for (char* c = gNotifText; *c; c++) if (*c == '\n') *c = ' ';      // it is cut into lines of 21 letters
  gNotifAt = millis();
  gNotifSecret = false;
  gNotifOn = true;
  gLastCustomFrame = 0;
}
void notifySecret(const char* app, const char* title, const char* text) {
  notify(app, title, text);
  gNotifSecret = true;
}
bool notifyShowing() { return gNotifOn && millis() - gNotifAt < NOTIF_MS; }
void dismissNotify() { gNotifOn = false; }

void setChoice(const char* kind, uint8_t count, const char* const* names, const char* const* subs, uint32_t timeoutMs) {
  snprintf(gChoiceKind, sizeof(gChoiceKind), "%s", kind);
  gChoiceN = count > 4 ? 4 : count;
  for (uint8_t i = 0; i < gChoiceN; i++) {
    snprintf(gChoiceName[i], sizeof(gChoiceName[i]), "%s", names[i]);
    snprintf(gChoiceSub[i], sizeof(gChoiceSub[i]), "%s", subs[i]);
  }
  gChoiceIdx = 0;
  gChoiceAt = millis();
  gChoiceMs = timeoutMs ? timeoutMs : 1;
}
void setChoiceIndex(uint8_t i) { gChoiceIdx = i; }

uint8_t claudePages() {
  const Claude::State& c = Claude::state();
  if (!c.loaded || !c.answer[0]) return 0;
  uint16_t start[72];
  uint8_t len[72];
  return (wrapText(c.answer, start, len, 72) + LINES_PER_PAGE - 1) / LINES_PER_PAGE;
}
void setClaudeCard(uint32_t timeoutMs) {
  gCardMs = timeoutMs ? timeoutMs : 1;
  uint16_t start[CARD_MOST];
  uint8_t len[CARD_MOST];
  cardLines(start, len);
  gCardPage = 0;
  gCardSeen = 1;
  gCardHint = nullptr;
}
void claudeMore() {
  gCardPage = (gCardPage + 1) % gCardPages;
  gCardSeen = max<uint8_t>(gCardSeen, gCardPage + 1);
}
bool claudeAllSeen() { return gCardSeen >= gCardPages; }
void claudeHint(const char* text) {
  gCardHint = text;
  gCardHintAt = millis();
}

void setSleeping(bool s) {
  if (s == gSleeping) return;
  gSleeping = s;
  if (s) {
    eyesBase();
    eyes.setMood(TIRED);
    eyes.setIdleMode(OFF, 0, 0);
    eyes.setAutoblinker(OFF);
    eyes.setPosition(S);
    eyes.close();
    oled.setContrast(OLED_DIM);
  } else {
    oled.setContrast(OLED_CONTRAST);
    applyMood(gMood);
    eyes.blink();
  }
}

const uint8_t* buffer() { return oled.getBuffer(); }

}  // namespace UI

namespace UI {
void startEyes() {
  eyes.begin(128, EYES_H, 30);
  applyMood(0);
}
}  // namespace UI
