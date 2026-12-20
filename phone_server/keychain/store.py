"""Thread-safe JSON stores for notes and chat history.

Notes:  AI-Notes mode — a question + answer pair you chose to keep (Save).
Chat:   AI-Chat mode — one running conversation shared by the keychain and
        the mobile app. "New topic" starts a fresh context window.
"""

from __future__ import annotations

import json
import os
import threading
import time
import uuid
from datetime import datetime
from pathlib import Path


def _now() -> str:
    return datetime.now().strftime("%Y-%m-%d %H:%M:%S")


def _new_id() -> str:
    return uuid.uuid4().hex[:10]


class _JsonFile:
    def __init__(self, path_getter, default):
        self._path_getter = path_getter
        self._default = default
        self.lock = threading.RLock()

    @property
    def path(self) -> Path:
        return self._path_getter()

    def read(self):
        p = self.path
        if not p.exists():
            return json.loads(json.dumps(self._default))
        try:
            return json.loads(p.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            # Keep the unreadable file for inspection instead of overwriting it.
            p.rename(p.with_suffix(f".corrupt-{int(time.time())}.json"))
            return json.loads(json.dumps(self._default))

    def write(self, data) -> None:
        p = self.path
        p.parent.mkdir(parents=True, exist_ok=True)
        tmp = p.with_suffix(".tmp")
        tmp.write_text(json.dumps(data, indent=2, ensure_ascii=False), encoding="utf-8")
        os.replace(tmp, p)


class NotesStore:
    def __init__(self, path_getter):
        self._f = _JsonFile(path_getter, [])

    def list(self) -> list[dict]:
        with self._f.lock:
            return list(reversed(self._f.read()))  # newest first

    def count(self) -> int:
        with self._f.lock:
            return len(self._f.read())

    def add(self, question: str, answer: str, source: str = "keychain") -> dict:
        note = {"id": _new_id(), "ts": _now(), "question": question.strip(),
                "answer": answer.strip(), "source": source}
        with self._f.lock:
            data = self._f.read()
            data.append(note)
            self._f.write(data)
        return note

    def add_meeting(self, note: dict) -> dict:
        """AI-written meeting notes: title, summary, key points, decisions, action items, transcript."""
        note = {"id": _new_id(), "ts": _now(), "type": "meeting", **note}
        with self._f.lock:
            data = self._f.read()
            data.append(note)
            self._f.write(data)
        return note

    def delete(self, note_id: str) -> bool:
        with self._f.lock:
            data = self._f.read()
            kept = [n for n in data if n.get("id") != note_id]
            if len(kept) == len(data):
                return False
            self._f.write(kept)
            return True

    def clear(self) -> None:
        with self._f.lock:
            self._f.write([])

    def export_text(self) -> str:
        lines = []
        for n in reversed(self.list()):
            if n.get("type") != "meeting":
                lines += [f"[{n['ts']}] Q: {n.get('question', '')}", f"    A: {n.get('answer', '')}", ""]
                continue
            lines += [f"==== {n.get('title', '')}  [{n['ts']}, {n.get('duration_s', 0) // 60} min]", "", n.get("summary", "")]
            for key, label in (("key_points", "Key points"), ("decisions", "Decisions"), ("action_items", "Action items")):
                if n.get(key):
                    lines += ["", f"{label}:"] + [f"  - {x}" for x in n[key]]
            lines += ["", "Transcript:", n.get("transcript", ""), ""]
        return "\n".join(lines)


class ChatStore:
    CONTEXT_TURNS = 12  # messages sent to the LLM as history

    def __init__(self, path_getter):
        self._f = _JsonFile(path_getter, {"topic": 1, "messages": []})

    def _data(self) -> dict:
        data = self._f.read()
        if isinstance(data, list):  # very old format: plain list
            data = {"topic": 1, "messages": data}
        data.setdefault("topic", 1)
        data.setdefault("messages", [])
        return data

    def all(self) -> dict:
        with self._f.lock:
            return self._data()

    def count(self) -> int:
        with self._f.lock:
            return len(self._data()["messages"])

    def context(self) -> list[dict]:
        with self._f.lock:
            data = self._data()
            topic = data["topic"]
            msgs = [m for m in data["messages"]
                    if m.get("topic") == topic and m.get("role") in ("user", "assistant")]
            return msgs[-self.CONTEXT_TURNS:]

    def add(self, role: str, content: str, source: str) -> dict:
        with self._f.lock:
            data = self._data()
            msg = {"id": _new_id(), "ts": _now(), "role": role, "content": content.strip(),
                   "source": source, "topic": data["topic"]}
            data["messages"].append(msg)
            self._f.write(data)
            return msg

    def new_topic(self) -> int:
        with self._f.lock:
            data = self._data()
            data["topic"] += 1
            self._f.write(data)
            return data["topic"]

    def clear(self) -> None:
        with self._f.lock:
            self._f.write({"topic": 1, "messages": []})
