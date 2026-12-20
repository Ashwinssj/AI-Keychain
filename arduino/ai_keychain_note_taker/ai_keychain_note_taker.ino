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
#include "ui.h"

Perf gPerf;

static String serialLine;

void setup() {
  Serial.begin(115200);
  // The XIAO's USB serial waits for a reader before each print. Plugged into a computer with no
  // terminal open, every log line stalled the keychain (2-14 s freezes, buttons ignored).
  // Never wait: if nobody is reading, the text is simply dropped.
  Serial.setTxTimeoutMs(0);
  delay(300);
  Serial.printf("\n[AI Keychain] firmware %s\n", FW_VERSION);

  UI::begin();
  UI::bootStep("Starting", 8);

  Net::begin();
  UI::bootStep("Microphone", 25);
  Audio::begin();

  // Wait (bounded) for Wi-Fi and the phone server, animating the boot screen.
  uint32_t t0 = millis();
  while (!Net::wifiUp() && millis() - t0 < 15000) {
    UI::bootStep("Joining Wi-Fi", 30 + (millis() - t0) * 40 / 15000);
    delay(60);
  }
  t0 = millis();
  while (Net::wifiUp() && !Net::linkUp() && millis() - t0 < 4000) {
    UI::bootStep("Finding phone", 72 + (millis() - t0) * 26 / 4000);
    delay(60);
  }
  UI::bootStep(Net::linkUp() ? "Connected!" : (Net::wifiUp() ? "Phone offline" : "No Wi-Fi"), 100);
  delay(350);

  Serial.printf("[boot] wifi %s ip %s server %s link %s\n", Net::wifiUp() ? "up" : "down", Net::ip().c_str(),
                Net::serverHost().c_str(), Net::linkUp() ? "up" : "down");
  Serial.println("[boot] type HELP for console commands");

  UI::startEyes();
  App::begin();
}

void loop() {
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
  UI::frame(now);
  uint32_t us = micros() - loopStart;
  gPerf.loops++;
  gPerf.loopUsSum += us;
  if (us > gPerf.loopUsMax) gPerf.loopUsMax = us;
  if (us / 1000.0f > Net::status().loopMaxMs) Net::status().loopMaxMs = us / 1000.0f;
  delay(1);
}
