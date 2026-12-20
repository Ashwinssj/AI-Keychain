#!/bin/bash

echo "=========================================="
echo "Testing Enhanced Debug Firmware"
echo "=========================================="
echo ""
echo "This will monitor serial output for 30 seconds."
echo "Press TALK button on XIAO during the test."
echo ""
echo "You should see:"
echo "  [OLED] oledStatus() FUNCTION CALLED"
echo "  [OLED] Status text: Recording..."
echo "  ... etc"
echo ""
read -p "Press Enter to start monitoring..."

timeout 30 cat /dev/ttyACM0

echo ""
echo "=========================================="
echo "Test Complete"
echo "=========================================="
echo ""
echo "Did you see [OLED] messages in the output?"
echo "Did text appear on the OLED display?"
echo ""
echo "If YES to both: ✅ SUCCESS!"
echo "If NO to either: ❌ Check the diagnostic guide"
echo ""
