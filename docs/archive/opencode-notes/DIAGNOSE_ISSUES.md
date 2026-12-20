# Diagnose Two Issues

## Issue 1: "Connected" Message Persisting

The user reports that after sending a recording and getting the AI reply, the OLED still shows "Connected" instead of the actual reply.

### Possible Causes:
1. WebSocket event handler not properly updating display
2. `oledShowReply()` not being called when reply is received
3. Text display mode not working correctly
4. Display not being refreshed properly

## Issue 2: AI Chat D7 Button Not Working

The user reports that the D7 button in AI chat mode (push-to-talk) is not working.

### Possible Causes:
1. `saveWasPressed` variable not tracking correctly
2. Button state detection issue
3. State not transitioning correctly to AI_CHAT_MODE
4. Push-to-talk logic error
5. Audio streaming not happening when D7 is held

## Diagnosis Steps

1. Check WebSocket event handler for reply display
2. Check AI chat mode button handling logic
3. Check state transitions
4. Check text display mode
5. Check button debounce logic

Let me investigate the code.
