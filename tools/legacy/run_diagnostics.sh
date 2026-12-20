#!/bin/bash

echo "=========================================="
echo "OLED Text Rendering Diagnostic"
echo "=========================================="
echo ""
echo "This will test:"
echo "1. Button functionality"
echo "2. OLED display functionality"
echo "3. Main firmware text rendering"
echo ""
read -p "Press Enter to continue..."

echo ""
echo "=== Step 1: Testing Buttons ==="
echo "Upload button_only_test.ino and press each button"
echo ""
read -p "Press Enter when ready to upload button test..."

export PATH="/home/karan/ardino/bin:$PATH"
arduino-cli upload -p /dev/ttyACM0 --fqbn esp32:esp32:XIAO_ESP32C3 /home/karan/ardino/button_only_test.ino

echo ""
echo "Now press each button on the XIAO"
echo "Watching serial output for 15 seconds..."
timeout 15 cat /dev/ttyACM0

echo ""
read -p "Did you see button press messages? (y/n) " -n 1 -r
echo ""
if [[ ! $REPLY =~ ^[Yy]$ ]]; then
    echo "❌ Buttons not working! Check wiring."
    exit 1
fi

echo ""
echo "=== Step 2: Testing OLED Display ==="
echo "Upload oled_only_test.ino"
echo ""
read -p "Press Enter to upload OLED test..."

arduino-cli upload -p /dev/ttyACM0 --fqbn esp32:esp32:XIAO_ESP32C3 /home/karan/ardino/oled_only_test.ino

echo ""
echo "Check the OLED display - should show alternating messages"
echo "Watching serial output for 10 seconds..."
timeout 10 cat /dev/ttyACM0

echo ""
read -p "Did you see messages on OLED? (y/n) " -n 1 -r
echo ""
if [[ ! $REPLY =~ ^[Yy]$ ]]; then
    echo "❌ OLED not working! Check I2C wiring and address."
    exit 1
fi

echo ""
echo "=== Step 3: Testing Main Firmware ==="
echo "Upload main firmware"
echo ""
read -p "Press Enter to upload main firmware..."

arduino-cli upload -p /dev/ttyACM0 --fqbn esp32:esp32:XIAO_ESP32C3 /home/karan/ardino/arduino/ai_keychain_note_taker/ai_keychain_note_taker.ino

echo ""
echo "Press TALK button and check if 'Recording...' appears on OLED"
echo "Watching serial output for 20 seconds..."
timeout 20 cat /dev/ttyACM0

echo ""
echo "=========================================="
echo "Diagnostic Complete"
echo "=========================================="
echo ""
echo "If text appeared on OLED: ✅ SUCCESS!"
echo "If text didn't appear: ❌ Check the diagnostic guide"
echo ""
