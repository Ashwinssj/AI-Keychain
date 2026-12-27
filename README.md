# AI Keychain

A keychain-sized AI assistant: a **XIAO ESP32C3** with an INMP441 mic, a 1.3" SH1106
OLED and three buttons. Its "brain" does the speech-to-text and asks the NVIDIA LLM. The brain
runs inside the **AI Keychain Android app** on your phone (works anywhere over the phone's
hotspot), or optionally as a Python server on a laptop. The same mobile UI lets you watch,
control and diagnose the keychain.

- **AI Notes (D6) = meeting recorder.** Press D6 and let the meeting run (up to 3 hours, tap D6 to
  pause/resume). The sound is stored on the phone as it arrives and written down in the background, with
  the words appearing on the OLED and in the app a little later. Hold D6 to finish: the AI writes the
  notes (title, summary, key points, decisions, action items) and saves them with the full transcript.
  You can use the keychain for something else meanwhile; the notes pop up when they are ready. How it
  works: [Meetings](#meetings-from-the-microphone-to-the-notes).
- **AI Chat (D7) = a normal conversation.** Hold D7 while you talk, release to send. Same conversation
  as the app's Chat tab.
- **Languages.** Speech from the keychain's own mic is recognised by Google's speech model when a Google
  key is set (Settings → AI settings; a free one will do), otherwise by NVIDIA's `nemotron-3-nano-omni`.
  NVIDIA's is made for English: Hindi comes out right only close to the mic, and Marathi is unreliable. **For
  meetings in Hindi or Marathi, add a Google key.** What the speech model wasn't sure of is marked `(?)`.
  For English meetings, setting the language to English avoids stray Devanagari words.
- **Screen only, no sound.** Notes and replies are shown on the phone screen and (romanized) on the
  OLED. Nothing is ever played on the phone's or laptop's speaker.
- **Pause detection.** The room's noise floor is the quietest 15 % of the last 3 s, so the gaps
  between sentences are found even with a fan or traffic in the background.
- **Link drops.** If Wi-Fi drops during a meeting the keychain keeps the meeting open, rejoins (about
  7 s), and the phone continues the same recording. Words spoken while the link is down are lost. If the
  keychain doesn't come back, the notes are written from what was recorded and say from when on it is missing.
- **Noise protection.** Only sound with speech-like loudness swings is transcribed, and every answer of the
  speech model is checked for getting stuck ("yes yes yes yes …") and for invented sentences. In the AI chat,
  unclear audio gives "Couldn't hear - speak closer" instead of made-up text.
- **Eyes**: animated robot eyes are the home screen and react to what happens.
- **Clock**: a full-screen clock with weekday and date. Press D10 for the status card, D10 again for the
  clock. It follows the phone's time zone and 12/24-hour setting.
- **Claude** (optional): the Claude Code sessions on your laptop. Open one on the keychain, speak a command, check your
  words, send them; a short answer comes back on the OLED, the full one in the app. It needs a small helper on the
  laptop: [laptop_helper/README.md](laptop_helper/README.md).

The Android app in `android_app/` is the full version. The Python server in `phone_server/` (laptop) has the same
screens, notes and chat, but still the simple recorder of before: nothing below about [Meetings](#meetings-from-the-microphone-to-the-notes)
applies to it. Check either one without the keychain:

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
| **Notes** | What is being recorded or written down right now, and every saved note with its transcript: search, copy, **Transcribe again**, delete, export. Paste or type text to turn it into notes |
| **Chat** | The shared AI Chat conversation (🔑 keychain / 📱 phone). Replies can also appear on the keychain. **New topic** resets context |
| **Claude** | Only on the phone itself, and only when it is paired with the [laptop helper](laptop_helper/README.md): the full answers to what you told Claude from the keychain, and the newest sessions |
| **Diagnose** | One-tap system check: server, API key, speech model, keychain link, round-trip latency, AI answer time. Microphone report and playback of the last recording. Send a test question through the keychain. Live log of the whole system |
| **Settings** | Server addresses, API key (write-only, never shown back), model, button guide |

### Android app: the phone is the brain

`android_app/` is the **AI Keychain** app (installed on the Infinix). It contains the whole
server: offline speech recognition (Vosk, model bundled), the NVIDIA AI, notes, chat, the keychain
WebSocket, discovery, and the same mobile UI. A foreground service keeps it running with the
screen off (notification "AI Keychain brain is on"). **No laptop and no Termux are needed.**

- On first start it asks to ignore battery optimisation. Allow it, so Android doesn't stop the brain.
- **Infinix, Tecno and itel phones need one more switch:** Phone Master → **App Launch** → **AI Keychain** on. These
  phones end running apps soon after the screen goes dark, and without this switch they refuse every restart
  (`AutoStart Limit` in the phone's log). The keychain then finds no phone until somebody opens the app. The app notices
  it afterwards and shows a card on the Device tab with a button that opens the list.
- With that switch on, the app comes back by itself when the phone ends it, and a meeting goes on in the same recording:
  the keychain waits 100 seconds for the phone.
- **Lock the app on these phones as well:** open the recent apps, tap the name **AI Keychain** above its picture →
  **Lock**. A small padlock on the icon shows that it worked. Otherwise the phone's memory cleaner (it looks around once
  a minute) ends the app again and again as soon as it has run for five minutes, and a running recording loses about 3
  seconds each time. The app shows a card for this too when it happens twice within a day.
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
- Neither happens while recording, waiting for an answer, or playing music in music mode. "Untouched" counts from
  the end of the meeting or the music, not from the last press before it.
- Music only counts while the phone is connected and says that it plays. When the phone leaves during a song, or its
  player doesn't react to a press on play, the keychain rests like any other unused one.
- A meeting that stays paused for **2 hours** was forgotten: it is finished and the notes are written.
- A notification lights a dark screen for 6 s, also one that was turned off with BOOT.

**If it cannot start** (ESP-IDF firmware). The screen keeps its last picture while the chip restarts, so a
keychain that fails again and again looks frozen on "Starting". It notices that now:

| What goes wrong | What it does |
|---|---|
| The voltage collapses when the radio starts (tired or empty battery) | Starts again with a gentler radio. After the third time in a row: "Battery low – Please charge me", then off. On a computer's USB port it starts anyway. |
| It crashes or hangs | Restarts by itself, after a hang within 15 s. After three crashes in a row it waits 15 s, then 30, 60 and 120 s, and switches off after the seventh. |
| BOOT is still held from switching on | "Let go of BOOT"; the radio starts only then. |
| It takes long to start (no Wi-Fi: 15 s) | BOOT works meanwhile: hold it for 2 s to switch off. |

- During such a wait, any button except BOOT means "go on now".
- A start counts as good after one minute.
- Why it started and what the last crash was: `BOOTINFO` on the console. The phone gets it with every connection.
- **A frozen picture that ignores every button** means the chip is in its flashing mode: BOOT was down at the
  moment the power came back. Press RESET alone. No firmware can prevent this one, so don't hold BOOT while you
  press RESET or plug in the battery.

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

The firmware exists in two builds that behave the same:

| Build | Folder | Version | For |
|---|---|---|---|
| **Native ESP-IDF** | `firmware_idf/` | 3.x | the keychain |
| Arduino | `arduino/ai_keychain_note_taker/` | 2.x | the way back |

Both compile the same `config.h`, `buttons.h`, `app.*`, `ui.*`, `claude.*` and `wallclock.*` from the Arduino folder: what
buttons and messages do, every screen, the clock. Below that the ESP-IDF build has its own native parts.

Edit `arduino/ai_keychain_note_taker/config.h` (Wi-Fi name and password, and the first-guess
server IP), then build and flash with ESP-IDF v5.5 (installed in `~/esp/esp-idf`):

```bash
. ~/esp/esp-idf/export.sh && idf.py -C firmware_idf build
```

```bash
. ~/esp/esp-idf/export.sh && idf.py -C firmware_idf -p /dev/ttyACM0 flash
```

Saved Wi-Fi networks and settings survive, in both directions. After changing `sdkconfig.defaults`, delete
`firmware_idf/sdkconfig` before building.

**Back to the Arduino build:**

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

Shared and Arduino files (`arduino/ai_keychain_note_taker/`):

| Module | Job |
|---|---|
| `config.h` | everything you might want to change |
| `buttons.h` | debounced tap/hold detection plus remote presses from the app |
| `audio.*` | I2S mic task: continuous capture, DC removal, gain, live level |
| `net.*` | Wi-Fi (multiple networks) and WebSocket task, outgoing/incoming queues, server discovery, OLED mirror |
| `ui.*` | SH1106 OLED: RoboEyes animation and widgets through one frame hook |
| `app.*` | the state machine: buttons × screens × server messages × timers |
| `wallclock.*` | time and time zone from the phone, else from the internet |
| `claude.*` | the Claude pages: the sealed channel to the laptop helper, the sessions, the command waiting for D7 |

Native files (`firmware_idf/`):

| Module | Job |
|---|---|
| `main/main.cpp` | start-up order, main loop, extra console commands |
| `main/audio.cpp`, `net.cpp`, `power.cpp` | the ESP-IDF versions of the Arduino files with the same names |
| `main/boot_guard.*` | failed starts, crash reports (see Power) |
| `main/supervisor.*`, `settings.*` | watchdog over the main, microphone and network tasks; saved settings |
| `components/link` | Wi-Fi station, WebSocket client, no waiting without a limit |
| `components/display` | SH1106 driver: sends only what changed, asks the panel twice a second whether it still runs, sets it up again if not |
| `components/arduino_compat` | the small part of the Arduino language the shared files use (`String`, `millis`…) |
| `test_host/<name>/run.sh` | eight tests on the computer, no keychain needed: buttons, screens and rest times, switching on and off (both builds), network, display, clock, microphone… |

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
| **Status card** | switch AI assistant ↔ music mode | switch Wi-Fi (Automatic → each saved network) | clock |
| **Clock** | any button → back (with a paired laptop, D10 → Claude) | | |
| **Claude: the sessions** | previous | open | tap: next · hold: eyes |
| **Claude: one session** | tap: last answer, next page · hold: stop | hold to talk | tap: back · hold: eyes |
| **Claude: your words** | turn the page | next page; when all were shown: **send** | don't send |
| **Sleep** | any button → wake | | |
| **Call card (CALL?)** | next match | call | cancel |
| **Any screen: BOOT** | tap: screen off / on · hold 2 s: power off · hold 1 s when off: power on | | |

Moods: Neutral, Happy, Curious, Annoyed, Sad, Sleepy.

**The clock** gets the time and the time zone from the phone at every connection and once an hour, so it moves
with you. Without the phone it asks an internet time server and keeps the last time zone (India until a phone
says otherwise). After being switched off it runs on by itself and shows `~` in front of the time until it has
been confirmed.

## Meetings: from the microphone to the notes

What happens on the phone (app 2.7) while a meeting runs, and why nothing gets lost on the way:

1. **Stored first.** Every bit of sound is written to `audio.wav` the moment it arrives. Everything after this step
   works from that file, so a slow internet, a full request limit, an app that was ended or a flat battery cost time,
   not words.
2. **Cut at quiet moments** into parts of 15 to 28 seconds. Each part has its time in the transcript (`[12:40] …`).
3. **Written down in the background**, also when you already use the keychain for something else. "Busy" or "no
   internet" means wait and try again; the Notes tab says what it is waiting for.
4. **Checked.** An answer that got stuck in one word, stops early, leaves out a passage or has far fewer words than
   somebody spoke is asked for again, in smaller parts or from the other service. With the NVIDIA model every part is
   written down twice: words that were really said come out the same again, invented ones don't. What isn't sure is
   marked `(?)`, and the note tells how much was understood.
5. **Notes.** The AI gets the whole transcript (a long one in sections first) and writes title, summary, key points,
   decisions and action items. They are in English as a rule, also for a mixed meeting; for notes in Hindi or Marathi
   choose that language in the settings.

- The recordings of the last 20 meetings stay on the phone (at most 1 GB, about 9 hours). **Transcribe again** on a
  note does it all once more, for example after adding a Google key. Notes that were better before are kept.
- Thrown away without a note: less than 5 seconds, or less than a minute in which nobody spoke.
- **Google key** (Settings → AI settings, from https://aistudio.google.com/apikey): the free plan allows about 300
  requests a day, enough for three meetings of three hours. When they are used up, NVIDIA's model takes over until
  the next day. With a free key Google may use the recordings to improve its products, and people may review them;
  with a paid key (about $0.20 per hour of meeting) it doesn't.
- How well it understands depends most on the distance. Measured with a made-up 5-minute meeting in three languages
  and NVIDIA's model: 97 % of the English words right, 77 % of the Hindi and 59 % of the Marathi ones around a table;
  88, 44 and 31 % with everybody further away.

### Meeting test without playing any sound: `tools/meeting_lab.py`

It builds a meeting out of single sentences (invented people and numbers, English, Hindi and Marathi mixed, at
different distances, with echo and noise), sends it to the phone the way the keychain does, and counts how many words
come out right. The phone treats it as a test: no note, and the real keychain isn't touched.

```bash
python3 tools/meeting_lab.py voices --clips DIR
```

```bash
python3 tools/meeting_lab.py build --clips DIR --minutes 20 --out meeting.wav
```

```bash
python3 tools/meeting_lab.py play meeting.wav --speed 20 --drop 300:20 --pause 600:10 --delete
```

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
- Hindi and Marathi accuracy is limited by the NVIDIA speech model even from close up. A Google key helps
  (see [Meetings](#meetings-from-the-microphone-to-the-notes)).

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
`WIFI-LIST`, `RESCAN`, `SERVER`, `CLOCK`, `CLAUDE`, `CLAUDE-KEY`, `POWEROFF`, `REBOOT`. Only in the ESP-IDF build: `BOOTINFO`, `TASKS`
(stack room), `POWEROFF <seconds>` (comes back by itself), `TEST …` (provokes crashes, hangs and voltage dips).

### Keychain test bench: `tools/keychain_bench.py`
It plays the phone for the real keychain (USB cable, same Wi-Fi) and walks it through every screen and feature,
the same way each time: what it sends, how fast, and the exact picture on the OLED. No sound, no calls, no notes. What
the microphone hears meanwhile is measured and thrown away (`--keep-audio` keeps it).

```bash
python3 tools/keychain_bench.py run --out backup/keychain-bench/new --long
```

```bash
python3 tools/keychain_bench.py compare backup/keychain-bench/arduino_2.9.1 backup/keychain-bench/new
```

- `run --rounds 10`: the same again and again, looking for lost memory.
- `guard`: switching off and on, crashes, hangs, an empty battery, a crawling network.
- `starts --count 60`: restarts it many times: an orderly restart, a hard reset, a crash, in turns. Every start must
  reach the phone.
- `idle`: half an hour untouched (doze, dark screen, automatic off).
- `claude`: the Claude pages with the laptop helper, in throwaway sessions and without asking Claude's servers.
- `phone`: points the keychain back at the phone (its app must be running). The other commands put back the address
  that was set before.

## 6. What was broken, and the fix

| Symptom | Root cause | Fix |
|---|---|---|
| OLED showed "Here's a thinking process…" instead of an answer | The Nemotron model reasons by default. The reasoning used the whole 256-token budget, `content` came back empty, and the server showed `reasoning_content` | Thinking switched off (`enable_thinking: false`). Answers are clean and ~4× faster (≈0.4 s) |
| Pressing SAVE disconnected the keychain | `last_exchange` assigned inside the handler without `global` raised `UnboundLocalError` and killed the socket | New `hub` keeps the state; notes stored in `notes.json` |
| Keychain kept dropping ("keepalive ping timeout") | Vosk and the HTTP call blocked the asyncio loop for seconds | Blocking work runs in worker threads |
| Garbled transcriptions | Firmware read 256 samples every 20 ms from a 16 kHz stream, so ~20% of the audio was lost. The audio was also quiet (−26 dBFS) with a DC offset | Dedicated mic task drains DMA continuously, removes DC and adds gain. The server normalizes levels |
| Of a 22-minute meeting only 90 seconds were in the notes | The recorder kept the sound in memory and stopped at 90 s; a new recording, a question or a cancelled wait threw the rest away | The sound goes to a file as it arrives, for up to 3 hours, and everything else works from that file, also after a restart |
| "hi hi hi hi", one word 145 times | NVIDIA's speech model gets stuck on Hindi and Marathi from a distance, and each part got the text before it as a hint, so it copied the repeats | No hint any more; a check for repeats; every part is written down twice and compared; Google's speech model if a key is set |
| Notes with sentences nobody said, or in the wrong language | A failed or empty answer went to the offline English model, which makes English words out of anything; sample sentences of the instruction leaked into the text | A failed part is tried again later instead; no sample sentences; parts that aren't sure are marked `(?)` |
| Program code `{"title": …` as a note | The answer was cut off at its length limit and stored as it was | More room, long meetings in sections, cut answers are repaired or asked for again; old notes of this kind are shown properly |
| With a dark screen the phone could fall asleep in the middle of a meeting, or before its notes were written | Infinix phones (XOS) take away every "stay awake" lock older than ten seconds when the screen goes dark, except the ones for audio. After two minutes in the dark they also hold back the alarms of apps, so the app's watchdog could not look in | While there is something to record or to write down, the app holds a lock for audio, a minute or two at a time. Behind every alarm of the watchdog there is a job, which the phone does not hold back. `phone_slept_s` in `/api/meetings/<id>` shows how long the phone slept during a meeting |
| The app opened without buttons that work, or with empty lists | Right after a start the page came out of the browser's cache before the brain answered, and got the page itself instead of its script | The app opens the page when the brain answers; page and script are cached together; what could not be loaded is loaded as soon as the brain is there |
| D6 started and immediately paused the recording | Start and pause were handled on the same press in the same loop pass | One state machine with edge-based buttons ("the press that started it") |
| D7 in chat sent empty audio ("[no speech detected]") | Entering chat on D7 *press* while D7 was still held started push-to-talk at once | Chat opens on release, talk needs a fresh press, recordings under 0.35 s are dropped |
| Text overwritten by the eyes, "Connected" stuck on screen | Animation and text both drew to the display with flags patched on top | One screen manager. Overlays drawn in a single frame hook |
| After lying unused, the keychain sat on "Starting" and BOOT did nothing | Several faults look the same: the battery collapsed each time the radio started, so it restarted for ever; switching on waited without limit for BOOT to be released; BOOT held too long switched it off again; BOOT down during a full power loss puts the chip into its flashing mode | Failed starts are counted and end with "Battery low" and off; the wait has a limit; a press from switching on is ignored; the radio starts only when BOOT is up |
| Left alone with the phone gone, it stayed on until the battery was empty | Things that count as "in use" and never ended: a song that was playing when the phone left, a press on play that the phone's player ignored, a meeting paused and forgotten | Music counts only while the phone is there and says that it plays; a pause ends after 2 hours |
| Notifications on a dark screen only lit it up for a moment | Their age was computed against an older clock reading, and after 12 untouched minutes the screen went dark again at once. After a tap on BOOT they left it lit for minutes | Drawn with the current time; the screen stays on while one is showing and is dark again after it |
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
