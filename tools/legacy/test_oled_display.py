#!/usr/bin/env python3
"""
Test OLED Display - Press buttons and watch for text
"""

import serial
import time
import sys

SERIAL_PORT = "/dev/ttyACM0"
BAUD_RATE = 115200

def main():
    print("="*70)
    print("OLED Display Test - Press Buttons and Watch OLED")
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
        print("\n1. Watch the OLED display")
        print("2. Press TALK button (D6)")
        print("   → Should show 'Recording...' on OLED")
        print("\n3. Speak a question, then press TALK again")
        print("   → Should show 'Sending...' on OLED")
        print("\n4. Wait for AI response")
        print("   → Should show 'Reply:' + answer on OLED")
        print("\n5. Press SAVE button (D7)")
        print("   → Should show 'Saved!' on OLED")
        print("\n6. Wait 10 seconds")
        print("   → Should return to Robot Eyes animation")
        print("\n" + "="*70)
        print("Monitoring serial output for 60 seconds...")
        print("Press Ctrl+C to stop")
        print("="*70 + "\n")
        
        start_time = time.time()
        oled_messages = []
        
        while time.time() - start_time < 60:
            if ser.in_waiting > 0:
                data = ser.read(ser.in_waiting).decode('utf-8', errors='ignore')
                
                # Print all serial output
                print(data.strip(), end='')
                
                # Look for OLED display messages
                if "[OLED] Displaying:" in data:
                    oled_messages.append(data.strip())
                    print("\n*** OLED TEXT DETECTED! ***\n")
                
                if "[Talk]" in data or "Talk ->" in data:
                    print("\n*** TALK BUTTON PRESSED! ***\n")
                
                if "[Save]" in data or "Save ->" in data:
                    print("\n*** SAVE BUTTON PRESSED! ***\n")
                
                if "[Next]" in data or "Next ->" in data:
                    print("\n*** NEXT BUTTON PRESSED! ***\n")
            
            time.sleep(0.1)
        
        # Summary
        print("\n" + "="*70)
        print("TEST SUMMARY")
        print("="*70)
        print(f"\nOLED messages detected: {len(oled_messages)}")
        
        if oled_messages:
            print("\nOLED text messages:")
            for msg in oled_messages:
                print(f"  {msg}")
            print("\n✅ OLED text display is WORKING!")
        else:
            print("\n⚠️  No OLED text messages detected")
            print("\nPossible issues:")
            print("  1. Buttons not being pressed")
            print("  2. Buttons not wired correctly")
            print("  3. Display functions not being called")
            print("\nCheck wiring:")
            print("  TALK: D6 (GPIO21) → Button → GND")
            print("  SAVE: D7 (GPIO20) → Button → GND")
            print("  NEXT: D10 (GPIO10) → Button → GND")
        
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
