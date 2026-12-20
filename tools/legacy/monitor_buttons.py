#!/usr/bin/env python3
"""
Comprehensive Button Monitor for AI Keychain Note Taker
Monitors serial output and provides real-time analysis of button presses
"""

import serial
import time
import sys
from datetime import datetime
from collections import defaultdict

SERIAL_PORT = "/dev/ttyACM0"
BAUD_RATE = 115200
LOG_FILE = "/tmp/button_monitor.log"

class ButtonMonitor:
    def __init__(self):
        self.ser = None
        self.button_presses = defaultdict(int)
        self.state_changes = []
        self.log_entries = []
        self.start_time = time.time()
        
    def connect(self):
        """Connect to serial port"""
        try:
            self.ser = serial.Serial(SERIAL_PORT, BAUD_RATE, timeout=1)
            time.sleep(2)
            self.ser.reset_input_buffer()
            print(f"✓ Connected to {SERIAL_PORT}")
            return True
        except serial.SerialException as e:
            print(f"✗ Failed to connect: {e}")
            return False
    
    def log(self, message, category="INFO"):
        """Log a message with timestamp"""
        timestamp = datetime.now().strftime("%H:%M:%S.%f")[:-3]
        elapsed = time.time() - self.start_time
        log_entry = f"[{timestamp}] [{elapsed:7.2f}s] [{category:12}] {message}"
        print(log_entry)
        self.log_entries.append(log_entry)
        
        # Write to log file
        with open(LOG_FILE, "a") as f:
            f.write(log_entry + "\n")
    
    def analyze_line(self, line):
        """Analyze a serial output line and provide insights"""
        line = line.strip()
        if not line:
            return
        
        # Log the raw line
        self.log(line, "SERIAL")
        
        # Analyze button presses
        if "[Talk]" in line or "Talk ->" in line:
            self.button_presses["TALK"] += 1
            self.log(f"🔘 TALK BUTTON PRESSED (Count: {self.button_presses['TALK']})", "BUTTON")
            
            if "recording" in line.lower():
                self.log("📝 Started recording audio", "STATE")
            elif "waiting for reply" in line.lower():
                self.log("📤 Sent audio to server, waiting for AI response", "STATE")
        
        elif "[Save]" in line or "Save ->" in line:
            self.button_presses["SAVE"] += 1
            self.log(f"🔘 SAVE BUTTON PRESSED (Count: {self.button_presses['SAVE']})", "BUTTON")
            
            if "battery" in line.lower():
                self.log("🔋 Displaying battery level", "STATE")
            elif "requested" in line.lower():
                self.log("💾 Saving Q&A to notes file", "STATE")
        
        elif "[Next]" in line or "Next ->" in line:
            self.button_presses["NEXT"] += 1
            self.log(f"🔘 NEXT BUTTON PRESSED (Count: {self.button_presses['NEXT']})", "BUTTON")
            
            if "emotion" in line.lower():
                self.log("🎭 Cycling eye emotion", "STATE")
            elif "clear" in line.lower():
                self.log("🗑️  Clearing reply", "STATE")
            elif "battery" in line.lower():
                self.log("🔋 Showing battery", "STATE")
        
        elif "[Idle]" in line:
            if "entered" in line.lower():
                self.log("👁️  ENTERED IDLE MODE - Robot Eyes animation active", "STATE")
            elif "exited" in line.lower() or "->" in line:
                self.log("👁️  EXITED IDLE MODE - Back to normal operation", "STATE")
        
        elif "[WS]" in line:
            if "connected" in line.lower():
                self.log("🌐 WebSocket connected to phone server", "NETWORK")
            elif "disconnected" in line.lower():
                self.log("❌ WebSocket disconnected", "NETWORK")
            elif "text:" in line:
                self.log("📨 Received WebSocket message", "NETWORK")
        
        elif "[STATUS]" in line:
            self.log("📊 Status report requested", "COMMAND")
        
        elif "[error]" in line.lower() or "error" in line.lower():
            self.log("⚠️  ERROR detected", "ERROR")
        
        elif "REPLY:" in line:
            self.log("🤖 AI Response received", "AI")
    
    def monitor(self, duration=None):
        """Monitor serial output"""
        print("\n" + "="*70)
        print("AI KEYCHAIN NOTE TAKER - BUTTON MONITOR")
        print("="*70)
        print("\nPress buttons on the XIAO and watch the analysis below!")
        print("\nButton Reference:")
        print("  TALK (D6)  - Start/stop recording")
        print("  SAVE (D7)  - Save note / Show battery")
        print("  NEXT (D10) - Scroll / Cycle emotions / Battery")
        print("\n" + "="*70 + "\n")
        
        start_time = time.time()
        buffer = ""
        
        try:
            while True:
                # Check if we've exceeded duration
                if duration and (time.time() - start_time) > duration:
                    print("\n⏱️  Monitoring duration reached")
                    break
                
                # Read available data
                if self.ser.in_waiting > 0:
                    data = self.ser.read(self.ser.in_waiting).decode('utf-8', errors='ignore')
                    buffer += data
                    
                    # Process complete lines
                    while '\n' in buffer:
                        line, buffer = buffer.split('\n', 1)
                        self.analyze_line(line)
                
                time.sleep(0.01)
                
        except KeyboardInterrupt:
            print("\n\n⏹️  Monitoring stopped by user")
        except Exception as e:
            print(f"\n❌ Error: {e}")
        finally:
            self.print_summary()
    
    def print_summary(self):
        """Print monitoring summary"""
        print("\n" + "="*70)
        print("MONITORING SUMMARY")
        print("="*70)
        print(f"\nTotal Duration: {time.time() - self.start_time:.2f} seconds")
        print(f"\nButton Press Counts:")
        for button, count in sorted(self.button_presses.items()):
            print(f"  {button:6}: {count:3} presses")
        
        print(f"\nTotal Log Entries: {len(self.log_entries)}")
        print(f"\nLog file saved to: {LOG_FILE}")
        print("\n" + "="*70)
        
        # Show recent state changes
        if self.state_changes:
            print("\nRecent State Changes:")
            for change in self.state_changes[-5:]:
                print(f"  {change}")

def main():
    print("AI Keychain Note Taker - Button Monitor")
    print("="*70)
    print("\nThis script will monitor all button presses and system events.")
    print("Press Ctrl+C to stop monitoring.\n")
    
    monitor = ButtonMonitor()
    
    if not monitor.connect():
        sys.exit(1)
    
    try:
        # Monitor indefinitely (user can Ctrl+C to stop)
        monitor.monitor()
    finally:
        if monitor.ser:
            monitor.ser.close()
            print("\n✓ Serial connection closed")

if __name__ == "__main__":
    main()
