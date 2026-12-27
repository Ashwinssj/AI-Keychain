// Debounced button with tap / hold detection and remote ("virtual") presses.
//
// Events are edge-triggered and valid for exactly one update():
//   pressed()      went down this frame
//   tapped()       released before LONG_PRESS_MS
//   longReached()  has been held for LONG_PRESS_MS (fires while still held)
//   vlongReached() has been held for VLONG_PRESS_MS (fires while still held)
//   released()     went up this frame (heldMs() = how long it was down)
//   longReleased() released after LONG_PRESS_MS
#pragma once
#include <Arduino.h>
#include "config.h"

class Button {
 public:
  Button(uint8_t pin, const char* name) : pin_(pin), name_(name) {}

  // ignoreHeld: a button that is already down now counts only after it has been let go once.
  void begin(bool ignoreHeld = false) {
    pinMode(pin_, INPUT_PULLUP);
    if (ignoreHeld && digitalRead(pin_) == LOW) down_ = lastRaw_ = ignoring_ = true;
  }
  const char* name() const { return name_; }

  // Remote control: from the phone app, or (cable) typed on the USB console.
  void virtualDown(bool cable) { virt_ = true; cable_ = cable; virtAt_ = millis(); }
  void virtualUp() { virt_ = false; }
  void pulse(uint32_t ms, bool cable) { pulseUntil_ = millis() + ms; cable_ = cable; }

  // This press came from somebody who has the keychain, not over the network.
  bool byHand() const { return byHand_; }

  // Swallow everything until the button is released (e.g. the press that woke the screen).
  void ignoreUntilRelease() { if (down_) ignoring_ = true; }

  void update(uint32_t now) {
    if (virt_ && (int32_t)(now - virtAt_) > 90000) virt_ = false;  // safety: lost "up"
    if (pulseUntil_ && (int32_t)(now - pulseUntil_) >= 0) pulseUntil_ = 0;
    bool raw = digitalRead(pin_) == LOW || virt_ || pulseUntil_;
    if (raw != lastRaw_) { lastRaw_ = raw; changedAt_ = now; }

    evPressed_ = evReleased_ = evLong_ = evVLong_ = false;
    if (raw != down_ && now - changedAt_ >= DEBOUNCE_MS) {
      down_ = raw;
      if (down_) {
        downAt_ = now;
        byHand_ = digitalRead(pin_) == LOW || cable_;
        longFired_ = vlongFired_ = false;
        evPressed_ = !ignoring_;
      } else {
        heldMs_ = now - downAt_;
        evReleased_ = !ignoring_;
        ignoring_ = false;
      }
    }
    if (down_ && !ignoring_) {
      uint32_t h = now - downAt_;
      if (!longFired_ && h >= LONG_PRESS_MS) { longFired_ = true; evLong_ = true; }
      if (!vlongFired_ && h >= VLONG_PRESS_MS) { vlongFired_ = true; evVLong_ = true; }
    }
  }

  bool isDown() const { return down_ && !ignoring_; }
  uint32_t heldFor(uint32_t now) const { return isDown() ? now - downAt_ : 0; }
  uint32_t heldMs() const { return heldMs_; }

  bool pressed() const { return evPressed_; }
  bool released() const { return evReleased_; }
  bool tapped() const { return evReleased_ && heldMs_ < LONG_PRESS_MS; }
  bool longReleased() const { return evReleased_ && heldMs_ >= LONG_PRESS_MS; }
  bool vlongReleased() const { return evReleased_ && heldMs_ >= VLONG_PRESS_MS; }
  bool longReached() const { return evLong_; }
  bool vlongReached() const { return evVLong_; }

 private:
  uint8_t pin_;
  const char* name_;
  bool lastRaw_ = false, down_ = false, ignoring_ = false;
  bool longFired_ = false, vlongFired_ = false;
  bool evPressed_ = false, evReleased_ = false, evLong_ = false, evVLong_ = false;
  bool virt_ = false, cable_ = false, byHand_ = false;
  uint32_t virtAt_ = 0, pulseUntil_ = 0;
  uint32_t changedAt_ = 0, downAt_ = 0, heldMs_ = 0;
};
