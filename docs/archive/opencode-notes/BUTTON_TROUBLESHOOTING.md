# Button Troubleshooting Guide

## Problem: Buttons Not Working

You've uploaded the button diagnostic sketch. Now follow these steps:

## Step 1: Check Serial Output

The diagnostic should show:
```
========================================
BUTTON DIAGNOSTIC TEST
========================================
Testing buttons on XIAO ESP32C3

Wiring Check:
  TALK: D6 (GPIO21) -> Button -> GND
  SAVE: D7 (GPIO20) -> Button -> GND
  NEXT: D10 (GPIO10) -> Button -> GND

Press each button and watch for detection
========================================

Initial button states (HIGH = not pressed, LOW = pressed):
  TALK (D6): 1
  SAVE (D7): 1
  NEXT (D10): 1
```

## Step 2: Press Each Button

**Press the TALK button (D6):**
- Should see: `✓ TALK BUTTON PRESSED (D6 = LOW)`
- When released: `✗ TALK BUTTON RELEASED (D6 = HIGH)`

**Press the SAVE button (D7):**
- Should see: `✓ SAVE BUTTON PRESSED (D7 = LOW)`
- When released: `✗ SAVE BUTTON RELEASED (D7 = HIGH)`

**Press the NEXT button (D10):**
- Should see: `✓ NEXT BUTTON PRESSED (D10 = LOW)`
- When released: `✗ NEXT BUTTON RELEASED (D10 = HIGH)`

## Step 3: Interpret Results

### ✅ SUCCESS - Buttons Are Working
If you see the press/release messages, buttons are working correctly.

**Next step:** Go back to the main firmware and test there.

### ❌ FAILURE - Buttons Not Detected
If you see NO messages when pressing buttons:

**Possible causes:**
1. **Wrong wiring** - Check connections
2. **Loose wires** - Check all connections
3. **Wrong pins** - Verify D6, D7, D10
4. **Damaged buttons** - Try different buttons
5. **Damaged XIAO pins** - Try different GPIO pins

### ⚠️ PARTIAL - Some Buttons Work
If some buttons work but others don't:

**Check the specific button that doesn't work:**
1. Verify it's connected to the correct pin
2. Check for loose connections
3. Test with multimeter

## Wiring Verification

### Correct Wiring:
```
TALK Button:
  Leg 1 → D6 (GPIO21) on XIAO
  Leg 2 → GND on XIAO

SAVE Button:
  Leg 1 → D7 (GPIO20) on XIAO
  Leg 2 → GND on XIAO

NEXT Button:
  Leg 1 → D10 (GPIO10) on XIAO
  Leg 2 → GND on XIAO
```

### Incorrect Wiring (Common Mistakes):
```
❌ WRONG - Button to 3V3:
  Leg 1 → D6
  Leg 2 → 3V3  (This makes button always LOW)

❌ WRONG - No ground:
  Leg 1 → D6
  Leg 2 → (nothing)  (Button won't work)

❌ WRONG - Wrong pins:
  TALK → D5 instead of D6
```

## Testing with Multimeter

If buttons still don't work, test with multimeter:

### Test 1: Continuity
1. Set multimeter to continuity mode
2. Touch one probe to button leg connected to XIAO pin
3. Touch other probe to button leg connected to GND
4. Press button - should beep (continuity)
5. Release button - should not beep

### Test 2: Voltage
1. Set multimeter to voltage mode (DC)
2. Black probe to GND
3. Red probe to XIAO pin (D6, D7, or D10)
4. Not pressed: should read ~3.3V
5. Pressed: should read ~0V

## Expected Serial Output

### Working Buttons:
```
Initial button states (HIGH = not pressed, LOW = pressed):
  TALK (D6): 1
  SAVE (D7): 1
  NEXT (D10): 1

[Press TALK]
✓ TALK BUTTON PRESSED (D6 = LOW)
[Release TALK]
✗ TALK BUTTON RELEASED (D6 = HIGH)

[Press SAVE]
✓ SAVE BUTTON PRESSED (D7 = LOW)
[Release SAVE]
✗ SAVE BUTTON RELEASED (D7 = HIGH)

--- Status Check ---
TALK (D6): 1 (not pressed)
SAVE (D7): 1 (not pressed)
NEXT (D10): 1 (not pressed)
```

### Not Working:
```
Initial button states (HIGH = not pressed, LOW = pressed):
  TALK (D6): 1
  SAVE (D7): 1
  NEXT (D10): 1

[Press buttons - NO MESSAGES APPEAR]

--- Status Check ---
TALK (D6): 1 (not pressed)  ← Should change to 0 when pressed
SAVE (D7): 1 (not pressed)  ← Should change to 0 when pressed
NEXT (D10): 1 (not pressed) ← Should change to 0 when pressed
```

## Quick Fixes to Try

### Fix 1: Check All Connections
- Unplug and replug all wires
- Ensure wires are firmly inserted
- Check for damaged wires

### Fix 2: Try Different Buttons
- Some buttons might be faulty
- Try swapping buttons between positions

### Fix 3: Try Different Pins
- If D6 doesn't work, try D5
- Update the diagnostic code with different pins

### Fix 4: Check XIAO Power
- Ensure XIAO is properly powered
- Check USB connection
- Try different USB port

## Next Steps

### If Buttons Work in Diagnostic:
1. Go back to main firmware
2. Upload main firmware
3. Test buttons in main firmware
4. If still not working, check main firmware code

### If Buttons Don't Work in Diagnostic:
1. Check wiring carefully
2. Test with multimeter
3. Try different buttons
4. Try different GPIO pins
5. Check for hardware damage

## Diagnostic Code Location

The button diagnostic sketch is at:
```
/home/karan/ardino/button_diagnostic/button_diagnostic.ino
```

To re-upload:
```bash
export PATH="/home/karan/ardino/bin:$PATH"
arduino-cli upload -p /dev/ttyACM0 --fqbn esp32:esp32:XIAO_ESP32C3 \
  /home/karan/ardino/button_diagnostic/button_diagnostic.ino
```

To monitor:
```bash
timeout 60 cat /dev/ttyACM0
```

---

**Press each button on the XIAO and watch the serial output for detection messages!**
