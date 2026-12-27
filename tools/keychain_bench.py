#!/usr/bin/env python3
"""
Keychain test bench: a stand-in for the phone that drives the real keychain through every screen and
feature with the same script each time, so two firmware builds can be compared fairly.

    python3 tools/keychain_bench.py run --out DIR [--only boot,chat,...] [--long] [--rounds N]
    python3 tools/keychain_bench.py compare DIR_A DIR_B
    python3 tools/keychain_bench.py guard --out DIR   (ESP-IDF firmware only: off and on again, crashes, weak battery, crawling network)
    python3 tools/keychain_bench.py starts --out DIR [--count N]   (restarts it N times: does every start succeed?)
    python3 tools/keychain_bench.py idle --out DIR    (half an hour untouched: doze, dark screen, switching itself off)
    python3 tools/keychain_bench.py claude --out DIR  (the Claude pages, with laptop_helper/ and Claude Code in throwaway sessions)
    python3 tools/keychain_bench.py phone          (find the phone on the Wi-Fi, point the keychain at it)

It needs the keychain on USB and on the same Wi-Fi as this computer. It acts as the phone's brain
(WebSocket :8765, discovery UDP :8766), points the keychain at itself with the console command
"SERVER <this computer>", and puts the previous server back at the end.

Nothing is dialled, recorded to notes, or played: the brain here only answers with fixed texts. Buttons
are pressed through the console / protocol ("virtual" presses). What it cannot do is press the physical
buttons, speak, or measure battery current.

Each step saves the OLED picture (from the live-mirror protocol), what the keychain sent, and timings.
`compare` lines the two runs up: checks, numbers, and pixel differences in the parts of each screen that
don't move. `--rounds N` repeats everything between start and end N times and looks for lost memory.
"""
from __future__ import annotations

import argparse
import asyncio
import datetime
import glob
import json
import math
import os
import pathlib
import re
import socket
import struct
import sys
import threading
import time

import serial
import websockets

WS_PORT, UDP_PORT = 8765, 8766
REPO = pathlib.Path(__file__).resolve().parent.parent


# ------------------------------------------------------------------------------------------ helpers
def my_ip(towards: str = "192.168.1.1") -> str:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect((towards, 9))
        return s.getsockname()[0]
    finally:
        s.close()


def save_png(buf: bytes, path: pathlib.Path, scale: int = 4) -> None:
    from PIL import Image
    img = Image.new("RGB", (128, 64), (3, 4, 12))
    px = img.load()
    for page in range(8):
        for x in range(128):
            byte = buf[page * 128 + x]
            for bit in range(8):
                if byte >> bit & 1:
                    px[x, page * 8 + bit] = (196, 236, 255)
    img.resize((128 * scale, 64 * scale), Image.NEAREST).save(path)


def pixel(buf: bytes, x: int, y: int) -> int:
    return buf[(y >> 3) * 128 + x] >> (y & 7) & 1


def find_text(buf: bytes, text: str, bright: bool | None = None):
    """Where on the display these letters are: (x, y) or None. bright: only dark on bright (True) or bright on dark (False)."""
    if not hasattr(find_text, "font"):
        source = (REPO / "firmware_idf/components/gfx/glcdfont.c").read_text()
        find_text.font = [int(b, 16) & 0x7F for b in re.findall(r"0x([0-9A-Fa-f]{2})", source[source.index("font[]"):])]
    want = [bytes(find_text.font[5 * ord(ch):5 * ord(ch) + 5]) for ch in text]
    columns = [sum(buf[page * 128 + x] << 8 * page for page in range(8)) for x in range(128)]
    for flip in (0, 0x7F):
        if bright is not None and bool(flip) != bright:
            continue
        for y in range(58):
            row = bytes(c >> y & 0x7F ^ flip for c in columns)
            x = row.find(want[0])
            while x >= 0:
                if all(row[x + 6 * k:x + 6 * k + 5] == w for k, w in enumerate(want)):
                    return x, y
                x = row.find(want[0], x + 1)
    return None


def card_pages(words: str) -> int:
    """How many pages a command takes on the display before it can be sent: 4 lines of 20 letters each."""
    lines, room = 1, 20
    for w in words.split():
        if len(w) > room - (room < 20):
            lines, room = lines + 1, 20
        room -= len(w) + (room < 20)
    return (lines + 3) // 4


def read_clock_page(buf: bytes, h24: bool) -> str:
    """The time on the clock page, read back from the picture segment by segment. "?" = not a digit."""
    digits = {0x3F: "0", 0x06: "1", 0x5B: "2", 0x4F: "3", 0x66: "4", 0x6D: "5", 0x7D: "6", 0x07: "7", 0x7F: "8", 0x6F: "9",
              0x40: "-", 0x00: " "}
    middles = ((10, 2), (18, 10), (18, 25), (10, 32), (2, 25), (2, 10), (10, 17))       # segments A..G
    x0, out = (13 if h24 else 6), ""
    for dx in (0, 25, 56, 81):
        bits = 0
        for i, (x, y) in enumerate(middles):
            around = ((0, -1), (0, 0), (0, 1), (-1, 0), (1, 0))
            bits |= all(pixel(buf, x0 + dx + x + a, 16 + y + b) for a, b in around) << i
        out += digits.get(bits, "?")
    half = "" if h24 else " AM" if any(pixel(buf, x, y) for x in range(112, 128) for y in range(16, 23)) else " PM"
    return (out[:2] + ":" + out[2:] + half).strip()


# ------------------------------------------------------------------------------------------ serial
class Console:
    """The keychain's USB serial console. Opening the port restarts the keychain."""

    def __init__(self, port: str):
        self.port = port
        self.lines: list[tuple[float, str]] = []
        self.raw = b""
        self.opened_at = 0.0
        self.errors = 0

    def open(self) -> None:
        self._stop = False
        self.s = serial.Serial()
        self.s.port, self.s.baudrate, self.s.timeout = self.port, 115200, 0.05
        self.s.dtr = False
        self.s.rts = False
        self.s.open()
        self.opened_at = time.time()
        self._fresh = True
        threading.Thread(target=self._reader, daemon=True).start()

    def _reader(self) -> None:
        part = b""
        while not self._stop:
            try:
                d = self.s.read(4096)
            except Exception:
                self.errors += 1
                time.sleep(0.2)
                continue
            if not d:
                continue
            self.raw += d
            part += d
            while b"\n" in part:
                ln, part = part.split(b"\n", 1)
                self.lines.append((time.time(), ln.decode(errors="replace").rstrip("\r")))

    def send(self, cmd: str) -> None:
        # A port that has just appeared echoes the keychain's first characters back to it: end that line first.
        self.s.write((("\n" if self._fresh else "") + cmd + "\n").encode())
        self._fresh = False

    def close(self) -> None:
        self._stop = True
        time.sleep(0.1)
        try:
            self.s.close()
        except Exception:
            pass

    def find(self, pattern: str, since: float = 0.0):
        rx = re.compile(pattern)
        for t, ln in self.lines:
            if t >= since:
                m = rx.search(ln)
                if m:
                    return t, m
        return None

    async def expect(self, pattern: str, timeout: float, since: float | None = None):
        since = time.time() if since is None else since
        end = time.time() + timeout
        while time.time() < end:
            hit = self.find(pattern, since)
            if hit:
                return hit
            await asyncio.sleep(0.02)
        return None


# ------------------------------------------------------------------------------------------ brain
def usb_port() -> str:
    """The keychain by its name: ttyACM0 becomes ttyACM1 when the cable is pulled while somebody listens."""
    found = glob.glob("/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_*")
    return found[0] if found else "/dev/ttyACM0"


class Brain:
    """What the phone does on the wire: one keychain at a time, text + binary messages, discovery."""

    def __init__(self, throttled: bool = False):
        self.throttled = throttled
        self.rate: int | None = None                   # throttled: bytes/s taken from the keychain (None = all, 0 = none)
        self.ws = None
        self.rx: list[tuple[float, str]] = []          # text messages
        self.audio: list[tuple[float, bytes]] = []     # 0x01 payloads
        self.frames: list[tuple[float, bytes]] = []    # 0x02 payloads
        self.other: list[tuple[float, bytes]] = []
        self.links: list[float] = []                   # connection times
        self.drops: list[tuple[float, str]] = []
        self.handshake: list[str] = []
        self.discoveries: list[tuple[float, str]] = []
        self.answer_discovery = True
        self.on_text = self.on_link = None             # called with every text message, and with True/False
        self._server = None
        self._udp = None

    async def start(self) -> None:
        where = ("127.0.0.1", WS_PORT + 10000) if self.throttled else ("0.0.0.0", WS_PORT)
        self._server = await websockets.serve(self._handler, *where, ping_interval=20, ping_timeout=None,
                                              compression=None, max_size=2_000_000)
        if self.throttled:
            door = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            door.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            door.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 8192)       # small, so that a stall is felt soon
            door.bind(("0.0.0.0", WS_PORT))
            door.listen(4)
            door.setblocking(False)
            self._door = asyncio.ensure_future(self._let_in(door))
        brain = self

        class Disc(asyncio.DatagramProtocol):
            def connection_made(self, tr):
                self.tr = tr

            def datagram_received(self, data, addr):
                txt = data.decode(errors="replace")
                brain.discoveries.append((time.time(), f"{addr[0]} {txt}"))
                if txt.startswith("AIKC?") and brain.answer_discovery:
                    self.tr.sendto(f"AIKC! ws={WS_PORT} http=5000 name=bench".encode(), addr)

        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        s.bind(("0.0.0.0", UDP_PORT))
        self._udp, _ = await asyncio.get_running_loop().create_datagram_endpoint(Disc, sock=s)

    async def _let_in(self, door: socket.socket) -> None:
        while True:
            keychain, _ = await asyncio.get_running_loop().sock_accept(door)
            keychain.setblocking(False)
            asyncio.ensure_future(self._relay(keychain))

    async def _relay(self, keychain: socket.socket) -> None:
        """Between the keychain and the real server, at the speed of self.rate."""
        loop = asyncio.get_running_loop()
        r, w = await asyncio.open_connection("127.0.0.1", WS_PORT + 10000)

        async def up() -> None:
            while True:
                while self.rate == 0:
                    await asyncio.sleep(0.01)
                d = await loop.sock_recv(keychain, 128 if self.rate else 4096)
                if not d:
                    return
                w.write(d)
                if self.rate:
                    await asyncio.sleep(len(d) / self.rate)

        async def down() -> None:
            while d := await r.read(4096):
                await loop.sock_sendall(keychain, d)

        both = [asyncio.ensure_future(up()), asyncio.ensure_future(down())]
        await asyncio.wait(both, return_when=asyncio.FIRST_COMPLETED)
        for f in both:
            f.cancel()
        await asyncio.gather(*both, return_exceptions=True)
        w.close()
        keychain.close()

    async def stop(self) -> None:
        if self.throttled:
            self._door.cancel()
        if self._udp:
            self._udp.close()
        if self._server:
            self._server.close()

    async def _handler(self, ws) -> None:
        old, self.ws = self.ws, ws
        if old is not None:
            asyncio.ensure_future(old.close())
        self.links.append(time.time())
        try:
            self.handshake.append(json.dumps(sorted(k.lower() for k in ws.request.headers.keys())))
        except Exception:
            pass
        if self.on_link:
            await self.on_link(True)
        try:
            async for m in ws:
                t = time.time()
                if isinstance(m, str):
                    self.rx.append((t, m))
                    if self.on_text:
                        await self.on_text(m)
                elif m[:1] == b"\x01":
                    self.audio.append((t, m[1:]))
                elif m[:1] == b"\x02":
                    self.frames.append((t, m[1:]))
                else:
                    self.other.append((t, m))
        except websockets.ConnectionClosed as e:
            self.drops.append((time.time(), str(e)[:80]))
        finally:
            if self.ws is ws:
                self.ws = None
                if self.on_link:
                    await self.on_link(False)

    @property
    def up(self) -> bool:
        return self.ws is not None

    async def send(self, m) -> None:
        if self.ws is None:
            raise RuntimeError("keychain not connected")
        await self.ws.send(m)

    async def expect(self, pattern: str, timeout: float, since: float | None = None):
        rx = re.compile(pattern, re.S)
        since = time.time() if since is None else since
        end = time.time() + timeout
        while time.time() < end:
            for t, m in self.rx:
                if t >= since and rx.search(m):
                    return t, m
            await asyncio.sleep(0.01)
        return None

    async def wait_link(self, timeout: float, since: float = 0.0):
        end = time.time() + timeout
        while time.time() < end:
            new = [t for t in self.links if t >= since]
            if self.up and new:
                return new[-1]
            await asyncio.sleep(0.02)
        return None


# ------------------------------------------------------------------------------------------ run
class Bench:
    def __init__(self, out: pathlib.Path, port: str, long: bool = False, mode: str = "run", rounds: int = 1, keep_audio: bool = False):
        self.out, self.long, self.mode, self.rounds, self.keep_audio = out, long, mode, rounds, keep_audio
        out.mkdir(parents=True, exist_ok=True)
        self.con = Console(port)
        self.brain = Brain(throttled=mode == "guard")
        self.checks: list[dict] = []
        self.numbers: dict[str, float | int | str | None] = {}
        self.shots: dict[str, list[str]] = {}
        self.masks: dict[str, list] = {}
        self.ip = my_ip()
        self.has_clock = False
        self.reopened = 0                                    # times this bench itself restarted the keychain
        self.by_round: list[dict] = []

    # -- results
    def check(self, name: str, ok, detail: str = "") -> bool:
        ok = bool(ok)
        self.checks.append({"name": name, "ok": ok, "detail": str(detail)[:300]})
        print(f"  {'ok  ' if ok else 'FAIL'} {name}" + (f"  ({detail})" if detail and not ok else ""), flush=True)
        return ok

    def num(self, name: str, v) -> None:
        self.numbers[name] = round(v, 2) if isinstance(v, float) else v

    # -- stimuli
    async def btn(self, b: str, act: str, settle: float = 0.35) -> float:
        t = time.time()
        await self.brain.send(f"BTN:{b}:{act}")
        await asyncio.sleep({"tap": 0.12, "long": 1.1, "vlong": 3.3}.get(act, 0) + settle)
        return t

    def since(self, *version: int) -> bool:
        """Is the firmware this version or a later one?"""
        return tuple(int(x) for x in re.findall(r"\d+", self.hello.get("fw", "0"))) >= version

    async def shot(self, name: str, mask: list | None = None, n: int = 3, gap: float = 0.17) -> list[bytes]:
        """n pictures of the OLED from the live mirror. mask = [(x, y, w, h)...] parts that must match."""
        got: list[bytes] = []
        for _ in range(n):
            t = time.time()
            while time.time() - t < 1.2:
                if self.brain.frames and self.brain.frames[-1][0] > t:
                    got.append(self.brain.frames[-1][1])
                    break
                await asyncio.sleep(0.01)
            await asyncio.sleep(gap)
        self.shots[name] = [g.hex() for g in got]
        self.masks[name] = mask or [(0, 0, 128, 64)]
        if got:
            save_png(got[-1], self.out / f"{name}.png")
        self.check(f"picture: {name}", got, "no mirror frames")
        return got

    async def screen(self, want: str, timeout: float = 2.0, since: float | None = None) -> bool:
        """Did the keychain report this screen?"""
        since = time.time() - 1.5 if since is None else since
        hit = await self.brain.expect(rf"^EVT screen {want}$", timeout, since)
        if not hit:                                         # maybe it already was there: ask the heartbeat
            hit = await self.brain.expect(rf'^STAT .*"screen":"{want}"', 2.6)
        return bool(hit)

    async def bring_back(self, timeout: float = 45) -> float | None:
        """Make sure the keychain talks to this bench (the real phone may have answered it first)."""
        if self.brain.up:
            return self.brain.links[-1]
        t = time.time()
        self.con.send(f"SERVER {self.ip}")
        return await self.brain.wait_link(timeout, t)

    async def back_online(self, since: float, timeout: float = 45):
        """(seconds until the keychain had a server again, who: "bench"/"other") after a dropped link."""
        end = time.time() + timeout
        while time.time() < end:
            if self.brain.up and self.brain.links and self.brain.links[-1] > since:
                return self.brain.links[-1] - since, "bench"
            hit = self.con.find(r"\[srv\] @LINK:1", since + 0.02)
            if hit and time.time() - hit[0] > 0.5 and not self.brain.up:
                return hit[0] - since, "other"
            await asyncio.sleep(0.02)
        return None, "nobody"

    async def settled(self, timeout: float = 45) -> bool:
        """Link up and stable: a heartbeat arrived on it more than 2 s after it opened."""
        end = time.time() + timeout
        while time.time() < end:
            if self.brain.up and self.brain.links and time.time() - self.brain.links[-1] > 2.1:
                if await self.brain.expect(r"^STAT ", 2.6):
                    return True
            await asyncio.sleep(0.1)
        return False

    async def home(self) -> None:
        """Back to the eyes, whatever is on screen."""
        for _ in range(4):
            st = await self.brain.expect(r"^STAT ", 2.6)
            cur = json.loads(st[1][5:])["screen"] if st else "?"
            if cur == "HOME":
                return
            if cur in ("CHAT", "REPLY"):
                await self.btn("D10", "long")
            elif cur == "REC":
                await self.btn("D10", "vlong")
            elif cur in ("THINKING", "CHOICE", "INFO", "SLEEP", "CLOCK", "CLAUDE_ASK"):
                await self.btn("D10", "tap")
            elif cur in ("CLAUDE", "CLAUDE_ONE"):
                await self.btn("D10", "long")
            elif cur == "MUSIC":
                await self.brain.send("MODE:ai")
            await asyncio.sleep(0.4)

    # -- steps
    async def step_boot(self) -> None:
        c, b = self.con, self.brain
        t0 = c.opened_at
        hit = await c.expect(r"\[AI Keychain\] firmware (\S+)", 8, 0)
        self.check("console: firmware banner", hit)
        self.num("fw", hit[1].group(1) if hit else None)
        up = await c.expect(r"\[boot\] type HELP", 30, 0)
        self.check("boot finishes", up)
        wifi = c.find(r"\[srv\] @WIFI:1 |\[boot\] wifi up")
        self.num("boot_to_ready_s", (up[0] - hit[0]) if up and hit else None)
        self.num("boot_wifi_line", c.find(r"\[boot\] wifi .*")[1].group(0).split(" ip ")[0] if c.find(r"\[boot\] wifi .*") else None)
        await asyncio.sleep(0.5)
        # the server it had saved (put back at the end)
        was = c.find(r"\[boot\] wifi .* server (\S+) link (\S+)")
        self.previous_server = was[1].group(1) if was else None
        self.num("server_before", self.previous_server)
        self.num("link_at_boot", was[1].group(2) if was else None)
        first = c.find(r"\[srv\] @LINK:1")
        self.num("banner_to_link_s", (first[0] - hit[0]) if first and hit else None)
        link = b.links[-1] if b.up else None
        if not link:
            s = time.time()
            c.send(f"SERVER {self.ip}")
            self.check("console: SERVER accepted", await c.expect(r"\[cmd\] server set to", 3, s))
            link = await b.wait_link(45, s)
            self.num("server_change_to_link_s", (link - s) if link else None)
        self.check("connects to this computer", link)
        if not link:
            raise SystemExit("The keychain didn't connect: is it on the same Wi-Fi as this computer?")
        hello = await b.expect(r"^HELLO \{", 4, link - 0.5)
        self.check("sends HELLO", hello)
        self.hello = json.loads(hello[1][6:]) if hello else {}
        version = tuple(int(x) for x in re.findall(r"\d+", str(self.hello.get("fw", "0")))[:2])
        self.has_clock = version >= (2, 10)
        if hello:
            h = json.loads(hello[1][6:])
            self.num("hello_keys", ",".join(h.keys()))
            self.num("saved_networks", len(h.get("nets", [])))
            self.check("HELLO has the expected fields", all(k in h for k in ("fw", "ip", "mac", "rssi", "host", "ssid", "gateway", "nets")), h.keys())
        stat = await b.expect(r"^STAT \{", 4, link - 0.5)
        self.check("sends STAT", stat)
        if stat:
            self.num("stat_keys", ",".join(json.loads(stat[1][5:]).keys()))
        self.check("sends WIFI:INFO", await b.expect(r'^WIFI:INFO \{"seen":\{.*\},"fail":".*","prefer":".*"\}$', 4, link - 0.5))
        order = [m.split(" ")[0] for t, m in b.rx if t >= link - 0.5][:3]
        self.check("greeting order HELLO, STAT, INFO", order == ["HELLO", "STAT", "WIFI:INFO"], order)
        await b.send("LANG:en")
        await b.send("NAME:Mimo")
        await b.send("MODE:ai")
        await b.send('WELCOME {"server":"bench","time":%d}' % time.time())
        await b.send("MIRROR:1")
        fr = time.time()
        await asyncio.sleep(2.2)
        n = [t for t, _ in b.frames if t > fr]
        self.check("live mirror starts", len(n) >= 5, len(n))
        self.num("mirror_fps", len(n) / 2.2)

    async def step_heartbeat(self) -> None:
        b = self.brain
        s = time.time()
        await asyncio.sleep(6.3)
        ts = [t for t, m in b.rx if t >= s and m.startswith("STAT ")]
        gaps = [y - x for x, y in zip(ts, ts[1:])]
        self.check("STAT every 2 s", len(ts) >= 3 and all(1.7 < g < 2.5 for g in gaps), gaps)
        st = json.loads([m for t, m in b.rx if m.startswith("STAT ")][-1][5:])
        self.num("heap_free", st["heap"])
        self.num("loop_max_ms_home", max(json.loads(m[5:])["lmax"] for t, m in b.rx if t >= s and m.startswith("STAT ")))
        self.num("rssi", st["rssi"])
        fr = [t for t, _ in b.frames if t >= s]
        self.num("mirror_fps_home", len(fr) / 6.3)

    async def step_console(self) -> None:
        c, b = self.con, self.brain
        s = time.time()
        c.send("STATUS")
        await asyncio.sleep(0.6)
        lines = [ln for t, ln in c.lines if t >= s and ln.startswith(("[status]", "[perf]"))]
        self.check("console: STATUS prints 5 status lines", sum(ln.startswith("[status]") for ln in lines) == 5, lines)
        c.send("STATUS")
        await asyncio.sleep(4.0)
        s = time.time()
        c.send("STATUS")
        p = await c.expect(r"\[perf\] .*loop avg ([\d.]+) ms max ([\d.]+) ms \((\d+) loops/s\) \| display ([\d.]+) fps, push avg ([\d.]+) ms max ([\d.]+) ms", 2, s)
        if self.check("console: STATUS prints timings", p):
            for i, k in enumerate(("loop_avg_ms", "loop_max_ms", "loops_per_s", "display_fps", "push_avg_ms", "push_max_ms"), 1):
                self.num(k, float(p[1].group(i)))
        s = time.time()
        c.send("HELP")
        self.check("console: HELP", await c.expect(r"POWEROFF", 2, s))
        s = time.time()
        c.send("WIFI-LIST")
        self.check("console: WIFI-LIST", await c.expect(r"\[cmd\] saved networks: ", 2, s))
        s = time.time()
        c.send("nonsense")
        self.check("console: unknown command", await c.expect(r"\[cmd\] unknown: nonsense", 2, s))
        s = time.time()
        c.send("BTN D10 tap")
        self.check("console: BTN works", await b.expect(r"^EVT btn D10 down$", 2, s))
        await self.screen("INFO")
        # SHOT over serial equals the mirror for a still picture
        s = time.time()
        c.send("SHOT")
        sh = await c.expect(r"SHOT:([0-9a-f]{2048})", 4, s)
        self.check("console: SHOT complete", sh)
        await self.btn("D10", "tap")

    async def step_status_card(self) -> None:
        await self.home()
        t = await self.btn("D10", "tap")
        self.check("D10 tap opens the status card", await self.screen("INFO", since=t))
        # left labels + header + footer; the values (signal, address...) can differ between runs
        await self.shot("status_card", [(0, 0, 60, 11), (0, 54, 128, 10)])
        t = await self.btn("D10", "tap")
        self.check("any button leaves the status card", await self.screen("CLOCK" if self.has_clock else "HOME", since=t))

    async def step_clock(self) -> None:
        if not self.has_clock:
            print("  (this firmware has no clock)")
            return
        b, c = self.brain, self.con
        india = datetime.timezone(datetime.timedelta(minutes=330))
        fixed = int(datetime.datetime(2026, 12, 27, 22, 42, 5, tzinfo=india).timestamp())
        await self.home()
        await b.send(f"TIME:{fixed}|330|12")
        await asyncio.sleep(1.2)
        pics = await self.shot("home_without_time", [(0, 56, 128, 8)])
        self.check("no time or date under the eyes", pics and not any(pixel(pics[-1], x, y) for x in range(128) for y in range(56, 64)))
        await self.btn("D10", "tap")
        t = await self.btn("D10", "tap")
        self.check("status card: D10 opens the clock", await self.screen("CLOCK", since=t))

        async def shows(name: str, want: str, h24: bool = False) -> None:
            await asyncio.sleep(0.3)
            pics = await self.shot(name, [(0, 0, 128, 11), (0, 14, 58, 40), (70, 14, 58, 40)])
            got = read_clock_page(pics[-1], h24) if pics else "nothing"
            self.check(f"clock shows {want}", got == want, got)

        await shows("clock_12h", "10:42 PM")
        await b.send(f"TIME:{fixed}|330|24")
        await shows("clock_24h", "22:42", True)
        await b.send(f"TIME:{fixed}|-300|12")                               # New York: another day part, another hour
        await shows("clock_new_york", "12:12 PM")
        await b.send(f"TIME:{fixed + 11 * 3600}|330|12")
        await shows("clock_morning", "9:42 AM")
        for bad in ("TIME:", "TIME:abc|330|12", "TIME:5|330|12", f"TIME:{fixed}|9999|12"):
            await b.send(bad)
        await asyncio.sleep(0.4)
        pics = await self.shot("clock_after_nonsense", n=1)
        self.check("nonsense doesn't upset the clock", read_clock_page(pics[-1], False) in ("9:42 AM", "10:42 PM"), read_clock_page(pics[-1], False))
        await b.send(f"TIME:{int(time.time())}|330|12")
        await asyncio.sleep(0.6)
        t = time.time()
        c.send("CLOCK")
        line = await c.expect(r"\[clock\] (\d{4}-\d\d-\d\d \d\d:\d\d:\d\d) UTC\+5:30 12-hour, set by: (.*)", 3, t)
        if self.check("console: CLOCK", line):
            said = datetime.datetime.strptime(line[1].group(1), "%Y-%m-%d %H:%M:%S").replace(tzinfo=india)
            self.num("clock_off_by_s", abs(said.timestamp() - line[0]))
            self.check("the clock is right (within 3 s)", abs(said.timestamp() - line[0]) <= 3, line[1].group(0))
        t = await self.btn("D6", "tap")
        self.check("any button leaves the clock", await self.screen("HOME", since=t))
        self.check("... and does nothing else", not [m for x, m in b.rx if x > t and m.startswith("REC:")])

    async def step_moods(self) -> None:
        b = self.brain
        await self.home()
        await b.send("MOOD:0")
        await asyncio.sleep(0.3)
        t = await self.btn("D10", "long", 0.6)
        hit = await b.expect(r"^EVT mood (\w+)$", 2, t)
        self.check("holding D10 changes the mood", hit and hit[1] == "EVT mood Happy", hit and hit[1])
        for i, name in enumerate(("Neutral", "Happy", "Curious", "Annoyed", "Sad", "Sleepy")):
            await b.send(f"MOOD:{i}")
            await asyncio.sleep(0.25)
        st = await b.expect(r'^STAT .*"mood":5', 3)
        self.check("moods set from the app", st)
        await b.send("MOOD:0")
        s = time.time()
        await asyncio.sleep(1.5)
        fr = [f for t, f in b.frames if t >= s]
        lit = [sum(bin(x).count("1") for x in f[: 7 * 128]) for f in fr]
        self.check("eyes are drawn", lit and max(lit) > 800, lit[:6])
        await self.shot("eyes", [(0, 0, 0, 0)])

    async def step_chat(self) -> None:
        b = self.brain
        await self.home()
        t = await self.btn("D7", "tap")
        self.check("D7 opens the chat", await self.screen("CHAT", since=t))
        await asyncio.sleep(1.6)
        await self.shot("chat_idle", [(0, 0, 128, 10), (0, 53, 128, 11)])
        # talk: hold D7
        t = time.time()
        await b.send("BTN:D7:down")
        st = await b.expect(r"^REC:START:CHAT$", 2, t)
        self.check("holding D7 starts recording", st)
        self.num("press_to_record_ms", (st[0] - t) * 1000 if st else None)
        await asyncio.sleep(1.0)
        await b.send("PARTIAL:what will the weather be")
        await asyncio.sleep(1.6)
        await self.shot("chat_recording", [(12, 0, 62, 9), (0, 10, 128, 1)])
        await b.send("BTN:D7:up")
        end = await b.expect(r"^REC:END$", 2, t)
        self.check("releasing D7 sends it", end)
        a = [(x, y) for x, y in b.audio if x >= t]
        self.audio_numbers("chat", a, st[0] if st else t, end[0] if end else time.time())
        self.check("then shows thinking", await self.screen("THINKING", since=t))
        await b.send("STAGE:thinking")
        await b.send("HEARD:What will the weather be like tomorrow?")
        await asyncio.sleep(1.0)
        await self.shot("thinking", [(0, 0, 0, 0)])
        long = ("I can't check live weather, but this time of year is usually dry and mild in the afternoon and cool at "
                "night. Take a light jacket if you are out late, and keep some water with you. Ask me again tomorrow "
                "morning if you like, or tell me which city you mean and I will tell you what to expect there.")
        await b.send("REPLY:CHAT:" + long)
        self.check("shows the reply", await self.screen("CHAT", since=t + 2))
        await asyncio.sleep(1.0)
        await self.shot("chat_reply_page1")
        await self.btn("D10", "tap", 0.9)
        await self.shot("chat_reply_page2")
        t = await self.btn("D6", "tap")
        self.check("D6 asks for a new topic", await b.expect(r"^CHAT:RESET$", 2, t))
        await b.send("CHAT_RESET")
        await asyncio.sleep(1.8)
        await self.shot("chat_after_reset", [(0, 0, 128, 10), (0, 53, 128, 11)])
        # cancel while talking
        t = time.time()
        await b.send("BTN:D7:down")
        await b.expect(r"^REC:START:CHAT$", 2, t)
        await asyncio.sleep(0.6)
        await self.btn("D10", "tap")
        self.check("D10 while talking cancels", await b.expect(r"^REC:CANCEL$", 2, t))
        await b.send("BTN:D7:up")
        await asyncio.sleep(1.4)
        # too short a press
        t = time.time()
        await self.btn("D7", "tap")
        self.check("a too-short press is not sent", await b.expect(r"^REC:CANCEL$", 2, t))
        await asyncio.sleep(1.8)
        # reply that never comes / error
        t = time.time()
        await b.send("BTN:D7:down")
        await asyncio.sleep(0.9)
        await b.send("BTN:D7:up")
        await b.expect(r"^REC:END$", 2, t)
        await b.send("ERR:Needs internet")
        self.check("an error returns to the chat", await self.screen("CHAT", since=t + 0.8))
        await asyncio.sleep(0.5)
        await self.shot("chat_error", [(30, 24, 70, 16)])
        t = await self.btn("D10", "long")
        self.check("holding D10 leaves the chat", await self.screen("HOME", since=t))

    def audio_numbers(self, name: str, frames: list, t0: float, t1: float) -> None:
        import numpy as np
        self.check(f"{name}: audio arrives", len(frames) > 20, len(frames))
        if not frames:
            return
        sizes = {len(f) for _, f in frames}
        self.check(f"{name}: audio in 256-sample pieces", sizes == {512}, sizes)
        dur = max(0.1, t1 - t0)
        got = sum(len(f) for _, f in frames) / 32000.0
        self.num(f"{name}_audio_received_pct", 100.0 * got / dur)
        self.check(f"{name}: audio is complete", got / dur > 0.93, f"{got:.2f} s of {dur:.2f} s")
        x = np.frombuffer(b"".join(f for _, f in frames), dtype="<i2").astype(float)
        cut = x[int(0.3 * 16000):] if len(x) > 16000 else x
        rms = float(np.sqrt(np.mean((cut - cut.mean()) ** 2)))
        self.num(f"{name}_noise_dbfs", 20 * math.log10(max(rms, 1e-3) / 32768))
        self.num(f"{name}_dc", float(cut.mean()))
        sp = np.abs(np.fft.rfft((cut - cut.mean()) * np.hanning(len(cut)))) ** 2
        f = np.fft.rfftfreq(len(cut), 1 / 16000)
        tot = sp.sum() + 1e-9
        self.num(f"{name}_below_300hz_pct", float(100 * sp[f < 300].sum() / tot))
        self.num(f"{name}_above_4khz_pct", float(100 * sp[f > 4000].sum() / tot))
        self.check(f"{name}: microphone is alive", len(set(x[:4000].tolist())) > 20, "constant samples")
        self.check(f"{name}: not clipped or stuck", np.mean(np.abs(x) > 32700) < 0.01)
        if not self.keep_audio:                               # a few seconds of whatever was said in the room
            return
        import wave
        with wave.open(str(self.out / f"{name}.wav"), "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(16000)
            w.writeframes(x.astype("<i2").tobytes())

    async def step_meeting(self) -> None:
        b = self.brain
        await self.home()
        t = await self.btn("D6", "tap")
        st = await b.expect(r"^REC:START:NOTE$", 2, t)
        self.check("D6 starts a meeting", st)
        await asyncio.sleep(2.2)
        await b.send("PARTIAL:we will ship the first ten units on friday and call the supplier")
        await asyncio.sleep(0.9)
        await self.shot("meeting", [(12, 0, 60, 9), (0, 10, 128, 1)])
        t2 = await self.btn("D6", "tap")
        p = await b.expect(r"^REC:PAUSE$", 2, t2)
        self.check("D6 pauses", p)
        a = [(x, y) for x, y in b.audio if x >= t]
        self.audio_numbers("meeting", a, st[0] if st else t, p[0] if p else time.time())
        await asyncio.sleep(0.5)
        n0 = len(b.audio)
        await asyncio.sleep(0.8)
        self.check("no audio while paused", len(b.audio) == n0, len(b.audio) - n0)
        await self.shot("meeting_paused", [(0, 0, 56, 9), (0, 10, 128, 1)])
        t2 = await self.btn("D6", "tap")
        self.check("D6 resumes", await b.expect(r"^REC:RESUME$", 2, t2))
        await asyncio.sleep(0.6)
        t2 = await self.btn("D10", "tap")
        await self.shot("meeting_hint", [(20, 20, 88, 24)], n=1)
        self.check("a tap on D10 does not end a meeting", not await b.expect(r"^REC:(END|CANCEL)$", 0.6, t2))
        t2 = await self.btn("D6", "long")
        self.check("holding D6 finishes the meeting", await b.expect(r"^REC:END$", 2, t2))
        self.check("then shows thinking", await self.screen("THINKING", since=t2))
        await b.send("STAGE:notes")
        await asyncio.sleep(0.8)
        await b.send("REPLY:NOTE:SUPPLIER CALL\nShip the first ten units on Friday.\n- Call the supplier today\n- Send the "
                     "price list\n- Book the hall\n- Ask Priya for the report\n- Next meeting on Monday at ten")
        self.check("shows the notes", await self.screen("REPLY", since=t2 + 1))
        await b.send("SAVED")
        await asyncio.sleep(2.4)
        await self.shot("notes")
        t2 = await self.btn("D10", "long")
        self.check("holding D10 closes the notes", await b.expect(r"^CLEAR$", 2, t2))
        self.check("back to the eyes", await self.screen("HOME", since=t2))
        # discard
        t = await self.btn("D6", "tap")
        await b.expect(r"^REC:START:NOTE$", 2, t)
        await asyncio.sleep(0.8)
        t2 = await self.btn("D10", "vlong")
        self.check("holding D10 for 3 s discards", await b.expect(r"^REC:CANCEL$", 2, t2))

    async def step_music(self) -> None:
        b = self.brain
        await self.home()
        t = time.time()
        await b.send("MODE:music")
        self.check("music mode from the app", await self.screen("MUSIC", since=t))
        await asyncio.sleep(1.8)
        await b.send(b"\x03")
        await b.send("NP:")
        await asyncio.sleep(1.0)
        await self.shot("music_nothing", [(66, 0, 62, 9), (67, 13, 60, 40)])
        cover = bytes((0xAA if (r // 8) % 2 == 0 else 0x55) if 8 <= r < 56 else 0xFF for r in range(64) for _ in range(8))
        await b.send(b"\x03" + cover)
        await b.send("NP:0|61000|200000|Meld|Bad Habit|Steve")
        await asyncio.sleep(2.2)
        await self.shot("music_paused", [(0, 0, 64, 64), (66, 0, 62, 9), (67, 11, 60, 17), (67, 54, 60, 10)], n=4, gap=0.3)
        t = time.time()
        await b.send("NP:1|61000|200000|Meld|Bad Habit|Steve")
        await asyncio.sleep(1.2)
        await self.shot("music_playing", [(0, 0, 64, 64), (66, 0, 62, 9), (67, 11, 60, 17), (67, 54, 60, 10)])
        for btn, msg in (("D6", "MEDIA:PREV"), ("D7", "MEDIA:TOGGLE"), ("D10", "MEDIA:NEXT")):
            t = await self.btn(btn, "tap")
            self.check(f"{btn} sends {msg}", await b.expect(rf"^{msg}$", 2, t))
        # a song without a cover: the record
        await b.send(b"\x03")
        await b.send("NP:0|1000|200000|Meld|Raam|Maithili")
        await asyncio.sleep(1.2)
        await self.shot("music_no_cover", [(66, 0, 62, 9), (67, 54, 60, 10)])
        if self.long and self.since(2, 10):                   # play is pressed, but the phone's player doesn't start
            buttons = slice(7 * 128 + 67, 7 * 128 + 127)      # previous, play or pause, next
            paused = b.frames[-1][1][buttons]
            t = await self.btn("D7", "tap")
            await asyncio.sleep(1.5)
            asked = b.frames[-1][1][buttons]
            await asyncio.sleep(max(0, t + 22 - time.time()))
            self.check("a song that doesn't start is shown as paused again", asked != paused and b.frames[-1][1][buttons] == paused)
        t = await self.btn("D10", "long")
        self.check("holding D10 opens the status card", await self.screen("INFO", since=t))
        t = await self.btn("D6", "tap")
        self.check("D6 there goes back to the assistant", await b.expect(r"^MODE:SET:ai$", 2, t))
        await b.send("NP:")
        await asyncio.sleep(1.4)

    async def step_cards(self) -> None:
        b = self.brain
        await self.home()
        await b.send("NOTIF:WhatsApp|Rahul|Are we still meeting at six today near the station?")
        await asyncio.sleep(0.9)
        await self.shot("notification", [(0, 0, 128, 42)])
        t = await self.btn("D10", "tap")
        self.check("the first press only closes the pop-up", not await b.expect(r"^EVT screen INFO$", 0.5, t))
        await b.send("NOTIF:Call|Mom|Incoming call")
        await asyncio.sleep(0.9)
        await self.shot("notification_call", [(0, 0, 128, 42)])
        await asyncio.sleep(5.6)
        # call card
        t = time.time()
        await b.send("CHOICE:7|CALL|Mom~98765 43210|Ashwin~98765 00000|Rahul Sharma Office~91234 56789")
        self.check("call card appears", await self.screen("CHOICE", since=t))
        await asyncio.sleep(0.5)
        await self.shot("call_card_1", [(12, 0, 116, 45), (0, 54, 40, 10), (100, 54, 28, 10)])
        await self.btn("D6", "tap")
        await self.shot("call_card_2", [(12, 0, 116, 45), (0, 54, 40, 10), (100, 54, 28, 10)])
        await self.btn("D6", "tap")
        await self.shot("call_card_3", [(12, 0, 116, 45), (0, 54, 40, 10), (100, 54, 28, 10)])
        t = await self.btn("D7", "tap")
        self.check("D7 confirms the person shown", await b.expect(r"^CHOICE:7:2$", 2, t))
        await asyncio.sleep(0.6)
        t = time.time()
        await b.send("CHOICE:8|CALL|Mom~98765 43210")
        await self.screen("CHOICE", since=t)
        t = await self.btn("D10", "tap")
        self.check("D10 cancels the call", await b.expect(r"^CHOICE:8:X$", 2, t))
        if self.long:
            t = time.time()
            await b.send("CHOICE:9|CALL|Mom~98765 43210")
            hit = await b.expect(r"^CHOICE:9:X$", 29, t)
            self.check("an unanswered call card gives up after 25 s", hit and 24 < hit[0] - t < 27, hit and hit[0] - t)
        await self.home()

    async def step_popups(self) -> None:
        """A pop-up that arrives while the display is dark lights it up and is seen. Every time."""
        b, times, seen = self.brain, 8, 0
        await self.home()
        for i in range(times):
            t = await self.btn("BOOT", "tap", 0.8)
            await b.expect(r"^EVT screen off$", 2, t)
            await asyncio.sleep(0.3 + i * 0.07)
            t = time.time()
            await b.send(f"NOTIF:WhatsApp|Rahul|Pop-up number {i + 1}")
            await asyncio.sleep(0.9)
            seen += any(at > t + 0.3 and all(f[5 * 128 + x] & 4 for x in range(128)) for at, f in b.frames)   # its lower edge
            await self.btn("D10", "tap", 0.4)                 # closes it
            await self.home()
        self.num("popups_seen_on_dark_display_pct", 100 * seen / times)
        self.check("a pop-up on a dark display is seen, every time", seen == times, f"{seen} of {times}")
        if self.since(2, 10):
            t = await self.btn("BOOT", "tap", 0.8)
            await b.expect(r"^EVT screen off$", 2, t)
            await asyncio.sleep(0.5)
            t = time.time()
            await b.send("NOTIF:WhatsApp|Rahul|Nobody touches this one")
            dark = await b.expect(r"^EVT screen off$", 10, t)
            self.check("after it the display is dark again", dark and 5.5 < dark[0] - t < 8, dark and dark[0] - t)
            await self.btn("D10", "tap", 0.6)                 # wakes it
            await self.home()

    async def step_screen_off(self) -> None:
        b = self.brain
        await self.home()
        t = await self.btn("BOOT", "tap", 0.8)
        self.check("BOOT tap turns the screen off", await b.expect(r"^EVT screen off$", 2, t))
        await asyncio.sleep(0.4)
        n0 = len(b.frames)
        await asyncio.sleep(1.0)
        self.check("nothing is drawn while it's off", len(b.frames) == n0, len(b.frames) - n0)
        t = await self.btn("D7", "tap", 0.6)
        self.check("a button wakes it without doing anything else", not await b.expect(r"^EVT screen CHAT$", 0.3, t))
        await asyncio.sleep(0.8)
        self.check("drawing again", len(b.frames) > n0)
        await self.btn("BOOT", "tap", 0.8)
        await b.send("REPLY:CHAT:Wake up")
        await asyncio.sleep(1.0)
        n1 = len(b.frames)
        await asyncio.sleep(0.6)
        self.check("an answer lights the screen up", len(b.frames) > n1)
        await self.home()

    async def step_reconnect(self) -> None:
        b, c = self.brain, self.con
        await self.home()
        loyal = True
        for name, how in (("close", "the phone closes the link"), ("cut", "the link is cut")):
            t = time.time()
            if name == "close":
                await b.ws.close()
            else:
                b.ws.transport.abort()                    # gone without a goodbye
            took, who = await self.back_online(t)
            self.check(f"finds a server again after {how}", took is not None)
            loyal &= who == "bench"
            self.check(f"comes back to the same server after {how}", who == "bench", who)
            self.num(f"reconnect_after_{name}_s", took)
            await asyncio.sleep(0.6)
            self.num(f"left_wifi_after_{name}", len([1 for x, ln in c.lines if x >= t and "@WIFI:SWITCH" in ln]))
            await self.bring_back()
            await self.settled()
            await b.send("MIRROR:1")
            await self.home()
        # a meeting survives a short drop (not tried when the keychain would carry it to the real phone)
        if not loyal:
            self.check("a meeting carries on after a drop", False, "not tried")
            return
        t = await self.btn("D6", "tap")
        await b.expect(r"^REC:START:NOTE$", 2, t)
        await asyncio.sleep(0.8)
        t = time.time()
        await b.ws.close()
        took, who = await self.back_online(t)
        if who != "bench":
            await self.bring_back()
        self.num("meeting_reconnect_s", took)
        self.check("a meeting carries on after a drop", await b.expect(r"^REC:CONTINUE:NOTE$", 4, t))
        n0 = len(b.audio)
        await asyncio.sleep(0.8)
        self.check("and audio flows again", len(b.audio) - n0 > 30, len(b.audio) - n0)
        if self.has_clock and who == "bench":             # newer firmware: also says whether it is paused
            self.check("... and is not paused", await b.expect(r"^REC:RESUME$", 1, t))
            await asyncio.sleep(1.5)
            await self.btn("D6", "tap")
            t = time.time()
            await b.ws.close()
            took, who = await self.back_online(t)
            if who == "bench":
                self.check("a paused meeting is still paused after a drop", await b.expect(r"^REC:PAUSE$", 4, t))
                n0 = len(b.audio)
                await asyncio.sleep(0.8)
                self.check("... and sends no audio", len(b.audio) - n0 < 3, len(b.audio) - n0)
                await self.btn("D6", "tap", 0.8)
                self.check("... until it is resumed", len(b.audio) - n0 > 20, len(b.audio) - n0)
            else:
                await self.bring_back()
        await self.btn("D10", "vlong")
        await self.settled()
        await b.send("MIRROR:1")
        await self.home()

    async def step_wifi(self) -> None:
        c, b = self.con, self.brain
        await self.home()
        t = time.time()
        c.send("RESCAN")
        self.check("console: RESCAN", await c.expect(r"\[cmd\] rescanning Wi-Fi", 2, t))
        joined = await c.expect(r"\[srv\] @WIFI:1 ", 40, t)
        self.check("rejoins Wi-Fi", joined)
        self.num("rescan_to_wifi_s", (joined[0] - t) if joined else None)
        took, _ = await self.back_online(t + 0.3)
        self.check("and finds a server", took is not None)
        self.num("rescan_to_link_s", took)
        await self.bring_back()
        await self.settled()
        await b.send("WIFI:LIST")
        self.check("lists saved networks", await b.expect(r"^WIFI:NETS \[", 3, t))
        t = time.time()
        await b.send("WIFI:USE:no-such-network-xyz")
        self.check("refuses an unknown network", await c.expect(r"@NET:FAIL not a saved network", 3, t))
        # add + remove a throw-away network (only if there's room, so nothing real is replaced)
        if (self.numbers.get("saved_networks") or 9) < 5:
            t = time.time()
            await b.send("WIFI:ADD:bench-test-net\tbench-pass-123")
            hit = await b.expect(r"^WIFI:NETS .*bench-test-net", 3, t)
            self.check("adds a network", hit)
            self.check("the password is never printed", not c.find(r"bench-pass-123", t))
            t = time.time()
            await b.send("WIFI:DEL:bench-test-net")
            hit = await b.expect(r"^WIFI:NETS ", 3, t)
            self.check("removes a network", hit and "bench-test-net" not in hit[1])
        await b.send("MIRROR:1")

    async def step_discovery(self) -> None:
        """No server at the saved address: it must find one by broadcast."""
        c, b = self.con, self.brain
        t = time.time()
        c.send("SERVER 192.168.1.250")
        await asyncio.sleep(0.3)
        took, who = await self.back_online(t + 0.3)
        self.check("finds a server by discovery", took is not None)
        self.num("discovery_to_link_s", took)
        q = [m for x, m in b.discoveries if x >= t]
        self.check("asks 'AIKC? keychain'", any("AIKC? keychain" in m for m in q), q[:2])
        await self.bring_back()
        await self.settled()
        await b.send("MIRROR:1")

    async def step_end(self) -> None:
        c, b = self.con, self.brain
        await self.home()
        st = await b.expect(r"^STAT ", 3)
        self.num("heap_free_end", json.loads(st[1][5:])["heap"] if st else None)
        self.num("audio_drops", json.loads(st[1][5:])["drop"] if st else None)
        bad = [ln for _, ln in c.lines if re.search(r"Guru|panic|abort\(\)|assert|Backtrace|rst:0x[^1]|task_wdt|Stack canary|ESP_ERROR_CHECK", ln)
               and "USB_UART_CHIP_RESET" not in ln]
        self.check("no crash, watchdog or restart during the run", not bad, bad[:3])
        self.num("i2c_errors", len([1 for _, ln in c.lines if re.search(r"i2c", ln, re.I) and re.search(r"error|timeout|fail", ln, re.I)]))
        self.check("only one boot", sum("[AI Keychain] firmware" in ln for _, ln in c.lines) == 1 + self.reopened)
        if len(self.by_round) > 1:
            heap = [r["heap"] for r in self.by_round]
            print("  heap after each round: " + " ".join(str(h) for h in heap), flush=True)
            self.check("no memory gets lost over the rounds", heap[0] - heap[-1] < 4000 and heap[0] - min(heap) < 8000, heap)
            for k in ("reconnect_after_close_s", "reconnect_after_cut_s", "meeting_reconnect_s", "rescan_to_link_s", "discovery_to_link_s",
                      "press_to_record_ms", "loop_max_ms_home"):
                v = [r[k] for r in self.by_round if isinstance(r.get(k), (int, float))]
                if v:
                    self.num(f"{k}_worst", max(v))
                    print(f"  {k}: " + " ".join(f"{x:g}" for x in v), flush=True)
        if self.hello.get("fw", "0") >= "3":
            t = time.time()
            c.send("TASKS")
            await asyncio.sleep(0.8)
            room = {m[1]: int(m[2]) for x, ln in c.lines if x >= t and (m := re.match(r"\[tasks\] (.+?)\s+prio\s+\d+\s+stack left\s+(\d+)", ln))}
            self.num("stack_left", " ".join(f"{k}:{v}" for k, v in sorted(room.items(), key=lambda kv: kv[1])))
            self.check("every task has stack to spare", room and min(room.values()) >= 250, room)

    # -- ESP-IDF firmware only: does it survive what a tired battery and bugs do to it?
    async def port(self, there: bool, timeout: float) -> float | None:
        end = time.time() + timeout
        while time.time() < end:
            if os.path.exists(self.con.port) == there:
                return time.time()
            await asyncio.sleep(0.02)
        return None

    async def usb_back(self, timeout: float = 30) -> bool:
        """USB went away in the middle of something: open it again when it returns (that restarts the keychain)."""
        self.con.close()
        if not await self.port(True, timeout):
            return False
        await asyncio.sleep(1.5)
        try:
            self.con.open()
        except OSError:
            return False
        self.reopened += 1
        return bool(await self.con.expect(r"\[boot\] type HELP", 30, self.con.opened_at))

    async def restarted(self, since: float, timeout: float = 45) -> dict:
        """Waits for the next HELLO. Returns its fields."""
        hit = await self.brain.expect(r"^HELLO \{", timeout, since)
        return json.loads(hit[1][6:]) if hit else {}

    async def guard_off(self) -> None:
        c, b = self.con, self.brain
        t = time.time()
        c.send("POWEROFF 8")
        bye = await b.expect(r"^BYE:console$", 8, t)
        self.check("power off: says goodbye", bye)
        c.close()                                             # USB goes away with the chip
        gone = await self.port(False, 12)
        self.check("power off: leaves the USB port", gone)
        back = await self.port(True, 25)
        self.check("power on: is back on USB without replugging", back)
        h = await self.restarted(t + 6)
        self.check("power on: starts and connects by itself", h)
        self.num("off_to_usb_s", (back - gone) if back and gone else None)
        self.num("off_reset_reason", h.get("reset"))
        await asyncio.sleep(1.5)
        c.open()                                              # restarts it once more
        self.check("power on: console works again", await c.expect(r"\[boot\] type HELP", 30))
        await b.wait_link(30, c.opened_at)
        await self.settled()

    async def guard_crash(self) -> None:
        c, b = self.con, self.brain
        for what, reason, wait in (("PANIC", "crash", 30), ("HANG", "task watchdog", 50)):
            t = time.time()
            c.send(f"TEST {what}")
            h = await self.restarted(t + 0.5, wait)
            self.check(f"{what}: restarts and reconnects by itself", h)
            self.check(f"{what}: tells the phone why", h.get("reset") == reason, h.get("reset"))
            self.check(f"{what}: keeps a crash report", reason in str(h.get("last_crash")) and " pc " in str(h.get("last_crash")), h.get("last_crash"))
            self.num(f"{what.lower()}_report", h.get("last_crash"))
            hello = [x for x, m in b.rx if x > t + 0.5 and m.startswith("HELLO ")]
            self.num(f"{what.lower()}_to_link_s", hello[0] - t if hello else None)
            await self.settled()

    async def guard_dips(self) -> None:
        c, b = self.con, self.brain
        for n in (1, 2):
            t = time.time()
            c.send(f"TEST DIPS {n}")
            h = await self.restarted(t + 0.5)
            self.check(f"{n} voltage dip(s): starts with a gentler radio", c.find(r"after a voltage dip: radio at", t))
            self.check(f"{n} voltage dip(s): still connects", h.get("reset") == "voltage dip" and h.get("dips") == n, h)
            await self.settled()
        t = time.time()
        c.send("TEST DIPS 3")
        self.check("3 voltage dips on a computer: warns", await c.expect(r"the voltage keeps collapsing", 12, t))
        h = await self.restarted(t + 0.5)
        self.check("3 voltage dips on a computer: starts anyway", h.get("dips") == 3, h)
        await self.settled()
        # on the battery it must switch off and stay off until BOOT (here: a timer) wakes it
        t = time.time()
        c.send("TEST DIPS 3 8")
        self.check("empty battery: warns", await c.expect(r"the voltage keeps collapsing", 12, t))
        pic = await c.expect(r"SHOT:([0-9a-f]{2048})", 6, t)
        if self.check("empty battery: shows it on the screen", pic):
            save_png(bytes.fromhex(pic[1].group(1)), self.out / "battery_low.png")
        self.check("empty battery: switches off", await c.expect(r"\[power\] off \(lowbat\)", 12, t))
        c.close()
        self.check("empty battery: leaves the USB port", await self.port(False, 12))
        self.check("empty battery: can be switched on again", await self.port(True, 25))
        self.check("empty battery: then starts normally", await self.restarted(t + 14))
        await asyncio.sleep(1.5)
        c.open()
        await b.wait_link(30, c.opened_at)
        await self.settled()

    async def guard_loops(self) -> None:
        c, b = self.con, self.brain
        t = time.time()
        c.send("TEST CRASHES 3")
        self.check("3 crashes: pauses before the next try", await c.expect(r"crashed 3 times in a row: waiting 15 s", 12, t))
        pic = await c.expect(r"SHOT:([0-9a-f]{2048})", 6, t)
        if self.check("3 crashes: says so on the screen", pic):
            save_png(bytes.fromhex(pic[1].group(1)), self.out / "crash_pause.png")
        h = await self.restarted(t + 0.5, 60)
        self.check("3 crashes: then starts", h.get("crashes") == 3, h)
        hello = [x for x, m in b.rx if x > t + 0.5 and m.startswith("HELLO ")]
        self.num("crash_pause_to_link_s", hello[0] - t if hello else None)
        await asyncio.sleep(1)
        t = time.time()
        clean = await c.expect(r"\[boot\] running well again", 75, t - 1.5)
        self.check("a minute later the slate is clean", clean)
        self.check("... the pause itself doesn't count as that minute", clean and hello and clean[0] - hello[0] > 50, clean and hello and clean[0] - hello[0])
        t = time.time()
        c.send("BOOTINFO")
        self.check("BOOTINFO shows no failures left", await c.expect(r"in a row: 0 voltage dips, 0 power losses, 0 crashes", 3, t))

    async def guard_slow(self) -> None:
        """The network stalls or crawls during a recording: nothing may get lost that ends it, and no restart."""
        c, b = self.con, self.brain
        await self.home()
        # a chat message is finished while nothing gets through
        await self.btn("D7", "tap")
        await self.screen("CHAT")
        t = time.time()
        c.send("BTN D7 down")
        self.check("stall: recording starts", await b.expect(r"^REC:START:CHAT$", 2, t))
        await asyncio.sleep(1.0)
        b.rate = 0
        await asyncio.sleep(2.5)
        c.send("BTN D7 up")
        await asyncio.sleep(0.5)
        t = time.time()
        b.rate = None
        self.check("stall: the end of the recording still arrives", await b.expect(r"^REC:END$", 4, t))
        self.check("stall: the link survived", b.up)
        await b.send("REPLY:CHAT:ok")
        await self.settled()
        await self.home()
        # a meeting at a crawl
        t = await self.btn("D6", "tap")
        await b.expect(r"^REC:START:NOTE$", 2, t)
        await asyncio.sleep(1.0)
        t = time.time()
        n0 = sum(len(a) for _, a in b.audio)
        b.rate = 500
        await asyncio.sleep(40)
        b.rate = None
        self.num("crawl_bytes_per_s", (sum(len(a) for _, a in b.audio) - n0) / 40)
        self.num("crawl_link_drops", len([x for x in b.links if x > t]))
        await self.settled()
        starts = [ln for x, ln in c.lines if x > t and "[AI Keychain] firmware" in ln]
        self.check("crawl: no restart", not starts, starts)
        await asyncio.sleep(1.0)
        s = time.time()
        await asyncio.sleep(3.0)
        got = sum(len(a) for x, a in b.audio if x > s)
        self.check("crawl: afterwards the meeting is complete again", got > 3 * 32000 * 0.93, f"{got / 96000:.0%} of the audio")
        await self.btn("D10", "vlong")
        await self.home()

    GUARDS = ("off", "crash", "dips", "loops", "slow")

    async def starts(self) -> None:
        """Restarts it again and again. Every start must reach the phone, for the reason we asked for. In turn: a
        clean restart; RESET, like an empty battery (gone in the middle of everything, the router isn't told); a crash."""
        c, b = self.con, self.brain
        reasons = {"restart": ("restart",), "reset": ("reset", "usb"), "crash": ("crash",)}
        kinds = tuple(reasons) if self.hello.get("fw", "0") >= "3" else ("restart", "reset")
        ready: dict[str, list[float]] = {k: [] for k in kinds}
        linked: dict[str, list[float]] = {k: [] for k in kinds}
        odd = []
        for i in range(self.rounds):
            kind = kinds[i % len(kinds)]
            await asyncio.sleep(0.3 + (i % 7) * 0.35)          # not always at the same moment
            t = time.time()
            if kind == "restart":
                c.send("REBOOT")
            elif kind == "crash":
                c.send("TEST PANIC")
            else:
                c.close()
                c.open()                                      # opening the port resets the chip
            banner = await c.expect(r"\[AI Keychain\] firmware", 6, t)
            h = await self.restarted(t + 0.2, 60)
            hello = [x for x, m in b.rx if x > t + 0.2 and m.startswith("HELLO ")]
            up = await c.expect(r"\[boot\] type HELP", 25, t + 0.2)
            if banner and up:
                ready[kind].append(up[0] - banner[0])
            if banner and hello:
                linked[kind].append(hello[0] - banner[0])
                if hello[0] - banner[0] > 10:
                    print(f"  start {i + 1} ({kind}): {hello[0] - banner[0]:.1f} s to the phone", flush=True)
            why = h.get("reset", kind if h else "no link")
            if kind == "crash":
                c.send("TEST CRASHES 0")                      # these don't count: after three it would pause
            if not (banner and up and h) or why not in reasons[kind]:
                odd.append(f"start {i + 1} ({kind}): {why} {h.get('last_crash', '')}")
                print("  odd: " + odd[-1], flush=True)
            if i % 10 == 9:
                print(f"  {i + 1} starts, {len(odd)} odd", flush=True)
        for name, both in (("ready_s", ready), ("link_s", linked)):
            for kind, v in both.items():
                v.sort()
                if v:
                    self.num(f"{name}_{kind}_median", v[len(v) // 2])
                    self.num(f"{name}_{kind}_worst", v[-1])
                    print(f"  {name} after a {kind}: best {v[0]:.2f}  median {v[len(v) // 2]:.2f}  worst "
                          + " ".join(f"{x:.2f}" for x in v[-3:]), flush=True)
        self.check(f"all {self.rounds} starts reach the phone, none for another reason", not odd, odd[:5])

    async def idle(self) -> None:
        """Untouched from now on: dozes after 10 min, dark after 12, warns and switches off after 30."""
        c, b = self.con, self.brain
        await self.home()
        native = self.hello.get("fw", "0") >= "3"
        if native:
            c.send("TEST OFF 20")                             # so that it comes back without a finger on BOOT
        await b.send("MIRROR:0")
        t0 = await self.btn("D10", "tap")                     # the last touch: status card, back to the eyes by itself
        links = len(b.links)
        for name, pattern, due in (("dozes off", r"^EVT screen SLEEP$", 600), ("goes dark", r"^EVT screen off$", 720),
                                   ("switches itself off", r"^BYE:idle$", 1800)):
            hit = await b.expect(pattern, t0 + due + 15 - time.time(), t0)
            took = hit[0] - t0 if hit else None
            self.check(f"{name} after {due // 60} min", hit and abs(took - due) < 5, took)
            self.num(f"idle_{name.split()[0]}_s", took)
            print(f"[{time.time() - t0:5.0f} s] {name}", flush=True)
            if native and due == 720:                         # a pop-up on the dark display: 6 s to read it, then dark again
                await asyncio.sleep(max(0, t0 + 900 - time.time()))
                asked = time.time()
                await b.send("NOTIF:WhatsApp|Test bench|Can you read this?")
                shown = await b.expect(r"^EVT notification shown$", 5, asked)
                dark = await b.expect(r"^EVT screen off$", 15, asked)
                lit = dark[0] - shown[0] if shown and dark else None
                self.check("a pop-up after 15 min stays for 6 s", lit and 5.5 < lit < 8, lit)
                self.num("idle_popup_s", lit)
        stats = [(t, json.loads(m[5:])) for t, m in b.rx if t > t0 and m.startswith("STAT ")]
        gaps = [y[0] - x[0] for x, y in zip(stats, stats[1:])]
        self.num("idle_longest_silence_s", max(gaps, default=0.0))
        self.num("idle_heap_first", stats[5][1]["heap"] if len(stats) > 5 else None)
        self.num("idle_heap_last", stats[-1][1]["heap"] if stats else None)
        self.num("idle_link_drops", len(b.links) - links)
        self.check("a sign of life every 2 s all along", gaps and max(gaps) < 6, max(gaps, default=0))
        self.check("the link held", len(b.links) == links, len(b.links) - links)
        c.close()
        self.check("off: leaves the USB port", await self.port(False, 15))
        if native:
            self.check("off: can be switched on again", await self.port(True, 45))
            self.check("then starts and connects by itself", await self.restarted(t0 + 1805))
            await asyncio.sleep(1.5)
            c.open()
            self.reopened += 1
            await b.wait_link(30, c.opened_at)
            await self.settled()

    # -- the sessions of Claude Code on the laptop
    async def glass(self, name: str = "") -> bytes:
        """What is on the display, over the USB cable: pictures of these pages never go to the phone."""
        t = time.time()
        self.con.send("SHOT")
        hit = await self.con.expect(r"^SHOT:([0-9a-f]{2048})$", 2, t)
        buf = bytes.fromhex(hit[1].group(1)) if hit else bytes(1024)
        if name:
            save_png(buf, self.out / f"{name}.png")
        return buf

    async def reads(self, *texts: str, name: str = "", timeout: float = 3, bright: bool | None = None) -> bool:
        """Do all these words show up on the display?"""
        end = time.time() + timeout
        while True:
            buf = await self.glass(name)
            if all(find_text(buf, t, bright) for t in texts):
                return True
            if time.time() > end:
                return False
            await asyncio.sleep(0.12)

    async def claude(self) -> None:
        """The helper, Claude Code and the encryption are the real ones; the sessions are made for this. Only the phone, its speech
        recognition and Claude's servers are played. The keychain gets a key for this test and, at the end, its own one again."""
        sys.path.insert(0, str(REPO / "laptop_helper" / "tests"))
        import laptop
        own = laptop.h.Settings().key("keychain")
        desk = laptop.Laptop()
        b, phone = self.brain, desk.phone
        talk, started = [""], False

        class Keychain:                                       # what the played phone knows of it
            async def do(_, order: str) -> None:
                if b.up:
                    await b.send(order.removeprefix("phone "))
        k = Keychain()

        async def on_link(up: bool) -> None:
            if any(other is k for other in phone.conns.values()):
                phone.gone(k)
            if up:
                await phone.connect(k)

        async def on_text(m: str) -> None:
            if m.startswith("REC:START:CLAUDE:"):
                talk[0] = m
            elif m.startswith("REC:"):
                if m == "REC:END" and talk[0]:                # now it has understood the words
                    await phone.from_keychain(k, talk[0])
                talk[0] = ""
            elif m.startswith("CC:"):
                await phone.from_keychain(k, m)
        try:
            await asyncio.gather(desk.session("Write the letter"), desk.session("Fix the printer"))
            await phone.start()
            await phone.connect(k)
            b.on_link, b.on_text = on_link, on_text
            await desk.start_helper()
            started = True
            await self.claude_pages(desk)
        finally:
            b.on_link = b.on_text = None
            t = time.time()
            self.con.send("CLAUDE-KEY " + (own.hex() if own else "OFF"))
            self.check("its own key is back" if own else "the test's key is forgotten", await self.con.expect(r"^\[claude\] key saved", 3, t))
            if started:
                await desk.stop_helper()
            await desk.remove()
            (self.out / "helper.log").write_text(desk.log.getvalue())

    async def claude_pages(self, desk) -> None:
        b, c, phone = self.brain, self.con, desk.phone

        async def heap() -> int:
            st = await b.expect(r"^STAT ", 3)
            return json.loads(st[1][5:])["heap"] if st else 0

        def slowest(since: float, until: float) -> float:
            """The longest pass of the main loop, ms."""
            return max([json.loads(m[5:]).get("lmax", 0) for t, m in b.rx if m.startswith("STAT ") and since + 0.2 < t < until + 2.1] or [0])

        async def open_list() -> None:
            await self.home()
            for want in ("INFO", "CLOCK", "CLAUDE"):
                t = await self.btn("D10", "tap")
                self.check(f"D10 leads to {want}", await self.screen(want, since=t))

        async def choose(title: str) -> bool:
            for _ in range(4):
                if find_text(await self.glass(), title, bright=True):
                    t = await self.btn("D7", "tap")
                    return await self.screen("CLAUDE_ONE", since=t)
                t = await self.btn("D10", "tap")
                await b.expect(r"^EVT btn D10 up", 2, t)
                await asyncio.sleep(0.15)
            return False

        async def speak(words: str) -> float | None:
            """Hold D7 for a moment, let go; the seconds until the words are on the display."""
            phone.words = words
            c.send("BTN D7 down")
            await asyncio.sleep(max(1.6, len(words) / 24))
            t = time.time()
            c.send("BTN D7 up")
            hit = await b.expect(r"^EVT screen CLAUDE_ASK$", 5, t)
            return hit[0] - t if hit else None

        async def press(button: str, seconds: float = 0.4) -> float:
            t = time.time()
            c.send(f"BTN {button} tap")
            await asyncio.sleep(seconds)
            return t

        async def confirm(words: str = "", seconds: float = 0) -> float:
            """D7 for every page of the card and once more. The first and the last one count 0.7 s after there was something to read."""
            await asyncio.sleep(0.8)
            for _ in range(card_pages(words) - 1):
                await press("D7", 0.35)
            await asyncio.sleep(0.5)
            return await press("D7", seconds)

        await self.home()
        for _ in range(3):
            await self.btn("D10", "tap")
        self.check("without a key there are no such pages", await self.screen("HOME") and not phone.trusted)
        before = await heap()
        t = time.time()
        c.send("CLAUDE-KEY " + desk.settings.key("keychain").hex())
        self.check("key accepted", await c.expect(r"^\[claude\] key saved", 3, t))
        up = await c.expect(r"^\[claude\] N$", 8, t)
        self.check("keychain and laptop have found each other", up and phone.trusted)
        self.num("claude_key_to_link_s", up[0] - t if up else None)
        t = time.time()
        c.send("CLAUDE")
        self.check("console: CLAUDE", await c.expect(r"^\[claude\] laptop connected", 3, t))

        t0 = time.time()
        await open_list()
        self.check("the list has both sessions", await self.reads("Write the letter", "Fix the printer", "1/2", name="claude_list"))
        await self.btn("D10", "tap")
        self.check("D10: the next one", await self.reads("2/2"))
        await self.btn("D6", "tap")
        self.check("D6: the one before", await self.reads("1/2"))

        # a command
        self.check("D7 opens a session", await choose("Fix the printer") and await self.reads("Fix the printer", "Hold D7 to talk", name="claude_session"))
        self.audio_before = len(b.audio)
        s = await speak("REMEMBER PAPER JAM in tray two, please")
        self.check("the words are on the display", s is not None and await self.reads("REMEMBER PAPER JAM", "in tray two, please", "Fix the printer", name="claude_card"))
        self.num("claude_words_after_s", s)
        self.check("the microphone was on", len(b.audio) - self.audio_before > 70, len(b.audio) - self.audio_before)
        asked = len(desk.told())
        await self.btn("D7", "tap", 0.8)
        self.check("D7 over the network doesn't send it", len(desk.told()) == asked and await self.screen("CLAUDE_ASK"))
        t = await press("D7", 0)
        done = await c.expect(r"^\[claude\] D$", 20, t)
        self.check("D7 on the keychain sends it, the short answer is there", done and await self.reads("ok REMEMBER PAPER", "JAM in tray two,", name="claude_answer"))
        self.num("claude_answer_after_s", done[0] - t if done else None)
        self.check("... and counts as read", not desk.helper.fresh, desk.helper.fresh)
        self.check("Claude got exactly these words", any(w.startswith("REMEMBER PAPER JAM in tray two, please\n") for w in desk.told()[asked:]), desk.told()[asked:])
        self.check("the full answer is with the phone", phone.web.get("answers") and phone.web["answers"][0]["title"] == "Fix the printer", phone.web.get("answers"))

        # what is on the card can be read completely before it can be sent, whatever else comes
        asked = len(desk.told())
        await press("D6")
        words = ("REMEMBER to look through both folders on the second shelf, write down which invoices are still open, and tell me the "
                 "three oldest ones with their dates. Don't change anything there before I have seen the list, please")
        await speak(words)
        await asyncio.sleep(0.8)
        pages, buf = [], await self.glass("claude_card_1")
        await b.send("ERR:Ready to send?")
        await asyncio.sleep(0.3)
        rows = slice(1 * 128 + 128, 6 * 128)                                   # the four lines, without the header and the labels
        self.check("a message from the network doesn't cover the words", (await self.glass())[rows] == buf[rows])
        for i in range(card_pages(words)):
            pages.append(await self.glass(f"claude_card_{i + 1}"))
            if i + 1 < card_pages(words):
                self.check(f"page {i + 1}: D7 is the next page", find_text(pages[-1], "NEXT") and find_text(pages[-1], f"{i + 1}/{card_pages(words)}"))
                await press("D7", 0.4)
        unread = [w for w in words.split() if not any(find_text(p, w) for p in pages)]
        self.check("every word of it was on the display", not unread, unread)
        await asyncio.sleep(0.5)
        c.send("BTN D7 down")
        await asyncio.sleep(1.2)
        c.send("BTN D7 up")
        self.check("D7 held on the last page: only a hint", await self.reads("Tap D7, don't hold it", name="claude_hint", timeout=1.5))
        self.check("nothing was sent so far", len(desk.told()) == asked and await self.screen("CLAUDE_ASK"), desk.told()[asked:])
        self.check("then D7 is SEND", await self.reads("SEND", name="claude_send"))
        t = await press("D7", 0)
        self.check("... and it is sent, word for word", await c.expect(r"^\[claude\] D$", 20, t) and any(w.startswith(words + "\n") for w in desk.told()[asked:]), desk.told()[asked:])

        # not sent
        asked = len(desk.told())
        await press("D6")
        await speak("delete everything")
        await asyncio.sleep(0.8)
        await press("D10", 1)
        self.check("D10 on the card: not sent", len(desk.told()) == asked and await self.screen("CLAUDE_ONE"))

        # a pop-up while D7 is held: D10 closes it, letting go of D7 still ends the recording
        phone.words = "SLOW 0"
        c.send("BTN D7 down")
        await asyncio.sleep(1.2)
        await b.send("NOTIF:WhatsApp|Mom|Dinner is ready")
        await asyncio.sleep(0.6)
        seen = await self.reads("Dinner is ready", timeout=1)
        await press("D10", 0.5)
        t = time.time()
        c.send("BTN D7 up")
        self.check("a pop-up during the recording doesn't leave the microphone on", seen and await b.expect(r"^REC:END$", 2, t) and await b.expect(r"^EVT screen CLAUDE_ASK$", 5, t))
        t = await press("D10", 0.6)
        self.check("D10 on the card counts at once", await b.expect(r"^EVT screen CLAUDE_ONE$", 1, t) and len(desk.told()) == asked)

        # two sessions at the same time, each with its own answer
        await speak("SLOW 11")
        first = await confirm(seconds=0.8)
        self.check("it works: time and activity", await self.reads("hold D6: stop", name="claude_works", timeout=5))
        await press("D10")
        self.check("back to the list", await self.screen("CLAUDE") and await choose("Write the letter"))
        s = await speak("SLOW 2")
        second = await confirm(seconds=0.6)
        await self.btn("D10", "long")
        self.check("... and to the eyes", await self.screen("HOME"))
        two = await c.expect(r"^\[claude\] D$", 20, second)
        self.check("the second is done first: pop-up", two and two[0] - second > 1.8 and await self.reads("Write the letter", "waited 2 s", name="claude_popup"))
        await press("D10", 1)
        one = await c.expect(r"^\[claude\] D$", 20, two[0] + 0.3) if two else None
        self.check("then the first one", one and await self.reads("Fix the printer", "waited 11 s"))
        self.check("they ran at the same time", one and one[0] - first < 17 and s is not None, one and one[0] - first)      # its pop-up waits until the other one was read
        await press("D10", 0.6)

        # each has its own memory
        await open_list()
        await choose("Write the letter")
        await speak("WHICH WORDS")
        t = await confirm()
        await c.expect(r"^\[claude\] D$", 20, t)
        self.check("the second session knows only its own past", await self.reads("words: START", name="claude_memory") and not find_text(await self.glass(), "PAPER"))
        await press("D10")
        await choose("Fix the printer")
        await speak("WHICH WORDS")
        t = await confirm()
        await c.expect(r"^\[claude\] D$", 20, t)
        self.check("the first one knows what was said before", await self.reads("START, PAPER", timeout=4))

        # both are done at the same moment: each pop-up can be read
        await speak("SLOW 9")
        first = await confirm(seconds=0.3)
        await press("D10")
        await choose("Write the letter")
        await speak("SLOW " + str(max(1, round(9 - (time.time() - first) - 3.3))))      # speaking and sending take 3.3 s
        await confirm(seconds=0.3)
        await self.btn("D10", "long")
        t = time.time()
        seen = {}
        while time.time() < t + 16 and len(seen) < 2:
            buf = await self.glass()
            for title in ("Fix the printer", "Write the letter"):
                if find_text(buf, title) and find_text(buf, "waited"):
                    seen.setdefault(title, time.time())
            await asyncio.sleep(0.1)
        self.check("done at the same moment: both pop-ups are seen, one after the other", len(seen) == 2 and abs(seen["Fix the printer"] - seen["Write the letter"]) > 3, seen)
        await press("D10", 0.6)
        await open_list()
        await choose("Fix the printer")

        # stopping
        await speak("SLOW 30")
        await confirm(seconds=1.5)
        t = time.time()
        c.send("BTN D6 long")
        self.check("D6 held stops it", await c.expect(r"^\[claude\] D$", 8, t) and await self.reads("Stopped", timeout=3, name="claude_stopped"))

        # the laptop goes while a command is on the display, and comes back
        await speak("must not arrive")
        await asyncio.sleep(0.8)
        asked = len(desk.told())
        await desk.stop_helper()
        self.check("the laptop goes: the card is gone", await self.reads("not sent", name="claude_laptop_gone", timeout=5) and await self.screen("CLAUDE_ONE"))
        await press("D7", 0.6)
        await press("D10")
        self.check("without the laptop: it says so", await self.reads("Laptop not connected", name="claude_no_laptop", timeout=4))
        t = time.time()
        await desk.start_helper()
        up = await c.expect(r"^\[claude\] N$", 12, t)
        self.check("the laptop is back", up)
        self.num("claude_laptop_back_s", up[0] - t if up else None)
        self.check("... and nothing was sent", len(desk.told()) == asked, desk.told()[asked:])

        # the Wi-Fi link breaks while a command is on the display
        await choose("Fix the printer")
        await speak("must not arrive")
        asked, t = len(desk.told()), time.time()
        await b.ws.close()
        self.check("link lost: the card is gone", await self.reads("not sent", timeout=5))
        await press("D7", 0.3)
        self.check("... the keychain is back", await b.wait_link(40, t))
        self.check("... with the laptop", await c.expect(r"^\[claude\] N$", 12, t))
        self.num("claude_link_back_s", b.links[-1] - t)
        await asyncio.sleep(1)
        self.check("... and nothing was sent", len(desk.told()) == asked, desk.told()[asked:])
        await self.settled()
        await b.send("MIRROR:1")

        # what it costs: nothing is looked at in this part, so that only the keychain's own work is measured
        await self.home()
        await asyncio.sleep(4)
        t = time.time()
        await asyncio.sleep(6)
        self.num("home_slowest_loop_ms", slowest(t, time.time()))
        await open_list()
        await choose("Fix the printer")
        long = ("REMEMBER to go through the list of all printers in the office. Note which ones still need paper, which ones only need a new "
                "cartridge and which ones have been switched off for the holidays. Then write a short message to everybody on the second "
                "floor: the printer next to the kitchen will be out of order until Thursday afternoon, and the one beside the lift can be "
                "used instead. After that look up when the last service was, compare it with the contract, and tell me whether the next "
                "visit is included or has to be paid extra. If anything is unclear, stop and ask me before you change something. Do not "
                "send the message yet, because I would like to read it first and correct it where necessary. When all of that is done, "
                "make a table with the name, the floor and the state of every printer, sort it by floor, and save it next to the contract.")
        t = time.time()
        await speak(long)
        self.check(f"a command of {card_pages(long)} pages is sent, too", await c.expect(r"^\[claude\] D$", 20, await confirm(long)) and
                   any(w.startswith(long + "\n") for w in desk.told()))
        await asyncio.sleep(2)
        self.num("claude_slowest_loop_ms", slowest(t, time.time()))
        await self.home()
        await asyncio.sleep(3)
        inside, outside = self.pictures(t0)
        self.check("no picture of these pages goes to the phone, all others do", not inside and outside > 50, f"{inside} inside, {outside} outside")
        shown = await asyncio.to_thread(lambda: {w for at, f in b.frames if at > t0 for w in ("Fix the printer", "Write the letter", "waited", "REMEMBER", "words:") if find_text(f, w)})
        self.check("... and no pop-up with an answer", not shown, shown)
        after = await heap()
        self.num("claude_heap_before", before)
        self.num("claude_heap_after", after)
        self.check("no memory is lost", before - after < 2500, f"{before} -> {after}")

    def pictures(self, since: float) -> tuple[int, int]:
        """How many pictures the phone got since then of the Claude pages, and of the others."""
        inside = outside = 0
        turns = [(at, m[11:]) for at, m in self.brain.rx if at > since and m.startswith("EVT screen ")]
        turns = [(at, s.startswith("CLAUDE") or s == "THINKING" and before == "CLAUDE_REC") for (_, before), (at, s) in zip([(0, "")] + turns, turns)]
        for (begin, claude), (end, _) in zip(turns, turns[1:]):
            n = sum(begin + 0.3 < at < end - 0.05 for at, _ in self.brain.frames)      # one may still have been on its way
            inside, outside = inside + n * claude, outside + n * (not claude)
        return inside, outside

    # -- driver
    def save(self, t0: float) -> None:
        (self.out / "serial.log").write_text("\n".join(f"{t - t0:8.3f} {ln}" for t, ln in self.con.lines))
        (self.out / "messages.log").write_text("\n".join(f"{t - t0:8.3f} {m}" for t, m in self.brain.rx))
        (self.out / "result.json").write_text(json.dumps(
            {"numbers": self.numbers, "checks": self.checks, "masks": self.masks, "shots": self.shots}, indent=1))

    STEPS = ("boot", "heartbeat", "console", "status_card", "clock", "moods", "chat", "meeting", "music", "cards", "popups", "screen_off",
             "reconnect", "wifi", "discovery", "end")

    async def run(self, only: list[str]) -> int:
        await self.brain.start()
        self.previous_server = None
        self.con.open()
        t0 = time.time()
        steps = [("step_" + s, s) for s in self.STEPS if not only or s in only or s in ("boot", "end")]
        steps = steps[:1] + steps[1:-1] * self.rounds + steps[-1:]
        if self.mode == "guard":
            steps = [("step_boot", "boot")] + [("guard_" + s, s) for s in self.GUARDS if not only or s in only]
        elif self.mode in ("idle", "starts", "claude"):
            steps = [("step_boot", "boot"), (self.mode, self.mode)]
        a_round = max(1, (len(steps) - 2) // self.rounds)
        try:
            for i, (method, s) in enumerate(steps):
                print(f"[{time.time() - t0:5.1f} s] {s}", flush=True)
                try:
                    await getattr(self, method)()
                except (RuntimeError, ValueError, KeyError, TypeError, AttributeError, IndexError, OSError, websockets.ConnectionClosed) as e:
                    self.check(f"{s}: completed", False, f"{type(e).__name__}: {e}")
                    if isinstance(e, OSError) and not await self.usb_back():
                        break                                 # nothing left to talk to
                    if await self.bring_back() and await self.settled(45):
                        await self.brain.send("MIRROR:1")
                if self.mode == "run" and self.rounds > 1 and i and i % a_round == 0 and s != "end":
                    st = await self.brain.expect(r"^STAT ", 3)
                    self.by_round.append(dict(self.numbers, heap=json.loads(st[1][5:])["heap"] if st else 0))
                self.save(t0)
        finally:
            back = self.previous_server
            if back and back != self.ip and re.fullmatch(r"[\d.]+", back):
                for _ in range(2):
                    try:
                        self.con.send(f"SERVER {back}")
                        await asyncio.sleep(0.5)
                        break
                    except OSError as e:
                        self.check("the keychain stays connected to USB", False, e)
                        if not await self.usb_back():
                            print(f"The keychain still looks for this computer first. Once it is on USB again: SERVER {back}")
                            break
            self.num("duration_s", time.time() - t0)
            self.save(t0)
            self.con.close()
            await self.brain.stop()
        bad = [c for c in self.checks if not c["ok"]]
        print(f"\n{len(self.checks) - len(bad)}/{len(self.checks)} checks passed in {time.time() - t0:.0f} s -> {self.out}")
        for c in bad:
            print(f"  FAILED: {c['name']}  {c['detail']}")
        return 1 if bad else 0


# ------------------------------------------------------------------------------------------ compare
def compare(a: pathlib.Path, b: pathlib.Path) -> int:
    A, B = (json.loads((p / "result.json").read_text()) for p in (a, b))
    print(f"{'':34} {a.name:>22} {b.name:>22}")
    for k in dict.fromkeys(list(A["numbers"]) + list(B["numbers"])):
        x, y = A["numbers"].get(k), B["numbers"].get(k)
        if isinstance(x, str) and len(x) > 22 or isinstance(y, str) and len(str(y)) > 22:
            print(f"{k:34} {'same' if x == y else 'DIFFERENT':>45}" + ("" if x == y else f"\n    A: {x}\n    B: {y}"))
        else:
            print(f"{k:34} {str(x):>22} {str(y):>22}")
    ca, cb = ({c["name"]: c for c in r["checks"]} for r in (A, B))
    worse = [n for n in ca if ca[n]["ok"] and not cb.get(n, {"ok": False})["ok"]]
    better = [n for n in cb if cb[n]["ok"] and n in ca and not ca[n]["ok"]]
    print(f"\nchecks: {sum(c['ok'] for c in A['checks'])}/{len(A['checks'])} vs {sum(c['ok'] for c in B['checks'])}/{len(B['checks'])}")
    for n in worse:
        print(f"  WORSE: {n}  {cb.get(n, {}).get('detail', 'missing')}")
    for n in better:
        print(f"  better: {n}")
    print("\npictures (pixels that differ in the parts that don't move):")
    bad = 0
    for name in A["shots"]:
        sa, sb = [bytes.fromhex(x) for x in A["shots"][name]], [bytes.fromhex(x) for x in B["shots"].get(name, [])]
        mask = A["masks"][name]
        if not sa or not sb:
            print(f"  {name:22} missing")
            bad += 1
            continue
        area = sum(w * h for _, _, w, h in mask)
        best = min(sum(pixel(p, x, y) != pixel(q, x, y) for mx, my, w, h in mask for y in range(my, my + h) for x in range(mx, mx + w))
                   for p in sa for q in sb)
        if area:
            bad += best > 0
            print(f"  {name:22} {best:5d} of {area}" + ("" if best == 0 else "   <-- look at the two pictures"))
        else:
            print(f"  {name:22}  moving picture, checked by eye")
    return 1 if worse or bad else 0


# ------------------------------------------------------------------------------------------ phone
def find_phone(tries: int = 5) -> str | None:
    """Ask the Wi-Fi for the phone the way the keychain does. Returns its address."""
    mine = my_ip()
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    s.settimeout(1.0)
    try:
        for _ in range(tries):
            for to in ("255.255.255.255", mine.rsplit(".", 1)[0] + ".255"):
                s.sendto(b"AIKC? keychain", (to, UDP_PORT))
            end = time.time() + 1.0
            while time.time() < end:
                try:
                    d, addr = s.recvfrom(256)
                except socket.timeout:
                    break
                if d.startswith(b"AIKC!") and addr[0] != mine:
                    return addr[0]
    finally:
        s.close()
    return None


def back_to_phone(port: str) -> int:
    ip = find_phone()
    if not ip:
        print("No phone answered: is the AI Keychain app running on the same Wi-Fi?")
        return 1
    c = Console(port)
    c.open()                                                  # restarts the keychain
    try:
        end = time.time() + 40
        while time.time() < end and not c.find(r"\[boot\] type HELP"):
            time.sleep(0.1)
        t = time.time()
        c.send(f"SERVER {ip}")
        up = None
        while time.time() < t + 30 and not up:
            up = c.find(r"\[srv\] @LINK:1", t)
            time.sleep(0.1)
        s = time.time()
        c.send("STATUS")
        time.sleep(1.0)
        for x, ln in c.lines:
            if x >= s and re.search(r"server|link|wifi", ln, re.I):
                print(ln)
        print(f"phone {ip}: " + (f"linked after {up[0] - t:.1f} s" if up else "NOT linked"))
        return 0 if up else 1
    finally:
        c.close()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--out", required=True)
    r.add_argument("--port", default=usb_port())
    r.add_argument("--only", default="", help="comma separated steps: " + ",".join(Bench.STEPS))
    r.add_argument("--long", action="store_true", help="include the slow waits (call-card timeout)")
    r.add_argument("--rounds", type=int, default=1, help="repeat everything this many times (soak test)")
    r.add_argument("--keep-audio", action="store_true", help="save what the microphone heard as .wav (otherwise only measured)")
    c = sub.add_parser("compare")
    c.add_argument("a")
    c.add_argument("b")
    g = sub.add_parser("guard")
    g.add_argument("--out", required=True)
    g.add_argument("--port", default=usb_port())
    g.add_argument("--only", default="", help="comma separated: " + ",".join(Bench.GUARDS))
    st = sub.add_parser("starts")
    st.add_argument("--out", required=True)
    st.add_argument("--port", default=usb_port())
    st.add_argument("--count", type=int, default=40, dest="rounds")
    i = sub.add_parser("idle")
    i.add_argument("--out", required=True)
    i.add_argument("--port", default=usb_port())
    cl = sub.add_parser("claude")
    cl.add_argument("--out", required=True)
    cl.add_argument("--port", default=usb_port())
    ph = sub.add_parser("phone")
    ph.add_argument("--port", default=usb_port())
    a = ap.parse_args()
    if a.cmd == "phone":
        return back_to_phone(a.port)
    if a.cmd == "compare":
        return compare(pathlib.Path(a.a), pathlib.Path(a.b))
    bench = Bench(pathlib.Path(a.out), a.port, getattr(a, "long", False), a.cmd, max(1, getattr(a, "rounds", 1)), getattr(a, "keep_audio", False))
    return asyncio.run(bench.run([s for s in getattr(a, "only", "").split(",") if s]))


if __name__ == "__main__":
    sys.exit(main())
