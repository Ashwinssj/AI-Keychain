// Minimal Button Test - Verify buttons are working
#define BUTTON_TALK  D6
#define BUTTON_SAVE  D7
#define BUTTON_NEXT  D10

void setup() {
  Serial.begin(115200);
  pinMode(BUTTON_TALK, INPUT_PULLUP);
  pinMode(BUTTON_SAVE, INPUT_PULLUP);
  pinMode(BUTTON_NEXT, INPUT_PULLUP);
  Serial.println("=== Button Test ===");
  Serial.println("Press each button to test");
  Serial.println("TALK: D6 (GPIO21)");
  Serial.println("SAVE: D7 (GPIO20)");
  Serial.println("NEXT: D10 (GPIO10)");
}

void loop() {
  if (digitalRead(BUTTON_TALK) == LOW) {
    Serial.println("✓ TALK button pressed!");
    delay(300);
  }
  if (digitalRead(BUTTON_SAVE) == LOW) {
    Serial.println("✓ SAVE button pressed!");
    delay(300);
  }
  if (digitalRead(BUTTON_NEXT) == LOW) {
    Serial.println("✓ NEXT button pressed!");
    delay(300);
  }
}
