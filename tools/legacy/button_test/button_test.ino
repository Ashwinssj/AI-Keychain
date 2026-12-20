/*
 * Button Test for XIAO ESP32C3
 * Tests each button individually to verify wiring and functionality
 * 
 * Wiring:
 *   Talk Button:  D6 (GPIO21) to GND
 *   Save Button:  D7 (GPIO20) to GND
 *   Next Button:  D10 (GPIO10) to GND
 */

#define BUTTON_TALK  D6
#define BUTTON_SAVE  D7
#define BUTTON_NEXT  D10

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== XIAO ESP32C3 Button Test ===");
  Serial.println("Press each button to test");
  Serial.println("Talk:  D6 (GPIO21)");
  Serial.println("Save:  D7 (GPIO20)");
  Serial.println("Next:  D10 (GPIO10)");
  Serial.println();
  
  pinMode(BUTTON_TALK, INPUT_PULLUP);
  pinMode(BUTTON_SAVE, INPUT_PULLUP);
  pinMode(BUTTON_NEXT, INPUT_PULLUP);
}

void loop() {
  // Read all buttons
  int talkState = digitalRead(BUTTON_TALK);
  int saveState = digitalRead(BUTTON_SAVE);
  int nextState = digitalRead(BUTTON_NEXT);
  
  // Print state changes
  static int lastTalk = HIGH, lastSave = HIGH, lastNext = HIGH;
  
  if (talkState != lastTalk) {
    Serial.printf("TALK button: %s (pin D6/GPIO21 = %d)\n", 
                  talkState == LOW ? "PRESSED" : "RELEASED", talkState);
    lastTalk = talkState;
  }
  
  if (saveState != lastSave) {
    Serial.printf("SAVE button: %s (pin D7/GPIO20 = %d)\n", 
                  saveState == LOW ? "PRESSED" : "RELEASED", saveState);
    lastSave = saveState;
  }
  
  if (nextState != lastNext) {
    Serial.printf("NEXT button: %s (pin D10/GPIO10 = %d)\n", 
                  nextState == LOW ? "PRESSED" : "RELEASED", nextState);
    lastNext = nextState;
  }
  
  // Print current state every 2 seconds if all released
  static unsigned long lastPrint = 0;
  if (millis() - lastPrint > 2000) {
    if (talkState == HIGH && saveState == HIGH && nextState == HIGH) {
      Serial.println("All buttons released (state: HIGH)");
    }
    lastPrint = millis();
  }
  
  delay(50);  // Small debounce delay
}
