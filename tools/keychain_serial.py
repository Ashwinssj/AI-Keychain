#!/usr/bin/env python3
"""Talk to the keychain over USB serial (diagnostics + OLED screenshots).

    python tools/keychain_serial.py                       # live log
    python tools/keychain_serial.py STATUS                # run commands, print output
    python tools/keychain_serial.py "BTN D10 tap" --shot info.png
    python tools/keychain_serial.py --shot screen.png     # save what the OLED shows

Commands are the console commands (type HELP). The XIAO ESP32C3's USB port
resets the board when it is opened, so the tool waits for boot to finish first.
"""

from __future__ import annotations

import argparse
import sys
import time

import serial


def open_port(port: str) -> serial.Serial:
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, 115200, 0.1
    s.dtr = False
    s.rts = False
    s.open()
    return s


def read_for(s: serial.Serial, seconds: float) -> str:
    end, out = time.time() + seconds, b""
    while time.time() < end:
        out += s.read(4096)
    return out.decode(errors="replace")


def save_shot(hexdata: str, path: str, scale: int = 4) -> None:
    from PIL import Image
    buf = bytes.fromhex(hexdata.strip())
    img = Image.new("RGB", (128, 64), (3, 4, 12))
    px = img.load()
    for page in range(8):
        for x in range(128):
            byte = buf[page * 128 + x]
            for bit in range(8):
                if byte >> bit & 1:
                    px[x, page * 8 + bit] = (196, 236, 255)
    img.resize((128 * scale, 64 * scale), Image.NEAREST).save(path)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("commands", nargs="*")
    ap.add_argument("--port", default="/dev/ttyACM0")
    ap.add_argument("--wait", type=float, default=1.2, help="seconds to read after each command")
    ap.add_argument("--shot", help="save an OLED screenshot (PNG) at the end")
    args = ap.parse_args()

    s = open_port(args.port)
    boot = read_for(s, 0.6)
    if "ESP-ROM" in boot or "rst:" in boot:
        end = time.time() + 20
        while "type HELP" not in boot and time.time() < end:
            boot += read_for(s, 0.3)
        print(boot, end="")
        time.sleep(0.8)   # let the eyes start
    try:
        if not args.commands and not args.shot:
            print("live log - Ctrl+C to stop")
            while True:
                sys.stdout.write(read_for(s, 0.2))
                sys.stdout.flush()
        for cmd in args.commands:
            s.write((cmd + "\n").encode())
            print(f">>> {cmd}")
            print(read_for(s, args.wait), end="")
        if args.shot:
            s.reset_input_buffer()
            s.write(b"SHOT\n")
            text = read_for(s, 1.0)
            line = next((ln for ln in text.splitlines() if ln.startswith("SHOT:")), "")
            if len(line) < 5 + 2048:
                print("no screenshot received", file=sys.stderr)
                return 1
            save_shot(line[5:5 + 2048], args.shot)
            print(f"saved {args.shot}")
    except KeyboardInterrupt:
        pass
    finally:
        s.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
