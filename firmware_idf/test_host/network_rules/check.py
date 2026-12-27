#!/usr/bin/env python3
"""Runs the worlds in both firmwares, compares the two records and checks the rules.

    check.py <build dir>                           everything (what run.sh does)
    check.py <build dir> show <name> [t1 t2 [W]]   one world, both records side by side; <name> = (part of) a name
                                                   in worlds.py, or calm:17 / storm:403 for a random one; W = kinds
    WORLDS=1000 check.py ...                       more random worlds of each sort (default 160)
    STRICT=1 check.py ...                          the known, not yet repaired bugs count as failures, too

A record has one line per event: "<seconds> <kind> <text>". Kinds: W Wi-Fi radio, A message to the app, S state
seen by the app, U the user, T TCP, D discovery, P phone, N flash written, F flash at the end, E end, M mark,
X broken rule (watchdog, socket misuse, damaged frame, ...).
"""
import json, os, re, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor

import worlds

# Bugs this test found that are not repaired yet. A world marked with one of these names may fail. Remove the line when
# it is repaired: from then on such a world must not fail any more.
KNOWN = {
    "deleted network in use": "on a network that was deleted and has no phone, the keychain stays for ever",
    "choice away": "while the chosen network is away, it stays on a network without a phone and never tries another one",
    "third network": "with the phone on the third strongest network, only the two strongest are tried, for ever",
    "wrong password first": "a stronger network with a wrong password keeps all others from being tried, for ever",
    "hidden network": "a hidden network is never tried while another saved one is visible",
    "slow name lookup": "looking up a server name takes 21 s if three DNS servers are silent; the watchdog allows 15 s: restart",
}
WORKERS = 4


# ---------------------------------------------------------------- running and reading
class Log:
    def __init__(self, path):
        self.path = path
        self.lines = []
        with open(path, errors="replace") as f:
            for l in f:
                t, k, x = l.rstrip("\n").split(" ", 2)
                self.lines.append((float(t), k, x))

    def all(self, kinds, pattern="", t1=0, t2=1e12):
        r = re.compile(pattern)
        return [(t, x) for t, k, x in self.lines if k in kinds and t1 <= t <= t2 and r.search(x)]


def run(build, name, text, programs=("old", "new")):
    d = os.path.join(build, "runs")
    os.makedirs(d, exist_ok=True)
    base = os.path.join(d, re.sub(r"\W+", "_", name))
    with open(base + ".txt", "w") as f:
        f.write(text)
    logs = {}
    for p in programs:
        out = "%s.%s.log" % (base, p)
        program = os.path.join(build, {"old": "old_net", "new": "new_net", "asan": "new_net_asan"}[p])
        r = subprocess.run([program, base + ".txt", out], stderr=subprocess.PIPE, text=True, errors="replace",
                           env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0", UBSAN_OPTIONS="print_stacktrace=1"))
        if r.returncode or r.stderr:
            raise SystemExit("FAIL: '%s' in %s ended with exit code %d\n%s" % (name, program, r.returncode, r.stderr[:5000]))
        logs[p] = Log(out)
    return logs


def show(logs, kinds, t1, t2, width=95):
    a, b = ([l for l in logs[p].lines if l[1] in kinds and t1 <= l[0] <= t2 and
             not re.match(r"(WELCOME|LANG:|NAME:|MODE:|NP:)", l[2])] for p in ("old", "new"))
    print("%-*s | %s" % (width, "OLD", "NEW"))
    i = j = 0
    while i < len(a) or j < len(b):
        l = r = None
        if j == len(b) or (i < len(a) and a[i][0] <= b[j][0]): l = a[i]
        if i == len(a) or (j < len(b) and b[j][0] <= a[i][0]): r = b[j]
        i += l is not None
        j += r is not None
        s = [("%9.3f %s %s" % e)[:width] if e else "" for e in (l, r)]
        print("%-*s | %s" % (width, s[0], s[1]))


# ---------------------------------------------------------------- comparing the two firmwares
def collapse(seq):
    out = []
    for s in seq:
        if not out or out[-1] != s: out.append(s)
    return out


def aspects(log):
    """What a user or the phone can notice, one list per aspect (without times)."""
    app = [x for t, k, x in log.lines if k == "A"]
    phone, seen = {}, set()
    for t, k, x in log.lines:
        m = re.match(r"(\w+)#\d+ < (.*)", x) if k == "P" else None     # (of the STAT, only the first of a connection is here)
        if not m: continue
        text = re.sub(r',"reset":.*', "}", m[2]) if m[2].startswith("HELLO") else m[2]           # new fields at the end
        text = re.sub(r'"up":\d+', '"up":n', text)
        info = re.match(r'(WIFI:INFO \{)"seen":(\{.*?\}),(.*)', text)
        if info:                                    # empty when the driver rejoined by itself, without a scan
            if info[2] != "{}": seen.add(info[2])
            text = info[1] + info[3]
        phone.setdefault(m[1], []).append(text)
    r = {
        "order": [x for x in app if not re.match("@FOUND|@WIFI:(TRY|FAIL|0)", x)],
        "links": [x for x in app if x.startswith("@LINK")],
        "networks": [x for x in app if x.startswith("@WIFI:1")],
        "tries": collapse([x for x in app if x.startswith("@WIFI:TRY")]),
        "failures": [x for x in app if x.startswith("@WIFI:FAIL")],
        "switches": [x for x in app if re.match(r"@WIFI:(SWITCH|USE)", x)],
        "answers": [x for x in app if x.startswith("@NET")],
        "found": [x for x in app if x == "@FOUND"],
        "messages": [x for x in app if not x.startswith("@")],
        "refusals": [x for t, x in log.all("U", "-> (refused|0)")],
        "art": [x for t, x in log.all("S", "^art")],
        "mirror": [x for t, x in log.all("S", "^mirror")],
        "saved networks": [x for t, x in log.all("S", "^saved")],
        "choice": [x for t, x in log.all("S", "^choice")],
        "flash": [x for t, x in log.all("F")],
        "seen by the scans": sorted(seen),
        "end": [re.sub(" sockets.*", "", x) for t, x in log.all("E", "^wifi")],
    }
    for p in phone: r["to " + p] = collapse(phone[p])
    return r


def compare(logs):
    a, b = aspects(logs["old"]), aspects(logs["new"])
    scans = set(a.pop("seen by the scans")), set(b.pop("seen by the scans"))
    r = {k: (a.get(k, []), b.get(k, [])) for k in sorted(set(a) | set(b)) if a.get(k, []) != b.get(k, [])}
    if not (scans[0] <= scans[1] or scans[1] <= scans[0]): r["seen by the scans"] = scans       # one may have scanned more often
    return r


# ---------------------------------------------------------------- rules for the new firmware
def link_times(log):
    """[[up, down], ...] of the phone link; down = None at the end."""
    r = []
    for t, x in log.all("S", "^link "):
        if x == "link 1": r.append([t, None])
        elif r: r[-1][1] = t
    return r


def rules(log):
    """What must hold in every world: the times promised in net.cpp, order of messages, nothing broken."""
    bad = ["%.3f %s" % l for l in log.all("X")]
    link, since, probe, asked, told, hello = False, -99, -99, -99, 0, {}
    for t, k, x in log.lines:
        if k == "A" and x in ("@LINK:1", "@LINK:0"):
            if link == (x == "@LINK:1"): bad.append("%.3f %s twice" % (t, x))
            link = x == "@LINK:1"
            since = t
        elif k == "A" and x.startswith("@WIFI:1"): since = t
        elif k == "A" and x.startswith("@WIFI:USE") or k == "U" and re.match("use|next|rescan", x): asked = t
        elif k == "A" and x.startswith("@WIFI:SWITCH"):
            if link or t - since < 29.8: bad.append("%.3f %s after only %.1f s without a phone" % (t, x, t - since))
        elif k == "D" and x.startswith("ask"):
            if link or t - since < 3.8: bad.append("%.3f looks for the phone after only %.1f s" % (t, t - since))
            if t - probe < 2.9: bad.append("%.3f looks for the phone %.1f s after the last time" % (t, t - probe))
            probe = t
        elif k == "A" and x == "@FOUND" or k == "U" and x.startswith("server"): told = t
        elif k == "S" and x.startswith("host ") and t - told > .1:       # gateway and last server in turn
            if link or t - since < 8.8: bad.append("%.3f calls %s after only %.1f s" % (t, x, t - since))
        elif k == "W" and x.endswith("was joined") and link and t - asked > 4 and not log.all("UA", "^(shut|@WIFI:USE)", t, t + 3):
            bad.append("%.3f %s, although the phone is there and nobody asked" % (t, x))
        elif k == "P":
            m = re.match(r"(\w+#\d+) (open|< (\S+))", x)
            j = re.search(r"< (HELLO|STAT|WIFI:INFO|WIFI:NETS) (.*)", x)
            if j:
                try: json.loads(j[2])
                except ValueError: bad.append("%.3f not JSON: %s" % (t, j[2]))
            if m and m[2] == "open": hello[m[1]] = ["HELLO", "STAT", "WIFI:INFO"]
            elif m and hello.get(m[1]):
                if m[3] != hello[m[1]].pop(0): bad.append("%.3f %s: not the usual greeting" % (t, x[:60]))
    m = log.all("E", "sockets")
    if not m or int(m[0][1].split("sockets ")[1]) > 2: bad.append("too many open sockets at the end: %s" % m)
    return bad


def back(log, t):
    """When the link was there again after t, and for good before something else happens: seconds, or None."""
    for u, d in link_times(log):
        if d is None or d > t: return max(0, u - t)
    return None


def expected(w, log):
    """The expectations of one hand-written world."""
    bad = []
    lt = link_times(log)
    end = log.lines[-1][0]
    happens = [float(m) for m in re.findall(r"^at ([\d.]+)", w.text, re.M)] + [end]
    for t, within in w.up:
        at = t + within
        till = min(h for h in happens if h >= at)
        if not any(u <= at and (d is None or d >= till) for u, d in lt):
            bad.append("no link from %g to %g s; it was up %s" % (at, till, " ".join("%.1f-%s" % (u, "%.1f" % d if d else "") for u, d in lt) or "never"))
    if w.end_up and not (lt and lt[-1][1] is None): bad.append("no link at the end")
    for what, must in ((w.want, True), (w.never, False)):
        for s in what:
            m = re.match(r"([\d.]+)-([\d.]+) (\[\w+\]|\w) (.*)", s)
            hits = log.all(m[3], m[4], float(m[1]) - .0005, float(m[2]) + .0005)
            if bool(hits) != must: bad.append(("missing: %s" % s) if must else ("not allowed: %s: %.3f %s" % ((s,) + hits[0])))
    return bad


# ---------------------------------------------------------------- the hand-written worlds
def hand_written(build, pool):
    def one(w):
        logs = run(build, w.name, w.text, ("old", "asan"))
        logs["new"] = logs.pop("asan")
        bad = rules(logs["new"]) + expected(w, logs["new"])
        if w.known:
            if bad: bad[0] += " (%s)" % ("the same in the old firmware" if rules(logs["old"]) + expected(w, logs["old"]) else "ONLY IN THE NEW FIRMWARE")
        elif w.asis:
            lost = [t for t, x in logs["old"].all("A", "^@LINK:0")]
            if not any(logs["old"].all("AD", "^(ask|@WIFI:SWITCH)", t - .1, t + .5) for t in lost):
                bad.append("the old firmware's time-stamp bug did not show up")
        else:
            lost = {p: sum(int(x.split("refused ")[1]) for t, x in logs[p].all("U", "^chunks")) for p in logs}
            if lost["new"] > lost["old"] + 5: bad.append("%d audio chunks lost, in the old firmware %d" % (lost["new"], lost["old"]))
            for t, within in w.up if "time" not in w.differ else ():
                a, b = back(logs["old"], t), back(logs["new"], t)
                if a is None or b is None: continue
                slower.append(b - a)
                if b > a + 10: bad.append("the link took %.1f s from %g s on, in the old firmware %.1f s" % (b, t, a))
            for k, (a, b) in compare(logs).items():
                if k not in w.differ: bad.append("%s differ: old %s | new %s" % (k, str(a)[:700], str(b)[:700]))
        return w, bad

    failed, known, repaired, slower = [], {}, [], []
    for w, bad in pool.map(one, worlds.WORLDS):
        if bad and w.known in KNOWN: known.setdefault(w.known, []).append((w, bad))
        elif bad: failed.append((w, bad))
        elif w.known: repaired.append(w)
    print("%d hand-written worlds: %d as they should be" % (len(worlds.WORLDS), len(worlds.WORLDS) - len(failed) - sum(map(len, known.values()))))
    slower.sort()
    print("  link back after an event, compared with the old firmware: %+.1f s in the median, from %+.1f to %+.1f s (%d events)" % (
        slower[len(slower) // 2], slower[0], slower[-1], len(slower)))
    for w, bad in failed: print("  FAIL %s\n       %s" % (w.name, "\n       ".join(bad[:8])))
    for f in known:
        print("  known problem %s: %s" % (f, KNOWN[f]))
        for w, bad in known[f]: print("       %s: %s" % (w.name, bad[0][:300]))
    for w in repaired: print("  repaired %s: %s" % (w.known, w.name))
    return len(failed), set(known)


# ---------------------------------------------------------------- random worlds
def why_down(f, log):
    """Why the keychain has no phone at the end of a random world: "" = no reason, it should have one."""
    here = re.search(r"network (.*) host", log.all("E", "network")[0][1])[1]
    phone, near, rssi = f["phone"], f["in range"], f["rssi"]
    visible = [n for n in near if n not in f["hidden"]]
    choice = f["choice"] if f["choice"] in f["saved"] else ""
    if choice in near and choice != phone: return "by design: on the chosen network, the phone is on another one"
    if not f["findable"]: return "by design: nobody can know this phone's address"
    if phone in f["hidden"] and len(near) > 1: return "hidden network"
    if here not in f["saved"]: return "deleted network in use"
    if choice and choice not in near: return "choice away"
    if any(n in f["wrong"] and rssi[n] >= rssi[phone] for n in visible): return "wrong password first"
    if sum(rssi[n] >= rssi[phone] for n in visible if n != phone) >= 2: return "third network"
    return ""


def random_worlds(build, pool, count, storm):
    kind = "storm" if storm else "calm"

    def one(i):
        text, f = worlds.random_world(i, storm)
        logs = run(build, "%s_%d" % (kind, i), text, ("old", "new") + (("asan",) if i % 8 == 0 else ()))
        return i, f, logs

    up, only, without, late = ({"old": 0, "new": 0} for _ in range(4))
    why, failed, hours, unlike = {}, [], 0, []
    for i, f, logs in pool.map(one, range(count)):
        name = "%s:%d" % (kind, i)
        hours += f["end"] / 3600
        for b in rules(logs["new"]): failed.append("%s: %s" % (name, b))
        if "asan" in logs and open(logs["asan"].path).read() != open(logs["new"].path).read():
            failed.append("%s: the program with sanitizers behaves differently" % name)
        state = {}
        for p in ("old", "new"):
            lt = link_times(logs[p])
            state[p] = bool(lt) and lt[-1][1] is None
            up[p] += state[p]
            without[p] += (f["end"] - sum((d or f["end"]) - u for u, d in lt)) / 3600
            reason = why_down(f, logs[p])
            took = lt[-1][0] - f["quiet since"] if state[p] else 0
            if not reason: late[p] = max(late[p], took)
            if p == "old": continue
            if not state[p]:
                why[reason] = why.get(reason, 0) + 1
                if not reason: failed.append("%s: no link at the end, for no known reason (%s)" % (name, f))
            elif not reason and took > 90: failed.append("%s: the link took %.0f s" % (name, took))
        if state["old"] != state["new"]: only["new" if state["old"] else "old"] += 1
        elif state["new"]:
            for k, (a, b) in compare(logs).items():
                if k in ("flash", "end"): unlike.append("%s: %s differs: old %s, new %s" % (name, k, a, b))
    if only["new"] - only["old"] > 3 + count // 100:
        failed.append("%s: only the new firmware has no phone in %d worlds, only the old one in %d" % (kind, only["new"], only["old"]))
    print("%d random worlds, %s: %.0f hours" % (count, "something every few seconds" if storm else "something every 3 minutes", hours))
    print("  phone linked at the end: old %d, new %d (only one of them: %d / %d)" % (up["old"], up["new"], only["old"], only["new"]))
    print("  without a link: old %.1f h, new %.1f h; longest search where a phone can be found: old %.0f s, new %.0f s" % (
        without["old"], without["new"], late["old"], late["new"]))
    print("  other settings or another state at the end: %d" % len(unlike))
    for u in unlike[:6]: print("    " + u[:400])
    for r in sorted(why): print("  %3d without a phone: %s" % (why[r], "%s: %s" % (r, KNOWN[r]) if r in KNOWN else r or "NO REASON"))
    for b in failed[:20]: print("  FAIL " + b)
    if len(failed) > 20: print("  ... and %d more" % (len(failed) - 20))
    return len(failed), {r for r in why if r in KNOWN}


def main():
    build = os.path.abspath(sys.argv[1])
    if len(sys.argv) > 3 and sys.argv[2] == "show":
        name = sys.argv[3]
        m = re.match(r"(calm|storm):(\d+)$", name)
        if m: text = worlds.random_world(int(m[2]), m[1] == "storm")[0]
        else: name, text = next((w.name, w.text) for w in worlds.WORLDS if name in w.name)
        t1, t2 = (float(sys.argv[4]), float(sys.argv[5])) if len(sys.argv) > 5 else (0, 1e9)
        print(name + "\n" + text)
        logs = run(build, name, text)
        show(logs, sys.argv[6] if len(sys.argv) > 6 else "WAUTDPXM", t1, t2)
        for p in logs: print(p, "breaks:", rules(logs[p]))
        for k, (a, b) in compare(logs).items(): print("differs: %s\n  old %s\n  new %s" % (k, a, b))
        return 0
    count = int(os.environ.get("WORLDS", 160))
    with ThreadPoolExecutor(WORKERS) as pool:
        t0 = time.time()
        failed, known = hand_written(build, pool)
        for storm in (False, True):
            f, k = random_worlds(build, pool, count, storm)
            failed += f
            known |= k
        print("ran for %.0f s" % (time.time() - t0))
    if failed: print("FAIL: %d unexpected results" % failed)
    if known: print("known, not repaired: %s" % ", ".join(k for k in KNOWN if k in known))
    return 1 if failed or (known and os.environ.get("STRICT")) else 0


if __name__ == "__main__":
    sys.exit(main())
