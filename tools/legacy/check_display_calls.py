#!/usr/bin/env python3
"""
Check if OLED display functions are being called
"""

import serial
import time
import sys

SERIAL_PORT = "/dev/ttyACM0"
BAUD_RATE = 115200

def main():
    print("="*70)
    print("Checking if OLED Display Functions Are Being Called")
    print("="*70)
    print(f"\nConnecting to {SERIAL_PORT}...\n")
    
    try:
        ser = serial.Serial(SERIAL_PORT, BAUD_RATE, timeout=1)
        time.sleep(2)
        ser.reset_input_buffer()
        
        print("✓ Connected!\n")
        print("="*70)
        print("INSTRUCTIONS:")
        print("="*70)
        print("\n1. Press TALK button on XIAO")
        print("2. Watch this screen for [OLED] messages")
        print("3. Press SAVE button")
        print("4. Watch for more [OLED] messages")
        print("\nMonitoring for 30 seconds...")
        print("="*70 + "\n")
        
        start_time = time.time()
        oled_calls = 0
        button_presses = 0
        
        while time.time() - start_time < 30:
            if ser.in_waiting > 0:
                data = ser.read(ser.in_waiting).decode('utf-8', errors='ignore')
                print(data.strip(), end='')
                
                # Count OLED function calls
                if "[OLED]" in data:
                    oled_calls += 1
                    print("\n>>> OLED FUNCTION CALLED! <<<\n")
                
                # Count button presses
                if "[Talk]" in data or "[Save]" in data or "[Next]" in data:
                    button_presses += 1
            
            time.sleep(0.1)
        
        # Summary
        print("\n" + "="*70)
        print("DIAGNOSTIC SUMMARY")
        print("="*70)
        print(f"\nButton presses detected: {button_presses}")
        print(f"OLED function calls detected: {oled_calls}")
        
        if button_presses > 0 and oled_calls == 0:
            print("\n❌ PROBLEM FOUND:")
            print("   Buttons are working, but OLED functions are NOT being called!")
            print("\n   This means:")
            print("   1. oledStatus() is not being invoked")
            print("   2. OR the Serial.printf inside oledStatus() is not working")
            print("   3. OR there's a code path issue")
            print("\n   Next steps:")
            print("   1. Check if oledStatus() is being called in the code")
            print("   2. Add more debug output inside oledStatus()")
            print("   3. Verify the function is not being bypassed")
        
        elif button_presses > 0 and oled_calls > 0:
            print("\n✅ OLED functions ARE being called!")
            print("   Check if text is actually appearing on the OLED display")
        
        else:
            print("\n⚠️  No activity detected")
            print("   Press buttons during the test")
        
        print("\n" + "="*70)
        
    except serial.SerialException as e:
        print(f"✗ Failed to connect: {e}")
        sys.exit(1)
    except KeyboardInterrupt:
        print("\n\nTest interrupted by user")
    finally:
        if 'ser' in locals():
            ser.close()
            print("\n✓ Serial connection closed")

if __name__ == "__main__":
    main()
