/*
 * AI Keychain — XIAO ESP32C3 firmware v2
 *
 *   AI Notes : press D6, speak, hold D6 to send -> answer on the OLED -> D7 saves it
 *   AI Chat  : press D7 from the eyes, then hold D7 while you talk (walkie-talkie)
 *   Eyes     : animated home screen; hold D10 to change mood, tap D10 for status
 *
 * Modules (all in this folder):
 *   config.h        Wi-Fi defaults, pins, timings          <- edit this one
 *   buttons.h       debounced tap / hold detection + remote presses from the app
 *   audio.*         INMP441 I2S capture task (DC removal, gain, live level)
 *   net.*           Wi-Fi + WebSocket task, UDP auto-discovery of the phone server
 *   ui.*            SH1106 OLED: RoboEyes animation + widgets + live mirror
 *   app.*           the state machine tying it all together
 *
 * Libraries: Adafruit SH110X, Adafruit GFX, FluxGarage RoboEyes, WebSockets (Links2004)
 * Board: XIAO_ESP32C3 · Partition scheme: Huge APP (3MB No OTA)
 */

#include "app.h"
#include "audio.h"
#include "config.h"
#include "net.h"
#include "perf.h"
#include "power.h"
#include "ui.h"

Perf gPerf;

static String serialLine;

// BOOT also works while it is still starting (without Wi-Fi that takes 15 s): held for 2 s = switch off.
static bool gBootHeld = true;                             // not let go since switching on: that is not a new press
static void watchBoot() {
  static uint32_t held = 0;                        // since the first look that saw it down
  bool down = digitalRead(PIN_BTN_POWER) == LOW;
  if (!down) gBootHeld = false;
  if (!down || gBootHeld) held = 0;
  else if (!held) held = millis();
  else if (millis() - held >= POWER_OFF_HOLD_MS) Power::off("button", "Powering off");
}

void setup() {
  Serial.begin(115200);
  // The XIAO's USB serial waits for a reader before each print. Plugged into a computer with no
  // terminal open, every log line stalled the keychain (2-14 s freezes, buttons ignored).
  // Never wait: if nobody is reading, the text is simply dropped.
  Serial.setTxTimeoutMs(0);
  delay(300);
  Serial.printf("\n[AI Keychain] firmware %s\n", FW_VERSION);

  Power::watchdogBegin();        // a hang anywhere from here on restarts the keychain within 15 s
  UI::begin();
  pinMode(PIN_BTN_POWER, INPUT_PULLUP);
  UI::bootStep("Starting", 8);

  Net::begin();
  UI::bootStep("Microphone", 25);
  Audio::begin();

  // Wait (bounded) for Wi-Fi and the phone server, animating the boot screen.
  uint32_t t0 = millis();
  while (!Net::wifiUp() && millis() - t0 < 15000) {
    Power::feed();
    watchBoot();
    UI::bootStep("Joining Wi-Fi", 30 + (millis() - t0) * 40 / 15000);
    delay(60);
  }
  t0 = millis();
  while (Net::wifiUp() && !Net::linkUp() && millis() - t0 < 4000) {
    watchBoot();
    UI::bootStep("Finding phone", 72 + (millis() - t0) * 26 / 4000);
    delay(60);
  }
  UI::bootStep(Net::linkUp() ? "Connected!" : (Net::wifiUp() ? "Phone offline" : "No Wi-Fi"), 100);
  for (uint32_t t = millis(); millis() - t < 350; delay(20)) watchBoot();

  Serial.printf("[boot] wifi %s ip %s server %s link %s\n", Net::wifiUp() ? "up" : "down", Net::ip().c_str(),
                Net::serverHost().c_str(), Net::linkUp() ? "up" : "down");
  Serial.println("[boot] type HELP for console commands");

  while (digitalRead(PIN_BTN_POWER) == LOW && !gBootHeld) { watchBoot(); delay(20); }    // a hold in progress: finish counting it
  UI::startEyes();
  App::begin(gBootHeld);
}

void loop() {
  Power::feed();
  uint32_t now = millis();
  uint32_t loopStart = micros();

  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (serialLine.length()) App::serialCommand(serialLine);
      serialLine = "";
    } else if (serialLine.length() < 300) {
      serialLine += c;
    }
  }

  App::loop(now);
  UI::frame(millis());   // not 'now': what App::loop() has just stamped would lie in the future, its age would wrap
  uint32_t us = micros() - loopStart;
  gPerf.loops++;
  gPerf.loopUsSum += us;
  if (us > gPerf.loopUsMax) gPerf.loopUsMax = us;
  if (us / 1000.0f > Net::status().loopMaxMs) Net::status().loopMaxMs = us / 1000.0f;
  delay(1);
}
