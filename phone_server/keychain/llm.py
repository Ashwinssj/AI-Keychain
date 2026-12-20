"""NVIDIA LLM client.

Why the old server returned "Here's a thinking process: ..." on the OLED:
the Nemotron model has reasoning switched on by default. Its reasoning used
up the whole ``max_tokens`` budget, ``content`` came back empty and the old
code fell back to ``reasoning_content``. We now send
``chat_template_kwargs={"enable_thinking": False}`` (answers are also ~4x
faster) and never show reasoning text to the user.
"""

from __future__ import annotations

import re
import time
import unicodedata
from dataclasses import dataclass

import requests

from .config import CONFIG, NVIDIA_CHAT_URL

NOTE_PROMPT = (
    "You are the voice assistant inside a tiny AI keychain with a 128x64 "
    "monochrome OLED (about 21 characters x 6 lines per page). The user spoke "
    "to you and speech-to-text may contain small mistakes; infer the intended "
    "meaning. Reply in plain text only: no markdown, no emojis, no tables. "
    "Be direct and useful. Keep it under 3 short sentences (max ~300 "
    "characters) unless the user explicitly asks for detail."
)

CHAT_PROMPT = (
    "You are a friendly conversational assistant living in a tiny AI keychain "
    "with a 128x64 monochrome OLED. This is an ongoing conversation; use the "
    "earlier turns as context. Messages may come from speech-to-text and "
    "contain small mistakes; infer intent. Reply in plain text only: no "
    "markdown, no emojis. Keep replies short (1-3 sentences, under ~300 "
    "characters) unless asked for more."
)

_session = requests.Session()


@dataclass
class LLMResult:
    text: str
    ok: bool
    latency_ms: int
    error: str = ""


# --------------------------------------------------------------------------- #
# Text cleanup
# --------------------------------------------------------------------------- #
_THINK_RE = re.compile(r"<think>.*?</think>", re.S | re.I)
_MD_RE = [
    (re.compile(r"```.*?```", re.S), ""),
    (re.compile(r"\*\*(.+?)\*\*"), r"\1"),
    (re.compile(r"__(.+?)__"), r"\1"),
    (re.compile(r"(?<!\w)\*(?!\s)(.+?)(?<!\s)\*(?!\w)"), r"\1"),
    (re.compile(r"`([^`]*)`"), r"\1"),
    (re.compile(r"^\s{0,3}#{1,6}\s*", re.M), ""),
    (re.compile(r"^\s*[\*•]\s+", re.M), "- "),
    (re.compile(r"\[(.+?)\]\((.+?)\)"), r"\1"),
]

_ASCII_MAP = {
    "‘": "'", "’": "'", "“": '"', "”": '"',
    "–": "-", "—": "-", "…": "...", "°": " deg",
    "×": "x", "→": "->", "•": "-", " ": " ",
    "₹": "Rs ", "€": "EUR ", "£": "GBP ",
}


def clean_reply(text: str) -> str:
    """Strip reasoning tags and markdown, normalise whitespace."""
    text = _THINK_RE.sub("", text or "")
    for rx, repl in _MD_RE:
        text = rx.sub(repl, text)
    text = re.sub(r"[ \t]+", " ", text)
    text = re.sub(r"\n{3,}", "\n\n", text)
    return text.strip()


def oled_safe(text: str, limit: int = 700) -> str:
    """ASCII-only version for the OLED's built-in font (no UTF-8 support)."""
    for src, dst in _ASCII_MAP.items():
        text = text.replace(src, dst)
    text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode()
    text = re.sub(r"[^\x20-\x7e\n]", "", text)
    text = re.sub(r"\n{2,}", "\n", text).strip()
    if len(text) > limit:
        cut = text[:limit].rsplit(" ", 1)[0]
        text = cut.rstrip(",;:") + "..."
    return text


# --------------------------------------------------------------------------- #
# API call
# --------------------------------------------------------------------------- #
def _post(payload: dict, timeout: float) -> requests.Response:
    headers = {
        "Authorization": f"Bearer {CONFIG.nvidia_api_key}",
        "Content-Type": "application/json",
        "Accept": "application/json",
    }
    return _session.post(NVIDIA_CHAT_URL, headers=headers, json=payload, timeout=timeout)


def chat_completion(messages: list[dict], *, max_tokens: int = 300,
                    temperature: float = 0.5, timeout: float = 45.0, model: str | None = None) -> LLMResult:
    """Blocking call — run it with ``asyncio.to_thread`` from async code."""
    started = time.monotonic()

    def done(text: str = "", ok: bool = True, error: str = "") -> LLMResult:
        return LLMResult(text=text, ok=ok, error=error,
                         latency_ms=int((time.monotonic() - started) * 1000))

    if not CONFIG.nvidia_api_key:
        return done(ok=False, error="NVIDIA API key is not set (open the app > Settings).")

    payload = {
        "model": model or CONFIG.nvidia_model,
        "messages": messages,
        "temperature": temperature,
        "top_p": 0.9,
        "max_tokens": max_tokens,
        "stream": False,
        "chat_template_kwargs": {"enable_thinking": False},
    }

    last_err = ""
    for attempt in range(2):
        try:
            r = _post(payload, timeout)
        except requests.Timeout:
            last_err = "The AI took too long to answer."
            continue
        except requests.RequestException as exc:
            last_err = f"Network error: {exc.__class__.__name__}"
            time.sleep(0.6)
            continue

        if r.status_code == 400 and "chat_template_kwargs" in payload and "template" in r.text.lower():
            # Model without a thinking switch: retry without the kwarg.
            payload.pop("chat_template_kwargs")
            continue
        if r.status_code in (429, 500, 502, 503, 504) and attempt == 0:
            last_err = f"AI service busy ({r.status_code})."
            time.sleep(1.0)
            continue
        if r.status_code == 401 or r.status_code == 403:
            return done(ok=False, error="NVIDIA rejected the API key (check Settings).")
        if r.status_code == 404 or r.status_code == 410:
            return done(ok=False, error=f"Model '{CONFIG.nvidia_model}' is not available.")
        if r.status_code != 200:
            return done(ok=False, error=f"AI error {r.status_code}: {r.text[:120]}")

        try:
            choice = r.json()["choices"][0]
            content = (choice.get("message") or {}).get("content") or ""
        except (ValueError, KeyError, IndexError):
            return done(ok=False, error="AI returned an unreadable response.")
        text = clean_reply(content)
        if not text:
            if choice.get("finish_reason") == "length":
                return done(ok=False, error="AI ran out of tokens before answering.")
            return done(ok=False, error="AI returned an empty answer.")
        return done(text=text)

    return done(ok=False, error=last_err or "AI request failed.")


def language_rules(lang: str) -> str:
    roman = (" After the reply, add one final line that starts with 'ROMAN: ' followed by the same reply written "
             "in simple romanized form (Latin letters, no diacritics) for a tiny screen.")
    if lang == "hi":
        return (" Always reply in Hindi, written in Devanagari script, even if the question is in English. "
                "Start with a first line 'LANG: hi'." + roman)
    if lang == "mr":
        return (" Always reply in Marathi, written in Devanagari script, even if the question is in English. "
                "Start with a first line 'LANG: mr'." + roman)
    if lang == "en":
        return " Reply in English."
    return (" Reply in the language of the user's LATEST message only (ignore the language of earlier messages): "
            "English, Hindi or Marathi (Hindi and Marathi in Devanagari "
            "script). Start your answer with a first line 'LANG: en', 'LANG: hi' or 'LANG: mr'. If the reply is in "
            "Hindi or Marathi, also do this:" + roman)


def ask_chat(history: list[dict], message: str, lang: str = "auto") -> LLMResult:
    msgs = [{"role": "system", "content": CHAT_PROMPT + language_rules(lang)}]
    msgs.extend({"role": m["role"], "content": m["content"]} for m in history)
    msgs.append({"role": "user", "content": message})
    res = chat_completion(msgs, max_tokens=450, temperature=0.6)
    if res.ok:
        res.text = re.sub(r"(?m)^\s*-\s+(LANG|ROMAN)", r"\1", res.text)
    return res


# --------------------------------------------------------------------------- #
# Speech (NVIDIA omni model hears the keychain's audio)
# --------------------------------------------------------------------------- #
def _audio_part(wav: bytes) -> dict:
    import base64
    return {"type": "input_audio", "input_audio": {"data": base64.b64encode(wav).decode(), "format": "wav"}}


GEMINI_URL = "https://generativelanguage.googleapis.com/v1beta/models/{model}:generateContent"


def _stt_instruction(lang: str, prior: str) -> str:
    base = {
        "hi": "Transcribe this Hindi speech. Write Hindi in Devanagari script; English words may stay in English.",
        "mr": "Transcribe this Marathi speech. Write Marathi in Devanagari script; English words may stay in English.",
        "en": "Transcribe this English speech (Indian accent).",
    }.get(lang, "Transcribe this speech. The speaker may use English, Hindi or Marathi, possibly mixed. Write Hindi "
                "and Marathi in Devanagari script and English in Latin letters.")
    base += (" Output only the exact words spoken, with no quotes, labels or explanation. If there is no clear "
             "speech, output nothing. Never guess or invent words.")
    if prior.strip():
        tail = prior[-200:].replace('"', "'")
        base += f' This audio continues a recording whose earlier part was: "{tail}". Transcribe ONLY the new audio.'
    return base


def gemini_transcribe(wav: bytes, lang: str = "auto", prior: str = "") -> LLMResult:
    """Speech-to-text with Google Gemini (needs GEMINI_API_KEY)."""
    import base64
    started = time.monotonic()

    def done(text="", ok=True, error=""):
        return LLMResult(text=text, ok=ok, error=error, latency_ms=int((time.monotonic() - started) * 1000))

    payload = {
        "system_instruction": {"parts": [{"text": _stt_instruction(lang, prior)}]},
        "contents": [{"role": "user", "parts": [
            {"inline_data": {"mime_type": "audio/wav", "data": base64.b64encode(wav).decode()}},
            {"text": "Transcribe this audio."}]}],
        "generationConfig": {"temperature": 0, "maxOutputTokens": 2048},
    }
    try:
        r = _session.post(GEMINI_URL.format(model=CONFIG.gemini_model), json=payload, timeout=60,
                          headers={"x-goog-api-key": CONFIG.gemini_api_key, "Content-Type": "application/json"})
    except requests.RequestException as exc:
        return done(ok=False, error=f"Gemini network error: {exc.__class__.__name__}")
    if r.status_code != 200:
        try:
            msg = r.json()["error"]["message"]
        except (ValueError, KeyError):
            msg = r.text[:120]
        return done(ok=False, error=f"Gemini error {r.status_code}: {msg[:140]}")
    try:
        cands = r.json().get("candidates") or []
        parts = (cands[0].get("content") or {}).get("parts") or [] if cands else []
        text = "".join(p.get("text", "") for p in parts if not p.get("thought")).strip()
    except (ValueError, AttributeError):
        return done(ok=False, error="Gemini returned an unreadable response.")
    text = re.sub(r"(?i)^(transcript(ion)?\s*:)\s*", "", text).strip("\"“”' ")
    if re.fullmatch(r"(?i)[\[(]?(no (clear )?speech|silence|inaudible|empty)\W*", text):
        text = ""
    return done(text=text)


def speech_engine() -> str:
    return f"Google {CONFIG.gemini_model}" if CONFIG.gemini_api_key else f"NVIDIA {CONFIG.stt_model.split('/')[-1]}"


def transcribe(wav: bytes, lang: str = "auto", prior: str = "") -> LLMResult:
    if CONFIG.gemini_api_key:
        res = gemini_transcribe(wav, lang, prior)
        if res.ok:
            return res
        import logging
        logging.getLogger("keychain").info("[stt] %s - falling back to the NVIDIA speech model", res.error)
    return nvidia_transcribe(wav, lang, prior)


def nvidia_transcribe(wav: bytes, lang: str = "auto", prior: str = "") -> LLMResult:
    if lang == "hi":
        system = ("You are a Hindi speech-to-text engine. You always write Hindi in Devanagari script "
                  "(for example: नमस्ते, आप कैसे हैं?), never in Latin letters. English words may stay in English.")
    elif lang == "mr":
        system = ("You are a Marathi (मराठी) speech-to-text engine. The audio is Marathi, not Hindi. You always write "
                  "Marathi in Devanagari script (for example: नमस्कार, तुम्ही कसे आहात?), never in Latin letters.")
    elif lang == "en":
        system = "You are an English speech-to-text engine. The speaker has an Indian accent."
    else:
        system = ("You are a speech-to-text engine for English, Hindi and Marathi (the speaker may mix them). Write "
                  "Hindi and Marathi in Devanagari script (for example: नमस्ते, आप कैसे हैं? / नमस्कार, तुम्ही कसे आहात?) "
                  "and English in Latin letters.")
    system += " Output only the exact transcript, with no quotes or explanation. If there is no clear speech, output nothing."
    if prior.strip():
        tail = prior[-200:].replace('"', "'")
        system += (f' This audio continues a recording whose earlier part was: "{tail}". Transcribe ONLY the new '
                   "audio; do not repeat the earlier words.")
    res = chat_completion(
        [{"role": "system", "content": system},
         {"role": "user", "content": [_audio_part(wav), {"type": "text", "text": "Transcribe this audio."}]}],
        max_tokens=300, temperature=0.0, timeout=60, model=CONFIG.stt_model)
    if res.ok:
        t = re.sub(r"(?i)^(transcript(ion)?\s*:)\s*", "", res.text.strip()).strip("\"“”' ")
        if re.fullmatch(r"(?i)[\[(]?(no (clear )?speech|silence|inaudible|empty)\W*", t):
            t = ""
        res.text = t
    elif res.error == "AI returned an empty answer.":
        return LLMResult(text="", ok=True, latency_ms=res.latency_ms)
    return res


def clarity(wav: bytes) -> str:
    """CLEAR / FAINT / NONE: can the model actually understand speech in this clip?"""
    res = chat_completion(
        [{"role": "user", "content": [_audio_part(wav), {"type": "text", "text": (
            "Listen to this audio. Can you clearly hear a person speaking words that you can understand? Answer with "
            "exactly one word: CLEAR (speech is easy to understand), FAINT (speech is too quiet, distant or unclear "
            "to understand), or NONE (no speech, only noise).")}]}],
        max_tokens=8, temperature=0.0, timeout=30, model=CONFIG.stt_model)
    if not res.ok:
        return "CLEAR"          # can't check: don't block real speech
    t = res.text.upper()
    return "NONE" if "NONE" in t else "FAINT" if "FAINT" in t else "CLEAR"


NOTES_PROMPT = (
    "You are an expert meeting note taker. You get the transcript of a meeting or a spoken note. It comes from "
    "speech recognition, so words may be misheard, and it may mix English, Hindi and Marathi. Work out what was "
    "meant and write clear, faithful notes. Never invent facts, names, numbers or decisions that are not in the "
    "transcript. Return ONLY a JSON object with these keys:\n"
    '  "title": short title, max 8 words\n'
    '  "summary": 2-3 sentence summary\n'
    '  "key_points": array of short strings (the main points, in order)\n'
    '  "decisions": array of short strings (empty array if none)\n'
    '  "action_items": array of short strings like "Owner: task (deadline)" (empty array if none)\n'
    '  "oled": the summary again in plain ASCII Latin letters only (romanized if not English), max 280 characters\n'
    '  "language": "en", "hi" or "mr" - the language you wrote the notes in')


def meeting_notes(transcript: str, lang: str = "auto") -> LLMResult:
    rule = {"hi": " Write the notes in Hindi (Devanagari script).",
            "mr": " Write the notes in Marathi (Devanagari script).",
            "en": " Write the notes in English."}.get(
                lang, " Write the notes in the main language of the meeting (Hindi and Marathi in Devanagari script).")
    if len(transcript) > 24000:      # very long meeting: condense in parts first
        parts = []
        for i in range(0, len(transcript), 12000):
            chunk = transcript[i:i + 12000]
            r = chat_completion([
                {"role": "system", "content": "Condense this part of a meeting transcript into a compact list of every "
                 "fact, point, decision, name, number, date and action item mentioned. Keep the original language. "
                 "Do not add anything."},
                {"role": "user", "content": chunk}], max_tokens=900, temperature=0.2, timeout=90)
            parts.append(r.text if r.ok else chunk[:3000])
        transcript = "\n".join(parts)
    return chat_completion([{"role": "system", "content": NOTES_PROMPT + rule},
                            {"role": "user", "content": "Transcript:\n" + transcript}],
                           max_tokens=1400, temperature=0.2, timeout=90)


def ping() -> LLMResult:
    return chat_completion(
        [{"role": "user", "content": "Reply with the single word: ready"}],
        max_tokens=8, temperature=0.0, timeout=20,
    )
