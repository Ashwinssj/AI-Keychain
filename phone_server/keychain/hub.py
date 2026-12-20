"""Shared runtime state.

The Hub is the single place that knows about:
  * the keychain connection (at most one device socket)
  * connected mobile-app clients (live channel)
  * the AI pipeline (transcribe -> think -> reply) for both modes
  * the event log shown in the app's Diagnostics page

Everything async runs on one asyncio loop. Blocking work (Vosk, HTTP to
NVIDIA) runs in worker threads, so WebSocket keep-alive pings are never
starved — that starvation was why the keychain kept dropping off the old
server ("keepalive ping timeout").
"""

from __future__ import annotations

import asyncio
import base64
import itertools
import json
import logging
import math
import queue
import time
from array import array
from collections import deque
from logging.handlers import RotatingFileHandler

from . import __version__, llm
from .config import CONFIG
from .store import ChatStore, NotesStore
from . import text as tx
from .stt import MIN_SECONDS, SAMPLE_RATE, STT, condition, write_wav
import io
import wave

log = logging.getLogger("keychain")


def setup_logging() -> None:
    fmt = logging.Formatter("%(asctime)s %(message)s", "%H:%M:%S")
    root = logging.getLogger("keychain")
    root.setLevel(logging.INFO)
    if not root.handlers:
        console = logging.StreamHandler()
        console.setFormatter(fmt)
        root.addHandler(console)
        fileh = RotatingFileHandler(CONFIG.log_file, maxBytes=1_000_000, backupCount=2, encoding="utf-8")
        fileh.setFormatter(logging.Formatter("%(asctime)s %(message)s"))
        root.addHandler(fileh)


def _level_from_pcm(chunk: bytes) -> int:
    """0..100 loudness meter (dBFS mapped from -60..-6)."""
    a = array("h")
    a.frombytes(chunk[: len(chunk) - (len(chunk) % 2)])
    if not a:
        return 0
    peak = max(abs(min(a)), abs(max(a)))
    db = 20 * math.log10(max(peak, 1) / 32768.0)
    return int(max(0, min(100, (db + 60) / 54 * 100)))


class Recording:
    """State of one recording (a chat turn or a whole meeting), filled piece by piece."""

    def __init__(self, mode: str = "note") -> None:
        self.mode = mode
        self.recording = True
        self.audio = bytearray()        # first 90 s only (mic diagnostics)
        self.seg = bytearray()
        self.seg_ms = self.speech_ms = self.silence_ms = 0
        self.seg_db: list[float] = []
        self.count = 0
        self.total_speech_ms = 0
        self.audio_ms = 0
        self.noise = 400.0
        self.hist: deque = deque(maxlen=190)     # last ~3 s of frame loudness -> room noise floor
        self.floor_db = 40.0
        self.live: list[str] = []
        self.last_piece = ""
        self.error: str | None = None

    def text(self) -> str:
        return " ".join(self.live).strip()


def _wav_bytes(pcm: bytes) -> bytes:
    b = io.BytesIO()
    with wave.open(b, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SAMPLE_RATE)
        w.writeframes(pcm)
    return b.getvalue()


class Hub:
    RESUME_WINDOW_S = 120

    def __init__(self) -> None:
        self.loop: asyncio.AbstractEventLoop | None = None
        self.notes = NotesStore(lambda: CONFIG.notes_file)
        self.chat = ChatStore(lambda: CONFIG.chat_file)
        self.device = None                       # websocket of the keychain
        self.device_info: dict = {"connected": False}
        self.apps: dict = {}                     # websocket -> {"mirror": bool}
        self.sse: dict = {}                      # client id -> {"q": Queue, "mirror": bool}
        self._cid = itertools.count(1)
        self.events: deque = deque(maxlen=400)
        self.pipeline: dict = {"stage": "idle", "mode": "", "heard": "", "reply": "", "error": "", "ts": 0}
        self.last_note: dict | None = None       # last AI-Notes exchange (unsaved until SAVE)
        self.mic: dict = {"level": 0, "last": STT.last_stats.to_dict()}
        self.metrics: dict = {"utterances": 0, "stt_ms": None, "llm_ms": None,
                              "frames": 0, "audio_bytes": 0}
        self.started = time.time()
        self.job = 0                             # current device job id
        self._mirror_on = False
        self._tasks: set = set()
        self._last_level_emit = 0.0
        self._stt_q: asyncio.Queue | None = None      # pieces are transcribed in order
        self.pending_rec: Recording | None = None     # meeting whose keychain link dropped
        self._pending_timer = None
        self.wanted_wifi: tuple[str, float] | None = None   # Wi-Fi choice requested from the app

    # ------------------------------------------------------------------ #
    # Event plumbing
    # ------------------------------------------------------------------ #
    def emit(self, obj: dict) -> None:
        """Broadcast to every app client. Safe from any thread."""
        self._sse_put(obj)
        if not self.loop or not self.apps:
            return
        coro = self._broadcast(obj)
        try:
            running = asyncio.get_running_loop()
        except RuntimeError:
            running = None
        if running is self.loop:
            self.spawn(coro)
        else:
            asyncio.run_coroutine_threadsafe(coro, self.loop)

    async def _broadcast(self, obj: dict, only_mirror: bool = False) -> None:
        if not self.apps:
            return
        data = json.dumps(obj, ensure_ascii=False)
        targets = [ws for ws, meta in list(self.apps.items()) if not only_mirror or meta.get("mirror")]
        await asyncio.gather(*(self._safe_send(ws, data) for ws in targets))

    # Server-Sent Events clients (the mobile app's same-origin live channel)
    def sse_register(self) -> int:
        cid = next(self._cid)
        self.sse[cid] = {"q": queue.Queue(maxsize=400), "mirror": False}
        return cid

    def sse_unregister(self, cid: int) -> None:
        self.sse.pop(cid, None)

    def _sse_put(self, obj: dict, only_mirror: bool = False) -> None:
        if not self.sse:
            return
        data = json.dumps(obj, ensure_ascii=False)
        for meta in list(self.sse.values()):
            if only_mirror and not meta.get("mirror"):
                continue
            try:
                meta["q"].put_nowait(data)
            except queue.Full:
                pass

    def mirror_wanted(self) -> bool:
        return any(m.get("mirror") for m in self.apps.values()) or \
            any(m.get("mirror") for m in self.sse.values())

    @staticmethod
    async def _safe_send(ws, data) -> None:
        try:
            await ws.send(data)
        except Exception:  # noqa: BLE001 — a closing client is not an error
            pass

    def spawn(self, coro) -> asyncio.Task:
        task = asyncio.ensure_future(coro)
        self._tasks.add(task)
        task.add_done_callback(self._tasks.discard)
        return task

    def run_sync(self, coro, timeout: float = 90):
        """Run a coroutine on the hub loop from a worker thread (Flask)."""
        return asyncio.run_coroutine_threadsafe(coro, self.loop).result(timeout)

    def log(self, src: str, msg: str, level: str = "info") -> None:
        entry = {"ts": time.time(), "src": src, "msg": msg, "level": level}
        self.events.append(entry)
        log.info("[%s] %s", src, msg)
        self.emit({"t": "log", **entry})

    # ------------------------------------------------------------------ #
    # Device helpers
    # ------------------------------------------------------------------ #
    async def device_send(self, text: str) -> bool:
        ws = self.device
        if ws is None:
            return False
        try:
            await ws.send(text)
            return True
        except Exception:  # noqa: BLE001
            return False

    def device_send_threadsafe(self, text: str) -> bool:
        if not self.loop or self.device is None:
            return False
        return self.run_sync(self.device_send(text), timeout=5)

    async def update_mirror(self) -> None:
        want = self.mirror_wanted()
        if want != self._mirror_on or want:
            self._mirror_on = want
            await self.device_send(f"MIRROR:{1 if want else 0}")

    def on_audio(self, chunk: bytes) -> None:
        self.metrics["audio_bytes"] += len(chunk)
        now = time.monotonic()
        if now - self._last_level_emit >= 0.08:
            self._last_level_emit = now
            lvl = _level_from_pcm(chunk)
            self.mic["level"] = lvl
            self.emit({"t": "level", "v": lvl})

    def on_frame(self, frame: bytes) -> None:
        self.metrics["frames"] += 1
        if self.mirror_wanted():
            payload = {"t": "fb", "d": base64.b64encode(frame).decode()}
            self._sse_put(payload, only_mirror=True)
            if self.apps:
                self.spawn(self._broadcast(payload, only_mirror=True))

    def set_device_info(self, **info) -> None:
        self.device_info.update(info)
        self.device_info["last_seen"] = time.time()
        self.emit({"t": "device", "device": self.device_info})

    # ------------------------------------------------------------------ #
    # Pipeline
    # ------------------------------------------------------------------ #
    def set_stage(self, stage: str, **kw) -> None:
        if stage in ("listening", "transcribing"):
            self.pipeline.update(heard="", reply="", error="")
        self.pipeline.update(stage=stage, ts=time.time(), **kw)
        self.emit({"t": "pipeline", "pipeline": self.pipeline})

    def new_job(self) -> int:
        self.job += 1
        return self.job

    def is_current(self, job: int | None) -> bool:
        return job is None or job == self.job

    @property
    def live_file(self):
        return CONFIG.data_dir / "meeting_live.txt"

    # ------------------------------------------------------------------ #
    # Piece-by-piece speech: split at pauses, transcribe each piece at once
    # ------------------------------------------------------------------ #
    def _enqueue(self, coro) -> None:
        if self._stt_q is None:
            self._stt_q = asyncio.Queue()
            self.spawn(self._stt_worker())
        self._stt_q.put_nowait(coro)

    async def _stt_worker(self) -> None:
        while True:
            coro = await self._stt_q.get()
            try:
                await coro
            except Exception as exc:  # noqa: BLE001
                self.log("stt", f"piece failed: {exc}", "warn")

    def rec_feed(self, rec: Recording, pcm: bytes) -> None:
        if len(rec.audio) < SAMPLE_RATE * 2 * 90:
            rec.audio.extend(pcm)
        rec.seg.extend(pcm)
        a = array("h")
        a.frombytes(pcm[: len(pcm) - (len(pcm) % 2)])
        if not a:
            return
        rms = math.sqrt(sum(v * v for v in a) / len(a))
        ms = len(a) * 1000 // SAMPLE_RATE
        rec.seg_ms += ms
        rec.audio_ms += ms
        db = 20 * math.log10(max(rms, 1))
        rec.seg_db.append(db)
        # Room noise floor = the quietest 15 % of the last ~3 s: follows a fan or hum within a second.
        rec.hist.append(db)
        if len(rec.hist) < 16 or len(rec.seg_db) % 8 == 0:
            h = sorted(rec.hist)
            rec.floor_db = h[int(len(h) * 0.15)]
        if db > max(rec.floor_db + 9, 41.6):
            rec.speech_ms += ms
            rec.total_speech_ms += ms
            rec.silence_ms = 0
        else:
            rec.silence_ms += ms
        if (rec.speech_ms >= 250 and rec.silence_ms >= 550) or rec.seg_ms >= 7000:
            self.rec_cut(rec)

    def rec_cut(self, rec: Recording) -> None:
        piece, speech_ms, db = bytes(rec.seg), rec.speech_ms, sorted(rec.seg_db)
        rec.seg.clear()
        rec.seg_db = []
        rec.seg_ms = rec.speech_ms = rec.silence_ms = 0
        # Speech near the mic swings 20+ dB between syllables and pauses; steady noise or a faint
        # far-away voice swings much less (10th..90th percentile of frame loudness).
        swing = db[int(len(db) * 0.9)] - db[int(len(db) * 0.1)] if len(db) >= 10 else 0
        if speech_ms < 250 or swing < 16:
            return                              # nothing that looks like speech: never sent
        rec.count += 1
        self._enqueue(self._piece(rec, piece, self.job, rec.count, swing, borderline=swing < 22))

    async def _piece(self, rec: Recording, piece: bytes, job: int, idx: int, swing: float, borderline: bool) -> None:
        if job != self.job:
            return
        t = await asyncio.to_thread(self._transcribe_piece, rec, piece, CONFIG.language, rec.text(), borderline)
        if job != self.job or not t:
            return
        rec.live.append(t)
        try:
            with open(self.live_file, "a", encoding="utf-8") as fh:
                fh.write(t + " ")
        except OSError:
            pass
        self.log("stt", f"piece {idx} ({len(piece) / 32000:.1f}s, swing {swing:.0f} dB): {t!r}")
        full = rec.text()
        await self.device_send("PARTIAL:" + llm.oled_safe(tx.for_oled(full[-400:]), 190))
        self.pipeline["heard"] = full
        self.emit({"t": "pipeline", "pipeline": self.pipeline})

    def _transcribe_piece(self, rec: Recording, raw: bytes, lang: str, prior: str, borderline: bool) -> str:
        """Blocking. Cloud speech for every language, offline Vosk as the English fallback."""
        clean, st = condition(raw)
        if st.silent:
            return ""
        if CONFIG.stt_mode == "cloud" and CONFIG.nvidia_api_key:
            wav = _wav_bytes(clean)
            if borderline:
                verdict = llm.clarity(wav)
                if verdict != "CLEAR":
                    self.log("stt", f"skipped an unclear piece ({verdict.lower()} speech)")
                    return ""
            res = llm.transcribe(wav, lang, prior)
            if res.ok:
                t = res.text
                if tx.is_prompt_echo(t) or tx.is_stock_invention(t, borderline) or t.lower() == rec.last_piece.lower() != "":
                    self.log("stt", f"dropped a suspicious piece: {t!r}")
                    return ""
                rec.last_piece = t
                return t
            rec.error = res.error
            self.log("stt", f"cloud speech failed: {res.error}", "warn")
        if lang in ("hi", "mr"):
            rec.error = "Hindi and Marathi recognition needs internet."
            return ""
        try:
            return STT.recognize(clean)
        except RuntimeError as exc:
            rec.error = str(exc)
            return ""

    async def rec_finish(self, rec: Recording, job: int) -> None:
        """Queued after the pieces of this recording, so it sees all of them."""
        self.metrics["utterances"] += 1
        if rec.audio:
            clean, st = condition(bytes(rec.audio))
            if clean:
                await asyncio.to_thread(write_wav, CONFIG.last_wav, clean)
            STT.last_stats = st
            self.mic["last"] = st.to_dict()
            self.emit({"t": "mic", "mic": self.mic})
        if job != self.job:
            return
        text, seconds = rec.text(), rec.audio_ms / 1000
        self.log("stt", f"{rec.count} pieces, {seconds:.0f} s recorded -> {len(text)} characters")
        if not text:
            if seconds < MIN_SECONDS:
                why, short = "Too short. Hold the button while you speak.", "Too short"
            elif rec.error:
                why, short = rec.error, "Needs internet" if "internet" in rec.error else "Couldn't hear - speak closer"
            elif rec.total_speech_ms < 300:
                why, short = "I only heard background noise. Speak closer to the mic.", "Couldn't hear - speak closer"
            else:
                why, short = "I couldn't make out the words. Speak closer to the mic.", "Couldn't hear - speak closer"
            await self._fail(why, job, short)
            self.live_file.unlink(missing_ok=True)
            return
        if rec.mode == "chat":
            await self.device_send("HEARD:" + llm.oled_safe(tx.for_oled(text), 200))
            self.spawn(self.answer(text, "chat", source="keychain", job=job, to_device=True))
        else:
            self.spawn(self.meeting_notes(text, int(seconds), source="keychain", job=job, to_device=True))

    # ------------------------------------------------------------------ #
    # AI Notes = meeting notes (always saved)
    # ------------------------------------------------------------------ #
    async def meeting_notes(self, transcript: str, duration_s: int, *, source: str,
                            job: int | None, to_device: bool) -> llm.LLMResult:
        self.set_stage("thinking", mode="note", heard=transcript)
        if to_device:
            await self.device_send("STAGE:notes")
        res = await asyncio.to_thread(llm.meeting_notes, transcript, CONFIG.language)
        self.metrics["llm_ms"] = res.latency_ms
        parsed = None
        if res.ok:
            a, b = res.text.find("{"), res.text.rfind("}")
            if 0 <= a < b:
                try:
                    parsed = json.loads(res.text[a:b + 1])
                except ValueError:
                    parsed = None
        first = transcript[:60] + ("…" if len(transcript) > 60 else "")
        note = {
            "title": (parsed or {}).get("title") or first,
            "summary": (parsed or {}).get("summary") or (
                res.text if res.ok else f"Notes could not be written ({res.error}). The transcript is saved below."),
            "key_points": list((parsed or {}).get("key_points") or []),
            "decisions": list((parsed or {}).get("decisions") or []),
            "action_items": list((parsed or {}).get("action_items") or []),
            "lang": (parsed or {}).get("language") or "en",
            "transcript": transcript, "duration_s": duration_s, "source": source,
        }
        note = self.notes.add_meeting(note)                 # always saved, even if the AI call failed
        self.live_file.unlink(missing_ok=True)
        self.last_note = {**note, "saved": True}
        self.log("notes", f"meeting notes saved: {note['title']!r} ({duration_s} s, {len(transcript)} chars, "
                          f"AI {res.latency_ms} ms)", "info" if res.ok else "warn")
        self.emit({"t": "notes_updated"})
        self.emit({"t": "last_note", "note": self.last_note})
        self.set_stage("reply", reply=f"{note['title']}\n\n{note['summary']}", error="")
        if to_device and self.is_current(job):
            oled = (parsed or {}).get("oled") or tx.for_oled(note["summary"])
            title = llm.oled_safe(tx.for_oled(note["title"]).upper(), 40)
            await self.device_send("LANG:" + note["lang"])
            await self.device_send("REPLY:NOTE:" + llm.oled_safe(f"{title}\n{oled}"))
            await self.device_send("SAVED")
        return llm.LLMResult(text=note["summary"], ok=True, latency_ms=res.latency_ms)

    # ------------------------------------------------------------------ #
    # AI Chat = a normal conversation
    # ------------------------------------------------------------------ #
    async def answer(self, question: str, mode: str, *, source: str,
                     job: int | None, to_device: bool, push: bool = False) -> llm.LLMResult:
        if mode != "chat":
            return await self.meeting_notes(question, 0, source=source, job=job, to_device=to_device)
        self.set_stage("thinking", mode="chat", heard=question)
        if to_device:
            await self.device_send("STAGE:thinking")
        history = self.chat.context()
        self.chat.add("user", question, source)
        self.emit({"t": "chat_updated"})
        res = await asyncio.to_thread(llm.ask_chat, history, question, CONFIG.language)
        self.metrics["llm_ms"] = res.latency_ms
        self.log("llm", f"chat {res.latency_ms} ms ok={res.ok} -> {(res.text or res.error)[:90]!r}")
        if not res.ok:
            await self._fail(res.error, job if to_device else -1)
            return res
        reply, roman, reply_lang = tx.parse_reply(res.text, CONFIG.language)
        reply = reply or res.text
        res.text = reply
        self.chat.add("assistant", reply, "ai")
        self.emit({"t": "chat_updated"})
        self.set_stage("reply", reply=reply, error="")
        oled = llm.oled_safe(roman or reply)
        if to_device and self.is_current(job):
            await self.device_send("LANG:" + reply_lang)
            await self.device_send(f"REPLY:CHAT:{oled}")
        elif push:
            await self.device_send("LANG:" + reply_lang)
            await self.device_send(f"PUSH:CHAT:{oled}")
        return res

    async def _fail(self, message: str, job: int | None, short: str | None = None) -> None:
        self.set_stage("error", error=message)
        self.log("pipeline", message, "warn")
        if job != -1 and self.is_current(job):
            await self.device_send("ERR:" + llm.oled_safe(short or message, 90))

    # ------------------------------------------------------------------ #
    # Notes / chat actions shared by device and app
    # ------------------------------------------------------------------ #
    def save_last_note(self) -> tuple[bool, str]:
        """Meeting notes are saved automatically; this only confirms it."""
        return (True, "Saved") if self.last_note else (False, "Nothing recorded yet")

    async def replay(self, pcm: bytes, mode: str) -> None:
        """Diagnostic: feed a 16 kHz mono recording through the live pipeline at real-time speed."""
        self.new_job()
        self.live_file.unlink(missing_ok=True)
        rec = Recording("chat" if mode == "chat" else "note")
        self.log("app", f"replaying {len(pcm) / 32000:.1f} s recording ({rec.mode})")
        self.set_stage("listening", mode=rec.mode)
        t0 = time.monotonic()
        for n, off in enumerate(range(0, len(pcm) - 511, 512)):
            self.rec_feed(rec, pcm[off:off + 512])
            wait = t0 + (n + 1) * 0.016 - time.monotonic()
            if wait > 0:
                await asyncio.sleep(wait)
        rec.recording = False
        self.rec_cut(rec)
        self.set_stage("transcribing", mode=rec.mode)
        self._enqueue(self.rec_finish(rec, self.job))

    # a meeting whose keychain link dropped is kept for a while so it can continue
    def park_meeting(self, rec: Recording) -> None:
        rec.recording = False
        self.rec_cut(rec)
        self.pending_rec = rec
        job = self.job
        self.log("notes", f"keychain dropped during a meeting - waiting {self.RESUME_WINDOW_S} s for it to come back", "warn")

        def expire() -> None:
            if self.pending_rec is rec:
                self.pending_rec = None
                self.log("notes", "keychain did not return - writing notes from what was recorded", "warn")
                self._enqueue(self.rec_finish(rec, job))
        self._pending_timer = self.loop.call_later(self.RESUME_WINDOW_S, expire)

    def resume_meeting(self) -> Recording | None:
        rec, self.pending_rec = self.pending_rec, None
        if rec is None:
            return None
        if self._pending_timer:
            self._pending_timer.cancel()
        rec.recording = True
        rec.seg.clear()
        rec.seg_db = []
        rec.seg_ms = rec.speech_ms = rec.silence_ms = 0
        self.log("notes", f"meeting continues after reconnect ({rec.audio_ms // 1000} s so far)")
        return rec

    def new_chat_topic(self) -> int:
        topic = self.chat.new_topic()
        self.log("chat", f"new topic #{topic}")
        self.emit({"t": "chat_updated"})
        return topic

    # ------------------------------------------------------------------ #
    # Commands from the mobile app (WebSocket or POST /api/cmd)
    # ------------------------------------------------------------------ #
    BUTTONS = {"D6", "D7", "D10"}
    ACTIONS = {"tap", "long", "vlong", "down", "up"}

    async def app_command(self, msg: dict, meta: dict) -> dict | None:
        t = msg.get("t")
        offline = {"t": "error", "msg": "Keychain is offline"}
        if t == "ping":
            return {"t": "pong", "id": msg.get("id")}
        if t == "mirror":
            meta["mirror"] = bool(msg.get("on"))
            await self.update_mirror()
            return None
        if t == "btn":
            b, a = str(msg.get("b", "")).upper(), str(msg.get("a", "tap")).lower()
            if b not in self.BUTTONS or a not in self.ACTIONS:
                return {"t": "error", "msg": "Unknown button"}
            if not await self.device_send(f"BTN:{b}:{a}"):
                return offline
            if a != "up":
                self.log("app", f"remote {b} {a}")
            return None
        if t == "mood":
            if not await self.device_send(f"MOOD:{int(msg.get('v', 0)) % 6}"):
                return offline
            return None
        if t == "wifi_add":
            ssid = str(msg.get("ssid", "")).strip()
            pw = str(msg.get("password", ""))
            if not 1 <= len(ssid.encode()) <= 32 or any(c in ssid + pw for c in "\t\r\n"):
                return {"t": "error", "msg": "Network name must be 1-32 characters"}
            if pw and not 8 <= len(pw) <= 63:
                return {"t": "error", "msg": "Wi-Fi passwords are 8-63 characters"}
            if not await self.device_send(f"WIFI:ADD:{ssid}\t{pw}"):
                return offline
            self.log("app", f"added Wi-Fi network {ssid!r} to the keychain")   # password never logged
            return {"t": "toast", "msg": f"Sent {ssid} to the keychain"}
        if t == "wifi_use":
            ssid = str(msg.get("ssid", "")).strip()
            self.wanted_wifi = (ssid, time.time())
            if not await self.device_send(f"WIFI:USE:{ssid}"):
                return offline
            self.log("app", f"keychain Wi-Fi set to {ssid!r}" if ssid else "keychain Wi-Fi set to automatic")
            return {"t": "toast", "msg": f"Keychain switching to {ssid}" if ssid else "Keychain picks the strongest network"}
        if t == "wifi_del":
            ssid = str(msg.get("ssid", "")).strip()
            if not await self.device_send(f"WIFI:DEL:{ssid}"):
                return offline
            self.log("app", f"removed Wi-Fi network {ssid!r} from the keychain")
            return None
        if t == "ask":
            text = str(msg.get("text", "")).strip()[:300]
            mode = "chat" if msg.get("mode") == "chat" else "note"
            if text:
                to_dev = self.device is not None
                job = self.new_job() if to_dev else -1
                self.log("app", f"test question ({mode}): {text[:60]!r}")
                self.spawn(self.answer(text, mode, source="app", job=job, to_device=to_dev))
            return None
        return {"t": "error", "msg": f"Unknown command {t!r}"}

    # ------------------------------------------------------------------ #
    def snapshot(self) -> dict:
        info = dict(self.device_info)
        if info.get("last_seen"):
            info["age_s"] = round(time.time() - info["last_seen"], 1)
        return {
            "server": {"version": __version__, "uptime_s": int(time.time() - self.started),
                       "ws_port": CONFIG.ws_port, "http_port": CONFIG.http_port,
                       "model": CONFIG.nvidia_model, "api_key_set": bool(CONFIG.nvidia_api_key),
                       "lang": CONFIG.language, "stt_mode": CONFIG.stt_mode, "engine": "laptop",
                       "stt": STT.status()},
            "device": info,
            "pipeline": self.pipeline,
            "last_note": self.last_note,
            "mic": self.mic,
            "metrics": self.metrics,
            "counts": {"notes": self.notes.count(), "chat": self.chat.count()},
        }


HUB = Hub()
