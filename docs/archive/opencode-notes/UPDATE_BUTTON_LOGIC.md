# Update Button Logic for Pause/Resume

## Current Button Handling

Found three places where talk button is handled:
1. Line 600: In idle mode - exits idle and starts recording
2. Line 672: In normal mode - starts recording when state == IDLE
3. Line 689: In normal mode - stops recording and sends to AI

## New Button Logic Needed

### Short Press D6 (TALK):
- If not recording (recordingState == 0): Start recording (recordingState = 1)
- If recording (recordingState == 1): Pause recording (recordingState = 2)
- If paused (recordingState == 2): Resume recording (recordingState = 1)

### Long Press D6 (TALK):
- If recording or paused: Stop recording and send to AI
- Reset recordingState to 0

## Implementation Plan

1. Update line 600 (idle mode) to set recordingState = 1 when starting
2. Update line 672 (normal mode start) to set recordingState = 1
3. Update line 689 (normal mode stop) to check for long press and handle pause/resume
4. Add logic to distinguish between short press and long press
5. Update OLED display messages based on recordingState

Let me implement this now.
