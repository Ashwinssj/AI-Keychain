// The test compares two builds of the same display code, each loaded as a shared library ("side"):
//   original: Adafruit_SH110X + Adafruit_GFX + BusIO + the Arduino core's String/Print
//   new     : components/display + components/gfx + components/arduino_compat
// This is everything the two sides and the test programs know about each other.
#pragma once
#include <stddef.h>
#include <stdint.h>

// What a side sees of the world. The test programs implement it: virtual clock, seeded random numbers and an
// I2C bus with a model of the panel on it.
struct Host {
  virtual ~Host() {}
  virtual uint64_t us() = 0;
  virtual void wait(uint32_t ms) = 0;
  virtual long rnd(long from, long below) = 0;
  virtual void speed(uint32_t hz) = 0;
  virtual bool probe(uint8_t address, int timeoutMs) = 0;
  virtual bool write(uint8_t address, const uint8_t* data, size_t n, int timeoutMs) = 0;   // one I2C transaction
  virtual bool read(uint8_t address, uint8_t control, uint8_t* to, size_t n, int timeoutMs) = 0;   // new driver only
  virtual void recover() = 0;
  virtual bool allocate() { return true; }          // ESP-IDF's driver needs memory for its bus and its device
  // Screens only: what ui.cpp asked of the library, seen by hook/Adafruit_SH110X.h.
  virtual void calling() {}                         // one of the three calls below begins
  virtual void displayed(const uint8_t*) {}         // display() returned; the frame buffer
  virtual void contrast(uint8_t) {}                 // setContrast() returned
  virtual void command(uint8_t) {}                  // oled_command() returned
  virtual void mirrored(const uint8_t*) {}          // Net::offerFrame()
};

// One drawing call.
enum Kind : uint8_t {
  kPixel, kVLine, kHLine, kLine, kRect, kFillRect, kRoundRect, kFillRoundRect, kCircle, kFillCircle, kTriangle,
  kFillTriangle, kBitmap, kBitmapBg, kText, kChar, kClear, kRotation,      // what ui.cpp and RoboEyes use
  kFillScreen, kWriteRect, kWriteVLine, kWriteHLine, kXBitmap, kEllipse, kFillEllipse, kCircleHelper,
  kFillCircleHelper, kRotatedRect, kFillRotatedRect, kGetPixel,            // the rest of the library's 1-bit drawing
  kKinds
};
struct Op {
  uint8_t kind;
  int16_t a[7];
  uint16_t color, bg;
  uint8_t sizeX, sizeY;
  bool wrap, cp437;
  char text[24];
  const uint8_t* bits;
};

struct DriverApi {
  void (*attach)(Host*);
  void (*create)();                                 // a fresh display object, as after a restart
  bool (*begin)();
  int (*draw)(const Op&);                           // returns what the call returned (getPixel, print), else 0
  void (*display)();
  void (*contrast)(uint8_t);
  void (*command)(uint8_t);
  const uint8_t* (*buffer)();
  uint32_t (*state)();                              // rotation, size and text cursor in one number
};
extern "C" const DriverApi* driverApi();

// What the stubs for Net::, Audio::, Clock:: and Claude:: answer; one object, read by both sides.
struct ClaudeWorld {                                // Claude::State in claude.h
  struct Row { char mark = '-'; bool fresh = false; const char *title = "", *info = ""; };
  bool on = false, listed = false, loaded = false, talking = false;
  int count = 0, at = 0, page = 0;
  Row list[8], one;
  uint32_t since = 0;
  const char *activity = "", *answer = "", *words = "";
};
struct World {
  ClaudeWorld claude;
  bool wifi = false, link = false;
  int rssi = -60;
  const char *ip = "192.168.1.23", *server = "192.168.1.7", *ssid = "HomeNet", *preferred = "";
  int batteryPct = -1;
  float batteryV = 0;
  uint8_t level = 0;                                // microphone meter, 0..100
  uint8_t art[512] = {};
  uint32_t artVersion = 0;
  bool hasArt = false;
  bool timeKnown = false, h24 = false;
  uint32_t time0 = 0;                               // local unix time at virtual clock 0
};

struct UiApi {
  void (*attach)(Host*, const World*);
  void (*begin)();
  void (*startEyes)();
  void (*bootStep)(const char*, uint8_t);
  void (*setScreen)(int);
  int (*screen)();
  const char* (*screenName)();
  void (*frame)(uint32_t);
  void (*setReply)(const char*, bool chat);
  void (*clearReply)();
  bool (*hasReply)();
  bool (*nextPage)();
  void (*setSaved)(bool);
  void (*setChatTurns)(uint16_t);
  void (*setLanguage)(const char*);
  void (*setAiName)(const char*);
  void (*setMusic)(bool active, bool playing, uint32_t pos, uint32_t dur, const char* app, const char* title, const char* artist);
  void (*setMusicMode)(bool);
  void (*musicButton)(uint8_t);
  void (*setRecording)(bool chat, bool paused, uint32_t ms);
  void (*setLiveText)(const char*);
  void (*setStage)(const char*);
  void (*setHeard)(const char*);
  void (*toast)(const char*, int icon, uint16_t ms);
  void (*setHold)(const char*, uint32_t held, uint32_t target);
  void (*clearHold)();
  void (*setMood)(uint8_t, bool announce);
  uint8_t (*mood)();
  void (*react)(int, uint16_t ms);
  void (*setSleeping)(bool);
  void (*setPanel)(bool);
  bool (*panelOn)();
  void (*screenOffEffect)();
  void (*powerOffScreen)(const char*);
  void (*powerOnSplash)();
  bool (*musicPlaying)();
  void (*notify)(const char* app, const char* title, const char* text);
  bool (*notifyShowing)();
  void (*dismissNotify)();
  void (*setChoice)(const char* kind, uint8_t n, const char* const* names, const char* const* subs, uint32_t ms);
  void (*setChoiceIndex)(uint8_t);
  const uint8_t* (*buffer)();
  void (*setClaudeCard)(uint32_t);
  void (*claudeMore)();
  void (*claudeHint)(const char*);
  void (*notifySecret)(const char*, const char*, const char*);
};
extern "C" const UiApi* uiApi();
