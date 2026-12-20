"""Language helpers: reply parsing, Devanagari -> Latin for the OLED, and filters for invented transcripts."""

from __future__ import annotations

import re


def has_devanagari(s: str) -> bool:
    return any("ऀ" <= ch <= "ॿ" for ch in s or "")


_VOWELS = {0x05: "a", 0x06: "aa", 0x07: "i", 0x08: "ee", 0x09: "u", 0x0A: "oo", 0x0B: "ri", 0x0D: "e", 0x0F: "e",
           0x10: "ai", 0x11: "o", 0x13: "o", 0x14: "au"}
_MATRAS = {0x3E: "aa", 0x3F: "i", 0x40: "ee", 0x41: "u", 0x42: "oo", 0x43: "ri", 0x45: "e", 0x47: "e", 0x48: "ai",
           0x49: "o", 0x4B: "o", 0x4C: "au"}
_CONS = {0x15: "k", 0x16: "kh", 0x17: "g", 0x18: "gh", 0x19: "n", 0x1A: "ch", 0x1B: "chh", 0x1C: "j", 0x1D: "jh",
         0x1E: "n", 0x1F: "t", 0x20: "th", 0x21: "d", 0x22: "dh", 0x23: "n", 0x24: "t", 0x25: "th", 0x26: "d",
         0x27: "dh", 0x28: "n", 0x2A: "p", 0x2B: "ph", 0x2C: "b", 0x2D: "bh", 0x2E: "m", 0x2F: "y", 0x30: "r",
         0x32: "l", 0x33: "l", 0x35: "v", 0x36: "sh", 0x37: "sh", 0x38: "s", 0x39: "h", 0x58: "q", 0x5B: "z",
         0x5C: "r", 0x5D: "rh", 0x5E: "f"}


def romanize(s: str) -> str:
    """Simple Devanagari -> Latin (the OLED has no Indic font)."""
    out, n, i = [], len(s), 0
    while i < n:
        ch = s[i]
        k = ord(ch) - 0x0900
        if not 0 <= k < 0x80:
            out.append(ch)
        elif k in (0x64, 0x65):
            out.append(".")
        elif 0x66 <= k <= 0x6F:
            out.append(str(k - 0x66))
        elif k in (0x01, 0x02):
            out.append("n")
        elif k == 0x03:
            out.append("h")
        elif k in _VOWELS:
            out.append(_VOWELS[k])
        elif k in _CONS:
            cons = _CONS[k]
            if i + 1 < n and s[i + 1] == "़":
                cons = {0x1C: "z", 0x2B: "f", 0x21: "r"}.get(k, cons)
                i += 1
            out.append(cons)
            nk = ord(s[i + 1]) - 0x0900 if i + 1 < n else -1
            if nk in _MATRAS:
                out.append(_MATRAS[nk])
                i += 1
            elif nk == 0x4D:          # virama
                i += 1
            elif nk in _CONS or nk in (0x01, 0x02, 0x03):
                out.append("a")
        i += 1
    return "".join(out)


def for_oled(text: str) -> str:
    return romanize(text) if has_devanagari(text) else text


def parse_reply(raw: str, fallback_lang: str) -> tuple[str, str, str]:
    """Split an AI reply into (text, roman, lang). Understands 'LANG: hi' and 'ROMAN: ...' lines."""
    lang, roman, body = None, "", []
    for line in (raw or "").split("\n"):
        t = line.strip()
        m = re.match(r"(?i)^lang(uage)?\s*[:=-]\s*(en|hi|mr)\b", t)
        if m:
            lang = m.group(2).lower()
            continue
        if t.upper().startswith("ROMAN:"):
            roman = t[6:].strip()
            continue
        body.append(line)
    text = "\n".join(body).strip()
    if lang is None:
        lang = ("mr" if fallback_lang == "mr" else "hi") if has_devanagari(text) else "en"
    if not roman and has_devanagari(text):
        roman = romanize(text)
    return text, roman, lang


def is_prompt_echo(t: str) -> bool:
    n = re.sub(r"[\s\W।]+", "", t or "")
    return n in ("नमस्तेआपकैसेहैं", "नमस्कारतुम्हीकसेआहात", "नमस्तेआपकैसेहैंनमस्कारतुम्हीकसेआहात")


def is_stock_invention(t: str, borderline: bool) -> bool:
    """Sentences the speech model makes up when it can't hear real words."""
    n = re.sub(r"[^a-z ]", "", (t or "").lower()).strip()
    if n == "the last thing that we need to do is to make a decision":
        return True
    return borderline and n in ("thank you", "thanks for watching", "thank you for watching",
                                "thank you very much", "okay", "bye")
