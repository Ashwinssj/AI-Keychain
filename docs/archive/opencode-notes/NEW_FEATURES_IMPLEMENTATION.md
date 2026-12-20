# New Features Implementation

## Requested Features

1. **D7 button should save notes** - Verify D7 saves Q&A pairs
2. **When eye animation is shown, clicking D7 should start AI chat** - In idle mode, D7 starts chat session
3. **When eye animation is shown, clicking D10 should show battery %** - In idle mode, D10 shows battery
4. **When eye animation is shown, holding D10 should change eye animation** - In idle mode, D10 long press changes mood

## Current State

- D6 (TALK): Record/pause/resume ✅
- D7 (SAVE): Should save notes (need to verify)
- D10 (NEXT): Should scroll/clear (need to verify)

## New Implementation Needed

### In Idle Mode (Eye Animation):

1. **D7 Short Press**: Start AI chat session
   - Exit idle mode
   - Enter chat mode
   - Allow text-based communication with AI

2. **D10 Short Press**: Show battery percentage
   - Display battery info on OLED
   - Return to eye animation after 3 seconds

3. **D10 Long Press**: Change eye animation/mood
   - Cycle through emotions: Happy, Curious, Annoyed, Sad, Idle
   - Update eye animation based on new mood

### In Normal Mode:

1. **D7**: Save current Q&A pair to notes file
2. **D10**: Scroll reply / Clear reply

## Implementation Plan

1. Check current idle mode button handling
2. Add D7 handler for AI chat in idle mode
3. Add D10 handler for battery in idle mode
4. Add D10 long press handler for mood change in idle mode
5. Verify D7 save functionality in normal mode
6. Test all features

Let me implement these features now.
