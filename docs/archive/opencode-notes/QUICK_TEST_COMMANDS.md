# Quick Test Commands for XIAO

## 🚀 Immediate Tests

### Test 1: Check Serial Output
```bash
timeout 10 cat /dev/ttyACM0
```

**Should see:**
```
[AI Keychain Note Taker] booting with Robot Eyes
[RoboEyes] Initialized
[WiFi] connected: 192.168.1.17
[I2S] mic ready @ 16 kHz
[Ready] Click Talk to speak.
[WS] connected to phone
```

### Test 2: Send Status Command
```bash
echo "STATUS" > /dev/ttyACM0
sleep 1
timeout 3 cat /dev/ttyACM0
```

**Should see:**
```
[CMD] Received: STATUS
[STATUS] State: IDLE
[STATUS] WiFi: Connected
[STATUS] WebSocket: Connected
[STATUS] Battery: XX%
```

### Test 3: Send Text Query
```bash
echo "TEXT:Hello, are you working?" > /dev/ttyACM0
sleep 3
timeout 3 cat /dev/ttyACM0
```

**Should see:**
```
[CMD] Received: TEXT:Hello, are you working?
[CMD] Sending text query: Hello, are you working?
[WS] text: REPLY:...
```

---

## 🔧 Reset Commands

### Reset XIAO via Software
```bash
# Toggle DTR/RTS to reset
stty -F /dev/ttyACM0 -hupcl
sleep 0.1
stty -F /dev/ttyACM0 hupcl
```

### Re-upload Firmware
```bash
export PATH="/home/karan/ardino/bin:$PATH"
arduino-cli upload -p /dev/ttyACM0 --fqbn esp32:esp32:XIAO_ESP32C3 \
  /home/karan/ardino/arduino/ai_keychain_note_taker/ai_keychain_note_taker.ino
```

---

## 📊 Monitoring Commands

### Monitor Serial Output
```bash
# Continuous monitoring
timeout 30 cat /dev/ttyACM0

# Or use screen
screen /dev/ttyACM0 115200
# Press Ctrl+A then K to exit
```

### Monitor Buttons
```bash
python3 /home/karan/ardino/monitor_buttons.py
```

### Test Serial Communication
```bash
python3 /home/karan/ardino/serial_test.py
```

---

## 🎯 Button Test

### Press Each Button and Watch for:

**TALK Button (D6):**
```
[Talk] -> recording
or
[Talk] -> waiting for reply
```

**SAVE Button (D7):**
```
[Save] requested
or
[Idle] Save -> battery %
```

**NEXT Button (D10):**
```
[Idle] Next -> emotion X
or
[Next] long press -> clear
```

---

## 🔍 Diagnostic Script

### Run Full Diagnostic
```bash
cd /home/karan/ardino
python3 diagnose_system.py
```

This will:
1. Check system status
2. Test text queries
3. Monitor button presses
4. Show summary

---

## 🐛 Troubleshooting

### If No Serial Output:
1. Check USB connection
2. Reset XIAO (press reset button)
3. Re-upload firmware
4. Check permissions: `ls -l /dev/ttyACM0`

### If Buttons Not Detected:
1. Check wiring (pin → button → GND)
2. Test with button test sketch
3. Run diagnostic script

### If OLED Blank:
1. Check I2C connections (SDA=D4, SCL=D5)
2. Try I2C address 0x3D instead of 0x3C
3. Test with OLED test sketch

---

## 📋 Quick Checklist

- [ ] XIAO connected via USB
- [ ] `/dev/ttyACM0` exists
- [ ] Firmware uploaded successfully
- [ ] Serial output visible
- [ ] WiFi connected
- [ ] WebSocket connected
- [ ] OLED displaying
- [ ] Buttons responding
- [ ] Text queries working
- [ ] Notes saving

---

## 🚀 Start Testing Now

```bash
# 1. Check if XIAO is responding
timeout 5 cat /dev/ttyACM0

# 2. If no output, reset and re-upload
export PATH="/home/karan/ardino/bin:$PATH"
arduino-cli upload -p /dev/ttyACM0 --fqbn esp32:esp32:XIAO_ESP32C3 \
  /home/karan/ardino/arduino/ai_keychain_note_taker/ai_keychain_note_taker.ino

# 3. Wait for boot
sleep 5

# 4. Check serial output
timeout 10 cat /dev/ttyACM0

# 5. Test commands
echo "STATUS" > /dev/ttyACM0
sleep 1
timeout 3 cat /dev/ttyACM0

# 6. Monitor buttons
python3 /home/karan/ardino/monitor_buttons.py
```

---

**Start with step 1 and work through the checklist!**
