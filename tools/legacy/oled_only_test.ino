// Minimal OLED Test - Verify OLED display is working
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET -1
#define I2C_ADDRESS 0x3C  // Try 0x3D if this doesn't work

Adafruit_SH1106G display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

void setup() {
  Serial.begin(115200);
  delay(1000);
  
  Serial.println("=== OLED Test ===");
  Serial.println("Initializing I2C...");
  
  Wire.begin(D4, D5);
  Wire.setClock(400000);
  
  Serial.println("Initializing OLED at 0x3C...");
  
  if (!display.begin(I2C_ADDRESS, true)) {
    Serial.println("Failed at 0x3C, trying 0x3D...");
    if (!display.begin(0x3D, true)) {
      Serial.println("ERROR: OLED not found!");
      Serial.println("Check wiring:");
      Serial.println("  SDA → D4 (GPIO6)");
      Serial.println("  SCL → D5 (GPIO7)");
      Serial.println("  VCC → 3V3");
      Serial.println("  GND → GND");
      while (true);
    }
  }
  
  Serial.println("✓ OLED initialized successfully!");
  Serial.println("You should see alternating messages on the OLED");
  
  // Test display
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(SH110X_WHITE);
  display.setCursor(0, 0);
  display.println("OLED");
  display.println("TEST");
  display.display();
  
  delay(2000);
}

void loop() {
  static bool state = false;
  state = !state;
  
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(SH110X_WHITE);
  display.setCursor(0, 0);
  
  if (state) {
    display.println("OLED");
    display.println("WORKING!");
    Serial.println("Displaying: OLED WORKING!");
  } else {
    display.println("If you");
    display.println("See this,");
    display.println("OLED is OK!");
    Serial.println("Displaying: OLED is OK!");
  }
  
  display.display();
  delay(2000);
}
