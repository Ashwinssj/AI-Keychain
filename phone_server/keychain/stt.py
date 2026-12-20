"""Offline speech-to-text with Vosk.

The INMP441 delivers quiet audio (real recordings from this keychain peak
around -26 dBFS with a DC offset), so every utterance is DC-corrected and
peak-normalised before recognition. Pure Python (no numpy) so it also runs
in Termux without compiling anything.
"""

from __future__ import annotations

import json
import math
import threading
import wave
from array import array
from dataclasses import dataclass, asdict
from pathlib import Path

from .config import CONFIG, SAMPLE_RATE

MIN_SECONDS = 0.35          # shorter than this is treated as an accidental tap
SILENCE_RMS = 40            # after DC removal; below this there's no speech
TARGET_PEAK = 0.80 * 32767  # normalise loud peaks to -2 dBFS
MAX_GAIN = 24.0


@dataclass
class AudioStats:
    seconds: float = 0.0
    peak_dbfs: float = -120.0
    rms_dbfs: float = -120.0
    dc_offset: int = 0
    gain: float = 1.0
    silent: bool = True

    def to_dict(self) -> dict:
        return {k: (round(v, 2) if isinstance(v, float) else v) for k, v in asdict(self).items()}


def _dbfs(x: float) -> float:
    return 20 * math.log10(max(x, 1e-9) / 32768.0)


def condition(pcm: bytes) -> tuple[bytes, AudioStats]:
    """DC-remove and normalise 16-bit mono PCM. Returns (pcm, stats)."""
    samples = array("h")
    samples.frombytes(pcm[: len(pcm) - (len(pcm) % 2)])
    n = len(samples)
    stats = AudioStats(seconds=n / SAMPLE_RATE)
    if n == 0:
        return b"", stats

    dc = sum(samples) / n
    stats.dc_offset = int(dc)
    peak = 0.0
    acc = 0.0
    centred = [s - dc for s in samples]
    for v in centred:
        a = v if v >= 0 else -v
        if a > peak:
            peak = a
        acc += v * v
    rms = math.sqrt(acc / n)
    stats.peak_dbfs = _dbfs(peak)
    stats.rms_dbfs = _dbfs(rms)
    stats.silent = rms < SILENCE_RMS

    gain = 1.0
    if peak > 0 and not stats.silent:
        gain = min(MAX_GAIN, TARGET_PEAK / peak)
    stats.gain = gain

    out = array("h", (max(-32768, min(32767, int(v * gain))) for v in centred))
    return out.tobytes(), stats


def write_wav(path: Path, pcm: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SAMPLE_RATE)
        w.writeframes(pcm)


def _vosk_module():
    """`vosk` on desktop Linux; `vosk_termux` (same API) on Android/Termux."""
    try:
        import vosk
        return vosk
    except ImportError:
        pass
    try:
        import vosk_termux
        return vosk_termux
    except ImportError:
        return None


class SpeechToText:
    def __init__(self) -> None:
        self._model = None
        self._lock = threading.Lock()
        self.error = ""
        self.last_stats = AudioStats()

    # -------------------------------------------------------------- #
    def model_present(self) -> bool:
        d = CONFIG.vosk_model_dir
        return d.exists() and ((d / "conf" / "model.conf").exists() or (d / "model.conf").exists())

    @property
    def loaded(self) -> bool:
        return self._model is not None

    def load(self) -> bool:
        with self._lock:
            if self._model is not None:
                return True
            vosk = _vosk_module()
            if vosk is None:
                self.error = "vosk is not installed (pip install vosk  /  on Termux: pip install vosk-termux)."
                return False
            Model, SetLogLevel = vosk.Model, vosk.SetLogLevel
            if not self.model_present():
                self.error = (f"Vosk model not found at {CONFIG.vosk_model_dir}. "
                              "Run: python download_vosk_model.py")
                return False
            try:
                SetLogLevel(-1)
                self._model = Model(str(CONFIG.vosk_model_dir))
                self.error = ""
                return True
            except Exception as exc:  # noqa: BLE001
                self.error = f"Could not load Vosk model: {exc}"
                return False

    def status(self) -> dict:
        return {
            "model_dir": str(CONFIG.vosk_model_dir),
            "model_present": self.model_present(),
            "loaded": self.loaded,
            "error": self.error,
        }

    # -------------------------------------------------------------- #
    def recognize(self, clean: bytes) -> str:
        """Offline English recognition of already-conditioned PCM (blocking)."""
        if not self.load():
            raise RuntimeError(self.error)
        rec = _vosk_module().KaldiRecognizer(self._model, SAMPLE_RATE)
        rec.SetWords(False)
        for i in range(0, len(clean), 8000):
            rec.AcceptWaveform(clean[i:i + 8000])
        return json.loads(rec.FinalResult()).get("text", "").strip()

    def transcribe(self, pcm: bytes) -> tuple[str, AudioStats]:
        """Blocking — call via ``asyncio.to_thread``. Returns ('', stats) for no speech."""
        clean, stats = condition(pcm)
        self.last_stats = stats
        if clean:
            write_wav(CONFIG.last_wav, clean)
        if stats.seconds < MIN_SECONDS or stats.silent:
            return "", stats
        if not self.load():
            raise RuntimeError(self.error)

        rec = _vosk_module().KaldiRecognizer(self._model, SAMPLE_RATE)
        rec.SetWords(False)
        step = 8000  # 0.25 s
        for i in range(0, len(clean), step):
            rec.AcceptWaveform(clean[i:i + step])
        text = json.loads(rec.FinalResult()).get("text", "").strip()
        return text, stats


STT = SpeechToText()
