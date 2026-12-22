# AI Keychain

A keychain-sized AI assistant: a **XIAO ESP32C3** with an INMP441 mic, a 1.3" SH1106
OLED and three buttons. Its "brain" does the speech-to-text and asks the NVIDIA LLM. The brain
runs inside the **AI Keychain Android app** on your phone (works anywhere over the phone's
hotspot), or optionally as a Python server on a laptop. The same mobile UI lets you watch,
control and diagnose the keychain.

- **AI Notes (D6) = meeting recorder.** Press D6 and let the meeting run (up to 3 hours, tap D6 to
  pause/resume). The audio goes to the brain in 16 ms chunks and is transcribed piece by piece at each
  pause, with the words appearing live on the OLED and in the app. Hold D6 to finish: the AI writes
  the notes (title, summary, key points, decisions, action items) and saves them automatically with the
  full transcript. If the link drops mid-meeting, the keychain keeps recording and continues when it
  reconnects; the brain saves what it has if it doesn't come back.
- **AI Chat (D7) = a normal conversation.** Hold D7 while you talk, release to send. Same conversation
  as the app's Chat tab.
- **Languages.** Speech is recognised from the keychain's own mic by Google Gemini when a Gemini API
  key is set in Settings (best for Hindi and Marathi), otherwise by NVIDIA's `nemotron-3-nano-omni`
  model; offline Vosk is the English fallback. With NVIDIA, English is accurate, Hindi works best with
  the language set to Hindi, and Marathi is unreliable. For English meetings, setting the language to
  English avoids stray Devanagari words.
- **Screen only, no sound.** Notes and replies are shown on the phone screen and (romanized) on the
  OLED. Nothing is ever played on the phone's or laptop's speaker.
- **Pause detection.** The room's noise floor is the quietest 15 % of the last 3 s, so the gaps
  between sentences are found even with a fan or traffic in the background.
- **Link drops.** If Wi-Fi drops during a meeting the keychain keeps the meeting open, rejoins (about
  7 s), and the brain continues the same notes. Words spoken while the link is down are lost.
- **Noise protection.** A piece is only transcribed if it has speech-like loudness swings; borderline
  pieces are first checked for clarity, and known invented sentences are dropped. Unclear audio gives
  "Couldn't hear - speak closer" instead of made-up text.
- **Eyes**: animated robot eyes are the home screen and react to what happens.

Both brains have the same features: the Python server in `phone_server/` (laptop) and the Android app
in `android_app/` (phone). Check either one without the keychain:

```bash
python3 phone_server/tools/replay_check.py --clips <folder of 16 kHz mono WAVs>
```

```
 ┌──────────── keychain (XIAO ESP32C3) ────────────┐        ┌──────────── phone server ─────────────┐
 │ mic task ─▶ audio queue ─┐                      │  Wi-Fi │ ws :8765  keychain protocol            │      HTTPS
 │ buttons ─▶ state machine ├─▶ net task ══════════╪════════╪═▶ hub ─▶ Vosk STT ─▶ NVIDIA LLM ───────┼────────▶ NVIDIA
 │ OLED: eyes + widgets ◀───┘   (WebSocket, UDP    │  WS    │      └─▶ notes.json / chat.json        │
 │                               auto-discovery)   │        │ http :5000  REST + live events (SSE)   │
 └─────────────────────────────────────────────────┘        └──────────────────▲─────────────────────┘
                                                                               │ same Wi-Fi / hotspot
                                                                    mobile app (PWA in the browser)
```

## 1. Laptop server (optional: the Android app is the brain by default)

```bash
cd phone_server
pip install -r requirements.txt          # Termux: pip install vosk-termux  (instead of vosk)
python download_vosk_model.py            # one-time, ~40 MB offline speech model
echo 'NVIDIA_API_KEY=nvapi-...' >> .env  # or set it later in the app's Settings page
./run_server.sh start                    # also: stop | restart | status | logs
```

The server prints the address of the mobile app, e.g. `http://192.168.1.4:5000`.
Everything runs in one process:

| Port | What |
|---|---|
| `8765` WebSocket | keychain audio + control |
| `5000` HTTP | mobile app, REST API, live events |
| `8766` UDP | auto-discovery: the keychain finds the server without being told its IP |

Data lives in `phone_server/data/`: `notes.json`, `chat.json`, `last_utterance.wav` (the last
recording, playable in the app), and `server.log`.

## 2. Mobile app

Open the printed address in your phone's browser (same Wi-Fi or hotspot), then use **⋮ →
Add to Home screen**. It opens full-screen like a native app.

| Tab | What you can do |
|---|---|
| **Device** | Live mirror of the OLED (watch the eyes animate). Remote D6/D7/D10 buttons (tap *or* hold, the firmware times them like real presses). Live AI pipeline (Listen → Transcribe → Think → Reply) with mic level. Change the eye mood. Keychain status: Wi-Fi signal, IP, firmware, uptime, memory |
| **Notes** | Every saved note, with search, copy, delete and export. Ask a question by typing and save the answer |
| **Chat** | The shared AI Chat conversation (🔑 keychain / 📱 phone). Replies can also appear on the keychain. **New topic** resets context |
| **Diagnose** | One-tap system check: server, API key, speech model, keychain link, round-trip latency, AI answer time. Microphone report and playback of the last recording. Send a test question through the keychain. Live log of the whole system |
| **Settings** | Server addresses, API key (write-only, never shown back), model, button guide |

### Android app: the phone is the brain

`android_app/` is the **AI Keychain** app (installed on the Infinix). It contains the whole
server: offline speech recognition (Vosk, model bundled), the NVIDIA AI, notes, chat, the keychain
WebSocket, discovery, and the same mobile UI. A foreground service keeps it running with the
screen off (notification "AI Keychain brain is on"). **No laptop and no Termux are needed.**

- On first start it asks to ignore battery optimisation. Allow it, so Android doesn't stop the brain.
- Settings → **Switch server** lets you point the app at the laptop server instead, and turn the
  phone brain off or on.
- Notes and chat live on the phone. Export them from the Notes tab.

```bash
android_app/build.sh install      # build the APK and install it on the USB-connected phone
```

The build doesn't use Gradle. It uses `~/.android-build/` (JDK 21, build-tools 35, Android 35
platform, Vosk-Android + JNA arm64 libraries) and bundles `~/vosk-model-small-en-us-0.15`. The APK is
about 45 MB, mostly the speech model. It's signed with `android_app/debug.keystore`; keep that file,
because updates must use the same key. The phone build is 64-bit ARM only.

## Using it outside (phone hotspot)

1. Phone: Settings → Hotspot → AP band **2.4 GHz** (the keychain can't see 5 GHz). Keep mobile data on
   for the AI.
2. App → Settings → **Keychain Wi-Fi** → add the hotspot name and password (done: `ASHWIN`).
3. Turn the hotspot on. In **Automatic** mode the keychain joins the strongest saved network in range.
   To switch right away (for example while your home Wi-Fi is still in range), either:
   - App → Settings → Keychain Wi-Fi → **Use now** on the hotspot, or
   - on the keychain: tap **D10** (status card), then **D7** — each press cycles
     Automatic → first saved network → next saved network → … → Automatic, and the card shows the result.

   A network you pick stays chosen until you pick **Automatic** again. If it disappears, the keychain
   falls back to another saved network within ~7 s, checks once a minute (never while recording),
   and moves back as soon as your choice is in range again. It finds the phone brain by itself:
   UDP discovery, then the hotspot gateway (that's the phone), then the last brain that worked.

At home the keychain uses the home Wi-Fi and still talks to the phone brain. The laptop server
(`phone_server/`) is optional now, for development or as a backup brain. If both run, the keychain
stays with whichever one it's connected to. (`phone_server/termux_setup.sh` remains as an
alternative way to run the Python server on Android, but it isn't needed.)

## Music mode (now playing from the phone)

The keychain can act as a remote and display for whatever music app is playing on the phone
(Meld, YouTube Music, Spotify, JioSaavn, …).

1. App → Device → **Keychain mode** → **Music**. Or on the keychain: tap **D10** (status card), then
   **D6**. The same switch goes back to the AI assistant.
2. The first time, tap **Allow music access** on the Music card. Android calls this "Notification
   access". The app uses it only to read the now-playing info; it doesn't read your notifications.

On the keychain: **D6** = previous, **D7** = play/pause, **D10** = next, **hold D10** = status card.

How the OLED music screen works:
- **Cover:** the phone turns the album cover into a 64×64 black-and-white image using Atkinson
  dithering (the classic 1-bit Mac look), which stays clean on the OLED.
- **Song change:** a CRT-style scan beam sweeps the new cover in over the old one, and the title and
  artist type out.
- **No cover:** a spinning record is shown instead.
- **Right side:** an LED equaliser (an animation, not the real audio), a segmented progress bar,
  and elapsed / remaining time that blinks while paused.
- **Buttons:** the matching icon flashes when you press a button.

Protocol: the phone sends `NP:<playing>|<pos ms>|<dur ms>|<app>|<title>|<artist>` (`NP:` alone =
nothing playing) and a binary `0x03` + 512-byte cover (`0x03` alone = no cover). The keychain sends
`MEDIA:PREV|TOGGLE|NEXT` and `MODE:SET:ai|music`.

## Phone actions from AI Chat

Calling:
- Only people on your **call list** can be called (app → Settings → Phone actions → **+ Add from
  contacts**, or type a number). An empty list means calling is off.
- Give each person a **nickname** for how you say it ("Aai, Mummy"). The list is given to the speech
  recogniser and the AI as hints, so "Chino" resolves to "Chinmay" if he's on your list. Lookup is
  instant because it never searches the whole contact book.
- Say **"Call Rahul"**, **"Mummy ko call karo"** or **"आईला फोन लाव"** in AI Chat. Spelling variants
  work ("Rahool" = Rahul, "Aai" = आई).
- The keychain shows **CALL? name / number**: **D7** calls, **D6** shows the next match, **D10** cancels.
  Nothing is dialled before D7, and the card gives up after 25 s.
- If you type the request in the app instead, the phone's dialer opens with the number filled in.

Notifications:
- Ask **"Any new messages?"** or **"What did Priya send on WhatsApp?"** for a short summary on screen.
- **Pop-ups:** new messages, ringing calls and missed calls appear as a card on the keychain. The first
  button press closes the card. Your own calls in progress don't pop up.

Setup: app → Settings → **Phone actions**.
1. Tap **Allow calls & contacts** and accept Android's prompt, then add people to the **call list**.
2. Switch on **AI Chat can read my notifications** and/or **Pop up new notifications**.
3. Choose which apps can pop up. Messaging and call apps are on by default.

Notifications use the notification access already given for music mode. They are kept in the phone's
memory only; they go to the AI only when you ask about them.

How it works: the chat prompt lets the AI answer with one line of JSON
(`{"action":"call","who":"Rahul","alt":[...]}` or `{"action":"notifications","about":"Priya"}`) instead
of text. In the chat memory the AI sees later, phone turns are kept as that JSON, and "Calling…"
outcomes are left out. Otherwise it learns to reply "Calling X…" in text and nothing is dialled.
Protocol additions:
- `CHOICE:<id>|CALL|<name>~<number>|…`: the keychain answers `CHOICE:<id>:<index>` or `CHOICE:<id>:X`.
- `NOTIF:<app>|<title>|<text>`

## Power: BOOT button, auto-off and the battery

**Why it used to die and only come back on the cable:** the keychain was always fully on (Wi-Fi, CPU,
animated screen, mic), so the 600 mAh LiPo ran flat in hours. Small LiPo cells have a protection
circuit that cuts the output at about 2.5–3.0 V and stays cut until a charger voltage appears. RESET
and BOOT can't do anything without power; plugging USB in powers the board and releases the cut-off.

The BOOT button on the XIAO (GPIO 9):

| BOOT | What happens |
|---|---|
| Tap | screen off. Wi-Fi stays connected, and any button wakes it instantly. |
| Hold 2 s | power off: old-TV switch-off effect, then Wi-Fi, mic and screen stop and the chip sleeps. During a meeting, the notes are written from what was recorded. |
| Hold 1 s while off | power on (clean restart). A short bump is ignored. RESET also switches it on. |

Automatic (times in `config.h`):
- The screen goes dark after **12 min** untouched.
- It switches off after **30 min** untouched, with a 15 s warning.
- Neither happens while recording, waiting for an answer, or playing music in music mode.

Limits and upgrades:
- **"Off" is light sleep, not zero.** The ESP32-C3 can only wake from deep sleep on GPIO 0–5, and BOOT
  is GPIO 9. Light sleep lasts weeks rather than hours. For a true zero, put a small slide switch in
  the battery's + wire.
- **Battery gauge:** solder 2× 220k from BAT+ → A0 → GND and set `PIN_BATTERY` to `A0` in
  `config.h`. The status card then shows %, and the keychain switches itself off below 3.45 V, before
  the cell's protection trips (gentler on the battery). This is written but untested until the
  resistors are fitted.

## 3. Keychain firmware

Wiring is unchanged:

| Part | XIAO pin |
|---|---|
| INMP441 SCK / WS / SD | D1 / D2 / D3 (L/R → GND) |
| OLED SDA / SCL | D4 / D5 |
| Talk / Save / Next buttons | D6 / D7 / D10 (other leg → GND) |

Edit `arduino/ai_keychain_note_taker/config.h` (Wi-Fi name and password, and the first-guess
server IP), then:

```bash
./bin/arduino-cli compile -b esp32:esp32:XIAO_ESP32C3:PartitionScheme=huge_app arduino/ai_keychain_note_taker
```

```bash
./bin/arduino-cli upload  -b esp32:esp32:XIAO_ESP32C3:PartitionScheme=huge_app -p /dev/ttyACM0 arduino/ai_keychain_note_taker
```

Libraries: Adafruit SH110X, Adafruit GFX, FluxGarage RoboEyes, WebSockets (Links2004).
In the Arduino IDE choose *Tools → Partition Scheme → Huge APP*.

Wi-Fi networks (up to 5) and the last working server are saved in flash. Manage networks from
the app (Settings → Keychain Wi-Fi) or over USB serial (`WIFI ssid|password`, `WIFI-DEL ssid`,
`WIFI-LIST`, `RESCAN`, `SERVER 192.168.43.1`). If the saved server is unreachable, the keychain
finds it by itself within a few seconds.

| Module | Job |
|---|---|
| `config.h` | everything you might want to change |
| `buttons.h` | debounced tap/hold detection plus remote presses from the app |
| `audio.*` | I2S mic task: continuous capture, DC removal, gain, live level |
| `net.*` | Wi-Fi (multiple networks) and WebSocket task, outgoing/incoming queues, server discovery, OLED mirror |
| `ui.*` | SH1106 OLED: RoboEyes animation and widgets through one frame hook |
| `app.*` | the state machine: buttons × screens × server messages × timers |

## 4. Buttons

Tap = shorter than 0.8 s. Hold = 0.8 s or longer. While you hold a button, a progress bar
on the OLED shows what will happen.

| Screen | D6 (Talk) | D7 (Save) | D10 (Next) |
|---|---|---|---|
| **Home (eyes)** | start recording a meeting | open AI Chat | tap: status card · hold: next mood (keep holding to cycle) |
| **Meeting recording** | tap: pause / resume · hold: finish and write notes | — | hold 3 s: discard |
| **Writing notes / thinking** | — | — | cancel |
| **Notes summary** | record another meeting | — | tap: next page · hold: close |
| **AI Chat** | new topic | hold to talk, release to send | tap: next page · hold: exit |
| **Music (music mode)** | previous track | play / pause | tap: next track · hold: status card |
| **Status card** | switch AI assistant ↔ music mode | switch Wi-Fi (Automatic → each saved network) | back |
| **Sleep** | any button → wake | | |
| **Call card (CALL?)** | next match | call | cancel |
| **Any screen: BOOT** | tap: screen off / on · hold 2 s: power off · hold 1 s when off: power on | | |

Moods: Neutral, Happy, Curious, Annoyed, Sad, Sleepy.

## Recording quality: open rooms and outdoors

**Why notes failed in open spaces:** the phone decided what was speech with two fixed rules. Speech had to
be louder than −49 dBFS and swing 16 dB between syllables and pauses. A normal voice at 1 m in the open
arrives at about −54 dBFS (INMP441: −26 dBFS at 94 dB SPL, keychain gain ×2; there are no walls to
reflect it), so it counted as silence. Wind and traffic rumble also raised the measured "room" level and
hid the rest.

**What the phone does now (app 2.6):**
- A 120 Hz high-pass filter removes wind and rumble before anything else.
- The fixed loudness floor is gone: speech only has to be 9 dB above the room's own noise (the mic's own
  hiss sits at about −81 dBFS).
- Faint pieces go to the AI's "is this clear speech?" check instead of the bin.
- Quiet audio is boosted up to ×100 (was ×24) before speech-to-text.

**Short chat messages (app 2.6.1):**
- AI Chat is push-to-talk, and a 1–2 s message has no pause to measure the background from. If no piece
  got through but something was louder than the mic's own hiss, the whole message gets one careful try
  (the clarity check still rejects noise).
- Speech-to-text hints in chat are only your call-list names. A hint that listed commands ("call …") was
  tested and dropped, because it made the model invent "call" in Hindi and Marathi sentences.
- Lab result for English chat: 90 → 93% of words right at 1 m, and 50 → 89% at 2 m. "Call Ashwin" is
  heard correctly at 1–2 m in a quiet room and in wind.

**The assistant is called Mimo.** The name appears on the keychain's chat screens ("MIMO #2", "Mimo is
thinking", "REC MIMO") and in the app ("Chat with Mimo"), and the AI introduces itself by it. Change it
in Settings → AI settings → Assistant name (max 12 letters).

### Measure it: the Mic test (app → Diagnose)
1. Pick a sentence and tap **Start**. Hold **D7** on the keychain and read it out. Nothing is saved as notes
   or chat.
2. You get **% of words heard right**, plus your voice level, the background level, how far apart they are
   (signal-to-noise), wind/rumble share, clipping and how much of the audio arrived over Wi-Fi.
3. Repeat at **30 cm, 1 m and 2 m**, indoors and outdoors. Type the place in the label box; the results list
   keeps the last 20 for comparison.
4. Every normal recording also gets this report in the **Microphone** card (with tips), and
   `GET /api/audio/raw.wav` returns the untouched audio for deeper analysis.

Rules of thumb: voice ≥ 20 dB above the noise is good, 12–20 fair, below 12 poor. Below about −55 dBFS
the voice is too far away.

### Lab test without playing any sound: `tools/audio_lab.py`
- `lab` places clean sentences at 0.3 / 1 / 2 m (−6 dB per doubling of distance) in four simulated places:
  quiet room, park with wind, street, crowd. It runs them through an exact copy of the phone's segmenter
  and the same speech model, then reports speech kept and words right for each pipeline version.
- The sentences come from the phone's voice engine, written straight to a file and never played
  (`/api/diag/voice.wav`).
- `analyze` measures a real recording.

```bash
python3 tools/audio_lab.py lab --clips DIR --variants current,open+gain --distances 0.3,1,2
```

```bash
curl -o rec.wav http://<phone>:5000/api/audio/raw.wav
```

```bash
python3 tools/audio_lab.py analyze rec.wav --stt
```

Hardware tips for outdoors:
- Point the INMP441's sound hole at the speaker and keep it uncovered.
- A small foam cover over the hole cuts wind noise a lot.
- Within about 1 m works best.
- Hindi and Marathi accuracy is limited by the NVIDIA speech model even from close up; a Gemini key
  (Settings → AI) improves it.

## 5. Diagnostics and tools

```bash
python3 tools/keychain_serial.py STATUS                 # talk to the keychain over USB
```

```bash
python3 tools/keychain_serial.py "BTN D10 tap" --shot info.png   # press a button, save an OLED screenshot
```

```bash
python3 phone_server/tools/device_sim.py --wav some_16k_mono.wav  # full server test without hardware
```

Serial console commands (115200 baud, type `HELP`): `STATUS`, `TEXT:<question>`,
`CHAT:<message>`, `BTN D6|D7|D10 tap|long|down|up`, `MOOD 0-5`, `SHOT`, `WIFI`, `WIFI-DEL`,
`WIFI-LIST`, `RESCAN`, `SERVER`, `REBOOT`.

## 6. What was broken, and the fix

| Symptom | Root cause | Fix |
|---|---|---|
| OLED showed "Here's a thinking process…" instead of an answer | The Nemotron model reasons by default. The reasoning used the whole 256-token budget, `content` came back empty, and the server showed `reasoning_content` | Thinking switched off (`enable_thinking: false`). Answers are clean and ~4× faster (≈0.4 s) |
| Pressing SAVE disconnected the keychain | `last_exchange` assigned inside the handler without `global` raised `UnboundLocalError` and killed the socket | New `hub` keeps the state; notes stored in `notes.json` |
| Keychain kept dropping ("keepalive ping timeout") | Vosk and the HTTP call blocked the asyncio loop for seconds | Blocking work runs in worker threads |
| Garbled transcriptions | Firmware read 256 samples every 20 ms from a 16 kHz stream, so ~20% of the audio was lost. The audio was also quiet (−26 dBFS) with a DC offset | Dedicated mic task drains DMA continuously, removes DC and adds gain. The server normalizes levels |
| D6 started and immediately paused the recording | Start and pause were handled on the same press in the same loop pass | One state machine with edge-based buttons ("the press that started it") |
| D7 in chat sent empty audio ("[no speech detected]") | Entering chat on D7 *press* while D7 was still held started push-to-talk at once | Chat opens on release, talk needs a fresh press, recordings under 0.35 s are dropped |
| Text overwritten by the eyes, "Connected" stuck on screen | Animation and text both drew to the display with flags patched on top | One screen manager. Overlays drawn in a single frame hook |
| Battery always ~93% | Read GPIO1, which the XIAO ESP32C3 doesn't connect to anything | Shown as "no battery sensor" until a divider is wired (see `config.h`) |
| Animation froze while (re)connecting | Blocking WebSocket connect in the main loop | Network runs in its own FreeRTOS task |
| Notes saved into a folder literally called `~` | `NOTES_FILE=~/…` was not expanded | Paths expanded; data in `phone_server/data/` |
| Dashboard "AI chat" never answered | Placeholder `"AI integration coming soon!"` | Real AI chat shared with the keychain |
| Dashboard exposed the API key and a debug shell on the LAN | `debug=True` on `0.0.0.0`, key echoed into the HTML | No debug mode. Key is write-only |

## Notes

- **Speech accuracy.** The small Vosk model (40 MB) is the default on purpose. On recordings
  from this keychain, the larger `en-us-0.22-lgraph` model was no more accurate and about 7×
  slower (≈7 s per 5 s clip), and the Indian-English small model dropped words. Rare names
  (e.g. "Ashwin Benke") are hard for any offline model. The AI is told the text may contain
  recognition errors.
- **Wi-Fi.** The XIAO ESP32C3 only supports 2.4 GHz.
- **Security.** The server has no login. Run it on your own hotspot or home network only.
- The previous code and OpenCode's notes are in `backup/` and `docs/archive/`.
