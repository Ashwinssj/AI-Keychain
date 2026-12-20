#!/usr/bin/env python3
"""
System Diagnostic for AI Keychain Note Taker
Tests buttons, OLED display, and I2C communication
"""

import serial
import time
import sys

SERIAL_PORT = "/dev/ttyACM0"
BAUD_RATE = 115200

def send_command(ser, command, wait_time=1):
    """Send a command and wait for response"""
    print(f"\n>>> Sending: {command}")
    ser.write((command + "\n").encode())
    time.sleep(wait_time)
    
    response = ""
    ser.timeout = 1
    while ser.in_waiting:
        response += ser.read(ser.in_waiting).decode('utf-8', errors='ignore')
        time.sleep(0.1)
    
    if response:
        print(f"<<< Response:\n{response}")
    else:
        print("<<< No response")
    
    return response

def main():
    print("="*70)
    print("AI Keychain Note Taker - System Diagnostic")
    print("="*70)
    print(f"\nConnecting to {SERIAL_PORT}...\n")
    
    try:
        ser = serial.Serial(SERIAL_PORT, BAUD_RATE, timeout=1)
        time.sleep(2)
        ser.reset_input_buffer()
        
        print("✓ Connected!\n")
        print("="*70)
        print("DIAGNOSTIC TESTS")
        print("="*70)
        
        # Test 1: Check system status
        print("\n[TEST 1] Checking system status...")
        status = send_command(ser, "STATUS", wait_time=1)
        
        # Test 2: Send a text query
        print("\n[TEST 2] Testing text query...")
        response = send_command(ser, "TEXT:Hello, this is a test", wait_time=3)
        
        # Test 3: Check if buttons are working
        print("\n[TEST 3] Button test...")
        print("Please press each button on the XIAO now:")
        print("  - TALK button (D6)")
        print("  - SAVE button (D7)")
        print("  - NEXT button (D10)")
        print("\nWatching for button events for 10 seconds...")
        
        start_time = time.time()
        button_events = []
        
        while time.time() - start_time < 10:
            if ser.in_waiting:
                data = ser.read(ser.in_waiting).decode('utf-8', errors='ignore')
                print(f"Serial output: {data.strip()}")
                
                if "[Talk]" in data or "Talk ->" in data:
                    button_events.append("TALK")
                    print("✓ TALK button detected!")
                elif "[Save]" in data or "Save ->" in data:
                    button_events.append("SAVE")
                    print("✓ SAVE button detected!")
                elif "[Next]" in data or "Next ->" in data:
                    button_events.append("NEXT")
                    print("✓ NEXT button detected!")
            
            time.sleep(0.1)
        
        # Summary
        print("\n" + "="*70)
        print("DIAGNOSTIC SUMMARY")
        print("="*70)
        
        print(f"\nButtons detected: {len(button_events)}")
        if button_events:
            for button in set(button_events):
                count = button_events.count(button)
                print(f"  {button}: {count} press(es)")
        else:
            print("  ⚠️  No button presses detected!")
            print("\nPossible issues:")
            print("  1. Buttons not wired correctly")
            print("  2. Wrong GPIO pins")
            print("  3. Buttons not connected to GND")
            print("  4. Firmware not reading buttons")
        
        print("\nOLED Display:")
        print("  Check if display shows anything when buttons pressed")
        print("  If blank, check I2C connections (SDA=D4, SCL=D5)")
        
        print("\n" + "="*70)
        
    except serial.SerialException as e:
        print(f"✗ Failed to connect: {e}")
        sys.exit(1)
    except KeyboardInterrupt:
        print("\n\nInterrupted by user")
    finally:
        if 'ser' in locals():
            ser.close()
            print("\n✓ Serial connection closed")

if __name__ == "__main__":
    main()
