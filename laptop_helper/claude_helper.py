#!/usr/bin/env python3
"""Claude Code sessions for the keychain: lists them, passes spoken commands on, sends the answers back.

    claude_helper.py pair      hand the secret key to the keychain and the phone, both on the USB cable
    claude_helper.py run       connect to the phone and work until Ctrl+C
    claude_helper.py status    is everything there?
    claude_helper.py list      the sessions as the keychain shows them
    claude_helper.py unpair    make the keys worthless (a lost keychain or phone)

The laptop calls the phone; nothing here listens on the network. See README.md in this folder.
"""
from __future__ import annotations

import argparse
import asyncio
import contextlib
import fcntl
import glob
import hashlib
import hmac
import json
import os
import re
import secrets
import shutil
import signal
import socket
import struct
import sys
import time
import unicodedata
import uuid
from dataclasses import dataclass, field

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

LINK_PORT, DISCOVERY_PORT = 8769, 8766
OLDEST_CLAUDE = (2, 1, 302)
MAX_LISTED = 8                      # what the keychain can hold (claude.h)
MAX_RUNS = 3                        # programs of ours at the same time
MAX_WAITING = 3                     # commands waiting for one session
TICKET_S = 120                      # so long D7 may be pressed after the words were shown (the card stays 90 s)
SILENT_RUN_S = 2 * 3600             # a run without any sign of life
AFTER_ANSWER_S = 10                 # so long it may still run when the answer is there
POPUP_S = 5                         # so long a pop-up stays before the next one may cover it (the keychain shows it for 6 s)
NOT_TAKEN_S = 10                    # a free session that has not taken a message by then won't
MAX_WORDS, MAX_SHORT, MAX_FULL = 1100, 600, 16000
NEEDS_YOU = "Needs you on laptop"                                            # it asks for a permission, or something else

SHORT_LINE = """End your answer with one line that starts with "KEYCHAIN: " and says the result in at most 150 characters, in \
plain Latin letters, in the language of the message"""

# For a session that nobody has open: it continues here, as the user's own next message.
REQUEST = f"""

[Spoken into my keychain. Nobody can approve permission requests there: whatever needs one is declined, so tell me what \
you would do instead. {SHORT_LINE}.]"""

# For a session that is open in the app. Claude Code itself adds that the message came from another program.
APP_REQUEST = f"""

[From the user's keychain, %s: the user spoke this, read it on the keychain's display and pressed "send". A helper program on \
this laptop passes it on, reads your answer here in the conversation and shows it on the keychain: nothing to send with \
SendMessage. {SHORT_LINE}.]"""


def log(*what):
    with contextlib.suppress(OSError):                                       # the terminal may be closed, the disk full
        print(time.strftime("%H:%M:%S"), *what, flush=True)


# ----------------------------------------------------------------------------------------------------------------------
# Keys and the sealed channel
# ----------------------------------------------------------------------------------------------------------------------
class Settings:
    """The master key and the phone's last address, readable for this user only."""

    def __init__(self, folder=None):
        self.folder = folder or os.path.join(os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config"), "ai-keychain")
        self.path = os.path.join(self.folder, "claude.json")
        try:
            with open(self.path) as f:
                self.data = json.load(f)
        except FileNotFoundError:
            self.data = {}

    def save(self):
        os.makedirs(self.folder, mode=0o700, exist_ok=True)
        fresh = self.path + ".new"
        with contextlib.suppress(FileNotFoundError):
            os.remove(fresh)
        with os.fdopen(os.open(fresh, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w") as f:
            json.dump(self.data, f)
        os.replace(fresh, self.path)

    def key(self, who):
        """The key of the "keychain" or the "phone": neither can work out the other's."""
        return hmac.digest(bytes.fromhex(self.data["key"]), who.encode(), "sha256") if self.data.get("key") else None

    def new_key(self):
        self.data["key"] = secrets.token_hex(32)
        self.save()


class Sealed:
    """Both sides say 16 random bytes in the clear. From these and the key every direction gets an AES key of its own;
    message n of a direction is AES-128-GCM with n as its nonce. Nothing can be read, changed, repeated, left out or
    sent back. The other ends are claude.cpp on the keychain and ClaudeLink.java on the phone."""

    def __init__(self, key, first, second, we_are_first):
        secret = hmac.digest(key, b"aikc-claude-1" + first + second, "sha256")
        there, back = (AESGCM(hmac.digest(secret, way, "sha256")[:16]) for way in (b"a>b", b"b>a"))
        self.out, self.inn = (there, back) if we_are_first else (back, there)
        self.sent = self.got = 0

    def seal(self, text):
        self.sent += 1
        return self.out.encrypt((self.sent - 1).to_bytes(12, "big"), text.encode(), None)

    def open(self, box):                                                     # InvalidTag: not from the other side
        text = self.inn.decrypt(self.got.to_bytes(12, "big"), box, None)
        self.got += 1
        return text.decode("utf-8", "replace")


# ----------------------------------------------------------------------------------------------------------------------
# Text for the display: plain ASCII, no marks of Markdown
# ----------------------------------------------------------------------------------------------------------------------
_VOWELS = {0x05: "a", 0x06: "aa", 0x07: "i", 0x08: "ee", 0x09: "u", 0x0A: "oo", 0x0B: "ri", 0x0D: "e", 0x0F: "e",
           0x10: "ai", 0x11: "o", 0x13: "o", 0x14: "au", 0x50: "om", 0x72: "a"}
_SIGNS = {0x3E: "aa", 0x3F: "i", 0x40: "ee", 0x41: "u", 0x42: "oo", 0x43: "ri", 0x45: "e", 0x47: "e", 0x48: "ai",
          0x49: "o", 0x4B: "o", 0x4C: "au"}
_CONSONANTS = {0x15: "k", 0x16: "kh", 0x17: "g", 0x18: "gh", 0x19: "n", 0x1A: "ch", 0x1B: "chh", 0x1C: "j", 0x1D: "jh",
               0x1E: "n", 0x1F: "t", 0x20: "th", 0x21: "d", 0x22: "dh", 0x23: "n", 0x24: "t", 0x25: "th", 0x26: "d",
               0x27: "dh", 0x28: "n", 0x29: "n", 0x2A: "p", 0x2B: "ph", 0x2C: "b", 0x2D: "bh", 0x2E: "m", 0x2F: "y", 0x30: "r",
               0x31: "r", 0x32: "l", 0x33: "l", 0x34: "l", 0x35: "v", 0x36: "sh", 0x37: "sh", 0x38: "s", 0x39: "h", 0x58: "q", 0x5B: "z",
               0x5C: "r", 0x5D: "rh", 0x5E: "f"}


def romanize(s):
    """Hindi and Marathi letters -> Latin ones, as the phone app does it (Text.java)."""
    out, i = [], 0
    while i < len(s):
        k = ord(s[i]) - 0x0900
        after = ord(s[i + 1]) - 0x0900 if i + 1 < len(s) else -1
        if not 0 <= k < 0x80:
            out.append(s[i])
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
        elif k in _CONSONANTS:
            letter = _CONSONANTS[k]
            if after == 0x3C:                                                # a dot below changes the sound
                letter = {0x1C: "z", 0x2B: "f", 0x21: "r"}.get(k, letter)
                i += 1
                after = ord(s[i + 1]) - 0x0900 if i + 1 < len(s) else -1
            out.append(letter)
            if after in _SIGNS:
                out.append(_SIGNS[after])
                i += 1
            elif after == 0x4D:
                i += 1
            elif after in _CONSONANTS or after in (0x01, 0x02, 0x03):
                out.append("a")
        i += 1
    return "".join(out)


_LOOKALIKES = str.maketrans({"\u2044": "/", "–": "-", "—": "-", "‘": "'", "’": "'", "“": '"', "”": '"', "…": "...", "•": "-", "→": "->",
                             "←": "<-", "×": "x", "✓": "ok", "✔": "ok", "✅": "ok", "❌": "no", "\u00a0": " ", "₹": "Rs ",
                             "\u2212": "-", "\u2010": "-", "\u2011": "-", "«": '"', "»": '"', "„": '"', "≠": "!=", "≥": ">=", "≤": "<=",
                             "≈": "~", "±": "+-", "÷": "/", "⇒": "=>", "↑": "up ", "↓": "down ", "°": " deg ", "€": "EUR ", "£": "GBP ",
                             "µ": "u", "μ": "u", "Ω": " ohm", "\u2126": " ohm"})
_RAISED = re.compile("[⁰¹²³⁴-⁹⁺⁻]+")                                         # 10⁻⁶ is not 10-6
_AFTER_NUMBER = re.compile(r"(?<=\d)(?=[¼-¾⅐-⅞])")                          # 3½ is not 31/2


def plain(s, limit, lines=False):
    """What the 6x8 font of the display can show, at most `limit` characters."""
    s = _RAISED.sub(lambda m: "^" + m.group(), _AFTER_NUMBER.sub(" ", romanize(unicodedata.normalize("NFC", s or ""))))
    s = unicodedata.normalize("NFKD", s.translate(_LOOKALIKES)).translate(_LOOKALIKES)
    s = "".join(c if c in "\n\t" or " " <= c <= "~" else "?" if unicodedata.category(c) in ("Sm", "Sc") else "" for c in s)
    s = re.sub(r"\s*\n\s*", "\n", s).strip() if lines else re.sub(r"\s+", " ", s).strip()
    s = re.sub(r"[ \t]+", " ", s)
    return s if len(s) <= limit else s[:limit - 3].rstrip() + "..."


def spoken(s):
    """The words of a command on one line, without anything that no display shows (somebody could hide a second text in it).
    Of the marks above and below letters only those stay that belong to the Hindi or Marathi letter before them."""
    out = ""
    for c in re.sub(r"\s+", " ", unicodedata.normalize("NFC", s)).strip():
        kind, k = unicodedata.category(c)[0], ord(c) - 0x0900
        dot = out[-1:] == "\u093c"                                           # one below the letter is a part of it
        letter = ord(out[-2:-1] if dot else out[-1:] or " ") - 0x0900 if out[1 if dot else 0:] else -1
        if kind not in "MC" or k in (0x01, 0x02, 0x03) and 0 <= ord(out[-1:] or " ") - 0x0900 < 0x64 or \
                letter in _CONSONANTS and (k in _SIGNS or k == 0x4D or k == 0x3C and not dot):
            out += c
    return out


def hidden_from(s):
    """What of s the display cannot show in any way, or only as its opposite. A command with such letters or signs is not
    sent: D7 confirms what can be read there, and nothing else."""
    return [c for c in s if unicodedata.category(c)[0] not in "MZC" and c != "?" and
            (plain(c, 9) in ("", "?") or "\u0338" in unicodedata.normalize("NFKD", c.translate(_LOOKALIKES)))]


KEYCHAIN_LINE = re.compile(r"^[ \t>*_`#-]*KEYCHAIN:(?:[*_`]+(?=\s))?[ \t]*(\S.*)$", re.M)


def without_markdown(s):
    """**bold**, _italic_ and `code` lose their marks; file_name_1, __init__ and a * b keep theirs."""
    s = re.sub(r"(\*{1,3})(?=\S)([^*\n]*?\S)\1(?!\w)", r"\2", s.replace("`", ""))
    return re.sub(r"(?<!\w)_(?=[^\s_])([^\n]*?[^\s_])_(?!\w)", r"\1", s)


def split_answer(text):
    """(full answer, short answer): the line Claude was asked for, otherwise the beginning."""
    text = text or ""
    found = None
    for found in KEYCHAIN_LINE.finditer(text):
        pass
    if found:
        short = plain(without_markdown(found.group(1)).strip("*_ "), 300)
        return (text[:found.start()] + text[found.end():]).strip() or short, short
    t = re.sub(r"```.*?(```|\Z)", " (code) ", text[:5000], flags=re.S)  # (slow with endless lines)
    t = re.sub(r"!?\[([^\]]*)\]\([^)]*\)", r"\1", t)
    t = re.sub(r"^[ \t]*(#+|[-*+]|>)[ \t]+|^[ \t|:-]+$", "", t, flags=re.M)          # heading, list, quotation, line of a table
    first = plain(without_markdown(t).replace("|", " "), 300, lines=True).split("\n", 12)
    return text.strip(), "\n".join(first[:12] + [" ".join(first[12:]).replace("\n", " ")]).strip()


# ----------------------------------------------------------------------------------------------------------------------
# The sessions saved on this computer
# ----------------------------------------------------------------------------------------------------------------------
@dataclass
class Saved:
    id: str
    title: str
    cwd: str
    used: float                                                              # last change of its file
    path: str

    @property
    def key(self):
        return key_of(self.id)


def key_of(session_id):
    """Its short name between keychain, phone and laptop."""
    return hashlib.sha256(session_id.encode()).hexdigest()[:8]


def last_value(name, *parts):
    for part in parts:
        found = re.findall(rb'"%s":"((?:[^"\\]|\\.)*)"' % name, part)
        if found:
            with contextlib.suppress(ValueError):
                return json.loads(b'"' + found[-1] + b'"')
    return ""


def first_cwd(head):
    m = re.search(rb'"cwd":"((?:[^"\\]|\\.)*)"', head)
    with contextlib.suppress(ValueError):
        return json.loads(b'"' + m[1] + b'"') if m else ""
    return ""


def belongs(path, folder):
    """Is this the folder under whose name Claude Code keeps the conversation?"""
    here, name = os.path.basename(os.path.dirname(path)), re.sub(r"[^A-Za-z0-9]", "-", folder)
    return name == here or len(name) > 200 and here.startswith(name[:200])


def project_folder(path, *seen):
    """Where the session belongs. Its shell may have gone elsewhere, where other rules and hooks (or none) apply."""
    for p in seen:
        while p and not belongs(path, p):
            p = os.path.dirname(p) if p != os.path.dirname(p) else ""
        if p:
            return p
    return next(filter(None, seen), "")


def archived():
    """The sessions the user has put away in the desktop app. Empty when the app isn't there or keeps its notes differently."""
    out = set()
    home = os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config")
    for path in glob.glob(os.path.join(glob.escape(home), "Claude", "claude-code-sessions", "**", "local_*.json"), recursive=True):
        with contextlib.suppress(OSError, ValueError, AttributeError):
            with open(path) as f:
                note = json.load(f)
            if note.get("isArchived"):
                out.add(note.get("cliSessionId"))
    return out


def saved_sessions(config, most=None, without=()):
    """Newest first. Reads the beginning and the end of each conversation, like the official listSessions()."""
    files, seen = [], set(without)
    for path in glob.glob(os.path.join(glob.escape(config), "projects", "*", "*.jsonl")):
        with contextlib.suppress(OSError):
            files.append((os.stat(path).st_mtime, path))
    out = []
    for used, path in sorted(files, reverse=True):
        sid = os.path.basename(path)[:-6]
        if sid in seen:                                                      # or an older file of the same session
            continue
        seen.add(sid)
        try:
            with open(path, "rb") as f:
                head = f.read(65536)
                f.seek(max(0, os.fstat(f.fileno()).st_size - 65536))
                tail = f.read()
        except OSError:
            continue
        cwd = project_folder(path, last_value(b"cwd", tail), first_cwd(head), last_value(b"cwd", head))
        title = (last_value(b"customTitle", tail, head) or last_value(b"aiTitle", tail, head) or last_value(b"summary", tail, head)
                 or last_value(b"lastPrompt", tail) or first_words(head))
        if not cwd or not title:                                             # nothing was ever said in it
            continue
        out.append(Saved(sid, title, cwd, used, path))
        if most and len(out) == most:
            break
    return out


NOT_CLAUDE = "<synthetic>"                                                   # an error, or "No response requested."


def first_words(head):
    for line in head.split(b"\n"):
        with contextlib.suppress(ValueError, KeyError, TypeError):
            entry = json.loads(line)
            if entry.get("type") == "user" and not entry.get("isMeta"):
                said = entry["message"]["content"]
                said = said if isinstance(said, str) else " ".join(b.get("text", "") for b in said)
                if said.strip() and not said.lstrip().startswith("<"):
                    return said.strip()[:200]
    return ""


def last_answer(path):
    """The last thing Claude said in a saved conversation."""
    with contextlib.suppress(OSError), open(path, "rb") as f:
        size = os.fstat(f.fileno()).st_size
        for reach in (1 << 18, 1 << 22):
            f.seek(max(0, size - reach))
            for line in reversed(f.read().split(b"\n")):
                if b'"assistant"' not in line:
                    continue
                with contextlib.suppress(ValueError, KeyError, TypeError):
                    entry = json.loads(line)
                    if entry.get("type") != "assistant" or entry.get("isSidechain") or entry["message"].get("model") == NOT_CLAUDE:
                        continue
                    said = "\n".join(b["text"] for b in entry["message"]["content"] if b.get("type") == "text").strip()
                    if said:
                        return said
            if reach >= size:
                break
    return ""


def age(seconds):
    m = int(max(0, seconds) // 60)
    return "now" if m < 1 else f"{m}m ago" if m < 60 else f"{m // 60}h ago" if m < 1440 else f"{m // 1440}d ago"


# ----------------------------------------------------------------------------------------------------------------------
# The official program
# ----------------------------------------------------------------------------------------------------------------------
@dataclass
class Open:
    """A session that is open in another program, mostly the desktop app."""
    pid: int
    status: str                                                              # "idle", "busy" or "waiting" (for a person)
    inbox: str                                                               # its socket for messages from this user's programs


class Claude:
    def __init__(self, program=None, env=None):
        self.program = program or shutil.which("claude") or os.path.expanduser("~/.local/bin/claude")
        # When this was launched from inside Claude Code, that session's own settings and sign-in stay out. Otherwise they are
        # the user's: the token of claude setup-token, for example.
        mine = {k: v for k, v in os.environ.items() if "CLAUDECODE" not in os.environ
                or not k.startswith(("CLAUDE", "ANTHROPIC")) or k == "CLAUDE_CONFIG_DIR"}
        self.env = {**mine, **(env or {})}
        self.config = self.env.get("CLAUDE_CONFIG_DIR") or os.path.expanduser("~/.claude")

    async def ask(self, *args, limit=30, must=False):
        p = await asyncio.create_subprocess_exec(self.program, *args, env=self.env, stdin=asyncio.subprocess.DEVNULL,
                                                 stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.DEVNULL)
        try:
            out, _ = await asyncio.wait_for(p.communicate(), limit)
        except asyncio.TimeoutError:
            p.kill()
            await p.wait()
            raise
        if must and p.returncode:
            raise ValueError(f"claude {args[0]} ended with {p.returncode}")
        return out.decode("utf-8", "replace")

    async def version(self):
        found = re.match(r"(\d+)\.(\d+)\.(\d+)", await self.ask("--version"))
        return tuple(map(int, found.groups())) if found else None

    async def signed_in(self):
        return not re.search("expired|not logged in", await self.ask("auth", "status", "--text"), re.I)

    async def running(self, ours=()):
        """The sessions that are open in other programs: {session ID: Open}"""
        out = {}
        for a in json.loads(await self.ask("agents", "--json", must=True)):  # no answer doesn't mean that none is open
            sid, pid = a.get("sessionId"), a.get("pid")
            if not sid or pid in ours:
                continue
            here = Open(pid, a.get("status") or "busy", self.record(pid, sid).get("messagingSocketPath") or "")
            if sid in out:                                                   # open twice: which one goes on?
                here = Open(pid, "busy", "")
            out[sid] = here
        return out

    def record(self, pid, sid):
        """What Claude Code notes about a running session, or {} when it has ended or talks about something else now."""
        with contextlib.suppress(OSError, ValueError, AttributeError):
            with open(os.path.join(self.config, "sessions", f"{pid}.json")) as f:
                there = json.load(f)
            if there.get("sessionId") == sid and os.path.exists(f"/proc/{pid}"):
                return there
        return {}

    async def post(self, there, session, text):
        """A message into the inbox of an open session. This is Claude Code's own way for "a script or hook to post into a
        session" (docs: cross-session-messaging). The session decides with its own rules and permissions what comes of it."""
        number, loop = str(uuid.uuid4()), asyncio.get_running_loop()
        message = {"type": "user", "message": {"role": "user", "content": text}, "msg_id": number, "session_id": session.id}
        with socket.socket(socket.AF_UNIX) as s:
            s.setblocking(False)
            try:
                await asyncio.wait_for(loop.sock_connect(s, there.inbox), 5)
                pid, uid, _ = struct.unpack("3i", s.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, 12))
                if (pid, uid) != (there.pid, os.getuid()):
                    raise Trouble("Its inbox belongs to another program. Not sent.")
                await asyncio.wait_for(loop.sock_sendall(s, json.dumps(message).encode() + b"\n"), 5)
            except (OSError, asyncio.TimeoutError):
                raise Trouble("It takes no messages on the laptop. Not sent.")
        return number

    def start(self, session):
        """One command for a session nobody has open. The permission checks stay on; what needs a yes is declined."""
        return asyncio.create_subprocess_exec(
            self.program, "-p", "--resume", session.id, "--permission-mode", "manual", "--permission-prompts", "none",
            "--output-format", "stream-json", "--verbose", cwd=session.cwd, env=self.env, limit=1 << 26, start_new_session=True,
            stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.PIPE)


class Added:
    """What is added to a saved conversation from now on."""

    def __init__(self, path):
        self.path, self.at = path, os.path.getsize(path)

    def entries(self):
        with contextlib.suppress(OSError), open(self.path, "rb") as f:
            f.seek(self.at)
            new = f.read()
            whole = new.rfind(b"\n") + 1
            self.at += whole
            for line in new[:whole].split(b"\n"):
                if b'"assistant"' in line or b'"user"' in line or b'"msg_id"' in line:
                    with contextlib.suppress(ValueError):
                        entry = json.loads(line)
                        if isinstance(entry, dict) and not entry.get("isSidechain"):
                            yield entry


def blocks(entry):
    content = (entry.get("message") or {}).get("content")
    return [{"type": "text", "text": content}] if isinstance(content, str) else [b for b in content or [] if isinstance(b, dict)]


def activity(name, given):
    """A tool that is being used, in words for the display (21 characters)."""
    given = given if isinstance(given, dict) else {}
    file = os.path.basename(str(given.get("file_path") or given.get("notebook_path") or given.get("path") or ""))
    what = {"Read": f"Reading {file}", "Edit": f"Editing {file}", "Write": f"Writing {file}", "NotebookEdit": f"Editing {file}",
            "Bash": f"$ {given.get('command', '')}", "Grep": "Searching", "Glob": "Looking for files", "WebSearch": "Searching the web",
            "WebFetch": "Reading a web page", "Task": "Asking a helper", "Agent": "Asking a helper"}.get(name, name)
    return plain(what, 21)


# ----------------------------------------------------------------------------------------------------------------------
# Work for the sessions
# ----------------------------------------------------------------------------------------------------------------------
@dataclass
class Command:
    session: Saved
    text: str
    keychain: int = 0
    until: float = 0


@dataclass
class Work:
    """What the keychain gave one session to do."""
    session: Saved
    waiting: list = field(default_factory=list)
    now: Command = None
    there: bool = False                                                      # "now" is carried out in the app, not by a program of ours
    process: object = None
    since: float = 0
    activity: str = ""
    stopped: bool = False


class Keychain:
    """One keychain at the other side of the phone."""

    def __init__(self, conn):
        self.conn = conn
        self.sealed = None
        self.trusted = False                                                 # it has shown that it knows the key
        self.looking = False                                                 # its Claude page is open
        self.open = ""                                                       # key of the session on its page
        self.talk = None                                                     # (number, key) of the command being spoken
        self.last_list = None
        self.popups, self.pause = [], None                                   # (message, is it still true?): they wait for the pop-up before


class Helper:
    def __init__(self, settings, claude, phone=None):
        self.settings, self.claude, self.fixed_phone = settings, claude, phone
        self.work = {}                                                       # session ID -> Work
        self.asked = {}                                                      # ticket -> Command
        self.answers = []                                                    # for the phone's page, newest first
        self.short = {}                                                      # session ID -> (its answer for the display, what was said last then)
        self.fresh = {}                                                      # session ID -> has the keychain shown it?
        self.keychains = {}
        self.send = None                                                     # to the phone, while it is connected
        self.told_web = {}
        self.tasks = set()
        self.looked = (0.0, {})
        self.complained = None                                               # address of a phone with another key
        self.wrong, self.scolded = {}, -1e9                                  # connection -> its failures; when that was last in the log

    def later(self, job):
        task = asyncio.ensure_future(job)
        self.tasks.add(task)
        task.add_done_callback(self.finished)

    def finished(self, task):
        self.tasks.discard(task)
        if not task.cancelled() and task.exception():
            log("a step failed:", repr(task.exception()))

    # ---- what there is ----
    async def look(self, most_age=1.0):
        """The sessions that are open in other programs."""
        if time.monotonic() - self.looked[0] > most_age:
            try:
                ours = {w.process.pid for w in self.work.values() if w.process}
                self.looked = (time.monotonic(), await self.claude.running(ours))
            except (OSError, ValueError, asyncio.TimeoutError) as e:
                log("the list of running sessions is not available:", type(e).__name__)
                raise Trouble("Claude doesn't answer here")
        return self.looked[1]

    def sessions(self):
        return saved_sessions(self.claude.config, MAX_LISTED, archived())

    def find(self, key):
        return next((s for s in saved_sessions(self.claude.config) if s.key == key), None)

    def mark(self, session, running):
        """- free, o open on the laptop, b busy there, r works for the keychain, a the same in the app, q waits for its turn."""
        work, there = self.work.get(session.id), running.get(session.id)
        m = ("a" if work.there else "r") if work and work.now else "q" if work and work.waiting else \
            "-" if not there else "o" if there.status == "idle" else "b"
        return m + ("!" if session.id in self.fresh else "")

    def info(self, session, mark, running):
        there = running.get(session.id)
        asks = "asks" if there and there.status == "waiting" else ""
        doing = {"o": "open", "b": asks or "busy", "r": "works", "a": asks or "works", "q": "waits"}
        words = "NEW" if mark.endswith("!") else doing.get(mark[0], "")
        rest = age(time.time() - session.used)
        room = 21 - len(rest) - 1 - (len(words) + 1 if words else 0)
        return " ".join(w for w in (words, plain(os.path.basename(session.cwd) or "/", 40)[:max(0, room)], rest) if w)

    # ---- to the keychain and to the phone's page ----
    def tell(self, k, text):
        if self.send and k.sealed and k.trusted:
            self.send(f"K\t{k.conn}\t{k.sealed.seal(text).hex()}")

    def show_list(self, k, sessions, running):
        rows = []
        for s in sessions:
            mark = self.mark(s, running)
            rows.append("\t".join((s.key, mark, plain(s.title, 40), self.info(s, mark, running))))
        rows = "\n".join(rows)
        if rows != k.last_list:
            k.last_list = rows
            self.tell(k, "L\t" + rows)

    def show_session(self, k, s, running):
        last = last_answer(s.path)
        short, was = self.short.get(s.id, ("", None))
        if was != last and s.id not in self.fresh:                           # nothing was asked from here, or it went on on the laptop
            full, short = split_answer(last)
            self.keep_answer(s, "", full, quiet=True)
        self.tell(k, "\t".join(("S", s.key, self.mark(s, running), plain(s.title, 40), *self.doing(s))) + "\n" + short[:MAX_SHORT])

    def doing(self, s):
        work = self.work.get(s.id)
        return (str(int(time.time() - work.since)) if work.now else "0", work.activity) if work else ("0", "")

    def show_work(self, s):
        """Its mark and what it is doing, to the keychains that look."""
        for k in self.keychains.values():
            if k.looking:
                self.tell(k, "\t".join(("W", s.key, self.mark(s, self.looked[1]), *self.doing(s))))

    def is_doing(self, work, what):
        if work.activity != what:
            work.activity = what
            self.show_work(work.session)

    def keep_answer(self, s, said, full, declined=(), quiet=False):
        """The full answers for the page in the phone app; opening a session shows its last one there, too."""
        full = full if len(full) <= MAX_FULL else full[:MAX_FULL] + "\n\n(The rest is on the laptop.)"
        newest = next((a["answer"] for a in self.answers if a["key"] == s.key), None)
        if not full or quiet and full == newest:
            return
        entry = {"key": s.key, "title": s.title, "folder": s.cwd, "time": int(s.used if quiet else time.time()), "said": said,
                 "answer": full, "declined": list(declined)}
        others = [a for a in self.answers if not (quiet and a["key"] == s.key and not a["said"])]
        self.answers = [entry] + others[:9]
        self.web("answers", self.answers)

    def web(self, what, data):
        text = json.dumps(data, ensure_ascii=False)
        while len(text) > 250_000:                                           # the oldest are only on the laptop then
            data = data[:-1]
            text = json.dumps(data, ensure_ascii=False)
        text = text.encode("utf-8", "replace").decode()                      # a title may end with half an emoji
        if self.send and self.told_web.get(what) != text:
            self.told_web[what] = text
            self.send(f"WEB\t{what}\n{text}")

    async def refresh(self, page=False):
        """Every few seconds, while somebody looks at the list; page: on the phone."""
        looking = [k for k in self.keychains.values() if k.trusted and k.looking]
        if looking or page:
            running, sessions = await self.look(), self.sessions()
            for k in looking:
                if not k.open:
                    self.show_list(k, sessions, running)
                elif (s := self.find(k.open)) and s.id not in self.work:
                    self.show_work(s)                                        # it may have become busy or free on the laptop
            self.web("sessions", [{"key": s.key, "title": s.title, "folder": s.cwd, "time": int(s.used),
                                   "mark": self.mark(s, running)} for s in sessions])

    # ---- from the keychain ----
    async def from_keychain(self, k, text):
        what, _, rest = text.partition("\t")
        if what == "HI":
            if k.trusted:
                return
            for other in self.keychains.values():                            # there is one keychain; this is its new connection
                other.trusted = False
            k.trusted = True
            self.wrong.pop(k.conn, None)
            self.send(f"TRUST\t{k.conn}")
            log("the keychain is connected, firmware", plain(rest, 20))
            self.tell(k, "N")
            self.remind(k)
        elif not k.trusted:
            return
        elif what == "LIST":
            k.looking, k.open, k.last_list = True, "", None
            await self.refresh()
        elif what == "GET":
            k.looking, k.open = True, rest
            s = self.find(rest)
            if s:
                self.show_session(k, s, await self.look())
            else:
                self.tell(k, "E\tThat session is gone")
        elif what == "TALK":
            number, _, key = rest.partition("\t")
            k.talk = (number, key)
        elif what == "YES":
            self.confirmed(k, rest)
        elif what == "NO":
            self.asked.pop(rest, None)
        elif what == "STOP":
            self.stop(k, rest)
        elif what == "GOT":
            key, _, read = rest.partition("\t")
            for sid in [sid for sid in self.fresh if key_of(sid) == key]:
                if read == "1":
                    del self.fresh[sid]
                    if s := self.find(key):
                        self.show_work(s)                                    # without the mark for "new"
                else:
                    self.fresh[sid] = True
        elif what == "BYE":
            k.looking, k.open, k.talk = False, "", None

    def announce(self, s, message, still_true):
        """A session is done, or needs somebody: on its own page that is there at once, else pop-ups come one after the other."""
        for k in self.keychains.values():
            if k.open == s.key:
                self.tell(k, message)
            else:
                k.popups.append((message, still_true))
                if not k.pause:
                    self.next_popup(k)

    def next_popup(self, k):
        k.pause = None
        while k.popups and k.trusted and not k.pause:
            message, still_true = k.popups.pop(0)
            if still_true():
                self.tell(k, message)
                k.pause = asyncio.get_running_loop().call_later(POPUP_S, self.next_popup, k)

    @staticmethod
    def answer(s, short):
        return f"D\t{s.key}\t{plain(s.title, 40)}\n{short[:MAX_SHORT]}"

    def remind(self, k):
        """Answers that came while the keychain was away."""
        k.popups.clear()
        new = [sid for sid, shown in self.fresh.items() if not shown]
        s = self.find(key_of(new[0])) if len(new) == 1 else None
        if s:
            self.tell(k, self.answer(s, self.short.get(s.id, ("",))[0]))
        elif new:
            self.tell(k, f"P\t\t{len(new)} new answers\tOpen the Claude page to read them")
            for sid in new:
                self.fresh[sid] = True

    async def said(self, conn, number, text):
        """The phone has turned the recording into text: show it, with a ticket for D7."""
        k = self.keychains.get(conn)
        if not k or not k.trusted or not k.talk or k.talk[0] != number:
            return
        key, k.talk = k.talk[1], None
        s = self.find(key)
        text = spoken(text)
        shown = plain(text, 1 << 20)
        work = s and self.work.get(s.id)
        trouble = ("That session is gone" if not s else
                   "Can't show these letters" if hidden_from(text) else
                   "Didn't catch that" if not shown else
                   "Too long. Say it in parts" if len(shown) > MAX_WORDS else
                   "Too many are waiting" if work and len(work.waiting) >= MAX_WAITING else "")
        if trouble:
            self.tell(k, "E\t" + trouble)
            return
        ticket = secrets.token_hex(4)
        self.asked = {ticket: Command(s, text, conn, time.monotonic() + TICKET_S)}   # only what is on the card now
        self.tell(k, f"A\t{ticket}\t{number}\t{key}\n{shown}")

    def confirmed(self, k, ticket):
        c = self.asked.pop(ticket, None)
        if not c or c.keychain != k.conn or c.until < time.monotonic():
            self.tell(k, "E\tToo late - not sent")
            if s := self.find(k.open):
                self.show_work(s)                                            # its page says "Sending"
            return
        work = self.work.setdefault(c.session.id, Work(c.session))
        work.waiting.append(c)
        self.advance()
        self.show_work(work.session)

    def advance(self):
        """Start what can start: in a session one command after the other, and not too many programs at once."""
        for work in list(self.work.values()):
            ours = sum(bool(w.now and not w.there) for w in self.work.values())
            if work.waiting and not work.now and (ours < MAX_RUNS or work.session.id in self.looked[1]):
                work.now, work.there, work.stopped = work.waiting.pop(0), False, False
                work.since, work.activity = time.time(), "Starting"
                self.later(self.run(work, work.now))

    def stop(self, k, key):
        """Everything the keychain gave this session. What runs in the app can only be stopped there."""
        work = next((w for w in self.work.values() if w.session.key == key), None)
        if not work:
            return
        dropped, work.waiting = work.waiting, []
        if work.there and work.now:
            self.tell(k, "E\t" + ("The waiting ones are dropped" if dropped else "Stop it on the laptop"))
        elif work.now:
            work.stopped = True
            self.is_doing(work, "Stopping")
            if work.process:
                self.later(self.end(work.process))
        elif dropped:
            self.done(work, dropped[0], "", "Stopped before it began.")

    @staticmethod
    async def end(p):
        """Ask first (Claude then keeps the conversation in order), insist later."""
        for how in (signal.SIGINT, signal.SIGTERM, signal.SIGKILL):
            with contextlib.suppress(ProcessLookupError):
                if how is signal.SIGKILL:
                    os.killpg(p.pid, how)
                else:
                    p.send_signal(how)
            with contextlib.suppress(asyncio.TimeoutError):
                await asyncio.wait_for(asyncio.shield(p.wait()), 5)
                return

    # ---- one command ----
    async def run(self, work, c):
        full, trouble, declined = "", "", []
        try:
            there, opened = (await self.look(0)).get(c.session.id), False
            if work.stopped:                                                 # while we were looking
                raise Trouble("Stopped.")
            if there:
                full = await self.in_the_app(work, c, there)
            else:
                full = await self.by_ourselves(work, c, declined)
                with contextlib.suppress(Trouble):                           # the answer is there, whatever this says
                    opened = c.session.id in await self.look(0)
                if opened:
                    full += "\n\n(This session was opened on the laptop while it worked. Close and open it there to see this answer.)"
        except Trouble as e:
            trouble = str(e)
        except Exception as e:                                               # the keychain must not wait for ever
            log("a command failed:", repr(e))
            trouble = f"The helper on the laptop had a problem ({type(e).__name__})."
        self.looked = (0.0, {})
        with contextlib.suppress(Exception):
            await self.look()
        work.now = work.process = None                                       # not before: the next one must not begin in between
        self.done(work, c, full, trouble, declined)
        self.advance()

    async def by_ourselves(self, work, c, declined):
        """Nobody has the session open: the official program continues it, without anybody who could allow anything."""
        if not os.path.isdir(c.session.cwd):
            raise Trouble("Its folder is gone: " + c.session.cwd)
        if not belongs(c.session.path, c.session.cwd):
            raise Trouble("Its folder isn't known. Open it on the laptop.")
        if work.stopped:
            raise Trouble("Stopped.")
        p = work.process = await self.claude.start(c.session)
        log("session", c.session.key, "started")
        errors = asyncio.ensure_future(p.stderr.read())
        try:
            if work.stopped:
                self.later(self.end(p))
            text = " " + c.text if c.text.startswith("/") else c.text        # a slash command only by accident: speech has none
            with contextlib.suppress(ConnectionError):
                p.stdin.write((text + REQUEST).encode())
                await p.stdin.drain()
            p.stdin.close()
            result = None
            while True:
                try:
                    line = await asyncio.wait_for(p.stdout.readline(), AFTER_ANSWER_S if result else SILENT_RUN_S)
                except asyncio.TimeoutError:
                    if not result:
                        raise
                    await self.end(p)                                        # it only waits for something in the background
                    break
                if not line:
                    break
                with contextlib.suppress(ValueError):
                    event = json.loads(line)
                    if event.get("type") == "result":
                        result = event
                    self.happened(work, event, declined)
            code = await p.wait()
            said = (await errors).decode("utf-8", "replace")
        except asyncio.TimeoutError:
            raise Trouble("Nothing happened for two hours: stopped.")
        finally:
            if p.returncode is None:
                await self.end(p)
            errors.cancel()
        if work.stopped:
            raise Trouble("Stopped.")
        if not result:
            raise Trouble(explain(said) or f"Claude ended with code {code}.")
        if result.get("is_error") or result.get("subtype") != "success":
            raise Trouble(explain(str(result.get("result") or result.get("subtype") or said)))
        return str(result.get("result") or "")

    def happened(self, work, event, declined):
        if event.get("type") == "system" and event.get("subtype") == "permission_denied":
            self.is_doing(work, plain(f"Declined: {event.get('tool_name', '')}", 21))
        elif event.get("type") == "assistant" and not event.get("parent_tool_use_id"):
            self.is_doing(work, self.step(event) or work.activity)
        elif event.get("type") == "result":
            declined += [activity(d.get("tool_name", ""), d.get("tool_input")) for d in event.get("permission_denials") or []]

    @staticmethod
    def step(entry):
        what = ""
        for b in blocks(entry):
            what = activity(b.get("name", ""), b.get("input")) if b.get("type") == "tool_use" else "Writing" if b.get("type") == "text" else what
        return what

    async def in_the_app(self, work, c, there):
        """The session is open: the command goes into its inbox and is carried out there, in the same conversation and with the
        permissions the user gave it there. The answer is read from the saved conversation."""
        if not there.inbox:
            raise Trouble("It is open on the laptop and takes no messages there. Close it there first.")
        work.there = True
        asks = 2 if there.status == "waiting" else 0                         # seen so often in a row; once = it answers that itself
        self.is_doing(work, NEEDS_YOU if asks else "Waits: busy there" if there.status != "idle" else "Starting")
        added = Added(c.session.path)
        number = await self.claude.post(there, c.session, c.text + APP_REQUEST % time.strftime("%H:%M:%S"))
        log("session", c.session.key, "is open: posted into its inbox")
        taken = joined = complete = cut_off = over = False
        said, idle_since = {}, None                                          # message ID -> its text
        while True:
            await asyncio.sleep(0.5)
            now = self.claude.record(there.pid, c.session.id).get("status")
            for e in added.entries():
                origin = e.get("origin") or (e.get("attachment") or {}).get("origin") or {}
                if origin.get("msg_id") == number:
                    taken, joined = True, e.get("type") == "attachment"      # joined = read in the middle of other work
                    self.is_doing(work, "Working")
                elif taken and e.get("type") == "assistant":
                    text = "\n".join(b.get("text", "") for b in blocks(e) if b.get("type") == "text").strip()
                    if e.get("isApiErrorMessage"):
                        raise Trouble(explain(text))
                    if (e.get("message") or {}).get("model") == NOT_CLAUDE:
                        continue
                    if text:
                        m = (e.get("message") or {}).get("id")
                        said[m] = f"{said[m]}\n{text}" if m in said else text
                    self.is_doing(work, self.step(e) or work.activity)
                    complete = (e.get("message") or {}).get("stop_reason") not in (None, "tool_use")
                    cut_off = False
                elif taken and e.get("type") == "user" and any(b.get("text", "").startswith("[Request interrupted") for b in blocks(e)):
                    cut_off = True                                           # (in other entries: copies of an earlier stop)
                elif taken and (complete or cut_off) and not any(b.get("type") == "tool_result" for b in blocks(e)):
                    over = True                                              # the next message: what follows answers that one
                    break
            if over or joined and any(KEYCHAIN_LINE.search(t) for t in said.values()):
                break                                                        # the rest is about the other work
            asks = asks + 1 if now == "waiting" else 0
            if asks >= 2:
                self.is_doing(work, NEEDS_YOU)
                if asks == 2:                                                # once for every question
                    self.announce(c.session, f"P\t{c.session.key}\t{plain(c.session.title, 40)}\t{NEEDS_YOU}",
                                  lambda: work.now is c and work.activity == NEEDS_YOU)
            elif now == "busy" and work.activity == NEEDS_YOU:
                self.is_doing(work, "Working" if taken else "Waits: busy there")
            idle_since = (idle_since or time.monotonic()) if now in ("idle", None) else None
            idle = time.monotonic() - idle_since if idle_since else 0
            if taken and (complete and idle >= 0.5 or idle > 3):
                break
            if not taken and idle > (NOT_TAKEN_S if now else 1):
                raise Trouble("The session did not take the message. Look at it on the laptop." if now else
                              "It was closed on the laptop before it read this. Not done.")
        if cut_off:
            raise Trouble("Stopped on the laptop.")
        if not complete and not joined:
            raise Trouble("It ended on the laptop without an answer.")
        return next((t for t in reversed(said.values()) if KEYCHAIN_LINE.search(t)), next(reversed(said.values()), ""))

    def done(self, work, c, full, trouble, declined=()):
        s = work.session
        answer, short = split_answer(full)
        if trouble:
            answer, short = trouble, plain(trouble, 300)
        short = short or "Done."
        if declined and not trouble:
            short = plain(short, 400) + "\n" + plain("Declined: " + ", ".join(dict.fromkeys(declined)), 150)
        log("session", s.key, "is done" if not trouble else "stopped" if work.stopped else "had a problem")
        work.activity = ""
        if not work.waiting:
            self.work.pop(s.id, None)
        self.short[s.id] = short, last_answer(s.path)
        self.fresh[s.id] = False
        self.keep_answer(s, c.text, answer, declined)
        self.show_work(s)
        self.announce(s, self.answer(s, short), lambda: s.id in self.fresh)  # not if it was read in the meantime

    # ---- the phone ----
    async def from_phone(self, text):
        head, _, body = text.partition("\n")
        what, *rest = head.split("\t")
        if what == "K" and len(rest) == 2:
            await self.frame(rest[0], rest[1])
        elif what == "GONE" and rest:
            self.wrong.pop(rest[0], None)
            if k := self.keychains.pop(rest[0], None):
                k.trusted = False
        elif what == "SAID" and len(rest) == 2:
            await self.said(rest[0], rest[1], body)
        elif what == "LOOK":                                                 # its page is open; the keychain doesn't have to wait for that
            self.later(self.refresh(page=True))

    async def frame(self, conn, frame):
        """From a keychain (or from something that says it is one)."""
        k = self.keychains.get(conn)
        try:
            if frame.startswith("HI:"):
                theirs, ours = bytes.fromhex(frame[3:]), secrets.token_bytes(16)
                if len(theirs) != 16:
                    return
                strangers = [c for c, other in self.keychains.items() if not other.trusted and c != conn]
                for c in strangers[:-7]:
                    del self.keychains[c]
                k = self.keychains[conn] = Keychain(conn)
                k.sealed = Sealed(self.settings.key("keychain"), theirs, ours, False)
                self.send(f"K\t{conn}\tHI:{ours.hex()}")
                return
            if not k or not k.sealed:
                return                                                       # it is about to start over
            text = k.sealed.open(bytes.fromhex(frame))
        except (InvalidTag, ValueError):
            if k and k.trusted:
                log("a message was lost, starting over")
                self.later(self.again(conn))
            elif k:                                                          # it asks again by itself; once can happen, when messages are late
                self.wrong[conn] = self.wrong.get(conn, 0) + 1
                if self.wrong[conn] > 1 and time.monotonic() - self.scolded > 600:
                    self.scolded = time.monotonic()
                    log("a keychain has another key (if it is yours: pair it again)")
            if k:
                k.sealed, k.trusted = None, False
            return
        try:
            await self.from_keychain(k, text)
        except Trouble as e:
            self.tell(k, f"E\t{plain(str(e), 45)}")
        except Exception as e:                                               # one odd value must not end the helper
            log("a request failed:", repr(e))
            self.tell(k, "E\tThe helper had a problem")

    async def again(self, conn):
        """The keychain doesn't know yet that its channel is broken: the phone tells it, unless it has started over by then."""
        await asyncio.sleep(5)
        k = self.keychains.get(conn)
        if self.send and not (k and k.sealed):
            self.send(f"DROP\t{conn}")

    async def talk_to(self, address):
        """One connection to the phone, until it ends. True = it was our phone."""
        reader, writer = await asyncio.wait_for(asyncio.open_connection(*address), 5)
        greeting = b"AIKC-CLAUDE 1\n"
        ours, known, greeted = secrets.token_bytes(16), False, False
        try:
            writer.write(greeting + ours)
            theirs = await asyncio.wait_for(reader.readexactly(len(greeting) + 16), 5)
            if not theirs.startswith(greeting):
                return False
            sealed, greeted = Sealed(self.settings.key("phone"), ours, theirs[len(greeting):], True), True

            def send(text):
                box = sealed.seal(text)
                writer.write(struct.pack(">I", len(box)) + box)

            async def receive(limit):
                size, = struct.unpack(">I", await asyncio.wait_for(reader.readexactly(4), limit))
                if not 16 < size <= 1 << 20:
                    raise ConnectionError("a message of an impossible size")
                return sealed.open(await asyncio.wait_for(reader.readexactly(size), 20))

            send("HELLO\t1")
            if not (await receive(5)).startswith("HELLO"):
                return False
            known, self.send, self.told_web, self.complained = True, send, {}, None
            self.keychains.clear()
            log("connected to the phone at", address[0])
            self.web("answers", self.answers)

            async def every_5_s(what):
                while True:
                    await asyncio.sleep(5)
                    try:
                        await what()
                    except Trouble:
                        pass
                    except Exception as e:
                        log("a refresh failed:", repr(e))

            async def ping():
                send("PING")
            ticking = [asyncio.ensure_future(every_5_s(ping)), asyncio.ensure_future(every_5_s(self.refresh))]
            try:
                while True:
                    await self.from_phone(await receive(20))
                    await writer.drain()
            finally:
                for t in ticking:
                    t.cancel()
        except (InvalidTag, asyncio.IncompleteReadError, asyncio.TimeoutError, OSError):
            if known:
                log("the phone is gone")
            elif greeted and self.complained != address:
                self.complained = address                                    # once is enough
                log("the phone at", address[0], "has another key: pair it again")
        finally:
            if known:
                self.send = None
                self.keychains.clear()
                self.asked.clear()                                           # what was on the card is not sent any more
            writer.close()
        return known

    async def find_phones(self):
        """Who answers the question the keychain asks, too? The last one first."""
        found = [self.settings.data["phone"]] if self.settings.data.get("phone") else []
        loop = asyncio.get_running_loop()
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
            s.setblocking(False)
            for to in {"255.255.255.255", *found}:
                with contextlib.suppress(OSError):
                    s.sendto(b"AIKC? laptop", (to, DISCOVERY_PORT))
            end = loop.time() + 1.5
            while loop.time() < end:
                with contextlib.suppress(asyncio.TimeoutError, OSError):
                    data, (ip, _) = await asyncio.wait_for(loop.sock_recvfrom(s, 256), max(0.01, end - loop.time()))
                    if data.startswith(b"AIKC!") and ip not in found:
                        found.append(ip)
        finally:
            s.close()
        return [(ip, LINK_PORT) for ip in found]

    async def serve(self):
        pause = 3
        while True:
            for address in [self.fixed_phone] if self.fixed_phone else await self.find_phones():
                ours = False
                with contextlib.suppress(OSError, asyncio.TimeoutError, asyncio.IncompleteReadError):
                    ours = await self.talk_to(address)
                if ours:
                    pause = 1
                    if not self.fixed_phone and self.settings.data.get("phone") != address[0]:
                        self.settings.data["phone"] = address[0]
                        try:
                            self.settings.save()
                        except OSError as e:
                            log("the phone's address could not be saved:", e.strerror)
                    break
            await asyncio.sleep(pause)
            pause = min(30, pause * 1.5)

    async def close(self):
        """Nothing goes on working unseen."""
        for work in list(self.work.values()):
            if work.waiting and not work.now:
                self.done(work, work.waiting[0], "", "Stopped before it began.")
            work.waiting, work.stopped = [], True
        ours = [w for w in self.work.values() if w.process]
        await asyncio.gather(*(self.end(w.process) for w in ours))
        for _ in range(60):                                                  # until the keychain knows it
            if not any(w.now for w in ours):
                break
            await asyncio.sleep(0.05)


class Trouble(Exception):
    """Something the user should read."""


def explain(text):
    """An error of the official program, for somebody without a keyboard."""
    t = " ".join((text or "").split())
    if re.search(r"claude auth login|/login|authenticat|log ?in again|OAuth", t, re.I):
        return "Claude needs you to sign in again on the laptop (claude auth login)."
    if "No conversation found" in t:
        return "Claude can't find that session any more."
    return t[:300]


# ----------------------------------------------------------------------------------------------------------------------
# Handing over the keys, by USB cable
# ----------------------------------------------------------------------------------------------------------------------
APP = "com.aikeychain.app"
APP_FOLDER = f"/sdcard/Android/data/{APP}/files"
KEYCHAIN_PORTS = "/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_*"


def pair_keychain(key):
    import serial                                                            # python3-serial
    ports = sorted(glob.glob(KEYCHAIN_PORTS))
    if len(ports) != 1:
        return "it is not on the USB cable" if not ports else "more than one ESP32 is connected"
    port = serial.Serial()
    port.port, port.baudrate, port.timeout, port.dtr, port.rts = ports[0], 115200, 0.2, False, False
    port.open()                                                              # restarts it
    try:
        order = f"CLAUDE-KEY {key.hex() if key else 'OFF'}\n"
        text, sent, end = b"", 0.0, time.monotonic() + 25
        while time.monotonic() < end:
            text += port.read(4096)
            if b"[claude] key saved" in text:
                return None
            if b"[cmd] unknown: CLAUDE-KEY" in text:
                return "its firmware is too old for this"
            if b"[boot] type HELP" in text and time.monotonic() - sent > 4:
                port.write(b"\n" + order.encode())
                sent = time.monotonic()
        return "it did not answer"
    finally:
        port.close()


def pair_phone(key):
    """The app takes the file when it comes to the front, and deletes it. No other app can read that folder."""
    import subprocess
    import tempfile

    def adb(*args):
        return subprocess.run(["adb", *args], capture_output=True, text=True, timeout=30)

    def to_the_front():                                                      # as a tap on its icon does it
        adb("shell", "am", "start", "-a", "android.intent.action.MAIN", "-c", "android.intent.category.LAUNCHER", "--activity-single-top",
            "-n", APP + "/.MainActivity")
    if not shutil.which("adb"):
        return "adb is not installed"
    if [line.split("\t")[1:] for line in adb("devices").stdout.splitlines()[1:] if "\t" in line].count(["device"]) != 1:
        return "it is not on the USB cable (or USB debugging is off)"
    if APP not in adb("shell", "pm", "list", "packages", APP).stdout:
        return "the AI Keychain app is not installed"
    to_the_front()                                                           # it may never have run
    with tempfile.NamedTemporaryFile("w", suffix=".key") as f:               # 0600
        f.write(key.hex() if key else "OFF")
        f.flush()
        pushed = adb("push", f.name, APP_FOLDER + "/claude.key")
    if pushed.returncode:
        return "the key could not be copied: " + pushed.stderr.strip()[:200]
    to_the_front()
    start = time.monotonic()
    hinted = False
    while (waited := time.monotonic() - start) < 60:
        if "No such file" in (r := adb("shell", "ls", APP_FOLDER + "/claude.key")).stderr + r.stdout:
            return None
        if waited > 5 and not hinted:
            hinted = True
            print("phone: unlock it and open the AI Keychain app, then it takes the key")
        time.sleep(0.5)
    adb("shell", "rm", "-f", APP_FOLDER + "/claude.key")
    return "the app did not take the key: is it the version with the Claude page?"


def pair(settings, who, forget=False):
    if forget or not settings.data.get("key"):
        settings.new_key()                                                   # the old ones open nothing any more
    good = True
    for name, hand_over in (("keychain", pair_keychain), ("phone", pair_phone)):
        if name in who:
            problem = hand_over(None if forget else settings.key(name))
            good = good and (not problem or forget)
            print(f"{name}: " + (problem or ("forgotten" if forget else "paired")))
    if forget:
        print("The old keys are worthless now, also on devices that are not here.")
    return good


# ----------------------------------------------------------------------------------------------------------------------
async def check(settings, claude):
    """The problems, in words. The first one that stops everything comes last."""
    version = await claude.version()
    if not version or version < OLDEST_CLAUDE:
        print(f"claude {'.'.join(map(str, version or ()))} is too old. Update it with: claude update")
        return False
    print(f"claude {'.'.join(map(str, version))}: {claude.program}")
    try:
        if not await claude.signed_in():
            print("It is not signed in: only sessions that are open in the desktop app will answer. Sign in with: claude auth login")
    except asyncio.TimeoutError:
        print("claude doesn't say whether it is signed in")
    try:
        await claude.running()
    except (OSError, ValueError, asyncio.TimeoutError):
        print("claude agents --json doesn't work (is disableAgentView set in its settings?). Without it nobody can tell which sessions are open.")
        return False
    if not settings.data.get("key"):
        print("No key yet. Connect the keychain and the phone by USB and run: claude_helper.py pair")
        return False
    return True


async def run(settings, claude):
    if not await check(settings, claude):
        return 1
    helper = Helper(settings, claude)
    stop = asyncio.Event()
    for s in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):                 # Ctrl+C, systemd, the terminal's window was closed
        if signal.getsignal(s) != signal.SIG_IGN:                            # (unless it was started with nohup)
            asyncio.get_running_loop().add_signal_handler(s, stop.set)
    serving = asyncio.ensure_future(helper.serve())
    log("looking for the phone (Ctrl+C ends this)")
    waiting = asyncio.ensure_future(stop.wait())
    await asyncio.wait({serving, waiting}, return_when=asyncio.FIRST_COMPLETED)
    await helper.close()                                                     # while the keychain can still be told
    trouble = serving.exception() if serving.done() else None
    serving.cancel()
    waiting.cancel()
    if trouble:
        log("the helper had to end:", repr(trouble))
        return 1
    return 0


async def show(settings, claude):
    helper = Helper(settings, claude)
    running = await helper.look()
    for s in helper.sessions():
        m = helper.mark(s, running)
        print(f"{m:2} {plain(s.title, 40):40}  {helper.info(s, m, running)}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("command", choices=("run", "pair", "unpair", "status", "list"))
    p.add_argument("--only", choices=("keychain", "phone"), help="pair just this one")
    a = p.parse_args()
    settings, claude = Settings(), Claude()
    who = [a.only] if a.only else ["keychain", "phone"]
    if not os.access(claude.program, os.X_OK):
        sys.exit("Claude Code (claude) is not installed for this user.")
    if a.command == "status":
        ok = asyncio.run(check(settings, claude))
        phones = asyncio.run(Helper(settings, claude).find_phones())
        print("phone app: " + (", ".join(ip for ip, _ in phones) or "nobody answers"))
        return 0 if ok else 1
    if a.command == "list":
        asyncio.run(show(settings, claude))
        return 0
    os.makedirs(settings.folder, mode=0o700, exist_ok=True)
    with open(os.path.join(settings.folder, "claude.lock"), "w") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            sys.exit("It is already running." if a.command == "run" else
                     "The helper is running and would go on with the old keys. Stop it first (Ctrl+C in its window), then try again.")
        if a.command == "run":
            return asyncio.run(run(settings, claude))
        return 0 if pair(Settings(), who, forget=a.command == "unpair") else 1


if __name__ == "__main__":
    sys.exit(main())
