# Pause/Resume Recording Feature

## New Feature Added

Added pause/resume functionality for recording:

### Button Behavior:
- **Short press D6 (TALK)**: Toggle between recording and paused
- **Long press D6 (TALK)**: Stop recording and send to AI

### Recording States:
1. **Not Recording** (recordingState = 0): Default state, no recording
2. **Recording** (recordingState = 1): Actively recording audio
3. **Paused** (recordingState = 2): Recording paused, can resume

### OLED Display:
- **Recording**: Shows "Recording..."
- **Paused**: Shows "Paused - Press to resume"
- **Long press**: Shows "Sending..."

## How It Works

### Starting Recording:
1. Press D6 (TALK) once
2. OLED shows "Recording..."
3. Audio starts streaming to phone

### Pausing Recording:
1. Press D6 (TALK) again (short press)
2. OLED shows "Paused - Press to resume"
3. Audio streaming stops
4. Recording is paused

### Resuming Recording:
1. Press D6 (TALK) again (short press)
2. OLED shows "Recording..."
3. Audio streaming resumes
4. Recording continues

### Stopping and Sending:
1. Long press D6 (TALK) for 800ms+
2. OLED shows "Sending..."
3. Recording stops
4. Audio is sent to phone for processing
5. AI response is displayed

## Implementation Details

### State Variables:
```cpp
int recordingState = 0;        // 0 = not recording, 1 = recording, 2 = paused
bool isRecordingPaused = false; // True if recording is paused
```

### Button Handling:
- Short press toggles between recording (1) and paused (2)
- Long press (800ms+) stops recording and sends to AI
- Audio streaming only happens when recordingState == 1

### OLED Display:
- Recording: "Recording..."
- Paused: "Paused - Press to resume"
- Sending: "Sending..."

## Benefits

1. **Flexibility**: Users can pause during recording if they need to stop talking temporarily
2. **Control**: Users can control when to send the recording to the AI
3. **Better UX**: Clear visual feedback on OLED display
4. **No Data Loss**: Paused recording can be resumed without losing data

## Testing

### Test 1: Start Recording
- Press D6 once
- Should see "Recording..." on OLED
- Should hear/see audio streaming in serial

### Test 2: Pause Recording
- Press D6 again (short press)
- Should see "Paused - Press to resume" on OLED
- Audio streaming should stop

### Test 3: Resume Recording
- Press D6 again (short press)
- Should see "Recording..." on OLED
- Audio streaming should resume

### Test 4: Stop and Send
- Long press D6 (800ms+)
- Should see "Sending..." on OLED
- Recording should stop and be sent to AI

### Test 5: AI Response
- Wait for AI response
- Should see reply text on OLED
- Text should remain visible for at least 3 seconds

## Integration with Other Features

This feature integrates with:
- **Note Saving**: After AI response, press D7 to save Q&A pair
- **Text Display**: All text displays use text display mode to prevent animation interference
- **Animation**: Animation only resumes after text display time (3 seconds)

---

**Feature implemented and ready to test!**
