// Soft power switch on the BOOT button (GPIO9), see power.h. Same behaviour as the Arduino version.
//
// GPIO9 can't wake the ESP32-C3 from deep sleep (only GPIO0-5 can), so "off" is light sleep with everything
// else shut down: radio off, microphone clock stopped, screen panel off, CPU halted.
#include "power.h"

#include <Arduino.h>

#include "audio.h"
#include "boot_guard.h"
#include "config.h"
#include "net.h"
#include "power_native.h"
#include "supervisor.h"
#include "ui.h"
#include "wallclock.h"

#include "driver/gpio.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "hal/usb_serial_jtag_ll.h"

namespace Power {

static uint32_t gWakeAfterS = 0;

static bool bootDown() { return digitalRead(PIN_BTN_POWER) == LOW; }

// While off, the USB part of the chip sleeps too, but its pull-up would keep telling a computer "I'm here".
// The computer asks, gets no answer, gives up, and then misses the real start until the cable is replugged.
// Letting go of the wire looks like unplugging, taking it back looks like plugging in.
static void usbPresent(bool yes) {
  const usb_serial_jtag_pull_override_vals_t pulls = {.dp_pu = yes, .dm_pu = false, .dp_pd = false, .dm_pd = false};
  usb_serial_jtag_ll_phy_enable_pull_override(&pulls);          // D+ up = "a device is here"
  if (yes) usb_serial_jtag_ll_phy_disable_pull_override();      // back to normal, with the pull-up bit on again
}

void watchdogBegin() {
  usbPresent(true);                                  // in case the chip restarted while it was "off"
  Supervisor::begin();
  Supervisor::watchThisTask();
}
void feed() { Supervisor::feedThisTask(); }
void wakeAfter(uint32_t seconds) { gWakeAfterS = seconds; }

void off(const char* reason, const char* title) {
  Serial.printf("[power] off (%s)\n", reason);
  UI::powerOffScreen(title);     // message, then an old-TV switch-off; panel off at the end
  Net::shutdown(reason);         // tell the phone, close the link, radio off
  Audio::shutdown();             // stop the mic clock: the INMP441 goes to sleep
  BootGuard::switchedOff();      // an orderly end, not a failed start
  Clock::goingToSleep();         // the sleep clock is a rough one

  // Let go of BOOT first, or the press that switched us off would switch us straight back on.
  for (uint32_t t0 = millis(); bootDown() && millis() - t0 < 10000;) { delay(10); feed(); }
  delay(50);
  Supervisor::releaseThisTask();                     // asleep is not "hung"

  const gpio_num_t pin = (gpio_num_t)PIN_BTN_POWER;
  gpio_sleep_set_direction(pin, GPIO_MODE_INPUT);
  gpio_sleep_set_pull_mode(pin, GPIO_PULLUP_ONLY);
  esp_sleep_enable_gpio_wakeup();
  if (gWakeAfterS) esp_sleep_enable_timer_wakeup(gWakeAfterS * 1000000ULL);
  usbPresent(false);

  // Still down after 10 s: stuck, or pressed by whatever is in the pocket. Then sleep until it comes up, and only
  // after that wait for a press. (A button that is always down would otherwise wake the chip at once, "switch on",
  // switch off again, and so on until the battery is empty.)
  bool ready = !bootDown();
  for (;;) {
    gpio_wakeup_enable(pin, ready ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL);
    esp_light_sleep_start();
    pinMode(PIN_BTN_POWER, INPUT_PULLUP);          // make sure the button reads properly again after sleep
    delay(5);
    bool held = true;
    if (gWakeAfterS && esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER) {
      esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);     // test wake-up: as if BOOT had been held
    } else if (!ready) {
      delay(30);
      ready = !bootDown();
      continue;
    } else {
      // Woken by BOOT. Only a deliberate 1 s hold switches on; a bump in a pocket goes back to sleep.
      for (uint32_t t0 = millis(); held && millis() - t0 < POWER_ON_HOLD_MS;) {
        held = bootDown();
        delay(10);
      }
    }
    if (!held) continue;
    // From here on the watchdog is back: whatever goes wrong, the chip restarts within 15 s instead of
    // sitting on "Starting..." forever.
    Supervisor::watchThisTask();
    usbPresent(true);
    UI::powerOnSplash();
    // Wait for release, but never longer than 3 s (a software restart doesn't re-read the BOOT strap, so
    // restarting with it held is safe).
    for (uint32_t t1 = millis(); bootDown() && millis() - t1 < 3000;) delay(10);
    delay(30);
    esp_restart();
  }
}

}  // namespace Power
