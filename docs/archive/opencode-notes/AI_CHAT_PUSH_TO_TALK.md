# AI Chat Push-to-Talk Mode

## New Behavior

When AI chat mode is active:

### D7 (Save) Button - Push-to-Talk:
- **Hold D7**: Record voice message (like walkie-talkie)
- **Release D7**: Send message to AI and get response
- OLED shows "Recording..." while held
- OLED shows "Sending..." when released

### D6 (Talk) Button - Next/Continue:
- **Short press D6**: Continue conversation / get more info
- Used after getting AI reply to ask follow-up questions

### D10 (Next) Button - Exit:
- **Short press D10**: Exit AI chat mode
- Returns to normal mode or idle mode

## Flow

1. **Enter AI Chat Mode**:
   - In idle mode (eye animation), press D7
   - OLED shows "AI Chat - Hold D7 to talk"
   - State changes to AI_CHAT_MODE

2. **Communicate**:
   - Hold D7 to record your message
   - Release D7 to send to AI
   - Wait for AI response
   - Response appears on OLED

3. **Continue Conversation**:
   - Press D6 to ask follow-up questions
   - Or hold D7 again for new voice message

4. **Exit**:
   - Press D10 to exit AI chat mode
   - Returns to normal mode

## Implementation

I need to:
1. Add AI_CHAT_MODE to AppState enum ✅
2. Update button handling for AI chat mode
3. Modify D7 to be push-to-talk in AI chat mode
4. Add D6 for next/continue in AI chat mode
5. Add D10 for exit in AI chat mode

Let me implement this now.
