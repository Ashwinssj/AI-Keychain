# AI Keychain Note Taker - Button Monitoring Guide

## 🎯 Overview

This guide explains exactly what happens when you press each button, how to monitor the system in real-time, and how to maximize the output from your AI Keychain Note Taker.

---

## 🚀 Quick Start - Monitor Everything

### Start the Monitoring Script

```bash
cd /home/karan/ardino
python3 monitor_buttons.py
```

**The script will:**
- ✅ Connect to the XIAO via serial
- ✅ Monitor all button presses in real-time
- ✅ Log every system event
- ✅ Provide detailed analysis of what's happening
- ✅ Save all logs to `/tmp/button_monitor.log`
- ✅ Show summary when you stop (Ctrl+C)

---

## 🔘 Button Actions - What Happens When You Press

### **TALK Button (D6 / GPIO21)**

#### In Idle Mode (Eyes Showing):
```
Press → Exits idle mode immediately
      → Starts recording audio
      → OLED shows "Recording..."
      → Microphone begins streaming to phone server
```

**Serial Output:**
```
[Idle] Talk -> recording
[Talk] -> recording
```

#### In Normal Mode:
```
First Press  → Starts recording
             → OLED shows "Recording..."
             → Audio streams to phone server

Second Press → Stops recording
             → Sends "END" to phone server
             → OLED shows "Sending..."
             → Waits for AI response
```

**Serial Output:**
```
[Talk] -> recording
[Talk] -> waiting for reply
```

**What Happens Behind the Scenes:**
1. XIAO records audio from INMP441 mic at 16kHz
2. Audio chunks sent via WebSocket to phone server
3. Phone server runs Vosk speech-to-text
4. Transcribed text sent to NVIDIA LLM
5. AI response sent back via WebSocket
6. XIAO displays response on OLED

---

### **SAVE Button (D7 / GPIO20)**

#### In Idle Mode:
```
Press → Exits idle mode
      → Shows battery percentage for 3 seconds
      → Returns to normal mode
```

**Serial Output:**
```
[Idle] Save -> battery %
```

#### In Normal Mode (When Reply Showing):
```
Press → Saves current Q&A to notes file
      → OLED shows "Saved!"
      → Appends to ~/keychain_notes.txt
```

**Serial Output:**
```
[Save] requested
[WS] text: SAVED
```

#### In Normal Mode (No Reply):
```
Press → Shows battery percentage
      → Displays for 3 seconds
```

**What Gets Saved:**
```
[2026-12-20 16:30:45] Q: What is the capital of France?
     A: Paris

[2026-12-20 16:31:20] Q: Explain photosynthesis
     A: Photosynthesis is the process by which plants...
```

---

### **NEXT Button (D10 / GPIO10)**

#### In Idle Mode:
```
Short Press → Cycles to next emotion
            → Happy 😊 → Curious 🤔 → Annoyed 😠 → Sad 😢 → Idle 😐
            → Each emotion lasts 2.5 seconds

Long Press  → Toggles Sleepy mode on/off
```

**Serial Output:**
```
[Idle] Next -> emotion 1  (Happy)
[Idle] Next -> emotion 2  (Curious)
[Idle] Next -> emotion 3  (Annoyed)
[Idle] Next -> emotion 4  (Sad)
```

#### In Normal Mode (Reply Showing):
```
Short Press → Scrolls reply text down
            → Shows next 20 characters

Long Press → Clears the reply
           → OLED shows "Cleared"
```

**Serial Output:**
```
[Next] long press -> clear
```

#### In Normal Mode (No Reply):
```
Long Press → Shows battery percentage
           → Displays for 3 seconds
```

---

## 📊 System States

### **IDLE State** 👁️
- **When:** After 10 seconds of no button activity
- **Display:** Animated robot eyes (RoboEyes library)
- **Features:**
  - Eyes blink automatically
  - Eyes look around randomly
  - Can cycle emotions with NEXT button
  - Press TALK to start recording immediately

**Serial Output:**
```
[Idle] entered -> Robot Eyes animation
```

### **RECORDING State** 🎤
- **When:** After pressing TALK button
- **Display:** "Recording..."
- **Action:** Microphone capturing audio at 16kHz
- **Data:** Audio chunks sent to phone server via WebSocket

**Serial Output:**
```
[Talk] -> recording
```

### **WAITING_REPLY State** 📤
- **When:** After second TALK press (stops recording)
- **Display:** "Sending..."
- **Action:** Waiting for AI response from phone server

**Serial Output:**
```
[Talk] -> waiting for reply
[WS] text: REPLY:...
```

### **SHOWING_REPLY State** 📖
- **When:** AI response received
- **Display:** AI answer text (scrollable)
- **Actions:**
  - NEXT button scrolls text
  - SAVE button saves Q&A
  - Long press NEXT clears reply

---

## 🔍 Monitoring Output Analysis

### What the Monitor Script Shows:

```
[16:30:45.123] [   0.00s] [SERIAL      ] [Talk] -> recording
[16:30:45.124] [   0.00s] [BUTTON      ] 🔘 TALK BUTTON PRESSED (Count: 1)
[16:30:45.125] [   0.00s] [STATE       ] 📝 Started recording audio
```

**Breakdown:**
- `[16:30:45.123]` - Timestamp
- `[   0.00s]` - Elapsed time since monitoring started
- `[SERIAL      ]` - Category (SERIAL, BUTTON, STATE, NETWORK, AI, ERROR)
- Message content with emoji indicators

### Categories:

| Category | Meaning |
|----------|---------|
| `SERIAL` | Raw serial output from XIAO |
| `BUTTON` | Button press detected |
| `STATE` | System state change |
| `NETWORK` | WebSocket/network events |
| `AI` | AI response received |
| `COMMAND` | Serial command sent |
| `ERROR` | Error detected |

---

## 🎯 Maximizing Output - Best Practices

### 1. **Voice Queries (Primary Method)**

```bash
# Start monitoring first
python3 monitor_buttons.py

# Then on XIAO:
1. Click TALK → Speak your question
2. Click TALK again → Stop recording
3. Wait for AI response on OLED
4. Click SAVE → Save to notes file
```

**Benefits:**
- Natural interaction
- Hands-free operation
- Best for quick questions

### 2. **Text Queries (Alternative Method)**

```bash
# Via serial
echo "TEXT:What is the capital of France?" > /dev/ttyACM0

# Or use interactive script
python3 serial_test.py
```

**Benefits:**
- Works in quiet environments
- Precise questions
- No speech recognition errors

### 3. **Battery Monitoring**

```bash
# Method 1: Button
Long press NEXT button

# Method 2: Serial command
echo "STATUS" > /dev/ttyACM0

# Method 3: Monitor script (automatic)
python3 monitor_buttons.py
# Watch for [STATUS] entries
```

### 4. **Emotion Control (Idle Mode)**

```bash
# Cycle emotions with NEXT button
Short press NEXT → Happy → Curious → Annoyed → Sad → Idle

# Toggle sleepy mode
Long press NEXT → Sleepy mode on/off
```

### 5. **Notes Management**

```bash
# View saved notes
cat ~/keychain_notes.txt

# Notes are saved automatically when you press SAVE after getting a reply
# Format: [timestamp] Q: question \n A: answer
```

---

## 🐛 Troubleshooting

### Problem: Buttons Not Responding

**Check:**
```bash
# 1. Verify serial connection
ls -l /dev/ttyACM0

# 2. Check if XIAO is powered
# Look for OLED display showing anything

# 3. Run button test
python3 monitor_buttons.py
# Press each button and see if detected

# 4. Check wiring
# TALK:  D6 (GPIO21) to GND
# SAVE:  D7 (GPIO20) to GND
# NEXT:  D10 (GPIO10) to GND
```

### Problem: Animation Flickering

**Cause:** RoboEyes animation conflicting with text display

**Solution:** Already fixed in latest firmware! The fix ensures:
- `roboEyes.update()` only called in idle mode
- Display cleared before showing text
- 50ms delay for clean transitions

### Problem: No AI Response

**Check:**
```bash
# 1. Verify phone server is running
ps aux | grep note_taker_server

# 2. Check WebSocket connection
# Look for "[WS] connected" in monitor output

# 3. Test with text query
echo "TEXT:Hello" > /dev/ttyACM0

# 4. Check NVIDIA API key
cat /home/karan/ardino/phone_server/.env
```

### Problem: Battery Reading Incorrect

**Cause:** ADC calibration or voltage divider ratio

**Check:**
```bash
# Verify ADC pin
# BAT_ADC_PIN = 1 (GPIO1)
# BAT_DIVIDER = 2.0f (100k/100k voltage divider)

# Test reading
echo "STATUS" > /dev/ttyACM0
# Check battery percentage in output
```

---

## 📈 Performance Optimization

### Reduce Latency:

1. **Use text queries** instead of voice (faster, no STT)
2. **Keep phone server close** to XIAO (better WiFi signal)
3. **Use 2.4GHz WiFi** (better range than 5GHz)
4. **Reduce max_tokens** in server for faster responses

### Improve Accuracy:

1. **Speak clearly** into microphone
2. **Reduce background noise**
3. **Use text queries** for precise questions
4. **Check microphone wiring** (INMP441 on D1, D2, D3)

### Extend Battery Life:

1. **Reduce idle timeout** (currently 10 seconds)
2. **Lower OLED brightness** (if supported)
3. **Use deep sleep** when not in use
4. **Monitor battery** regularly with STATUS command

---

## 📚 Command Reference

### Serial Commands:

```bash
# Ask AI a question
echo "TEXT:<your question>" > /dev/ttyACM0

# Check system status
echo "STATUS" > /dev/ttyACM0

# Show help
echo "HELP" > /dev/ttyACM0
```

### Monitoring Commands:

```bash
# Start monitoring
python3 monitor_buttons.py

# View logs
tail -f /tmp/button_monitor.log

# Test serial communication
python3 serial_test.py
```

### File Locations:

```
Firmware:        /home/karan/ardino/arduino/ai_keychain_note_taker/ai_keychain_note_taker.ino
Phone Server:    /home/karan/ardino/phone_server/note_taker_server.py
Monitor Script:  /home/karan/ardino/monitor_buttons.py
Serial Test:     /home/karan/ardino/serial_test.py
Notes File:      ~/keychain_notes.txt
Log File:        /tmp/button_monitor.log
```

---

## 🎓 Understanding the System

### Data Flow:

```
┌─────────┐         ┌──────────────┐         ┌─────────────┐
│  XIAO   │ ──────> │ Phone Server │ ──────> │ NVIDIA LLM  │
│ ESP32C3 │ WebSocket│  (Python)    │  API    │   (AI)      │
└─────────┘         └──────────────┘         └─────────────┘
     │                      │                        │
     │                      │                        │
     v                      v                        v
  Buttons              Vosk STT              Response
  Microphone           Audio Processing      Generation
  OLED Display         Note Saving           Reasoning
```

### Component Roles:

| Component | Role |
|-----------|------|
| **XIAO ESP32C3** | Captures audio, displays text, reads buttons |
| **Phone Server** | Runs STT, calls AI, saves notes |
| **NVIDIA LLM** | Generates AI responses |
| **INMP441 Mic** | Captures voice at 16kHz |
| **OLED Display** | Shows text and animations |
| **Buttons** | User input (Talk, Save, Next) |

---

## 🎉 Summary

### What You Can Do:

1. **Voice Queries** - Click TALK, speak, click TALK again
2. **Text Queries** - Send `TEXT:<question>` via serial
3. **Save Notes** - Press SAVE after getting reply
4. **Check Battery** - Long press NEXT or send STATUS
5. **Control Emotions** - Press NEXT in idle mode
6. **Monitor Everything** - Run `monitor_buttons.py`

### Best Practices:

- ✅ Run monitor script to see what's happening
- ✅ Use text queries in quiet environments
- ✅ Check STATUS regularly for battery
- ✅ Save important Q&A exchanges
- ✅ Monitor logs for errors

### Quick Test:

```bash
# Terminal 1: Start monitoring
python3 monitor_buttons.py

# Terminal 2: Send test command
echo "TEXT:Hello, are you working?" > /dev/ttyACM0

# Watch Terminal 1 for response!
```

---

**Your AI Keychain Note Taker is now fully monitored and optimized! 🚀**
