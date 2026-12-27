// OLED user interface: animated eyes + widgets, one screen at a time.
//
// Every frame (eyes or widget screens) goes through one display() hook that
// draws the overlays (captions, toasts, hold-progress bar) and feeds the live
// mirror shown in the phone app. Text can therefore never be overwritten by
// the eye animation — the bug the previous firmware kept patching around.
#pragma once
#include <Arduino.h>

enum class Screen : uint8_t { BOOT, HOME, INFO, REC, THINKING, REPLY, CHAT, CHAT_REC, SLEEP, MUSIC, CHOICE, CLOCK,
                              CLAUDE, CLAUDE_ONE, CLAUDE_ASK };   // sessions on the laptop, one of them, "send this?"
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
void setAiName(const char* name);      // "Mimo": shown on the chat screens

// Music (now playing on the phone)
void setMusic(bool active, bool playing, uint32_t posMs, uint32_t durMs, const char* app, const char* title, const char* artist);
void setMusicMode(bool music);          // shown on the status card
void musicButton(uint8_t which);        // 0 = prev, 1 = play/pause, 2 = next: flash the icon (and flip play/pause at once)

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

// Power / screen
void setPanel(bool on);                 // OLED panel on/off (off = dark, nothing drawn)
bool panelOn();
void screenOffEffect();                 // quick old-TV switch-off, then panel off
void powerOffScreen(const char* title); // message + old-TV switch-off, panel off
void powerOnSplash();                   // panel on, "Starting..." (while BOOT is still held)
bool musicPlaying();

// Phone actions
void notify(const char* app, const char* title, const char* text);   // pop-up card over any screen (6 s)
void notifySecret(const char* app, const char* title, const char* text);   // the same, but not in the phone app's live picture
bool notifyShowing();
void dismissNotify();
void setChoice(const char* kind, uint8_t count, const char* const* names, const char* const* subs, uint32_t timeoutMs);
void setChoiceIndex(uint8_t i);

// Claude pages (what they show is in Claude::state())
uint8_t claudePages();                  // of the last answer; 0 = there is none
void setClaudeCard(uint32_t timeoutMs); // the command that was understood, from its first line
void claudeMore();                      // next lines of the card
bool claudeAllSeen();                   // all of its lines have been on the display
void claudeHint(const char* text);      // at the lower edge of the card for a moment, 21 letters; nothing ever covers the words

const uint8_t* buffer();
}
