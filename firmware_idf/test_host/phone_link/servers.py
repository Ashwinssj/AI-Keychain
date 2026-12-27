#!/usr/bin/env python3
"""The real client (ws_host.cpp) in real time against servers of the python websockets package, set up the way
phone_server/note_taker_server.py and tools/keychain_bench.py set theirs up, and against the server of the
Android app (KeychainServer.java, compiled with the stand-ins in java/).

    servers.py ws_host ws_host_fast [java classes, java]     (ws_host_fast: without sanitizers, for the bulk of the data)
"""
import asyncio
import random
import socket
import sys
import time
import zlib

import websockets
from websockets.asyncio.server import serve
from websockets.exceptions import ConnectionClosed

LETTERS = "abcdefghijklmnopqrstuvwxyz"
SETUPS = {
    "phone_server": dict(ping_interval=20, ping_timeout=20, max_size=2 ** 20, max_queue=256),
    "keychain_bench": dict(ping_interval=20, ping_timeout=None, compression=None, max_size=2_000_000),
}
checks = failed = 0


def check(ok, what, more=""):
    global checks, failed
    checks += 1
    if not ok:
        failed += 1
        if failed < 50:
            print(f"  FAILED {what}  {more}")
    return ok


def message(k, n):
    """The same as message() in ws_host.cpp."""
    head = f"{k}:"
    return (head + LETTERS[(k + len(head)) % 26:] + LETTERS * (n // 26 + 1))[:n]


class Program:
    """A child process that prints lines: time, word, more."""

    async def run(self, *command):
        self.lines, self.news = [], asyncio.Event()
        self.proc = await asyncio.create_subprocess_exec(*command, stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE, limit=2 ** 20)
        self.reader = asyncio.create_task(self.read())
        return self

    async def read(self):
        async for line in self.proc.stdout:
            line = line.decode().strip()
            if line.startswith("BAD"):
                check(False, line)
            self.lines.append(line)
            self.news.set()

    def do(self, command):
        self.proc.stdin.write(command.encode() + b"\n")

    def times(self, word):
        """When the lines with this word were printed (its clock, ms)."""
        return [int(x.split()[0]) for x in self.lines if x.split()[1:2] == [word]]

    async def number(self, word, n, seconds=5.0):
        """Wait until `word` was reported n times."""
        end = time.monotonic() + seconds
        while len(self.times(word)) < n:
            self.news.clear()
            left = end - time.monotonic()
            if left <= 0:
                return check(False, f"{n} x {word} within {seconds} s", self.lines[-5:])
            try:
                await asyncio.wait_for(self.news.wait(), left)
            except asyncio.TimeoutError:
                pass
        return check(len(self.times(word)) == n, f"exactly {n} x {word}", self.lines[-5:])

    async def line(self, word, seconds=30.0):
        """The first line with this word from now on."""
        n = len(self.lines)
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            for x in self.lines[n:]:
                if word in x:
                    return x
            await asyncio.sleep(0.005)
        check(False, f"'{word}' within {seconds} s", self.lines[-5:])
        return ""


class Client(Program):
    """ws_host"""

    async def start(self, port, program=sys.argv[1]):
        return await self.run(program, "127.0.0.1", str(port))

    async def quit(self):
        self.do("quit")
        check(await asyncio.wait_for(self.proc.wait(), 10) == 0, "ws_host ends without an error (sanitizers)")
        await self.reader
        order = [x.split()[1] for x in self.lines if x.split()[1:2] in (["connected"], ["disconnected"])]
        doubled = [i for i in range(1, len(order)) if order[i] == order[i - 1] == "connected"]
        check(not doubled, "Connected is never doubled")


class Server:
    """Hands every connection to the test."""

    def __init__(self, **setup):
        self.setup, self.arrived, self.refuse = setup, asyncio.Queue(), 0

    async def start(self, port=0):
        async def handler(ws):
            await self.arrived.put(ws)
            await ws.wait_closed()

        async def gate(ws, request):
            self.request = request
            if self.refuse:
                self.refuse -= 1
                return ws.respond(503, "not now\n")

        self.server = await serve(handler, "127.0.0.1", port, process_request=gate, **self.setup)
        self.port = self.server.sockets[0].getsockname()[1]
        return self

    async def next(self, seconds=5.0):
        return await asyncio.wait_for(self.arrived.get(), seconds)

    async def stop(self):
        self.server.close()
        await self.server.wait_closed()


async def all_sizes():
    """Text and binary of every size from 0 to 15360, there and back; then what is too long."""
    t0 = time.monotonic()
    srv = await Server(**SETUPS["phone_server"]).start()
    dev = await Client().start(srv.port, sys.argv[2])
    dev.do("log 0")
    dev.do("begin")
    ws = await srv.next()
    dev.do("talk 0 15360 1")
    n = 0
    for size in range(15361):
        for kind in (str, bytes):
            m = await asyncio.wait_for(ws.recv(), 10)
            want = message(size, size)
            if type(m) is not kind or m != (want if kind is str else want.encode()):
                check(False, f"message of {size} arrives", (type(m), m[:40]))
            n += 1
            await ws.send(m)
    line = await dev.line("talk", 10)
    check(line.endswith(f"talk {n} back, 0 wrong"), f"all {n} messages come back", line)
    took = time.monotonic() - t0
    dev.do("interval 30")                                   # too long for the client: it says so (1009) and comes back
    for i, size in enumerate((15361, 65535, 70000)):
        for kind in (str, bytes):
            m = message(1, size)
            await ws.send(m if kind is str else m.encode())
            try:
                await asyncio.wait_for(ws.recv(), 5)
            except ConnectionClosed as e:
                check(e.rcvd and e.rcvd.code == 1009, f"{size} bytes are refused with 1009", e)
            ws = await srv.next()
    for size in (65535, 65536):                             # the longest it can send itself, and one byte more
        result = asyncio.create_task(dev.line("stream"))
        await asyncio.sleep(0)
        dev.do(f"stream 1 {size} 0 0 0")
        if size == 65535:
            check(await ws.recv() == message(0, size).encode(), "65535 bytes from the client")
        check(f" {size - 65535} failed" in await result, f"send of {size} bytes")
    await dev.quit()
    await srv.stop()
    print(f"  {n * 2} messages of 0..15360 bytes, both ways, in {took:.1f} s")


async def microphone(name, srv, dev):
    """The microphone's stream with screen pictures in between, while text, pings and pongs come the other way."""
    before = len(dev.times("connected"))
    dev.do("begin")
    ws = await srv.next()
    await dev.number("connected", before + 1)
    count, sent, pings, stop = 6000, [], 0, False
    start = len(dev.lines)
    dev.do(f"stream {count} 513 1025 20 300")

    async def talk():
        nonlocal pings
        rnd = random.Random(1)
        while not stop:
            m = "".join(rnd.choice("aé€😀नमस्ते ") for _ in range(rnd.randrange(120)))
            m = m if rnd.random() < 0.7 else m.encode()
            sent.append(m)
            await ws.send(m)
            if rnd.random() < 0.3:
                pong = await ws.ping(rnd.randbytes(rnd.randrange(126)))
                await asyncio.wait_for(pong, 5)
                pings += 1
            await asyncio.sleep(0.001)

    talker = asyncio.create_task(talk())
    for k in range(count):
        m = await asyncio.wait_for(ws.recv(), 10)
        want = message(k, 1025 if k % 20 == 19 else 513).encode()
        if m != want:
            check(False, f"{name}: frame {k} of the stream", m[:40])
            break
    stop = True
    await talker
    await asyncio.wait_for(await ws.ping(), 5)              # everything sent before has been read
    await asyncio.sleep(0.05)
    got = [x.split()[1:] for x in dev.lines[start:] if x.split()[1] in ("text", "binary")]
    want = []
    for m in sent:
        b = m.encode() if isinstance(m, str) else m
        want.append(["text" if isinstance(m, str) else "binary", str(len(b)), f"{zlib.crc32(b):08x}"])
    check(got == want, f"{name}: {len(want)} messages arrive while streaming", f"{len(got)} arrived")
    done = [x for x in dev.lines[start:] if " stream " in x]
    check(done and " 0 failed" in done[0], f"{name}: no send failed", done)
    return count, len(want), pings


async def unicode(name, srv, dev):
    """UTF-8 both ways, in one piece and in fragments cut anywhere."""
    n = len(dev.times("connected"))
    dev.do("begin")
    ws = await srv.next()
    await dev.number("connected", n + 1)
    texts = ["", "plain", "Café Zürich", "€100 — „so“", "नमस्ते, मीटिंग शुरू करें", "😀👩‍💻🇮🇳", "\u0000nul inside", "ÿ" * 5000]
    start = len(dev.lines)
    want = []
    for t in texts:
        dev.do(f"say {t.encode().hex()}")
        check(await asyncio.wait_for(ws.recv(), 5) == t, f"{name}: '{t[:20]}' from the client")
        b = t.encode()
        await ws.send(t)
        await ws.send([t[:3], t[3:4], "", t[4:]])
        cuts = sorted(random.Random(len(b)).sample(range(len(b) + 1), min(5, len(b) + 1)))
        await ws.send([b[i:j] for i, j in zip([0] + cuts, cuts + [len(b)])], text=True)
        want += [["text", str(len(b)), f"{zlib.crc32(b):08x}"]] * 3
    await asyncio.wait_for(await ws.ping(), 5)
    await asyncio.sleep(0.05)
    got = [x.split()[1:] for x in dev.lines[start:] if x.split()[1] in ("text", "binary")]
    check(got == want, f"{name}: UTF-8 arrives unchanged", got)
    return len(want) + len(texts)


async def goodbyes(name, srv, dev):
    """Every way a connection ends, and that the client comes back each time."""
    dev.do("interval 30")
    n = len(dev.times("connected"))
    gone = len(dev.times("disconnected"))
    dev.do("begin")
    ws = await srv.next()
    await dev.number("connected", n + 1)
    gone = len(dev.times("disconnected"))
    codes = [1000, 1001, 1002, 1003, 1007, 1008, 1009, 1010, 1011, 1012, 1013, 3000, 4000, 4999]
    for i, code in enumerate(codes):
        await asyncio.wait_for(ws.close(code, "because" * (i % 3)), 5)
        check(ws.protocol.close_rcvd and ws.protocol.close_rcvd.code == code, f"{name}: close {code} is answered with {code}", ws.protocol.close_rcvd)
        await dev.number("disconnected", gone + 1 + i)
        ws = await srv.next()
    gone += len(codes)
    for i in range(5):
        if i % 2:
            await ws.send("cut off")
        ws.transport.abort()
        await dev.number("disconnected", gone + 1 + i)
        ws = await srv.next()
    gone += 5
    srv.refuse = 3                                          # HTTP 503 three times, then it works again
    ws.transport.abort()
    ws = await srv.next()
    await dev.number("disconnected", gone + 4)
    check(srv.refuse == 0, f"{name}: 503 three times")
    r = srv.request.headers
    check(r["Host"] == f"127.0.0.1:{srv.port}" and r["Upgrade"] == "websocket" and r["Sec-WebSocket-Version"] == "13" and
          "Sec-WebSocket-Extensions" not in r and "Sec-WebSocket-Protocol" not in r, f"{name}: request headers", r)
    check(ws.subprotocol is None and not ws.protocol.extensions, f"{name}: no extensions, no subprotocol")
    dev.do("stop")                                          # the client leaves
    try:
        await asyncio.wait_for(ws.recv(), 5)
        check(False, f"{name}: stop() ends the connection")
    except ConnectionClosed as e:
        check(e.rcvd and e.rcvd.code == 1000 and e.rcvd_then_sent, f"{name}: stop() says goodbye with 1000", e)
    await asyncio.sleep(0.2)
    check(srv.arrived.empty(), f"{name}: and stays away")
    return len(codes) + 5 + 3


async def timing():
    """The real 2.5 s, a server that goes away and comes back, and the pings of both sides."""
    srv = await Server(ping_interval=0.2, ping_timeout=1).start()
    dev = await Client().start(srv.port)
    dev.do("heartbeat 300 200 2")
    t0 = time.monotonic()
    dev.do("begin")
    ws = await srv.next()
    check(time.monotonic() - t0 < 0.5, "connects at once")
    await dev.number("connected", 1)
    await asyncio.sleep(2)                                  # 6 pings of its own, 10 of the server
    check(len(dev.times("disconnected")) == 0 and ws.latency > 0, "both sides ping and stay connected")
    await ws.close()
    ws = await srv.next()
    await dev.number("connected", 2)
    first = dev.times("connected")[1] - dev.times("disconnected")[0]
    check(2500 <= first < 2900, "comes back 2.5 s after a goodbye", first)
    port = srv.port
    await srv.stop()                                        # the app is closed: 1001 "going away", then refused
    await dev.number("disconnected", 2)
    await asyncio.sleep(2.7)                                # one refused attempt
    srv = await Server().start(port)
    ws = await srv.next()
    await dev.number("connected", 3)
    d = dev.times("disconnected")
    check(len(d) == 3 and 2500 <= d[2] - d[1] < 2900 and 2500 <= dev.times("connected")[2] - d[2] < 2900, "tries every 2.5 s", d)
    await dev.quit()
    await srv.stop()
    print(f"  comes back {first} ms after a goodbye")


async def everyday(name):
    srv = await Server(**SETUPS[name]).start()
    dev = await Client().start(srv.port)
    dev.do("files")
    await dev.number("files", 1)
    t0 = time.monotonic()
    frames, texts, pings = await microphone(name, srv, dev)
    print(f"  {name}: {frames} microphone frames while {texts} messages and {pings} pings came back, in {time.monotonic() - t0:.1f} s")
    print(f"  {name}: {await unicode(name, srv, dev)} texts in UTF-8")
    print(f"  {name}: {await goodbyes(name, srv, dev)} endings")
    dev.do("files")
    await dev.number("files", 2)
    files = [x.split()[2] for x in dev.lines if " files " in x]
    check(files[0] == files[1], f"{name}: no file left open", files)
    await dev.quit()
    await srv.stop()


async def phone_app(classes):
    """The server of the Android app, on a Java VM."""
    ports = []
    for kind in (socket.SOCK_STREAM, socket.SOCK_DGRAM):
        with socket.socket(socket.AF_INET, kind) as s:
            s.bind(("", 0))
            ports.append(s.getsockname()[1])
    app = await Program().run(sys.argv[4], "-Xshare:auto", f"-Dws={ports[0]}", f"-Dudp={ports[1]}", "-cp", classes, "com.aikeychain.app.Brain")
    await app.number("ready", 1, 20)
    dev = await Client().start(ports[0])
    dev.do("begin")
    await dev.number("connected", 1)
    await app.number("connected", 1)
    result = asyncio.create_task(dev.line("talk", 20))      # there and back, text and binary
    await asyncio.sleep(0)
    dev.do("talk 0 300 1")
    check("602 back, 0 wrong" in await result, "phone app: sizes 0..300", dev.lines[-1])
    result = asyncio.create_task(dev.line("talk", 20))
    await asyncio.sleep(0)
    dev.do("talk 1026 15360 6")                             # 513 and 1025 bytes are audio and pictures here
    check("4780 back, 0 wrong" in await result, "phone app: sizes up to 15360", dev.lines[-1])
    for t in ("नमस्ते 😀", "Zürich €", ""):
        dev.do(f"say {t.encode().hex()}")
        b = t.encode()
        check(f"text {len(b)} {zlib.crc32(b):08x}" in await dev.line("text", 5), f"phone app: '{t}' comes back")
    result = asyncio.create_task(dev.line("stream", 20))
    await asyncio.sleep(0)
    dev.do("stream 6000 513 1025 20 200")
    check(" 0 failed" in await result, "phone app: stream", dev.lines[-1])
    result = asyncio.create_task(app.line("frames", 5))
    await asyncio.sleep(0)
    dev.do("say " + b"!frames".hex())
    check(await result == "0 frames 6000 wrong 0", "phone app: the stream arrives", app.lines[-1])
    dev.do("heartbeat 200 150 2")
    for n in (0, 0, 1, 125):                                # it pings every 20 s with an empty ping
        dev.do("say " + f"!ping {n}".encode().hex())
    await asyncio.sleep(1.5)
    check(not dev.times("disconnected") and not app.times("closed"), "phone app: both sides ping and stay connected")
    dev.do("heartbeat 10000 4000 2")
    dev.do("interval 30")
    for i, order in enumerate(["!close", "!long 15361", "!close", "!long 65535", "!long 70000"]):
        dev.do("say " + order.encode().hex())
        await dev.number("disconnected", i + 1)
        await dev.number("connected", i + 2)
        await app.number("closed", i + 1)
    dev.do("say " + b"!long 15360".hex())
    check("text 15360 " in await dev.line("text", 5), "phone app: 15360 bytes arrive")
    dev.do("interval 2500")
    app.do("")                                              # the app is restarted
    await dev.number("disconnected", 6)
    await dev.number("connected", 7)
    back = dev.times("connected")[6] - dev.times("disconnected")[5]
    check(2500 <= back < 2900, "phone app: comes back after a restart", back)
    dev.do("stop")
    await app.number("closed", 7)
    check(app.times("connected") == [0] * 7, "phone app: 7 connections", app.lines)
    await dev.quit()
    app.proc.stdin.close()
    check(await asyncio.wait_for(app.proc.wait(), 10) == 0, "phone app ends")
    print("  Android app's server: 5385 messages of 0..15360 bytes come back, 6000 microphone frames, 7 connections")


async def main():
    print(f"python websockets {websockets.__version__}")
    more = [phone_app(sys.argv[3])] if len(sys.argv) > 3 else []
    await asyncio.gather(all_sizes(), timing(), *map(everyday, SETUPS), *more)
    print(f"servers.py: {checks} checks, {failed} failed")
    return 1 if failed else 0


sys.exit(asyncio.run(main()))
