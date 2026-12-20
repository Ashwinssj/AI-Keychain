# AI Keychain Note Taker — project files

This folder contains the code for the keychain-sized note taker described in
`/home/karan/Downloads/AI Keychain Note Taker Build Guide.md` (@Ashwin Benke,
Dec 19 2026).

The keychain only captures sound, shows text and reads buttons. The phone does
speech-to-text and calls the NVIDIA LLM, so the firmware stays small and the
NVIDIA API key never lives on the device.

## Layout

```
arduino/ai_keychain_note_taker/ai_keychain_note_taker.ino   XIAO ESP32C3 firmware
phone_server/note_taker_server.py                           phone server (Termux)
phone_server/requirements.txt                               Python dependencies
README.md                                                   this file
```

## Hardware (matches the build guide pin map)

| Part | XIAO pin | GPIO | Role |
|---|---|---|---|
| INMP441 SCK | D1 | GPIO3 | I2S bit clock |
| INMP441 WS | D2 | GPIO4 | I2S word select |
| INMP441 SD | D3 | GPIO5 | I2S data out |
| OLED SDA | D4 | GPIO6 | I2C data |
| OLED SCL | D5 | GPIO7 | I2C clock |
| Talk button | D6 | GPIO21 | Hold to speak, release to send |
| Save button | D7 | GPIO20 | Save last answer as a note |
| Next / Clear | D10 | GPIO10 | Scroll reply / long-press clear |

All switches are wired one leg to the XIAO pin, the other leg to GND, and the
firmware uses `INPUT_PULLUP` (no external resistors). Pins D0, D8 and D9 are
avoided because they affect booting.

The OLED is mounted upside down, so the firmware flips it 180° in software
(`u8g2.setFlipMode(1)`).

## 1. Flash the XIAO firmware (Arduino IDE)

1. Install the Arduino IDE + ESP32 board package (esp32 by Espressif).
2. Install these libraries via **Sketch → Include Library → Manage Libraries**:
   - `U8g2` (by olikraus)
   - `WebSockets` (by Links2004)
   - `ArduinoJson` (optional, used for helpers)
3. Open `arduino/ai_keychain_note_taker/ai_keychain_note_taker.ino`.
4. **Edit the user settings at the top of the sketch:**
   - `WIFI_SSID` / `WIFI_PASSWORD` — your phone's 2.4 GHz hotspot
   - `WS_HOST` — the phone's IP on that hotspot (commonly `192.168.43.1`)
   - `WS_PORT` — `8765` (must match the phone server)
5. Tools → Board → **Seeed XIAO ESP32C3**, then upload.

## 2. Phone server (Termux)

On the phone, in Termux:

```bash
pkg install python git
pip install -r phone_server/requirements.txt
```

Create a `.env` file next to `note_taker_server.py` with your NVIDIA API key:

```bash
echo 'NVIDIA_API_KEY=your_nvidia_api_key_here' > phone_server/.env
echo 'NOTES_FILE=~/keychain_notes.txt' >> phone_server/.env
```

Download the offline Vosk speech-to-text model (one-time, ~40 MB):

```bash
cd phone_server
python download_vosk_model.py
```

Create a `.env` file next to `note_taker_server.py` with your NVIDIA API key:

```bash
echo 'NVIDIA_API_KEY=your_nvidia_api_key_here' > phone_server/.env
echo 'NOTES_FILE=~/keychain_notes.txt' >> phone_server/.env
echo 'VOSK_MODEL_DIR=~/vosk-model-small-en-us-0.15' >> phone_server/.env
```

Start the server:

```bash
cd phone_server
python note_taker_server.py
```

It will print something like `[server] listening on ws://0.0.0.0:8765`.
Make sure the phone is on the same 2.4 GHz hotspot the keychain joins, and
that `WS_HOST` in the firmware matches the phone's hotspot IP.

## 3. How it works end-to-end

1. Hold **Talk (D6)**: the XIAO records from the INMP441 mic at 16 kHz over
   I2S (D1/D2/D3) and streams audio chunks to the phone over WebSocket.
2. Release **Talk**: the keychain sends `END`, the phone transcribes the
   audio, asks the NVIDIA LLM at `integrate.api.nvidia.com`, and returns
   `REPLY:<text>`.
3. The reply scrolls on the SSD1306 OLED (D4/D5, flipped 180°).
4. Press **Save (D7)**: the phone appends the question + answer with a
   timestamp to `~/keychain_notes.txt`.
5. Press **Next (D10)**: short press scrolls the reply; long press clears it.

## Notes / troubleshooting

- Wi-Fi works only on a **2.4 GHz** hotspot (5 GHz is not supported by the
  XIAO ESP32C3).
- Keep the NVIDIA API key in the phone's `.env` / environment — never in the
  firmware.
- Speech-to-text runs offline on the phone via Vosk. If you get
  `[error] Vosk model not found`, run `python download_vosk_model.py` first
  (or set `VOSK_MODEL_DIR` in `.env` to an existing model folder).
- If the OLED stays blank, check D4/D5 aren't swapped and try I2C address
  `0x3C`. If the mic reads silence, confirm `L/R` is tied to GND.
- Pins D0, D8 and D9 are boot-strapping pins — keep buttons off them, or the
  board may not start.

## Required libraries summary

Firmware (Arduino Library Manager): `U8g2`, `WebSockets`
Phone (`pip`): `websockets>=11.0`, `requests`, `python-dotenv`, `vosk-termux`
