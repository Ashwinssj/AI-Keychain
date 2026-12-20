# XIAO Not Responding - Reset & Test Guide

## Problem: XIAO Serial Port Not Responding

The serial port `/dev/ttyACM0` exists but the XIAO is not sending any data.

---

## 🔧 Step 1: Check Physical Connection

### Verify USB Connection
```bash
# Check if XIAO is detected
lsusb | grep -i "esp\|serial"

# Check serial port
ls -l /dev/ttyACM0
```

**Expected:** Should see Espressif or similar USB device

### Check Power
- Is the XIAO connected via USB?
- Is the USB cable data-capable (not just charging)?
- Are there any LED indicators on the XIAO?

---

## 🔄 Step 2: Reset the XIAO

### Method 1: Press Reset Button
1. Find the small **RESET** button on the XIAO board
2. Press it once (short press)
3. Wait 2-3 seconds
4. Check if serial output appears

### Method 2: Unplug and Replug
1. Unplug USB cable from XIAO
2. Wait 5 seconds
3. Plug USB cable back in
4. Wait for device to initialize (5-10 seconds)

### Method 3: Reset via Serial
```bash
# Send reset signal
stty -F /dev/ttyACM0 -hupcl
sleep 0.1
stty -F /dev/ttyACM0 hupcl
```

---

## 📡 Step 3: Test Serial Communication

### Test 1: Basic Serial Read
```bash
# Try to read serial output
timeout 10 cat /dev/ttyACM0
```

**Expected:** Should see boot messages like:
```
[AI Keychain Note Taker] booting with Robot Eyes
[RoboEyes] Initialized
[WiFi] connected: 192.168.1.17
[Ready] Click Talk to speak.
```

### Test 2: Send Command
```bash
# Send a command
echo "STATUS" > /dev/ttyACM0
sleep 1
timeout 3 cat /dev/ttyACM0
```

**Expected:** Should see status output

### Test 3: Use Python Serial
```bash
python3 << 'EOF'
import serial
import time

try:
    ser = serial.Serial('/dev/ttyACM0', 115200, timeout=2)
    time.sleep(2)
    
    print("Connected! Reading output...")
    
    # Read any pending output
    if ser.in_waiting:
        data = ser.read(ser.in_waiting).decode('utf-8', errors='ignore')
        print("Received:", data)
    
    # Send a command
    ser.write(b"STATUS\n")
    time.sleep(1)
    
    # Read response
    if ser.in_waiting:
        response = ser.read(ser.in_waiting).decode('utf-8', errors='ignore')
        print("Response:", response)
    
    ser.close()
    print("Test complete!")
    
except Exception as e:
    print(f"Error: {e}")
EOF
```

---

## 🔄 Step 4: Re-upload Firmware

If the XIAO is not responding, the firmware might be corrupted. Re-upload it:

### Using Arduino CLI
```bash
export PATH="/home/karan/ardino/bin:$PATH"

# Compile
arduino-cli compile --fqbn esp32:esp32:XIAO_ESP32C3 \
  /home/karan/ardino/arduino/ai_keychain_note_taker/ai_keychain_note_taker.ino

# Upload
arduino-cli upload -p /dev/ttyACM0 --fqbn esp32:esp32:XIAO_ESP32C3 \
  /home/karan/ardino/arduino/ai_keychain_note_taker/ai_keychain_note_taker.ino
```

### Using Arduino IDE
1. Open Arduino IDE
2. File → Open → `/home/karan/ardino/arduino/ai_keychain_note_taker/ai_keychain_note_taker.ino`
3. Tools → Board → Seeed XIAO ESP32C3
4. Tools → Port → /dev/ttyACM0
5. Click Upload button (→ arrow)

---

## 🔍 Step 5: Check for Errors

### Check System Logs
```bash
# Check kernel logs for USB errors
dmesg | tail -50 | grep -i "usb\|tty\|serial"

# Check if port is busy
lsof /dev/ttyACM0

# Kill any processes using the port
sudo fuser -k /dev/ttyACM0
```

### Check Permissions
```bash
# Check port permissions
ls -l /dev/ttyACM0

# Should be: crw-rw---- 1 root dialout

# Add user to dialout group if needed
sudo usermod -a -G dialout $USER
# Then log out and log back in
```

---

## 🎯 Step 6: Verify Hardware

### Check OLED Display
- Is the OLED showing anything?
- Is it showing the boot screen?
- Is it blank?

**If blank:**
- Check I2C connections (SDA=D4, SCL=D5)
- Check power (3.3V to VCC)
- Try different I2C address (0x3C or 0x3D)

### Check Buttons
- Do buttons have a click feel?
- Are they properly wired?
- Test with multimeter for continuity

### Check Microphone
- Is INMP441 connected?
- Check all 6 wires (VDD, GND, DIN, SCK, WS, L/R)

---

## 📊 Diagnostic Checklist

- [ ] XIAO is connected via USB
- [ ] USB cable is data-capable (not just charging)
- [ ] XIAO has power (LED indicator?)
- [ ] `/dev/ttyACM0` exists
- [ ] Port permissions are correct
- [ ] No other process is using the port
- [ ] Reset button pressed
- [ ] Firmware re-uploaded
- [ ] Serial output visible
- [ ] OLED display working
- [ ] Buttons responding

---

## 🚀 Quick Recovery Steps

### If XIAO Completely Unresponsive:

1. **Unplug XIAO**
2. **Wait 10 seconds**
3. **Plug XIAO back in**
4. **Wait 10 seconds for initialization**
5. **Check if `/dev/ttyACM0` appears**
6. **Try reading serial:** `timeout 5 cat /dev/ttyACM0`
7. **If no output, re-upload firmware**

### If Firmware Upload Fails:

1. **Put XIAO in bootloader mode:**
   - Hold BOOT button
   - Press and release RESET
   - Release BOOT button
2. **Try upload again**
3. **If still fails, try different USB port**
4. **Try different USB cable**

---

## 📞 Still Not Working?

If the XIAO still doesn't respond after trying all steps:

1. **Try a different XIAO board** (rule out hardware failure)
2. **Try a different USB cable**
3. **Try a different USB port**
4. **Check if XIAO works with other sketches**
5. **Verify XIAO is not damaged**

---

## 🎯 Most Likely Issues

1. **XIAO not powered** - Check USB connection
2. **Firmware crashed** - Re-upload firmware
3. **Wrong port** - Check `/dev/ttyACM0` exists
4. **Port busy** - Kill other processes using port
5. **Hardware issue** - Try different board/cable

---

**Start with Step 2 (Reset) and Step 4 (Re-upload firmware) - these fix 90% of issues!**
