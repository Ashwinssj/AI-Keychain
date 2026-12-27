// A pretend keychain for the real main.cpp, power.cpp, boot_guard.cpp, supervisor.cpp and app.cpp. Times in ms.
#pragma once
#include <stdint.h>

enum State { STARTING, RUNNING, OFF, OFF_UNTIL_RELEASED, FLASHING };
enum ButtonId { BOOT, TALK, SAVE, NEXT };                           // BOOT, D6, D7, D10

// Shared by all processes: every start of the chip is a process of its own, like a fresh RAM.
struct World {
  // what happens to the keychain (the test fills this in)
  uint64_t end, quietFrom;                                          // quietFrom: nothing more happens, big steps will do
  struct { uint64_t a, b; } press[4][420]; int presses[4];
  struct { uint64_t at; char text[80]; } msg[420]; int msgs;        // from the phone, or "@..." from the network code
  struct { uint64_t at; char text[80]; } typed[20]; int typeds;     // on the USB console
  struct { uint64_t at; int reason, rom; bool powerLost; } kill[40]; int kills;
  struct { uint64_t at; bool up; } link[200]; int links;            // the phone goes and comes back
  bool sketch;                                                      // the program is the Arduino sketch: no boot guard
  bool wifi, phone, computer;                                       // within reach when it starts; a USB host is there
  uint32_t wifiAfter, linkAfter, shutdownMs;
  int weakStarts; uint32_t weakAfter;                               // so many times the voltage collapses, so long after the radio starts
  int crashStarts; uint32_t crashAfter;
  struct { char text[40]; uint64_t from, ms; } tapWhen;             // BOOT is pressed for so long when the start says this
  struct { char text[40]; uint64_t from; } hangWhen;                // the program hangs, once, when the display says this
  uint32_t hangs;
  uint32_t uptime;                                                  // what millis() begins with: switched on long ago
  uint64_t healthyFrom;                                             // from then on neither of the two
  // the chip
  uint64_t T, boot;
  int reason, rom;
  char rtc[256];
  struct { char key[16], value[200]; } nvs[40]; int nvsN;
  bool usbPullUp;
  int iMsg, iTyped, iKill;
  // what came of it
  int state;
  struct { uint64_t t; int s; } history[3000]; int nHistory;
  uint32_t starts, watchdogs, trouble, flashing;
  bool music, playing, linkUp;
  bool verbose;
  char log[600000]; unsigned nLog;
};
extern World* W;

void runWorld();                                                    // from T to end
void note(const char* format, ...) __attribute__((format(printf, 1, 2)));
