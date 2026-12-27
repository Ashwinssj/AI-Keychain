#!/usr/bin/env python3
"""
AI Keychain meeting lab - how much of a long, mixed-language meeting ends up in the transcript?

Builds a meeting out of single sentences (tools/meeting_script.json: invented people and numbers, English,
Hindi and Marathi mixed), placed at different distances from the keychain mic in a room with echo and
background noise. No sound is ever played: the sentences are synthesised to files by the phone app.

  1. voices   make the sentences (phone connected by USB, app running, `adb forward tcp:5055 tcp:5000`):
                python3 tools/meeting_lab.py voices --clips DIR
  2. build    put the meeting together:
                python3 tools/meeting_lab.py build --clips DIR --minutes 5 --out meeting.wav
              writes meeting.wav (what the phone would receive) and meeting.json (who said what, when)
  3. score    compare a transcript with what was really said:
                python3 tools/meeting_lab.py score meeting.json transcript.txt
              (or a meeting from the phone: score meeting.json http://127.0.0.1:5055/api/meetings/<id>)
  4. play     send a recording to the phone app the way the keychain does, and score what comes out
              (`adb forward tcp:5066 tcp:8765`; the app treats it as a test: no note, the real keychain isn't touched):
                python3 tools/meeting_lab.py play meeting.wav --speed 20 --drop 300:20 --pause 600:10

Scoring ignores spelling differences (Hindi written with other vowel signs, "machine" / "मशीन"): two words
count as the same when they sound alike.
"""
import argparse
import difflib
import json
import math
import os
import pathlib
import re
import socket
import struct
import subprocess
import sys
import threading
import time
import urllib.parse
import urllib.request

import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from audio_lab import RATE, active_rms, make_noise, read_wav, wav_bytes  # noqa: E402

SCRIPT = pathlib.Path(__file__).resolve().parent / "meeting_script.json"
PITCH = {"A": 1.0, "B": 0.93, "C": 1.07, "D": 0.88}                 # one synthetic voice, four "people"
FRAME_BYTES = 1024                                                  # 32 ms per message
DISTANCE_M = {"A": 0.7, "B": 1.4, "C": 1.8, "D": 1.1}               # around a table, keychain in front of A


# ----------------------------------------------------------------------------- voices
def cmd_voices(a):
    lines = json.loads(SCRIPT.read_text())["lines"]
    out = pathlib.Path(a.clips)
    out.mkdir(parents=True, exist_ok=True)
    for i, l in enumerate(lines):
        dst = out / f"{i:02d}.wav"
        if dst.exists() and dst.stat().st_size > 5000:
            continue
        raw = urllib.request.urlopen(f"{a.phone}/api/diag/voice.wav?lang={l['lang']}&text=" + urllib.parse.quote(l["text"]), timeout=40).read()
        tmp = out / "raw.tmp.wav"
        tmp.write_bytes(raw)
        p = PITCH[l["speaker"]]
        subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", str(tmp), "-af",
                        f"aresample=48000,asetrate={int(48000 * p)},aresample=16000,silenceremove=start_periods=1:start_threshold=-50dB",
                        "-ac", "1", "-ar", "16000", "-sample_fmt", "s16", str(dst)], check=True)
        tmp.unlink()
    print(f"{len(lines)} sentences in {out}")


# ----------------------------------------------------------------------------- the room
def room(rng, rt60=0.45, direct=1.0, wet=0.35):
    """A simple room: the direct sound plus a decaying echo tail."""
    n = int(rt60 * RATE)
    t = np.arange(n) / RATE
    tail = rng.standard_normal(n) * 10 ** (-3 * t / rt60)
    tail[: int(0.004 * RATE)] = 0
    tail /= math.sqrt(np.sum(tail ** 2)) + 1e-12
    h = wet * tail
    h[0] = direct
    return h


def convolve(x, h):
    n = 1 << math.ceil(math.log2(len(x) + len(h)))
    return np.fft.irfft(np.fft.rfft(x, n) * np.fft.rfft(h, n), n)[: len(x) + len(h) - 1]


def build(clips_dir, minutes, noise_spl=40.0, seed=1, voice_spl=62.0):
    """@return (audio in int16 units as the phone receives it, [{lang, speaker, text, start, end}])"""
    rng = np.random.default_rng(seed)
    lines = json.loads(SCRIPT.read_text())["lines"]
    clips = [read_wav(pathlib.Path(clips_dir) / f"{i:02d}.wav") for i in range(len(lines))]
    rooms = {s: room(rng, wet=0.25 + 0.2 * DISTANCE_M[s]) for s in PITCH}
    total = int(minutes * 60 * RATE)
    speech = np.zeros(total)
    said, t, lap = [], int(1.0 * RATE), 0
    order = list(range(len(lines)))
    while t < total:
        for i in order:
            c, l = clips[i], lines[i]
            s = c / (active_rms(c) + 1e-9) * 32768 * 10 ** ((voice_spl - 20 * math.log10(DISTANCE_M[l["speaker"]]) - 114) / 20)
            s = convolve(s, rooms[l["speaker"]])
            if t + len(s) > total:
                t = total
                break
            speech[t: t + len(s)] += s
            said.append(dict(lang=l["lang"], speaker=l["speaker"], text=l["text"], mix=bool(l.get("mix")),
                             start=round(t / RATE, 2), end=round((t + len(c)) / RATE, 2)))
            # people answer quickly, sometimes think for a moment, sometimes nobody says anything
            gap = rng.choice([rng.uniform(0.15, 0.5), rng.uniform(0.5, 1.3), rng.uniform(2, 6)], p=[0.5, 0.42, 0.08])
            t += len(c) + int(gap * RATE)
        lap += 1
        order = list(rng.permutation(len(lines)))              # later rounds: same sentences, new order
    noise = make_noise("pink", total, rng) * 32768 * 10 ** ((noise_spl - 114) / 20)
    hiss = rng.standard_normal(total) * 32768 * 10 ** (-81 / 20)
    return np.clip(np.round(speech + noise + hiss), -32768, 32767), said


def cmd_build(a):
    x, said = build(a.clips, a.minutes, a.noise, a.seed)
    pathlib.Path(a.out).write_bytes(wav_bytes(x))
    meta = pathlib.Path(a.out).with_suffix(".json")
    meta.write_text(json.dumps(dict(seconds=len(x) / RATE, lines=said), ensure_ascii=False, indent=1))
    words = sum(len(l["text"].split()) for l in said)
    print(f"{a.out}: {len(x) / RATE / 60:.1f} min, {len(said)} sentences, {words} words, "
          f"talking {sum(l['end'] - l['start'] for l in said) / (len(x) / RATE):.0%} of the time")


# ----------------------------------------------------------------------------- scoring
CONS = dict(zip("कखगघङचछजझञटठडढणतथदधनपफबभमयरलळवशषसह",
                "k k g g n c c j j n t t d d n t t d d n p f b b m y r l l v s s s h".split()))
VOW = {"अ": "a", "आ": "a", "इ": "i", "ई": "i", "उ": "u", "ऊ": "u", "ऋ": "ri", "ए": "e", "ऐ": "e", "ओ": "o", "औ": "o", "ऑ": "o", "ॲ": "e",
       "ा": "a", "ि": "i", "ी": "i", "ु": "u", "ू": "u", "ृ": "ri", "े": "e", "ै": "e", "ो": "o", "ौ": "o", "ॉ": "o", "ॅ": "e", "ं": "n", "ँ": "n"}
DIGITS = {str(i): w for i, w in enumerate("zero one two three four five six seven eight nine".split())}


def sound(word):
    """A rough 'how does it sound' key: the same for मशीन and machine, for हफ़्ते and हफ्ते."""
    w = word.lower().replace("़", "").replace("\u200d", "").replace("\u200c", "")
    if any("ऀ" <= ch <= "ॿ" for ch in w):
        w = "".join(CONS.get(ch, VOW.get(ch, "")) for ch in w)
    else:
        for x, y in (("sch", "sk"), ("sh", "s"), ("tion", "sn"), ("chi", "si"), ("ch", "c"), ("ck", "k"), ("ph", "f"), ("th", "t"),
                     ("wh", "v"), ("w", "v"), ("x", "ks"), ("qu", "kv"), ("q", "k"), ("z", "j"), ("ee", "i"), ("oo", "u"), ("gh", "g")):
            w = w.replace(x, y)
        w = re.sub(r"c(?=[eiy])", "s", w)
        w = re.sub(r"c(?![eiy])", "k", w) if "ch" not in word.lower() else w
    w = re.sub(r"(.)\1+", r"\1", w)
    head = w[:1]
    skeleton = head + re.sub(r"[aeiouyh]", "", w[1:])
    return re.sub(r"(.)\1+", r"\1", skeleton), w


def tokens(text):
    text = re.sub(r"\[\d+:\d+(:\d+)?\]|\(unclear\)|\[unclear\]", " ", text)
    text = re.sub(r"[।॥]", " ", text)
    return [w for w in re.sub(r"[^\w\sऀ-ॿ]", " ", text).split() if w]


_cache = {}


def alike(a, b):
    if a == b:
        return True
    k = (a, b)
    if k not in _cache:
        (sa, fa), (sb, fb) = sound(a), sound(b)
        _cache[k] = (sa == sb and len(sa) > 1) or difflib.SequenceMatcher(None, fa, fb).ratio() >= 0.75 \
            or (len(sa) > 2 and len(sb) > 2 and difflib.SequenceMatcher(None, sa, sb).ratio() >= 0.8)
    return _cache[k]


def score(said, text, band=400):
    """Align the transcript with what was said. @return dict of shares, overall and per language."""
    ref, lang = [], []
    for l in said:
        for w in tokens(l["text"]):
            ref.append(w)
            lang.append(l["lang"])
    hyp = tokens(text)
    n, m = len(ref), len(hyp)
    # Needleman-Wunsch with traceback, limited to a band around the diagonal
    INF = 10 ** 9
    prev = {j: j for j in range(0, min(m, band) + 1)}
    back = []
    for i in range(1, n + 1):
        mid = int(i * m / max(1, n))
        lo, hi = max(0, mid - band), min(m, mid + band)
        cur, b = {}, {}
        for j in range(lo, hi + 1):
            best, how = prev.get(j, INF) + 1, "D"                       # a word that was said is missing
            if j > 0:
                v = cur.get(j - 1, INF) + 1                              # an extra word
                if v < best:
                    best, how = v, "I"
                v = prev.get(j - 1, INF) + (0 if alike(ref[i - 1], hyp[j - 1]) else 1)
                if v < best or (v == best and how != "S"):
                    best, how = v, "S"
            cur[j], b[j] = best, how
        back.append(b)
        prev = cur
    hit = [False] * n
    extra = 0
    i, j = n, m
    while i > 0:
        how = back[i - 1].get(j, "D")
        if how == "S":
            hit[i - 1] = alike(ref[i - 1], hyp[j - 1])
            extra += not hit[i - 1]
            i, j = i - 1, j - 1
        elif how == "I":
            extra += 1
            j -= 1
        else:
            i -= 1
    extra += j
    out = dict(words_said=n, words_written=m, right=sum(hit) / max(1, n), wrong_or_extra=extra / max(1, m))
    for lg in ("en", "hi", "mr"):
        idx = [k for k in range(n) if lang[k] == lg]
        if idx:
            out[lg] = sum(hit[k] for k in idx) / len(idx)
    out["longest_repeat"] = longest_repeat(hyp)
    return out


def longest_repeat(words):
    """Most times in a row that the same 1-6 words come back."""
    best = 1
    for size in range(1, 7):
        same = 0
        for i in range(size, len(words) - size + 1):
            same = same + 1 if words[i:i + size] == words[i - size:i] else 0
            if same:
                best = max(best, (same - 1 + 2 * size) // size)
    return best


def show(name, s):
    langs = "  ".join(f"{k} {s[k]:4.0%}" for k in ("en", "hi", "mr") if k in s)
    print(f"{name:34} right {s['right']:4.0%}  ({langs})  wrong/extra {s['wrong_or_extra']:4.0%}  "
          f"words {s['words_written']}/{s['words_said']}  longest repeat x{s['longest_repeat']}")


def cmd_score(a):
    said = json.loads(pathlib.Path(a.meeting).read_text())["lines"]
    if a.transcript.startswith("http"):
        o = json.load(urllib.request.urlopen(a.transcript, timeout=30))
        text = o.get("transcript", "")
    else:
        text = pathlib.Path(a.transcript).read_text()
    show(a.name or os.path.basename(a.transcript), score(said, text))


# ----------------------------------------------------------------------------- a stand-in keychain
class Link:
    """The keychain's end of the WebSocket (RFC 6455, client frames masked)."""

    def __init__(self, url, log):
        u = urllib.parse.urlparse(url)
        self.s = socket.create_connection((u.hostname, u.port), timeout=10)
        self.s.sendall((f"GET {u.path or '/'} HTTP/1.1\r\nHost: {u.netloc}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        "Sec-WebSocket-Key: a2V5Y2hhaW4tbGFiLTEyMw==\r\nSec-WebSocket-Version: 13\r\n\r\n").encode())
        head = b""
        while b"\r\n\r\n" not in head:
            head += self.s.recv(1)
        assert b" 101 " in head.split(b"\r\n")[0], head
        self.s.settimeout(None)
        self.log, self.open = log, True
        self.lock = threading.Lock()
        threading.Thread(target=self.reader, daemon=True).start()
        threading.Thread(target=self.alive, daemon=True).start()

    def send(self, data):
        op = 0x81 if isinstance(data, str) else 0x82
        data = data.encode() if isinstance(data, str) else data
        n = len(data)
        head = bytes([op, 0x80 | n]) if n < 126 else bytes([op, 0x80 | 126]) + struct.pack(">H", n)
        with self.lock:
            self.s.sendall(head + b"\0\0\0\0" + data)               # an all-zero mask is a valid mask

    def alive(self):
        while self.open:                                                # the app gives up on a link that is silent for 45 s
            time.sleep(5)
            try:
                self.send("PING")
            except OSError:
                return

    def take(self, n):
        b = b""
        while len(b) < n:
            x = self.s.recv(n - len(b))
            if not x:
                raise EOFError
            b += x
        return b

    def reader(self):
        try:
            while True:
                op, n = self.take(2)
                n &= 0x7F
                if n == 126:
                    n = struct.unpack(">H", self.take(2))[0]
                elif n == 127:
                    n = struct.unpack(">Q", self.take(8))[0]
                data = self.take(n)
                if op & 15 == 1:
                    self.log(data.decode("utf-8", "replace"))
                elif op & 15 == 8:
                    break
        except (EOFError, OSError):
            pass
        self.open = False

    def close(self):
        self.open = False
        try:
            self.s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.s.close()


def cmd_play(a):
    x = read_wav(a.wav)
    pcm = np.clip(x, -32768, 32767).astype("<i2").tobytes()
    if a.seconds:
        pcm = pcm[:int(a.seconds * RATE) * 2]
    t0 = time.time()
    got = []

    def log(line):
        got.append((time.time() - t0, line))
        if a.verbose or not line.startswith(("PARTIAL:", "WELCOME", "NP:")):
            print(f"  {time.time() - t0:7.1f} s  <- {line[:150]!r}", flush=True)

    marks = {}
    for kind, items in (("drop", a.drop), ("pause", a.pause)):
        for m in items or []:
            at, length = (float(v) for v in m.split(":"))
            marks.setdefault(int(at * RATE) * 2 // FRAME_BYTES, []).append((kind, length))
    def connect(first):
        ln = Link(a.url, log)
        ln.send("HELLO " + json.dumps(dict(fw="lab", bench=True)))
        ln.send(first)
        return ln

    link = connect("REC:START:NOTE")
    begin = time.time()
    lost = 0.0                                                          # time spent in pauses and without a link
    k = 0
    while k < len(pcm) // FRAME_BYTES:
        for kind, length in marks.get(k, []):
            t = time.time()
            if kind == "pause":
                link.send("REC:PAUSE")
                time.sleep(length)
                link.send("REC:RESUME")
            else:
                link.close()
                print(f"  {time.time() - t0:7.1f} s  link dropped for {length:.0f} s", flush=True)
                time.sleep(length)
                link = connect("REC:CONTINUE:NOTE")
            lost += time.time() - t
        try:
            if not link.open:
                raise OSError("closed")
            link.send(b"\x01" + pcm[k * FRAME_BYTES:(k + 1) * FRAME_BYTES])
        except OSError:                                                 # the app is gone: like the keychain, try again for 100 s
            t = time.time()
            link.close()
            print(f"  {t - t0:7.1f} s  LINK LOST at second {k * FRAME_BYTES / 2 / RATE:.0f} of the meeting", flush=True)
            while True:
                time.sleep(2.5)
                try:
                    link = connect("REC:CONTINUE:NOTE")
                    break
                except (OSError, AssertionError, IndexError):
                    if time.time() - t > 100:
                        return print(f"  {time.time() - t0:7.1f} s  no answer for 100 s: the keychain would stop here", flush=True)
            k += int((time.time() - t) * a.speed * RATE * 2 / FRAME_BYTES)         # people went on talking in the meantime
            print(f"  {time.time() - t0:7.1f} s  connected again after {time.time() - t:.0f} s", flush=True)
            continue
        k += 1
        due = begin + lost + k * FRAME_BYTES / 2 / RATE / a.speed
        if due > time.time():
            time.sleep(due - time.time())
    if a.leave:                                                         # switched off in the middle: no REC:END
        link.close()
        return print("left without finishing")
    link.send("REC:CANCEL" if a.cancel else "REC:END")
    end = time.time()
    print(f"  {end - t0:7.1f} s  sent {len(pcm) / 2 / RATE:.0f} s of audio, now waiting for the notes", flush=True)
    if a.cancel:
        time.sleep(2)
        return
    while time.time() - end < a.wait and link.open:
        if any(t > end - t0 and l.startswith(("REPLY:NOTE:", "ERR:", "NOTIF:")) and "MEETING SAVED" not in l for t, l in got):
            break
        time.sleep(0.2)
    print(f"  notes after {time.time() - end:.1f} s", flush=True)
    time.sleep(1)
    meetings = [m for m in json.load(urllib.request.urlopen(a.phone + "/api/meetings", timeout=30)) if m["test"]]
    if not meetings:
        return print("no test meeting on the phone")
    d = json.load(urllib.request.urlopen(f"{a.phone}/api/meetings/{meetings[-1]['id']}", timeout=60))
    if a.out:
        pathlib.Path(a.out).write_text(json.dumps(d, ensure_ascii=False, indent=1))
    res = {}
    for w in d["windows"]:
        res[w["result"]] = res.get(w["result"], 0) + 1
    print(f"meeting {d['id']}: {d['seconds']} s, {len(d['windows'])} parts {res}, understood {d['understood_pct']}%, received {d['received_pct']}%, {d['engine']}")
    truth = pathlib.Path(a.wav).with_suffix(".json")
    if truth.exists() and not a.seconds:
        show("spoken and written down", score(json.loads(truth.read_text())["lines"], d["transcript"]))
    if a.delete:
        urllib.request.urlopen(urllib.request.Request(f"{a.phone}/api/meetings/{d['id']}", method="DELETE"), timeout=30)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    v = sub.add_parser("voices")
    v.add_argument("--clips", required=True)
    v.add_argument("--phone", default="http://127.0.0.1:5055")
    b = sub.add_parser("build")
    b.add_argument("--clips", required=True)
    b.add_argument("--minutes", type=float, default=5)
    b.add_argument("--noise", type=float, default=40, help="room noise in dB SPL (quiet office 40, busy 50)")
    b.add_argument("--seed", type=int, default=1)
    b.add_argument("--out", required=True)
    s = sub.add_parser("score")
    s.add_argument("meeting")
    s.add_argument("transcript")
    s.add_argument("--name")
    y = sub.add_parser("play")
    y.add_argument("wav")
    y.add_argument("--url", default="ws://127.0.0.1:5066/bench")
    y.add_argument("--phone", default="http://127.0.0.1:5055")
    y.add_argument("--speed", type=float, default=1, help="1 = like a real meeting")
    y.add_argument("--seconds", type=float, help="only the first part of the file")
    y.add_argument("--drop", action="append", metavar="AT:FOR", help="lose the link at this second, for this long")
    y.add_argument("--pause", action="append", metavar="AT:FOR")
    y.add_argument("--leave", action="store_true", help="disappear at the end instead of finishing")
    y.add_argument("--cancel", action="store_true", help="discard at the end")
    y.add_argument("--wait", type=float, default=900)
    y.add_argument("--out", help="save the meeting's details (JSON)")
    y.add_argument("--delete", action="store_true", help="remove the test recording from the phone afterwards")
    y.add_argument("--verbose", action="store_true")
    a = p.parse_args()
    {"voices": cmd_voices, "build": cmd_build, "score": cmd_score, "play": cmd_play}[a.cmd](a)


if __name__ == "__main__":
    main()
