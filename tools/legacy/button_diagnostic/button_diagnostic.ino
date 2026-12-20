// Comprehensive Button Diagnostic
// Tests if buttons are being detected and reports issues

#define BUTTON_TALK  D6
#define BUTTON_SAVE  D7
#define BUTTON_NEXT  D10

// Button state tracking
bool lastTalkState = HIGH;
bool lastSaveState = HIGH;
bool lastNextState = HIGH;

unsigned long lastDebounceTime[3] = {0, 0, 0};
const unsigned long DEBOUNCE_MS = 50;

void setup() {
  Serial.begin(115200);
  delay(2000);
  
  Serial.println("\n========================================");
  Serial.println("BUTTON DIAGNOSTIC TEST");
  Serial.println("========================================");
  Serial.println("Testing buttons on XIAO ESP32C3");
  Serial.println("");
  Serial.println("Wiring Check:");
  Serial.println("  TALK: D6 (GPIO21) -> Button -> GND");
  Serial.println("  SAVE: D7 (GPIO20) -> Button -> GND");
  Serial.println("  NEXT: D10 (GPIO10) -> Button -> GND");
  Serial.println("");
  Serial.println("Press each button and watch for detection");
  Serial.println("========================================\n");
  
  pinMode(BUTTON_TALK, INPUT_PULLUP);
  pinMode(BUTTON_SAVE, INPUT_PULLUP);
  pinMode(BUTTON_NEXT, INPUT_PULLUP);
  
  // Print initial states
  Serial.println("Initial button states (HIGH = not pressed, LOW = pressed):");
  Serial.printf("  TALK (D6): %d\n", digitalRead(BUTTON_TALK));
  Serial.printf("  SAVE (D7): %d\n", digitalRead(BUTTON_SAVE));
  Serial.printf("  NEXT (D10): %d\n", digitalRead(BUTTON_NEXT));
  Serial.println("");
}

void loop() {
  // Read button states
  bool talkState = digitalRead(BUTTON_TALK);
  bool saveState = digitalRead(BUTTON_SAVE);
  bool nextState = digitalRead(BUTTON_NEXT);
  
  unsigned long currentTime = millis();
  
  // Check TALK button
  if (talkState != lastTalkState) {
    lastDebounceTime[0] = currentTime;
  }
  
  if ((currentTime - lastDebounceTime[0]) > DEBOUNCE_MS) {
    if (talkState != lastTalkState) {
      lastTalkState = talkState;
      if (talkState == LOW) {
        Serial.println("✓ TALK BUTTON PRESSED (D6 = LOW)");
      } else {
        Serial.println("✗ TALK BUTTON RELEASED (D6 = HIGH)");
      }
    }
  }
  
  // Check SAVE button
  if (saveState != lastSaveState) {
    lastDebounceTime[1] = currentTime;
  }
  
  if ((currentTime - lastDebounceTime[1]) > DEBOUNCE_MS) {
    if (saveState != lastSaveState) {
      lastSaveState = saveState;
      if (saveState == LOW) {
        Serial.println("✓ SAVE BUTTON PRESSED (D7 = LOW)");
      } else {
        Serial.println("✗ SAVE BUTTON RELEASED (D7 = HIGH)");
      }
    }
  }
  
  // Check NEXT button
  if (nextState != lastNextState) {
    lastDebounceTime[2] = currentTime;
  }
  
  if ((currentTime - lastDebounceTime[2]) > DEBOUNCE_MS) {
    if (nextState != lastNextState) {
      lastNextState = nextState;
      if (nextState == LOW) {
        Serial.println("✓ NEXT BUTTON PRESSED (D10 = LOW)");
      } else {
        Serial.println("✗ NEXT BUTTON RELEASED (D10 = HIGH)");
      }
    }
  }
  
  // Print status every 5 seconds if no button activity
  static unsigned long lastStatusPrint = 0;
  if (currentTime - lastStatusPrint > 5000) {
    lastStatusPrint = currentTime;
    Serial.println("\n--- Status Check ---");
    Serial.printf("TALK (D6): %d %s\n", talkState, talkState == HIGH ? "(not pressed)" : "(PRESSED!)");
    Serial.printf("SAVE (D7): %d %s\n", saveState, saveState == HIGH ? "(not pressed)" : "(PRESSED!)");
    Serial.printf("NEXT (D10): %d %s\n", nextState, nextState == HIGH ? "(not pressed)" : "(PRESSED!)");
    Serial.println("");
  }
  
  delay(10);
}
