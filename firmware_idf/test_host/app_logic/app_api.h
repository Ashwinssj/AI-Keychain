// What the test knows of one build of the app (app.cpp, ui.cpp, wallclock.cpp, buttons.h), loaded as a shared library.
#pragma once
#include <deque>
#include <string>
#include <vector>

#include "host.h"

struct AppWorld : World {
  bool down[40] = {};                               // pins held low
  std::deque<std::string> in;                       // from the phone and from the network task
  std::vector<std::string> out;                     // to the phone
  uint32_t cpuPerMessage = 0;                       // microseconds the chip needs to take one message
  bool recording = false, paused = false;
  uint32_t streamedMs = 0;
  int64_t wall = 0;                                 // the chip's own clock: microseconds since 1970 at virtual time 0
  std::string off;                                  // why it switched itself off
};

struct AppApi {
  void (*attach)(Host*, AppWorld*);
  void (*uiBegin)();
  void (*startEyes)();
  void (*begin)();
  void (*pass)();                                   // one pass of the main loop, as main.cpp and the .ino do it
  void (*console)(const char*);
  const char* (*screenName)();
  bool (*panelOn)();
};
extern "C" const AppApi* appApi();
