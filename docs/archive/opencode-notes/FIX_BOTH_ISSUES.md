# Fix Both Issues

## Issue 1: "Connected" Message Persisting

### Root Cause:
After the reply is received and displayed, the state is set to `SHOWING_REPLY`, but there's no specific handling for this state in the main loop. The code falls through to the normal note taker mode section, which might be:
1. Not handling the SHOWING_REPLY state correctly
2. Overwriting the display
3. Not keeping the reply visible long enough

### Fix:
Add explicit handling for SHOWING_REPLY state to ensure:
1. The reply remains visible
2. Text display mode is active
3. The display is not overwritten by other code

## Issue 2: AI Chat D7 Button Not Working

### Root Cause:
The AI_CHAT_MODE section looks correct, but the issue might be:
1. The state is not being set correctly when entering AI chat mode
2. The button debounce is interfering
3. The saveWasPressed variable is not being reset properly

### Fix:
1. Add serial debugging to confirm state transitions
2. Ensure saveWasPressed is reset when entering AI chat mode
3. Verify the button detection logic

Let me implement these fixes.
