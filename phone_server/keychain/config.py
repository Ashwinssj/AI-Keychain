"""Runtime configuration.

Values come from ``phone_server/.env`` first, then the process environment,
then the defaults below. ``CONFIG.reload()`` re-reads the file so changes made
from the mobile app's Settings page take effect without a restart.
"""

from __future__ import annotations

import os
import threading
from dataclasses import dataclass, field
from pathlib import Path

from dotenv import dotenv_values

BASE_DIR = Path(__file__).resolve().parent.parent          # phone_server/
ENV_FILE = BASE_DIR / ".env"
STATIC_DIR = BASE_DIR / "static"

DEFAULT_MODEL = "nvidia/nemotron-3.5-lightning-30b-a3b"
NVIDIA_CHAT_URL = "https://integrate.api.nvidia.com/v1/chat/completions"
SAMPLE_RATE = 16000                                          # matches firmware

# Keys the Settings page is allowed to change.
EDITABLE_KEYS = ("NVIDIA_API_KEY", "NVIDIA_MODEL", "VOSK_MODEL_DIR", "LANGUAGE", "STT_MODE", "GEMINI_API_KEY", "GEMINI_MODEL")
DEFAULT_STT_MODEL = "nvidia/nemotron-3-nano-omni-30b-a3b-reasoning"


def _expand(raw: str | None, default: str) -> Path:
    value = (raw or "").strip() or default
    path = Path(os.path.expanduser(value))
    if not path.is_absolute():
        path = BASE_DIR / path
    return path.resolve()


@dataclass
class Config:
    nvidia_api_key: str = ""
    nvidia_model: str = DEFAULT_MODEL
    stt_model: str = DEFAULT_STT_MODEL
    gemini_api_key: str = ""        # optional: Google Gemini does the speech recognition when set
    gemini_model: str = "gemini-flash-latest"
    language: str = "auto"          # auto | en | hi | mr
    stt_mode: str = "cloud"         # cloud (English, Hindi, Marathi) | offline (English only)
    vosk_model_dir: Path = field(default_factory=lambda: Path.home() / "vosk-model-small-en-us-0.15")
    data_dir: Path = field(default_factory=lambda: BASE_DIR / "data")
    host: str = "0.0.0.0"
    ws_port: int = 8765
    http_port: int = 5000
    discovery_port: int = 8766
    _lock: threading.Lock = field(default_factory=threading.Lock, repr=False)

    # ------------------------------------------------------------------ #
    def reload(self) -> "Config":
        file_vals = dotenv_values(ENV_FILE) if ENV_FILE.exists() else {}

        def get(key: str, default: str = "") -> str:
            val = file_vals.get(key)
            if val is None or val == "":
                val = os.environ.get(key, default)
            return (val or default).strip()

        with self._lock:
            self.nvidia_api_key = get("NVIDIA_API_KEY")
            self.nvidia_model = get("NVIDIA_MODEL", DEFAULT_MODEL) or DEFAULT_MODEL
            self.stt_model = get("STT_MODEL", DEFAULT_STT_MODEL) or DEFAULT_STT_MODEL
            self.gemini_api_key = get("GEMINI_API_KEY")
            self.gemini_model = get("GEMINI_MODEL", "gemini-flash-latest") or "gemini-flash-latest"
            lang = get("LANGUAGE", "auto").lower()
            self.language = lang if lang in ("auto", "en", "hi", "mr") else "auto"
            self.stt_mode = "offline" if get("STT_MODE", "cloud").lower() == "offline" else "cloud"
            self.vosk_model_dir = _expand(get("VOSK_MODEL_DIR"), "~/vosk-model-small-en-us-0.15")
            self.data_dir = _expand(get("DATA_DIR"), str(BASE_DIR / "data"))
            self.host = get("HOST", "0.0.0.0")
            self.ws_port = int(get("PORT", "8765"))
            self.http_port = int(get("HTTP_PORT", "5000"))
            self.discovery_port = int(get("DISCOVERY_PORT", "8766"))
        self.data_dir.mkdir(parents=True, exist_ok=True)
        return self

    # ------------------------------------------------------------------ #
    @property
    def notes_file(self) -> Path:
        return self.data_dir / "notes.json"

    @property
    def chat_file(self) -> Path:
        return self.data_dir / "chat.json"

    @property
    def last_wav(self) -> Path:
        return self.data_dir / "last_utterance.wav"

    @property
    def log_file(self) -> Path:
        return self.data_dir / "server.log"

    def masked_gemini_key(self) -> str:
        key = self.gemini_api_key
        return (f"{key[:6]}…{key[-4:]}" if len(key) > 12 else "set") if key else ""

    def masked_key(self) -> str:
        key = self.nvidia_api_key
        if not key:
            return ""
        return f"{key[:6]}…{key[-4:]}" if len(key) > 12 else "set"


def update_env(updates: dict[str, str]) -> None:
    """Write ``updates`` into .env, keeping every other line (and comments)."""
    lines = ENV_FILE.read_text(encoding="utf-8").splitlines() if ENV_FILE.exists() else []
    pending = {k: v for k, v in updates.items() if k in EDITABLE_KEYS}
    out: list[str] = []
    for line in lines:
        key = line.split("=", 1)[0].strip() if "=" in line and not line.lstrip().startswith("#") else None
        if key in pending:
            out.append(f"{key}={pending.pop(key)}")
        else:
            out.append(line)
    out.extend(f"{k}={v}" for k, v in pending.items())
    tmp = ENV_FILE.with_suffix(".tmp")
    tmp.write_text("\n".join(out) + "\n", encoding="utf-8")
    os.replace(tmp, ENV_FILE)
    try:
        os.chmod(ENV_FILE, 0o600)
    except OSError:
        pass


CONFIG = Config().reload()
