# OLED Display & Button Troubleshooting Guide

## Problem: Blank OLED Screen When Buttons Are Pressed

If your OLED display shows a blank screen when you press buttons, follow these diagnostic steps:

---

## 🔍 Step 1: Run System Diagnostic

```bash
cd /home/karan/ardino
python3 diagnose_system.py
```

This will:
- Test system status
- Test text queries
- Monitor button presses
- Show if buttons are being detected

---

## 🔧 Step 2: Check Physical Connections

### Verify Wiring

**OLED Display (I2C):**
```
OLED Pin  →  XIAO Pin
VCC       →  3V3
GND       →  GND
SDA       →  D4 (GPIO6)
SCL       →  D5 (GPIO7)
```

**Buttons:**
```
TALK Button:  One leg → D6 (GPIO21), Other leg → GND
SAVE Button:  One leg → D7 (GPIO20), Other leg → GND
NEXT Button:  One leg → D10 (GPIO10), Other leg → GND
```

**Microphone (INMP441):**
```
INMP441 Pin  →  XIAO Pin
VDD          →  3V3
GND          →  GND
DIN          →  D3 (GPIO5)
SCK          →  D1 (GPIO3)
WS           →  D2 (GPIO4)
L/R          →  GND
```

---

## 🎯 Step 3: Test OLED Display Independently

### Test 1: Check I2C Communication

Upload this test sketch to verify OLED is working:

```cpp
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET -1
#define I2C_ADDRESS 0x3C  // Try 0x3D if 0x3C doesn't work

Adafruit_SH1106G display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

void setup() {
  Serial.begin(115200);
  Wire.begin(D4, D5);
  Wire.setClock(400000);
  
  Serial.println("Initializing OLED...");
  
  if (!display.begin(I2C_ADDRESS, true)) {
    Serial.println("OLED not found!");
    Serial.println("Try changing I2C_ADDRESS to 0x3D");
    while (true);
  }
  
  Serial.println("OLED initialized successfully!");
  
  // Test display
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("OLED");
  display.println("TEST");
  display.println("SUCCESS");
  display.display();
  
  Serial.println("Display test complete!");
}

void loop() {
  // Blink between two messages
  static bool state = false;
  state = !state;
  
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  
  if (state) {
    display.println("OLED");
    display.println("WORKING!");
  } else {
    display.println("If you");
    display.println("See this,");
    display.println("OLED is OK!");
  }
  
  display.display();
  delay(1000);
}
```

**Expected Result:** OLED should show alternating messages every second.

---

## 🔘 Step 4: Test Buttons Independently

Upload this test sketch to verify buttons are working:

```cpp
#define BUTTON_TALK  D6
#define BUTTON_SAVE  D7
#define BUTTON_NEXT  D10

void setup() {
  Serial.begin(115200);
  Serial.println("Button Test Starting...");
  
  pinMode(BUTTON_TALK, INPUT_PULLUP);
  pinMode(BUTTON_SAVE, INPUT_PULLUP);
  pinMode(BUTTON_NEXT, INPUT_PULLUP);
  
  Serial.println("Press each button to test");
  Serial.println("TALK:  D6 (GPIO21)");
  Serial.println("SAVE:  D7 (GPIO20)");
  Serial.println("NEXT:  D10 (GPIO10)");
}

void loop() {
  static int lastTalk = HIGH, lastSave = HIGH, lastNext = HIGH;
  
  int talkState = digitalRead(BUTTON_TALK);
  int saveState = digitalRead(BUTTON_SAVE);
  int nextState = digitalRead(BUTTON_NEXT);
  
  if (talkState != lastTalk) {
    Serial.printf("TALK button: %s\n", talkState == LOW ? "PRESSED" : "RELEASED");
    lastTalk = talkState;
  }
  
  if (saveState != lastSave) {
    Serial.printf("SAVE button: %s\n", saveState == LOW ? "PRESSED" : "RELEASED");
    lastSave = saveState;
  }
  
  if (nextState != lastNext) {
    Serial.printf("NEXT button: %s\n", nextState == LOW ? "PRESSED" : "RELEASED");
    lastNext = nextState;
  }
  
  delay(50);
}
```

**Expected Result:** Serial monitor should show "PRESSED" and "RELEASED" when you press each button.

---

## 🐛 Common Issues & Solutions

### Issue 1: OLED Shows Nothing

**Possible Causes:**
1. Wrong I2C address (try 0x3D instead of 0x3C)
2. Wrong display type (SH1106 vs SSD1306)
3. Loose wiring
4. Display not powered

**Solutions:**
```cpp
// Try different I2C address
#define I2C_ADDRESS 0x3D  // Change from 0x3C to 0x3D

// Or try SSD1306 instead of SH1106
#include <Adafruit_SSD1306.h>
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

// Initialize with SSD1306
display.begin(SSD1306_SWITCHCAPVCC, I2C_ADDRESS);
```

### Issue 2: Buttons Not Detected

**Possible Causes:**
1. Buttons not connected to GND
2. Wrong GPIO pins
3. Buttons wired backwards
4. Internal pull-up not enabled

**Solutions:**
```cpp
// Verify pin definitions
#define BUTTON_TALK  D6    // Should be GPIO21
#define BUTTON_SAVE  D7    // Should be GPIO20
#define BUTTON_NEXT  D10   // Should be GPIO10

// Verify pull-up is enabled
pinMode(BUTTON_TALK, INPUT_PULLUP);  // Must have INPUT_PULLUP

// Verify wiring: One leg to pin, other leg to GND
// NOT: One leg to 3V3, other to pin (that's backwards)
```

### Issue 3: Display Works But Buttons Don't

**Check:**
1. Are you pressing the buttons?
2. Do you hear a click?
3. Are buttons properly soldered/wired?
4. Try different buttons

**Test:**
```bash
# Run button diagnostic
python3 /home/karan/ardino/diagnose_system.py

# Watch serial output while pressing buttons
# Should see "TALK button: PRESSED" etc.
```

### Issue 4: Buttons Work But Display Doesn't Update

**Check:**
1. Is `display.display()` being called?
2. Is `display.clearDisplay()` being called before drawing?
3. Are you using correct text color?

**Fix:**
```cpp
// Always call these in order:
display.clearDisplay();           // 1. Clear
display.setTextColor(SSD1306_WHITE);  // 2. Set color
display.setCursor(0, 0);          // 3. Set position
display.println("Text");          // 4. Draw
display.display();                // 5. Update screen (REQUIRED!)
```

---

## 📊 Step 5: Check Serial Output

Run the monitor to see what's happening:

```bash
python3 /home/karan/ardino/monitor_buttons.py
```

**What to Look For:**
- `[Talk] -> recording` - TALK button working
- `[Save] requested` - SAVE button working
- `[Next] -> emotion` - NEXT button working
- `[WS] connected` - WebSocket connected
- Any error messages

---

## 🔧 Step 6: Verify Power Supply

**Check:**
1. Is XIAO powered via USB?
2. Is OLED getting 3.3V?
3. Is voltage stable?

**Test:**
```bash
# Measure voltage at OLED VCC pin
# Should be 3.3V ± 0.1V

# Measure voltage at XIAO 3V3 pin
# Should be 3.3V ± 0.1V
```

---

## 🎯 Quick Diagnostic Checklist

- [ ] OLED shows test pattern (run OLED test sketch)
- [ ] Buttons show PRESSED/RELEASED in serial (run button test sketch)
- [ ] I2C address is correct (0x3C or 0x3D)
- [ ] Display type is correct (SH1106 or SSD1306)
- [ ] All wires are securely connected
- [ ] Buttons are connected to GND (not 3V3)
- [ ] `display.display()` is called after drawing
- [ ] Power supply is stable (3.3V)
- [ ] No short circuits
- [ ] Firmware is uploaded correctly

---

## 🚀 Next Steps

### If OLED Still Not Working:

1. **Try different I2C address:**
   ```cpp
   #define I2C_ADDRESS 0x3D  // or 0x3C
   ```

2. **Try SSD1306 library instead of SH1106:**
   ```cpp
   #include <Adafruit_SSD1306.h>
   ```

3. **Check display datasheet** for correct initialization

4. **Try another OLED** to rule out hardware failure

### If Buttons Still Not Working:

1. **Check continuity** with multimeter
2. **Try different GPIO pins**
3. **Check button orientation** (some buttons are directional)
4. **Verify pull-up resistors** are enabled

---

## 📞 Still Having Issues?

1. Run diagnostic: `python3 /home/karan/ardino/diagnose_system.py`
2. Check serial output: `python3 /home/karan/ardino/monitor_buttons.py`
3. Test OLED independently (use test sketch above)
4. Test buttons independently (use test sketch above)
5. Verify all wiring connections
6. Check power supply voltage

---

**Most common fix:** Change I2C address from `0x3C` to `0x3D` in the firmware!
