# Idle Timeout Updated to 15 Minutes

## Change Made

Updated the idle timeout from **10 seconds** to **15 minutes** (900,000 milliseconds).

### Before:
```cpp
const unsigned long IDLE_TIMEOUT_MS = 10000; // 10 seconds
```

### After:
```cpp
const unsigned long IDLE_TIMEOUT_MS = 900000; // 15 minutes
```

## What This Means

- **Before**: Eye animation (idle mode) would appear after 10 seconds of inactivity
- **After**: Eye animation (idle mode) will appear after 15 minutes of inactivity

## Behavior

### After Sending a Recording:
1. Recording is sent to AI
2. AI response is displayed
3. **Normal mode continues** (no animation)
4. User can:
   - Press D6 to record again
   - Press D7 to save notes
   - Press D10 to scroll/clear
5. **Only after 15 minutes of NO activity** will the eye animation appear

### Why 15 Minutes?
- Gives user plenty of time to:
  - Read AI responses
  - Save notes
  - Ask follow-up questions
  - Take a break
  - Come back to the device
- Prevents animation from interrupting workflow
- More natural user experience

## Idle Mode Still Available

Even with 15-minute timeout, users can still:
- **Manually trigger idle mode** by waiting 15 minutes
- **Access all idle mode features** when animation appears:
  - D6: Start recording
  - D7: Enter AI chat mode
  - D10 short: Show battery %
  - D10 long: Change eye mood

## Testing

### Test 1: Normal Mode Persists
1. Record and send a message
2. Get AI response
3. Wait 30 seconds
4. Should still be in normal mode (no animation)
5. Should be able to press D6, D7, D10

### Test 2: Idle Mode After 15 Minutes
1. Record and send a message
2. Get AI response
3. Wait 15 minutes with no button presses
4. Eye animation should appear
5. Can use idle mode features

### Test 3: Activity Resets Timer
1. In normal mode, press any button
2. Timer resets to 0
3. Need to wait full 15 minutes again for idle mode

## Files Modified

- `/home/karan/ardino/arduino/ai_keychain_note_taker/ai_keychain_note_taker.ino`
  - Line 119: Changed `IDLE_TIMEOUT_MS` from 10000 to 900000

## Compilation

✅ **Firmware compiled successfully**
- Size: ~1,216,661 bytes (92%)
- RAM: ~41,540 bytes (12%)

## Upload

⏳ **Ready to upload**
- Connect XIAO via USB
- Run upload command
- Test 15-minute idle timeout

---

**The eye animation will now wait 15 minutes before appearing, giving you plenty of time to use the device!**
