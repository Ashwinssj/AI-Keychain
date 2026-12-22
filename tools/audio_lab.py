#!/usr/bin/env python3
"""
AI Keychain audio lab - measures how well speech survives the keychain's audio pipeline.

Two jobs:

  1. lab      Simulate open spaces without playing any sound. Clean sentences are placed at a
              distance from the keychain mic (free field: -6 dB per doubling of distance), mixed
              with generated wind / street / crowd noise at realistic loudness, then run through a
              copy of the phone's segmenter + speech-to-text. Reports how much speech was kept and
              the word accuracy, per environment and distance, for each pipeline variant.

                python3 tools/audio_lab.py lab --clips DIR [--variants current,open] [--envs ...]

              DIR holds manifest.json: [{"file": "en1.wav", "lang": "en", "text": "..."}] with
              16 kHz mono 16-bit WAVs of clean speech (e.g. synthesised by the phone app:
              GET /api/diag/voice.wav?lang=en&text=... - written to a file, never played).

  2. analyze  Report on a real keychain recording (GET /api/audio/raw.wav from the phone app):
              speech level, background noise, signal-to-noise, wind share, clipping, and which
              pieces each variant keeps.

                python3 tools/audio_lab.py analyze recording.wav [--stt]

Levels are int16 dBFS as the phone receives them. Calibration (INMP441, -26 dBFS @ 94 dB SPL,
keychain digital gain x2): dBFS = SPL - 114. Normal speech is ~60 dB SPL at 1 m -> -54 dBFS.
The NVIDIA key is read from phone_server/.env and never printed.
"""
import argparse
import base64
import io
import json
import math
import os
import pathlib
import re
import sys
import urllib.request
import wave

import numpy as np

RATE = 16000
FRAME = 256                      # 16 ms: the keychain sends audio in 256-sample chunks
ROOT = pathlib.Path(__file__).resolve().parent.parent

# ----------------------------------------------------------------------------- pipeline variants
VARIANTS = {
    # what the phone did up to app 2.5.2
    "current": dict(hpf=0, abs_min=41.6, margin=9.0, swing_min=16.0, border=22.0, denoise=False, max_gain=24.0),
    # open-space tuning: cut wind/rumble, no fixed loudness floor near speech level, faint
    # pieces go to the clarity check instead of the bin
    "open": dict(hpf=120, abs_min=30.0, margin=9.0, swing_min=10.0, border=22.0, denoise=False, max_gain=24.0),
    # + faint speech is turned up properly (x100) before the clarity check and speech-to-text
    "open+gain": dict(hpf=120, abs_min=30.0, margin=9.0, swing_min=10.0, border=22.0, denoise=False, max_gain=100.0),
    "open+dn": dict(hpf=120, abs_min=30.0, margin=9.0, swing_min=10.0, border=22.0, denoise=True, max_gain=100.0),
}

# Environments: noise type and loudness (dB SPL at the keychain).
ENVS = {
    "quiet-room": ("pink", 35),
    "park-wind": ("wind", 55),
    "street": ("street", 60),
    "crowd": ("babble", 58),
}
SPEECH_SPL_1M = 60.0             # normal conversational voice
MIC_SELF_NOISE_DBFS = -81.0      # INMP441 SNR 61 dB


def spl_to_dbfs(spl):
    return spl - 114.0


# ----------------------------------------------------------------------------- audio helpers
def read_wav(path):
    with wave.open(str(path), "rb") as w:
        assert w.getframerate() == RATE and w.getnchannels() == 1 and w.getsampwidth() == 2, f"{path}: need 16 kHz mono 16-bit"
        return np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(np.float64)


def wav_bytes(x):
    b = io.BytesIO()
    with wave.open(b, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(np.clip(np.round(x), -32768, 32767).astype("<i2").tobytes())
    return b.getvalue()


def dbfs(rms):
    return 20 * math.log10(max(rms, 1e-9) / 32768.0)


def active_rms(x):
    """RMS of the speech parts only (frames within 30 dB of the loudest)."""
    f = frames_db(x)
    on = f > f.max() - 30
    fr = x[: len(f) * FRAME].reshape(-1, FRAME)[on]
    return math.sqrt(np.mean(fr ** 2)) if len(fr) else 0.0


def frames_db(x):
    n = len(x) // FRAME
    fr = x[: n * FRAME].reshape(n, FRAME)
    rms = np.sqrt(np.mean(fr ** 2, axis=1))
    return 20 * np.log10(np.maximum(rms, 1))     # same scale as the phone: 20*log10(rms), rms in int16 units


def biquad_highpass(x, fc):
    """2nd-order Butterworth high-pass (same coefficients as the phone)."""
    if not fc:
        return x
    w0 = 2 * math.pi * fc / RATE
    q = 1 / math.sqrt(2)
    alpha = math.sin(w0) / (2 * q)
    cw = math.cos(w0)
    b0, b1, b2 = (1 + cw) / 2, -(1 + cw), (1 + cw) / 2
    a0, a1, a2 = 1 + alpha, -2 * cw, 1 - alpha
    b0, b1, b2, a1, a2 = b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0
    y = np.empty_like(x)
    x1 = x2 = y1 = y2 = 0.0
    for i, v in enumerate(x):
        out = b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2
        x2, x1, y2, y1 = x1, v, y1, out
        y[i] = out
    return y


def denoise(x, floor=0.15, over=1.5):
    """Spectral subtraction with a noise profile from the quietest 20 % of frames."""
    n, hop = 512, 256
    win = np.hanning(n)
    pad = np.concatenate([np.zeros(n), x, np.zeros(n)])
    idx = range(0, len(pad) - n, hop)
    spec = np.array([np.fft.rfft(pad[i:i + n] * win) for i in idx])
    mag, ph = np.abs(spec), np.angle(spec)
    energy = mag.sum(axis=1)
    quiet = mag[energy <= np.percentile(energy, 20)]
    noise = quiet.mean(axis=0) if len(quiet) else np.zeros(mag.shape[1])
    gain = np.maximum(1 - over * noise / np.maximum(mag, 1e-9), floor)
    out = np.zeros(len(pad))
    norm = np.zeros(len(pad))
    for k, i in enumerate(idx):
        out[i:i + n] += np.fft.irfft(gain[k] * mag[k] * np.exp(1j * ph[k])) * win
        norm[i:i + n] += win ** 2
    out = out / np.maximum(norm, 1e-6)
    return out[n:n + len(x)]


def condition(x, max_gain=24.0, silence_rms=40):
    """Phone's Speech.condition: remove DC, bring the peak to 80 % (at most max_gain)."""
    x = x - x.mean()
    peak = np.abs(x).max() if len(x) else 0
    rms = math.sqrt(np.mean(x ** 2)) if len(x) else 0
    if rms < silence_rms or peak == 0:
        return x, True
    return x * min(max_gain, 0.8 * 32767 / peak), False


# ----------------------------------------------------------------------------- noise generators
def colored(n, rng, kind):
    w = rng.standard_normal(n + 1)
    f = np.fft.rfft(w)
    freqs = np.fft.rfftfreq(n + 1, 1 / RATE)
    freqs[0] = freqs[1]
    if kind == "pink":
        f /= np.sqrt(freqs)
    elif kind == "brown":
        f /= freqs
    return np.fft.irfft(f, n + 1)[:n]


def make_noise(kind, n, rng, babble_src=None):
    if kind == "pink":
        x = colored(n, rng, "pink")
    elif kind == "wind":
        x = colored(n, rng, "brown")
        x = biquad_lowpass(x, 400)
        t = np.arange(n) / RATE
        gust = 0.55 + 0.45 * np.abs(np.sin(2 * math.pi * 0.23 * t + rng.uniform(0, 6))) * (0.6 + 0.4 * np.sin(2 * math.pi * 0.07 * t))
        x = x * gust
    elif kind == "street":
        rumble = biquad_lowpass(colored(n, rng, "brown"), 150)
        hiss = colored(n, rng, "pink")
        x = rumble / rumble.std() + 0.6 * hiss / hiss.std()
        t = np.arange(n) / RATE
        x = x * (0.7 + 0.5 * np.exp(-((t - rng.uniform(0.5, n / RATE)) ** 2) / 0.8))   # a passing car
    elif kind == "babble":
        x = np.zeros(n)
        for k, src in enumerate(babble_src or []):
            s = np.tile(src, int(math.ceil(n / len(src))) + 1)
            off = int(rng.uniform(0, len(src)))
            x += np.roll(s[:n + off], -off)[:n] / (np.std(src) + 1e-9)
        x += 0.3 * colored(n, rng, "pink") / 1.0
    else:
        raise ValueError(kind)
    return x / (np.sqrt(np.mean(x ** 2)) + 1e-12)


def biquad_lowpass(x, fc):
    w0 = 2 * math.pi * fc / RATE
    alpha = math.sin(w0) / math.sqrt(2)
    cw = math.cos(w0)
    b0, b1, b2 = (1 - cw) / 2, 1 - cw, (1 - cw) / 2
    a0, a1, a2 = 1 + alpha, -2 * cw, 1 - alpha
    y = np.empty_like(x)
    x1 = x2 = y1 = y2 = 0.0
    for i, v in enumerate(x):
        out = (b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2) / a0
        x2, x1, y2, y1 = x1, v, y1, out
        y[i] = out
    return y


def capture(clean, env, distance_m, rng, babble_src, lead_s=0.8, tail_s=1.0):
    """What the phone would receive: speech at a distance + environment noise + mic self-noise.
    lead_s / tail_s: audio before the first and after the last word (push-to-talk chat: ~0.1 / 0.25 s)."""
    kind, noise_spl = ENVS[env]
    lead, tail = int(lead_s * RATE), int(tail_s * RATE)
    speech_db = spl_to_dbfs(SPEECH_SPL_1M - 20 * math.log10(distance_m))
    s = clean / active_rms(clean) * 32768 * 10 ** (speech_db / 20)
    s = np.concatenate([np.zeros(lead), s, np.zeros(tail)])
    noise = make_noise(kind, len(s), rng, babble_src) * 32768 * 10 ** (spl_to_dbfs(noise_spl) / 20)
    self_noise = rng.standard_normal(len(s)) * 32768 * 10 ** (MIC_SELF_NOISE_DBFS / 20)
    mix = np.clip(np.round(s + noise + self_noise), -32768, 32767)
    truth = np.zeros(len(s) // FRAME, dtype=bool)                    # where the speech really is
    sd = frames_db(s)
    truth[: len(sd)] = sd > sd.max() - 30
    return mix, truth, speech_db, spl_to_dbfs(noise_spl)


# ----------------------------------------------------------------------------- segmenter (copy of the phone's)
def segment(x, v):
    """Returns pieces: dict(start, end (frames), speech_ms, swing, kept, borderline)."""
    y = biquad_highpass(x, v["hpf"])
    db = frames_db(y)
    hist, floor = [], 40.0
    pieces, seg_start = [], 0
    seg_ms = seg_speech = seg_silence = 0
    seg_db = []

    def cut(end):
        nonlocal seg_start, seg_ms, seg_speech, seg_silence, seg_db
        d = sorted(seg_db)
        swing = 0 if len(d) < 10 else d[int(len(d) * 0.9)] - d[int(len(d) * 0.1)]
        kept = seg_speech >= 250 and swing >= v["swing_min"]
        pieces.append(dict(start=seg_start, end=end, speech_ms=seg_speech, swing=swing, kept=kept,
                           borderline=kept and swing < v["border"]))
        seg_start, seg_ms, seg_speech, seg_silence, seg_db = end, 0, 0, 0, []

    for i, d in enumerate(db):
        seg_ms += 16
        seg_db.append(d)
        hist.append(d)
        if len(hist) > 190:
            hist.pop(0)
        if (i & 7) == 0 or len(hist) < 16:
            h = sorted(hist)
            floor = h[int(len(h) * 0.15)]
        if d > max(floor + v["margin"], v["abs_min"]):
            seg_speech += 16
            seg_silence = 0
        else:
            seg_silence += 16
        if (seg_speech >= 250 and seg_silence >= 550) or seg_ms >= 7000:
            cut(i + 1)
    if seg_ms:
        cut(len(db))
    return y, pieces


# ----------------------------------------------------------------------------- speech-to-text (same as the phone)
def nvidia_key():
    for line in (ROOT / "phone_server" / ".env").read_text().splitlines():
        if line.startswith("NVIDIA_API_KEY="):
            return line.split("=", 1)[1].strip().strip('"')
    raise SystemExit("NVIDIA_API_KEY missing in phone_server/.env")


STT_MODEL = "nvidia/nemotron-3-nano-omni-30b-a3b-reasoning"
STT_SYSTEM = ("You are a speech-to-text engine for English, Hindi and Marathi (the speaker may mix them). Write Hindi "
              "and Marathi in Devanagari script (for example: नमस्ते, आप कैसे हैं? / नमस्कार, तुम्ही कसे आहात?) and English "
              "in Latin letters. Output only the exact transcript, with no quotes or explanation. If there is no clear "
              "speech, output nothing.")
CLARITY_Q = ("Listen to this audio. Can you clearly hear a person speaking words that you can understand? Answer with "
             "exactly one word: CLEAR (speech is easy to understand), FAINT (speech is too quiet, distant or unclear "
             "to understand), or NONE (no speech, only noise).")


def nvidia(messages, max_tokens, key):
    body = {"model": STT_MODEL, "messages": messages, "temperature": 0.0, "top_p": 0.9, "max_tokens": max_tokens,
            "stream": False, "chat_template_kwargs": {"enable_thinking": False}}
    req = urllib.request.Request("https://integrate.api.nvidia.com/v1/chat/completions", data=json.dumps(body).encode(),
                                 headers={"Authorization": "Bearer " + key, "Content-Type": "application/json"})
    for attempt in range(3):
        try:
            return json.load(urllib.request.urlopen(req, timeout=60))["choices"][0]["message"]["content"] or ""
        except Exception as e:
            err = e
    raise err


def audio_msg(wav, text):
    return [{"type": "input_audio", "input_audio": {"data": base64.b64encode(wav).decode(), "format": "wav"}},
            {"type": "text", "text": text}]


def transcribe(x, prior, key, borderline, max_gain=24.0, hint=""):
    clean, silent = condition(x, max_gain, 40 if max_gain <= 24 else 10)
    if silent:
        return "", "silent"
    wav = wav_bytes(clean)
    if borderline:
        verdict = nvidia([{"role": "user", "content": audio_msg(wav, CLARITY_Q)}], 8, key).upper()
        if "NONE" in verdict or "FAINT" in verdict:
            return "", "unclear"
    system = STT_SYSTEM + (" " + hint if hint else "")
    if prior:
        system += (" This audio continues a recording whose earlier part was: \"" + prior[-200:].replace('"', "'")
                   + "\". Transcribe ONLY the new audio; do not repeat the earlier words.")
    t = nvidia([{"role": "system", "content": system}, {"role": "user", "content": audio_msg(wav, "Transcribe this audio.")}], 300, key)
    t = re.sub(r"^(?i:transcript(ion)?\s*:)\s*", "", t.strip()).strip("\"“”' ")
    return t, "ok"


# ----------------------------------------------------------------------------- scoring
def words(t):
    t = t.lower()
    t = re.sub(r"[^\w\sऀ-ॿ]", " ", t)
    t = re.sub(r"[।॥]", " ", t)
    return [w for w in t.split() if w]


def word_accuracy(ref, hyp):
    r, h = words(ref), words(hyp)
    if not r:
        return 0.0
    d = list(range(len(h) + 1))
    for i in range(1, len(r) + 1):
        prev, d[0] = d[0], i
        for j in range(1, len(h) + 1):
            cur = min(d[j] + 1, d[j - 1] + 1, prev + (r[i - 1] != h[j - 1]))
            prev, d[j] = d[j], cur
    return max(0.0, 1 - d[len(h)] / len(r))


def run_clip(mix, truth, v, key, use_stt=True, hint="", fallback=False):
    y, pieces = segment(mix, v)
    kept_frames = np.zeros(len(truth), dtype=bool)
    text, notes = [], []
    for p in pieces:
        if not p["kept"]:
            continue
        audio = y[p["start"] * FRAME: p["end"] * FRAME]
        if v["denoise"]:
            audio = denoise(audio)
        if use_stt:
            t, why = transcribe(audio, " ".join(text), key, p["borderline"], v["max_gain"], hint)
            if why != "ok":
                notes.append(why)
                continue
            if t:
                text.append(t)
        kept_frames[p["start"]:p["end"]] = True
    if use_stt and fallback and not text:
        # push-to-talk chat: the user meant to speak - one careful try on the whole recording
        db = frames_db(y)
        # short recordings have no pause to measure the background from: anything clearly above the mic's
        # own hiss (-81 dBFS) for 250 ms counts; the clarity check then rejects plain noise
        if (db > 22).sum() * 16 >= 250:
            t, why = transcribe(y, "", key, True, v["max_gain"], hint)
            if t:
                text.append(t)
                kept_frames[:] = True
                notes.append("whole-recording retry")
    speech_kept = (kept_frames & truth).sum() / max(1, truth.sum())
    return " ".join(text), speech_kept, pieces, notes


# ----------------------------------------------------------------------------- commands
def cmd_lab(a):
    clips_dir = pathlib.Path(a.clips)
    manifest = json.loads((clips_dir / "manifest.json").read_text())
    clips = [(m, read_wav(clips_dir / m["file"])) for m in manifest]
    key = nvidia_key()
    variants = a.variants.split(",")
    envs = a.envs.split(",")
    dists = [float(d) for d in a.distances.split(",")]
    rows = []
    print(f"{'environment':12} {'dist':>5} {'speech':>7} {'noise':>6} {'SNR':>5} | " +
          " | ".join(f"{v:^19}" for v in variants))
    print(f"{'':12} {'m':>5} {'dBFS':>7} {'dBFS':>6} {'dB':>5} | " + " | ".join(f"{'kept':>6} {'words':>6} {'drop':>5}" for _ in variants))
    for env in envs:
        for dist in dists:
            agg = {v: [0.0, 0.0, 0] for v in variants}
            for ci, (m, clean) in enumerate(clips):
                rng = np.random.default_rng(1000 + ci * 17 + int(dist * 10) + sum(map(ord, env)))
                others = [c for j, (_, c) in enumerate(clips) if j != ci]
                mix, truth, sdb, ndb = capture(clean, env, dist, rng, others, a.lead, a.tail)
                for v in variants:
                    text, kept, pieces, notes = run_clip(mix, truth, VARIANTS[v], key, not a.no_stt, a.hint, a.fallback)
                    acc = word_accuracy(m["text"], text) if not a.no_stt else 0.0
                    agg[v][0] += kept
                    agg[v][1] += acc
                    agg[v][2] += sum(1 for p in pieces if not p["kept"] and p["speech_ms"] >= 250) + len(notes)
                    rows.append(dict(env=env, distance_m=dist, clip=m["file"], lang=m["lang"], variant=v, speech_dbfs=round(sdb, 1),
                                     noise_dbfs=round(ndb, 1), speech_kept=round(kept, 3), word_accuracy=round(acc, 3), transcript=text))
                    if a.verbose:
                        print(f"   {env} {dist}m {m['file']} {v}: kept {kept:.0%} acc {acc:.0%} '{text[:70]}' {notes}")
            n = len(clips)
            print(f"{env:12} {dist:5.1f} {sdb:7.1f} {ndb:6.1f} {sdb - ndb:5.1f} | " +
                  " | ".join(f"{agg[v][0] / n:6.0%} {agg[v][1] / n:6.0%} {agg[v][2]:5d}" for v in variants), flush=True)
    if a.out:
        with open(a.out, "w") as f:
            json.dump(rows, f, ensure_ascii=False, indent=1)
        print(f"details: {a.out}")


def cmd_analyze(a):
    x = read_wav(a.wav)
    db = frames_db(biquad_highpass(x, 120))
    raw_db = frames_db(x)
    floor = np.percentile(raw_db, 15)
    loud = raw_db[raw_db > floor + 9]
    speech = 20 * math.log10(max(np.mean(10 ** (loud / 10)), 1) ** 0.5) if len(loud) else 0
    spec = np.abs(np.fft.rfft(x - x.mean())) ** 2
    f = np.fft.rfftfreq(len(x), 1 / RATE)
    wind = spec[f < 120].sum() / max(spec.sum(), 1e-9)
    clip = np.mean(np.abs(x) >= 32760)
    to_dbfs = lambda d: d - 20 * math.log10(32768)
    print(f"length            {len(x) / RATE:6.1f} s")
    print(f"speech level      {to_dbfs(speech):6.1f} dBFS   ({len(loud) * 16 / 1000:.1f} s above the noise)")
    print(f"background noise  {to_dbfs(floor):6.1f} dBFS")
    print(f"signal-to-noise   {speech - floor:6.1f} dB      (good > 20, fair 10-20, poor < 10)")
    print(f"low rumble/wind   {wind:6.0%}         of the energy below 120 Hz (wind if > 30 %)")
    print(f"clipping          {clip:6.2%}")
    key = nvidia_key() if a.stt else None
    for name in ("current", "open"):
        y, pieces = segment(x, VARIANTS[name])
        kept = [p for p in pieces if p["kept"]]
        line = f"{name:8} pipeline: {len(kept)}/{len(pieces)} pieces kept " + \
               ", ".join(f"[{p['start'] * 16 / 1000:.1f}-{p['end'] * 16 / 1000:.1f}s swing {p['swing']:.0f}{' kept' if p['kept'] else ' dropped'}]" for p in pieces)
        print(line)
        if key:
            text = []
            for p in kept:
                t, why = transcribe(y[p["start"] * FRAME:p["end"] * FRAME], " ".join(text), key, p["borderline"])
                if t:
                    text.append(t)
            print(f"         heard: {' '.join(text)!r}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    l = sub.add_parser("lab")
    l.add_argument("--clips", required=True)
    l.add_argument("--variants", default="current,open")
    l.add_argument("--envs", default=",".join(ENVS))
    l.add_argument("--distances", default="0.3,1,2")
    l.add_argument("--lead", type=float, default=0.8, help="seconds of background before the first word (chat: 0.1)")
    l.add_argument("--tail", type=float, default=1.0, help="seconds after the last word (chat: 0.25)")
    l.add_argument("--no-stt", action="store_true", help="segmenter only (no API calls)")
    l.add_argument("--hint", default="", help="extra speech-to-text instruction (e.g. names to expect)")
    l.add_argument("--fallback", action="store_true", help="chat: retry the whole recording if no piece got through")
    l.add_argument("--out")
    l.add_argument("-v", "--verbose", action="store_true")
    an = sub.add_parser("analyze")
    an.add_argument("wav")
    an.add_argument("--stt", action="store_true")
    a = p.parse_args()
    {"lab": cmd_lab, "analyze": cmd_analyze}[a.cmd](a)


if __name__ == "__main__":
    main()
