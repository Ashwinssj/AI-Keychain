# Implement AI Chat Mode

## Current State

I've added `AI_CHAT_MODE` to the AppState enum. Now I need to:

1. Update the idle mode D7 handler to set state to AI_CHAT_MODE
2. Add button handling logic for AI_CHAT_MODE:
   - D7 held: Record voice (push-to-talk)
   - D7 released: Send to AI
   - D6 short press: Continue/next
   - D10 short press: Exit AI chat mode

## Implementation Steps

1. Find where D7 is handled in idle mode (line ~615)
2. Update it to set `state = AppState::AI_CHAT_MODE`
3. Add a new section in loop() to handle AI_CHAT_MODE
4. Implement push-to-talk logic for D7
5. Add D6 and D10 handlers for AI chat mode

Let me implement this now.
