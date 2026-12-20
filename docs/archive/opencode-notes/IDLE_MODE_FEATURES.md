# Idle Mode Features Implementation

## Current Idle Mode Behavior

From line 598, the idle mode currently handles:
- Talk button (D6): Exit idle and start recording
- Save button (D7): Show battery (need to verify)
- Next button (D10): Cycle emotions (need to verify)

## New Requirements

In idle mode (eye animation shown):

1. **D7 Short Press**: Start AI chat session
   - Exit idle mode
   - Enter chat mode for text-based communication

2. **D10 Short Press**: Show battery percentage
   - Display battery info on OLED
   - Return to eye animation after 3 seconds

3. **D10 Long Press**: Change eye animation/mood
   - Cycle through emotions: Happy, Curious, Annoyed, Sad
   - Update eye animation based on new mood

## Implementation

I need to update the idle mode section to:
1. Add D7 handler for AI chat
2. Ensure D10 shows battery on short press
3. Add D10 long press handler for mood change

Let me implement these features.
