"""Live channel for the mobile app (WebSocket path "/app").

App -> server JSON
  {"t":"mirror","on":true}                 stream the OLED framebuffer
  {"t":"btn","b":"D6|D7|D10","a":"down|up|tap|long|vlong"}  press a keychain button remotely
  {"t":"mood","v":0-5}                     change the eyes' mood
  {"t":"ask","mode":"note|chat","text":".."}  run a question through the keychain
  {"t":"ping","id":n}

Server -> app JSON
  hello (full snapshot) | device | pipeline | level | mic | log | fb |
  last_note | notes_updated | chat_updated | pong | error
"""

from __future__ import annotations

import json

from .hub import HUB

async def app_handler(ws) -> None:
    hub = HUB
    hub.apps[ws] = {"mirror": False}
    peer = ws.remote_address[0] if ws.remote_address else "?"
    hub.log("app", f"mobile app connected ({peer})")
    try:
        await ws.send(json.dumps({"t": "hello", **hub.snapshot(),
                                  "events": list(hub.events)[-150:]}, ensure_ascii=False))
        async for raw in ws:
            try:
                msg = json.loads(raw)
            except (TypeError, ValueError):
                continue
            reply = await hub.app_command(msg, hub.apps[ws])
            if reply:
                await ws.send(json.dumps(reply))
    except Exception:  # noqa: BLE001
        pass
    finally:
        hub.apps.pop(ws, None)
        hub.log("app", f"mobile app disconnected ({peer})")
        await hub.update_mirror()
