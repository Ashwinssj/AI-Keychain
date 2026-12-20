#!/usr/bin/env python3
"""
AI Keychain — phone server (one process does everything).

  ws://<phone>:8765/        keychain (XIAO ESP32C3) audio + control
  ws://<phone>:8765/app     live channel for the mobile app
  http://<phone>:5000/      mobile app (install it: browser menu > Add to Home screen)
  udp  <phone>:8766         lets the keychain find this server automatically

Run:   python note_taker_server.py
Setup: pip install -r requirements.txt ; python download_vosk_model.py
"""

from __future__ import annotations

import asyncio
import sys
import threading

from websockets.asyncio.server import serve

from keychain import __version__
from keychain.app_ws import app_handler
from keychain.config import CONFIG
from keychain.device_ws import device_handler
from keychain.discovery import lan_addresses, start_discovery
from keychain.hub import HUB, setup_logging
from keychain.stt import STT
from keychain.web import start_http_server


async def router(ws) -> None:
    path = ws.request.path if ws.request else "/"
    if path.startswith("/app"):
        await app_handler(ws)
    else:
        await device_handler(ws)


async def main() -> None:
    setup_logging()
    HUB.loop = asyncio.get_running_loop()

    # Load the speech model in the background so the first utterance is fast.
    threading.Thread(target=STT.load, name="vosk-preload", daemon=True).start()

    start_http_server()
    await start_discovery()

    async with serve(router, CONFIG.host, CONFIG.ws_port,
                     ping_interval=20, ping_timeout=20,
                     max_size=2 ** 20, max_queue=256):
        ips = lan_addresses()
        HUB.log("server", f"AI Keychain server v{__version__} ready")
        for ip in ips:
            HUB.log("server", f"mobile app  -> http://{ip}:{CONFIG.http_port}")
        HUB.log("server", f"keychain ws -> ws://{ips[0]}:{CONFIG.ws_port}  (auto-discovery on udp {CONFIG.discovery_port})")
        if not CONFIG.nvidia_api_key:
            HUB.log("server", "NVIDIA_API_KEY is not set - add it in the app's Settings", "warn")
        await asyncio.Future()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        sys.exit(0)
