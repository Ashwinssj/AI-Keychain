#include "ui.h"

#include "audio.h"
#include "config.h"
#include "net.h"
#include "perf.h"

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>

// ---------------------------------------------------------------------------
// Display with a frame hook. RoboEyes is a template over the display type, so
// its internal display() call lands here too: overlays + mirror for free.
// ---------------------------------------------------------------------------
static void drawOverlays();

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
    Net::offerFrame(getBuffer());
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

// language tag ("" = English)
static char gLang[4] = "";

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

static void drawOverlays() {
  if (isEyeScreen(gScreen)) drawCaption();
  drawHold();
  drawToast();
}

// ---------------------------------------------------------------------------
// Widget screens
// ---------------------------------------------------------------------------
static void wrapReply() {
  gLines = 0;
  const char* t = gReply;
  int n = strlen(t), i = 0;
  while (i < n && gLines < 140) {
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
    gLineStart[gLines] = start;
    gLineLen[gLines] = end - start;
    gLines++;
    i = end;
    if (i < n && (t[i] == '\n' || t[i] == ' ')) i++;
  }
  if (!gLines) { gLineStart[0] = 0; gLineLen[0] = 0; gLines = 1; }
}

static uint8_t pageCount() { return (gLines + LINES_PER_PAGE - 1) / LINES_PER_PAGE; }

static void drawReplyView() {
  float target = gPage * LINES_PER_PAGE * LINE_H;
  gScrollPx += (target - gScrollPx) * 0.45f;
  if (fabsf(target - gScrollPx) < 0.6f) gScrollPx = target;

  char line[COLS + 1];
  for (int i = 0; i < gLines; i++) {
    int y = BODY_Y + i * LINE_H - (int)gScrollPx;
    if (y < 3 || y > 63) continue;
    int n = gLineLen[i];
    memcpy(line, gReply + gLineStart[i], n);
    line[n] = 0;
    text(0, y, line);
  }
  // scrollbar
  uint8_t pages = pageCount();
  if (pages > 1) {
    int trackY = 12, trackH = 52;
    int thumbH = max(6, trackH / pages);
    int thumbY = trackY + (trackH - thumbH) * gPage / (pages - 1);
    oled.drawFastVLine(126, trackY, trackH, WHITE);
    oled.fillRect(125, thumbY, 3, thumbH, WHITE);
  }
  char right[16];
  if (pages > 1) snprintf(right, sizeof(right), "%u/%u", gPage + 1, pages);
  else right[0] = 0;
  char left[20];
  if (gReplyChat) snprintf(left, sizeof(left), "AI CHAT #%u%s%s", gTurns, gLang[0] ? " " : "", gLang);
  else snprintf(left, sizeof(left), "NOTES%s%s", gLang[0] ? " " : "", gLang);
  oled.fillRect(0, 0, 128, 11, BLACK);   // keep scrolled text out of the header
  headerBar(left, right);
  if (!gReplyChat && gSaved) drawIcon(Icon::CHECK, gLang[0] ? 52 : 34, -1, BLACK);
}

static void drawChatIdle() {
  // mic with expanding sound rings, then header/footer on top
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
  char right[12];
  snprintf(right, sizeof(right), "#%u", gTurns);
  headerBar("AI CHAT", gTurns ? right : nullptr);
  centerText(55, Net::linkUp() ? "Hold D7 & speak" : "phone offline");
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
  snprintf(mode, sizeof(mode), "%s%s%s", gRecChat ? "CHAT" : "MEET", gLang[0] ? " " : "", gLang);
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
  centerText(56, gRecChat ? "release D7 to send" : (gRecPaused ? "D6 resume|hold: done" : "D6 pause | hold: done"));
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
  // hint: D7 switches Wi-Fi from here
  oled.fillRect(0, 54, 128, 10, WHITE);
  centerText(55, "D7: switch Wi-Fi", BLACK);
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
    case Screen::CHAT_REC: return "CHAT_REC";
    case Screen::SLEEP: return "SLEEP";
  }
  return "?";
}

void frame(uint32_t now) {
  gNow = now;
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

void setLanguage(const char* code) {
  if (!code || !strcmp(code, "en")) gLang[0] = 0;
  else { snprintf(gLang, sizeof(gLang), "%s", code); for (char* c = gLang; *c; c++) *c = toupper(*c); }
}

void setLiveText(const char* t) {
  snprintf(gLive, sizeof(gLive), "%s", t ? t : "");
}

void setStage(const char* s) {
  if (!strcmp(s, "transcribing")) strcpy(gStage, "Transcribing");
  else if (!strcmp(s, "notes")) strcpy(gStage, "Writing notes");
  else if (!strcmp(s, "thinking")) strcpy(gStage, "Thinking");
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
