# AI Chat Mode Handling

## Current Status

Updated the idle mode D7 handler to set `state = AppState::AI_CHAT_MODE` instead of `AppState::IDLE`.

Now I need to add a new section in loop() to handle AI_CHAT_MODE with:
1. D7 held: Record voice (push-to-talk)
2. D7 released: Send to AI
3. D6 short press: Continue/next
4. D10 short press: Exit AI chat mode

I need to find where to add this new section in the loop() function. It should be after the idle mode section and before or after the normal mode section.

Let me find the right place to add this code.
