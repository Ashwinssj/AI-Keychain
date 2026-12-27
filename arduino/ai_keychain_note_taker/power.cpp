#include "power.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <esp_task_wdt.h>

#include "audio.h"
#include "config.h"
#include "net.h"
#include "ui.h"
#include "wallclock.h"

namespace Power {

static bool bootDown() { return digitalRead(PIN_BTN_POWER) == LOW; }
static bool gWatching = false;

void watchdogBegin() {
  esp_task_wdt_config_t cfg = {};
  cfg.timeout_ms = 15000;
  cfg.idle_core_mask = 0;
  cfg.trigger_panic = true;                       // panic -> automatic restart
  if (esp_task_wdt_reconfigure(&cfg) != ESP_OK) esp_task_wdt_init(&cfg);
  gWatching = esp_task_wdt_add(NULL) == ESP_OK;
}

void feed() { if (gWatching) esp_task_wdt_reset(); }

void off(const char* reason, const char* title) {
  Serial.printf("[power] off (%s)\n", reason);
  UI::powerOffScreen(title);     // message, then an old-TV switch-off; panel off at the end
  Net::shutdown(reason);         // tell the phone, close the link, radio off
  Audio::shutdown();             // stop the mic clock: the INMP441 goes to sleep
  Clock::goingToSleep();         // the sleep clock is a rough one

  // Let go of BOOT first, or the press that switched us off would switch us straight back on.
  for (uint32_t t0 = millis(); bootDown() && millis() - t0 < 10000;) { delay(10); feed(); }
  delay(50);
  if (gWatching) { esp_task_wdt_delete(NULL); gWatching = false; }   // asleep is not "hung"

  const gpio_num_t pin = (gpio_num_t)PIN_BTN_POWER;
  gpio_sleep_set_direction(pin, GPIO_MODE_INPUT);
  gpio_sleep_set_pull_mode(pin, GPIO_PULLUP_ONLY);
  gpio_wakeup_enable(pin, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();

  for (;;) {
    esp_light_sleep_start();
    pinMode(PIN_BTN_POWER, INPUT_PULLUP);          // make sure the button reads properly again after sleep
    delay(5);
    // Woken by BOOT. Only a deliberate 1 s hold switches on; a bump in a pocket goes back to sleep.
    uint32_t t0 = millis();
    bool held = true;
    while (millis() - t0 < POWER_ON_HOLD_MS) {
      if (!bootDown()) { held = false; break; }
      delay(10);
    }
    if (!held) continue;
    // From here on the watchdog is back: whatever goes wrong, the chip restarts within 15 s instead of
    // sitting on "Starting..." forever.
    gWatching = esp_task_wdt_add(NULL) == ESP_OK;
    UI::powerOnSplash();
    // Wait for release, but never longer than 3 s (a software restart doesn't re-read the BOOT strap, so
    // restarting with it held is safe). This wait used to be unlimited: a pin stuck low froze the screen.
    for (uint32_t t1 = millis(); bootDown() && millis() - t1 < 3000;) delay(10);
    delay(30);
    esp_restart();
  }
}

}  // namespace Power
