"""HTTP side: REST API + the mobile app (installable PWA) static files.

Runs in a background thread next to the asyncio WebSocket server and talks to
the Hub through thread-safe helpers.
"""

from __future__ import annotations

import io
import json
import logging
import os
import queue
import tarfile
import threading

from flask import Flask, Response, jsonify, request, send_file, send_from_directory, stream_with_context
from werkzeug.serving import make_server

from . import llm
from .config import BASE_DIR, CONFIG, STATIC_DIR, update_env
from .discovery import lan_addresses
from .hub import HUB
from .stt import STT

app = Flask(__name__, static_folder=str(STATIC_DIR), static_url_path="/static")
app.config["JSON_SORT_KEYS"] = False


def _err(msg: str, code: int = 400):
    return jsonify({"ok": False, "error": msg}), code


@app.after_request
def _no_cache(resp):
    # The app shell is tiny; always fetch fresh so updates show up immediately.
    if request.path.startswith("/api/") or request.path in ("/", "/sw.js"):
        resp.headers["Cache-Control"] = "no-store"
    elif request.path.startswith("/static/") or request.path.endswith(".webmanifest"):
        resp.headers["Cache-Control"] = "no-cache"   # revalidate (cheap 304) so updates show at once
    return resp


# --------------------------------------------------------------------------- #
# App shell
# --------------------------------------------------------------------------- #
@app.get("/")
def index():
    return send_from_directory(STATIC_DIR, "index.html")


@app.get("/sw.js")
def service_worker():
    resp = send_from_directory(STATIC_DIR, "sw.js", mimetype="application/javascript")
    resp.headers["Service-Worker-Allowed"] = "/"
    return resp


@app.get("/manifest.webmanifest")
def manifest():
    return send_from_directory(STATIC_DIR, "manifest.webmanifest",
                               mimetype="application/manifest+json")


# --------------------------------------------------------------------------- #
# Live channel (Server-Sent Events) + commands — same origin as the app, so it
# works through any browser, tunnel or reverse proxy (one port only).
# --------------------------------------------------------------------------- #
@app.get("/api/live")
def live():
    cid = HUB.sse_register()
    peer = request.remote_addr
    HUB.log("app", f"mobile app connected ({peer})")

    @stream_with_context
    def gen():
        try:
            hello = {"t": "hello", "cid": cid, **HUB.snapshot(), "events": list(HUB.events)[-150:]}
            yield f"data: {json.dumps(hello, ensure_ascii=False)}\n\n"
            q = HUB.sse[cid]["q"]
            while True:
                try:
                    data = q.get(timeout=12)
                    yield f"data: {data}\n\n"
                except queue.Empty:
                    yield ": keep-alive\n\n"
        finally:
            HUB.sse_unregister(cid)
            HUB.log("app", f"mobile app disconnected ({peer})")
            if HUB.loop and HUB.device is not None:
                HUB.loop.call_soon_threadsafe(lambda: HUB.spawn(HUB.update_mirror()))

    return Response(gen(), mimetype="text/event-stream",
                    headers={"Cache-Control": "no-store", "X-Accel-Buffering": "no"})


@app.post("/api/cmd")
def command():
    body = request.get_json(silent=True) or {}
    meta = HUB.sse.get(int(body.get("cid", 0) or 0), {})
    reply = HUB.run_sync(HUB.app_command(body, meta), timeout=10)
    return jsonify(reply or {"ok": True})


# --------------------------------------------------------------------------- #
# Status / diagnostics
# --------------------------------------------------------------------------- #
@app.get("/api/status")
def status():
    snap = HUB.snapshot()
    snap["server"]["addresses"] = lan_addresses()
    return jsonify(snap)


@app.get("/api/events")
def events():
    return jsonify(list(HUB.events))


@app.get("/api/diag")
def diag():
    data_ok = os.access(CONFIG.data_dir, os.W_OK)
    dev = HUB.device_info
    checks = [
        {"id": "server", "label": "Phone server running", "ok": True,
         "detail": f"ws :{CONFIG.ws_port} · http :{CONFIG.http_port}"},
        {"id": "key", "label": "NVIDIA API key", "ok": bool(CONFIG.nvidia_api_key),
         "detail": CONFIG.masked_key() or "not set — add it in Settings"},
        {"id": "stt", "label": "Speech model (Vosk)", "ok": STT.model_present(),
         "detail": ("loaded" if STT.loaded else "present, loads on first use")
         if STT.model_present() else (STT.error or f"missing: {CONFIG.vosk_model_dir}")},
        {"id": "sttmode", "label": "Speech recognition", "ok": CONFIG.stt_mode != "cloud" or bool(CONFIG.nvidia_api_key),
         "detail": (f"cloud: {llm.speech_engine()} (English, Hindi, Marathi; offline English fallback)"
                    if CONFIG.stt_mode == "cloud" else "offline Vosk (English only)")},
        {"id": "data", "label": "Data folder writable", "ok": data_ok, "detail": str(CONFIG.data_dir)},
        {"id": "device", "label": "Keychain connected", "ok": bool(dev.get("connected")),
         "detail": (f"{dev.get('ip')} · fw {dev.get('fw', '?')} · {dev.get('rssi', '?')} dBm"
                    if dev.get("connected") else "not connected")},
    ]
    return jsonify({"checks": checks, "mic": HUB.mic, "metrics": HUB.metrics})


@app.post("/api/diag/llm")
def diag_llm():
    res = llm.ping()
    return jsonify({"ok": res.ok, "latency_ms": res.latency_ms,
                    "reply": res.text, "error": res.error, "model": CONFIG.nvidia_model})


@app.post("/api/diag/gemini")
def diag_gemini():
    """Check the Gemini key with one second of silence (no speech is sent)."""
    import io
    import wave
    if not CONFIG.gemini_api_key:
        return jsonify({"ok": False, "error": "No Gemini key set"})
    b = io.BytesIO()
    with wave.open(b, "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(16000); w.writeframes(b"\0\0" * 16000)
    res = llm.gemini_transcribe(b.getvalue(), "en")
    return jsonify({"ok": res.ok, "error": res.error, "latency_ms": res.latency_ms, "model": CONFIG.gemini_model})


@app.post("/api/diag/stt")
def diag_stt():
    ok = STT.load()
    return jsonify({"ok": ok, **STT.status()})


@app.post("/api/diag/replay")
def diag_replay():
    """Body: 16 kHz mono 16-bit WAV. Runs it through the same path as live keychain audio."""
    body = request.get_data()
    i = body.find(b"data", 12, 4096)
    if i < 0 or len(body) <= i + 8:
        return _err("send a WAV file")
    pcm = body[i + 8:]
    mode = "chat" if request.args.get("mode") == "chat" else "note"
    HUB.loop.call_soon_threadsafe(lambda: HUB.spawn(HUB.replay(pcm, mode)))
    return jsonify({"ok": True, "seconds": len(pcm) / 32000})


@app.get("/api/audio/last.wav")
def last_wav():
    if not CONFIG.last_wav.exists():
        return _err("No recording yet", 404)
    return send_file(CONFIG.last_wav, mimetype="audio/wav", max_age=0)


# --------------------------------------------------------------------------- #
# Notes (AI Notes mode)
# --------------------------------------------------------------------------- #
@app.get("/api/notes")
def notes_list():
    return jsonify({"notes": HUB.notes.list(), "last_note": HUB.last_note})


@app.post("/api/notes/save-last")
def notes_save_last():
    ok, why = HUB.save_last_note()
    return jsonify({"ok": ok, "message": why}), (200 if ok else 409)


@app.delete("/api/notes/<note_id>")
def notes_delete(note_id):
    ok = HUB.notes.delete(note_id)
    HUB.emit({"t": "notes_updated"})
    return jsonify({"ok": ok}), (200 if ok else 404)


@app.post("/api/notes/clear")
def notes_clear():
    HUB.notes.clear()
    HUB.log("notes", "all notes cleared from the app")
    HUB.emit({"t": "notes_updated"})
    return jsonify({"ok": True})


@app.get("/api/notes/export")
def notes_export():
    return Response(HUB.notes.export_text(), mimetype="text/plain",
                    headers={"Content-Disposition": "attachment; filename=keychain_notes.txt"})


# --------------------------------------------------------------------------- #
# Ask / chat (AI Chat mode)
# --------------------------------------------------------------------------- #
@app.post("/api/ask")
def ask():
    body = request.get_json(silent=True) or {}
    text = str(body.get("text", "")).strip()[:600]
    mode = "chat" if body.get("mode") == "chat" else "note"
    if not text:
        return _err("Empty question")
    push = bool(body.get("push")) and HUB.device is not None
    res = HUB.run_sync(HUB.answer(text, mode, source="app", job=-1, to_device=False, push=push))
    return jsonify({"ok": res.ok, "reply": res.text, "error": res.error,
                    "latency_ms": res.latency_ms, "last_note": HUB.last_note})


@app.get("/api/chat")
def chat_get():
    return jsonify(HUB.chat.all())


@app.post("/api/chat")
def chat_post():
    body = request.get_json(silent=True) or {}
    body["mode"] = "chat"
    text = str(body.get("message") or body.get("text") or "").strip()[:600]
    if not text:
        return _err("Empty message")
    push = bool(body.get("push", True)) and HUB.device is not None
    res = HUB.run_sync(HUB.answer(text, "chat", source="app", job=-1, to_device=False, push=push))
    return jsonify({"ok": res.ok, "reply": res.text, "error": res.error,
                    "latency_ms": res.latency_ms})


@app.post("/api/chat/reset")
def chat_reset():
    topic = HUB.new_chat_topic()
    if HUB.device is not None:
        HUB.device_send_threadsafe("CHAT_RESET")
    return jsonify({"ok": True, "topic": topic})


@app.post("/api/chat/clear")
def chat_clear():
    HUB.chat.clear()
    HUB.log("chat", "chat history cleared from the app")
    HUB.emit({"t": "chat_updated"})
    return jsonify({"ok": True})


# --------------------------------------------------------------------------- #
# Settings
# --------------------------------------------------------------------------- #
@app.get("/api/settings")
def settings_get():
    return jsonify({
        "model": CONFIG.nvidia_model,
        "api_key": CONFIG.masked_key(),
        "api_key_set": bool(CONFIG.nvidia_api_key),
        "vosk_model_dir": str(CONFIG.vosk_model_dir),
        "data_dir": str(CONFIG.data_dir),
        "addresses": lan_addresses(),
        "ws_port": CONFIG.ws_port,
        "http_port": CONFIG.http_port,
        "engine": "laptop",
        "language": CONFIG.language,
        "languages": ["auto", "en", "hi", "mr"],
        "stt": CONFIG.stt_mode,
        "stt_model": CONFIG.stt_model,
        "gemini_key": CONFIG.masked_gemini_key(),
        "gemini_key_set": bool(CONFIG.gemini_api_key),
        "gemini_model": CONFIG.gemini_model,
        "speech_engine": llm.speech_engine(),
    })


@app.post("/api/settings")
def settings_post():
    body = request.get_json(silent=True) or {}
    updates = {}
    if str(body.get("api_key", "")).strip():          # write-only: blank keeps current key
        updates["NVIDIA_API_KEY"] = str(body["api_key"]).strip()
    if str(body.get("model", "")).strip():
        updates["NVIDIA_MODEL"] = str(body["model"]).strip()
    if str(body.get("vosk_model_dir", "")).strip():
        updates["VOSK_MODEL_DIR"] = str(body["vosk_model_dir"]).strip()
    if str(body.get("gemini_key", "")).strip():           # write-only, like the NVIDIA key
        updates["GEMINI_API_KEY"] = str(body["gemini_key"]).strip()
    if body.get("language") in ("auto", "en", "hi", "mr"):
        updates["LANGUAGE"] = body["language"]
    if body.get("stt") in ("cloud", "offline"):
        updates["STT_MODE"] = body["stt"]
    if not updates:
        return _err("Nothing to update")
    update_env(updates)
    CONFIG.reload()
    if "LANGUAGE" in updates and HUB.device is not None:
        HUB.device_send_threadsafe("LANG:" + ("en" if CONFIG.language == "auto" else CONFIG.language))
    HUB.log("settings", "updated " + ", ".join(sorted(updates)))
    return settings_get()


# --------------------------------------------------------------------------- #
# Phone (Termux) installer:  curl -fsSL http://<this-server>:5000/setup/termux.sh | bash
# --------------------------------------------------------------------------- #
_BUNDLE_SKIP_DIRS = {"data", "__pycache__", "build"}
_BUNDLE_SKIP_FILES = {".env", ".env.tmp"}


@app.get("/setup/termux.sh")
def termux_script():
    script = (BASE_DIR / "termux_setup.sh").read_text(encoding="utf-8")
    source = request.host_url.rstrip("/")
    return Response(script.replace("__SOURCE__", source), mimetype="text/x-shellscript")


@app.get("/setup/bundle.tar.gz")
def termux_bundle():
    """Server code only - no .env (API key), no notes/chat data."""
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tar:
        for path in sorted(BASE_DIR.rglob("*")):
            rel = path.relative_to(BASE_DIR)
            if any(part in _BUNDLE_SKIP_DIRS for part in rel.parts) or path.name in _BUNDLE_SKIP_FILES:
                continue
            if path.is_file() and not path.name.endswith(".pyc"):
                tar.add(path, arcname=f"phone_server/{rel.as_posix()}", recursive=False)
    HUB.log("setup", f"phone server bundle downloaded by {request.remote_addr}")
    return Response(buf.getvalue(), mimetype="application/gzip",
                    headers={"Content-Disposition": "attachment; filename=ai-keychain-server.tar.gz"})


# --------------------------------------------------------------------------- #
def start_http_server() -> threading.Thread:
    logging.getLogger("werkzeug").setLevel(logging.WARNING)
    server = make_server(CONFIG.host, CONFIG.http_port, app, threaded=True)
    thread = threading.Thread(target=server.serve_forever, name="http", daemon=True)
    thread.start()
    return thread
