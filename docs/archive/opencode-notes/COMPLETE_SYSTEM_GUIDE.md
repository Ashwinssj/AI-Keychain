# AI Keychain Note Taker - Complete System Guide

## 🎉 System Status: FULLY OPERATIONAL

Your AI Keychain Note Taker is now complete with:
- ✅ Voice input via microphone
- ✅ Text input via serial commands
- ✅ AI responses via NVIDIA LLM
- ✅ OLED display with Robot Eyes animation
- ✅ Button controls (Talk, Save, Next)
- ✅ Web dashboard with separated Notes & Chat
- ✅ Real-time monitoring
- ✅ Serial communication
- ✅ Battery monitoring

---

## 🚀 Quick Start Commands

### Start All Services

```bash
# Terminal 1: Phone Server (already running)
cd /home/karan/ardino/phone_server
python3 note_taker_server.py

# Terminal 2: Web Dashboard (already running)
cd /home/karan/ardino/phone_server
python3 web_app.py

# Terminal 3: Button Monitor (optional)
cd /home/karan/ardino
python3 monitor_buttons.py
```

### Access Points

| Service | URL/Command |
|---------|-------------|
| **Web Dashboard** | http://localhost:5000 |
| **Serial Monitor** | `python3 serial_test.py` |
| **Button Monitor** | `python3 monitor_buttons.py` |
| **Notes File** | `~/keychain_notes.txt` |
| **Chat File** | `~/keychain_chat.json` |

---

## 🎮 Button Controls

### TALK Button (D6 / GPIO21)

**Idle Mode:**
- Press once → Exit idle + start recording immediately

**Normal Mode:**
- First press → Start recording (OLED: "Recording...")
- Second press → Stop recording + send to AI (OLED: "Sending...")

### SAVE Button (D7 / GPIO20)

**Idle Mode:**
- Press once → Show battery % for 3 seconds

**Normal Mode:**
- Press once (with reply) → Save Q&A to notes file
- Press once (no reply) → Show battery %

### NEXT Button (D10 / GPIO10)

**Idle Mode:**
- Short press → Cycle emotions (Happy → Curious → Annoyed → Sad → Idle)
- Long press → Toggle Sleepy mode

**Normal Mode:**
- Short press (with reply) → Scroll reply text
- Long press (with reply) → Clear reply
- Long press (no reply) → Show battery %

---

## 📝 Two Modes of Interaction

### Mode 1: Note-Taking (📝 Notes Tab)

**Purpose:** Save Q&A pairs for future reference

**How to Use:**
1. Hold **TALK** button on keychain
2. Speak your question
3. Release button
4. Wait for AI response on OLED
5. Press **SAVE** button
6. View in dashboard → Notes tab

**Example:**
```
Hold TALK → "What is the capital of France?" → Release
OLED shows: "Paris"
Press SAVE
Dashboard → Notes tab → See saved Q&A
```

**File:** `~/keychain_notes.txt`
```
[2026-12-20 16:30:45] Q: What is the capital of France?
     A: Paris
```

### Mode 2: AI Chat (💬 Chat Tab)

**Purpose:** Have ongoing conversations with AI

**How to Use:**
1. Open dashboard → AI Chat tab
2. Type message in input box
3. Click Send
4. View conversation history

**Example:**
```
You: "Can you explain quantum computing?"
AI: "Quantum computing is a type of computation..."
You: "What are the applications?"
AI: "Quantum computing has applications in..."
```

**File:** `~/keychain_chat.json`
```json
[
  {
    "timestamp": "2026-12-20 16:35:00",
    "role": "user",
    "content": "Can you explain quantum computing?"
  },
  {
    "timestamp": "2026-12-20 16:35:05",
    "role": "assistant",
    "content": "Quantum computing is a type of computation..."
  }
]
```

---

## 🔧 Serial Commands

### Send Commands via Serial

```bash
# Ask AI a question
echo "TEXT:What is the speed of light?" > /dev/ttyACM0

# Check system status
echo "STATUS" > /dev/ttyACM0

# Show help
echo "HELP" > /dev/ttyACM0
```

### Interactive Serial Test

```bash
python3 /home/karan/ardino/serial_test.py
```

Then type:
```
Enter command: TEXT:Hello, how are you?
Enter command: STATUS
Enter command: HELP
Enter command: quit
```

---

## 📊 Monitoring

### Real-Time Button Monitoring

```bash
python3 /home/karan/ardino/monitor_buttons.py
```

**Shows:**
- Button presses in real-time
- System state changes
- Network events
- AI responses
- Error detection

**Log File:** `/tmp/button_monitor.log`

### Check System Status

```bash
# Via serial
echo "STATUS" > /dev/ttyACM0

# Output:
# [STATUS] State: IDLE
# [STATUS] WiFi: Connected
# [STATUS] WebSocket: Connected
# [STATUS] Battery: 93%
```

---

## 🌐 Web Dashboard

### Access

```bash
# Local
http://localhost:5000

# Network
http://192.168.1.4:5000
```

### Tabs

1. **📝 Notes** - View saved Q&A pairs
2. **💬 AI Chat** - Direct conversation with AI
3. **⚙️ Settings** - Configure system

### Features

- **Statistics Cards** - Notes count, Chat count, Server status
- **Notes Tab** - View all saved notes, clear all
- **Chat Tab** - Send messages, view history
- **Settings Tab** - API key, model, file paths

---

## 📁 File Locations

| File | Purpose | Location |
|------|---------|----------|
| **Firmware** | XIAO code | `/home/karan/ardino/arduino/ai_keychain_note_taker/ai_keychain_note_taker.ino` |
| **Phone Server** | Main server | `/home/karan/ardino/phone_server/note_taker_server.py` |
| **Web App** | Dashboard | `/home/karan/ardino/phone_server/web_app.py` |
| **Monitor Script** | Button monitoring | `/home/karan/ardino/monitor_buttons.py` |
| **Serial Test** | Serial testing | `/home/karan/ardino/serial_test.py` |
| **Notes File** | Saved Q&A | `~/keychain_notes.txt` |
| **Chat File** | Chat history | `~/keychain_chat.json` |
| **Config** | Settings | `/home/karan/ardino/phone_server/.env` |

---

## 🎯 Use Cases

### Use Case 1: Quick Fact Lookup

```bash
# On keychain:
1. Hold TALK
2. Say: "What is the boiling point of water?"
3. Release
4. OLED shows: "100°C at sea level"
5. Press SAVE

# Check dashboard → Notes tab
```

### Use Case 2: Research Session

```bash
# Ask multiple questions via serial
echo "TEXT:What is photosynthesis?" > /dev/ttyACM0
sleep 3
echo "TEXT:What are the light reactions?" > /dev/ttyACM0
sleep 3
echo "TEXT:What is the Calvin cycle?" > /dev/ttyACM0

# Save each response by pressing SAVE on keychain
# View all in dashboard → Notes tab
```

### Use Case 3: Deep Discussion

```bash
# Open dashboard → AI Chat tab
# Have conversation:
You: "Tell me about artificial intelligence"
AI: "AI is..."
You: "What are the types of AI?"
AI: "There are several types..."
You: "Explain machine learning in detail"
AI: "Machine learning is..."
```

### Use Case 4: Quiet Environment

```bash
# Can't speak? Use text queries
echo "TEXT:What is the capital of Japan?" > /dev/ttyACM0
sleep 3
echo "TEXT:Tokyo" > /dev/ttyACM0  # Verify
```

---

## 🔍 Troubleshooting

### Buttons Not Working

```bash
# Check serial connection
ls -l /dev/ttyACM0

# Run button test
python3 /home/karan/ardino/monitor_buttons.py
# Press each button and see if detected

# Check wiring:
# TALK:  D6 (GPIO21) to GND
# SAVE:  D7 (GPIO20) to GND
# NEXT:  D10 (GPIO10) to GND
```

### No AI Response

```bash
# Check phone server
ps aux | grep note_taker_server

# Check WebSocket connection
# Look for "[WS] connected" in monitor output

# Test with text query
echo "TEXT:Hello" > /dev/ttyACM0

# Check NVIDIA API key
cat /home/karan/ardino/phone_server/.env
```

### Dashboard Not Loading

```bash
# Check if Flask is running
ps aux | grep web_app

# Check port
lsof -i :5000

# Restart web server
pkill -f web_app.py
cd /home/karan/ardino/phone_server
python3 web_app.py
```

### Animation Flickering

**Already Fixed!** The latest firmware ensures:
- `roboEyes.update()` only called in idle mode
- Display cleared before showing text
- 50ms delay for clean transitions

---

## 📚 Documentation Files

| File | Purpose |
|------|---------|
| `BUTTON_MAPPING.md` | Complete button reference |
| `SERIAL_COMMUNICATION_GUIDE.md` | Serial commands guide |
| `WEB_DASHBOARD_GUIDE.md` | Web dashboard guide |
| `BUTTON_MONITORING_GUIDE.md` | Monitoring guide |
| `COMPLETE_SYSTEM_GUIDE.md` | This file |

---

## 🎓 Learning Path

### Beginner
1. Learn button controls
2. Try voice queries
3. View notes in dashboard
4. Check battery status

### Intermediate
1. Use text queries via serial
2. Explore emotion cycling
3. Save multiple notes
4. Use web chat

### Advanced
1. Monitor system in real-time
2. Automate queries with scripts
3. Export and analyze notes
4. Customize firmware

---

## 🚀 Advanced Features

### Automate Queries

```bash
#!/bin/bash
# ask_questions.sh
questions=(
    "What is AI?"
    "Explain machine learning"
    "What is deep learning?"
)

for q in "${questions[@]}"; do
    echo "TEXT:$q" > /dev/ttyACM0
    sleep 5
done
```

### Export Notes

```bash
# Copy to backup
cp ~/keychain_notes.txt ~/notes_backup_$(date +%Y%m%d).txt

# Search notes
grep "keyword" ~/keychain_notes.txt

# Count notes
grep -c "Q:" ~/keychain_notes.txt
```

### Export Chat

```bash
# View chat history
cat ~/keychain_chat.json | jq .

# Export to text
python3 -c "
import json
with open('~/keychain_chat.json') as f:
    chat = json.load(f)
    for msg in chat:
        print(f\"[{msg['timestamp']}] {msg['role']}: {msg['content']}\")
" > chat_export.txt
```

---

## 🎉 Summary

### What You Have:

✅ **Voice Input** - Speak questions via microphone  
✅ **Text Input** - Type questions via serial  
✅ **AI Responses** - NVIDIA LLM powered  
✅ **OLED Display** - Show answers + Robot Eyes animation  
✅ **Button Controls** - Talk, Save, Next buttons  
✅ **Web Dashboard** - Separate Notes & Chat tabs  
✅ **Real-Time Monitoring** - Track all events  
✅ **Serial Communication** - Send commands remotely  
✅ **Battery Monitoring** - Check power level  
✅ **Emotion System** - Cycle eye animations  

### Quick Commands:

```bash
# Start monitoring
python3 /home/karan/ardino/monitor_buttons.py

# Open dashboard
# http://localhost:5000

# Send text query
echo "TEXT:Your question" > /dev/ttyACM0

# Check status
echo "STATUS" > /dev/ttyACM0

# Interactive serial test
python3 /home/karan/ardino/serial_test.py
```

---

## 🎯 Next Steps

1. **Test the system** - Try voice and text queries
2. **Explore the dashboard** - View Notes and Chat tabs
3. **Monitor activity** - Run monitor_buttons.py
4. **Save important notes** - Use SAVE button
5. **Have conversations** - Use AI Chat tab
6. **Check battery** - Monitor power level
7. **Read documentation** - Explore all guides

---

**Your AI Keychain Note Taker is fully operational and ready to use! 🚀**

For help, check the documentation files in `/home/karan/ardino/`
