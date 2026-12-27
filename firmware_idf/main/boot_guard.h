// Why did the chip start, and does it keep failing to?
//
// The screen keeps its last picture while the chip restarts. So a keychain that cannot get past the start
// (an almost empty battery: the voltage collapses each time the radio switches on) looks frozen on
// "Starting", for as long as the battery lasts, and no button helps. This module notices that:
//
//   voltage dips   1st: start again with a gentler radio   2nd: gentler still, after a pause
//                  3rd in a row: say "Battery low", switch off, wait for BOOT
//   power losses   5th in a row: the same
//   crashes        3rd in a row: pause (growing each time), 7th: switch off
//
// During the pauses any button but BOOT means "go on". A start counts as good after a minute. Every reset reason and the last crash are kept and reported to the
// phone (HELLO) and on the console (BOOTINFO).
#pragma once
#include <Arduino.h>

namespace BootGuard {
void begin();                  // first thing after Settings::begin()
void holdBack();               // after the screen is up: may pause, or switch off, instead of starting
bool waitForBootRelease();     // before anything power-hungry starts; true: still down after 8 s
void beforeRadio();            // network task, right before the radio starts
void running(uint32_t now);    // main loop
void switchedOff();            // orderly power off
String json();                 // fields for HELLO: "reset":"...","starts":1,...
void print();                  // console
void test(const String& what); // console: TEST PANIC | HANG | DIPS <n> [seconds] | CRASHES <n>
}
