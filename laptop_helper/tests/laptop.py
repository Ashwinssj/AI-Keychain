"""A laptop and a phone for tests: claude itself, but with settings and sessions of its own in a temporary folder and with a
stand-in for Claude's servers; the helper; and what the phone app does between it and a keychain."""
import asyncio
import atexit
import io
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile

here = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [here, os.path.dirname(here)]
sys.dont_write_bytecode = True
import claude_helper as h                                                    # noqa: E402
import fake_api                                                              # noqa: E402

CLI = shutil.which("claude") or os.path.expanduser("~/.local/bin/claude")


class Phone:
    """The app's ClaudeLink.java, in a program of its own (PhoneProgram.java). `words` is what the phone understands in the next recording."""

    def __init__(self, key):
        self.mine, self.conns, self.trusted, self.web, self.words = key, {}, set(), {}, None
        self.next, self.spoil, self.log = 1, None, []
        self.held = None                                                     # a list: the Wi-Fi stands still, this is under way to the keychains

    async def start(self):
        with socket.socket() as s:                                           # a port that is free
            s.bind(("127.0.0.1", 0))
            self.port = s.getsockname()[1]
        self.p = await asyncio.create_subprocess_exec(java(), "-XX:TieredStopAtLevel=1", "-cp", phone_program(), "com.aikeychain.app.PhoneProgram",
                                                      str(self.port), stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE, limit=1 << 24)
        self.opened = asyncio.Event()
        self.reading = asyncio.ensure_future(self.read())
        self.key = self.mine
        await self.opened.wait()
        return self

    def order(self, *words):
        self.p.stdin.write(" ".join(words).encode() + b"\n")

    @property
    def key(self):
        return self.mine

    @key.setter
    def key(self, key):                                                      # a new one closes the laptop's connection, too
        self.mine = key
        self.order("key", key.hex())

    async def read(self):
        while line := (await self.p.stdout.readline()).decode().rstrip("\n"):
            what, _, rest = line.partition(" ")
            if what == "to":
                conn, _, m = rest.partition(" ")
                if self.held is not None:
                    self.held.append(m)
                elif k := self.conns.get(conn):
                    if self.spoil and m not in ("CC:ON", "CC:OFF"):
                        m = "CC:" + self.spoil(m[3:])
                    await k.do("phone " + m)
            elif what == "page":
                page, _, ready = rest.partition(" ")
                self.page, self.trusted = json.loads(bytes.fromhex(page)), set(ready.split(",")) - {""}
                self.web.update({name: self.page[name] for name in ("sessions", "answers") if self.page[name]})
            elif what == "port":
                self.opened.set()
            else:
                self.log.append(line)

    def send(self, text):                                                    # to the laptop, whatever it is
        self.order("raw", text.encode().hex())

    async def from_keychain(self, k, m):
        conn = next(c for c, other in self.conns.items() if other is k)
        if m.startswith("CC:"):
            self.order("text", conn, m)
        elif m.startswith("REC:START:CLAUDE:") and self.words is not None:
            self.order("said", conn, m[17:], self.words.encode().hex())

    def look(self):
        """Its page is opened."""
        self.order("look")

    def drop(self):
        """The connection to the laptop breaks."""
        self.key = self.mine

    def gone(self, k):
        conn = next(c for c, other in self.conns.items() if other is k)
        del self.conns[conn]
        self.order("closed", conn)

    async def connect(self, k):
        conn, self.next = str(self.next), self.next + 1
        self.conns[conn], k.phone = k, self
        self.order("connected", conn)
        return conn

    async def stop(self):
        if not hasattr(self, "p"):
            return                                                           # it never got that far
        self.p.stdin.close()
        await self.p.wait()
        await self.reading


def java(program="java"):
    return os.path.join(os.environ.get("JDK") or os.path.expanduser("~/.android-build/jdk/bin"), program)


def phone_program():
    """The folder with the compiled classes. PHONE_PROGRAM: it is there already."""
    if out := os.environ.get("PHONE_PROGRAM"):
        return out
    out = os.environ["PHONE_PROGRAM"] = tempfile.mkdtemp(prefix="keychain-phone-")
    atexit.register(shutil.rmtree, out, ignore_errors=True)
    link = os.path.join(here, "../../android_app/src/com/aikeychain/app/ClaudeLink.java")
    subprocess.run([java("javac"), "-Xlint:all", "-Werror", "-encoding", "UTF-8", "-d", out, link, here + "/PhoneProgram.java"], check=True)
    return out


class Laptop:
    def __init__(self, key=True):
        self.dir = tempfile.mkdtemp(prefix="keychain-claude-")
        self.config, self.work = self.dir + "/config", self.dir + "/work"
        for d in (self.config, self.work, self.dir + "/run", self.dir + "/settings"):
            os.mkdir(d, 0o700)
        env = {"CLAUDE_CONFIG_DIR": self.config, "XDG_RUNTIME_DIR": self.dir + "/run", "ANTHROPIC_BASE_URL": fake_api.start(),
               "CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC": "1", **({"ANTHROPIC_API_KEY": "local-test"} if key else {})}
        os.environ["XDG_CONFIG_HOME"] = self.dir + "/settings"               # the helper's settings, the desktop app's list of sessions
        self.claude, self.settings = h.Claude(CLI, env), h.Settings()
        self.settings.new_key()
        self.phone = Phone(self.settings.key("phone"))
        self.log = io.StringIO()
        h.log = lambda *what: print(*what, file=self.log)

    async def start_helper(self):
        self.helper = h.Helper(self.settings, self.claude, ("127.0.0.1", self.phone.port))
        self.serving = asyncio.ensure_future(self.helper.serve())

    async def stop_helper(self):
        await self.helper.close()
        self.serving.cancel()
        await asyncio.gather(self.serving, return_exceptions=True)

    async def remove(self):
        await self.phone.stop()
        shutil.rmtree(self.dir, ignore_errors=True)

    async def session(self, title, text="REMEMBER START", folder=None):
        """A throwaway session, made with claude itself."""
        os.makedirs(folder or self.work, exist_ok=True)
        p = await asyncio.create_subprocess_exec(CLI, "-p", "--output-format", "json", "--name", title, cwd=folder or self.work, env=self.claude.env,
                                                 stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.DEVNULL)
        out, _ = await p.communicate(text.encode())
        return json.loads(out)["session_id"]

    def told(self):
        """What Claude's servers were asked so far."""
        return ["\n".join(words[-1:]) for words in fake_api.LOG]
