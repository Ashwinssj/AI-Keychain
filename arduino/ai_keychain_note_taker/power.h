#pragma once
// Soft power switch on the XIAO's BOOT button (GPIO9).
//
// The ESP32-C3 can only wake from deep sleep on GPIO0-5, and BOOT is GPIO9, so "off" is
// light sleep with everything else shut down: Wi-Fi radio off, mic clock stopped,
// OLED panel off, CPU halted. Holding BOOT for 1 s wakes it and restarts cleanly.

namespace Power {
// Hardware watchdog on the main loop: if the firmware stops responding for 15 s (a hang at boot, a stuck
// screen), the chip restarts itself instead of freezing. Call feed() regularly.
void watchdogBegin();
void feed();
// Shuts everything down and sleeps until BOOT is held for POWER_ON_HOLD_MS, then restarts.
// title is shown before the screen switches off ("Powering off", "Battery low", ...).
[[noreturn]] void off(const char* reason, const char* title);
}
