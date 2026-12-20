# AI Keychain Note Taker - Serial Communication Guide

## Overview

The AI Keychain Note Taker now supports **text-based communication** via USB serial in addition to voice input. This allows you to:

1. **Ask questions via text** (instead of speaking)
2. **Check device status** remotely
3. **Get help** with available commands
4. **Have conversations** with the AI through serial commands

---

## Quick Start

### Method 1: Using the Test Script (Recommended)

```bash
cd /home/karan/ardino
python3 serial_test.py
```

Then type commands:
```
Enter command: TEXT:What is the capital of France?
Enter command: STATUS
Enter command: HELP
Enter command: quit
```

### Method 2: Direct Serial Communication

```bash
# Send a status check
echo "STATUS" > /dev/ttyACM0

# Ask a question
echo "TEXT:What is the weather today?" > /dev/ttyACM0

# Get help
echo "HELP" > /dev/ttyACM0
```

### Method 3: Using Arduino Serial Monitor

1. Open Arduino IDE
2. Go to Tools → Serial Monitor (or Ctrl+Shift+M)
3. Set baud rate to 115200
4. Type commands and press Enter

---

## Available Commands

### `TEXT:<question>`
Send a text query to the AI assistant.

**Examples:**
```
TEXT:What is 2+2?
TEXT:Explain photosynthesis in simple terms
TEXT:What is the capital of Japan?
TEXT:Write a haiku about spring
```

**Response:** The AI answer appears on the OLED display and in serial output.

---

### `STATUS`
Get current device status including:
- Current state (IDLE, RECORDING, WAITING_REPLY, SHOWING_REPLY)
- WiFi connection status
- WebSocket connection status
- Battery percentage

**Example output:**
```
[STATUS] State: IDLE
[STATUS] WiFi: Connected
[STATUS] WebSocket: Connected
[STATUS] Battery: 93%
```

---

### `HELP`
Display all available commands and usage information.

**Output:**
```
[CMD] Available commands:
  TEXT:<question>  - Ask AI a question
  STATUS           - Show current status
  HELP             - Show this help message
```

---

## Use Cases

### 1. Text-Based Querying
Instead of speaking (which requires the mic), you can type questions:
```
TEXT:What is the boiling point of water?
```
**Result:** AI responds on OLED: "100°C at sea level"

### 2. Remote Monitoring
Check device status without touching it:
```
STATUS
```
**Result:** See battery level, connection status, and current mode

### 3. Quiet Environment
When you can't speak (library, meeting, etc.):
```
TEXT:Summarize the French Revolution
```
**Result:** AI provides answer on OLED display

### 4. Testing & Debugging
Verify the system is working:
```
STATUS
TEXT:Test query
```

---

## Integration with Existing Features

The serial communication works alongside all existing features:

| Feature | How It Works |
|---------|--------------|
| **Voice Input** | Hold Talk button, speak, release |
| **Text Input** | Send `TEXT:<question>` via serial |
| **Save Notes** | Press Save button (works for both voice & text) |
| **Scroll Replies** | Press Next button |
| **Clear Screen** | Long press Next button |
| **Battery Check** | Long press Next or send `STATUS` |
| **Eye Animation** | Appears after 10s of inactivity |

---

## Technical Details

### Serial Configuration
- **Port:** `/dev/ttyACM0` (USB CDC)
- **Baud Rate:** 115200
- **Data Bits:** 8
- **Stop Bits:** 1
- **Parity:** None
- **Flow Control:** None

### Command Format
- Commands are case-sensitive
- Commands end with `\n` (newline) or `\r\n`
- Maximum command length: 200 characters
- Responses are sent back via serial and displayed on OLED

### Response Format
- AI responses: `REPLY:<answer>`
- Status: Multiple `[STATUS]` lines
- Errors: `[error]` prefix

---

## Troubleshooting

### Problem: "Failed to open serial port"
**Solution:**
1. Check USB cable is connected
2. Verify port: `ls /dev/ttyACM*`
3. Close other programs using the port
4. Check permissions: `sudo chmod 666 /dev/ttyACM0`

### Problem: "No response from device"
**Solution:**
1. Wait 2-3 seconds after connecting
2. Check XIAO is powered on
3. Verify WebSocket is connected (check server log)
4. Try sending `HELP` first

### Problem: "Not connected to phone server"
**Solution:**
1. Check phone server is running: `ps aux | grep note_taker`
2. Verify WiFi is connected (check STATUS)
3. Restart phone server if needed

### Problem: Commands not working
**Solution:**
1. Ensure commands end with newline
2. Check for typos (case-sensitive)
3. Verify serial monitor baud rate is 115200
4. Try resetting XIAO (press reset button)

---

## Example Session

```bash
$ python3 serial_test.py

============================================================
AI Keychain Note Taker - Serial Communication Test
============================================================

Connecting to /dev/ttyACM0 at 115200 baud...
✓ Connected!

Available commands:
  TEXT:<question>  - Ask AI a question
  STATUS           - Show current status
  HELP             - Show help message
  quit             - Exit

============================================================

Enter command: STATUS

>>> Sending: STATUS
<<< Response:
[CMD] Received: STATUS
[STATUS] State: IDLE
[STATUS] WiFi: Connected
[STATUS] WebSocket: Connected
[STATUS] Battery: 93%

Enter command: TEXT:What is the capital of France?

>>> Sending: TEXT:What is the capital of France?
<<< Response:
[CMD] Received: TEXT:What is the capital of France?
[CMD] Sending text query: What is the capital of France?
[WS] text: REPLY:Paris

Enter command: quit

Goodbye!
```

---

## Advanced Usage

### Sending Commands from Scripts

```python
import serial
import time

ser = serial.Serial('/dev/ttyACM0', 115200, timeout=1)
time.sleep(2)

# Ask a question
ser.write(b'TEXT:What is AI?\n')
time.sleep(3)

# Read response
response = ser.read(ser.in_waiting).decode()
print(response)

ser.close()
```

### Automating Queries

```bash
#!/bin/bash
# Ask multiple questions in sequence

echo "TEXT:What is 2+2?" > /dev/ttyACM0
sleep 2

echo "TEXT:What is the capital of Japan?" > /dev/ttyACM0
sleep 2

echo "STATUS" > /dev/ttyACM0
```

---

## Files

- **Firmware:** `/home/karan/ardino/arduino/ai_keychain_note_taker/ai_keychain_note_taker.ino`
- **Phone Server:** `/home/karan/ardino/phone_server/note_taker_server.py`
- **Test Script:** `/home/karan/ardino/serial_test.py`
- **This Guide:** `/home/karan/ardino/SERIAL_COMMUNICATION_GUIDE.md`

---

## Summary

The serial communication feature adds a powerful text-based interface to your AI Keychain Note Taker:

✅ **Text queries** - Ask questions without speaking  
✅ **Status monitoring** - Check battery, WiFi, WebSocket  
✅ **Remote control** - Send commands from scripts  
✅ **Quiet operation** - Use in silent environments  
✅ **Testing & debugging** - Verify system health  

**Try it now:**
```bash
cd /home/karan/ardino
python3 serial_test.py
```
