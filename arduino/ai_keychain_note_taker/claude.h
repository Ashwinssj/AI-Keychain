// The "Claude" pages: the Claude Code sessions on the laptop. Everything here comes from the helper on the laptop
// (laptop_helper/) and goes to it, encrypted from end to end with a key that was handed over by USB cable; the
// phone passes the messages on without being able to read them. Without a key there are no such pages.
// (Both firmware builds, Arduino and ESP-IDF, compile this file.)
#pragma once
#include <Arduino.h>

namespace Claude {

constexpr uint8_t kMaxSessions = 8;
constexpr uint16_t kMaxWords = 1100;         // of a command, as in claude_helper.py: all of them are shown, or none is sent

// What a session is doing: '-' nothing, 'o' open in the app on the laptop, 'b' busy there, 'r' working for the keychain,
// 'a' the same, but in the app (only there it can be stopped), 'q' waiting for its turn.
struct Session {
  char key[9];
  char mark;
  bool fresh;                                // an answer nobody has looked at
  char title[41];
  char info[22];                             // folder and age, ready to show
};
inline bool works(const Session& s) { return s.mark == 'r' || s.mark == 'a' || s.mark == 'q'; }   // for the keychain

struct State {
  bool on;                                   // the laptop is there and has the right key
  bool listed;                               // sessions[] is filled
  uint8_t count, at;                         // at = the chosen row
  Session list[kMaxSessions];

  Session one;                               // the session that is open on the keychain (key "" = none)
  bool loaded;                               // answer[] belongs to it
  char activity[22];                         // "Reading ui.cpp"
  uint32_t since;                            // millis() when it began to work
  char answer[601];
  uint8_t page;                              // 0 = microphone or progress, 1... = pages of the answer

  bool talking;                              // recording or recognising a command ...
  bool said;                                 // ... and the recording is over: only now its words may come
  char ticket[9];                            // of the command on the card
  char words[kMaxWords + 1];
};

enum class Event : uint8_t { None, Off, Opened, Ask, Done, Failed, Popup };
struct News {
  Event what = Event::None;
  bool open = false;                         // it is about the session that is open on the keychain
  const char *key = "", *title = "", *text = "";   // valid until the next message
};

void begin();                                // reads the key
bool paired();
bool setKey(const String& hex);              // 64 hex digits, or "OFF": forget it
News onPhone(const String& message);         // "CC:..."
void loop();                                 // starts the channel again when it broke
void linkDown();                             // the phone is gone

const State& state();
void askList();
void choose(int step);                       // the row below or above, round and round
void open();                                 // the chosen row
void setPage(uint8_t page);                  // 1...: the answer is on the display; a new one counts as read then
void talk();                                 // a command for the open session is about to be spoken ...
String talkStart();                          // ... "REC:START:CLAUDE:<number>" for the phone
void talkOver();                             // the recording is complete
void stopTalking();
bool answerCard(bool send);                  // false: it could not be told to the laptop
bool lostCommand();                          // once: the connection went before the laptop said that it has the last one
bool stopWork();
void announced(const char* key);             // a new answer was shown as a pop-up
void leave();
String describe();                           // one line for the console

}  // namespace Claude
