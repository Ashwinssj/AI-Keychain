# Root Cause Analysis

## Issue 1: "Connected" Message Persisting

Looking at the WebSocket event handler:
- Line 402: Shows "Connected" when WebSocket connects
- Line 404-415: When REPLY is received, it should:
  1. Copy reply text to replyText
  2. Set replyReady = true
  3. Set state = SHOWING_REPLY
  4. Call oledShowReply()

**Potential Problem:**
After `oledShowReply()` is called, the state is set to SHOWING_REPLY, but the main loop might not be handling this state correctly, or the display isn't being refreshed.

## Issue 2: AI Chat D7 Button Not Working

I need to check the AI_CHAT_MODE section to see how D7 is handled. The push-to-talk logic should:
1. Detect when D7 is pressed (savePressed && !saveWasPressed)
2. Start recording
3. Detect when D7 is released (!savePressed && saveWasPressed)
4. Send to AI

Let me check the AI_CHAT_MODE section.
