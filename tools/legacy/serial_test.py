#!/usr/bin/env python3
"""
Serial Communication Test for AI Keychain Note Taker
Sends text queries to the XIAO via USB serial and displays responses.

Usage:
    python3 serial_test.py
    Then type: TEXT:What is the capital of France?
    Or type: STATUS or HELP
"""

import serial
import time
import sys

SERIAL_PORT = "/dev/ttyACM0"
BAUD_RATE = 115200

def send_command(ser, command):
    """Send a command to the XIAO and read response."""
    print(f"\n>>> Sending: {command}")
    ser.write((command + "\n").encode())
    time.sleep(0.5)
    
    # Read response
    response = ""
    ser.timeout = 1
    while ser.in_waiting:
        response += ser.read(ser.in_waiting).decode('utf-8', errors='ignore')
        time.sleep(0.1)
    
    if response:
        print(f"<<< Response:\n{response}")
    else:
        print("<<< No response (check serial connection)")

def main():
    print("=" * 60)
    print("AI Keychain Note Taker - Serial Communication Test")
    print("=" * 60)
    print(f"\nConnecting to {SERIAL_PORT} at {BAUD_RATE} baud...")
    
    try:
        ser = serial.Serial(SERIAL_PORT, BAUD_RATE, timeout=1)
        time.sleep(2)  # Wait for connection
        
        # Clear any initial buffer
        ser.reset_input_buffer()
        
        print(f"✓ Connected!\n")
        print("Available commands:")
        print("  TEXT:<question>  - Ask AI a question")
        print("  STATUS           - Show current status")
        print("  HELP             - Show help message")
        print("  quit             - Exit")
        print("\n" + "=" * 60)
        
        # Interactive loop
        while True:
            try:
                command = input("\nEnter command: ").strip()
                
                if command.lower() == 'quit':
                    print("Goodbye!")
                    break
                
                if not command:
                    continue
                
                send_command(ser, command)
                
            except KeyboardInterrupt:
                print("\n\nInterrupted by user")
                break
            except Exception as e:
                print(f"Error: {e}")
    
    except serial.SerialException as e:
        print(f"✗ Failed to open serial port: {e}")
        print(f"\nMake sure:")
        print(f"  1. XIAO is connected via USB")
        print(f"  2. Serial port is {SERIAL_PORT}")
        print(f"  3. No other program is using the port")
        sys.exit(1)
    
    finally:
        if 'ser' in locals():
            ser.close()

if __name__ == "__main__":
    main()
