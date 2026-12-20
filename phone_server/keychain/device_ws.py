"""WebSocket protocol spoken by the keychain (path "/" or "/device").

Keychain -> server
  binary  0x01 + PCM16LE mono 16 kHz       audio while recording (16 ms chunks)
  binary  0x02 + 1024 bytes                 OLED framebuffer (live mirror)
  HELLO {json} / STAT {json}                identity, then status every 2 s
  REC:START:NOTE | REC:START:CHAT           NOTE = record a meeting, CHAT = one chat turn
  REC:CONTINUE:NOTE                         the link dropped mid-meeting and is back: carry on
  REC:PAUSE | REC:RESUME | REC:END | REC:CANCEL | CANCEL
  ASK:NOTE:<text> | ASK:CHAT:<text>         typed text (serial console)
  SAVE | CLEAR | CHAT:RESET
  WIFI:NETS [..] | WIFI:INFO {seen, fail}   saved networks, scan results, last join failure
  EVT <text> | PING

Server -> keychain
  WELCOME {json}  LANG:<en|hi|mr>  STAGE:<transcribing|thinking|notes>
  PARTIAL:<words so far>  HEARD:<text>
  REPLY:NOTE:<text>  REPLY:CHAT:<text>  PUSH:CHAT:<text>  ERR:<text>
  SAVED  SAVE_FAIL:<why>  CLEARED  CHAT_RESET  PONG
  BTN:<D6|D7|D10>:<tap|long|vlong|down|up>  MOOD:<0-5>  MIRROR:<0|1>
  WIFI:ADD:<ssid>\\t<password>  WIFI:DEL:<ssid>  WIFI:LIST
"""

from __future__ import annotations

import json
import time

from . import __version__
from .config import CONFIG
from .hub import HUB, Recording

AUDIO = 0x01
FRAME = 0x02


async def device_handler(ws) -> None:
    hub = HUB
    peer = ws.remote_address[0] if ws.remote_address else "?"
    if hub.device is not None and hub.device is not ws:
        hub.log("keychain", "new connection replaces the previous one", "warn")
        hub.spawn(hub.device.close())          # don't await: a half-dead socket can take seconds
    hub.device = ws
    local = ws.local_address[0] if ws.local_address else ""
    hub.set_device_info(connected=True, ip=peer, server_ip=local, connected_at=time.time())
    hub.log("keychain", f"connected from {peer}")
    await ws.send("WELCOME " + json.dumps({"server": __version__, "time": int(time.time())}))
    await ws.send("LANG:" + ("en" if CONFIG.language == "auto" else CONFIG.language))
    await hub.update_mirror()

    rec: Recording | None = None

    try:
        async for msg in ws:
            if isinstance(msg, (bytes, bytearray)):
                if not msg:
                    continue
                kind, body = msg[0], bytes(msg[1:])
                if kind == AUDIO:
                    if rec is not None and rec.recording:
                        hub.rec_feed(rec, body)
                    hub.on_audio(body)
                elif kind == FRAME and len(body) == 1024:
                    hub.on_frame(body)
                continue

            text = msg.strip()
            if text.startswith("STAT "):
                try:
                    hub.set_device_info(**json.loads(text[5:]))
                except ValueError:
                    pass
                continue
            if text == "PING":
                await ws.send("PONG")
                continue
            if text.startswith("EVT "):
                hub.log("keychain", text[4:])
                continue
            if text.startswith("WIFI:NETS "):
                try:
                    nets = json.loads(text[10:])
                    hub.set_device_info(nets=nets)
                    hub.log("keychain", f"saved Wi-Fi networks: {', '.join(nets)}")
                except ValueError:
                    pass
                continue
            if text.startswith("WIFI:INFO "):
                try:
                    info = json.loads(text[10:])
                    hub.set_device_info(wifi_seen=info.get("seen") or {}, wifi_fail=info.get("fail", ""),
                                        wifi_prefer=info.get("prefer", ""))
                    if info.get("fail"):
                        hub.log("keychain", f"Wi-Fi problem: {info['fail']}", "warn")
                    # a choice sent while the keychain was switching networks can be lost: send it again
                    if hub.wanted_wifi:
                        want, at = hub.wanted_wifi
                        if want == info.get("prefer", ""):
                            hub.wanted_wifi = None
                        elif time.time() - at < 180:
                            await ws.send(f"WIFI:USE:{want}")
                        else:
                            hub.wanted_wifi = None
                except ValueError:
                    pass
                continue

            hub.log("keychain", f"<- {text[:80]}")

            if text.startswith("HELLO "):
                try:
                    hub.set_device_info(**json.loads(text[6:]))
                except ValueError:
                    pass

            elif text.startswith("REC:CONTINUE"):
                rec = hub.resume_meeting()
                if rec is None:                      # nothing to continue: start fresh
                    hub.new_job()
                    hub.live_file.unlink(missing_ok=True)
                    rec = Recording("note")
                hub.set_stage("listening", mode="note")
                if rec.text():
                    hub.pipeline["heard"] = rec.text()

            elif text.startswith("REC:START"):
                hub.new_job()
                hub.live_file.unlink(missing_ok=True)
                rec = Recording("chat" if text.endswith("CHAT") else "note")
                hub.set_stage("listening", mode=rec.mode)

            elif text in ("REC:PAUSE", "REC:RESUME") and rec is not None:
                if text.endswith("PAUSE"):
                    hub.rec_cut(rec)                 # words so far appear right away
                hub.set_stage("paused" if text.endswith("PAUSE") else "listening", mode=rec.mode)

            elif text == "REC:END" and rec is not None:
                rec.recording = False
                hub.rec_cut(rec)
                hub.set_stage("transcribing", mode=rec.mode)
                await ws.send("STAGE:transcribing")
                hub._enqueue(hub.rec_finish(rec, hub.job))   # runs after the pieces
                rec = None

            elif text in ("REC:CANCEL", "CANCEL"):
                rec = None
                hub.new_job()                        # any pending reply is now stale
                hub.live_file.unlink(missing_ok=True)
                hub.set_stage("idle")

            elif text.startswith("ASK:"):
                _, m, question = (text.split(":", 2) + ["", ""])[:3]
                question = question.strip()
                if question:
                    job = hub.new_job()
                    hub.spawn(hub.answer(question, m.lower(), source="keychain", job=job, to_device=True))

            elif text == "SAVE":
                ok, why = hub.save_last_note()
                await ws.send("SAVED" if ok else f"SAVE_FAIL:{why}")

            elif text == "CLEAR":
                hub.set_stage("idle")
                await ws.send("CLEARED")

            elif text == "CHAT:RESET":
                hub.new_chat_topic()
                await ws.send("CHAT_RESET")

    except Exception as exc:  # noqa: BLE001 — log and fall through to cleanup
        hub.log("keychain", f"connection error: {exc}", "warn")
    finally:
        if rec is not None and rec.recording and rec.mode == "note":
            hub.park_meeting(rec)                    # the meeting survives a dropped link
        if hub.device is ws:
            hub.device = None
            hub.set_device_info(connected=False, disconnected_at=time.time())
            hub.log("keychain", "disconnected", "warn")
