#!/usr/bin/env python3
"""Keychain simulator — exercises the full server pipeline without hardware.

    python tools/device_sim.py                     # text-only checks
    python tools/device_sim.py --wav speech.wav    # also stream a 16 kHz mono WAV

It connects as the keychain *and* as the mobile app, then checks:
  AI Notes (voice + typed) -> SAVE -> note stored
  AI Chat (2 turns, context kept) -> CHAT:RESET
  app live channel receives pipeline / log / level events
Exit code 0 = all checks passed.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import sys
import time
import urllib.request
import wave

from websockets.asyncio.client import connect

PASS, FAIL = "\033[32mPASS\033[0m", "\033[31mFAIL\033[0m"
results: list[tuple[str, bool, str]] = []


def check(name: str, ok: bool, detail: str = "") -> None:
    results.append((name, ok, detail))
    print(f"  {PASS if ok else FAIL}  {name}" + (f"  — {detail}" if detail else ""))


async def expect(ws, prefixes: tuple[str, ...], timeout: float = 60) -> str:
    end = time.monotonic() + timeout
    while True:
        left = end - time.monotonic()
        if left <= 0:
            raise TimeoutError(f"waiting for {prefixes}")
        msg = await asyncio.wait_for(ws.recv(), left)
        if isinstance(msg, str) and msg.startswith(prefixes):
            return msg


async def run(host: str, wav: str | None, port: int, http_port: int) -> int:
    url = f"ws://{host}:{port}"
    app_events: list[dict] = []

    async with connect(f"{url}/app") as app:
        hello = json.loads(await app.recv())
        check("app channel hello snapshot", hello.get("t") == "hello" and "server" in hello)

        async def collect():
            try:
                async for m in app:
                    app_events.append(json.loads(m))
            except Exception:  # noqa: BLE001
                pass
        collector = asyncio.create_task(collect())

        async with connect(url) as dev:
            welcome = await expect(dev, ("WELCOME",), 5)
            check("device welcome", welcome.startswith("WELCOME"))
            await dev.send('HELLO {"fw":"sim-1.0","ip":"127.0.0.1","rssi":-42}')
            await dev.send('STAT {"rssi":-42,"heap":200000,"up":5,"screen":"HOME","mood":0}')

            # --- AI Notes by voice -------------------------------------------------
            if wav:
                with wave.open(wav, "rb") as w:
                    assert w.getframerate() == 16000 and w.getnchannels() == 1
                    pcm = w.readframes(w.getnframes())
                await dev.send("REC:START:NOTE")
                for i in range(0, len(pcm), 512):
                    await dev.send(b"\x01" + pcm[i:i + 512])
                    if i % 8192 == 0:
                        await asyncio.sleep(0.005)
                await dev.send("REC:END")
                stage = await expect(dev, ("STAGE:transcribing",), 10)
                check("voice note: transcribing stage", bool(stage))
                heard = await expect(dev, ("HEARD:", "ERR:"), 60)
                check("voice note: speech recognised", heard.startswith("HEARD:"), heard[:70])
                if heard.startswith("HEARD:"):
                    reply = await expect(dev, ("REPLY:NOTE:", "ERR:"), 60)
                    check("voice note: AI reply", reply.startswith("REPLY:NOTE:"), reply[11:90])

            # --- AI Notes typed + save ----------------------------------------------
            await dev.send("ASK:NOTE:What is the boiling point of water at sea level?")
            reply = await expect(dev, ("REPLY:NOTE:", "ERR:"), 60)
            ok = reply.startswith("REPLY:NOTE:")
            check("typed note: AI reply", ok, reply[:90])
            check("reply is OLED-safe ASCII", reply.isascii() and "thinking process" not in reply.lower())
            await dev.send("SAVE")
            saved = await expect(dev, ("SAVED", "SAVE_FAIL"), 5)
            check("SAVE -> SAVED", saved == "SAVED", saved)

            # --- AI Chat with context --------------------------------------------------
            await dev.send("CHAT:RESET")
            await expect(dev, ("CHAT_RESET",), 5)
            await dev.send("ASK:CHAT:My favourite colour is teal. Just say OK.")
            r1 = await expect(dev, ("REPLY:CHAT:", "ERR:"), 60)
            check("chat turn 1", r1.startswith("REPLY:CHAT:"), r1[:80])
            await dev.send("ASK:CHAT:What is my favourite colour?")
            r2 = await expect(dev, ("REPLY:CHAT:", "ERR:"), 60)
            check("chat turn 2 remembers context", "teal" in r2.lower(), r2[:80])

            # --- cancel makes a pending reply stale --------------------------------------
            await dev.send("ASK:NOTE:Count from one to three.")
            await dev.send("CANCEL")
            try:
                stale = await expect(dev, ("REPLY:", "ERR:"), 8)
                check("cancelled job sends no reply", False, stale[:60])
            except TimeoutError:
                check("cancelled job sends no reply", True)

        await asyncio.sleep(0.5)
        collector.cancel()

    kinds = {e.get("t") for e in app_events}
    check("app saw pipeline/log/device events", {"pipeline", "log", "device"} <= kinds, ", ".join(sorted(kinds)))
    if wav:
        check("app saw live mic level", "level" in kinds)

    with urllib.request.urlopen(f"http://{host}:{http_port}/api/notes", timeout=5) as r:
        notes = json.loads(r.read())["notes"]
    check("note stored via REST", any("boiling" in n["question"].lower() for n in notes), f"{len(notes)} notes")

    failed = [r for r in results if not r[1]]
    print(f"\n{len(results) - len(failed)}/{len(results)} checks passed")
    return 1 if failed else 0


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--wav")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--http-port", type=int, default=5000)
    args = ap.parse_args()
    sys.exit(asyncio.run(run(args.host, args.wav, args.port, args.http_port)))
