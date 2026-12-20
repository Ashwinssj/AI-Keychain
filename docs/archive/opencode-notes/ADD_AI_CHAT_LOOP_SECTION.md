# Add AI Chat Mode Loop Section

## Current Status

I've:
1. Added `AI_CHAT_MODE` to AppState enum ✅
2. Updated idle mode D7 handler to set `state = AppState::AI_CHAT_MODE` ✅

## Next Step

I need to add a new section in loop() to handle AI_CHAT_MODE. This section should be added after the idle mode section and before the normal note taker mode section.

The AI_CHAT_MODE section should handle:
1. D7 held: Record voice (push-to-talk)
2. D7 released: Send to AI
3. D6 short press: Continue/next
4. D10 short press: Exit AI chat mode

Let me find the exact location and add this code.
