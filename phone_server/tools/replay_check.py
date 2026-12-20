#!/usr/bin/env python3
"""End-to-end check of the brain using recorded speech (no keychain needed).

Feeds WAV recordings through the same piece-by-piece path as live keychain audio
(POST /api/diag/replay) and prints what was transcribed, the notes written and
the chat reply.

    python tools/replay_check.py --clips DIR            # DIR holds 16 kHz mono WAVs (see --make)
    python tools/replay_check.py --clips DIR --make http://PHONE:5000   # synthesise test clips with the phone's Google voice
"""

from __future__ import annotations

import argparse
import array
import io
import json
import random
import sys
import time
import urllib.parse
import urllib.request
import wave
from pathlib import Path

SENTENCES = {
    "meeting_en": ("en", [
        "Good morning everyone, let us start the project review.",
        "The keychain firmware is finished and the phone app is working.",
        "Karan will test the hotspot connection by Friday.",
        "We decided to use the phone as the main server.",
        "Ashwin will order two more microphones next week.",
        "The next meeting is on Monday at ten thirty.",
    ]),
    "chat_en": ("en", ["What is the capital of Maharashtra?"]),
    "chat_hi": ("hi", ["इस प्रोजेक्ट की डेडलाइन अगले सोमवार है।", "क्या आप मुझे याद दिला सकते हैं?"]),
    "chat_mr": ("mr", ["नमस्कार, तुम्ही कसे आहात?"]),
}


def synth(phone: str, text: str, lang: str) -> array.array:
    raw = urllib.request.urlopen(f"{phone}/api/diag/voice.wav?lang={lang}&text={urllib.parse.quote(text)}", timeout=60).read()
    with wave.open(io.BytesIO(raw)) as w:
        rate = w.getframerate()
        a = array.array("h")
        a.frombytes(w.readframes(w.getnframes()))
    n = int(len(a) * 16000 / rate)
    return array.array("h", (a[min(len(a) - 1, int(i * rate / 16000))] // 3 for i in range(n)))


def save(path: Path, samples: array.array) -> None:
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(16000); w.writeframes(samples.tobytes())


def make_clips(phone: str, out: Path) -> None:
    out.mkdir(parents=True, exist_ok=True)
    for name, (lang, sentences) in SENTENCES.items():
        clip = array.array("h")
        for s in sentences:
            clip += synth(phone, s, lang)
            clip += array.array("h", (int(random.gauss(0, 25)) for _ in range(int(16000 * 1.0))))   # 1 s pause
        clip = array.array("h", (max(-32768, min(32767, v + int(random.gauss(0, 25)))) for v in clip))
        save(out / f"{name}.wav", clip)
        print(f"made {name}.wav ({len(clip) / 16000:.1f} s)")


def api(base: str, path: str, data: bytes | None = None, ctype: str = "application/json"):
    req = urllib.request.Request(base + path, data=data, headers={"Content-Type": ctype} if data is not None else {})
    return json.loads(urllib.request.urlopen(req, timeout=60).read())


def run(base: str, wav: Path, mode: str, wait: int = 60) -> dict:
    n0 = len(api(base, "/api/events"))
    notes0 = len(api(base, "/api/notes")["notes"])
    r = api(base, f"/api/diag/replay?mode={mode}", wav.read_bytes(), "audio/wav")
    print(f"\n=== {wav.name} as {mode} ({r['seconds']:.1f} s)")
    end = time.time() + r["seconds"] + wait
    time.sleep(r["seconds"])
    while time.time() < end:
        time.sleep(1)
        if api(base, "/api/status")["pipeline"].get("stage") in ("reply", "error"):
            break
    t0 = None
    for e in api(base, "/api/events")[n0:]:
        if e["src"] in ("stt", "llm", "pipeline", "notes"):
            t0 = t0 or e["ts"]
            print(f"  +{e['ts'] - t0:5.1f}s [{e['src']}] {e['msg'][:200]}")
    p = api(base, "/api/status")["pipeline"]
    notes = api(base, "/api/notes")["notes"]
    out = {"stage": p.get("stage"), "heard": p.get("heard", ""), "reply": p.get("reply", ""), "error": p.get("error", ""),
           "new_note": notes[0] if len(notes) > notes0 else None}
    if out["new_note"]:
        n = out["new_note"]
        print(f"  NOTE  title: {n['title']}\n        summary: {n['summary']}")
        for key in ("key_points", "decisions", "action_items"):
            for item in n.get(key, []):
                print(f"        {key[:-1].replace('_', ' ')}: {item}")
    else:
        print(f"  -> {out['stage']}: reply={out['reply'][:200]!r} error={out['error']!r}")
    return out


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", default="http://127.0.0.1:5000")
    ap.add_argument("--clips", required=True)
    ap.add_argument("--make", help="phone brain URL used to synthesise the test clips")
    ap.add_argument("--only", nargs="*")
    args = ap.parse_args()
    clips = Path(args.clips)
    if args.make:
        make_clips(args.make.rstrip("/"), clips)
    results = {}
    for wav in sorted(clips.glob("*.wav")):
        name = wav.stem
        if args.only and name not in args.only:
            continue
        results[name] = run(args.base, wav, "chat" if name.startswith("chat") or name.startswith("noise") else "note")
    ok = True
    if "meeting_en" in results:
        n = results["meeting_en"]["new_note"]
        good = bool(n) and bool(n.get("summary")) and bool(n.get("transcript"))
        print(f"\nCHECK meeting notes written and saved: {'PASS' if good else 'FAIL'}"); ok &= good
    if "chat_en" in results:
        good = results["chat_en"]["stage"] == "reply" and bool(results["chat_en"]["reply"])
        print(f"CHECK English chat answered: {'PASS' if good else 'FAIL'}"); ok &= good
    if "noise" in results:
        good = results["noise"]["stage"] == "error"
        print(f"CHECK background noise produced no invented text: {'PASS' if good else 'FAIL'}"); ok &= good
    sys.exit(0 if ok else 1)
