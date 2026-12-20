// OLED user interface: animated eyes + widgets, one screen at a time.
//
// Every frame (eyes or widget screens) goes through one display() hook that
// draws the overlays (captions, toasts, hold-progress bar) and feeds the live
// mirror shown in the phone app. Text can therefore never be overwritten by
// the eye animation — the bug the previous firmware kept patching around.
#pragma once
#include <Arduino.h>

enum class Screen : uint8_t { BOOT, HOME, INFO, REC, THINKING, REPLY, CHAT, CHAT_REC, SLEEP };
enum class Icon : uint8_t { NONE, CHECK, CROSS, INFO, MIC, CHAT, WIFI };
enum class React : uint8_t { Joy, Sad, Confused, Surprised };

namespace UI {
void begin();
void startEyes();               // after boot: start the RoboEyes animation
void bootStep(const char* text, uint8_t percent);

void setScreen(Screen s);
Screen screen();
const char* screenName();
void frame(uint32_t now);

// Reply viewer (notes + chat)
void setReply(const char* text, bool chat);
void clearReply();
bool hasReply();
bool nextPage();             // true when it wrapped back to the first page
void setSaved(bool saved);
void setChatTurns(uint16_t n);

// Language the brain uses (shown as a tag: "HI", "MR"; empty for English)
void setLanguage(const char* code);

// Recording widget
void setRecording(bool chat, bool paused, uint32_t elapsedMs);
void setLiveText(const char* text);     // words recognised so far (shown while recording)

// Thinking caption
void setStage(const char* stage);
void setHeard(const char* text);

// Overlays
void toast(const char* text, Icon icon = Icon::INFO, uint16_t ms = 1500);
void setHold(const char* label, uint32_t heldMs, uint32_t targetMs);
void clearHold();

// Eyes
void setMood(uint8_t mood, bool announce);
uint8_t mood();
const char* moodName(uint8_t mood);
void react(React r, uint16_t ms = 1800);
void setSleeping(bool sleeping);

const uint8_t* buffer();
}
