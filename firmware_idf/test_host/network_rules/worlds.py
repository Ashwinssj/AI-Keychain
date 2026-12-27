"""The worlds the network code is tested in: what is around the keychain, what happens, and what the new
firmware has to do. check.py runs them.

    ap <name> pass=.. rssi=.. ch=.. net=.. gw=.. me=..   a Wi-Fi network; hidden, open, off/on, miss=2 (scans that
                                                         don't list it), join= dhcp= (ms), wrong= (reason), fail= times=
    phone <name> net=.. ip=..                            a phone with the app: off/on, kill (app ends), server=listen/
                                                         refuse/ignore/hang, quiet (silence, nobody notices), close,
                                                         reset, answers=0 (no discovery), slow=, use=, say, bin, long=
    nvs nn=#2 s0=.. p0=.. host=..                        saved in flash; "defaults" = config.h
    kick 4                                               the router throws the keychain out (reason)
    app use/next/add/remove/rescan/server/say/burst/rec/frames/shutdown ...         the user and the main loop
    at <seconds> <any of these>, end <seconds>           set <option>=..: see sim/world.cpp

A test names what the new firmware must do: "up" = (from, s): the phone link is up s seconds after that moment and
stays up until the next one; "want" / "never" = "<t1>-<t2> <kind> <regex>" in the record (kinds: see check.py).
Everything the old firmware did has to be the same, except the aspects in "differ". "known" = a bug of the old
firmware, so nothing is compared with it. The new one may fail, too, for as long as the bug is in the list KNOWN in
check.py; "repaired" in the report = it doesn't.
"""
import random

HOME = "ap home pass=homepass rssi=-50 ch=6 net=192.168.1 gw=1 me=57\n"
HOT = "ap hot pass=hotpass12 rssi=-65 ch=11 net=10.0.7 gw=1 me=20\n"
GUEST = "ap guest pass=guestpass rssi=-60 ch=1 net=10.0.0 gw=1 me=33\n"
PHONE = "phone p1 net=home ip=192.168.1.20\n"
HOTPHONE = "phone p2 net=hot ip=10.0.7.1\n"
ONE = "nvs nn=#1 s0=home p0=homepass host=192.168.1.20\n"
TWO = "nvs nn=#2 s0=home p0=homepass s1=hot p1=hotpass12 host=192.168.1.20\n"
THREE = "nvs nn=#3 s0=home p0=homepass s1=guest p1=guestpass s2=hot p2=hotpass12 host=192.168.1.20\n"


def but(line, more):
    """the same network or phone with something different"""
    return line.rstrip("\n") + " " + more + "\n"


class World:
    def __init__(self, name, text, up=(), want=(), never=(), differ=(), known="", asis=False, end_up=True):
        self.name, self.text, self.up, self.want, self.never = name, text, up, want, never
        self.differ, self.known, self.asis, self.end_up = differ, known, asis, end_up


WORLDS = []


def world(*a, **k): WORLDS.append(World(*a, **k))


# ================================================================ switching on
world("normal start", HOME + PHONE + ONE + "end 60", up=[(0, 4.5)],
      want=["1-3 A ^@WIFI:TRY home", "3-4.5 A ^@WIFI:1 home", "3-4.5 A ^@LINK:1"])
world("first start with an empty flash", HOME + HOT + PHONE +
      "defaults DEFAULT_WIFI_SSID=home DEFAULT_WIFI_PASS=homepass DEFAULT_HOTSPOT_SSID=hot DEFAULT_HOTSPOT_PASS=hotpass12 DEFAULT_SERVER_HOST=192.168.1.99\nend 60",
      up=[(0, 12)], want=["60-60 F ^nn = 2", "60-60 F ^s0 = home", "60-60 F ^s1 = hot", "60-60 F ^host = 192.168.1.20"])
world("settings of firmware 2.0", HOME + PHONE + "nvs ssid=home pass=homepass host=192.168.1.20\n" +
      "defaults DEFAULT_WIFI_SSID=other DEFAULT_WIFI_PASS=otherpass DEFAULT_HOTSPOT_SSID=hot DEFAULT_HOTSPOT_PASS=hotpass12\nend 60",
      up=[(0, 4.5)], want=["60-60 F ^s0 = home"], never=["0-60 F other"])
world("wrong password, then the right one from the app", HOME.replace("homepass", "newpass12") + PHONE + ONE +
      "at 40 app add home newpass12\nend 80", up=[(40, 6)], want=["3-12 A ^@WIFI:FAIL home: wrong password"])
world("no network, then there is one", but(HOME, "off") + PHONE + ONE + "at 40 ap home on\nend 80", up=[(40, 13)])
world("hidden network", but(HOME, "hidden") + PHONE + ONE + "end 60", up=[(0, 7)])
world("the scan misses the network", but(HOME, "miss=1") + PHONE + ONE + "end 60", up=[(0, 7)])
world("the scan misses the network twice", but(HOME, "miss=2") + PHONE + ONE + "end 60", up=[(0, 7)])
world("the scan misses the better network", but(HOME, "miss=1") + HOT + PHONE + TWO + "end 90", up=[(0, 45)])
world("the router gives no address for a minute", but(HOME, "dhcp=-1") + PHONE + ONE + "at 60 ap home dhcp=700\nend 100", up=[(60, 13)])
world("the router takes 4 s for an address", but(HOME, "dhcp=4000") + PHONE + ONE + "end 60", up=[(0, 8.5)])
world("the radio does not start three times", "set radiofails=3\n" + HOME + PHONE + ONE + "end 60", up=[(0, 15)],
      differ=["time"])                                       # the old one tried again at once, the new one every 3 s
world("five saved networks, three there", HOME + HOT + GUEST + PHONE +
      "nvs nn=#5 s0=work p0=workpass1 s1=hot p1=hotpass12 s2=cafe p2=cafepass1 s3=home p3=homepass s4=guest p4=guestpass host=192.168.1.20\nend 60", up=[(0, 5)])
world("the saved address is an old one", HOME + PHONE + ONE.replace("1.20", "1.99") + "end 60", up=[(0, 10)], want=["6-9 D ^ask"])
world("hotspot of the phone, no discovery", HOT + "phone p1 net=hot ip=10.0.7.1 answers=0\nnvs nn=#1 s0=hot p0=hotpass12 host=192.168.1.20\nend 60", up=[(0, 20)])
world("two phones answer", HOME + PHONE + "phone p2 net=home ip=192.168.1.21 answerms=5\n" + ONE.replace("1.20", "1.99") + "end 60", up=[(0, 10)],
      want=["7-9 T ^open 192.168.1.20"], differ=["found", "to p1", "to p2", "flash", "messages", "end"])   # the old one took the last answer
world("two phones answer, the first refuses", HOME + but(PHONE, "server=refuse") + "phone p2 net=home ip=192.168.1.21 answerms=6\n" +
      ONE.replace("1.20", "1.99") + "end 60", up=[(0, 20)], differ=["found"])

# ================================================================ the phone goes away and comes back
KILL = "at 20 phone p1 kill\nat %g phone p1 server=listen\n"
world("phone link lost for 1 s", HOME + PHONE + ONE + KILL % 21 + "end 60", up=[(0, 4.5), (21, 2.5)], never=["20-60 A ^@WIFI", "20-60 D ."])
world("phone link lost for 20 s", HOME + PHONE + ONE + KILL % 40 + "end 80", up=[(0, 4.5), (40, 3)], never=["20-80 A ^@WIFI", "20-23.9 D ^ask"],
      want=["23.9-24.2 D ^ask", "29-29.1 S ^host 192.168.1.1$"])
world("phone link lost for 60 s", HOME + PHONE + ONE + KILL % 80 + "end 120", up=[(80, 5)], never=["20-120 A ^@WIFI"])
world("phone link lost for 1 s, two networks", HOME + HOT + PHONE + TWO + KILL % 21 + "end 60", up=[(21, 2.5)], never=["20-60 A ^@WIFI", "20-60 D ."])
world("phone link lost for 20 s, two networks", HOME + HOT + PHONE + TWO + KILL % 40 + "end 100", up=[(40, 3)], never=["20-100 A ^@WIFI"])
world("phone link lost for 60 s, two networks", HOME + HOT + PHONE + TWO + KILL % 80 + "end 160", up=[(80, 45)],
      never=["20-49.9 A ^@WIFI"], want=["50-50.2 A ^@WIFI:SWITCH home", "52-57 A ^@WIFI:1 hot"])
world("phone silent for 20 s", HOME + PHONE + ONE + "at 20 phone p1 quiet\nat 40 phone p1 quiet=0\nend 100", up=[(40, 6)], never=["20-100 A ^@WIFI"])
world("phone silent for 60 s", HOME + PHONE + ONE + "at 20 phone p1 quiet\nat 80 phone p1 quiet=0\nend 130", up=[(80, 6)])
world("phone switched off for a minute", HOME + PHONE + ONE + "at 20 phone p1 off\nat 80 phone p1 on\nend 130", up=[(80, 6)])
world("phone restarts with a new address", HOME + PHONE + ONE + "at 20 phone p1 off\nat 30 phone p1 on ip=192.168.1.77\nend 80", up=[(30, 10)],
      want=["80-80 F ^host = 192.168.1.77"])
world("phone moves to its own hotspot", HOME + HOT + PHONE + TWO + "at 20 phone p1 off\nat 25 phone p1 on net=hot ip=10.0.7.1\nend 120", up=[(25, 55)])
world("leaving home and coming back", HOME + but(HOT, "off") + PHONE + TWO +
      "at 60 ap home off\nat 75 phone p1 off\nat 76 ap hot on\nat 76 phone p1 on net=hot ip=10.0.7.1\nat 200 phone p1 off\nat 200 ap hot off\n" +
      "at 200 ap home on\nat 205 phone p1 on net=home ip=192.168.1.20\nend 300", up=[(76, 20), (205, 25)], differ=["failures", "to p1"])   # which network is tried blindly
world("phone says goodbye", HOME + PHONE + ONE + "at 20 phone p1 close\nat 40 phone p1 reset\nend 80", up=[(20.1, 3), (40.1, 3)])
world("the app hangs for 40 s", HOME + but(PHONE, "server=hang") + ONE + "at 40 phone p1 server=listen\nend 80", up=[(40, 8)])
world("a firewall swallows the calls for 40 s", HOME + but(PHONE, "server=ignore") + ONE + "at 40 phone p1 server=listen\nend 80", up=[(40, 8)],
      differ=["found"])
world("the app is not running for 40 s", HOME + but(PHONE, "server=refuse") + ONE + "at 40 phone p1 server=listen\nend 80", up=[(40, 4)])

# The time-stamp bug of the old firmware, as it is on the device (closing a socket takes 1.2 ms there). The new
# one has to wait the 4 / 9 / 30 s. (All other worlds give the old firmware an instant close: then it waits, too.)
ASIS = "set closeus=1200\n"
world("as it is: phone link lost for 1 s", ASIS + HOME + PHONE + ONE + KILL % 21 + "end 60", asis=True, up=[(21, 2.5)], never=["20-60 A ^@WIFI", "20-60 D ."])
world("as it is: phone link lost for 1 s, two networks", ASIS + HOME + HOT + PHONE + TWO + KILL % 21 + "end 90", asis=True, up=[(21, 2.5)],
      never=["20-90 A ^@WIFI", "20-90 D ."])
world("as it is: phone link lost for 20 s, two networks", ASIS + HOME + HOT + PHONE + TWO + KILL % 40 + "end 120", asis=True, up=[(40, 3)],
      never=["20-120 A ^@WIFI", "20-23.9 D ^ask", "20-28.9 S ^host"], want=["23.9-24.2 D ^ask", "29-29.1 S ^host 192.168.1.1$"])

# ================================================================ the Wi-Fi goes away and comes back
world("router restarts", HOME + PHONE + ONE + "at 20 ap home off\nat 60 ap home on\nend 100", up=[(60, 13)], want=["26-26.2 W ^lost home 200"])
world("signal gone for 30 s", HOME + PHONE + ONE + "at 20 ap home rssi=-95\nat 50 ap home rssi=-70\nend 90", up=[(50, 13)])
world("thrown out by the router", HOME + PHONE + ONE + "at 20 kick 4\nat 40 kick 2\nat 60 kick 15\nend 90", up=[(20, 6), (40, 6), (60, 6)])
world("thrown out by the router, two networks", HOME + HOT + PHONE + TWO + "at 20 kick 4\nat 40 kick 7\nend 90", up=[(20, 6), (40, 6)])
world("the driver rejoins by itself", HOME + PHONE + ONE + "at 20 kick 4\nend 60", up=[(20, 3)], known="rejoin called off")
world("the driver rejoins by itself, slow router", but(HOME, "dhcp=1200") + PHONE + ONE + "at 20 kick 4\nend 60", up=[(20, 3.5)], known="rejoin called off")
world("the chosen network is lost during a background scan", HOME + GUEST + but(HOT, "off") + PHONE + "phone p2 net=guest ip=10.0.0.9\n" + THREE +
      "at 10 app use hot\nat 61 kick 4\nat 61 ap home off\nend 120", up=[(61, 25)], differ=["tries", "failures", "to p1", "to p2"])

# ================================================================ the user picks a network
BLIND = ["failures", "to p2"]                                # the new one also tells that the blind try found nothing
world("the choice goes away and comes back", HOME + HOT + PHONE + HOTPHONE + TWO + "at 20 app use home\nat 60 ap home off\nat 150 ap home on\nend 300",
      up=[(60, 30), (150, 75)], want=["150-215 A ^@WIFI:USE home", "150-220 A ^@WIFI:1 home"], differ=BLIND)
world("the choice comes back during a recording", HOME + HOT + PHONE + HOTPHONE + TWO +
      "at 20 app use home\nat 60 ap home off\nat 100 app rec\nat 110 ap home on\nat 220 app rec off\nend 330", up=[(60, 30), (220, 75)],
      never=["100-220 A ^@(WIFI|LINK)"], want=["220-222 P audio recorded: 7500 chunks", "220-290 A ^@WIFI:1 home"], differ=BLIND)
world("the choice is not there at first", but(HOME, "off") + HOT + PHONE + HOTPHONE + TWO + "at 20 app use home\nat 150 ap home on\nend 300",
      up=[(20, 20), (150, 75)], want=["150-220 A ^@WIFI:1 home"], differ=BLIND)
world("the password of the choice was changed", HOME + HOT + PHONE + HOTPHONE + TWO +
      "at 10 app use home\nat 20 ap home pass=changed12\nat 20 kick 2\nat 60 app use hot\nend 100", up=[(60, 12)],
      want=["20-35 A ^@WIFI:FAIL home: wrong password"], never=["20-60 A ^@WIFI:1"])
world("the choice, phone away for 100 s", HOME + HOT + PHONE + TWO + "at 20 app use home\nat 60 phone p1 off\nat 160 phone p1 on\nend 220",
      up=[(160, 7)], never=["20-220 A ^@WIFI:(SWITCH|TRY)"], differ=["found"])
world("next, next, next", HOME + HOT + PHONE + HOTPHONE + TWO + "at 20 app next\nat 40 app next\nat 60 app next\nend 100", up=[(20.1, 1), (40, 10), (60, 9)],
      want=["20-20.1 A ^@WIFI:USE home", "40-40.1 A ^@WIFI:USE hot", "60-60.1 A ^@WIFI:USE Auto"], known="double join")
world("next, next, next, quickly", HOME + HOT + PHONE + HOTPHONE + TWO + "at 20 app next\nat 20.5 app next\nat 22 app next\nend 100", up=[(22, 12)],
      want=["100-100 E network home"])
world("picked in the phone app", HOME + HOT + PHONE + HOTPHONE + TWO + "at 20 phone p1 use=hot\nend 100", up=[(20, 10)], want=["100-100 E network hot"], known="double join")
world("picked in the phone app, the message gets lost", HOME + HOT + PHONE + HOTPHONE + TWO +
      "at 20 phone p1 quiet\nat 21 phone p1 use=hot\nat 25 phone p1 quiet=0\nend 100", up=[(25, 13)], want=["100-100 E network hot"], known="double join")
world("an unknown choice", HOME + HOT + PHONE + HOTPHONE + TWO + 'at 20 app use nowhere\nat 25 phone p1 say "WIFI:USE:nowhere"\nend 50', up=[(0, 4.5)],
      want=["20-20.1 A ^@NET:FAIL", "25-25.1 A ^@NET:FAIL"], never=["20-50 A ^@(WIFI|LINK)"])
world("the choice is deleted", HOME + HOT + PHONE + HOTPHONE + TWO + "at 20 app use hot\nat 40 app remove hot\nat 50 app rescan\nend 300",
      up=[(50, 9)], never=["62-300 A ^@"], known="deleted choice")
world("scan again, slow router", but(HOME, "dhcp=1500") + PHONE + ONE + "at 20 app rescan\nend 60", up=[(20, 6)], known="double join")
world("the network in use is deleted, no phone there", HOME + HOT + PHONE + TWO +
      "at 20 phone p1 off\nat 75 app remove hot\nat 76 phone p1 on\nend 200", up=[(76, 45)], known="deleted network in use")
world("the choice is away, the phone on the weaker other network", but(HOME, "off") + GUEST + HOT + HOTPHONE + THREE +
      "at 10 app use home\nend 200", up=[(10, 70)], known="choice away")

# ================================================================ looking for the phone
world("the phone is on the second strongest network", HOME + HOT + HOTPHONE + TWO + "end 100", up=[(0, 48)])
world("the phone is on the third strongest network", HOME + GUEST + HOT + HOTPHONE + THREE + "end 200", up=[(0, 90)], known="third network")
world("the strongest network has a wrong password", HOME.replace("homepass", "changed12") + HOT + HOTPHONE + TWO + "end 200", up=[(0, 45)], known="wrong password first")

# ================================================================ power off
for at, what in ((1, "scanning"), (2.5, "looking for the network"), (3.5, "waiting for an address"), (3.795, "calling the phone"),
                 (3.83, "linked just now"), (20, "linked")):
    linked = at > 3.8
    world("power off while " + what, HOME + PHONE + ONE + "at %g app shutdown USER\nend %g" % (at, at + 20), end_up=False,
          want=["%g-%g U ^shut down in 0.[0-3]\\d* s, wifi 0 link 0 sockets 0" % (at, at + .4), "%g-%g W ^radio off" % (at, at + .4)] +
          (["%g-%g P < BYE:USER" % (at, at + .1)] if at >= 20 else []), never=["%g-%g [WTD] ." % (at + .4, at + 20)],
          differ=["to p1", "links", "tries", "networks", "messages", "end"] if at < 20 else [])
world("power off while the phone doesn't answer", HOME + but(PHONE, "server=ignore") + ONE + "at 8 app shutdown LOWBAT\nend 30", end_up=False,
      want=["8-8.4 U ^shut down in 0.[0-3]\\d* s, wifi 0 link 0 sockets 0"], never=["8.5-30 [WTD] ."])
world("power off without Wi-Fi", ONE + "at 12 app shutdown LOWBAT\nend 30", end_up=False,
      want=["12-12.6 U ^shut down in 0.[0-5]\\d* s, wifi 0 link 0 sockets 0"], never=["12.6-30 [WTD] ."])
world("power off with a dead radio", "set radiofails=99\n" + ONE + "at 10 app shutdown LOWBAT\nend 30", end_up=False,
      want=["10-12.5 U ^shut down in"], never=["12.6-30 [WTD] ."], differ=["tries", "end"])
world("power off while recording", HOME + but(PHONE, "slow=30") + ONE + "at 10 app rec\nat 20 app shutdown LOWBAT\nend 40", end_up=False,
      want=["20-21 U ^shut down in 0.\\d* s, wifi 0 link 0 sockets 0", "20-21 P < BYE:LOWBAT"], never=["21-40 [WTD] ."], differ=["to p1"])


# ================================================================ recording: one chunk every 16 ms
def rec(name, happens, end=80, **k):
    world("recording, " + name, HOME + PHONE + ONE + "at 10 app rec\n%sat %d app rec off\nend %d" % (happens, end - 10, end), **k)


rec("nothing happens", "", up=[(0, 4.5)], want=["69-71 P audio recorded: 3750 chunks, 1..3750, 0 missing, 0 out of order"], never=["10-80 A ^@"])
rec("the app restarts in 3 s", "at 20 phone p1 kill\nat 23 phone p1 server=listen\n", up=[(23, 3)], want=["23-26 P < REC:CONTINUE:NOTE"])
rec("the router throws us out", "at 20 kick 4\n", up=[(20, 6)], want=["20-26 P < REC:CONTINUE:NOTE"])
rec("the router restarts", "at 20 ap home off\nat 40 ap home on\n", 100, up=[(40, 13)], want=["40-54 P < REC:CONTINUE:NOTE"])
rec("the phone resets the connection", "at 20 phone p1 reset\n", up=[(20.1, 3)], want=["20-24 P < REC:CONTINUE:NOTE"])
rec("1 s of silence", "at 20 phone p1 quiet\nat 21 phone p1 quiet=0\n", up=[(0, 4.5)], never=["10-80 A ^@"])
rec("3 s of silence", "at 20 phone p1 quiet\nat 23 phone p1 quiet=0\n", up=[(0, 4.5)], never=["10-80 A ^@"])
rec("8 s of silence", "at 20 phone p1 quiet\nat 28 phone p1 quiet=0\n", up=[(28, 4)], differ=["links", "order", "to p1", "messages", "art"])
rec("30 s of silence", "at 20 phone p1 quiet\nat 50 phone p1 quiet=0\n", 100, up=[(50, 8)], differ=["links", "to p1", "messages", "art", "found"])
rec("a slow phone", "at 20 phone p1 slow=30\nat 40 phone p1 slow=0\n", up=[(0, 4.5)], never=["10-80 A ^@"])
rec("a very slow phone", "at 20 phone p1 slow=300\nat 40 phone p1 slow=0\n", up=[(40, 8)], differ=["links", "to p1", "messages", "art"])

# ================================================================ messages
world("40 messages at once from the phone", HOME + PHONE + ONE + "".join('at 10 phone p1 say "m%d"\n' % i for i in range(40)) + "end 20", up=[(0, 4.5)],
      want=["10-11 A ^m0$", "10-11 A ^m20$", "10-11 A ^m39$"])
world("paused and resumed while the network stalls", HOME + PHONE + ONE + "at 10 app rec\nat 20 phone p1 quiet\n" +
      "".join('at %s app say "%s"\n' % (t, m) for t, m in (
          (20.8, "EVT btn D6 down"), (20.8, "EVT btn D6 up 120ms"), (20.8, "REC:PAUSE"), (20.8, "EVT recording paused"),
          (22, "EVT btn D6 down"), (22, "EVT btn D6 up 110ms"), (22, "REC:RESUME"), (22, "EVT recording resumed"))) +
      "at 23.5 phone p1 quiet=0\nend 40", up=[(0, 4.5)], want=["23.5-26 P < REC:PAUSE", "23.5-26 P < REC:RESUME"], differ=["to p1", "refusals"])
world("eight presses while the network stalls", HOME + PHONE + ONE + "at 10 app rec\nat 20 phone p1 quiet\n" +
      "".join('at %s app say "EVT btn D6 down"\nat %s app say "%s"\nat %s app say "EVT recording"\n' % (t, t, m, t) for t, m in (
          (20.6, "REC:PAUSE"), (21, "REC:RESUME"), (21.4, "REC:PAUSE"), (21.8, "REC:RESUME"), (22.2, "REC:PAUSE"), (22.6, "REC:RESUME"),
          (23, "REC:PAUSE"), (23.4, "REC:END"))) + "at 24 phone p1 quiet=0\nend 40", up=[(0, 4.5)],
      want=["24-26 P < REC:PAUSE", "24-26 P < REC:RESUME", "24-26 P < REC:END"], differ=["to p1", "refusals"])
world("somebody watches the display while the link drops", HOME + PHONE + ONE +
      "at 10 phone p1 mirror=1\nat 10 app frames\nat 20 phone p1 kill\nat 22 phone p1 server=listen\nat 40 phone p1 mirror=0\nend 60",
      up=[(0, 4.5), (22, 3)], want=["20-20.1 S ^mirror 0", "22-25 S ^mirror 1", "40-40.1 S ^mirror 0", "20-20.1 P ^p1#1 over: .* 8\\d frames"])
world("battery and screen in STAT", HOME + PHONE + ONE + 'at 0.5 app battery 57 3.914\nat 1 app screen CHAT_REC\nat 20 app battery 0 3.4\nat 21 phone p1 close\nend 60',
      up=[(0, 4.5), (21.1, 3)], want=['3-5 P < STAT .*"screen":"CHAT_REC","mood":0,"bat":57,"vbat":3.91,', '21-25 P < STAT .*"bat":0,"vbat":3.40,'])
world("names with quotes and other alphabets", 'ap "say \\"hi\\" \\\\ é" pass=homepass net=192.168.1 me=57\n' + 'phone p1 net="say \\"hi\\" \\\\ é" ip=192.168.1.20\n' +
      'nvs nn=#1 "s0=say \\"hi\\" \\\\ é" p0=homepass host=192.168.1.20\nend 30', up=[(0, 4.5)])
world("messages both ways", HOME + PHONE + ONE + """at 10 phone p1 say "HEARD:hello"
at 11 phone p1 long=400
at 12 phone p1 long=5000
at 13 phone p1 long=15000
at 14 phone p1 bin 3 513
at 15 phone p1 bin 3 1
at 16 phone p1 bin 3 512
at 17 phone p1 bin 4 513
at 18 phone p1 bin 0 0
at 19 phone p1 mirror=1
at 19 app frames
at 25 phone p1 mirror=0
at 26 app say PING
at 27 app long 400
at 28 app long 516
at 29 app long 600
at 30 phone p1 say ""
at 31 phone p1 say "WIFI:"
at 32 phone p1 say "WIFI:X"
at 33 phone p1 say "MIRROR:"
at 34 phone p1 say "WIFI:LIST"
at 35 phone p1 say "WIFI:LISTX"
at 36 app burst 40
end 60""", up=[(0, 4.5)], want=["14-14.1 S ^art \\d+ cover", "15-15.1 S ^art \\d+ none", "19-19.1 S ^mirror 1", "25-25.1 S ^mirror 0", "26-26.2 A ^PONG",
                               "36-37 P < BURST:39", "13-13.2 A LONG.* 15005", "34-34.1 P < WIFI:NETS"], never=["16-18.9 S ^art"])
N32, N33, P63, P64 = "n" * 32, "n" * 33, "p" * 63, "p" * 64
world("network commands", HOME + PHONE + ONE + """at 10 phone p1 say "WIFI:ADD:hot\\thotpass12"
at 11 phone p1 say "WIFI:ADD:%s\\tpw123456"
at 12 phone p1 say "WIFI:ADD:%s\\tpw123456"
at 13 phone p1 say "WIFI:ADD:long1\\t%s"
at 14 phone p1 say "WIFI:ADD:long2\\t%s"
at 15 phone p1 say "WIFI:ADD:open"
at 16 phone p1 say "WIFI:ADD:"
at 17 phone p1 say "WIFI:ADD:\\tpw"
at 18 phone p1 say "WIFI:ADD:six\\tpw123456"
at 19 phone p1 say "WIFI:ADD:quote\\"back\\\\slash\\tpw123456"
at 20 phone p1 say "WIFI:DEL:nothere"
at 21 phone p1 say "WIFI:DEL:home"
at 22 phone p1 say "WIFI:DEL:hot"
at 23 phone p1 say "WIFI:DEL:%s"
at 24 phone p1 say "WIFI:DEL:long1"
at 25 phone p1 say "WIFI:DEL:quote\\"back\\\\slash"
at 26 phone p1 say "WIFI:DEL:home"
at 27 app remove home
at 28 app add home homepass
at 29 app add home homepass
at 30 app add "" pw
at 31 phone p1 say "WIFI:ADD:home\\thomepass\\textra"
at 32 app add home homepass
at 33 app next
at 34 app use ""
at 40 app server 192.168.1.20
at 45 app server 192.168.1.99
end 80""" % (N32, N33, P63, P64, N32), up=[(0, 4.5)], want=["12-12.1 A ^@NET:FAIL", "14-14.1 A ^@NET:FAIL", "16-16.1 A ^@NET:FAIL", "17-17.1 A ^@NET:FAIL",
                                                         '19-19.1 P WIFI:NETS .*"quote.\\"back', "26-28 U ^remove home -> 0"])

# ================================================================ the clock and names
for at, day in ((2 ** 31, "24.8"), (2 ** 32, "49.7")):       # millis() reaches the sign bit / starts again at 0
    c = "at 15 set clock=%d\n" % (at - 40000)
    world("after %s days: phone away for 60 s" % day, HOME + HOT + PHONE + TWO + c + KILL % 80 + "end 160", up=[(80, 45)],
          never=["16-49.9 A ^@WIFI"], want=["50-50.2 A ^@WIFI:SWITCH home", "23.9-24.2 D ^ask"])
    world("after %s days: router restarts" % day, HOME + PHONE + ONE + c + "at 20 ap home off\nat 60 ap home on\nend 100", up=[(60, 13)])
    world("after %s days: choice comes back" % day, HOME + HOT + PHONE + HOTPHONE + TWO + c +
          "at 16 app use home\nat 20 ap home off\nat 50 ap home on\nend 160", up=[(20, 29), (50, 75)], want=["160-160 E network home"], differ=BLIND)
NAMED = ONE.replace("192.168.1.20", "phone.local")
world("the server is a name", HOME + PHONE + NAMED + "dns phone.local 192.168.1.20\nend 60", up=[(0, 5)])
world("the server is a name, no answer for 7 s", HOME + PHONE + NAMED + "end 60", up=[(0, 25)], differ=["found"])
world("the server is a name, no answer for 21 s", "set dnsms=21000\n" + HOME + PHONE + NAMED + "end 90", up=[(0, 60)], known="slow name lookup", differ=["found"])


# ---------------------------------------------------------------- random worlds
class Net:
    def __init__(self, r, i):
        self.name = ["home", "hot", "guest", "work", "cafe"][i]
        self.pw = "pass%04d" % r.randrange(10000)
        self.saved = self.pw
        self.rssi = r.randrange(-88, -40)
        self.on = True
        self.ch = r.choice([1, 1, 6, 6, 11, 11, r.randrange(1, 14)])
        self.net = "10.%d.%d" % (i, r.randrange(1, 9))
        self.me = r.randrange(100, 250)
        self.dhcp = r.choice([300, 700, 700, 1500, 2500])
        self.join = r.choice([150, 250, 250, 600])
        self.hidden = False
        self.extra = ""

    def line(self):
        return "ap %s pass=%s rssi=%d ch=%d net=%s gw=1 me=%d dhcp=%d join=%d%s%s" % (
            self.name, self.pw, self.rssi, self.ch, self.net, self.me, self.dhcp, self.join, " hidden" if self.hidden else "", self.extra)


def random_world(seed, storm=False):
    """A random world and what is known about its end: (text, facts)."""
    r = random.Random(seed)
    nets = [Net(r, i) for i in range(r.choice([1, 2, 2, 3, 4, 5]))]
    for n in nets:
        if len(nets) > 1 and r.random() < .06: n.saved = "wrongpass"
        if r.random() < .05: n.hidden = True
        if r.random() < .1: n.extra += " miss=%d" % r.choice([1, 1, 2])
        n.extra += " wrong=%d" % r.choice([15, 15, 2, 204, 202])
        if r.random() < .2: n.on = False
    if not any(n.on and n.saved == n.pw for n in nets):
        nets[0].on, nets[0].saved = True, nets[0].pw
    good = [n for n in nets if n.on and n.saved == n.pw]
    out = ["set seed=%d stepms=10 appms=20 abortevent=%d connectscanevent=%d partialscan=%d" % (
        seed + 1, r.random() < .3, r.random() < .7, r.random() < .3)]
    for n in nets: out.append(n.line() + ("" if n.on else " off"))
    phone = {"net": r.choice(good), "ip": 0, "answers": r.random() < .9, "server": "listen", "on": True}
    phone["ip"] = r.choice([1, 20, 77])

    def ip(): return "%s.%d" % (phone["net"].net, phone["ip"])
    def phone_line(): return "phone p1 net=%s ip=%s answers=%d" % (phone["net"].name, ip(), phone["answers"])
    out.append(phone_line() + " down=%d" % r.choice([6, 12, 40]))
    saved = [n for n in nets]
    r.shuffle(saved)
    host = r.choice([ip(), ip(), "%s.%d" % (phone["net"].net, 99), "%s.20" % r.choice(nets).net])
    out.append("nvs nn=#%d host=%s %s" % (len(saved), host, " ".join("s%d=%s p%d=%s" % (i, n.name, i, n.saved) for i, n in enumerate(saved))))
    t = r.uniform(0, 12) if storm else 170
    choice = ""
    marks = []
    known = {host}                                # addresses the keychain can have tried
    gap = (lambda: r.expovariate(1 / 4)) if storm else (lambda: r.uniform(170, 190))

    def at(line, dt=0): out.append("at %.3f %s" % (t + dt, line))

    for _ in range(r.randrange(8, 25) if storm else r.randrange(1, 5)):
        marks.append(t)
        k = r.choice(["ap", "ap", "kick", "kill", "kill", "quiet", "off", "ip", "move", "rssi", "use", "auto", "rescan", "add", "del", "close", "rec", "server"])
        long = r.choice([.5, 2, 5, 12, 25, 33, 45, 70])
        n = r.choice(nets)
        if k == "ap":
            at("ap %s off" % n.name)
            if r.random() < .8 or n is phone["net"]: at("ap %s on" % n.name, long); t += long; n.on = True
            else: n.on = False
        elif k == "kick": at("kick %d" % r.choice([1, 2, 3, 4, 5, 6, 7, 15, 34, 200, 205]))
        elif k == "kill": at("phone p1 kill"); at("phone p1 server=listen", long); t += long
        elif k == "quiet": at("phone p1 quiet"); at("phone p1 quiet=0", long); t += long
        elif k == "off": at("phone p1 off"); at("phone p1 on", long); t += long
        elif k == "ip" and phone["answers"]:
            at("phone p1 off"); phone["ip"] = r.choice([1, 20, 21, 77]); at("phone p1 on ip=%s" % ip(), long); t += long
        elif k == "move" and phone["answers"]:
            phone["net"] = r.choice([m for m in saved if m.saved == m.pw] or [phone["net"]])
            if not phone["net"].on: at("ap %s on" % phone["net"].name, long); phone["net"].on = True
            at("phone p1 off"); at("phone p1 on net=%s ip=%s" % (phone["net"].name, ip()), long); t += long
        elif k == "rssi": n.rssi = r.randrange(-88, -40); at("ap %s rssi=%d" % (n.name, n.rssi))
        elif k == "use":
            at("app use %s" % n.name)
            if n in saved: choice = n.name
        elif k == "auto": choice = ""; at('app use ""')
        elif k == "rescan": at("app rescan")
        elif k == "add":
            n.saved = n.pw; at("app add %s %s" % (n.name, n.pw))
            if n not in saved: saved.append(n)
        elif k == "del" and len(saved) > 1 and n is not phone["net"] and n in saved:
            saved.remove(n); at("app remove %s" % n.name)
        elif k == "close": at("phone p1 " + r.choice(["close", "reset"]))
        elif k == "rec": at("app rec"); at("app rec off", 60); at("phone p1 " + r.choice(["close", "quiet", "reset"]), 20); at("phone p1 quiet=0", 20 + min(long, 30)); t += 60
        elif k == "server": at("app server %s" % ip()); known.add(ip())
        t += gap()
    if storm: t += 20
    end = t + 200
    out.append("end %.3f" % end)
    facts = {"last": marks[-1] if marks else 0, "quiet since": t - (0 if storm else 170), "end": end, "phone": phone["net"].name,
             "findable": phone["answers"] or phone["ip"] == 1 or ip() in known, "choice": choice, "saved": [n.name for n in saved],
             "in range": [n.name for n in nets if n.on and n in saved],
             "wrong": [n.name for n in nets if n.on and n in saved and n.saved != n.pw],
             "hidden": [n.name for n in nets if n.on and n.hidden and n in saved],
             "rssi": {n.name: n.rssi for n in nets}, "marks": marks}
    return "\n".join(out) + "\n", facts
