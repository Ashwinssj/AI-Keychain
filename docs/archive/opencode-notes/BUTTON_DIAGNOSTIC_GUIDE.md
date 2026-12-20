# Button Diagnostic Guide

## Problem
Buttons are not working when clicked on the XIAO.

## Diagnostic Steps

### Step 1: Upload Button Diagnostic Sketch

The button diagnostic sketch has been uploaded. It will:
- Test all 3 buttons (TALK, SAVE, NEXT)
- Report when buttons are pressed/released
- Show button states every 5 seconds
- Help identify wiring or hardware issues

### Step 2: Monitor Serial Output

```bash
# Watch serial output
timeout 60 cat /dev/ttyACM0
```

**What to look for:**
- Initial button states (should be HIGH = not pressed)
- "✓ TALK BUTTON PRESSED" when you press TALK
- "✓ SAVE BUTTON PRESSED" when you press SAVE
- "✓ NEXT BUTTON PRESSED" when you press NEXT

### Step 3: Test Each Button

**Press each button on the XIAO:**

1. **TALK Button (D6 / GPIO21)**
   - Should see: "✓ TALK BUTTON PRESSED (D6 = LOW)"
   - Should see: "✗ TALK BUTTON RELEASED (D6 = HIGH)" when released

2. **SAVE Button (D7 / GPIO20)**
   - Should see: "✓ SAVE BUTTON PRESSED (D7 = LOW)"
   - Should see: "✗ SAVE BUTTON RELEASED (D7 = HIGH)" when released

3. **NEXT Button (D10 / GPIO10)**
   - Should see: "✓ NEXT BUTTON PRESSED (D10 = LOW)"
   - Should see: "✗ NEXT BUTTON RELEASED (D10 = HIGH)" when released

### Step 4: Check Status Output

Every 5 seconds, the diagnostic prints:
```
--- Status Check ---
TALK (D6): 1 (not pressed)
SAVE (D7): 1 (not pressed)
NEXT (D10): 1 (not pressed)
```

**If buttons show 0 (LOW) when not pressed:**
- Buttons are wired incorrectly (should be pulled HIGH by internal pull-up)
- Check wiring: One leg to pin, other leg to GND

**If buttons show 1 (HIGH) when pressed:**
- Buttons are not being detected
- Check wiring and connections

## Common Issues

### Issue 1: Buttons Show HIGH When Pressed
**Cause:** Buttons wired incorrectly
**Fix:** 
- One leg should go to the GPIO pin (D6, D7, D10)
- Other leg should go to GND
- NOT to 3V3 (that would make them always LOW)

### Issue 2: No Detection at All
**Cause:** Wrong pins or loose connections
**Fix:**
- Verify pins: TALK=D6, SAVE=D7, NEXT=D10
- Check all wires are secure
- Test with multimeter for continuity

### Issue 3: Intermittent Detection
**Cause:** Poor connections or bounce
**Fix:**
- Check for loose wires
- Diagnostic includes debounce (50ms)
- Try pressing buttons more firmly

## Wiring Diagram

```
XIAO ESP32C3
┌─────────────────┐
│                 │
│  D6 (GPIO21) ───┼─── TALK Button ─── GND
│  D7 (GPIO20) ───┼─── SAVE Button ─── GND
│  D10 (GPIO10) ──┼─── NEXT Button ─── GND
│                 │
│  GND ───────────┼─── (common ground)
│  3V3 ───────────┼─── (not used for buttons)
│                 │
└─────────────────┘
```

**Important:** Buttons use internal pull-up resistors (INPUT_PULLUP), so:
- Not pressed = HIGH (3.3V)
- Pressed = LOW (0V, connected to GND)

## Expected Behavior

### Normal Operation
```
Initial button states (HIGH = not pressed, LOW = pressed):
  TALK (D6): 1
  SAVE (D7): 1
  NEXT (D10): 1

[Press TALK button]
✓ TALK BUTTON PRESSED (D6 = LOW)
[Release TALK button]
✗ TALK BUTTON RELEASED (D6 = HIGH)
```

### Abnormal Behavior

**If you see:**
```
TALK (D6): 0 (PRESSED!)
```
**When button is NOT pressed:**
- Button is wired to 3V3 instead of GND
- Or button is stuck/shorted

**If you see nothing when pressing:**
- Button not connected to correct pin
- Loose wire
- Wrong GPIO pin

## Next Steps After Diagnostic

### If Buttons Work in Diagnostic
Then the issue is in the main firmware. Check:
1. Is the button reading code being executed?
2. Is there a code path issue?
3. Are the button pins defined correctly?

### If Buttons Don't Work in Diagnostic
Then it's a hardware issue:
1. Check wiring
2. Test with multimeter
3. Try different buttons
4. Check for damaged pins

## Quick Test Commands

```bash
# Upload diagnostic
export PATH="/home/karan/ardino/bin:$PATH"
arduino-cli upload -p /dev/ttyACM0 --fqbn esp32:esp32:XIAO_ESP32C3 \
  /home/karan/ardino/button_diagnostic.ino

# Monitor output
timeout 60 cat /dev/ttyACM0

# Press buttons and watch for detection messages
```

## Success Criteria

✅ **Buttons are working if:**
1. You see "✓ TALK BUTTON PRESSED" when pressing TALK
2. You see "✓ SAVE BUTTON PRESSED" when pressing SAVE
3. You see "✓ NEXT BUTTON PRESSED" when pressing NEXT
4. Status shows HIGH (1) when not pressed
5. Status shows LOW (0) when pressed

❌ **Buttons are NOT working if:**
1. No detection messages appear
2. Status shows wrong values
3. Detection is intermittent
4. Buttons show pressed when not pressed

---

**Run the diagnostic and press each button to verify they're working!**
