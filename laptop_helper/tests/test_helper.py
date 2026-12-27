#!/usr/bin/env python3
"""claude_helper.py with the real programs around it: claude, the desktop app's claude, and the keychain's claude.cpp.
Only the keychain's display, the phone's speech recognition and Claude's servers are played. Nothing of the user's own sessions, settings or sign-in is touched.

    test_helper.py <keychain program> <part>...      parts: see PARTS at the end; run.sh runs them side by side
"""
import asyncio
import glob
import json
import os
import shutil
import sys
import time

here = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [here, os.path.dirname(here)]
sys.dont_write_bytecode = True
import claude_helper as h                                                    # noqa: E402
from laptop import CLI, Laptop                                        # noqa: E402

KEYCHAIN = os.path.abspath(sys.argv[1])
APP = max(glob.glob(os.path.expanduser("~/.config/Claude/claude-code/*/*/claude")), key=os.path.getmtime, default=CLI)
failed = 0


def check(what, good, seen=""):
    global failed
    failed += not good
    print(("   ok   " if good else "   FAIL ") + what + ("" if good else f"   <- {str(seen)[:600]}"), flush=True)


async def until(condition, limit=20):
    end = time.monotonic() + limit
    while not (good := condition()) and time.monotonic() < end:
        await asyncio.sleep(0.03)
    return good


class Keychain:
    """claude.cpp in a program of its own (keychain.cpp)."""

    def __init__(self, key):
        self.key, self.news, self.sent, self.state, self.phone, self.lock = key, [], [], {}, None, asyncio.Lock()

    async def start(self):
        self.p = await asyncio.create_subprocess_exec(KEYCHAIN, stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE)
        await self.do(f"key {self.key.hex()}")
        self.sent.clear()
        self.passes = asyncio.ensure_future(self.main_loop())
        return self

    async def main_loop(self):
        while True:
            await asyncio.sleep(0.3)
            await self.do("state")

    async def do(self, order):
        out = []
        async with self.lock:
            self.p.stdin.write(order.encode("latin-1") + b"\n")
            while (line := (await self.p.stdout.readline()).decode().rstrip("\n")) != ".":
                if not line:
                    raise SystemExit("FAIL: the keychain program crashed (see above)")
                what, _, rest = line.partition(" ")
                if what == "send":
                    out.append(rest)
                elif what == "news":
                    self.news.append(json.loads(rest))
                elif what == "state":
                    self.state = json.loads(rest)
        self.sent += out
        for m in out:
            if self.phone:
                await self.phone.from_keychain(self, m)
        return self.state

    def last(self, what):
        return next((n for n in reversed(self.news) if n["what"] == what), None)

    def row(self, title):
        return next((s for s in self.state["list"] if s["title"] == title), {})


class App:
    """A session that is open in the desktop app: the app talks to its claude program in lines of JSON, like here."""

    def __init__(self, world, session, *more):
        self.world, self.session, self.more, self.asked, self.results = world, session, more, [], []

    async def start(self):
        env = {**self.world.claude.env, "CLAUDE_CODE_ENTRYPOINT": "claude-desktop"}
        self.p = await asyncio.create_subprocess_exec(
            APP, "-p", "--input-format", "stream-json", "--output-format", "stream-json", "--verbose", "--resume", self.session,
            "--permission-prompt-tool", "stdio", *self.more, cwd=self.world.work, env=env, limit=1 << 24,
            stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.DEVNULL)
        self.reading = asyncio.ensure_future(self.read())
        await self.say("REMEMBER " + "OPENED")                               # it takes messages after its first turn at the latest
        await until(lambda: self.results)
        return self

    async def read(self):
        while line := await self.p.stdout.readline():
            m = json.loads(line)
            if m.get("type") == "result":
                self.results.append(m)
            elif m.get("type") == "control_request":
                self.asked.append(m)

    def write(self, m):
        self.p.stdin.write(json.dumps(m).encode() + b"\n")

    async def say(self, text):                                               # typed in the app
        self.write({"type": "user", "message": {"role": "user", "content": text}})

    async def answer(self, yes):                                             # the question the app shows
        r = self.asked.pop(0)
        self.write({"type": "control_response", "response": {"subtype": "success", "request_id": r["request_id"], "response":
                    {"behavior": "allow", "updatedInput": r["request"]["input"]} if yes else {"behavior": "deny", "message": "no"}}})

    async def interrupt(self):
        self.write({"type": "control_request", "request_id": "stop", "request": {"subtype": "interrupt"}})

    async def close(self):
        if self.p.returncode is None:
            self.p.terminate()
            await self.p.wait()


class World(Laptop):
    def __init__(self, key=True):
        super().__init__(key)
        self.apps = []

    async def __aenter__(self):
        await self.phone.start()
        self.k = await Keychain(self.settings.key("keychain")).start()
        self.conn = await self.phone.connect(self.k)
        await self.start_helper()
        return self

    async def __aexit__(self, *error):
        await self.stop_helper()
        for a in self.apps:
            await a.close()
        self.phone.conns.clear()
        self.k.passes.cancel()
        self.k.p.kill()
        await self.remove()

    async def app(self, session, *more):
        self.apps.append(await App(self, session, *more).start())
        return self.apps[-1]

    def written(self, title, *entries, at=0, name=None, project="-hand"):
        """A saved conversation written by hand. `at`: so many seconds ago."""
        folder = self.config + "/projects/" + project
        os.makedirs(folder, exist_ok=True)
        name = name or f"{abs(hash((title, len(os.listdir(folder))))):032x}"
        path = f"{folder}/{name}.jsonl"
        with open(path, "w") as f:
            for e in entries:
                f.write(json.dumps({"cwd": self.work, **e}, separators=(",", ":")) + "\n")
            if title:
                f.write(json.dumps({"type": "custom-title", "customTitle": title}, separators=(",", ":")) + "\n")
        os.utime(path, (time.time() - at,) * 2)
        return name

    # ---- what a user does with the buttons
    async def ready(self):
        good = await until(lambda: self.k.state.get("on"))
        await self.k.do("list")
        return good and await until(lambda: self.k.state["listed"])

    async def choose(self, title):
        await self.k.do("list")
        await until(lambda: self.k.row(title))
        while self.k.state["list"][self.k.state["at"]]["title"] != title:
            await self.k.do("choose 1")
        await self.k.do("open")
        return await until(lambda: self.k.state["loaded"])

    async def speak(self, text):
        """The card's words, or the reason why there is none."""
        self.phone.words, before = text, len(self.k.news)
        await self.k.do("talk")
        await until(lambda: len(self.k.news) > before, 5)
        return self.k.news[-1]["what"], self.k.state["words"] or self.k.news[-1]["text"]

    async def command(self, title, text):
        await self.choose(title)
        await self.speak(text)
        await self.yes()

    async def yes(self):
        ticket = self.k.state["ticket"]
        await self.k.do("yes")
        await until(lambda: ticket not in self.helper.asked, 3)              # it has arrived

    async def done(self, title, limit=30):
        def there():
            return next((n for n in self.k.news if n["what"] == "Done" and n["title"] == title), None)
        await until(there, limit)
        n = there()
        if n:
            self.k.news.remove(n)
        return n or {"text": "(nothing came)"}


# ----------------------------------------------------------------------------------------------------------------------
async def link():
    """Only the devices with the right keys, and nothing they say can be changed or repeated."""
    async with World() as w:
        w.written("One", said_by("user", "hello"), at=5)
        check("the keychain finds the laptop and gets the list", await w.ready() and w.k.row("One"), w.log.getvalue())
        check("the phone learns that this keychain knows the key", w.phone.trusted == {w.conn})
        everything = " ".join(w.k.sent) + w.log.getvalue()
        check("no key is in a message or in the log", not any(k.hex() in everything for k in (w.k.key, w.phone.key, bytes.fromhex(w.settings.data["key"]))))

        other = await Keychain(bytes(32)).start()
        other_conn = await w.phone.connect(other)
        await asyncio.sleep(0.5)
        check("a keychain with another key gets nothing", not other.state["on"] and w.phone.trusted == {w.conn} and not other.news)
        for i in range(400):                                                 # it doesn't stop
            w.phone.order("text", other_conn, f"CC:HI:{'00' * 16}")
            w.phone.order("text", other_conn, f"CC:{'00' * 40}")
            await asyncio.sleep(0.002)
        await asyncio.sleep(0.5)
        check("... however often it tries: nothing piles up", w.helper.wrong.get(other_conn, 0) > 20 and len(w.helper.tasks) < 5 and
              w.log.getvalue().count("another key") == 1 and w.k.state["on"] and w.helper.keychains[w.conn].trusted,
              (len(w.helper.tasks), w.helper.wrong, w.log.getvalue()[-500:]))
        for _ in range(20):                                                  # and cannot push the real one out
            stranger = await Keychain(bytes(32)).start()
            await w.phone.connect(stranger)
            stranger.passes.cancel()
            stranger.p.kill()
            w.phone.gone(stranger)
        check("twenty strangers do not disturb the real one", await w.choose("One") and w.k.state["on"])

        frame = next(m for m in reversed(w.k.sent) if m.startswith("CC:") and not m.startswith("CC:HI"))[3:]
        w.phone.send(f"K\t{w.conn}\t{frame}")                                # said twice
        check("a repeated message ends the channel", await until(lambda: w.helper.keychains[w.conn].sealed is None, 3))
        await w.k.do("list")
        check("... and it stands again by itself after a few seconds", await until(lambda: w.helper.keychains[w.conn].trusted and w.k.state["on"], 9),
              (w.helper.keychains[w.conn].trusted, w.k.state, w.log.getvalue()))

        w.k.news.clear()
        w.phone.spoil = lambda f: f[:-1] + ("0" if f[-1] != "0" else "1")
        await w.k.do("list")
        await until(lambda: w.k.news, 3)
        check("a changed message for the keychain is thrown away", w.k.last("Off") and not w.k.state["on"], w.k.news)
        w.phone.spoil = None
        check("... and the channel comes back by itself", await until(lambda: w.k.state["on"], 12), w.log.getvalue())

        w.phone.held = []                                                    # the Wi-Fi stands still while the channel is being made
        w.phone.drop()
        await until(lambda: any(m.startswith("CC:HI") for m in w.phone.held), 8)
        w.k.sent.clear()
        await until(lambda: any(m.startswith("CC:HI") for m in w.k.sent), 8)
        held, w.phone.held = w.phone.held, None
        t = time.monotonic()
        for m in held:
            await w.k.do("phone " + m)
        check("late answers from the laptop: connected again soon", await until(lambda: w.k.state["on"], 25), w.log.getvalue())
        print(f"        ({time.monotonic() - t:.1f} s after a standstill)")
        await other.do("state")
        check("the other keychain still has nothing", not other.state["on"] and not other.news)
        other.passes.cancel()
        other.p.kill()


async def phones():
    """Whom the laptop talks to."""
    async with World() as w:
        await w.ready()
        await w.stop_helper()
        w.phone.key = bytes(32)
        await w.start_helper()
        check("a phone with another key is refused", await until(lambda: "has another key" in w.log.getvalue(), 6) and not w.helper.send, w.log.getvalue())
        await w.stop_helper()

        async def other_service(reader, writer):
            writer.write(b"HTTP/1.1 400 Bad Request\r\n\r\n" + bytes(40))
        server = await asyncio.start_server(other_service, "127.0.0.1", 0)
        good = await h.Helper(w.settings, w.claude).talk_to(server.sockets[0].getsockname())
        check("another service on that port is left alone", good is False)

        w.phone.key = w.settings.key("phone")
        w.k.state["on"] = False
        await w.start_helper()
        await w.ready()
        check("the right phone works again", w.k.state["on"])
        w.written("New here", said_by("user", "hello"))
        w.phone.drop()
        await until(lambda: not w.k.state["on"])
        check("the keychain sees that the laptop is gone", w.k.last("Off"))
        check("... and that it is back", await until(lambda: w.k.state["on"], 8))
        check("the list is asked for again by itself", await until(lambda: w.k.row("New here"), 3), w.k.state["list"])


def said_by(role, text, **more):
    return {"type": role, "message": {"role": role, "content": text if role == "user" else [{"type": "text", "text": text}]}, **more}


async def lists():
    """What the list and a session's page show."""
    async with World() as w:
        for i in range(9):
            w.written(f"Old {i}", said_by("user", "hello"), at=90000 + i)
        away = w.written("Put away", said_by("user", "hello"), at=1)
        w.written("", said_by("user", "<command-name>/x</command-name>"), said_by("user", "Fix the printer please"), said_by("assistant", "Done."), at=2)
        w.written("मीटिंग ठीक करो", said_by("assistant", "**Two** things:\n\n- one\n- `two`\n\nKEYCHAIN: Do cheezen theek hain"), at=3)
        w.written("Second", said_by("assistant", "The old answer"), said_by("assistant", "of a helper", isSidechain=True), {"type": "assistant", "isApiErrorMessage": True,
                  "message": {"role": "assistant", "model": "<synthetic>", "content": [{"type": "text", "text": "API Error"}]}}, at=4000)
        w.written("", {"type": "summary"}, at=1)
        with open(w.config + "/projects/-hand/empty.jsonl", "w"):
            pass
        os.makedirs(w.dir + "/settings/Claude/claude-code-sessions/a/b")
        with open(w.dir + "/settings/Claude/claude-code-sessions/a/b/local_1.json", "w") as f:
            json.dump({"cliSessionId": away, "isArchived": True}, f)
        with open(w.dir + "/settings/Claude/claude-code-sessions/a/b/local_2.json", "w") as f:
            f.write("not json")
        await until(lambda: w.k.state.get("on"))
        w.phone.look()
        check("the phone's page has the list as soon as it is opened", await until(lambda: "sessions" in w.phone.web, 3), w.phone.web)
        await w.ready()
        titles = [s["title"] for s in w.k.state["list"]]
        check("newest first, eight of them, without archived and empty ones", titles == ["Fix the printer please", "meeting theek karo", "Second"] + [f"Old {i}" for i in range(5)], titles)
        check("folder and age", w.k.row("Second")["info"] == "work 1h ago" and w.k.row("Old 0")["info"] == "work 1d ago", w.k.state["list"])
        await w.choose("meeting theek karo")
        check("the last answer of a session, the short line if there is one", w.k.state["answer"] == "Do cheezen theek hain", w.k.state["answer"])
        check("... the phone gets the whole one", await until(lambda: "answers" in w.phone.web, 2) and w.phone.web["answers"][0]["answer"] == "**Two** things:\n\n- one\n- `two`", w.phone.web)
        await w.choose("Second")
        check("helpers and errors are not its answer", w.k.state["answer"] == "The old answer", w.k.state["answer"])
        path = next(p for p in glob.glob(w.config + "/projects/-hand/*.jsonl") if '"Second"' in open(p).read())
        with open(path, "a") as f:
            f.write(json.dumps(said_by("assistant", "A newer one"), separators=(",", ":")) + "\n")
        os.utime(path, (time.time() - 4000,) * 2)
        await w.choose("Second")
        check("it went on on the laptop: the newest answer", w.k.state["answer"] == "A newer one", w.k.state["answer"])
        answers = [a["answer"] for a in w.phone.web["answers"]]
        check("... on the phone, too, instead of the older one", answers[0] == "A newer one" and "The old answer" not in answers, answers)
        await w.choose("Old 0")
        os.remove(next(p for p in glob.glob(w.config + "/projects/-hand/*.jsonl") if '"Old 0"' in open(p).read()))
        w.k.news.clear()
        await w.k.do("open")
        check("a session that was deleted meanwhile", await until(lambda: w.k.last("Failed"), 3) and w.k.last("Failed")["text"] == "That session is gone", w.k.news)
        check("... with the same sessions", [s["title"] for s in w.phone.web["sessions"]][:1] == ["Fix the printer please"], w.phone.web.get("sessions"))


async def free():
    """A session nobody has open: it continues here, in the same conversation, without anybody who could allow anything."""
    async with World() as w:
        a, _ = await asyncio.gather(w.session("Alpha", "REMEMBER ANT"), w.session("Beta", "REMEMBER BEE"))
        await w.ready()
        await w.choose("Alpha")
        check("the card shows the words", await w.speak("REMEMBER  APPLE — “now”") == ("Ask", 'REMEMBER APPLE - "now"'), w.k.state)
        await asyncio.sleep(1)
        check("nothing is sent before D7", not any("APPLE" in t for t in w.told()))
        await w.k.do("no")
        await asyncio.sleep(1)
        check("... and nothing after D10", not any("APPLE" in t for t in w.told()) and not w.helper.work and not w.helper.asked)

        await w.speak("REMEMBER CHERRY")
        await w.yes()
        check("it works for the keychain", await until(lambda: w.k.state["one"]["mark"] == "r", 5), w.k.state["one"])
        n = await w.done("Alpha")
        check("the short line comes back", n["text"] == "ok REMEMBER CHERRY" and n["open"], n)
        await asyncio.sleep(0.4)
        check("... on its own page it is not marked as new", not w.k.state["one"]["fresh"] and not w.helper.fresh, w.k.state["one"])
        check("... the page shows it", w.k.state["answer"] == "ok REMEMBER CHERRY" and await until(lambda: w.k.state["one"]["mark"] == "-", 5), w.k.state)
        await until(lambda: w.phone.web.get("answers") and w.phone.web["answers"][0]["said"] == "REMEMBER CHERRY", 3)
        check("... the phone has the full one and what was asked", w.phone.web["answers"][0]["answer"].startswith("ok: REMEMBER CHERRY"), w.phone.web)
        await w.command("Alpha", "WHICH WORDS")
        n = await w.done("Alpha")
        check("the conversation goes on with everything before", n["text"] == "words: ANT, CHERRY", n)
        check("it is still one conversation in one file", len(glob.glob(w.config + "/projects/*/*.jsonl")) == 2 and [s.id for s in h.saved_sessions(w.config)][0] == a)

        await w.command("Alpha", "RUN touch new.txt")
        n = await w.done("Alpha")
        check("what needs a permission is declined and named", "Declined: $ touch new.txt" in n["text"] and not os.path.exists(w.work + "/new.txt"), n)
        await w.command("Alpha", "RUN ls")
        n = await w.done("Alpha")
        check("reading is allowed", n["text"] == "tool done", n)
        await w.command("Alpha", "--help")
        check("words that look like an option are only words", (await w.done("Alpha"))["text"] == "ok --help")
        await w.command("Alpha", "/compact")
        check("... and so are words that look like an order", (await w.done("Alpha"))["text"] == "ok /compact")
        await w.command("Alpha", "LONG NOLINE")
        n = await w.done("Alpha")
        running, calls = w.claude.running, []

        async def fails(ours):                                               # the second time, when the answer is there
            calls.append(1)
            if len(calls) > 1:
                raise OSError
            return await running(ours)
        await w.choose("Alpha")
        await w.speak("REMEMBER DATE")
        w.claude.running = fails
        await w.yes()
        check("an answer is not lost when the list of sessions fails afterwards", (await w.done("Alpha"))["text"] == "ok REMEMBER DATE" and len(calls) > 1, w.k.news)
        w.claude.running = running
        check("without the short line: the beginning, without Markdown", n["text"].startswith("Done\nItem 0: changed file_0.py and checked it\nItem 1") and len(n["text"]) <= 300, n)


async def refused():
    """What must not go to Claude, and what goes wrong there."""
    async with World() as w:
        await asyncio.gather(w.session("Alpha"), w.session("Lost", folder=w.dir + "/gone"))
        shutil.rmtree(w.dir + "/gone")
        await w.ready()
        await w.choose("Alpha")
        for text, why in (("یہ ٹھیک کرو 5", "Can't show these letters"), ("ગુજરાતી", "Can't show these letters"), ("", "Didn't catch that"), (" \u202e ", "Didn't catch that"),
                          ("word " * 230, "Too long. Say it in parts"), ("ok \U0001f600", "Can't show these letters")):
            seen = await w.speak(text)
            check(f"not sent: {why}", seen == ("Failed", why), seen)
        long = ("longerwords " * 92)[:1100].strip()
        check("the longest command is on the card as a whole", await w.speak(long) == ("Ask", long), w.k.state["words"])
        await w.k.do("no")
        await w.speak("मीटिंग ठीक करो\U000e0041")
        check("Hindi is shown in Latin letters", w.k.state["words"] == "meeting theek karo", w.k.state["words"])
        await w.yes()
        await w.done("Alpha")
        check("... and sent as it was said, without hidden characters", w.told()[-1].startswith("मीटिंग ठीक करो\n\n[Spoken"), w.told()[-1])
        for hidden in ("\ufe01\ufe0f\U000e0131", "\u20dd\u0301\u0336", "\u200d\u200c", "\u093f\u093c\u094d"):
            await w.speak("REMEMBER THIS" + hidden * 40)
            await w.yes()
            await w.done("Alpha")
            check(f"marks that no display shows are not sent ({hidden[0]!a})", w.told()[-1].startswith("REMEMBER THIS\n\n[Spoken"), w.told()[-1][:200])
        for text in ("if a \u226e b", "a \u2208 b", "\u221a2 volts", "\u00a5500"):
            check(f"a sign that would be missing, or look like its opposite, is refused ({text!a})", await w.speak(text) == ("Failed", "Can't show these letters"), w.k.news[-1])
        check("... in an answer it leaves a mark", h.plain("\u221a2 \u2248 1.41, right?", 40) == "?2 ~ 1.41, right?" and not h.hidden_from("right?"), h.plain("\u221a2 \u2248 1.41, right?", 40))
        for text, shown in (("a \u2260 b", "a != b"), ("5 \u2265 3 \u2212 1", "5 >= 3 - 1"), ("3\u00bd km\u00b2 at 10\u207b\u00b3 \u00b0C", "3 1/2 km^2 at 10^-3 deg C"), ("\u20ac5", "EUR 5"),
                            ("क़लम और फ़ाइल", "kalam aur faail"), ("दुसऱ्या", "dusaryaa"), ("हाँ हिंदी दुःख", "haan hindee duhkh")):
            check(f"on the display: {shown}", h.plain(h.spoken(text), 99) == shown and not h.hidden_from(text) and h.spoken(text) == text, h.plain(h.spoken(text), 99))

        await w.speak("REMEMBER LATE")
        ticket = w.k.state["ticket"]
        w.helper.asked[ticket].until = 0
        await w.yes()
        check("a card from long ago is not sent", await until(lambda: w.k.last("Failed")["text"] == "Too late - not sent", 3), w.k.news)
        check("... and its page doesn't wait for an answer", await until(lambda: w.k.state["one"]["mark"] == "-", 3), w.k.state["one"])
        await w.speak("REMEMBER FIRST")
        old = w.k.state["ticket"]
        await w.speak("REMEMBER OTHER")
        check("only the newest card counts", old not in w.helper.asked and len(w.helper.asked) == 1)
        w.k.news.clear()
        w.phone.send(f"SAID\t{w.conn}\t1\nREMEMBER FORGED")                  # words that belong to no recording of now
        w.phone.send("SAID\t99\t1\nREMEMBER FORGED")
        await asyncio.sleep(0.5)
        check("words nobody asked for are thrown away", not w.k.news and len(w.helper.asked) == 1, w.k.news)
        await w.k.do("no")

        await w.command("Alpha", "FAIL 400")
        n = await w.done("Alpha")
        check("an error of the servers is told", "400" in n["text"], n)
        await w.command("Lost", "hello")
        n = await w.done("Lost")
        check("its folder is gone", n["text"].startswith("Its folder is gone"), n)
        check("nothing of all that was asked", not any(x in t for t in w.told() for x in ("LATE", "FIRST", "OTHER", "FORGED", "longer")))


async def signed_out():
    """The sign-in of the command line has expired."""
    async with World(key=False) as w:
        w.written("Alpha", said_by("user", "hello", uuid="11111111-1111-4111-8111-111111111111", sessionId="22222222-2222-4222-8222-222222222222", parentUuid=None,
                                   timestamp="2026-12-27T10:00:00.000Z", version="2.1.318", userType="external", isSidechain=False),
                  name="22222222-2222-4222-8222-222222222222", at=5, project=h.re.sub(r"[^A-Za-z0-9]", "-", w.work))
        await w.ready()
        check("the helper notices it when it starts", not await w.claude.signed_in())
        await w.command("Alpha", "hello")
        n = await w.done("Alpha")
        check("without a sign-in the keychain says what to do", "sign in again on the laptop" in n["text"], n)

    def handed_on(**more):
        own = dict(os.environ)
        os.environ.clear()
        os.environ.update(PATH=own["PATH"], CLAUDE_CODE_OAUTH_TOKEN="a", CLAUDE_CONFIG_DIR="b", **more)
        try:
            return set(h.Claude("claude").env)
        finally:
            os.environ.clear()
            os.environ.update(own)
    check("a token of claude setup-token is used", handed_on() == {"PATH", "CLAUDE_CODE_OAUTH_TOKEN", "CLAUDE_CONFIG_DIR"}, handed_on())
    check("... but not the one of a session it was started from", handed_on(CLAUDECODE="1") == {"PATH", "CLAUDE_CONFIG_DIR"}, handed_on(CLAUDECODE="1"))


async def several():
    """Two sessions at the same time, a queue, and stopping."""
    async with World() as w:
        await asyncio.gather(w.session("Alpha", "REMEMBER ANT"), w.session("Beta", "REMEMBER BEE"))
        await w.ready()
        t = time.monotonic()
        await w.command("Alpha", "SLOW 6")
        await w.command("Beta", "SLOW 5")
        h.POPUP_S = 0.3
        await w.k.do("list")
        check("both work at the same time", await until(lambda: w.k.row("Alpha").get("mark") == w.k.row("Beta").get("mark") == "r", 5), w.k.state["list"])
        await w.command("Alpha", "REMEMBER SECOND")
        await w.command("Alpha", "WHICH WORDS")
        await w.command("Alpha", "REMEMBER FOURTH")
        await w.choose("Alpha")
        check("a fifth command for one session is too many", await w.speak("REMEMBER FIFTH") == ("Failed", "Too many are waiting"), w.k.news)
        await w.k.do("list")
        await w.k.do("leave")
        b, a = await w.done("Beta"), await w.done("Alpha")
        check("both answers come", a["text"] == "waited 6 s" and b["text"] == "waited 5 s" and time.monotonic() - t < 16, (a, b, time.monotonic() - t))
        h.POPUP_S = 4
        check("the waiting ones follow in their order", [(await w.done("Alpha"))["text"] for _ in range(3)] == ["ok REMEMBER SECOND", "words: ANT, SECOND", "ok REMEMBER FOURTH"], w.k.news)

        await w.command("Alpha", "REMEMBER FIFTH")
        await w.command("Beta", "REMEMBER SIXTH")
        await w.k.do("leave")
        a, t = await w.done("Alpha"), time.monotonic()
        b = await w.done("Beta")
        check("done at nearly the same time: one pop-up after the other", a["text"] == "ok REMEMBER FIFTH" and b["text"] == "ok REMEMBER SIXTH" and 3 < time.monotonic() - t < 6,
              (a, b, time.monotonic() - t))
        await w.command("Alpha", "REMEMBER SEVENTH")
        await w.k.do("leave")
        await until(lambda: not w.helper.work, 5)                            # its pop-up still has to wait
        await w.choose("Alpha")
        check("read before its pop-up came", w.k.state["answer"] == "ok REMEMBER SEVENTH" and w.k.state["page"] == 1, w.k.state)
        w.k.news.clear()
        check("... then there is none", not await until(lambda: w.k.last("Done"), 5), w.k.news)
        await w.k.do("list")
        check("... and it is not marked as new", not w.k.row("Alpha").get("fresh"), w.k.state["list"])

        await w.command("Alpha", "SLOW 30")
        await w.speak("REMEMBER NEVER")
        await w.yes()
        await until(lambda: w.helper.work and any("SLOW 30" in t for t in w.told()), 8)
        p = next(iter(w.helper.work.values())).process
        await w.k.do("stop")
        n = await w.done("Alpha", 8)
        check("stop: the program ends", n["text"] == "Stopped." and p.returncode is not None, (n, p.returncode))
        await asyncio.sleep(1)
        check("... and what was waiting is dropped", not w.helper.work and not any("NEVER" in t for t in w.told()))
        await w.command("Alpha", "WHICH WORDS")
        check("... the conversation still works", (await w.done("Alpha"))["text"] == "words: ANT, SECOND, FOURTH, FIFTH, SEVENTH")

        await w.command("Beta", "SLOW 30")
        await until(lambda: any(x.process for x in w.helper.work.values()), 5)
        p = next(iter(w.helper.work.values())).process
        w.k.news.clear()
        await w.stop_helper()
        check("nothing goes on unseen when the helper ends", p.returncode is not None)
        check("... and the keychain knows it", await until(lambda: w.k.last("Done"), 3) and w.k.last("Done")["text"] == "Stopped.", w.k.news)


async def away():
    """Answers that come while the keychain or the phone is away."""
    async with World() as w:
        await asyncio.gather(w.session("Alpha", "REMEMBER ANT"), w.session("Beta", "REMEMBER BEE"))
        await w.ready()
        await w.command("Alpha", "SLOW 2")
        await until(lambda: any(x.process for x in w.helper.work.values()), 5)
        await w.k.do("leave")
        w.phone.gone(w.k)
        await w.k.do("linkdown")
        await until(lambda: not w.helper.work, 10)
        w.k.news.clear()
        w.conn = await w.phone.connect(w.k)
        n = await w.done("Alpha", 5)
        check("the keychain is told when it is back", n["text"] == "waited 2 s", n)
        await w.k.do("list")
        check("the list marks it as new", await until(lambda: w.k.row("Alpha").get("fresh"), 3), w.k.state["list"])
        path = next(p for p in glob.glob(w.config + "/projects/*/*.jsonl") if "REMEMBER ANT" in open(p).read())
        with open(path, "a") as f:                                           # meanwhile somebody went on on the laptop
            f.write(json.dumps(said_by("assistant", "ok REMEMBER ANT"), separators=(",", ":")) + "\n")
        await w.choose("Alpha")
        check("opening it shows the answer at once, not a later one", w.k.state["page"] == 1 and w.k.state["answer"] == "waited 2 s", w.k.state)
        await w.k.do("list")
        check("... and then it is not new any more", await until(lambda: w.k.row("Alpha") and not w.k.row("Alpha")["fresh"], 3), w.k.state["list"])
        await w.choose("Alpha")
        check("... next time it is the later one, on the phone, too", w.k.state["answer"] == "ok REMEMBER ANT" and
              await until(lambda: w.phone.web["answers"][0]["answer"] == "ok REMEMBER ANT", 2), (w.k.state["answer"], w.phone.web["answers"][:2]))

        await w.command("Alpha", "SLOW 2")
        await w.command("Beta", "SLOW 2")
        await until(lambda: len([x for x in w.helper.work.values() if x.process]) == 2, 5)
        w.phone.key = bytes(32)                                              # the phone is away for a moment
        await until(lambda: not w.k.state["on"], 5)
        await until(lambda: not w.helper.work, 10)
        w.k.news.clear()
        w.phone.key = w.settings.key("phone")
        check("several answers: one message", await until(lambda: w.k.last("Popup"), 10) and w.k.last("Popup")["title"] == "2 new answers", w.k.news)

        await w.choose("Beta")
        await w.speak("REMEMBER CARD")
        w.phone.drop()
        await until(lambda: not w.k.state["on"], 5)
        await until(lambda: w.k.state["on"], 8)
        w.k.news.clear()
        await w.yes()
        await until(lambda: w.k.last("Failed"), 3)
        check("a card does not outlive the connection", w.k.last("Failed") and w.k.last("Failed")["text"] == "Too late - not sent" and not any("CARD" in t for t in w.told()), w.k.news)


async def app():
    """A session that is open in the desktop app: the command goes into the same conversation there."""
    async with World() as w:
        sid = await w.session("Alpha", "REMEMBER ANT")
        a = await w.app(sid)
        await w.ready()
        check("it is marked as open", w.k.row("Alpha")["mark"] == "o" and w.k.row("Alpha")["info"].startswith("open work"), w.k.row("Alpha"))
        await w.command("Alpha", "REMEMBER CHERRY")
        n = await w.done("Alpha")
        check("the answer comes back", n["text"] == "ok REMEMBER CHERRY", n)
        said = next(t for t in w.told() if "CHERRY" in t)
        check("Claude is told where it comes from", said.startswith("Another Claude session sent a message:\nREMEMBER CHERRY\n\n[From the user's keychain, ") and "spoke this" in said, said)
        await a.say("WHICH WORDS")
        await until(lambda: any(r.get("result") == "words: ANT, OPENED, CHERRY" for r in a.results), 10)
        check("the app's own next message knows it: one conversation", a.results[-1].get("result") == "words: ANT, OPENED, CHERRY", a.results[-1].get("result"))
        check("... in one file", len(glob.glob(w.config + "/projects/*/*.jsonl")) == 1)
        await w.choose("Alpha")
        check("... and its page shows that newest answer, not the one to the keychain", w.k.state["answer"] == "words: ANT, OPENED, CHERRY", w.k.state["answer"])
        await w.speak("REMEMBER REGRET")
        await w.yes()
        await w.k.do("stop")
        n = await w.done("Alpha")
        check("stopped at once: it never gets there", n["text"] == "Stopped." and not any("REGRET" in t for t in w.told()), n)

        await a.say("SLOW 4")
        await until(lambda: any("SLOW 4" in t for t in w.told()), 5)
        await w.command("Alpha", "REMEMBER DATE")
        check("busy there: it waits", await until(lambda: w.k.state["activity"] == "Waits: busy there", 4) and w.k.state["one"]["mark"] == "a", w.k.state)
        n = await w.done("Alpha")
        check("... and is answered afterwards", n["text"] == "ok REMEMBER DATE", n)

        await w.command("Alpha", "SLOW 2")
        await until(lambda: any("SLOW 2" in t for t in w.told()), 5)
        await a.say("REMEMBER TYPED")
        n = await w.done("Alpha")
        check("the answer is not mixed up with one to words typed there", n["text"] == "waited 2 s", n)
        await until(lambda: any("TYPED" in str(r.get("result")) for r in a.results), 5)

        await w.command("Alpha", "SLOW 30")
        await until(lambda: any("SLOW 30" in t for t in w.told()), 5)
        await w.k.do("stop")
        await until(lambda: w.k.last("Failed"), 3)
        check("it cannot be stopped from the keychain", w.k.last("Failed")["text"] == "Stop it on the laptop" and a.p.returncode is None, w.k.news)
        await a.interrupt()
        n = await w.done("Alpha", 8)
        check("stopped there: the keychain is told", n["text"] == "Stopped on the laptop.", n)
        await w.command("Alpha", "SLOW 20")
        await until(lambda: any("SLOW 20" in t for t in w.told()), 5)
        await a.interrupt()
        await a.say("REMEMBER QUICK")
        n = await w.done("Alpha", 8)
        check("... also when something else was typed there at once", n["text"] == "Stopped on the laptop.", n)
        await until(lambda: any("QUICK" in str(r.get("result")) for r in a.results), 5)
        await w.command("Alpha", "FAIL 400")
        n = await w.done("Alpha")
        check("an error of the servers is told", "400" in n["text"], n)

        await w.command("Alpha", "SLOW 30")
        await until(lambda: sum("SLOW 30" in t for t in w.told()) == 2, 5)
        await a.close()
        n = await w.done("Alpha", 10)
        check("closed there in the middle: the keychain is told", n["text"] == "It ended on the laptop without an answer.", n)
        await w.command("Alpha", "WHICH WORDS")
        n = await w.done("Alpha")
        check("afterwards it goes on here, with everything from there", n["text"] == "words: ANT, OPENED, CHERRY, DATE, TYPED, QUICK", n)


async def app_tools():
    """Permissions of a session that is open in the app stay with the app."""
    async with World() as w:
        sid = await w.session("Alpha", "REMEMBER ANT")
        a = await w.app(sid)
        await w.ready()
        w.written("Beta", said_by("user", "hello"), at=5)
        await w.command("Alpha", "RUN touch yes.txt")
        check("the keychain says that somebody is needed there", await until(lambda: w.k.state["activity"] == "Needs you on laptop", 8), w.k.state)
        check("... once", sum(n["what"] == "Popup" for n in w.k.news) == 1 and w.k.last("Popup")["open"], w.k.news)
        await asyncio.sleep(1)
        check("... nothing happens before", not os.path.exists(w.work + "/yes.txt") and len(a.asked) == 1)
        await w.k.do("list")
        check("... the list shows it, too", await until(lambda: w.k.row("Alpha")["info"].startswith("asks work"), 3), w.k.row("Alpha"))
        await a.answer(True)
        n = await w.done("Alpha")
        check("allowed there: done", n["text"] == "tool done" and os.path.exists(w.work + "/yes.txt"), n)
        await w.command("Alpha", "RUN touch no.txt")
        w.k.news.clear()
        await w.choose("Beta")
        await until(lambda: a.asked, 8)
        check("on another page: a pop-up says that it asks", await until(lambda: w.k.last("Popup"), 5) and
              w.k.last("Popup") == {"what": "Popup", "open": False, "key": h.key_of(sid), "title": "Alpha", "text": "Needs you on laptop"}, w.k.news)
        await a.answer(False)
        n = await w.done("Alpha")
        check("declined there: told", n["text"] == "tool refused" and not os.path.exists(w.work + "/no.txt"), n)

        await a.say("RUN touch before.txt")                                  # it asks already when the command comes
        await until(lambda: a.asked, 8)
        w.k.news.clear()
        await w.command("Alpha", "REMEMBER GRAPE")
        check("it asks something else there: the keychain says that", await until(lambda: w.k.state["activity"] == "Needs you on laptop", 5) and not w.k.last("Popup"), w.k.state)
        await a.answer(True)
        n = await w.done("Alpha")
        check("... and the command is answered afterwards", "GRAPE" in n["text"] or "RESULT" in n["text"], n)

        await a.say("RUN touch wait.txt; sleep 3")                                           # works with a tool when the command comes
        await until(lambda: a.asked, 8)
        await a.answer(True)
        await asyncio.sleep(0.5)
        await w.command("Alpha", "REMEMBER PEAR")
        n = await w.done("Alpha", 15)
        check("read in the middle of other work: answered", "PEAR" in n["text"] or "RESULT" in n["text"], n)
        words = [t for t in w.told() if "PEAR" in t]
        check("... it got there once", len(words) == 1, words)

        b = await w.app(sid)                                                 # the same session open twice
        w.k.news.clear()
        await w.command("Alpha", "REMEMBER TWICE")
        n = await w.done("Alpha", 8)
        check("open twice: not sent", "takes no messages" in n["text"] and not any("TWICE" in t for t in w.told()), n)
        await b.close()


async def rough():
    """What can go wrong around it."""
    async with World() as w:
        sid, _ = await asyncio.gather(w.session("Alpha", "REMEMBER ANT"), w.session("Beta", "REMEMBER BEE"))
        await w.ready()

        def agents(what):                                                    # claude agents --json: ...
            with open(w.dir + "/claude", "w") as f:
                f.write(f'#!/bin/bash\nif [ "$1" = agents ]; then {what}; fi\nexec {CLI} "$@"\n')
            os.chmod(w.dir + "/claude", 0o755)
            w.claude.program = w.dir + "/claude" if what else CLI
        await w.choose("Alpha")
        agents("exit 1")                                                     # as with disableAgentView in the settings
        await w.speak("REMEMBER SPLIT")
        await w.yes()
        n = await w.done("Alpha")
        check("nobody can tell whether it is open: nothing is sent", n["text"] == "Claude doesn't answer here" and not any("SPLIT" in t for t in w.told()), n)
        agents("")

        other = w.work + "/vendor"                                           # its shell went into a folder with rules of its own
        os.makedirs(other + "/.claude")
        with open(other + "/.claude/settings.local.json", "w") as f:
            json.dump({"permissions": {"allow": ["Bash(touch *)"]}}, f)
        path = glob.glob(f"{w.config}/projects/*/{sid}.jsonl")[0]
        lines = open(path).read().split("\n")
        last = max(i for i, line in enumerate(lines) if '"cwd":' in line)
        lines[last] = lines[last].replace(f'"cwd":"{w.work}"', f'"cwd":"{other}"')
        with open(path, "w") as f:
            f.write("\n".join(lines))
        await w.command("Alpha", "RUN touch rules.txt")
        n = await w.done("Alpha")
        check("a session goes on in its own project, with the rules there", "Declined: $ touch rules.txt" in n["text"] and
              not glob.glob(w.work + "/**/rules.txt", recursive=True), n)
        w.written("Elsewhere", said_by("user", "hello"))
        await w.command("Elsewhere", "REMEMBER NOWHERE")
        n = await w.done("Elsewhere")
        check("a session whose project is not known is left alone", n["text"].startswith("Its folder isn't known") and not any("NOWHERE" in t for t in w.told()), n)

        agents("sleep 1")                                                    # D7 while the helper looks around after the first one
        await w.command("Alpha", "SLOW 1")
        await until(lambda: any(x.process for x in w.helper.work.values()), 8)
        p = w.helper.work[sid].process
        await w.speak("SLOW 4")
        await p.wait()
        await until(lambda: w.helper.looked == (0.0, {}), 5)
        await w.yes()
        seen = [(await w.done("Alpha"))["text"]]
        await w.speak("REMEMBER THIRD")                                      # must wait for the second one
        await w.yes()
        seen += [(await w.done("Alpha"))["text"] for _ in range(2)]
        check("one command after the other, none is lost", seen == ["waited 1 s", "waited 4 s", "ok REMEMBER THIRD"] and await until(lambda: not w.helper.work, 5), (seen, w.helper.work))
        agents("")

        with open(w.work + "/server.log", "w") as f:
            f.write("line 1\n")
        h.AFTER_ANSWER_S = 2
        await w.command("Alpha", "BACKGROUND tail -f server.log")
        await until(lambda: any(x.process for x in w.helper.work.values()), 8)
        p, t = w.helper.work[sid].process, time.monotonic()
        n = await w.done("Alpha", 40)
        check("something runs in the background: the answer comes all the same", n["text"] == "tool done" and p.returncode is not None and time.monotonic() - t < 15, (n, time.monotonic() - t))

        w.written("Half \ud83d", said_by("user", "hello"))
        w.phone.look()
        check("half an emoji in a title", await until(lambda: any(s["title"] == "Half ?" for s in w.phone.web.get("sessions", ())), 4), w.phone.web.get("sessions"))
        find, w.helper.find = w.helper.find, lambda key: 1 // 0
        w.k.news.clear()
        await w.k.do("open")
        check("a mistake in the helper is told", await until(lambda: w.k.last("Failed"), 3) and w.k.last("Failed")["text"] == "The helper had a problem", w.k.news)
        w.helper.find = find
        check("... and it goes on", await w.choose("Alpha") and w.k.state["answer"] == "tool done" and not w.serving.done(), w.k.state)


async def ends():
    """The helper as a program of its own: Ctrl+C, systemd's stop, and a closed terminal."""
    for number, how in enumerate(("SIGINT", "SIGTERM", "SIGHUP")):
        async with World() as w:
            await w.stop_helper()                                            # the one in this program
            await w.session("Alpha", "REMEMBER ANT")
            order = (f"import sys; sys.path.insert(0, {os.path.dirname(here)!r}); import claude_helper as h; Claude = h.Claude; "
                     f"h.Claude = lambda: Claude({CLI!r}, {w.claude.env!r})\n"
                     f"async def phones(self): return [('127.0.0.1', {w.phone.port})]\n"
                     "h.Helper.find_phones = phones; sys.exit(h.main())")
            w.k.news.clear()
            p = await asyncio.create_subprocess_exec(sys.executable, "-B", "-c", order, "run", stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.STDOUT)
            good = await until(lambda: w.k.state.get("on"), 15) and await w.ready() and await w.choose("Alpha")
            await w.speak(f"SLOW 3{number}")
            await w.k.do("yes")
            await until(lambda: any(f"SLOW 3{number}" in t for t in w.told()), 10)
            p.send_signal(getattr(h.signal, how))
            said = (await p.communicate())[0].decode()
            n = await w.done("Alpha", 5)
            check(f"{how}: it ends in order, and the keychain is told", good and p.returncode == 0 and n["text"] == "Stopped.", (good, p.returncode, n, said))
            left = [d for d in glob.glob("/proc/[0-9]*/environ") if own(d, w.dir)]
            check("... and nothing goes on", not left, left)
            if how == "SIGHUP":
                p = await asyncio.create_subprocess_exec("nohup", sys.executable, "-B", "-c", order, "run", stdout=asyncio.subprocess.PIPE,
                                                         stderr=asyncio.subprocess.STDOUT)
                good = await until(lambda: w.k.state.get("on"), 15)
                p.stdout._transport.close()                                  # and nobody reads its log any more
                p.send_signal(h.signal.SIGHUP)
                await asyncio.sleep(1)
                check("started with nohup it goes on without the terminal", good and p.returncode is None and await w.ready() and await w.choose("Alpha"), p.returncode)
                p.send_signal(h.signal.SIGTERM)
                check("... until it is stopped", await asyncio.wait_for(p.wait(), 10) == 0, p.returncode)


def own(environ, folder):
    try:
        with open(environ, "rb") as f:
            return folder.encode() in f.read() and "--resume" in open(os.path.dirname(environ) + "/cmdline").read()
    except OSError:
        return False


async def keys():
    """The keys are not changed behind the back of a running helper. (No device is touched: neither would be found.)"""
    async with World() as w:
        order = (f"import sys; sys.path.insert(0, {os.path.dirname(here)!r}); import claude_helper as h; h.KEYCHAIN_PORTS = '/nowhere/*'; "
                 "claude = sys.argv.pop(); h.shutil.which = lambda name: None if name == 'adb' else claude; sys.exit(h.main())")

        async def program(what):
            p = await asyncio.create_subprocess_exec(sys.executable, "-B", "-c", order, what, CLI, stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.STDOUT)
            return (await p.communicate())[0].decode(), p.returncode
        before = open(w.settings.path).read()
        with open(os.path.join(w.settings.folder, "claude.lock"), "w") as lock:
            h.fcntl.flock(lock, h.fcntl.LOCK_EX)
            for what in ("unpair", "pair"):
                said, code = await program(what)
                check(f"{what} while the helper runs: refused, with the reason", code and "Stop it first" in said and open(w.settings.path).read() == before, (said, code))
        said, code = await program("unpair")
        check("unpair when it doesn't run: another key", "worthless now" in said and open(w.settings.path).read() != before, (said, code))
        check("the keys are readable for this user only", os.stat(w.settings.path).st_mode & 0o777 == 0o600 and os.stat(w.settings.folder).st_mode & 0o777 == 0o700)


PARTS = {f.__name__: f for f in (link, phones, lists, free, refused, signed_out, several, away, app, app_tools, rough, ends, keys)}
if __name__ == "__main__":
    for name in sys.argv[2:] or PARTS:
        print(f"{name}: {(PARTS[name].__doc__ or '').strip()}", flush=True)
        t = time.monotonic()
        try:
            asyncio.run(asyncio.wait_for(PARTS[name](), 150))
        except asyncio.TimeoutError:
            check("in time", False)
        print(f"        ({time.monotonic() - t:.0f} s)")
    sys.exit(1 if failed else 0)
