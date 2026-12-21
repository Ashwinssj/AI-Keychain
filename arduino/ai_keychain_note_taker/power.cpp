#include "power.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_sleep.h>

#include "audio.h"
#include "config.h"
#include "net.h"
#include "ui.h"

namespace Power {

static bool bootDown() { return digitalRead(PIN_BTN_POWER) == LOW; }

void off(const char* reason, const char* title) {
  Serial.printf("[power] off (%s)\n", reason);
  UI::powerOffScreen(title);     // message, then an old-TV switch-off; panel off at the end
  Net::shutdown(reason);         // tell the phone, close the link, radio off
  Audio::shutdown();             // stop the mic clock: the INMP441 goes to sleep

  // Let go of BOOT first, or the press that switched us off would switch us straight back on.
  while (bootDown()) delay(10);
  delay(50);

  const gpio_num_t pin = (gpio_num_t)PIN_BTN_POWER;
  gpio_sleep_set_direction(pin, GPIO_MODE_INPUT);
  gpio_sleep_set_pull_mode(pin, GPIO_PULLUP_ONLY);
  gpio_wakeup_enable(pin, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();

  for (;;) {
    esp_light_sleep_start();
    // Woken by BOOT. Only a deliberate 1 s hold switches on; a bump in a pocket goes back to sleep.
    uint32_t t0 = millis();
    bool held = true;
    while (millis() - t0 < POWER_ON_HOLD_MS) {
      if (!bootDown()) { held = false; break; }
      delay(10);
    }
    if (!held) continue;
    UI::powerOnSplash();
    while (bootDown()) delay(10);  // BOOT held during a restart would enter firmware-download mode
    delay(30);
    esp_restart();
  }
}

}  // namespace Power
