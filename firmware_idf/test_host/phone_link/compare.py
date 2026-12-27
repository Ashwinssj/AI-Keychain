#!/usr/bin/env python3
"""Puts what compare.cpp printed for the original library and for the new client side by side.

    compare.py original.txt new.txt

Times may differ by a few milliseconds. Every other difference must be in the table below, with the reason why it
is meant to be so. Anything else fails, and so does an entry that is no longer true.
"""
import re
import sys

TOLERANCE = 20                                    # ms

RFC = "RFC 6455 asks for it; neither of the two servers ever sends this"
POLITE = "the new client says goodbye before it hangs up"

EXPECTED = {
    # key: (original, new, why)
    "connect: request header Sec-WebSocket-Protocol": ("Sec-WebSocket-Protocol: arduino", None, "a subprotocol nobody asked for; both servers ignore it"),
    "connect: request header User-Agent": ("User-Agent: arduino-WebSocket-Client", "User-Agent: ai-keychain", "only a name"),
    "connect: request header order": (
        "Host, Connection, Upgrade, Sec-WebSocket-Version, Sec-WebSocket-Key, Sec-WebSocket-Protocol, Origin, User-Agent, ",
        "Host, Connection, Upgrade, Sec-WebSocket-Version, Sec-WebSocket-Key, Origin, User-Agent, ", "the same without the subprotocol"),
    "retry: nobody there, longest loop()": ("5001 ms", "0 ms", "connecting no longer blocks the net task"),
    "heartbeat: silent after 0 answers, it gets": ("ping ping ", "ping ping close ", POLITE),
    "heartbeat: silent after 1 answers, it gets": ("ping ping ", "ping ping close ", POLITE),
    "heartbeat: silent after 2 answers, it gets": ("ping ping ", "ping ping close ", POLITE),
    "heartbeat: no pongs but text every second": ("Disconnected after 8 s", "stays connected", "everything that arrives is a sign of life; both servers do answer pings"),
    "receive: RSV1, handler told": ("text 'hello'", "Disconnected", RFC),
    "receive: RSV1, server gets": ("nothing", "close 1002, then a reset", RFC),
    "receive: opcode 3, server gets": ("close 1002, then hangs up", "close 1002, then a reset", "the rest of the bad frame is not read first"),
    "receive: opcode 11, server gets": ("close 1002, then hangs up", "close 1002, then a reset", "the rest of the bad frame is not read first"),
    "receive: two fragments, handler told": ("nothing", "text 'hello'", "the original threw fragmented messages away"),
    "receive: stray continuation, handler told": ("nothing", "Disconnected", RFC),
    "receive: stray continuation, server gets": ("nothing", "close 1002, then a reset", RFC),
    "receive: ping of 200, handler told": ("nothing", "Disconnected", RFC),
    "receive: ping of 200, server gets": ("pong 200 bytes", "close 1002, then a reset", RFC),
    "receive: close 1001, server gets": ("close 1000, then hangs up", "close 1001, then hangs up", "answers with the server's code"),
    "receive: close 1011, server gets": ("close 1000, then hangs up", "close 1011, then hangs up", "answers with the server's code"),
    "receive: close 4000, server gets": ("close 1000, then hangs up", "close 4000, then hangs up", "answers with the server's code"),
    "receive: half a frame, Disconnected": ("5005 ms", "18004 ms", "left to the heartbeat; the original's loop() was blocked for these 5 s"),
    "receive: longest loop() meanwhile": ("3000 ms", "short", "loop() does not wait for the rest of a frame"),
    "send: binary of 1093": ("arrives, 1 packets, shortest length form", "arrives, 2 packets, shortest length form", "the send buffer holds 1092 bytes; net.cpp sends at most 1025"),
    "send: binary of 15360": ("arrives, 13 packets, shortest length form", "arrives, 17 packets, shortest length form", "the same"),
    "send: phone stops reading, the send that fails takes": ("10010 ms", "5001 ms", "kSendTimeoutMs; stays below the 15 s of the watchdog"),
    "send: phone stops reading, handler told": ("nothing", "Disconnected", "the original went on with half a frame sent, which no server could read"),
}


def load(name):
    found = {}
    for line in open(name, encoding="utf-8", errors="replace"):
        if " = " in line:
            key, value = line.rstrip("\n").split(" = ", 1)
            if key in found:
                sys.exit(f"compare.py: '{key}' twice in {name}")
            found[key] = value
    return found


def same(a, b):
    x, y = (re.fullmatch(r"(-?\d+) ms", v or "") for v in (a, b))
    return abs(int(x[1]) - int(y[1])) <= TOLERANCE if x and y else a == b


original, new = load(sys.argv[1]), load(sys.argv[2])
bad = 0
for key in {**new, **original}:
    a, b = original.get(key), new.get(key)
    want = EXPECTED.get(key)
    if want is None:
        ok = same(a, b)
        why = "not explained"
    else:
        ok = same(a, want[0]) and same(b, want[1])
        why = "the table says " + repr(want[:2])
    if not ok:
        bad += 1
        print(f"  FAILED {key}\n      original: {a}\n      new:      {b}\n      {why}")
for key in EXPECTED:
    if key not in original and key not in new:
        bad += 1
        print(f"  FAILED '{key}' is in the table but was not observed")
total = len({**new, **original})
if len(new) < 100:
    bad += 1
    print("  FAILED compare.cpp did not get to the end")
print(f"compare.py: {total} observations of both clients, {total - len(EXPECTED)} the same (times within {TOLERANCE} ms), "
      f"{len(EXPECTED)} differ as explained, {bad} failed")
sys.exit(1 if bad else 0)
