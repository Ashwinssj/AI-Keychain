# AI Keychain Note Taker — Complete Button Mapping

## OLED Display States

| State | What You See | When It Shows |
|-------|-------------|---------------|
| **Idle (Animated Eyes)** | Blinking cartoon eyes that look around, change moods | After 10 seconds of no button press |
| **Ready** | "Ready. Click Talk" | Fresh boot, or after idle exit |
| **Recording** | "Recording..." | Talk button clicked once |
| **Sending** | "Sending..." | Talk button clicked again to send audio |
| **Waiting for Reply** | "Waiting for reply..." | After sending, phone processing |
| **Showing Reply** | "Reply:" + answer text scrolling | LLM response received |
| **Saved** | "Saved!" | Save button pressed during reply |
| **Cleared** | "Cleared" | Next button long-press during reply |
| **Battery** | "Battery: XX%" + voltage | Next button long-press (not in reply mode) |
| **Error** | "[error] ..." | Something went wrong |

---

## Button Mapping — By Mode

### IDLE MODE (Animated Eyes Showing)

After 10 seconds of no activity, the OLED shows animated eyes. The eyes blink, look around, and change moods. You can interact with them:

| Button | Action | Result |
|--------|--------|--------|
| **Talk** | Click once | Immediately exits idle + starts recording (OLED: "Recording...") |
| **Save** | Click once | Shows battery percentage for 3 seconds, then exits idle |
| **Next** | Click once | Cycles eye mood: Normal → Happy → Surprised → Sleepy → Normal |
| **Next** | Long press (800ms) | Toggles Sleepy mode on/off |
| **Any** | (automatic) | After 10s idle, eyes appear automatically |

**Idle Eye Moods:**
- **Normal**: Regular blinking eyes, look around
- **Happy**: Sparkles in eyes, happier expression
- **Surprised**: Wider, bigger eyes
- **Sleepy**: Half-closed eyelids, slower blinking

---

### NOTE TAKER MODE (Normal Operation)

When not idle, here's what each button does:

#### Talk Button (D6)

| Situation | Click Action | Result |
|-----------|-------------|--------|
| Ready / Idle exit | Click once | Starts recording → OLED: "Recording..." |
| Recording | Click once | Stops recording → sends audio → OLED: "Sending..." |
| Waiting for Reply | Click once | (Ignored — wait for reply) |
| Showing Reply | Click once | (Ignored — reply scrolling) |

#### Save Button (D7)

| Situation | Click Action | Result |
|-----------|-------------|--------|
| Ready / Idle | Click once | Shows battery % (3 seconds) |
| Recording | Click once | (Ignored — finish recording first) |
| Showing Reply | Click once | Saves question + answer to notes file → OLED: "Saved!" |
| Battery showing | Click once | (Battery timer continues) |

#### Next / Clear Button (D10)

| Situation | Click Action | Result |
|-----------|-------------|--------|
| Ready / Idle | Long press (800ms+) | Shows battery percentage |
| Showing Reply | Click once (short) | Scrolls reply text down |
| Showing Reply | Long press (800ms+) | Clears the reply → OLED: "Cleared!" |
| Not showing reply | Long press (800ms+) | Shows battery percentage |

---

## Complete Button Summary Table

| Button | Short Click | Long Press (800ms+) |
|--------|-------------|---------------------|
| **Talk (D6)** | Toggle recording on/off | (Same as short click — toggle) |
| **Save (D7)** | Save reply as note (when reply showing) / Show battery (when idle) | (Same as short click) |
| **Next (D10)** | Scroll reply / Cycle eye mood (idle) | Clear reply / Show battery (idle) |

---

## Battery Monitoring

**How to check battery:**
- Long press **Next (D10)** when NOT showing a reply
- Click **Save (D7)** when NOT showing a reply
- Battery shows as: `Battery: XX%` + voltage (e.g., "3.85 V")
- Display stays for 3 seconds, then returns to previous screen

**Battery Calculation:**
- Uses the XIAO ESP32C3's built-in ADC on GPIO1 (VBAT pin)
- Voltage divider: 100k/100k (2x multiplier)
- Empty: 3.0V | Full: 4.2V
- Percentage = linear interpolation between 3.0V and 4.2V

---

## Example Usage Session

1. **Boot up** → OLED shows "Ready. Click Talk"
2. **Wait 10 seconds** → Animated eyes appear (idle mode)
3. **Click Next once** → Eyes change mood (Normal → Happy)
4. **Click Next again** → Eyes change mood (Happy → Surprised)
5. **Long press Next** → Eyes toggle Sleepy mode
6. **Click Save** → Battery % shows for 3 seconds
7. **Click Talk** → Recording starts immediately (skips "Ready" screen)
8. **Speak into mic**
9. **Click Talk again** → Audio sent, waiting for reply
10. **Reply appears** → Scrolls on OLED
11. **Click Save** → Q+A saved to notes file (`~/keychain_notes.txt`)
12. **Long press Next** → Reply cleared
13. **Wait 10 seconds** → Animated eyes return

---

## Hardware Pin Map

| Part | XIAO Pin | GPIO | Function |
|------|----------|------|----------|
| Talk Button | D6 | GPIO21 | Record toggle / Start recording (idle) |
| Save Button | D7 | GPIO20 | Save note / Show battery |
| Next Button | D10 | GPIO10 | Scroll reply / Cycle mood / Battery |
| INMP441 SCK | D1 | GPIO3 | I2S bit clock |
| INMP441 WS | D2 | GPIO4 | I2S word select |
| INMP441 SD | D3 | GPIO5 | I2S data out |
| OLED SDA | D4 | GPIO6 | I2C data |
| OLED SCL | D5 | GPIO7 | I2C clock |
| Battery ADC | GPIO1 | ADC1_CH0 | Battery voltage reading |
| Battery | BAT+/BAT- | — | LiPo 3.7V 600mAh |

---

## Files

```
/home/karan/ardino/arduino/ai_keychain_note_taker/ai_keychain_note_taker.ino    Firmware
/home/karan/ardino/phone_server/note_taker_server.py                           Phone server (Termux)
/home/karan/ardino/phone_server/web_app.py                                     Web dashboard (localhost:5000)
/home/karan/ardino/phone_server/.env                                           Configuration (API keys, model)
/home/karan/ardino/BUTTON_MAPPING.md                                           This file
```
