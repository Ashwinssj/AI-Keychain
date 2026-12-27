#!/usr/bin/env python3
"""AI Keychain enclosure generator.

    python3 /home/karan/ardino/hardware/case/build_case.py

Reads params.json (the ONLY file the owner edits), checks it, writes a SolidCraft command script to
work/build/, runs it with the ./sc wrapper and puts the results in out/ (plus a copy for the desktop app in
~/Documents/ai_keychain_case/).

What one run leaves in out/ (anything else of the build's file types is removed at the end of a full build):
    case.sc                    the design for the SolidCraft app: black shells, gold and green parts, dummy hardware
    print/1_front_black.stl    the print files: each lies the way it prints, lowest point on Z = 0, no supports
    print/2_back_black.stl
    print/3_gold_parts.stl     crown with frame, three button rings, two side brackets on one plate
    print/4_green_strips.stl
    print/5_button_caps_black.stl   the three loose button caps
    print/colour_printer/      for printers with several filaments: front_black_gold.3mf and back_black_gold_green.3mf (shell and
                               inlays as one coloured object), and the inlays alone as STL in the same position as their shell
    case.step                  the whole case, assembled position;  case_with_hardware.step: the same with the dummy hardware
    look_*.png                 pictures of the finished case;  compare_*.png: the owner's image beside the model
    report.txt                 sizes, plunger protrusion, closed / volume, interference, clearances, printing notes
    details/*.png              check views and sections

The look: style_layout.py holds every outline the shells and the coloured parts share, style_front.py makes the gold crown,
rings, brackets, green strips and labels, style_back.py the tree on the back, studio.py the lit pictures.

Layout of this file (one section per job, in the order main() uses them):
    1. V            a number that remembers its SolidCraft expression (so the saved design stays parametric)
    2. params       load_params(), emit_parameters()
    3. validation   validate_hardware(), validate_case() (+ validate_front())   -> clear error messages before SolidCraft runs
    4. derive()     the key numbers of the case (cavity, walls, split, USB opening, BOOT pin, mic port) and
                    derive_back(): layout of the back shell and of the joint both shells share; joint_lines()
                    derive_front(): layout of the front shell (tongue outline, hold-downs, bridge tab)
    5. Script       collects the SolidCraft steps; box / cyl / cyl_axis / rrect_z / rrect_x / poly_z / poly_y /
                    cone_cut_z / hole_relief / chamfer helpers
    6. model        build_hardware(), build_back_shell(), build_front_shell(), build_caps(); the coloured parts come from style_front.py / style_back.py
    7. SolidCraft   run_steps(), eval_design(), verify_design(), saved_groups(), inspect_design(), interference(),
                    clearance_table(), drop_in_check(), close_check(), press_check(), joint_measure(), stl_check(),
                    stl_overhangs(), snapshot()
    8. outputs      pic(), render_hardware(), render_back_shell(), render_front_shell(), render_case(), studio_pictures(),
                    print_places(), bundle_3mf(), read_3mf(), export_all(), summary_lines(), measure_lines(), slack_lines(), layer_lines(),
                    thickness_lines(), assembly_lines(), printing_lines(), write_report(), write_summary_json(),
                    clean_out(), publish_to_documents()
    9. main()       (options: --check, --quick, --set NAME=NUMBER = change params.json first, --params FILE = trial build beside the real one)

Coordinate frame (mm): origin = FRONT face of the perfboard at its bottom-left corner seen from the front with
the buttons at the bottom; +X right, +Y up (button end -> OLED end), +Z out of the front face.  The board is
Z -t..0.  A 'depth' d on the back side is a distance behind the board's back face: Z = -(board.t + d).

Conventions:
  * every params.json entry <group>.<key> is the SolidCraft parameter <group>_<key> and, in Python, p.<group>.<key>
  * dummy hardware bodies are named hw_*; they are never exported to the printable STLs
  * the shells are the bodies "back_shell" (BACK, features bk_*) and "front_shell" (FRONT, features fr_*); both
    have kind "shell"
  * gold and green bodies have kind "part": GLUED (own prints, glued into recesses of the front shell) and INLAYS (fill an
    engraving of a shell exactly)
  * the three loose button caps button_cap_* have kind "cap"; they lie on the plungers and are printed in black
  * features are named <body>_<what>; every cut / join names its target body
  * the split between the shells, the tongue, the snaps and the USB notch are defined once, in derive_back();
    derive_front() and build_front_shell() build the mating half from those same numbers, and joint_measure()
    measures the result on the model
"""
import json
import math
import os
import re
import shutil
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor

import style_back
import style_front
import style_layout

HERE = os.path.dirname(os.path.abspath(__file__))
SC = os.path.join(HERE, "sc")
PARAMS = os.path.join(HERE, "params.json")
BUILD = os.path.join(HERE, "work", "build")       # generated scripts and scratch files of the checks
OUT = os.path.join(HERE, "out")                   # the deliverables
DETAILS = os.path.join(OUT, "details")            # extra check pictures
DOCS = os.path.join(os.path.expanduser("~"), "Documents", "ai_keychain_case")   # the Flatpak app can browse this
DESIGN = os.path.join(OUT, "case.sc")
TRIALS = os.path.join(HERE, "work", "trial")      # --params FILE builds go to work/trial/<file name>/


def use_dirs(out, build):
    """Send every output of this run to other folders (used by the trial builds of --params FILE).  They must be
    under hardware/: the sandboxed SolidCraft CLI sees nothing else."""
    global OUT, BUILD, DETAILS, DESIGN
    OUT, BUILD = out, build
    DETAILS = os.path.join(OUT, "details")
    DESIGN = os.path.join(OUT, "case.sc")


class BuildError(Exception):
    """A problem the owner (or the next engineer) can act on; main() prints it without a traceback."""


# =====================================================================================================================
# 1. V: value + expression
# =====================================================================================================================
def _lit(x, unit="mm"):
    """A plain number as SolidCraft expression text ('2.5 mm', '(-0.75 mm)', '4')."""
    t = repr(round(float(x), 6))
    if t.endswith(".0"):
        t = t[:-2]
    if unit:
        t += " " + unit
    return "(" + t + ")" if float(x) < 0 else t


class V:
    """A number (.val, used by Python for checks and for edge/face picks) that also carries the SolidCraft
    expression it stands for (.expr, used for sizes and positions so the saved design follows its parameters).
    unit: 'mm' (length), '' (plain number) or 'deg'.  Plain Python numbers mixed in take the V's unit."""
    __slots__ = ("val", "expr", "unit")

    def __init__(self, val, expr=None, unit="mm"):
        self.val = float(val)
        self.unit = unit
        self.expr = expr if expr is not None else _lit(val, unit)

    # -- helpers
    def _other(self, o):
        return o if isinstance(o, V) else V(o, unit=self.unit)

    def __add__(self, o):
        o = self._other(o)
        if o.unit != self.unit:
            raise BuildError(f"cannot add '{self.expr}' [{self.unit or 'number'}] and '{o.expr}' [{o.unit or 'number'}]")
        return V(self.val + o.val, f"({self.expr} + {o.expr})", self.unit)

    __radd__ = __add__

    def __sub__(self, o):
        o = self._other(o)
        if o.unit != self.unit:
            raise BuildError(f"cannot subtract '{o.expr}' [{o.unit or 'number'}] from '{self.expr}' [{self.unit or 'number'}]")
        return V(self.val - o.val, f"({self.expr} - {o.expr})", self.unit)

    def __rsub__(self, o):
        return self._other(o) - self

    def __neg__(self):
        return V(-self.val, f"(-{self.expr})", self.unit)

    def __mul__(self, o):
        if isinstance(o, V):
            if self.unit and o.unit:
                raise BuildError(f"cannot multiply two dimensioned values '{self.expr}' * '{o.expr}'")
            return V(self.val * o.val, f"({self.expr} * {o.expr})", self.unit or o.unit)
        return V(self.val * o, f"({self.expr} * {_lit(o, '')})", self.unit)

    __rmul__ = __mul__

    def __truediv__(self, o):
        if isinstance(o, V):
            if o.unit and o.unit != self.unit:
                raise BuildError(f"cannot divide '{self.expr}' by '{o.expr}'")
            return V(self.val / o.val, f"({self.expr} / {o.expr})", "" if o.unit else self.unit)
        return V(self.val / o, f"({self.expr} / {_lit(o, '')})", self.unit)

    # comparisons and float() work on the number
    def __float__(self):
        return self.val

    def __lt__(self, o): return self.val < float(o)
    def __le__(self, o): return self.val <= float(o)
    def __gt__(self, o): return self.val > float(o)
    def __ge__(self, o): return self.val >= float(o)

    def __repr__(self):
        return f"V({self.val:g}, {self.expr!r})"

    def __format__(self, spec):
        return format(self.val, spec or "g")


def num(x):
    """The plain number of a V or a number (for Python checks and for numeric edge/face picks)."""
    return x.val if isinstance(x, V) else float(x)


def ex(x):
    """What goes into a SolidCraft command: the expression text of a V, or the number itself."""
    return x.expr if isinstance(x, V) else float(x)


def vmax(*vs):
    """max() that keeps the expression ('max(a, max(b, c))')."""
    vs = [v if isinstance(v, V) else V(v) for v in vs]
    out = vs[-1]
    for v in reversed(vs[:-1]):
        out = V(max(v.val, out.val), f"max({v.expr}, {out.expr})", v.unit)
    return out


def vmin(*vs):
    vs = [v if isinstance(v, V) else V(v) for v in vs]
    out = vs[-1]
    for v in reversed(vs[:-1]):
        out = V(min(v.val, out.val), f"min({v.expr}, {out.expr})", v.unit)
    return out


# =====================================================================================================================
# 2. params.json
# =====================================================================================================================
class Group:
    """One group of params.json; p.board.x is the V of 'board.x' (expression text 'board_x')."""

    def __init__(self, name, values):
        self._name = name
        self._values = values

    def __getattr__(self, key):
        try:
            return self.__dict__["_values"][key]
        except KeyError:
            raise BuildError(f"params.json: '{self._name}.{key}' is missing (the generator needs it); "
                             f"add  \"{key}\": {{\"v\": <number>, \"src\": \"...\", \"note\": \"...\"}}  to the \"{self._name}\" group") from None

    def has(self, key):
        return key in self._values

    def keys(self):
        return list(self._values)


MEASURED = ("owner", "caliper", "measured")       # "src" words that mean: the owner measured this value


class Params:
    def __init__(self, groups, meta):
        self._groups = groups
        self.meta = meta            # 'group_key' -> {"src":..., "note":..., "unit":...}

    def __getattr__(self, name):
        try:
            return self.__dict__["_groups"][name]
        except KeyError:
            raise BuildError(f"params.json: the group \"{name}\" is missing") from None

    def u(self, name):
        """The +/- uncertainty of a value ('boot_d_top'), 0 when params.json gives none or the value was measured."""
        m = self.meta[name]
        return 0.0 if m["src"] in MEASURED else m["u"]

    def all(self):
        """(parameter name, V) for every entry, in file order."""
        for gname, g in self._groups.items():
            for key in g.keys():
                yield f"{gname}_{key}", getattr(g, key)


def load_params(path=PARAMS):
    try:
        with open(path) as f:
            raw = json.load(f)
    except FileNotFoundError:
        raise BuildError(f"{path} not found") from None
    except json.JSONDecodeError as e:
        raise BuildError(f"params.json is not valid JSON (line {e.lineno}, column {e.colno}): {e.msg}. "
                         f"Typical causes: a missing comma between two entries, or a comma after the last entry of a group.") from None
    groups, meta, problems = {}, {}, []
    for gname, entries in raw.items():
        if gname.startswith("_"):
            continue
        if not isinstance(entries, dict):
            problems.append(f"group \"{gname}\" must be an object of entries")
            continue
        values = {}
        for key, e in entries.items():
            if key.startswith("_"):
                continue
            if not (isinstance(e, dict) and isinstance(e.get("v"), (int, float)) and not isinstance(e.get("v"), bool)):
                problems.append(f"{gname}.{key} must look like {{\"v\": 12.3, \"src\": \"...\", \"note\": \"...\"}} with a number as v")
                continue
            if not math.isfinite(e["v"]):
                problems.append(f"{gname}.{key}: v is not a finite number")
                continue
            unit = e.get("unit", "mm")
            if unit not in ("mm", "", "deg"):
                problems.append(f"{gname}.{key}: unit must be \"mm\" (default), \"\" (plain number) or \"deg\"")
                continue
            name = f"{gname}_{key}"
            values[key] = V(e["v"], name, unit)
            meta[name] = {"src": e.get("src", ""), "note": e.get("note", ""), "unit": unit,
                          "u": float(e["u"]) if isinstance(e.get("u"), (int, float)) and not isinstance(e.get("u"), bool) else 0.0}
        groups[gname] = Group(gname, values)
    if problems:
        raise BuildError("params.json has entries the generator cannot read:\n  - " + "\n  - ".join(problems))
    return Params(groups, meta)


def changed_params(text, changes):
    """The text of params.json with new numbers.  changes = ["case.cap_gap=0.5", "boot.d_top+=0.3", ...].  Only the numbers after
    "v" change; everything else in the file stays as it is.  Returns (new text, ["case.cap_gap: 0.4 -> 0.5", ...])."""
    lines, done = text.splitlines(keepends=True), []
    for change in changes:
        m = re.fullmatch(r"(\w+)\.(\w+)(\+=|-=|=)([-+]?\d+(?:[.,]\d+)?)", change.replace(" ", ""))
        if not m:
            raise BuildError(f"--set {change}: write it like  --set case.cap_gap=0.5  or, to make a number larger or smaller,  --set boot.d_top+=0.3  or  --set boot.d_top-=0.3")
        group, key, how, value = m.group(1), m.group(2), m.group(3), float(m.group(4).replace(",", "."))
        here, hit = False, []
        for i, line in enumerate(lines):
            start = re.match(r'\s*"(\w+)":\s*\{\s*$', line)
            if start:
                here = start.group(1) == group
            elif here and re.match(r'\s*"' + key + r'":\s*\{\s*"v":', line):
                hit.append(i)
        if len(hit) != 1:
            raise BuildError(f"--set {change}: there is no number {group}.{key} in params.json")
        part = re.match(r'(\s*"\w+":\s*\{\s*"v":\s*)([-+0-9.eE]+)(.*)', lines[hit[0]], re.S)
        old = float(part.group(2))
        new = round({"=": value, "+=": old + value, "-=": old - value}[how], 6)
        lines[hit[0]] = f"{part.group(1)}{new:g}{part.group(3)}"
        done.append(f"{group}.{key}: {old:g} -> {new:g}")
    return "".join(lines), done


def emit_parameters(s, p):
    """Every params.json entry becomes a SolidCraft parameter (same value, the note as its comment)."""
    for name, v in p.all():
        m = p.meta[name]
        comment = (m["note"] + (f" [{m['src']}]" if m["src"] else "")).strip()
        kw = {"name": name, "expression": _lit(v.val, v.unit).strip("()")}
        if v.unit == "":
            kw["unit"] = ""
        if comment:
            kw["comment"] = comment
        s.add("parameters.add", **kw)


# =====================================================================================================================
# 3. validation
# =====================================================================================================================
class Checks:
    """Collects every problem first, so the owner sees all of them in one run."""

    def __init__(self):
        self.errors = []
        self.warnings = []

    def need(self, ok, msg):
        if not ok:
            self.errors.append(msg)

    def warn(self, ok, msg):
        if not ok:
            self.warnings.append(msg)

    def finish(self):
        if self.errors:
            raise BuildError("params.json does not describe a buildable device/case:\n  - " + "\n  - ".join(self.errors))


def _rect_ok(c, what, x0, x1, y0, y1):
    c.need(num(x1) > num(x0), f"{what}: the right edge ({x1:g}) must be right of the left edge ({x0:g})")
    c.need(num(y1) > num(y0), f"{what}: the upper edge ({y1:g}) must be above the lower edge ({y0:g})")


def _inside_board(c, p, what, x0, x1, y0, y1, over_x0=0.0, over_x1=0.0):
    """The rectangle must lie on the board (optionally allowed to overhang the left / right edge)."""
    bx, by = num(p.board.x), num(p.board.y)
    c.need(num(x0) >= -over_x0 - 1e-9, f"{what} starts at X {x0:g}: that is outside the board (left edge is X 0)")
    c.need(num(x1) <= bx + over_x1 + 1e-9, f"{what} reaches X {x1:g}: that is outside the board (board.x = {bx:g}"
           + (f", plus the {over_x1:g} mm it may overhang" if over_x1 else "") + ")")
    c.need(num(y0) >= -1e-9, f"{what} starts at Y {y0:g}: that is outside the board (button-end edge is Y 0)")
    c.need(num(y1) <= by + 1e-9, f"{what} reaches Y {y1:g}: that is outside the board (board.y = {by:g})")


def buttons(p):
    """[(name, x, y)] of the three front switches."""
    b = p.btn
    return [("left", b.left_x, b.left_y), ("mid", b.mid_x, b.mid_y), ("right", b.right_x, b.right_y)]


def xiao_pins(p):
    """[(row name, x, y)] centres of the 14 XIAO header pins (rows 'a' = battery side, 'b' = OLED-end side)."""
    x = p.xiao
    out = []
    for row, y in (("a", x.pin_ya), ("b", x.pin_yb)):
        for i in range(7):
            out.append((row, x.pin_x0 + (x.pin_x1 - x.pin_x0) * (i / 6.0), y))
    return out


def validate_hardware(p, c):
    """Does params.json describe a device that can exist?  (sizes, order of heights, parts on the board, overlaps)"""
    b, o, bt, x, u = p.board, p.oled, p.btn, p.xiao, p.usb
    for key in ("x", "y", "t", "pitch"):
        c.need(num(getattr(b, key)) > 0, f"board.{key} must be positive")
    c.need(0.6 <= num(b.t) <= 3.0, f"board.t = {b.t:g} mm is not a plausible board thickness")

    # ---- front side
    _rect_ok(c, "OLED module (oled.mod_*)", o.mod_x0, o.mod_x1, o.mod_y0, o.mod_y1)
    _inside_board(c, p, "OLED module", o.mod_x0, o.mod_x1, o.mod_y0, o.mod_y1)
    _rect_ok(c, "OLED glass (oled.glass_*)", o.glass_x0, o.glass_x1, o.glass_y0, o.glass_y1)
    c.need(num(o.glass_x0) >= num(o.mod_x0) - 0.01 and num(o.glass_x1) <= num(o.mod_x1) + 0.01
           and num(o.glass_y0) >= num(o.mod_y0) - 0.01 and num(o.glass_y1) <= num(o.mod_y1) + 0.01,
           "OLED glass must lie on the OLED module PCB (compare oled.glass_* with oled.mod_*)")
    lx0, lx1 = num(o.lit_xc) - num(o.lit_w) / 2, num(o.lit_xc) + num(o.lit_w) / 2
    ly0, ly1 = num(o.lit_yc) - num(o.lit_h) / 2, num(o.lit_yc) + num(o.lit_h) / 2
    c.need(num(o.lit_w) > 0 and num(o.lit_h) > 0, "oled.lit_w / oled.lit_h must be positive")
    c.need(lx0 >= num(o.glass_x0) and lx1 <= num(o.glass_x1) and ly0 >= num(o.glass_y0) and ly1 <= num(o.glass_y1),
           f"the lit area (X {lx0:g}..{lx1:g}, Y {ly0:g}..{ly1:g}) must lie inside the OLED glass")
    c.warn(ly0 >= num(o.dark_y1) - 0.01, f"the lit area starts at Y {ly0:g}, below the top of the dark glass ledge (oled.dark_y1 = {o.dark_y1:g})")
    c.need(0 <= num(o.hdr_z0) < num(o.mod_z0) < num(o.mod_z1) < num(o.glass_z1),
           "OLED heights must increase: 0 <= oled.hdr_z0 < oled.mod_z0 < oled.mod_z1 < oled.glass_z1")
    c.need(num(o.stub_z1) > num(o.mod_z1), "oled.stub_z1 (top of the header pin stubs) must be above oled.mod_z1")
    c.need(num(o.hdr_x1) > num(o.hdr_x0), "oled.hdr_x1 must be right of oled.hdr_x0")
    _rect_ok(c, "OLED header pin stubs (oled.stub_*)", o.stub_x0, o.stub_x1, o.stub_y0, o.stub_y1)
    c.need(num(o.mod_y0) <= num(o.hdr_y) <= num(o.mod_y1), "oled.hdr_y must lie on the OLED module")
    c.need(num(o.backpin_d) >= 0, "oled.backpin_d must not be negative")

    half = num(bt.body) / 2
    c.need(num(bt.plunger_d) > 0 and num(bt.plunger_d) < num(bt.body), "btn.plunger_d must be positive and smaller than btn.body")
    c.need(0 <= num(bt.seat) < num(bt.z_body) < num(bt.z_tip), "button heights must increase: 0 <= btn.seat < btn.z_body < btn.z_tip")
    c.need(num(bt.z_tip_u) >= 0, "btn.z_tip_u must not be negative")
    c.need(num(bt.leg_reach) >= half and num(bt.foot_y) > 0, "btn.leg_reach must be at least half of btn.body, btn.foot_y positive")
    bl = buttons(p)
    for name, bx_, by_ in bl:
        _inside_board(c, p, f"{name} button (its square body)", num(bx_) - half, num(bx_) + half, num(by_) - half, num(by_) + half)
        c.need(num(by_) + half <= num(o.mod_y0) or num(bx_) + half <= num(o.mod_x0) or num(bx_) - half >= num(o.mod_x1),
               f"{name} button body reaches under the OLED module (button Y {by_:g} + {half:g} > oled.mod_y0 {o.mod_y0:g})")
    for (n1, x1, y1), (n2, x2, y2) in zip(bl, bl[1:]):
        c.need(math.hypot(num(x2) - num(x1), num(y2) - num(y1)) >= num(bt.body),
               f"{n1} and {n2} button bodies overlap (centres {math.hypot(num(x2) - num(x1), num(y2) - num(y1)):.2f} mm apart, body {bt.body:g})")

    # ---- back side
    _rect_ok(c, "XIAO (xiao.x0..y1)", x.x0, x.x1, x.y0, x.y1)
    _inside_board(c, p, "XIAO PCB", x.x0, x.x1, x.y0, x.y1)
    c.need(0 < num(x.d_near) < num(x.d_far) < num(x.pin_tip_d), "XIAO depths must increase: 0 < xiao.d_near < xiao.d_far < xiao.pin_tip_d")
    c.need(num(x.pin_x1) > num(x.pin_x0) and num(x.pin_yb) > num(x.pin_ya), "XIAO pin rows: pin_x1 must be right of pin_x0 and pin_yb above pin_ya")
    c.need(num(x.y0) <= num(x.pin_ya) and num(x.pin_yb) <= num(x.y1), "XIAO pin rows must lie on the XIAO PCB")
    _rect_ok(c, "XIAO shield can + tape (xiao.can_*)", x.can_x0, x.can_x1, x.can_y0, x.can_y1)
    c.need(num(x.can_d) > num(x.d_far), "xiao.can_d must be deeper than xiao.d_far")

    c.need(num(u.w) > 0 and num(u.h) > 0 and num(u.len) > 0, "usb.w / usb.h / usb.len must be positive")
    c.need(num(u.h) < num(u.w), "usb.h must be smaller than usb.w (the socket is wide along Y, flat along Z)")
    c.need(num(x.y0) <= num(u.yc) - num(u.w) / 2 and num(u.yc) + num(u.w) / 2 <= num(x.y1), "the USB-C socket (usb.yc +/- usb.w/2) must lie on the XIAO")
    c.need(num(u.dc) - num(u.h) / 2 >= num(x.d_far) - 0.3, f"the USB-C socket (usb.dc - usb.h/2 = {num(u.dc) - num(u.h) / 2:g}) must sit on the XIAO's outer face (xiao.d_far = {x.d_far:g})")
    c.need(num(u.x_mouth) <= num(x.x0) + 0.01, "usb.x_mouth must be at or left of the XIAO's USB-end edge (xiao.x0)")
    c.need(num(u.plug_w) >= num(u.w) and num(u.plug_h) >= num(u.h) and num(u.plug_len) > 0, "the cable plug overmould (usb.plug_w / plug_h) cannot be smaller than the socket")
    c.need(num(u.plug_gap) >= 0, "usb.plug_gap must not be negative")

    for gname in ("boot", "reset"):
        g = getattr(p, gname)
        c.need(num(x.x0) <= num(g.x) <= num(x.x1) and num(x.y0) <= num(g.y) <= num(x.y1), f"{gname.upper()} button ({g.x:g}, {g.y:g}) must lie on the XIAO")
        c.need(num(g.d_top) > num(x.d_far), f"{gname}.d_top must be deeper than xiao.d_far (the button stands on the XIAO's outer face)")
    c.need(num(p.boot.cap_h) < num(p.boot.d_top) - num(x.d_far), "boot.cap_h must be smaller than the button height (boot.d_top - xiao.d_far)")
    c.need(num(p.led.d) > num(x.d_far), "led.d must be deeper than xiao.d_far")
    c.need(num(p.ufl.d) > num(x.d_far), "ufl.d must be deeper than xiao.d_far")
    c.need(num(p.ufl.tail) >= 0, "ufl.tail must not be negative")

    m = p.mic
    r = num(m.dia) / 2
    c.need(r > 0, "mic.dia must be positive")
    _inside_board(c, p, "microphone disc", num(m.xc) - r, num(m.xc) + r, num(m.yc) - r, num(m.yc) + r, over_x1=num(m.rim_over))
    c.need(math.hypot(num(m.port_x) - num(m.xc), num(m.port_y) - num(m.yc)) < r - 1.0, "the microphone port (mic.port_x/y) must lie on the microphone disc")
    c.need(0 < num(m.t) <= num(m.d_face), f"mic.t ({m.t:g}) must be positive and not larger than mic.d_face ({m.d_face:g}), else the disc would pass through the board")
    c.need(num(m.d_max) >= num(m.d_face), f"mic.d_max ({m.d_max:g}, the highest solder on the microphone) cannot be smaller than mic.d_face ({m.d_face:g}, its labelled face): "
           f"measure it too, or set mic.d_max to {num(m.d_face) + 0.5:g} (0.5 mm of solder)")
    c.need(num(m.wire_h) > 0 and num(m.cable_d) > num(m.d_face), "mic.wire_h must be positive and mic.cable_d deeper than mic.d_face")
    c.need(0 < num(m.pad_top) < r and 0 < num(m.pad_bot) < r, "mic.pad_top / mic.pad_bot must be between 0 and the disc radius")
    c.need(num(m.xc) - r >= num(x.x1), "microphone disc and XIAO overlap")

    ba = p.bat
    _rect_ok(c, "battery (bat.*)", ba.x0, ba.x1, ba.y0, ba.y1)
    _inside_board(c, p, "battery", ba.x0, ba.x1, ba.y0, ba.y1)
    c.need(0 < num(ba.t) <= num(ba.d_out), f"bat.t ({ba.t:g}) must be positive and not larger than bat.d_out ({ba.d_out:g}), else the cell would pass through the board")
    c.need(num(ba.y1) <= num(x.y0) or num(ba.x0) >= num(x.x1), f"battery and XIAO overlap (bat.y1 {ba.y1:g} > xiao.y0 {x.y0:g})")
    c.need(num(m.yc) - r >= num(ba.y1) or num(m.xc) - r >= num(ba.x1), "battery and microphone overlap")
    a = p.ant
    c.need(num(a.d_max) >= num(ba.d_out), "ant.d_max (antenna + cable on the battery) must be at least bat.d_out")
    _rect_ok(c, "antenna (ant.x0..y1)", a.x0, a.x1, a.y0, a.y1)
    c.need(num(a.loop_x0) < num(a.loop_x1) and num(a.loop_y0) < num(a.loop_y1), "antenna cable loop: loop_x0 < loop_x1 and loop_y0 < loop_y1 are required")
    c.need(num(a.loop_x1) > num(ba.x1) and num(a.loop_y0) < num(ba.y0) and num(a.loop_x0) < num(ba.x1) and num(a.loop_y1) > num(ba.y0),
           "antenna cable loop (ant.loop_*) must wrap around the battery's lower right corner")
    _inside_board(c, p, "antenna cable loop", a.loop_x0, a.loop_x1, a.loop_y0, a.loop_y1)
    c.need(num(a.run_y1) > num(a.run_y0) and num(a.run_d) > 0, "cable / wire zone: ant.run_y1 must be above ant.run_y0 and ant.run_d positive")
    t = p.tape
    _rect_ok(c, "tape blob (tape.*)", t.x0, t.x1, t.y0, t.y1)
    c.need(num(t.d) > 0, "tape.d must be positive")
    c.need(num(p.free.joint_h) > 0, "free.joint_h must be positive")


def validate_case(p, d, c):
    """Do the case parameters give a printable, usable case around this hardware?  Only checks that follow from
    params.json alone live here; the shell stages add the checks that belong to their geometry."""
    k, bt, o, u = p.case, p.btn, p.oled, p.usb
    for key, floor in (("wall", 0.8), ("face_t", 0.8), ("lip_w", 0.8)):
        c.need(num(getattr(k, key)) >= floor, f"case.{key} = {getattr(k, key):g} mm is thinner than {floor} mm (two 0.4 mm nozzle lines): not printable reliably")
    c.need(num(k.board_clearance) >= 0.2, f"case.board_clearance = {k.board_clearance:g}: the hand-cut board needs at least 0.2 mm of air per side")
    c.need(num(k.clear_front) >= 0.2 and num(k.clear_back) >= 0.2, "case.clear_front / case.clear_back must be at least 0.2 mm")
    c.need(num(k.batt_free) >= 0.8, f"case.batt_free = {k.batt_free:g}: the LiPo needs at least 0.8 mm of free space to swell")
    c.need(0.3 <= num(k.cavity_r) <= 3.0, "case.cavity_r must be between 0.3 and 3 mm")
    corner_air = num(k.board_clearance) * math.sqrt(2) - num(k.cavity_r) * (math.sqrt(2) - 1)                              # board corner to the cavity corner arc
    c.need(corner_air >= 0.8 * num(k.board_clearance), f"the board's sharp corners have only {corner_air:.2f} mm of air in the rounded cavity corners (its edges have {k.board_clearance:g}): reduce case.cavity_r")
    c.need(d["z_back_in"].val < d["z_split"].val < d["z_front_in"].val,
           f"case.z_split = {k.z_split:g} must lie between the back cavity floor (Z {d['z_back_in']:.2f}) and the front cavity ceiling (Z {d['z_front_in']:.2f})")
    c.need(d["z_split"].val - num(k.lip_h) >= 0.3, f"the tongue (case.lip_h = {k.lip_h:g}) would reach down to Z {d['z_split'].val - num(k.lip_h):.2f}: it must stay above the board front face (Z 0) so it cannot trap the board")

    # ---- front face: window and plunger holes
    w = d["window"]
    c.need(num(k.window_w) > 0 and num(k.window_h) > 0, "case.window_w / window_h must be positive")
    c.need(0 <= num(k.window_chamfer) < num(k.face_t), "case.window_chamfer must be smaller than case.face_t")
    c.need(w["x0"].val >= num(o.glass_x0) and w["x1"].val <= num(o.glass_x1) and w["y0"].val >= num(o.glass_y0) and w["y1"].val <= num(o.glass_y1),
           f"the display window (X {w['x0']:.2f}..{w['x1']:.2f}, Y {w['y0']:.2f}..{w['y1']:.2f}) is larger than the OLED glass: the module PCB would show")
    c.warn(w["y0"].val >= num(o.dark_y1) - 0.01, f"the display window starts at Y {w['y0']:.2f}: the dark glass ledge (up to Y {o.dark_y1:g}) will be visible")
    margin = 1.2          # least material between two openings of the front face
    c.need(w["x0"].val - d["cav_x0"].val >= margin and d["cav_x1"].val - w["x1"].val >= margin and d["cav_y1"].val - w["y1"].val >= margin,
           "the display window comes closer than 1.2 mm to a side wall")
    c.need(d["caps"] or num(k.hole_clear) >= 0.4, f"case.hole_clear = {k.hole_clear:g}: a plunger hole needs at least 0.4 mm of diametral clearance or the case will hold the plunger down")
    # (where the rings, dishes and recesses of the front face lie is checked in validate_style)
    # plunger: reachable and never pressed by the case
    c.need(num(bt.z_tip) + num(bt.z_tip_u) > d["z_front_in"].val,
           f"the plunger tips (Z {bt.z_tip:g}) do not even reach the inside of the front face (Z {d['z_front_in']:.2f}): the buttons would be buried")
    if d["caps"]:
        cp = d["cap"]
        c.need(num(k.cap_gap) >= 0.2, f"case.cap_gap = {k.cap_gap:g}: a button cap needs at least 0.2 mm of air on every side or it will stick in its hole")
        c.need(0.2 <= num(k.cap_fit) <= 1.5, "case.cap_fit must be between 0.2 and 1.5 mm: the hole under a cap has to slip over the plunger")
        c.need(num(k.cap_top_t) >= 0.6 and num(k.cap_flange_t) >= 0.6, "case.cap_top_t and cap_flange_t must be at least 0.6 mm (three layers)")
        c.need(num(k.cap_air) >= 0.1, "case.cap_air must be at least 0.1 mm: the front face would press on the caps and hold the buttons down")
        c.need(num(k.cap_flange_w) >= num(k.cap_gap) + max(num(k.hole_lead), num(k.cap_gap)) + 0.2, f"case.cap_flange_w = {k.cap_flange_w:g}: the rim of the caps is too narrow, a cap could slip out through its hole")
        c.need(0 <= num(k.cap_bevel) <= num(k.cap_top_t), "case.cap_bevel must be between 0 and case.cap_top_t")
        room = cp["z0"].val - num(bt.z_body)
        c.need(room >= num(bt.travel) + num(bt.z_tip_u) + 0.1, f"the rim of the button caps would sit only {room:.2f} mm above the switch bodies; it needs the travel + btn.z_tip_u + 0.1 = {num(bt.travel) + num(bt.z_tip_u) + 0.1:.2f}, or a cap lands on the switch "
               "before it clicks. Make case.cap_flange_t or cap_air smaller, or raise case.clear_front")
        c.need(cp["z_socket"].val - cp["z0"].val >= 1.5, f"only {cp['z_socket'].val - cp['z0'].val:.2f} mm of the plunger would stand in its cap (1.5 needed): the caps would fall over")
    c.need(d["z_front_in"].val - num(k.collar_h if d["dish"] else 0) > num(bt.z_body) + 0.3,
           "the front face (or its button collar) would sit on the switch bodies and press the buttons")
    c.need(d["press_room_min"].val >= num(bt.travel) + 0.3,
           f"at the low end of its tolerance a {'button cap' if d['caps'] else 'plunger'} stands only {d['press_room_min']:.2f} mm above the surface a finger rests on, "
           f"less than its travel + 0.3: it could not be pressed. " + ("Raise case.cap_proud." if d["caps"] else "Raise case.dish_depth or lower case.clear_front / case.face_t."))
    if d["dish"]:
        c.need(num(k.dish_depth) < num(k.face_t) + num(k.collar_h) - 0.6, "case.dish_depth leaves less than 0.6 mm under the finger dish (face_t + collar_h - dish_depth)")
        c.need(0 < num(k.dish_angle) <= 60, "case.dish_angle must be between 0 and 60 degrees (from the hole axis) to print without support")

    # ---- pocket over the OLED header stubs
    if num(k.hdr_pocket_d) > 0:
        hp = d["hdr_pocket"]
        c.need(num(k.face_t) - num(k.hdr_pocket_d) >= 0.8, f"case.hdr_pocket_d = {k.hdr_pocket_d:g} leaves less than 0.8 mm of front face over the OLED header")
        c.need(num(p.oled.stub_y0) - hp["y0"].val >= 0.3, f"the display window reaches so close to the OLED header stubs (Y {p.oled.stub_y0:g}) that there is no room for the pocket over them: reduce case.window_h, "
               f"or set case.hdr_pocket_d to 0 and raise case.clear_front to {num(k.clear_front) + num(k.hdr_pocket_d):g}")
        c.need(hp["x0"].val > d["cav_x0"].val and hp["x1"].val < d["cav_x1"].val and hp["y1"].val < d["cav_y1"].val, "the pocket over the OLED header stubs runs into a side wall: reduce case.hdr_pocket_margin")
    c.need(0 <= num(k.edge_relief) <= num(k.face_t) / 2 and 0 <= num(k.mic_hole_relief) <= num(k.face_t) / 2, "case.edge_relief / mic_hole_relief must be between 0 and half of case.face_t")
    c.need(0 <= num(k.floor_chamfer) <= 1.5, "case.floor_chamfer must be between 0 and 1.5 mm")
    c.need(num(k.layer_h) > 0, "case.layer_h must be positive")

    # ---- USB opening in the -X wall
    c.need(num(k.usb_open_w) >= num(u.plug_w) and num(k.usb_open_h) >= num(u.plug_h),
           f"the USB opening ({k.usb_open_w:g} x {k.usb_open_h:g}) is smaller than the cable plug overmould ({u.plug_w:g} x {u.plug_h:g}): the plug would not seat")
    uo = d["usb_open"]
    c.need(uo["z1"].val < d["z_split"].val - 1.0, "the top of the USB opening must stay at least 1 mm below the split line (the front shell's tab closes the notch there)")
    c.warn(uo["z0"].val >= d["z_back_in"].val, f"the USB opening reaches {d['z_back_in'].val - uo['z0'].val:.2f} mm below the back cavity floor")
    c.need(uo["z0"].val > d["z_back_out"].val + 0.6, "the USB opening would cut through the back face")
    c.need(uo["y0"].val - d["cav_y0"].val >= 2.0 and d["cav_y1"].val - uo["y1"].val >= 2.0, "the USB opening comes closer than 2 mm to a corner of the case")
    c.need(d["usb_recess"].val >= 0, f"the USB socket mouth (X {u.x_mouth:g}) would stick out of the wall (outer surface X {d['wall_x0']:.2f}): reduce the overhang or thicken the wall")

    # ---- back face: BOOT tab + pin, RESET pinhole, LED hole, mic port
    bp, tb = d["boot_pin"], d["tab"]
    c.need(bp["length"].val > 0.5, f"BOOT push pin: the button top (depth {p.boot.d_top:g}) is not below the inside of the back face (depth {d['d_back_in']:.2f})")
    for row, px, py in xiao_pins(p):
        gap = math.hypot(max(abs(num(p.boot.x) - num(px)) - num(p.xiao.pin_env) / 2, 0), max(abs(num(p.boot.y) - num(py)) - num(p.xiao.pin_env) / 2, 0)) - num(k.boot_pin_d) / 2
        c.need(gap >= 0.5, f"BOOT push pin (diameter {k.boot_pin_d:g}) passes only {gap:.2f} mm from the XIAO header pin at ({px:.2f}, {py:.2f}); it needs 0.5 mm")
    c.need(1.2 <= num(k.boot_pin_tip_d) <= num(k.boot_pin_d), "case.boot_pin_tip_d must be between 1.2 mm (three nozzle lines) and case.boot_pin_d")
    c.need(0 < num(k.boot_pin_tip_len) and num(k.boot_pin_tip_len) + num(k.boot_pin_base_h) < bp["length"].val, "case.boot_pin_tip_len + boot_pin_base_h must be shorter than the push pin")
    c.need(num(k.boot_pin_gap) >= 0.1, "case.boot_pin_gap must be at least 0.1 mm or the pin holds the BOOT button down")
    c.need(num(k.boot_pin_base_d) >= num(k.boot_pin_d), "case.boot_pin_base_d must not be smaller than case.boot_pin_d")
    c.need(num(k.boot_pin_base_h) < bp["length"].val, "case.boot_pin_base_h must be shorter than the push pin")
    worst = tb["press"].val + p.u("boot_d_top")
    c.warn(tb["strain_per_mm"] * worst <= 0.02, f"pressing BOOT bends the tab's hinge hard ({100 * tb['strain_per_mm'] * worst:.1f} % stretch at {worst:.1f} mm travel; PLA cracks above about 2 %): "
           f"use a longer case.boot_tab_len or boot_hinge_len")
    gd = num(k.boot_groove_d)
    c.need(0 <= gd <= num(k.face_t) - 0.8, "case.boot_groove_d must leave at least 0.8 mm of the BOOT tab")
    c.need(gd == 0 or num(k.boot_groove_pitch) >= 2 * gd + 0.4, "case.boot_groove_pitch must be at least 2 x boot_groove_d + 0.4")
    c.need(num(k.boot_tab_slot) >= 0.5, "case.boot_tab_slot: a slot narrower than 0.5 mm closes up in printing")
    half_foot = num(k.boot_pin_base_d) / 2
    c.need(num(k.boot_pin_from_tip) >= half_foot, f"the BOOT push pin's foot (diameter {k.boot_pin_base_d:g}) reaches past the free end of the tab: raise case.boot_pin_from_tip")
    side_room = min(tb["y1"].val - num(p.boot.y), num(p.boot.y) - tb["y0"].val)
    c.need(side_room >= half_foot - 1e-6, f"the BOOT push pin's foot (diameter {k.boot_pin_base_d:g}) does not sit fully on the flexure tab, which must stop short of the XIAO header pins at Y {p.xiao.pin_yb:g}: "
           + (f"set case.boot_pin_base_d to {math.floor(20 * side_room) / 10:g}" if 2 * side_room >= num(k.boot_pin_d) else f"boot.y = {p.boot.y:g} is too close to the pin row, or case.boot_tab_w is too small"))
    c.need(0.4 <= num(k.boot_hinge_t) <= num(k.face_t), f"case.boot_hinge_t = {k.boot_hinge_t:g} must be between 0.4 mm (two layers) and case.face_t")
    c.need(0 < num(k.boot_hinge_len) <= tb["lever"].val - half_foot, "case.boot_hinge_len must be positive and end before the push pin's foot")
    c.need(tb["lever"].val >= 6.0, f"the BOOT tab is only {tb['lever']:.1f} mm from hinge to pin: too stiff to press; raise case.boot_tab_len")
    sl = num(k.boot_tab_slot)
    tab_rect = (tb["x_free"].val - sl, tb["x_hinge"].val + sl, tb["y0"].val - sl, tb["y1"].val + sl)      # tab + slots + hinge end
    c.need(tab_rect[0] - d["cav_x0"].val >= 2.0 and d["cav_x1"].val - tab_rect[1] >= 2.0 and tab_rect[2] - d["cav_y0"].val >= 2.0 and d["cav_y1"].val - tab_rect[3] >= 2.0,
           f"the BOOT flexure tab (X {tab_rect[0]:.1f}..{tab_rect[1]:.1f}, Y {tab_rect[2]:.1f}..{tab_rect[3]:.1f}) comes closer than 2 mm to a side wall")
    # nothing may stand under the moving tab closer than it travels (+0.2): the XIAO header pin tips are the tall ones
    tip_room = d["d_back_in"].val - num(p.xiao.pin_tip_d)
    for row, px, py in xiao_pins(p):
        e = num(p.xiao.pin_env) / 2
        if tb["x_free"].val < num(px) + e and num(px) - e < tb["x_hinge"].val and tb["y0"].val < num(py) + e and num(py) - e < tb["y1"].val:
            dip = tb["press"].val * max(tb["x_hinge"].val - (num(px) - e), 0) / tb["lever"].val     # how far the tab comes down there
            c.need(tip_room >= dip + 0.2, f"the BOOT flexure tab lies over the XIAO header pin at ({px:.2f}, {py:.2f}) and dips {dip:.2f} mm there when pressed, "
                   f"but the pin tips are only {tip_room:.2f} mm below the back face: raise case.boot_tab_pin_gap to 0.3 or reduce case.boot_tab_w")
    can_z = -(num(p.board.t) + num(p.xiao.can_d))                      # only the part of the pin that goes deeper than the can matters
    pin_dia = num(k.boot_pin_d) if bp["z_shank"].val > can_z else num(k.boot_pin_tip_d)
    shield_gap = num(p.boot.x) - pin_dia / 2 - num(p.xiao.can_x1)
    if num(p.xiao.can_y0) < num(p.boot.y) < num(p.xiao.can_y1) and bp["z_tip"].val + tb["press"].val > can_z:
        c.need(shield_gap >= 0.1, f"the BOOT push pin would come down on the white tape wad over the XIAO shield can (the tape ends at X {p.xiao.can_x1:g}, the pin starts at X {num(p.boot.x) - pin_dia / 2:.2f}): "
               f"trim the tape back and set xiao.can_x1 to {math.floor(10 * (num(p.boot.x) - pin_dia / 2 - 0.5) + 1e-6) / 10:g} or less")
        c.warn(shield_gap >= 0.5 - 1e-6, f"the BOOT push pin passes only {shield_gap:.2f} mm from the XIAO shield can / tape wad: trim the tape there if the button feels blocked")
    rs = d["reset"]
    c.need(num(k.reset_guide_wall) >= 0.6, "case.reset_guide_wall must be at least 0.6 mm")
    if num(k.reset_guide_on) >= 0.5:
        c.need(num(k.reset_guide_gap) >= 0.8, f"case.reset_guide_gap = {k.reset_guide_gap:g}: the RESET guide sleeve must end at least 0.8 mm from the RESET button")
        g_r = rs["guide_od"].val / 2
        if rs["guide"] and num(p.reset.x) - g_r < num(p.xiao.can_x1) and num(p.xiao.can_y0) < num(p.reset.y) + g_r and num(p.reset.y) - g_r < num(p.xiao.can_y1):
            room = -(num(p.board.t) + num(p.xiao.can_d)) - rs["z_guide_tip"].val
            c.need(room >= 0.5, f"the RESET guide sleeve stands over the XIAO shield can / tape wad with only {room:.2f} mm of air: raise case.reset_guide_gap")
    mp = d["mic_port"]
    circles = [("RESET pinhole", num(p.reset.x), num(p.reset.y), max(num(k.reset_hole_d), rs["guide_od"].val if rs["guide"] else 0) / 2),
               ("microphone sound tube", num(p.mic.port_x), num(p.mic.port_y), mp["tube_od"].val / 2)]
    if num(k.led_hole_on) >= 0.5:
        circles.append(("charge-LED hole", num(p.led.x), num(p.led.y), num(k.led_hole_d) / 2))
    for i, (n1, x1, y1, r1) in enumerate(circles):
        c.need(d["cav_x0"].val + 0.6 <= x1 - r1 and x1 + r1 <= d["cav_x1"].val - 0.6 and d["cav_y0"].val + 0.6 <= y1 - r1 and y1 + r1 <= d["cav_y1"].val - 0.6,
               f"{n1} at ({x1:g}, {y1:g}) is not inside the back face (it needs 0.6 mm to the side walls)")
        gap = math.hypot(max(tab_rect[0] - x1, 0, x1 - tab_rect[1]), max(tab_rect[2] - y1, 0, y1 - tab_rect[3])) - r1
        c.need(gap >= 1.0, f"{n1} collides with the BOOT flexure tab or leaves only {gap:.2f} mm of back face beside it")
        for n2, x2, y2, r2 in circles[i + 1:]:
            gap = math.hypot(x2 - x1, y2 - y1) - r1 - r2
            c.need(gap >= 1.0, f"{n1} and {n2} collide or leave only {gap:.2f} mm of back face between them")
    c.need(num(k.mic_tube_gap) >= 0.3, "case.mic_tube_gap must be at least 0.3 mm: enamelled wires cross the microphone's labelled face next to the port")
    c.warn(num(k.mic_tube_gap) >= num(p.mic.wire_h) + 0.2, f"the sound tube stops {k.mic_tube_gap:g} mm above the microphone face, but the thin wires crossing it stand up to {p.mic.wire_h:g} mm high (mic.wire_h): "
           f"press them flat, or raise case.mic_tube_gap to {num(p.mic.wire_h) + 0.2:g}")
    c.need(num(k.mic_tube_wall) >= 0.8, "case.mic_tube_wall must be at least 0.8 mm (two nozzle lines)")
    c.need(mp["tube_len"].val > 0, "microphone sound tube: the labelled face is not below the inside of the back face")
    gr = d["style"]["back"]["grille"]
    sound = len(gr["through"]) * math.pi * num(k.mic_hole_d) ** 2 / 4
    c.need(sound >= 4.5, f"only {len(gr['through'])} sound holes of the grille fit inside the sound tube ({sound:.1f} mm2 open, 4.5 needed): the microphone would hear little (case.mic_hole_pitch / mic_hole_d / mic_tube_id)")
    c.need(num(k.mic_hole_pitch) - num(k.mic_hole_d) >= 0.6, "the sound holes leave less than 0.6 mm between them (case.mic_hole_pitch - mic_hole_d)")
    c.need(mp["pad_y_high"].val - mp["pad_y_low"].val >= num(k.mic_tube_id) * 0.5,
           "the microphone's solder pads (mic.pad_top / pad_bot) leave too little free face for the sound tube to come down on")
    # ---- microphone rim pocket in the +X wall
    mr = d["mic_relief"]
    c.need(mr["wall_left"].val >= 0.8, f"the microphone rim pocket leaves only {mr['wall_left']:.2f} mm of the right wall (mic.rim_over + case.mic_relief_margin is too large for case.wall)")
    c.need(mr["x1"].val > d["cav_x1"].val + 0.05, "mic.rim_over + case.mic_relief_margin is not larger than case.board_clearance: the wall pocket would have no depth; raise mic.rim_over or the margin")
    c.need(mr["y0"].val - d["cav_y0"].val >= 2.0 and d["cav_y1"].val - mr["y1"].val >= 2.0, "the microphone rim pocket comes closer than 2 mm to a corner of the case")
    c.need(mr["z0"].val > d["z_back_in"].val, "case.mic_relief_below is so large that the microphone rim pocket would reach the back face")
    # ---- board support posts: only where the back face of the board is free near its edge (free.*)
    fr = p.free
    c.need(0.8 <= num(k.ledge_w) <= num(fr.ledge_reach), f"case.ledge_w = {k.ledge_w:g} must be between 0.8 and free.ledge_reach = {fr.ledge_reach:g} (the strip along the board edge that is free of parts)")
    c.need(num(k.ledge_len) >= 2.0, "case.ledge_len must be at least 2 mm")
    c.need(0 <= num(k.short_x) and num(p.board.x) - num(k.ledge_w) - num(k.short_x) >= num(p.ant.loop_x1) + 0.4, f"case.short_x = {k.short_x:g}: the right support would touch the antenna cable (it reaches X {p.ant.loop_x1:g}); lower case.short_x (0 is fine once board.x is measured)")
    c.need(0 <= num(k.short_y) and num(p.board.y) - num(k.ledge_w) - num(k.short_y) >= num(p.xiao.pin_yb) + 2.0, f"case.short_y = {k.short_y:g}: the top supports would touch the XIAO board; lower case.short_y (0 is fine once board.y is measured)")
    bx_, by_ = num(p.board.x), num(p.board.y)
    for name, xs, ys, edge in d["posts"]:
        x0, x1, y0, y1 = max(num(xs[0]), 0), min(num(xs[1]), bx_), max(num(ys[0]), 0), min(num(ys[1]), by_)       # the part under the board
        c.need(num(xs[0]) >= d["cav_x0"].val - 0.21 and num(xs[1]) <= d["cav_x1"].val + 0.21 and num(ys[0]) >= d["cav_y0"].val - 0.21 and num(ys[1]) <= d["cav_y1"].val + 0.21,
               f"support post '{name}' (X {num(xs[0]):.1f}..{num(xs[1]):.1f}, Y {num(ys[0]):.1f}..{num(ys[1]):.1f}) is outside the case")
        if "left" in edge:
            c.need(y1 <= num(fr.left_y_low) or y0 >= num(fr.left_y_high),
                   f"support post '{name}' is under the LEFT board edge at Y {y0:.1f}..{y1:.1f}: parts are in the way there (free only below Y {fr.left_y_low:g} and above Y {fr.left_y_high:g})")
        if "right" in edge:
            c.need(y1 <= num(fr.right_y_low) or y0 >= num(fr.right_y_high),
                   f"support post '{name}' is under the RIGHT board edge at Y {y0:.1f}..{y1:.1f}: parts are in the way there (free only below Y {fr.right_y_low:g} and above Y {fr.right_y_high:g})")
        if edge in ("bottom", "top"):
            c.need(x0 >= num(k.ledge_w) and x1 <= bx_ - num(k.ledge_w) - (num(k.short_x) if edge == "bottom" else 0), f"support post '{name}' runs into a corner post (X {x0:.1f}..{x1:.1f})")
    # ---- joint: snap grooves and fingernail slot
    sn = d["snap"]
    c.need(num(k.lip_gap) >= 0.05, "case.lip_gap must be at least 0.05 mm")
    c.need(sn["catch"].val >= 0.15, f"the snap beads reach only {sn['catch']:.2f} mm behind the wall (case.snap_h - case.lip_gap): they would not hold")
    c.need(0 <= num(k.snap_pull) <= num(k.snap_clear) * math.sqrt(2) - 0.005, f"case.snap_pull must be between 0 and {num(k.snap_clear) * math.sqrt(2) - 0.005:.2f} mm (case.snap_clear x 1.41): more would press the snap beads into the wall of the closed case")
    c.need(sn["catch"].val <= 0.6, f"the snap beads reach {sn['catch']:.2f} mm behind the wall: the shells could not be pressed together (keep case.snap_h - case.lip_gap at 0.6 or less)")
    c.need(0.1 <= num(k.snap_crest) <= 1.0, "case.snap_crest must be between 0.1 and 1 mm")
    c.need(num(k.wall) - sn["groove_depth"].val >= 0.8, f"the snap grooves leave only {num(k.wall) - sn['groove_depth'].val:.2f} mm of wall")
    c.need(sn["z"].val + sn["groove_d"].val / 2 <= d["z_split"].val - 0.3, "the snap groove comes closer than 0.3 mm to the rim (lower case.snap_z): nothing would hold the bead")
    c.need(sn["z"].val - sn["bead_d"].val / 2 >= d["tongue"]["z_tip"].val - 1e-9, "the snap bead would hang below the tongue tip (raise case.snap_z)")
    for q in d["snaps"]:
        what = "USB notch" if q["wall"] == "-X" else "microphone rim pocket"
        c.need(q["bead_len"].val >= 3.0, f"snap '{q['name']}' has only {max(q['groove_len'].val, 0):.1f} mm of free wall between the {what} and the corner of the case: too short to hold")
        c.warn(q["bead_len"].val < 3.0 or q["bead_len"].val > num(k.snap_len) - 0.05, f"snap '{q['name']}' is shortened to {q['bead_len']:.1f} mm: there is no more room between the {what} and the corner")
    end_wall = d["cav_y0"].val - d["out_y0"].val                       # at the button end the wall is thicker by style.grow
    c.need(end_wall - num(k.pry_depth) >= 0.8, f"the fingernail slot leaves only {end_wall - num(k.pry_depth):.2f} mm of wall (case.pry_depth)")
    c.need(0.6 <= num(k.pry_h) <= num(k.lip_h), "case.pry_h must be between 0.6 mm and case.lip_h")
    c.need(0 <= num(k.pry_front_h) <= 1.5 and 0 < num(k.pry_front_depth) <= end_wall - 0.8, f"case.pry_front_h must be between 0 and 1.5 mm and case.pry_front_depth at most {end_wall - 0.8:.1f} mm (it must not reach the tongue)")
    c.need(num(k.pry_w) <= d["out_w"].val - 2 * num(p.style.corner_cut) - 2, "case.pry_w is wider than the straight part of the button-end wall")
    # ---- keyring lug
    c.need(num(k.lug_ring) >= 2.5, f"case.lug_ring = {k.lug_ring:g}: the keyring hole needs at least 2.5 mm of material around it")
    lug_half, lug_x, cut = d["lug"]["half"] + d["out_y1"].val - d["lug"]["root"].val, d["lug"]["x"].val, num(p.style.corner_cut)
    c.need(d["out_x0"].val + cut <= lug_x - lug_half and lug_x + lug_half <= d["out_x1"].val - cut,
           "the keyring lug with its hollow curves (case.lug_x_offset, lug_flare) must sit on the straight part of the OLED-end wall, between the cut corners")
    c.need(num(k.lug_land) >= 0.6, "case.lug_land must be at least 0.6 mm (the keyring hole would cut into the case wall)")
    c.need(1.5 <= num(k.lug_t) <= d["z_split"].val - d["z_back_out"].val, "case.lug_t must be between 1.5 mm and the height of the back shell")
    c.need(0.5 <= num(k.lug_flare) <= 8, "case.lug_flare must be between 0.5 and 8 mm")
    c.need(0 <= num(p.style.lug_bevel) <= min(num(k.lug_t) - 2.0, num(k.lug_ring) - 1.6), "style.lug_bevel takes too much of the keyring lug: it needs 2 mm of thickness and 1.6 mm of ring besides the bevels")
    validate_style(p, d, c)
    validate_front(p, d, c)


def validate_style(p, d, c):
    """Checks that belong to the look (style_layout.py): outline, bevels, flex slots, recesses, rings, labels, grille."""
    k, sy, st, sn = p.case, p.style, d["style"], d["snap"]
    bd, fr, cr, bk, SL = st["body"], st["front"], st["crown"], st["back"], style_layout
    face = num(k.face_t)
    # ---- outline of the body
    skin = num(sy.grow) - num(sy.flex_slot)
    c.need(skin >= 1.2 - 1e-9, f"style.grow - style.flex_slot leaves only {skin:.2f} mm of skin outside the flex slots (it needs 1.2)")
    c.need(num(sy.flex_slot) >= sn["catch"].val + 0.2, f"style.flex_slot = {sy.flex_slot:g}: the wall has to spring out by {sn['catch']:.2f} mm when the case clicks shut; the slot behind it needs 0.2 more than that")
    # how hard the clips are: a wall of this height above the slot's floor, pushed out by the bead, bends like a cantilever at least
    high = sn["z"].val - bd["slot_z0"].val
    c.need(high >= 8.0, f"the slots behind the clips end only {high:.1f} mm below the snap beads: the walls would be too stiff to spring, or crack (style.flex_depth; 8 needed)")
    c.need(num(sy.flex_slit) >= 0.5, "style.flex_slit must be at least 0.5 mm or the relief cut beside the upper clips closes when it is printed")
    for side, _, ys in bd["slits"]:
        q = next(q for q in d["snaps"] if q["name"] == f"{side}_high")
        end = q["y"].val + q["groove_len"].val / 2
        c.need(num(ys[0]) - end >= 0.4, f"the {side} upper clip (up to Y {end:.2f}) runs into the relief cut at Y {num(ys[0]):.2f} (case.snap_top_inset)")
    c.need(num(sy.corner_cut) >= 1.0, "style.corner_cut must be at least 1 mm")
    r = num(k.cavity_r)
    corner_wall = (d["cav_x0"].val + d["cav_y0"].val + 2 * r - d["out_x0"].val - d["out_y0"].val - num(sy.corner_cut)) / math.sqrt(2) - r      # cavity corner to the 45 degree cut
    c.need(corner_wall >= 1.2, f"the wall is only {corner_wall:.2f} mm thick at the cut corners: reduce style.corner_cut or raise style.grow")
    y_hi, y_lo = d["out_y1"].val - num(sy.corner_cut), d["out_y0"].val + num(sy.corner_cut)
    c.need(d["waist_y1"].val + num(sy.grow) <= y_hi - 1.0 and d["waist_y0"].val - num(sy.grow) >= y_lo + 1.0,
           f"the waists (Y {d['waist_y0']:.2f}..{d['waist_y1']:.2f}) reach into the cut corners: no shoulder is left (they must hold the USB opening and the microphone)")
    for q in d["snaps"]:                                           # the wall beside every snap must be free to bend
        free = [(y0, y1) for nme, y0, y1 in ((n_, min(v[1].val if isinstance(v[1], V) else v[1] for v in poly if abs(num(v[0]) - num(bd["x"][n_.split("_")[0]](0))) < 1e-6),
                                              max(v[1].val if isinstance(v[1], V) else v[1] for v in poly if abs(num(v[0]) - num(bd["x"][n_.split("_")[0]](0))) < 1e-6)) for n_, poly in bd["slots"])
                if nme.startswith("left") == (q["wall"] == "-X")] + [(d["waist_y0"].val, d["waist_y1"].val)]
        a, b_ = q["y"].val - q["groove_len"].val / 2, q["y"].val + q["groove_len"].val / 2
        c.need(any(y0 - 1e-6 <= a and b_ <= y1 + 1e-6 for y0, y1 in _joined(free)), f"snap '{q['name']}' (Y {a:.2f}..{b_:.2f}) lies where the wall is thick: it could not spring (move it with case.snap_y_low / snap_top_inset)")
    # ---- bevels
    c.need(0.4 <= num(sy.front_bevel) <= min(num(sy.grow) + 1.0, d["z_front_out"].val - d["z_split"].val - 1.5), "style.front_bevel is too large: it would thin the front shell's wall or run into the split line")
    c.need(0.4 <= num(sy.back_bevel) <= num(sy.grow), "style.back_bevel must be between 0.4 and style.grow")
    c.need(0.2 <= num(sy.waist_bevel) <= num(k.wall) - 0.4, "style.waist_bevel must be between 0.2 and case.wall - 0.4")
    # ---- what is left of the two faces under recesses and engravings
    c.need(face - num(sy.engrave_d) >= 0.8, f"style.engrave_d leaves only {face - num(sy.engrave_d):.2f} mm of the face (0.8 needed)")
    c.need(0.4 <= num(sy.mark_deep) <= 3.0, "style.mark_deep must be between 0.4 and 3 mm (it is made smaller by itself where the parts on the board need the room)")
    c.need(face - num(sy.blind_d) >= 0.8 - 1e-9, f"style.blind_d leaves only {face - num(sy.blind_d):.2f} mm of the back face (0.8 needed)")
    c.need(face - num(sy.recess_d) >= 0.8, f"style.recess_d leaves only {face - num(sy.recess_d):.2f} mm of the front face (0.8 needed)")
    thin = face - num(sy.recess_d) - num(k.hdr_pocket_d)
    c.need(thin >= 0.6 - 1e-9, f"over the OLED pins the front face would be only {thin:.2f} mm thick under the gold crown (style.recess_d + case.hdr_pocket_d; 0.6 needed)")
    c.need(num(sy.seat_rib_w) >= 0.8, "the ribs in the crown's recess need two nozzle lines (style.seat_rib_w: at least 0.8)")
    c.need(num(sy.seat_groove_d) >= num(sy.recess_d) + 0.1, "the crown would sit on the ribs in its recess: its grooves must be deeper than the ribs are high (style.seat_groove_d above style.recess_d)")
    c.need(num(sy.seat_rib_gap) >= 0.2, "the ribs in the crown's recess would jam in its grooves (style.seat_rib_gap: at least 0.2)")
    c.need(num(sy.seat_rib_wall) >= 0.8, "the gold beside the crown's grooves would be too thin to print (style.seat_rib_wall: at least 0.8)")
    c.need(face - num(sy.strip_groove_d) + min(num(sy.strip_rib), 0.6) >= 1.0, "the grooves of the green strips are too deep: the face there would be thinner than 1 mm even with the rib (style.strip_groove_d, strip_rib)")
    # ---- gold crown frame: the lit area stays free, the window's bevel stays visible
    w = {n: num(v) for n, v in d["window"].items()}
    op, bevel = cr["opening"], num(k.window_chamfer)
    c.need(op["x0"] <= w["x0"] - bevel - 0.3 and op["x1"] >= w["x1"] + bevel + 0.3 and op["y0"] <= w["y0"] - bevel - 0.3 and op["y1"] >= w["y1"] + bevel + 0.3,
           "the opening of the gold frame would cover the bevel of the display window: raise style.open_margin")
    tip = min(y for _, y in cr["chevron"])
    c.need(tip >= cr["lit_top_y"] + 0.5, f"the tip of the gold V (Y {tip:.2f}) hangs over the lit area of the display (up to Y {cr['lit_top_y']:.2f}): reduce style.chevron_dip")
    # ---- recesses of the front face: enough black between them, and inside the bevelled edge
    shapes = [("crown recess", cr["recess"])] + [(f"{q['name']} ring recess", SL.rrect_poly(q["recess_outer"])) for q in st["rings"]] + [(f"{n} strip groove", SL.flat(q["groove"])) for n, q in st["side"].items()]
    for i, (n1, a) in enumerate(shapes):
        for n2, b_ in shapes[i + 1:]:
            gap = SL.poly_gap(a, b_)
            c.need(gap >= 0.6, f"{n1} and {n2} collide or leave only {gap:.2f} mm of black face between them")
    flat_face = SL.offset(bd["octagon"], -num(sy.front_bevel))
    for q in st["rings"]:
        poly = SL.rrect_poly(q["recess_outer"])
        c.need(all(SL.inside(pt, flat_face) for pt in poly) and SL.poly_gap(poly, flat_face) >= 0.5, f"the {q['name']} button's ring reaches the bevelled edge of the front face (style.ring_w / ring_h)")
        pushed = num(d["cap"]["z_top"]) if d["caps"] else num(p.btn.z_tip)
        c.need(pushed >= q["top_z"] + 0.2, f"the gold rings (top Z {q['top_z']:.2f}) stand as high as the {'button caps' if d['caps'] else 'plungers'} (Z {pushed:g}): lower style.ring_top")
        if d["dish"]:
            fl = q["floor"]
            c.need(min(fl["x1"] - fl["x0"], fl["y1"] - fl["y0"]) >= d["hole_d"].val, f"the floor of the finger dish ({fl['x1'] - fl['x0']:.2f} x {fl['y1'] - fl['y0']:.2f}) is smaller than the plunger hole ({d['hole_d']:.2f}): reduce case.dish_angle or style.key_lip")
    c.need(num(sy.ring_band) >= 0.8, "style.ring_band must be at least 0.8 mm (two nozzle lines)")
    c.need(0 <= num(sy.ring_lip) <= num(sy.ring_band) - 0.5 + 1e-9, "style.ring_lip leaves less than 0.5 mm for the foot of the gold rings, one thick printed line (style.ring_band - ring_lip)")
    c.need(0.1 <= num(sy.ring_seat) <= num(sy.ring_lip), "style.ring_seat must be between 0.1 mm and style.ring_lip: the gold has to lie on the black rim round the button")
    c.need(num(sy.ring_lip) <= num(sy.ring_seat) + num(sy.key_lip), "style.ring_lip reaches over the button hole: the ring would touch the button")
    c.need(num(sy.ring_top) >= 0.4, "style.ring_top must be at least 0.4 mm: the lip of the gold rings is that thick")
    c.need(num(sy.key_lip) >= 0.6 - 1e-9, "style.key_lip must be at least 0.6 mm: the black rim round a button hole stands on the print bed and carries the edge of the hole")
    c.need(num(sy.gap) >= 0.05, "style.gap must be at least 0.05 mm or the gold parts will not go into their recesses")
    for n_ in ("front_land", "line_land", "label_land"):
        c.need(num(getattr(sy, n_)) >= 0.42 - 1e-9, f"style.{n_} must be at least 0.42 mm: the black strip there is one printed line")
    for q in st["labels"]:
        c.warn(q["max_h"] < 2.2 or q["max_h"] >= 2.7, f"the word '{q['text']}' under its button is only {q['max_h']:.2f} mm high: the holes in its small letters may print shut (2.7 or more is better)")
        c.need(q["max_h"] >= 2.2, f"there is only {q['max_h']:.2f} mm of height for the label '{q['text']}' (2.2 needed to be readable): make the rings lower (style.ring_h)")
    # ---- back face: grille and corner marks lie on the flat part
    area = bk["area"]
    gr = bk["grille"]
    ring = [(gr["cx"] + gr["ring_r1"] * math.cos(math.radians(a_)), gr["cy"] + gr["ring_r1"] * math.sin(math.radians(a_))) for a_ in range(0, 360, 15)]
    c.need(all(SL.inside(q, area) for q in ring), "the round microphone grille runs into the panel line of the back face")


def _joined(spans):
    """Overlapping (lo, hi) spans merged."""
    out = []
    for lo, hi in sorted(spans):
        if out and lo <= out[-1][1] + 1e-6:
            out[-1] = (out[-1][0], max(out[-1][1], hi))
        else:
            out.append((lo, hi))
    return out


def validate_front(p, d, c):
    """Checks that belong to the front shell's geometry (tongue, hold-downs, bridge tab, collars, guard rings)."""
    k, bt, o, b = p.case, p.btn, p.oled, p.board
    f, tg, sn = d["front"], d["tongue"], d["snap"]
    # ---- tongue
    c.need(num(k.lip_gap) <= 0.4, f"case.lip_gap = {k.lip_gap:g}: more than 0.4 mm of air round the tongue makes a loose, rattling joint")
    c.need(0 < num(k.lip_lead) and f["z_lead"].val <= sn["z"].val - sn["bead_d"].val / 2 + 1e-9,
           f"case.lip_lead = {k.lip_lead:g}: the tongue's lead-in slope must be positive and end below the snap beads (their underside is {sn['z'].val - sn['bead_d'].val / 2 - tg['z_tip'].val:.2f} above the tongue tip)")
    c.need(0 < num(k.lip_lead_w) <= num(k.lip_w) - 0.4, f"case.lip_lead_w = {k.lip_lead_w:g} must be positive and leave at least 0.4 mm of tongue tip (case.lip_w = {k.lip_w:g})")
    c.need(f["in_x1"].val - f["in_x0"].val > 20 and f["in_y1"].val - f["in_y0"].val > 20, "the tongue leaves no opening inside the front shell (case.lip_w / lip_gap far too large)")
    # nothing on the front face may stand under the front shell's thick wall / tongue (it reaches in over the board edge)
    half = num(bt.body) / 2
    parts = [(f"the {n} button's legs", num(x_) - num(bt.leg_reach), num(x_) + num(bt.leg_reach), num(y_) - max(num(bt.foot_y), half), num(y_) + max(num(bt.foot_y), half)) for n, x_, y_ in buttons(p)]
    parts += [("the OLED module", num(o.mod_x0), num(o.mod_x1), num(o.mod_y0), num(o.mod_y1)),
              ("the XIAO header joints", num(p.xiao.pin_x0) - 1.0, num(p.xiao.pin_x1) + 1.0, num(p.xiao.pin_ya) - 1.0, num(p.xiao.pin_yb) + 1.0),
              ("the microphone wire joints", num(p.mic.joint_x) - 1.0, num(p.mic.joint_x) + 1.0, num(p.mic.joint_y0) - 1.0, num(p.mic.joint_y1) + 1.0)]
    for name, x0, x1, y0, y1 in parts:
        room = min(x0 - f["in_x0"].val, f["in_x1"].val - x1, y0 - f["in_y0"].val, f["in_y1"].val - y1)
        c.need(room >= num(k.board_clearance) + 0.3,
               f"{name}: only {room:.2f} mm from the front shell's wall / tongue (it reaches {f['over_board']:.2f} in over the board edge, and the board can sit {k.board_clearance:g} off centre). "
               f"Correct the part's position in params.json if it is wrong, or reduce case.lip_w")
    # ---- hold-downs
    c.need(0 <= num(k.hold_gap) <= 0.5, f"case.hold_gap = {k.hold_gap:g} must be between 0 (touching) and 0.5 mm (more lets the board rattle)")
    c.need(num(k.hold_margin) >= 0.2, "case.hold_margin must be at least 0.2 mm")
    c.need(0.4 <= num(k.post_gap) <= 1.0, "case.post_gap must be between 0.4 mm (or it closes in the print) and 1 mm")
    c.need(len(f["holds"]) >= 4, f"only {len(f['holds'])} hold-down(s) fit on free board area (" + "; ".join(f"none above '{n}': {why} is there" for n, why in f["holds_skipped"])
           + "): the board would not be held. Reduce case.ledge_w / case.hold_margin or move the support posts (case.sup_*)")
    lost = [f"'{n}' ({why} is there)" for n, why in f["holds_skipped"] if n.startswith("corner_")]
    c.warn(not lost, "no hold-down fits above the corner post(s) " + ", ".join(lost) + ": the board is not clamped at that corner (reduce case.ledge_w or case.hold_margin)")
    for name, xs, ys in f["holds"]:
        c.need(num(xs[1]) - num(xs[0]) >= 1.0 and num(ys[1]) - num(ys[0]) >= 1.0, f"hold-down '{name}' is thinner than 1 mm: raise case.ledge_w or reduce case.lip_w")
    # ---- bridge tab that closes the USB notch
    tb = f["tab"]
    c.need(num(k.usb_tab_gap) >= 0.1, f"case.usb_tab_gap = {k.usb_tab_gap:g}: the bridge tab needs at least 0.1 mm of air on each side or it will not enter the notch")
    c.need(num(tb["y1"]) - num(tb["y0"]) >= 4.0, "the USB bridge tab would be narrower than 4 mm (case.usb_open_w - 2 x usb_tab_gap)")
    c.need(0.2 <= num(k.usb_tab_lead) <= min(2.0, (num(tb["z1"]) - num(tb["z0"])) / 2), f"case.usb_tab_lead = {k.usb_tab_lead:g} must be between 0.2 and 2 mm (and at most half the tab's length)")
    plug_top = -(num(b.t) + num(p.usb.dc)) + num(p.usb.plug_h) / 2
    c.need(num(tb["z0"]) - plug_top >= 0.1, f"the bridge tab's underside (Z {num(tb['z0']):.2f}) leaves only {num(tb['z0']) - plug_top:.2f} mm over the cable plug: raise case.usb_open_h")
    # ---- button caps: room for their rims beside each other and beside everything that hangs from or stands under the front face
    if d["caps"]:
        cp, rings = d["cap"], d["style"]["rings"]
        q0 = rings[0]
        wall = min(q0["cap"]["x1"] - q0["cap"]["x0"], q0["cap"]["y1"] - q0["cap"]["y0"]) / 2 - cp["socket_d"].val / 2
        c.need(wall >= 0.8 - 1e-9, f"the walls of the button caps would be only {wall:.2f} mm thick (0.8 needed): make the rings larger (style.ring_h) or case.cap_fit smaller")
        c.need(num(k.hole_lead) <= num(k.face_t) - 0.8, f"case.hole_lead = {k.hole_lead:g} leaves less than 0.8 mm of straight button hole: reduce it")
        for a_, b_ in zip(rings, rings[1:]):
            gap = b_["flange"]["x0"] - a_["flange"]["x1"]
            c.need(gap >= 0.8, f"the rims of the {a_['name']} and {b_['name']} button caps come within {gap:.2f} mm of each other: reduce case.cap_flange_w")
        for q in rings:
            r = q["flange"]
            room = min(r["x0"] - f["in_x0"].val, f["in_x1"].val - r["x1"], r["y0"] - f["in_y0"].val, f["in_y1"].val - r["y1"])
            c.need(room >= num(k.board_clearance) + 0.3, f"the rim of the {q['name']} button cap comes within {room:.2f} mm of the inside of the front shell's wall")
            near = r["x1"] > num(o.mod_x0) - 0.5 and r["x0"] < num(o.mod_x1) + 0.5 and r["y1"] > num(o.mod_y0) - 0.5
            c.need(not near, f"the rim of the {q['name']} button cap reaches over the OLED module: reduce style.ring_h or case.cap_flange_w")
            for name, xs, ys in f["holds"]:
                apart = max(num(xs[0]) - r["x1"], r["x0"] - num(xs[1]), num(ys[0]) - r["y1"], r["y0"] - num(ys[1]))
                c.need(apart >= 0.5, f"the rim of the {q['name']} button cap touches the hold-down '{name}'")
        return
    # ---- button collars (finger-dish case) and guard rings
    if d["dish"]:
        for q in d["style"]["rings"]:
            r = q["collar"]
            near_oled = r["x1"] > num(o.mod_x0) - 0.3 and r["x0"] < num(o.mod_x1) + 0.3 and r["y1"] > num(o.mod_y0) - 0.3
            c.need(not near_oled or f["z_collar"].val >= num(o.glass_z1) + 0.3, f"the {q['name']} button's inner collar reaches over the OLED module and would touch it: reduce style.ring_h or style.collar_margin")
            c.need(min(r["x1"] - r["x0"], r["y1"] - r["y0"]) >= d["hole_d"].val + 2 * num(k.hole_lead) + 1.6, "the thicker face round each button hole must be at least the hole diameter + 2 x case.hole_lead + 1.6 mm wide (style.collar_margin)")
    guide = d["z_front_out"].val - (num(k.dish_depth) if d["dish"] else 0) - f["z_hole_in"].val - num(k.hole_lead)      # straight length of the hole
    c.need(num(k.hole_lead) >= 0, f"case.hole_lead = {k.hole_lead:g} cannot be negative (0 = no countersink)")
    c.need(guide >= 0.6, f"case.hole_lead = {k.hole_lead:g} leaves only {guide:.2f} mm of straight button hole (it needs 0.6): reduce it")
    for (n1, x1, y1), (n2, x2, y2) in zip(buttons(p), buttons(p)[1:]):
        c.need(math.hypot(num(x2) - num(x1), num(y2) - num(y1)) - d["hole_d"].val - 2 * num(k.hole_lead) >= 1.0, f"the countersinks of the {n1} and {n2} button holes run into each other (case.hole_lead)")
    if d["guard"]:
        c.need(num(k.guard_wall) >= 0.8, "case.guard_wall must be at least 0.8 mm")
        c.need(f["guard_h"].val > 0.3, "case.guard_leave is larger than the plunger protrusion: the guard ring would have no height")
        c.warn(False, f"the plungers stand {d['proud']:.2f} mm proud, so a {f['guard_h']:.2f} mm guard ring is added round each button hole: the front shell then no longer lies flat on its outer face "
                      f"(print it with supports under the face, or lower the plungers / thicken the front with case.clear_front)")


# =====================================================================================================================
# 4. derived numbers every stage shares
# =====================================================================================================================
def derive(p):
    """The key numbers of the case, each a V (value + expression).  Nested dicts for the features with several
    numbers.  Everything is in the board frame."""
    b, k, o, bt, u, sy = p.board, p.case, p.oled, p.btn, p.usb, p.style
    d = {}
    # cavity (inner wall surfaces) and outer wall surfaces: near walls follow the X=0 / Y=0 board edges, far walls board.x / board.y
    d["cav_x0"], d["cav_x1"] = -k.board_clearance, b.x + k.board_clearance
    d["cav_y0"], d["cav_y1"] = -k.board_clearance, b.y + k.board_clearance
    d["wall_x0"], d["wall_x1"] = d["cav_x0"] - k.wall, d["cav_x1"] + k.wall        # the plain walls: outside of the case at the waists
    d["wall_y0"], d["wall_y1"] = d["cav_y0"] - k.wall, d["cav_y1"] + k.wall
    d["out_x0"], d["out_x1"] = d["wall_x0"] - sy.grow, d["wall_x1"] + sy.grow      # outermost surfaces: the shoulders
    d["out_y0"], d["out_y1"] = d["wall_y0"] - sy.grow, d["wall_y1"] + sy.grow
    d["out_w"], d["out_l"] = d["out_x1"] - d["out_x0"], d["out_y1"] - d["out_y0"]
    # front: ceiling over the tallest fixed part, then the face
    d["z_front_tallest"] = vmax(o.stub_z1, o.glass_z1, bt.z_body)
    d["z_front_in"] = d["z_front_tallest"] + k.clear_front
    d["z_front_out"] = d["z_front_in"] + k.face_t
    # shallow pocket in the inside of the front face over the OLED header stubs (the tallest fixed part)
    m = k.hdr_pocket_margin
    lit_top = o.lit_yc + k.window_h / 2 + vmax(k.window_chamfer - k.hdr_pocket_d, k.window_chamfer * 0)     # window edge at the pocket's depth; the pocket stays 0.8 from it
    d["hdr_pocket"] = {"x0": o.stub_x0 - m, "x1": o.stub_x1 + m, "y0": vmax(o.stub_y0 - m, lit_top + 0.8), "y1": o.stub_y1 + m, "z1": d["z_front_in"] + k.hdr_pocket_d}
    d["hdr_air"] = d["z_front_in"] - o.stub_z1 + (k.hdr_pocket_d if num(k.hdr_pocket_d) > 0 else 0)
    # back: floor behind the deepest part (XIAO pin tips with clear_back, battery + antenna with batt_free)
    d["d_back_in"] = vmax(p.xiao.pin_tip_d + k.clear_back, p.ant.d_max + k.batt_free, p.xiao.can_d + k.clear_back)
    d["z_back_in"] = -(b.t + d["d_back_in"])
    d["z_back_out"] = d["z_back_in"] - k.face_t
    d["out_t"] = d["z_front_out"] - d["z_back_out"]
    d["z_split"] = k.z_split * 1
    # plungers
    d["hole_d"] = bt.plunger_d + k.hole_clear
    d["proud"] = bt.z_tip - d["z_front_out"]                    # nominal height of the tip above the outer front face
    d["proud_min"], d["proud_max"] = d["proud"] - bt.z_tip_u, d["proud"] + bt.z_tip_u
    d["caps"] = num(k.cap_on) >= 0.5                            # square button caps on the plungers?
    d["dish"] = not d["caps"] and d["proud"].val < num(k.dish_below)       # without caps: shallow finger dish needed?
    d["guard"] = not d["caps"] and d["proud"].val > num(k.guard_above)     # without caps: low guard ring needed?
    # the caps: a rim under the front face keeps them inside; its height follows from the front face, the blind hole over the
    # plunger from the plunger's height, so a wrong btn.z_tip only changes the caps, never the shells
    c1 = d["z_front_in"] - bt.z_tip_u - k.cap_air
    d["cap"] = {"z0": c1 - k.cap_flange_t, "z1": c1, "z_socket": bt.z_tip * 1, "z_top": vmax(bt.z_tip + k.cap_top_t, d["z_front_out"] + sy.ring_top + k.cap_proud), "socket_d": bt.plunger_d + k.cap_fit}
    # what a finger pushes, above the surface it rests on, at the low end of the plunger's tolerance
    d["press_room_min"] = (d["cap"]["z_top"] - bt.z_tip_u - d["z_front_out"] - sy.ring_top if d["caps"] else d["proud_min"] + (k.dish_depth if d["dish"] else 0))
    # display window, centred on the lit area
    d["window"] = {"x0": o.lit_xc - k.window_w / 2, "x1": o.lit_xc + k.window_w / 2,
                   "y0": o.lit_yc - k.window_h / 2, "y1": o.lit_yc + k.window_h / 2}
    # USB opening in the -X wall, centred on the socket
    zc = -(b.t + u.dc)
    d["usb_open"] = {"yc": u.yc * 1, "zc": zc, "y0": u.yc - k.usb_open_w / 2, "y1": u.yc + k.usb_open_w / 2,
                     "z0": zc - k.usb_open_h / 2, "z1": zc + k.usb_open_h / 2}
    d["usb_recess"] = u.x_mouth - d["wall_x0"]                  # socket mouth behind the outer wall surface (the opening lies in the waist)
    # the waists must hold the USB opening (left) and the microphone's rim pocket (right): they grow if one of them moves
    mic_r = p.mic.dia / 2 + k.mic_relief_side
    d["waist_y0"] = vmin(sy.waist_y0 * 1, d["usb_open"]["y0"] - 2.0, p.mic.yc - mic_r - 1.5)
    d["waist_y1"] = vmax(sy.waist_y1 * 1, d["usb_open"]["y1"] + 2.0, p.mic.yc + mic_r + 1.5)
    # BOOT push pin: from the inside of the back face down to boot_pin_gap above the button cap
    z_tip = -(b.t + p.boot.d_top + k.boot_pin_gap)
    d["boot_pin"] = {"z_shank": z_tip - k.boot_pin_tip_len,           # the shank ends here, the slim tip goes on to z_tip
                     "x": p.boot.x * 1, "y": p.boot.y * 1, "z_button_top": -(b.t + p.boot.d_top),
                     "z_tip": -(b.t + p.boot.d_top + k.boot_pin_gap), "length": d["d_back_in"] - p.boot.d_top - k.boot_pin_gap}
    d["reset"] = {"x": p.reset.x * 1, "y": p.reset.y * 1, "z_button_top": -(b.t + p.reset.d_top)}
    d["led"] = {"x": p.led.x * 1, "y": p.led.y * 1, "z_top": -(b.t + p.led.d)}
    # mic sound port
    d["mic_port"] = {"x": p.mic.port_x * 1, "y": p.mic.port_y * 1, "z_face": -(b.t + p.mic.d_face),
                     "z_tube_end": -(b.t + p.mic.d_face + k.mic_tube_gap), "tube_len": d["d_back_in"] - p.mic.d_face - k.mic_tube_gap,
                     "tube_od": k.mic_tube_id + k.mic_tube_wall * 2,
                     # over the microphone's solder pads the tube ends mic_tube_gap behind the solder instead
                     "z_over_pads": -(b.t + p.mic.d_max + k.mic_tube_gap),
                     "pad_y_low": p.mic.yc - p.mic.pad_bot + k.mic_tube_pad_margin,      # tube is cut short below this Y ...
                     "pad_y_high": p.mic.yc + p.mic.pad_top - k.mic_tube_pad_margin}     # ... and above this Y
    derive_back(p, d)
    derive_front(p, d)
    d["style"] = style_layout.layout(p, d)                       # outlines of the look: bevels, panel lines, recesses, grille ...
    return d


WALL_OVERLAP = 0.2      # how far an added piece reaches into the wall / floor it is joined to (so it fuses)


def derive_back(p, d):
    """Layout of the back shell (tray) and of the joint both shells share.  Used by validate_case(),
    build_back_shell(), the report, and by the front shell builder for the mating half of the joint.

    THE JOINT (decided in the back-shell stage):
      * split plane Z = case.z_split.  The back shell's side wall is plain, full thickness, up to the split.
      * the FRONT shell carries a tongue (case.lip_w thick, case.lip_h deep) that slides down INSIDE the back
        shell's wall with case.lip_gap of air; its tip stays above the board front face.
      * the tongue carries snap beads (45 degree ridges) on its outer face; the back shell's wall has matching grooves
        (d['snaps']).  A fingernail / coin slot in the button-end rims (d['pry'], half in each shell) opens it again.
      * the USB notch in the back shell's -X wall is open up to the split; the front shell's bridge tab fills it
        from the top of the USB opening (d['usb_open']['z1']) up to the split."""
    b, k = p.board, p.case
    ov = WALL_OVERLAP
    d["z_board_back"] = -b.t
    # ---- board support posts: columns from the floor to the board's back face, standing against the wall and
    # reaching case.ledge_w under the board edge.  (name, X span, Y span, board edge it supports)
    lw, ll = k.ledge_w, k.ledge_len
    left, right = (d["cav_x0"] - ov, lw * 1), (b.x - lw, d["cav_x1"] + ov)
    low, high = (d["cav_y0"] - ov, lw * 1), (b.y - lw, d["cav_y1"] + ov)
    # the supports at the far (OLED / right) edges reach further in, so a board that is up to case.short_y / short_x
    # smaller than board.y / board.x still rests on them.  Only posts that do not stand against a snap wall get longer.
    right_in, high_in = (b.x - lw - k.short_x, right[1]), (b.y - lw - k.short_y, high[1])
    d["posts"] = [
        ("corner_bl", left, low, "left+bottom"), ("corner_br", right_in, low, "right+bottom"),
        ("corner_tl", left, high, "left+top"), ("corner_tr", right, high, "right+top"),
        ("bottom_a", (k.sup_bottom_xa - ll / 2, k.sup_bottom_xa + ll / 2), low, "bottom"),
        ("bottom_b", (k.sup_bottom_xb - ll / 2, k.sup_bottom_xb + ll / 2), low, "bottom"),
        ("top", (k.sup_top_x - ll / 2, k.sup_top_x + ll / 2), high_in, "top"),
        ("top_b", (k.sup_top_xb - ll / 2, k.sup_top_xb + ll / 2), high_in, "top"),
        # this one stands beside the lower right clip: it keeps post_gap away from the wall, so the wall can spring there
        ("right", (right_in[0], d["cav_x1"] - k.post_gap), (k.sup_right_y - ll / 2, k.sup_right_y + ll / 2), "right"),
    ]
    # ---- pocket in the +X wall for the microphone rim (it may overhang the right board edge); open to the split
    m = p.mic
    d["mic_relief"] = {"x1": b.x + m.rim_over + k.mic_relief_margin,
                       "y0": m.yc - m.dia / 2 - k.mic_relief_side, "y1": m.yc + m.dia / 2 + k.mic_relief_side,
                       "z0": -(b.t + m.d_max + k.mic_relief_below)}
    d["mic_relief"]["wall_left"] = d["wall_x1"] - d["mic_relief"]["x1"]
    # ---- joint: tongue of the front shell (envelope the back shell must keep free) and the snap grooves
    d["tongue"] = {"z_tip": d["z_split"] - k.lip_h, "z_root": d["z_split"] * 1,
                   "outer_inset": k.lip_gap * 1,                    # tongue outer face = cavity wall moved inward by this
                   "inner_inset": k.lip_gap + k.lip_w,              # tongue inner face
                   # outer corner radius of the tongue: concentric with the cavity corner, but never smaller than
                   # its lead-in slope needs to run round the corner (a larger radius only widens the gap there)
                   "corner_r": vmax(k.cavity_r - k.lip_gap, k.lip_lead_w + 0.1)}
    # A bead is a ridge along Y with 45 degree flanks and a flat crest (case.snap_crest); the groove is the same shape
    # moved outward by case.snap_clear on every face.  45 degrees prints without droop and is the lead-in both ways.
    zc = d["z_split"] - k.lip_h + k.snap_z
    c_ = k.snap_clear
    d["snap"] = {"bead_d": k.snap_h * 2 + k.snap_crest,                                   # height (along Z) of a bead at its root
                 "bead_crest": k.snap_crest * 1,
                 "groove_d": k.snap_crest + (k.snap_h - k.lip_gap) * 2 + c_ * (2 * math.sqrt(2)),    # height of a groove at the wall face
                 "groove_floor": k.snap_crest + c_ * (2 * (math.sqrt(2) - 1)),              # height of its flat floor
                 "bead_len": k.snap_len * 1, "groove_len": k.snap_len + k.snap_end_clear * 2, "z": zc,
                 "groove_depth": k.snap_h + c_ - k.lip_gap,                               # into the wall, from the cavity wall face
                 "catch": k.snap_h - k.lip_gap}                                         # how far a bead reaches behind the wall face
    # along Y every snap gets the free stretch of its wall [lo, hi] (between the corners, the USB notch and the
    # microphone pocket); it is moved, and if need be shortened, to stay inside it
    uo, mr, full = d["usb_open"], d["mic_relief"], d["snap"]["groove_len"]
    # (the upper ones end 1 mm short of the relief cut beside them, see style_layout.py: body["slits"])
    end_lo, end_hi = d["cav_y0"] + k.cavity_r + 1.0, b.y - k.ledge_w - 0.05 - p.style.flex_slit - 1.0
    snaps = []
    for name, want in (("low", k.snap_y_low * 1), ("high", b.y - k.snap_top_inset)):
        for side, wall, sg, wx, n0, n1 in (("left", "-X", -1, d["cav_x0"], uo["y0"] - 1.5, uo["y1"] + 1.0),
                                           ("right", "+X", 1, d["cav_x1"], mr["y0"] - 1.0, mr["y1"] + 0.6)):
            lo, hi = (end_lo, n0) if name == "low" else (n1, end_hi)
            glen = vmin(full, hi - lo)
            y = vmin(vmax(want, lo + glen / 2), hi - glen / 2)
            snaps.append({"name": f"{side}_{name}", "wall": wall, "sg": sg, "x": wx * 1, "y": y, "z": zc, "z_groove": zc - k.snap_pull, "want_y": want,
                          "groove_len": glen, "bead_len": glen - k.snap_end_clear * 2,
                          "x_tongue": wx - k.lip_gap * sg, "x_crest": wx + (k.snap_h - k.lip_gap) * sg, "x_floor": wx + d["snap"]["groove_depth"] * sg})
    d["snaps"] = snaps
    # ---- fingernail / coin slot at the split line, button-end wall, centred
    cx = (d["out_x0"] + d["out_x1"]) / 2
    d["pry"] = {"x0": cx - k.pry_w / 2, "x1": cx + k.pry_w / 2, "y1": d["out_y0"] + k.pry_depth, "z0": d["z_split"] - k.pry_h,
                "fy1": d["out_y0"] + k.pry_front_depth, "fz1": d["z_split"] + k.pry_front_h}       # its other half in the front shell's rim
    # ---- BOOT flexure tab in the back face: runs along X, free end near the BOOT button, hinge on the microphone side
    t = {"x_free": p.boot.x - k.boot_pin_from_tip}
    t["x_hinge"] = t["x_free"] + k.boot_tab_len
    # centred on the button, but its upper edge stays boot_tab_pin_gap short of the XIAO pin row on the OLED-end side
    t["y1"] = vmin(p.boot.y + k.boot_tab_w / 2, p.xiao.pin_yb - p.xiao.pin_env / 2 - k.boot_tab_pin_gap)
    t["y0"] = t["y1"] - k.boot_tab_w
    t["yc"] = t["y1"] - k.boot_tab_w / 2
    t["slot"] = k.boot_tab_slot * 1
    t["lever"] = k.boot_tab_len - k.boot_pin_from_tip             # hinge to push pin
    # Bending of the tab: a cantilever, thinned over the hinge length Lh, pushed at the lever a.  Small-deflection beam
    # formula; "strain" is the stretch of the plastic at the hinge per mm of travel, "stiff" the force per mm for PETG.
    a_, lh_, ht = num(t["lever"]), num(k.boot_hinge_len), num(k.boot_hinge_t)
    flex = a_ ** 3 - max(a_ - lh_, 0) ** 3 * (1 - (ht / num(k.face_t)) ** 3)
    t["strain_per_mm"] = 1.5 * a_ * ht / flex
    t["n_per_mm"] = 3 * 2000 * (num(k.boot_tab_w) * ht ** 3 / 12) / flex
    t["press"] = k.boot_pin_gap + p.boot.travel                   # how far the pin must move to click the button
    d["tab"] = t
    # ---- keyring lug on the OLED-end (+Y) wall, flush with the back face
    lug = {"x": cx + k.lug_x_offset, "r": k.lug_hole / 2 + k.lug_ring, "hole_y": d["out_y1"] + k.lug_land + k.lug_hole / 2,
           "z0": d["z_back_out"] * 1, "z1": d["z_back_out"] + k.lug_t}
    lug["y_end"] = lug["hole_y"] + lug["r"]
    # outline: the round eye blends into the straight top edge through two hollow curves of radius lug_flare that touch
    # both of them smoothly.  half = where such a curve meets the edge, (tx, ty) = where it meets the eye (from the lug's middle)
    r_, rf, rise = num(lug["r"]), max(num(k.lug_flare), 0.1), num(lug["hole_y"]) - num(d["out_y1"])
    lug["half"] = math.sqrt(max((rf + r_) ** 2 - (rf - rise) ** 2, 0.0))
    lug["tx"], lug["ty"] = lug["half"] * r_ / (rf + r_), num(lug["hole_y"]) + (rf - rise) * r_ / (rf + r_)
    lug["root"] = d["out_y1"] - p.style.back_bevel - ov           # its root starts inside the wall and covers the bevel of the back face
    d["lug"] = lug
    d["out_l_lug"] = lug["y_end"] - d["out_y0"]
    # ---- RESET guide sleeve
    d["reset"]["guide_od"] = k.reset_hole_d + k.reset_guide_wall * 2
    d["reset"]["z_guide_tip"] = d["reset"]["z_button_top"] - k.reset_guide_gap
    d["reset"]["guide_h"] = d["reset"]["z_guide_tip"] - d["z_back_in"]
    d["reset"]["guide"] = num(k.reset_guide_on) >= 0.5 and d["reset"]["guide_h"].val >= 0.4       # a shorter sleeve is not worth printing


def front_keepouts(p):
    """[(name, x0, x1, y0, y1)] plain numbers: areas of the board's FRONT face a hold-down must not land on.
    The whole pad field counts (empty pads are tinned and stand a little proud), plus the parts that reach
    beyond it."""
    b, o, m = p.board, p.oled, p.mic
    half = num(b.pad) / 2
    gx1 = num(b.grid_x0) + (num(b.grid_cols) - 1) * num(b.pitch)
    gy1 = num(b.grid_y0) + (num(b.grid_rows) - 1) * num(b.pitch)
    return [("the solder-pad field", num(b.grid_x0) - half, gx1 + half, num(b.grid_y0) - half, gy1 + half),
            ("the OLED module", num(o.mod_x0), num(o.mod_x1), num(o.mod_y0), num(o.mod_y1)),
            ("the microphone wire joints", num(m.joint_x) - 1.0, num(m.joint_x) + 1.0, num(m.joint_y0) - 1.0, num(m.joint_y1) + 1.0)]


def derive_front(p, d):
    """Layout of the front shell (bezel) = the mating half of the joint defined in derive_back().

      * outer outline and corner radius as the back shell; Z from the split up to the outer front face
      * its side wall is thicker than the back shell's: it continues inward to the tongue's inner face
        (d['front']['in_*']), so the tongue is simply the inner part of that wall carried on below the split
      * hold-downs: one above every back-shell support post whose footprint on the FRONT face is free of solder
        pads and parts (front_keepouts); they stop case.hold_gap above the board
      * bridge tab: hangs from the rim into the back shell's USB notch, down to the top of the plug opening"""
    k = p.case
    ov = WALL_OVERLAP
    tg, uo = d["tongue"], d["usb_open"]
    f = {}
    f["tg_x0"], f["tg_x1"] = d["cav_x0"] + tg["outer_inset"], d["cav_x1"] - tg["outer_inset"]      # tongue outer face
    f["tg_y0"], f["tg_y1"] = d["cav_y0"] + tg["outer_inset"], d["cav_y1"] - tg["outer_inset"]
    f["in_x0"], f["in_x1"] = d["cav_x0"] + tg["inner_inset"], d["cav_x1"] - tg["inner_inset"]      # tongue inner face = front cavity wall
    f["in_y0"], f["in_y1"] = d["cav_y0"] + tg["inner_inset"], d["cav_y1"] - tg["inner_inset"]
    f["wall_t"] = k.wall + tg["inner_inset"]                     # side wall thickness above the split
    f["over_board"] = tg["inner_inset"] - k.board_clearance      # how far the tongue reaches in over the board edge
    f["z_lead"] = tg["z_tip"] + k.lip_lead                       # the tongue's lead-in chamfer ends here
    f["z_hold"] = k.hold_gap * 1                                 # underside of the hold-downs
    f["z_collar"] = d["z_front_in"] - k.collar_h                 # underside of the button collars (dish only)
    f["z_hole_in"] = f["z_collar"] if d["dish"] else d["z_front_in"] * 1      # where a plunger enters its hole from inside
    f["tab"] = {"x0": d["wall_x0"] * 1, "x1": d["cav_x0"] * 1, "y0": uo["y0"] + k.usb_tab_gap, "y1": uo["y1"] - k.usb_tab_gap,
                "z0": uo["z1"] * 1, "z1": d["z_split"] * 1}
    # ---- hold-downs above the back shell's posts
    keep = front_keepouts(p)
    margin = num(k.hold_margin)
    holds, skipped = [], []
    for name, xs, ys, _edge in d["posts"]:
        x0 = xs[0] if num(xs[0]) > f["in_x0"].val - ov else f["in_x0"] - ov      # clipped to the front shell's wall
        x1 = xs[1] if num(xs[1]) < f["in_x1"].val + ov else f["in_x1"] + ov
        y0 = ys[0] if num(ys[0]) > f["in_y0"].val - ov else f["in_y0"] - ov
        y1 = ys[1] if num(ys[1]) < f["in_y1"].val + ov else f["in_y1"] + ov
        clear_oled = p.oled.mod_y1 + k.hold_margin * 2           # the long top posts reach below the OLED module: stop short of it
        if _edge == "top" and num(y0) < num(clear_oled) and num(x0) < num(p.oled.mod_x1) and num(x1) > num(p.oled.mod_x0):
            y0 = clear_oled
        hit = [kn for kn, kx0, kx1, ky0, ky1 in keep
               if num(x0) < kx1 + margin and num(x1) > kx0 - margin and num(y0) < ky1 + margin and num(y1) > ky0 - margin]
        if hit:
            skipped.append((name, hit[0]))
        else:
            holds.append((name, (x0, x1), (y0, y1)))
    f["holds"], f["holds_skipped"] = holds, skipped
    # ---- low guard ring round each button hole (only when the plungers stand far out of the face)
    f["guard_h"] = d["proud"] - k.guard_leave
    d["z_front_top"] = d["z_front_out"] + f["guard_h"] if d["guard"] else d["z_front_out"] * 1      # highest point of the front shell
    d["front"] = f


def derived_lines(p, d):
    """The derived numbers as text (report + notes for the next engineer)."""
    k = p.case
    L = []
    a = L.append
    a(f"board cavity      X {d['cav_x0']:.2f}..{d['cav_x1']:.2f}   Y {d['cav_y0']:.2f}..{d['cav_y1']:.2f}   (board {p.board.x:g} x {p.board.y:g} + {k.board_clearance:g} per side)")
    a(f"outer walls       X {d['out_x0']:.2f}..{d['out_x1']:.2f}   Y {d['out_y0']:.2f}..{d['out_y1']:.2f}   (shoulders; at the waists Y {d['waist_y0']:.1f}..{d['waist_y1']:.1f} the plain wall X {d['wall_x0']:.2f} / {d['wall_x1']:.2f}, {k.wall:g} thick)")
    a(f"look              corners cut {p.style.corner_cut:g} at 45 degrees; bevel {p.style.front_bevel:g} on the front, {p.style.back_bevel:g} on the back; flex slots {p.style.flex_slot:g} wide behind the shoulders, outer skin {d['style']['body']['skin']:.2f}")
    a(f"front             tallest fixed part Z {d['z_front_tallest']:.2f}, inner ceiling Z {d['z_front_in']:.2f}, outer face Z {d['z_front_out']:.2f}")
    a(f"back              XIAO pin tips at depth {p.xiao.pin_tip_d:g} (+{k.clear_back:g}), battery + antenna at {p.ant.d_max:g} (+{k.batt_free:g}) -> inner floor at depth {d['d_back_in']:.2f} = Z {d['z_back_in']:.2f}, outer face Z {d['z_back_out']:.2f}")
    a(f"                  free space behind battery + antenna: {d['d_back_in'].val - num(p.ant.d_max):.2f} mm (behind the bare cell face: {d['d_back_in'].val - num(p.bat.d_out):.2f})")
    a(f"split plane       Z {d['z_split']:.2f}   (front cavity height above it {d['z_front_in'].val - d['z_split'].val:.2f}, back cavity depth below it {d['z_split'].val - d['z_back_in'].val:.2f})")
    a(f"outer size        {d['out_w']:.2f} (X) x {d['out_l']:.2f} (Y, without the keyring lug) x {d['out_t']:.2f} (Z) mm")
    q0 = d["style"]["rings"][0]
    size = lambda r: f"{r['x1'] - r['x0']:.1f} x {r['y1'] - r['y0']:.1f}"                              # noqa: E731
    if d["caps"]:
        a(f"button caps       {size(q0['cap'])} in holes of {size(q0['mouth'])}; top at Z {d['cap']['z_top']:.2f} = {d['cap']['z_top'].val - q0['top_z']:.2f} above the gold rings; rim {size(q0['flange'])} at Z {d['cap']['z0']:.2f}..{d['cap']['z1']:.2f}, "
          f"{d['z_front_in'].val - d['cap']['z1'].val:.2f} under the front face and {d['cap']['z0'].val - num(p.btn.z_body):.2f} above the switch bodies")
    a(f"plunger           " + (f"hole diameter {d['hole_d']:.2f}; " if not d["caps"] else "") + f"tip {d['proud']:+.2f} mm proud of the outer front face (range {d['proud_min']:+.2f} .. {d['proud_max']:+.2f})"
      + (f" -> finger dish {k.dish_depth:g} deep (tip {d['press_room_min']:.2f} above the dish floor at worst)" if d["dish"] else "")
      + (" -> guard ring" if d["guard"] else ""))
    w = d["window"]
    a(f"display window    X {w['x0']:.2f}..{w['x1']:.2f}   Y {w['y0']:.2f}..{w['y1']:.2f}")
    uo = d["usb_open"]
    a(f"USB opening       -X wall, Y {uo['y0']:.2f}..{uo['y1']:.2f}, Z {uo['z0']:.2f}..{uo['z1']:.2f} (centre Y {uo['yc']:.2f}, Z {uo['zc']:.2f}); socket mouth {d['usb_recess']:.2f} behind the outer wall surface")
    bp = d["boot_pin"]
    a(f"BOOT push pin     axis X {bp['x']:.2f}, Y {bp['y']:.2f}; button top Z {bp['z_button_top']:.2f}; pin tip Z {bp['z_tip']:.2f}; pin length from the inner back face {bp['length']:.2f} ({k.boot_pin_d:g} dia, last {k.boot_pin_tip_len:g} mm {k.boot_pin_tip_d:g} dia)")
    a(f"RESET pinhole     X {d['reset']['x']:.2f}, Y {d['reset']['y']:.2f} (button top Z {d['reset']['z_button_top']:.2f})"
      + (f"; guide sleeve {d['reset']['guide_h']:.2f} long, ends at Z {d['reset']['z_guide_tip']:.2f}" if d["reset"].get("guide") else ""))
    a(f"charge LED        X {d['led']['x']:.2f}, Y {d['led']['y']:.2f} (top Z {d['led']['z_top']:.2f})")
    mp = d["mic_port"]
    a(f"mic sound port    X {mp['x']:.2f}, Y {mp['y']:.2f}; labelled face Z {mp['z_face']:.2f}; tube end Z {mp['z_tube_end']:.2f}; tube length from the inner back face {mp['tube_len']:.2f}")
    t = d["tab"]
    a(f"BOOT flexure tab  X {t['x_free']:.2f} (free end) .. {t['x_hinge']:.2f} (hinge), Y {t['y0']:.2f}..{t['y1']:.2f}, slot {t['slot']:g}; hinge {k.boot_hinge_t:g} thick over {k.boot_hinge_len:g}; "
      f"pin {t['lever']:.1f} from the hinge, moves {t['press']:.2f} to click")
    mr = d["mic_relief"]
    a(f"mic rim pocket    +X wall cut back to X {mr['x1']:.2f} (wall left {mr['wall_left']:.2f}) over Y {mr['y0']:.2f}..{mr['y1']:.2f}, from Z {mr['z0']:.2f} up to the split")
    a("board supports    top at Z {:.2f} (board back face): ".format(d["z_board_back"].val)
      + "; ".join(f"{n} X {x[0]:.1f}..{x[1]:.1f} Y {y[0]:.1f}..{y[1]:.1f}" for n, x, y, _ in d["posts"]))
    lg = d["lug"]
    a(f"keyring lug       centre X {lg['x']:.2f}, hole {k.lug_hole:g} at Y {lg['hole_y']:.2f}, outer radius {lg['r']:.2f}, ends at Y {lg['y_end']:.2f}, Z {lg['z0']:.2f}..{lg['z1']:.2f}; "
      f"case length with the lug {d['out_l_lug']:.2f}")
    f = d["front"]
    a(f"front shell       side wall {f['wall_t']:.2f} thick above the split (inner face X {f['in_x0']:.2f}..{f['in_x1']:.2f}, Y {f['in_y0']:.2f}..{f['in_y1']:.2f}); "
      f"air over the OLED header stubs {d['hdr_air']:.2f} (with the {k.hdr_pocket_d:g} deep pocket over them), over the glass {d['z_front_in'].val - num(p.oled.glass_z1):.2f}")
    a(f"hold-downs        underside Z {f['z_hold']:.2f} ({k.hold_gap:g} above the board): "
      + "; ".join(f"{n} X {num(x[0]):.2f}..{num(x[1]):.2f} Y {num(y[0]):.2f}..{num(y[1]):.2f}" for n, x, y in f["holds"])
      + ("   (none above " + ", ".join(f"{n}: {why} is there" for n, why in f["holds_skipped"]) + ")" if f["holds_skipped"] else ""))
    tb = f["tab"]
    a(f"USB bridge tab    X {tb['x0']:.2f}..{tb['x1']:.2f}, Y {tb['y0']:.2f}..{tb['y1']:.2f}, hangs from the rim down to Z {tb['z0']:.2f} ({num(tb['z1']) - num(tb['z0']):.2f} long)")
    return L


def joint_lines(p, d):
    """The mating interface of the two shells as text: what the back shell provides and what the front shell
    must bring.  Printed in the report so the two halves are built from the same numbers."""
    k = p.case
    tg, sn, uo, pr = d["tongue"], d["snap"], d["usb_open"], d["pry"]
    L = []
    a = L.append
    a(f"split plane Z {d['z_split']:.2f}: back shell = Z {d['z_back_out']:.2f}..{d['z_split']:.2f}, front shell = Z {d['z_split']:.2f}..{d['z_front_out']:.2f}; rims meet flat, full wall thickness {k.wall:g}")
    a(f"back shell: plain wall, inner face = board cavity X {d['cav_x0']:.2f}..{d['cav_x1']:.2f}, Y {d['cav_y0']:.2f}..{d['cav_y1']:.2f}, corner radius {k.cavity_r:g}")
    a(f"front shell tongue (built): outer face {tg['outer_inset']:.2f} inside the cavity wall (X {d['cav_x0'].val + tg['outer_inset'].val:.2f}..{d['cav_x1'].val - tg['outer_inset'].val:.2f}, "
      f"Y {d['cav_y0'].val + tg['outer_inset'].val:.2f}..{d['cav_y1'].val - tg['outer_inset'].val:.2f}, corner radius {tg['corner_r']:.2f}), "
      f"{k.lip_w:g} thick (inner face {tg['inner_inset']:.2f} inside the cavity wall), from Z {tg['z_root']:.2f} down to Z {tg['z_tip']:.2f}; "
      f"lead-in: the lowest {k.lip_lead:g} mm of its outer face slopes {k.lip_lead_w:g} inward")
    a(f"snap grooves in the back shell wall (built): 45 degree flanks, {sn['groove_d']:.2f} high at the wall face, {sn['groove_depth']:.2f} deep, centre line at Z {sn['z'].val - num(k.snap_pull):.2f}:")
    for q in d["snaps"]:
        a(f"    {q['name']:<11} {q['wall']} wall, centre Y {q['y']:.2f}, {q['groove_len']:.2f} long (bead {q['bead_len']:.2f})" + (f"   (moved from Y {q['want_y']:.2f} to stay clear of the neighbouring cut-out)" if abs(q["y"].val - q["want_y"].val) > 1e-6 else ""))
    a(f"front shell snap beads (built): 45 degree flanks, {k.snap_crest:g} wide crest, {k.snap_h:g} high, centre line at Z {sn['z']:.2f}, {k.snap_pull:g} higher than their grooves so the halves do not rattle; they reach {sn['catch']:.2f} behind the wall face")
    a(f"USB notch in the back shell's -X wall (built): Y {uo['y0']:.2f}..{uo['y1']:.2f}, through the wall X {d['wall_x0']:.2f}..{d['cav_x0']:.2f} (waist), from Z {uo['z0']:.2f} up to the split")
    a(f"front shell bridge tab (built): fills the notch from Z {uo['z1']:.2f} to Z {d['z_split']:.2f}, Y {uo['y0'].val + num(k.usb_tab_gap):.2f}..{uo['y1'].val - num(k.usb_tab_gap):.2f} ({k.usb_tab_gap:g} gap per side), in the wall thickness; "
      f"lower corners rounded {k.usb_tab_lead:g} as a lead-in")
    a(f"fingernail slot (built, back shell): button-end wall, X {pr['x0']:.2f}..{pr['x1']:.2f}, Z {pr['z0']:.2f}..{d['z_split']:.2f}, {k.pry_depth:g} deep from the outside; its other half in the front shell's rim: up to Z {pr['fz1']:.2f}, {k.pry_front_depth:g} deep")
    a(f"board: rests on the back shell's posts at Z {d['z_board_back']:.2f}; front face at Z 0; the front shell's hold-downs come down to Z {num(k.hold_gap):.2f}")
    return L


# =====================================================================================================================
# 5. Script: the SolidCraft command list + geometry helpers
# =====================================================================================================================
class Script:
    """Collects SolidCraft steps.  Geometry helpers take V or plain numbers (mm) and an `op`:
         op="add"  -> the first call for a body name creates the body, later calls join onto it
         op="cut"  -> cuts from `body` (a name or a list of names)
       Spans are (lo, hi) pairs.  Each helper names its feature `feat` (must be unique)."""

    def __init__(self):
        self.steps = []
        self.bodies = {}        # body name -> {"kind": "hw" | "shell" | ..., "bbox": [[x0,y0,z0],[x1,y1,z1]] of everything added}
        self.features = set()
        self.timeline = []      # names of the timeline entries (features and sketches) in order
        self._group_start = None
        self.looks = {}         # body name -> {"color": "#rrggbb", "opacity": 0..1}

    # -- raw steps
    def add(self, command, **params):
        self.steps.append({"command": command, "params": params})
        return len(self.steps)              # 1-based step number, as SolidCraft reports it

    def names(self, kind):
        return [n for n, b in self.bodies.items() if b["kind"] == kind]

    @property
    def hardware(self):
        return self.names("hw")

    @property
    def shells(self):
        return self.names("shell")

    @property
    def parts(self):
        """The gold and green bodies: glued-on parts and inlays."""
        return self.names("part")

    @property
    def caps(self):
        """The loose button caps: they lie on the plungers and move with them."""
        return self.names("cap")

    # -- bookkeeping
    def _feat(self, feat):
        if feat in self.features:
            raise BuildError(f"generator bug: feature name '{feat}' is used twice")
        self.features.add(feat)
        self.timeline.append(feat)

    def begin_group(self):
        """Start collecting features for a timeline folder (see end_group)."""
        self._group_start = len(self.timeline)

    def end_group(self, name):
        """Put every feature made since begin_group() into one folder of the app's timeline."""
        feats = self.timeline[self._group_start:]
        self._group_start = None
        if feats:
            self.add("timeline.group", name=name, features=feats)

    @staticmethod
    def _span(feat, axis, span):
        lo, hi = span
        if num(hi) - num(lo) <= 1e-6:
            raise BuildError(f"'{feat}' has no size along {axis}: it would run from {num(lo):g} to {num(hi):g}. "
                             f"Check the params.json values this part is built from.")
        return lo, hi, (hi - lo if isinstance(hi, V) or isinstance(lo, V) else float(hi) - float(lo))

    def _op(self, body, op, kind, bbox):
        if op == "cut":
            targets = [body] if isinstance(body, str) else list(body)
            for t in targets:
                if t not in self.bodies:
                    raise BuildError(f"generator bug: cut from unknown body '{t}'")
            return {"operation": "cut", "targets": targets}
        if op != "add":
            raise BuildError(f"generator bug: op must be 'add' or 'cut', not {op!r}")
        if body in self.bodies:
            bb = self.bodies[body]["bbox"]
            for i in range(3):
                bb[0][i] = min(bb[0][i], bbox[0][i])
                bb[1][i] = max(bb[1][i], bbox[1][i])
            return {"operation": "join", "targets": [body]}
        self.bodies[body] = {"kind": kind, "bbox": [list(bbox[0]), list(bbox[1])]}
        return {"operation": "new", "body_name": body}

    # -- primitives
    def box(self, feat, body, x, y, z, op="add", kind="hw"):
        """Axis-aligned box; x, y, z are (lo, hi)."""
        self._feat(feat)
        x0, x1, dx = self._span(feat, "X", x)
        y0, y1, dy = self._span(feat, "Y", y)
        z0, z1, dz = self._span(feat, "Z", z)
        o = self._op(body, op, kind, [[num(x0), num(y0), num(z0)], [num(x1), num(y1), num(z1)]])
        return self.add("solid.box", length=ex(dx), width=ex(dy), height=ex(dz), corner=[ex(x0), ex(y0), ex(z0)], name=feat, **o)

    def cyl(self, feat, body, cx, cy, z, dia, op="add", kind="hw"):
        """Cylinder along Z: centre (cx, cy), z = (lo, hi)."""
        self._feat(feat)
        z0, z1, dz = self._span(feat, "Z", z)
        if num(dia) <= 1e-6:
            raise BuildError(f"'{feat}' has diameter {num(dia):g}: must be positive")
        r = num(dia) / 2
        o = self._op(body, op, kind, [[num(cx) - r, num(cy) - r, num(z0)], [num(cx) + r, num(cy) + r, num(z1)]])
        return self.add("solid.cylinder", diameter=ex(dia), height=ex(dz), base=[ex(cx), ex(cy), ex(z0)], axis="Z", name=feat, **o)

    def cyl_axis(self, feat, body, base, axis, length, dia, op="add", kind="hw"):
        """Cylinder along +X or +Y: base = centre of the starting end [x, y, z], grows `length` along +axis."""
        self._feat(feat)
        if axis not in ("X", "Y"):
            raise BuildError("generator bug: cyl_axis is for axis 'X' or 'Y'; use cyl() for Z")
        if num(length) <= 1e-6 or num(dia) <= 1e-6:
            raise BuildError(f"'{feat}' needs a positive length and diameter (got {num(length):g}, {num(dia):g})")
        r = num(dia) / 2
        bx, by, bz = (num(v) for v in base)
        bb = [[bx, by - r, bz - r], [bx + num(length), by + r, bz + r]] if axis == "X" else [[bx - r, by, bz - r], [bx + r, by + num(length), bz + r]]
        o = self._op(body, op, kind, bb)
        return self.add("solid.cylinder", diameter=ex(dia), height=ex(length), base=[ex(v) for v in base], axis=axis, name=feat, **o)

    def _rounded(self, feat, plane, a, b, r, dist, o, taper=None):
        sk = "sk_" + feat
        self.timeline.insert(len(self.timeline) - 1, sk)          # the sketch comes before its extrude (already listed by _feat)
        self.add("sketch.create", plane=plane, name=sk)
        self.add("sketch.rectangle.rounded", p0=[ex(a[0]), ex(b[0])], p1=[ex(a[1]), ex(b[1])], radius=ex(r))
        self.add("sketch.finish")
        if taper is not None:
            o = dict(o, taper=ex(taper))
        return self.add("solid.extrude", sketch=sk, distance=ex(dist), name=feat, **o)

    def rrect_z(self, feat, body, x, y, r, z, op="add", kind="hw", taper=None):
        """Rounded rectangle in the XY plane (corner radius r), extruded along Z over z = (lo, hi).
        taper (an angle, cuts only): the outline given is the one at z lo and it widens toward z hi by that
        angle from the Z axis (used for the display window's outward chamfer)."""
        self._feat(feat)
        if taper is not None and op != "cut":
            raise BuildError("generator bug: rrect_z(taper=...) is for cuts only (the bounding-box bookkeeping ignores the taper)")
        x0, x1, dx = self._span(feat, "X", x)
        y0, y1, dy = self._span(feat, "Y", y)
        z0, z1, dz = self._span(feat, "Z", z)
        if not 0 < num(r) < min(num(dx), num(dy)) / 2:
            raise BuildError(f"'{feat}': corner radius {num(r):g} must be positive and smaller than half the shorter side ({min(num(dx), num(dy)) / 2:g})")
        o = self._op(body, op, kind, [[num(x0), num(y0), num(z0)], [num(x1), num(y1), num(z1)]])
        plane = {"origin": [0, 0, ex(z0)], "x_dir": [1, 0, 0], "y_dir": [0, 1, 0]}       # extrudes toward +Z
        return self._rounded(feat, plane, (x0, x1), (y0, y1), r, dz, o, taper=taper)

    def rrect_x(self, feat, body, y, z, r, x, op="add", kind="hw"):
        """Rounded rectangle in the YZ plane (corner radius r), extruded along X over x = (lo, hi)."""
        self._feat(feat)
        x0, x1, dx = self._span(feat, "X", x)
        y0, y1, dy = self._span(feat, "Y", y)
        z0, z1, dz = self._span(feat, "Z", z)
        if not 0 < num(r) < min(num(dy), num(dz)) / 2:
            raise BuildError(f"'{feat}': corner radius {num(r):g} must be positive and smaller than half the shorter side ({min(num(dy), num(dz)) / 2:g})")
        o = self._op(body, op, kind, [[num(x0), num(y0), num(z0)], [num(x1), num(y1), num(z1)]])
        plane = {"origin": [ex(x0), 0, 0], "x_dir": [0, 1, 0], "y_dir": [0, 0, 1]}       # sketch x = world Y, sketch y = world Z; extrudes toward +X
        return self._rounded(feat, plane, (y0, y1), (z0, z1), r, dx, o)

    def poly_z(self, feat, body, pts, z, op="add", kind="hw", taper=None, holes=()):
        """Closed polygon in the XY plane (pts = [(x, y), ...], straight sides), extruded along Z over z = (lo, hi).
        holes: what stays out of it inside, each a polygon or a rounded rectangle of style_layout.py.  taper (cuts only):
        the outline given is the one at z lo; it widens (positive) or narrows (negative) by that angle toward z hi."""
        self._feat(feat)
        if taper is not None and op != "cut":
            raise BuildError("generator bug: poly_z(taper=...) is for cuts only (the bounding-box bookkeeping ignores the taper)")
        z0, z1, dz = self._span(feat, "Z", z)
        if len(pts) < 3:
            raise BuildError(f"generator bug: '{feat}' needs at least 3 points")
        xs, ys = [num(q[0]) for q in pts], [num(q[1]) for q in pts]
        o = self._op(body, op, kind, [[min(xs), min(ys), num(z0)], [max(xs), max(ys), num(z1)]])
        if taper is not None:
            o = dict(o, taper=ex(taper))
        sk = "sk_" + feat
        self.timeline.insert(len(self.timeline) - 1, sk)
        self.add("sketch.create", plane={"origin": [0, 0, ex(z0)], "x_dir": [1, 0, 0], "y_dir": [0, 1, 0]}, name=sk)
        self.add("sketch.line", points=[[ex(q[0]), ex(q[1])] for q in pts], closed=True)
        for h in holes:
            if isinstance(h, dict):
                self.add("sketch.rectangle.rounded", p0=[ex(h["x0"]), ex(h["y0"])], p1=[ex(h["x1"]), ex(h["y1"])], radius=ex(h["r"]))
            else:
                self.add("sketch.line", points=[[ex(q[0]), ex(q[1])] for q in h], closed=True)
        self.add("sketch.finish")
        return self.add("solid.extrude", sketch=sk, distance=ex(dz), name=feat, **o)

    def rr_z(self, feat, body, q, z, op="add", kind="hw", taper=None, hole=None):
        """rrect_z() for a rounded rectangle of style_layout.py ({"x0", "x1", "y0", "y1", "r"}); with hole = a smaller
        one the result is a ring."""
        if hole is None:
            return self.rrect_z(feat, body, (q["x0"], q["x1"]), (q["y0"], q["y1"]), q["r"], z, op=op, kind=kind, taper=taper)
        self._feat(feat)
        z0, z1, dz = self._span(feat, "Z", z)
        o = self._op(body, op, kind, [[num(q["x0"]), num(q["y0"]), num(z0)], [num(q["x1"]), num(q["y1"]), num(z1)]])
        sk = "sk_" + feat
        self.timeline.insert(len(self.timeline) - 1, sk)
        self.add("sketch.create", plane={"origin": [0, 0, ex(z0)], "x_dir": [1, 0, 0], "y_dir": [0, 1, 0]}, name=sk)
        for h in (q, hole):
            self.add("sketch.rectangle.rounded", p0=[ex(h["x0"]), ex(h["y0"])], p1=[ex(h["x1"]), ex(h["y1"])], radius=ex(h["r"]))
        self.add("sketch.finish")
        return self.add("solid.extrude", sketch=sk, distance=ex(dz), name=feat, **o)

    def boxes_z(self, feat, body, rects, z, op="add", kind="hw"):
        """Several upright rectangles [(x0, x1, y0, y1), ...], extruded along Z over z = (lo, hi).  One feature, or several
        (<feat>_2, ...) when some of them overlap: a sketch must not hold overlapping outlines."""
        z0, z1, dz = self._span(feat, "Z", z)
        groups = []
        for r in rects:
            r = tuple(num(v) for v in r)
            for g in groups:
                if all(r[1] < q[0] or q[1] < r[0] or r[3] < q[2] or q[3] < r[2] for q in g):
                    g.append(r)
                    break
            else:
                groups.append([r])
        for i, g in enumerate(groups):
            name = feat if i == 0 else f"{feat}_{i + 1}"
            self._feat(name)
            o = self._op(body, op, kind, [[min(r[0] for r in g), min(r[2] for r in g), num(z0)], [max(r[1] for r in g), max(r[3] for r in g), num(z1)]])
            sk = "sk_" + name
            self.timeline.insert(len(self.timeline) - 1, sk)
            self.add("sketch.create", plane={"origin": [0, 0, ex(z0)], "x_dir": [1, 0, 0], "y_dir": [0, 1, 0]}, name=sk)
            for x0, x1, y0, y1 in g:
                self.add("sketch.rectangle.two_point", p0=[x0, y0], p1=[x1, y1])
            self.add("sketch.finish")
            self.add("solid.extrude", sketch=sk, distance=ex(dz), name=name, **o)

    def ring_cut_z(self, feat, body, cx, cy, z, r0, r1):
        """Circular groove: cuts the ring between the radii r0 and r1 round (cx, cy), over z = (lo, hi)."""
        self._feat(feat)
        z0, z1, dz = self._span(feat, "Z", z)
        o = self._op(body, "cut", None, None)
        sk = "sk_" + feat
        self.timeline.insert(len(self.timeline) - 1, sk)
        self.add("sketch.create", plane={"origin": [0, 0, ex(z0)], "x_dir": [1, 0, 0], "y_dir": [0, 1, 0]}, name=sk)
        for r in (r1, r0):
            self.add("sketch.circle.center", center=[ex(cx), ex(cy)], diameter=ex(r * 2))
        self.add("sketch.finish")
        return self.add("solid.extrude", sketch=sk, distance=ex(dz), name=feat, **o)

    def holes_z(self, feat, body, centres, z, dia):
        """Several equal round holes [(x, y), ...] cut along Z over z = (lo, hi), as one feature."""
        self._feat(feat)
        z0, z1, dz = self._span(feat, "Z", z)
        o = self._op(body, "cut", None, None)
        sk = "sk_" + feat
        self.timeline.insert(len(self.timeline) - 1, sk)
        self.add("sketch.create", plane={"origin": [0, 0, ex(z0)], "x_dir": [1, 0, 0], "y_dir": [0, 1, 0]}, name=sk)
        for cx, cy in centres:
            self.add("sketch.circle.center", center=[ex(cx), ex(cy)], diameter=ex(dia))
        self.add("sketch.finish")
        return self.add("solid.extrude", sketch=sk, distance=ex(dz), name=feat, **o)

    def path_z(self, feat, body, path, z, op="add", kind="hw", taper=None, bbox=None):
        """Closed outline of lines and arcs in the XY plane, extruded along Z over z = (lo, hi).  path = [start point,
        ("line", point), ("arc", point on the way, end point), ...]; it must end where it starts.  taper as in poly_z;
        for op="add" give bbox = (x0, x1, y0, y1) of the outline at z lo (with a taper it may only narrow)."""
        self._feat(feat)
        z0, z1, dz = self._span(feat, "Z", z)
        x0, x1, y0, y1 = bbox or (0, 0, 0, 0)
        o = self._op(body, op, kind, [[num(x0), num(y0), num(z0)], [num(x1), num(y1), num(z1)]])
        if taper is not None:
            o = dict(o, taper=ex(taper))
        sk = "sk_" + feat
        self.timeline.insert(len(self.timeline) - 1, sk)
        self.add("sketch.create", plane={"origin": [0, 0, ex(z0)], "x_dir": [1, 0, 0], "y_dir": [0, 1, 0]}, name=sk)
        at = path[0]
        for q in path[1:]:
            if q[0] == "line":
                self.add("sketch.line", points=[[ex(v) for v in at], [ex(v) for v in q[1]]])
            else:
                self.add("sketch.arc.three_point", start=[ex(v) for v in at], through=[ex(v) for v in q[1]], end=[ex(v) for v in q[2]])
            at = q[-1]
        self.add("sketch.finish")
        return self.add("solid.extrude", sketch=sk, distance=ex(dz), name=feat, **o)

    def poly_y(self, feat, body, pts, y, op="add", kind="hw"):
        """Closed polygon in the XZ plane (pts = [(x, z), ...], straight sides), extruded along Y over y = (lo, hi)."""
        self._feat(feat)
        y0, y1, dy = self._span(feat, "Y", y)
        xs, zs = [num(q[0]) for q in pts], [num(q[1]) for q in pts]
        o = self._op(body, op, kind, [[min(xs), num(y0), min(zs)], [max(xs), num(y1), max(zs)]])
        sk = "sk_" + feat
        self.timeline.insert(len(self.timeline) - 1, sk)
        self.add("sketch.create", plane={"origin": [0, ex(y1), 0], "x_dir": [1, 0, 0], "y_dir": [0, 0, 1]}, name=sk)      # extrudes toward -Y
        self.add("sketch.line", points=[[ex(q[0]), ex(q[1])] for q in pts], closed=True)
        self.add("sketch.finish")
        return self.add("solid.extrude", sketch=sk, distance=ex(dy), name=feat, **o)

    def hole_relief(self, feat, body, cx, cy, z_face, dia, depth):
        """45 degree chamfer round a hole where it leaves the outer BACK face (z_face, facing -Z)."""
        extra = 0.2
        return self.cone_cut_z(feat, body, cx, cy, (z_face - extra, z_face + depth), dia + (depth + extra) * 2, dia)

    def cone_cut_z(self, feat, body, cx, cy, z, dia_lo, dia_hi):
        """Cut a cone frustum along Z out of `body`: centre (cx, cy), z = (lo, hi), diameter dia_lo at z lo and
        dia_hi at z hi (used for the finger dishes)."""
        self._feat(feat)
        z0, z1, dz = self._span(feat, "Z", z)
        if num(dia_lo) <= 1e-6 or num(dia_hi) <= 1e-6:
            raise BuildError(f"'{feat}' needs positive diameters (got {num(dia_lo):g}, {num(dia_hi):g})")
        o = self._op(body, "cut", None, None)
        return self.add("solid.cone", diameter=ex(dia_lo), top_diameter=ex(dia_hi), height=ex(dz), base=[ex(cx), ex(cy), ex(z0)], axis="Z", name=feat, **o)

    def chamfer(self, feat, body, edge_point, distance, distance2=None):
        """Chamfer of the edge loop through edge_point (one point or a list of points; numbers; picks cannot be expressions, so the point comes
        from the same params.json numbers as the geometry: always rebuild through build_case.py).  One distance =
        45 degrees.  With distance2: `distance` is measured along the face that faces up most (for a vertical
        wall meeting a downward-facing face: along the wall), `distance2` along the other face."""
        self._feat(feat)
        if body not in self.bodies:
            raise BuildError(f"generator bug: chamfer on unknown body '{body}'")
        extra = {"distance2": ex(distance2)} if distance2 is not None else {}
        points = edge_point if isinstance(edge_point, list) else [edge_point]
        return self.add("solid.chamfer", body=body, edges=[[round(num(v), 6) for v in q] for q in points], distance=ex(distance), name=feat, **extra)

    # -- looks
    def look(self, body, color, opacity=None):
        self.looks[body] = {"color": color, **({"opacity": opacity} if opacity is not None else {})}

    def paint(self):
        """Emit the appearance steps for every body that has a look and exists (call once, after the geometry)."""
        for body, lk in self.looks.items():
            if body in self.bodies:
                self.add("appearance.assign", bodies=[body], **lk)


# =====================================================================================================================
# 6. model: dummy hardware
# =====================================================================================================================
# body name -> (colour, opacity or None).  Names are the contract with the later stages and the report.
HW_LOOKS = {
    "hw_board": ("#b98d4f", None),
    "hw_oled_pcb": ("#16233f", None), "hw_oled_glass": ("#1b1d2b", None), "hw_oled_lit": ("#4f7dff", None), "hw_oled_header": ("#3a3a3a", None),
    "hw_sw_left": ("#4a4a4a", None), "hw_sw_mid": ("#4a4a4a", None), "hw_sw_right": ("#4a4a4a", None),
    "hw_plunger_left": ("#151515", None), "hw_plunger_mid": ("#151515", None), "hw_plunger_right": ("#151515", None),
    "hw_mic_joints": ("#b9bdc2", None),
    "hw_xiao_pcb": ("#23262b", None), "hw_xiao_hdr_a": ("#8a8f96", None), "hw_xiao_hdr_b": ("#8a8f96", None), "hw_xiao_shield": ("#e9e9e4", None),
    "hw_usb_shell": ("#c9ccd2", None), "hw_usb_plug": ("#6c5ce7", 0.55),
    "hw_boot": ("#19b36b", None), "hw_reset": ("#e23d3d", None), "hw_charge_led": ("#ff2a2a", None), "hw_ufl": ("#d1a53a", None),
    "hw_mic": ("#101214", None), "hw_mic_wires": ("#c8743c", None), "hw_mic_coax": ("#2f7d46", 0.6), "hw_battery": ("#cfd4d9", None), "hw_antenna_coax": ("#f08a24", 0.6), "hw_wire_zone": ("#f0b424", 0.6), "hw_tape_blob": ("#f2f0e6", None),
}


def build_hardware(s, p):
    """Simple stand-in solids for everything on the board, from params.json, in the board frame.
    They exist for interference / clearance checks and for the see-through renders; never export them for printing.
    Envelopes are conservative: flexible things (antenna cable, tape) are boxes around where they were photographed."""
    b, o, bt, x, u, m, ba, a = p.board, p.oled, p.btn, p.xiao, p.usb, p.mic, p.bat, p.ant
    jh = p.free.joint_h
    back = -b.t                                   # Z of the board's back face

    def depth(dd):                                # Z of a depth behind the back face
        return back - dd

    # ---- board
    s.box("hw_board_slab", "hw_board", (0, b.x), (0, b.y), (back, 0))

    # ---- OLED module (drawn flat at its header-end height: its free lower end droops up to 0.75 mm toward the board)
    s.box("hw_oled_pcb_slab", "hw_oled_pcb", (o.mod_x0, o.mod_x1), (o.mod_y0, o.mod_y1), (o.mod_z0, o.mod_z1))
    lit_x = (o.lit_xc - o.lit_w / 2, o.lit_xc + o.lit_w / 2)
    lit_y = (o.lit_yc - o.lit_h / 2, o.lit_yc + o.lit_h / 2)
    lit_z = (o.glass_z1 - 0.1, o.glass_z1)        # the lit area is a 0.1 mm inlay in the top of the glass (own body, own colour)
    s.box("hw_oled_glass_slab", "hw_oled_glass", (o.glass_x0, o.glass_x1), (o.glass_y0, o.glass_y1), (o.mod_z1, o.glass_z1))
    s.box("hw_oled_glass_litpocket", "hw_oled_glass", lit_x, lit_y, (o.glass_z1 - 0.1, o.glass_z1 + 1), op="cut")
    s.box("hw_oled_lit_inlay", "hw_oled_lit", lit_x, lit_y, lit_z)
    # 4-pin header: black strip under the module, the pins through module and board (long ends + wires behind the
    # board), and the patch of pin stubs + solder on top of the module (tallest fixed part of the front)
    hp = b.pitch / 2
    s.box("hw_oled_header_strip", "hw_oled_header", (o.hdr_x0 - hp, o.hdr_x1 + hp), (o.hdr_y - hp, o.hdr_y + hp), (o.hdr_z0, o.mod_z0))
    s.box("hw_oled_header_pins", "hw_oled_header", (o.hdr_x0 - 0.8, o.hdr_x1 + 0.8), (o.hdr_y - 0.8, o.hdr_y + 0.8), (depth(o.backpin_d), o.stub_z1))
    s.box("hw_oled_header_stubs", "hw_oled_header", (o.stub_x0, o.stub_x1), (o.stub_y0, o.stub_y1), (o.mod_z1, o.stub_z1))

    # ---- three tactile switches: square body, legs + solder joints as a foot on the board, round plunger (own body)
    for name, bx_, by_ in buttons(p):
        body = f"hw_sw_{name}"
        s.box(f"{body}_body", body, (bx_ - bt.body / 2, bx_ + bt.body / 2), (by_ - bt.body / 2, by_ + bt.body / 2), (bt.seat, bt.z_body))
        s.box(f"{body}_feet", body, (bx_ - bt.leg_reach, bx_ + bt.leg_reach), (by_ - bt.foot_y, by_ + bt.foot_y), (0, jh))
        s.box(f"{body}_legs", body, (bx_ - bt.leg_reach, bx_ + bt.leg_reach), (by_ - bt.body / 2 + 0.5, by_ + bt.body / 2 - 0.5), (0, bt.seat + 1.0))
        s.cyl(f"hw_plunger_{name}_stem", f"hw_plunger_{name}", bx_, by_, (bt.z_body, bt.z_tip), bt.plunger_d)
    # microphone wire joints on the front face (hole column next to the OLED's right edge)
    s.box("hw_mic_joints_strip", "hw_mic_joints", (m.joint_x - 1.0, m.joint_x + 1.0), (m.joint_y0 - 1.0, m.joint_y1 + 1.0), (0, jh))

    # ---- XIAO ESP32C3 on its two 7-pin headers, component side facing away from the board
    s.box("hw_xiao_pcb_slab", "hw_xiao_pcb", (x.x0, x.x1), (x.y0, x.y1), (depth(x.d_far), depth(x.d_near)))
    for row, py in (("a", x.pin_ya), ("b", x.pin_yb)):
        body = f"hw_xiao_hdr_{row}"
        # solder joints on the FRONT face (through the board), black strip between board and XIAO, then the long pin
        # ends with the hook-up wires soldered to them, up to xiao.pin_tip_d (deepest thing on the back)
        s.box(f"{body}_joints", body, (x.pin_x0 - 1.0, x.pin_x1 + 1.0), (py - 1.0, py + 1.0), (back - 0.05, jh))
        s.box(f"{body}_strip", body, (x.pin_x0 - x.hdr_w / 2, x.pin_x1 + x.hdr_w / 2), (py - x.hdr_w / 2, py + x.hdr_w / 2), (depth(x.d_near), back))
        for i in range(7):
            px = x.pin_x0 + (x.pin_x1 - x.pin_x0) * (i / 6.0)
            s.box(f"{body}_pin{i}", body, (px - x.pin_env / 2, px + x.pin_env / 2), (py - x.pin_env / 2, py + x.pin_env / 2), (depth(x.pin_tip_d), depth(x.d_near) + 0.05))
    s.box("hw_xiao_shield_can", "hw_xiao_shield", (x.can_x0, x.can_x1), (x.can_y0, x.can_y1), (depth(x.can_d), depth(x.d_far)))

    # ---- USB-C socket (mouth toward -X, overhanging the X=0 board edge) and a cable plug pushed into it
    zc = depth(u.dc)
    s.rrect_x("hw_usb_shell_tube", "hw_usb_shell", (u.yc - u.w / 2, u.yc + u.w / 2), (zc - u.h / 2, zc + u.h / 2), u.h / 2 - 0.02, (u.x_mouth, u.x_mouth + u.len))
    face = u.x_mouth - u.plug_gap                 # X of the overmould's front face when the plug is fully in
    s.rrect_x("hw_usb_plug_overmould", "hw_usb_plug", (u.yc - u.plug_w / 2, u.yc + u.plug_w / 2), (zc - u.plug_h / 2, zc + u.plug_h / 2), u.plug_r, (face - u.plug_len, face))
    s.rrect_x("hw_usb_plug_tip", "hw_usb_plug", (u.yc - u.tip_w / 2, u.yc + u.tip_w / 2), (zc - u.tip_h / 2, zc + u.tip_h / 2), u.tip_h / 2 - 0.02, (face - 0.1, face + u.tip_len))

    # ---- small parts on the XIAO's outer face
    for name, g in (("hw_boot", p.boot), ("hw_reset", p.reset)):
        s.box(f"{name}_body", name, (g.x - p.boot.body_x / 2, g.x + p.boot.body_x / 2), (g.y - p.boot.body_y / 2, g.y + p.boot.body_y / 2), (depth(g.d_top - p.boot.cap_h), depth(x.d_far)))
        s.cyl(f"{name}_cap", name, g.x, g.y, (depth(g.d_top), depth(g.d_top - p.boot.cap_h) + 0.05), p.boot.cap_d)
    led = p.led
    s.box("hw_charge_led_chip", "hw_charge_led", (led.x - led.size / 2, led.x + led.size / 2), (led.y - led.size / 2, led.y + led.size / 2), (depth(led.d), depth(x.d_far)))
    uf = p.ufl
    s.box("hw_ufl_plug", "hw_ufl", (uf.x - uf.size / 2, uf.x + uf.size / 2 + uf.tail), (uf.y - uf.size / 2, uf.y + uf.size / 2), (depth(uf.d), depth(x.d_far)))

    # ---- round microphone board: labelled face (with the port hole) toward the back at mic.d_face; the solder
    # pads with their wires, above and below the centre, reach mic.d_max
    s.cyl("hw_mic_disc", "hw_mic", m.xc, m.yc, (depth(m.d_face), depth(m.d_face - m.t)), m.dia)
    if num(m.d_max) > num(m.d_face) + 1e-6:
        s.cyl("hw_mic_solder", "hw_mic", m.xc, m.yc, (depth(m.d_max), depth(m.d_face) + 0.05), m.dia)
        s.box("hw_mic_solder_free_band", "hw_mic", (m.xc - m.dia, m.xc + m.dia), (m.yc - m.pad_bot, m.yc + m.pad_top), (depth(m.d_max) - 1, depth(m.d_face)), op="cut")

    # the two thin copper wires that cross the labelled face beside the port (under the rim of the sound tube), and the
    # antenna cable + green wire lying over the disc's rim on its lower XIAO side; positions read off photo_back.jpg
    # relative to the disc centre
    wz = (depth(m.d_face + m.wire_h), depth(m.d_face) + 0.05)
    s.box("hw_mic_wire_straight", "hw_mic_wires", (m.xc + 0.4, m.xc + 1.2), (m.yc - 6.5, m.yc + 6.0), wz)
    s.box("hw_mic_wire_link", "hw_mic_wires", (m.xc - 1.5, m.xc + 1.2), (m.yc + 5.6, m.yc + 6.0), wz)      # only keeps the dummy one body
    line = [(-1.2, 6.0), (-1.4, 2.7), (-2.8, -0.3), (-5.0, -2.8)]                    # (dx, dy) of the diagonal wire
    s.poly_z("hw_mic_wire_diagonal", "hw_mic_wires", [(m.xc + x_ - 0.3, m.yc + y_) for x_, y_ in line] + [(m.xc + x_ + 0.3, m.yc + y_) for x_, y_ in reversed(line)], wz)
    s.box("hw_mic_coax_lump", "hw_mic_coax", (m.xc - m.dia / 2, m.xc - 3.5), (a.run_y0, m.yc - 2.5), (depth(m.cable_d), depth(m.d_face)))

    # ---- LiPo (owner: 4 mm thick; its outer face stays at the conservative bat.d_out) with the antenna and its
    # cable on top, plus the strip around the battery's lower right corner where the loose cable loop lies
    s.box("hw_battery_cell", "hw_battery", (ba.x0, ba.x1), (ba.y0, ba.y1), (depth(ba.d_out), depth(ba.d_out - ba.t)))
    s.box("hw_antenna_coax_on_cell", "hw_antenna_coax", (ba.x0, ba.x1), (ba.y0, ba.y1), (depth(a.d_max), depth(ba.d_out)))
    s.box("hw_antenna_coax_loop_low", "hw_antenna_coax", (a.loop_x0, a.loop_x1), (a.loop_y0, ba.y0 + 0.5), (depth(a.d_max), back))
    s.box("hw_antenna_coax_loop_side", "hw_antenna_coax", (ba.x1 - 0.5, a.loop_x1), (a.loop_y0, a.loop_y1), (depth(a.d_max), back))
    # zone between XIAO and microphone where the cable runs from the loop to the antenna plug, over the hook-up wires
    s.box("hw_wire_zone_slab", "hw_wire_zone", (x.x1, m.xc - m.dia / 2), (a.run_y0, a.run_y1), (depth(a.run_d), back))
    t = p.tape
    s.box("hw_tape_blob_lump", "hw_tape_blob", (t.x0, t.x1), (t.y0, t.y1), (depth(t.d), back))

    for body, (color, opacity) in HW_LOOKS.items():
        s.look(body, color, opacity)
    missing = [n for n in s.hardware if n not in HW_LOOKS]
    if missing:
        raise BuildError(f"generator bug: no colour in HW_LOOKS for {missing}")


# =====================================================================================================================
# 6b. model: back shell (tray)
# =====================================================================================================================
BACK = "back_shell"
BLACK, GOLD, GREEN = "#2b2d31", "#d4af4a", "#2ee67a"                            # the three filament colours of the look
SHELL_LOOKS = {BACK: (BLACK, None), "front_shell": (BLACK, None)}               # "front_shell" = FRONT, defined in section 6c
CAP_LOOK = "#3b3e44"                                                            # the button caps: the same black filament, drawn a little lighter so they show in the app
# The coloured parts, made by style_front.py and style_back.py.  GLUED: own prints, glued into recesses of the front shell.
# INLAYS: fill an engraving exactly; a colour printer prints them together with their shell, otherwise the engraving is painted.
CROWN = "gold_crown_frame"
RINGS = ("gold_ring_left", "gold_ring_mid", "gold_ring_right")
BRACKETS = ("gold_side_left", "gold_side_right")
STRIPS = ("green_side_left", "green_side_right")
GLUED = (CROWN,) + RINGS + BRACKETS + STRIPS
INLAYS = {"gold_labels": "front_shell", "gold_back_art": BACK, "green_back_art": BACK}
ENGRAVINGS = {"front_shell": "gold_labels_engraving", BACK: "back_art_engraving"}            # the features that cut the inlays' shapes out of the shells


def edge_middles(poly, z):
    """The middle of every edge of a polygon, at height z: the numeric picks for a chamfer all round it."""
    q = style_layout.flat(poly)
    return [((a[0] + b_[0]) / 2, (a[1] + b_[1]) / 2, num(z)) for a, b_ in zip(q, q[1:] + q[:1])]


def lug_path(lg, y_edge, rf):
    """Outline of the keyring lug for Script.path_z(): root line inside the wall, slanted end, hollow curve, round eye, and back."""
    x, ye, r, hy, a = num(lg["x"]), num(y_edge), num(lg["r"]), num(lg["hole_y"]), lg["half"]
    tx, ty, root = lg["tx"], lg["ty"], num(lg["root"])

    def bend(sg):                            # a point half way along the hollow curve on the side sg
        cx, cy = a, ye + rf                  # its centre, seen from the lug's middle
        t0, t1 = -math.pi / 2, math.atan2(ty - cy, tx - cx)
        t1 = t1 if t1 < t0 else t1 - 2 * math.pi
        t = (t0 + t1) / 2
        return (x + sg * (cx + rf * math.cos(t)), cy + rf * math.sin(t))

    w = ye - root                            # the ends run out at 45 degrees, so the lug melts into the bevel of the back face without a step
    return [(x - a - w, root), ("line", (x + a + w, root)), ("line", (x + a, ye)), ("arc", bend(1), (x + tx, ty)), ("arc", (x, hy + r), (x - tx, ty)),
            ("arc", bend(-1), (x - a, ye)), ("line", (x - a - w, root))]


def build_back_shell(s, p, d):
    """The tray: back face + side walls up to the split plane, in the board frame (assembled position; its outer
    face is the plane Z = d['z_back_out'], which is the print bed).  Everything rises straight from the floor or
    is cut straight down from the rim, so it prints without supports and the board drops in along Z.
    Order: outer block -> bevels and waists -> keyring lug -> cavity -> flex slots -> pieces added inside -> cuts."""
    k = p.case
    ov = WALL_OVERLAP
    z_out, z_in, z_split, z_board = d["z_back_out"], d["z_back_in"], d["z_split"], d["z_board_back"]
    cx0, cx1, cy0, cy1 = d["cav_x0"], d["cav_x1"], d["cav_y0"], d["cav_y1"]
    oy0, oy1 = d["out_y0"], d["out_y1"]
    thru = (z_out - 1, z_in + 0.5)                       # Z span of a tool that goes through the back face
    above = z_split + 1                                  # a Z safely above the rim

    # ---- outer block: an octagon with a wide 45 degree bevel round the back face (printable flat), then the two waists are
    # cut back to the plain wall; along them the bevel is smaller (style.waist_bevel) because the wall is thin
    bd, sy = d["style"]["body"], p.style
    s.poly_z("bk_outer", BACK, bd["octagon"], (z_out, z_split), kind="shell")
    s.chamfer("bk_face_bevel", BACK, edge_middles(bd["octagon"], z_out), sy.back_bevel)
    for side, poly in bd["waist"].items():
        s.poly_z(f"bk_waist_{side}", BACK, poly, (z_out - 1, above), op="cut")
        s.poly_z(f"bk_waist_bevel_{side}", BACK, bd["waist_foot"][side], (z_out - 0.2, z_out + sy.waist_bevel), op="cut", taper=V(-45, unit="deg"))
    # ---- keyring lug on the OLED-end wall, flush with the back face: round eye, blended into the edge by two hollow
    # curves (no thin neck anywhere), front edge bevelled.  Built before the cavity is cut.  Its hole is cut at the end.
    lg = d["lug"]
    lb = num(sy.lug_bevel)
    span = (lg["x"] - lg["half"], lg["x"] + lg["half"], lg["root"], lg["y_end"])
    s.path_z("bk_lug", BACK, lug_path(lg, oy1, num(k.lug_flare)), (lg["z0"], lg["z1"] - lb), kind="shell", bbox=span)
    if lb > 0:
        s.path_z("bk_lug_bevel", BACK, lug_path(lg, oy1, num(k.lug_flare)), (lg["z1"] - lb, lg["z1"]), kind="shell", bbox=span, taper=V(-45, unit="deg"))
    # ---- cavity: board outline + clearance, straight down from the rim to the floor
    fc = k.floor_chamfer
    if num(fc) > 0:            # the last floor_chamfer above the floor narrows at 45 degrees: strength in the corner between floor and walls
        s.rrect_z("bk_cavity", BACK, (cx0, cx1), (cy0, cy1), k.cavity_r, (z_in + fc, above), op="cut")
        s.rrect_z("bk_cavity_foot", BACK, (cx0 + fc, cx1 - fc), (cy0 + fc, cy1 - fc), 0.1, (z_in, z_in + fc), op="cut", taper=V(45, unit="deg"))
    else:
        s.rrect_z("bk_cavity", BACK, (cx0, cx1), (cy0, cy1), k.cavity_r, (z_in, above), op="cut")
    # ---- behind the shoulders the side walls keep their plain thickness: a narrow slot, open at the rim (the front shell
    # covers it) and toward the waist, leaves them free to spring when the snaps pass
    for name, poly in bd["slots"]:
        s.poly_z(f"bk_flex_slot_{name}", BACK, poly, (bd["slot_z0"], above), op="cut")
    # ---- the wall beside the upper clips is short: cut free from the corner of the case it is a tongue that can bend
    for side, xs, ys in bd["slits"]:
        s.box(f"bk_flex_slit_{side}", BACK, xs, ys, (bd["slot_z0"], above), op="cut")

    # ---- board support posts (only where the board's back face is free near its edge, see free.* and d['posts'])
    for name, xs, ys, _edge in d["posts"]:
        s.box(f"bk_post_{name}", BACK, xs, ys, (z_in - ov, z_board), kind="shell")

    # ---- the four corner marks on the back face are deeper than the face is thick: a low pad behind each keeps 0.8 mm
    pad = d["style"]["back"]["mark_depth"] + 0.8
    if pad > num(k.face_t) + 0.05:
        for i, (mx_, my_) in enumerate(d["style"]["back"]["corner_marks"]):
            s.cyl(f"bk_corner_mark{i}_pad", BACK, mx_, my_, (z_in - ov, z_out + pad), sy.mark_d + 1.8, kind="shell")

    # ---- microphone: sound tube from the floor to mic_tube_gap short of the labelled face; the sound holes are the
    # middle of the round grille on the back face
    mp = d["mic_port"]
    s.cyl("bk_mic_tube", BACK, mp["x"], mp["y"], (z_in - ov, mp["z_tube_end"]), mp["tube_od"], kind="shell")
    s.cyl("bk_mic_tube_bore", BACK, mp["x"], mp["y"], (z_in, mp["z_tube_end"] + 1), k.mic_tube_id, op="cut")
    r_od = mp["tube_od"].val / 2
    if mp["z_over_pads"].val < mp["z_tube_end"].val - 1e-6:          # solder stands above the labelled face
        side = (mp["x"] - mp["tube_od"], mp["x"] + mp["tube_od"])
        cut_z = (mp["z_over_pads"], mp["z_tube_end"] + 1)
        if mp["pad_y_low"].val > mp["y"].val - r_od + 1e-6:          # tube stands over the lower pad row: shorten it there
            s.box("bk_mic_tube_pads_low", BACK, side, (mp["y"] - mp["tube_od"], mp["pad_y_low"]), cut_z, op="cut")
        if mp["pad_y_high"].val < mp["y"].val + r_od - 1e-6:         # ... and over the upper pad row
            s.box("bk_mic_tube_pads_high", BACK, side, (mp["pad_y_high"], mp["y"] + mp["tube_od"]), cut_z, op="cut")
    bk = d["style"]["back"]
    gr = bk["grille"]
    for i, (hx, hy) in enumerate(gr["through"]):
        s.cyl(f"bk_mic_hole{i}", BACK, hx, hy, thru, k.mic_hole_d, op="cut")
        if num(k.mic_hole_relief) > 0:
            s.hole_relief(f"bk_mic_hole{i}_relief", BACK, hx, hy, z_out, k.mic_hole_d, k.mic_hole_relief)
    s.holes_z("bk_grille_dimples", BACK, gr["blind"], (z_out - 1, z_out + sy.blind_d), k.mic_hole_d)
    s.ring_cut_z("bk_grille_outline", BACK, gr["cx"], gr["cy"], (z_out - 1, z_out + sy.engrave_d), gr["ring_r0"], gr["ring_r1"])

    # ---- look of the back face: thin panel line parallel to the edge, four round corner marks (blind)
    lz_ = (z_out - 1, z_out + sy.engrave_d)
    for i, poly in enumerate(bk["panel_line"]):
        s.poly_z(f"bk_panel_line{i or ''}", BACK, poly, lz_, op="cut")
    if bk["panel_line_loops"]:
        s.poly_z("bk_panel_line", BACK, bk["panel_line_loops"][0], lz_, op="cut", holes=[bk["panel_line_loops"][1]])
    s.holes_z("bk_corner_marks", BACK, bk["corner_marks"], (z_out - 1, z_out + bk["mark_depth"]), sy.mark_d)
    if num(sy.mark_rim) > 0:
        for i, (mx_, my_) in enumerate(bk["corner_marks"]):
            s.hole_relief(f"bk_corner_mark{i}_rim", BACK, mx_, my_, z_out, sy.mark_d, sy.mark_rim)

    # ---- microphone rim pocket in the +X wall, open toward the rim so the board can drop in
    mr = d["mic_relief"]
    s.box("bk_mic_rim_pocket", BACK, (cx1 - 0.05, mr["x1"]), (mr["y0"], mr["y1"]), (mr["z0"], above), op="cut")

    # ---- USB-C: U-notch through the -X wall from the bottom of the plug opening up to the rim (the front shell's
    # bridge tab closes it above the opening); bottom corners rounded
    uo = d["usb_open"]
    s.rrect_x("bk_usb_notch", BACK, (uo["y0"], uo["y1"]), (uo["z0"], above + k.usb_open_r), k.usb_open_r, (d["wall_x0"] - 1, cx0 + 0.3), op="cut")

    # ---- joint: snap grooves for the beads on the front shell's tongue; fingernail slot at the rim
    sn = d["snap"]
    for q in d["snaps"]:
        inner, h1, h2 = q["x"] - 0.5 * q["sg"], sn["groove_d"] / 2, sn["groove_floor"] / 2
        zg = q["z_groove"]
        s.poly_y(f"bk_snap_groove_{q['name']}", BACK, [(inner, zg + h1), (q["x"], zg + h1), (q["x_floor"], zg + h2),
                                                       (q["x_floor"], zg - h2), (q["x"], zg - h1), (inner, zg - h1)],
                 (q["y"] - q["groove_len"] / 2, q["y"] + q["groove_len"] / 2), op="cut")
    pr = d["pry"]
    s.box("bk_pry_slot", BACK, (pr["x0"], pr["x1"]), (oy0 - 1, pr["y1"]), (pr["z0"], above), op="cut")

    # ---- BOOT: cantilever tab cut into the back face (U-shaped slot, thinned hinge on the microphone side) with a
    # slim push pin that stops boot_pin_gap short of the button cap
    t, bp = d["tab"], d["boot_pin"]
    sl = t["slot"]
    s.cyl("bk_boot_pin_foot", BACK, bp["x"], bp["y"], (z_in - ov, z_in + k.boot_pin_base_h), k.boot_pin_base_d, kind="shell")
    s.cyl("bk_boot_pin", BACK, bp["x"], bp["y"], (z_in - ov, bp["z_shank"]), k.boot_pin_d, kind="shell")
    s.cyl("bk_boot_pin_tip", BACK, bp["x"], bp["y"], (bp["z_shank"] - ov, bp["z_tip"]), k.boot_pin_tip_d, kind="shell")
    s.box("bk_boot_slot_low", BACK, (t["x_free"] - sl, t["x_hinge"]), (t["y0"] - sl, t["y0"]), thru, op="cut")
    s.box("bk_boot_slot_high", BACK, (t["x_free"] - sl, t["x_hinge"]), (t["y1"], t["y1"] + sl), thru, op="cut")
    s.box("bk_boot_slot_end", BACK, (t["x_free"] - sl, t["x_free"]), (t["y0"] - sl / 2, t["y1"] + sl / 2), thru, op="cut")
    # round slot ends (no crack starter), set outward so they take only 0.1 off the hinge's width
    s.cyl("bk_boot_slot_low_round", BACK, t["x_hinge"], t["y0"] - sl + 0.1, thru, sl * 2, op="cut")
    s.cyl("bk_boot_slot_high_round", BACK, t["x_hinge"], t["y1"] + sl - 0.1, thru, sl * 2, op="cut")
    if num(k.edge_relief) > 0:                                       # chamfer all round the slot where it meets the print bed
        zo, sv, xm = num(z_out), num(sl), (num(t["x_free"]) + num(t["x_hinge"])) / 2
        y0, y1, xe, xh = num(t["y0"]), num(t["y1"]), num(t["x_free"]), num(t["x_hinge"])
        cs, sn_ = sv * math.cos(math.radians(30)), sv * math.sin(math.radians(30))
        s.chamfer("bk_boot_slot_relief", BACK, [(xm, y0 - sv, zo), (xm, y0, zo), (xm, y1, zo), (xm, y1 + sv, zo), (xe - sv, (y0 + y1) / 2, zo), (xe, (y0 + y1) / 2, zo),
                                                (xh + cs, y0 - sv + 0.1 - sn_, zo), (xh + cs, y1 + sv - 0.1 + sn_, zo)], k.edge_relief)
    if num(k.boot_groove_d) > 0:                                     # three grooves across the tab: the finger finds the spot over the pin (0.4 wide at the floor: they print open)
        g = k.boot_groove_d
        for i in (-1, 0, 1):
            gx = bp["x"] + k.boot_groove_pitch * i
            s.poly_y(f"bk_boot_groove{i + 1}", BACK, [(gx - g - 0.2, z_out - 0.2), (gx - 0.2, z_out + g), (gx + 0.2, z_out + g), (gx + g + 0.2, z_out - 0.2)], (t["y0"] - sl / 2, t["y1"] + sl / 2), op="cut")
    if num(k.boot_hinge_t) < num(k.face_t) - 1e-6:
        s.box("bk_boot_hinge_relief", BACK, (t["x_hinge"] - k.boot_hinge_len, t["x_hinge"]), (t["y0"] - sl / 2, t["y1"] + sl / 2),
              (z_out + k.boot_hinge_t, z_in + 0.5), op="cut")

    # ---- RESET: pinhole with a short guide sleeve; charge LED: light hole
    rs = d["reset"]
    if rs["guide"]:
        s.cyl("bk_reset_guide", BACK, rs["x"], rs["y"], (z_in - ov, rs["z_guide_tip"]), rs["guide_od"], kind="shell")
    s.cyl("bk_reset_hole", BACK, rs["x"], rs["y"], (z_out - 1, (rs["z_guide_tip"] if rs["guide"] else z_in) + 0.5), k.reset_hole_d, op="cut")
    if num(k.edge_relief) > 0:
        s.hole_relief("bk_reset_hole_relief", BACK, rs["x"], rs["y"], z_out, k.reset_hole_d, k.edge_relief)
    if num(k.led_hole_on) >= 0.5:
        s.cyl("bk_led_hole", BACK, d["led"]["x"], d["led"]["y"], thru, k.led_hole_d, op="cut")
        if num(k.edge_relief) > 0:
            s.hole_relief("bk_led_hole_relief", BACK, d["led"]["x"], d["led"]["y"], z_out, k.led_hole_d, k.edge_relief)

    # ---- keyring hole (the lug itself is built with the outer block, above), bevelled on both sides
    s.cyl("bk_lug_hole", BACK, lg["x"], lg["hole_y"], (lg["z0"] - 1, lg["z1"] + 1), k.lug_hole, op="cut")
    if lb > 0:
        s.hole_relief("bk_lug_hole_bevel_back", BACK, lg["x"], lg["hole_y"], z_out, k.lug_hole, sy.lug_bevel)
        s.cone_cut_z("bk_lug_hole_bevel_front", BACK, lg["x"], lg["hole_y"], (lg["z1"] - sy.lug_bevel, lg["z1"] + 0.2), k.lug_hole, k.lug_hole + (sy.lug_bevel + 0.2) * 2)

    s.look(BACK, *SHELL_LOOKS[BACK])


# =====================================================================================================================
# 6c. model: front shell (bezel)
# =====================================================================================================================
FRONT = "front_shell"


def build_front_shell(s, p, d):
    """The bezel: front face + side walls from the split plane up, the tongue that slides inside the back
    shell's wall, the bridge tab that closes the USB notch, hold-downs for the board, the display
    window and the three plunger holes.  Built in the board frame, in assembled position.

    It prints upside down, outer front face (Z = d['z_front_out']) on the bed: walls, tongue, tab, hold-downs
    and collars all rise straight from the face; the window chamfer, the finger dishes, the wide bevel, the ribs
    and the flanks of the snap beads are slopes of 45 degrees or steeper; the floors of the shallow recesses are short
    bridges.  No supports.
    Order: outer block -> bevel and waists -> tongue -> cavity -> tongue lead-in -> pieces added -> cuts."""
    k = p.case
    ov = WALL_OVERLAP
    f, tg, sn = d["front"], d["tongue"], d["snap"]
    z_split, z_in, z_out = d["z_split"], d["z_front_in"], d["z_front_out"]
    oy0 = d["out_y0"]
    below = tg["z_tip"] - 1                               # a Z safely below the tongue tip
    st, sy = d["style"], p.style
    bd, crown = st["body"], st["crown"]
    over = z_out + 1                                      # a Z safely above the front face

    # ---- outer block (same outline as the back shell) with a wide 45 degree bevel round the front face.  The waist cuts
    # take the bevel away along the waists: the gold side brackets stand there
    s.poly_z("fr_outer", FRONT, bd["octagon"], (z_split, z_out), kind="shell")
    s.chamfer("fr_face_bevel", FRONT, edge_middles(bd["octagon"], z_out), sy.front_bevel)
    for side, poly in bd["waist"].items():
        s.poly_z(f"fr_waist_{side}", FRONT, poly, (z_split - 1, over), op="cut")
    # ---- tongue: a plug that fits inside the back shell's wall with lip_gap of air, hollowed by the cavity cut.
    # The cavity runs from below the tongue tip up to the inside of the front face, so above the split the side
    # wall is case.wall + lip_gap + lip_w thick and the tongue is its inner part carried on downward.
    s.rrect_z("fr_tongue", FRONT, (f["tg_x0"], f["tg_x1"]), (f["tg_y0"], f["tg_y1"]), tg["corner_r"], (tg["z_tip"], z_split + ov), kind="shell")
    s.rrect_z("fr_cavity", FRONT, (f["in_x0"], f["in_x1"]), (f["in_y0"], f["in_y1"]), k.cavity_r, (below, z_in), op="cut")
    # lead-in: the lowest lip_lead of the tongue's outer face slopes lip_lead_w inward, all the way round
    s.chamfer("fr_tongue_lead", FRONT, ((f["tg_x0"].val + f["tg_x1"].val) / 2, f["tg_y0"].val, tg["z_tip"].val), k.lip_lead, k.lip_lead_w)

    # ---- 45 degree ribs in the corner between face and side walls, under the grooves of the green strips
    rib = sy.strip_rib
    if num(rib) > 0:
        for name, xw, sg in (("left", f["in_x0"], 1), ("right", f["in_x1"], -1)):
            s.poly_y(f"fr_strip_rib_{name}", FRONT, [(xw - ov * sg, z_in + ov), (xw + rib * sg, z_in + ov), (xw + rib * sg, z_in * 1), (xw * 1, z_in - rib), (xw - ov * sg, z_in - rib)],
                     (d["waist_y0"] * 1, d["waist_y1"] * 1), kind="shell")

    # ---- bridge tab: fills the back shell's USB notch from the top of the plug opening up to the rim, in the
    # wall thickness; lower corners rounded so it finds the notch; behind it the gap to the tongue is filled
    tb = f["tab"]
    s.rrect_x("fr_usb_tab", FRONT, (tb["y0"], tb["y1"]), (tb["z0"], tb["z1"] + k.usb_tab_lead + ov), k.usb_tab_lead, (tb["x0"], tb["x1"]), kind="shell")
    s.box("fr_usb_tab_root", FRONT, (tb["x1"] - ov, f["tg_x0"] + ov), (tb["y0"], tb["y1"]), (f["z_lead"], z_split + ov), kind="shell")

    # ---- hold-downs: blocks on the wall above the back shell's support posts, stopping hold_gap above the board
    for name, xs, ys in f["holds"]:
        s.box(f"fr_hold_{name}", FRONT, xs, ys, (f["z_hold"], z_in + ov), kind="shell")

    # ---- buttons.  With caps: a square hole for each, 45 degrees wider on the inside so the caps find it when the case is closed.
    # Without caps: plain round holes in a square dished key area; under it the face is thickened inside by a square
    # collar so the hole keeps its guiding length; with very proud plungers a low guard ring stands on the outer face instead
    bl = buttons(p)
    if d["caps"]:
        for q in st["rings"]:
            s.rr_z(f"fr_key_hole_{q['name']}", FRONT, q["mouth"], (z_in - 1, over), op="cut")
            if num(k.hole_lead) > 0:
                e = 0.2
                s.rr_z(f"fr_key_hole_lead_{q['name']}", FRONT, style_layout.grow_rrect(q["mouth"], num(k.hole_lead) + e), (z_in - e, z_in + k.hole_lead), op="cut", taper=V(-45, unit="deg"))
        bl = []
    if d["dish"]:
        for q in st["rings"]:
            s.rr_z(f"fr_collar_{q['name']}", FRONT, q["collar"], (f["z_collar"], z_in + ov), kind="shell")
    if d["guard"]:
        for name, bx_, by_ in bl:
            s.cyl(f"fr_guard_{name}", FRONT, bx_, by_, (z_out - ov, d["z_front_top"]), d["hole_d"] + k.guard_wall * 2, kind="shell")
    for name, bx_, by_ in bl:
        s.cyl(f"fr_hole_{name}", FRONT, bx_, by_, (f["z_hole_in"] - 1, d["z_front_top"] + 1), d["hole_d"], op="cut")
    if num(k.hole_lead) > 0:
        # 45 degree countersink on the inside end of each hole: the plunger tips find their holes when the case is closed
        extra = 0.2
        for name, bx_, by_ in bl:
            s.cone_cut_z(f"fr_hole_lead_{name}", FRONT, bx_, by_, (f["z_hole_in"] - extra, f["z_hole_in"] + k.hole_lead), d["hole_d"] + (k.hole_lead + extra) * 2, d["hole_d"])
    if d["dish"]:
        # square dish: its floor lies dish_depth deep, the walls widen by dish_angle up to the outer face (and 0.2 beyond)
        for q in st["rings"]:
            s.rr_z(f"fr_dish_{q['name']}", FRONT, q["floor"], (z_out - k.dish_depth, z_out + 0.2), op="cut", taper=k.dish_angle * 1)

    # ---- recesses for the glued-on gold and green parts (style_layout.py), and the thin panel line.  All are shallow
    # and narrow enough to print face down as short bridges
    rz = (z_out - sy.recess_d, over)
    s.poly_z("fr_recess_crown", FRONT, crown["recess"], rz, op="cut", holes=[crown["island"]])
    s.poly_z("fr_recess_crown_tip", FRONT, crown["tip_recess"], rz, op="cut")
    for q in st["rings"]:
        s.rr_z(f"fr_recess_ring_{q['name']}", FRONT, q["recess_outer"], rz, op="cut", hole=q["recess_inner"])
    for side, q in st["side"].items():
        s.poly_z(f"fr_groove_{side}", FRONT, q["groove"], (z_out - sy.strip_groove_d, over), op="cut")
    for name, poly in zip(("top", "bottom"), st["front"]["panel_line"]):
        s.poly_z(f"fr_panel_line_{name}", FRONT, poly, (z_out - sy.engrave_d, over), op="cut")
    # ribs that stay standing in the crown's recess: short bridges when it prints face down.  After the panel line, which
    # would cut through the long ones under the horns
    s.boxes_z("fr_seat_ribs", FRONT, crown["ribs"], (z_out - sy.recess_d - 0.2, z_out), kind="shell")
    s.boxes_z("fr_ring_ribs", FRONT, [r for q in st["rings"] for r in q["ribs"]], (z_out - sy.recess_d - 0.2, z_out), kind="shell")

    # ---- display window over the lit area: straight through the face, then a 45 degree chamfer opening outward
    # (the dark glass ledge below the lit area stays behind the bezel: d['window']['y0'] is above oled.dark_y1)
    w = d["window"]
    s.rrect_z("fr_window", FRONT, (w["x0"], w["x1"]), (w["y0"], w["y1"]), k.window_r, (z_in - 1, z_out + 1), op="cut")
    if num(k.window_chamfer) > 0:
        s.rrect_z("fr_window_chamfer", FRONT, (w["x0"], w["x1"]), (w["y0"], w["y1"]), k.window_r, (z_out - k.window_chamfer, z_out + 0.2), op="cut",
                  taper=V(45, unit="deg"))

    # ---- shallow pocket in the inside of the face over the OLED header stubs; the front half of the fingernail slot
    if num(k.hdr_pocket_d) > 0:
        hp = d["hdr_pocket"]
        s.box("fr_hdr_pocket", FRONT, (hp["x0"], hp["x1"]), (hp["y0"], hp["y1"]), (z_in - 0.5, hp["z1"]), op="cut")
    if num(k.pry_front_h) > 0:
        pr = d["pry"]
        s.box("fr_pry_slot", FRONT, (pr["x0"], pr["x1"]), (oy0 - 1, pr["fy1"]), (z_split - 0.5, pr["fz1"]), op="cut")

    s.look(FRONT, *SHELL_LOOKS[FRONT])


# =====================================================================================================================
# 6d. model: the three loose button caps
# =====================================================================================================================
CAPS = ("button_cap_left", "button_cap_mid", "button_cap_right")


def build_caps(s, p, d):
    """Square caps like the keys in the owner's picture.  Each lies on its round plunger, which stands in a blind hole under the
    cap; the rim at its foot is wider than the hole in the front face, so the cap cannot fall out.  They print standing on
    that rim: nothing hangs over, only the bottom of the blind hole is a short round bridge."""
    k, cp = p.case, d["cap"]
    for q, name in zip(d["style"]["rings"], CAPS):
        cx, cy, r = q["cx"], q["cy"], q["cap"]
        s.rr_z(name + "_rim", name, q["flange"], (cp["z0"], cp["z1"]), kind="cap")
        s.rr_z(name + "_body", name, r, (cp["z0"], cp["z_top"]), kind="cap")
        if num(k.cap_bevel) > 0:
            s.chamfer(name + "_bevel", name, (cx, r["y0"], num(cp["z_top"])), k.cap_bevel)
        s.cyl(name + "_socket", name, cx, cy, (cp["z0"] - 1, cp["z_socket"]), cp["socket_d"], op="cut")
        s.cone_cut_z(name + "_socket_lead", name, cx, cy, (cp["z0"] - 0.2, cp["z0"] + 0.4), cp["socket_d"] + 1.2, cp["socket_d"])
        s.look(name, CAP_LOOK)


# =====================================================================================================================
# 7. SolidCraft helpers
# =====================================================================================================================
SC_AT_ONCE = int(os.environ.get("SC_AT_ONCE", 5))          # SolidCraft processes running at the same time (about 0.4 GB each)
_SC_SLOTS = threading.BoundedSemaphore(SC_AT_ONCE)


SC_TIMES = []           # (seconds, what) of every SolidCraft run, written to build/times.txt


def _sc(args):
    with _SC_SLOTS:
        t0 = time.time()
        r = subprocess.run([SC] + args, capture_output=True, text=True)
        SC_TIMES.append((time.time() - t0, " ".join(os.path.basename(a) for a in args[:2])))
    return r.returncode, r.stdout, r.stderr


def side_by_side(jobs):
    """Run functions that do not depend on each other at the same time; returns their results in order.  Each job works
    on the saved design with its own SolidCraft process; _sc() keeps the number of processes at SC_AT_ONCE."""
    with ThreadPoolExecutor(max(len(jobs), 1)) as pool:
        running = [pool.submit(job) for job in jobs]
        return [r.result() for r in running]


def in_parts(items, n):
    """The list cut into at most n consecutive parts of about equal length."""
    size = max(1, math.ceil(len(items) / n))
    return [items[i:i + size] for i in range(0, len(items), size)]


def dealt_out(items, n):
    """The list dealt out like cards to at most n hands: neighbours cost about the same time, so every hand gets its share of the slow ones."""
    return [items[k::n] for k in range(min(n, len(items)))]


def gathered(hands):
    """dealt_out() backwards."""
    return [hands[i % len(hands)][i // len(hands)] for i in range(sum(len(h) for h in hands))]


def _write_steps(steps, name):
    os.makedirs(BUILD, exist_ok=True)
    path = os.path.join(BUILD, name + ".json")
    with open(path, "w") as f:
        json.dump(steps, f, indent=1)
    return path


def run_steps(steps, name, base=None, save=None):
    """Write the steps to work/build/<name>.json and run them (on top of the design `base`, if given).
    Returns the list of per-step replies.  Raises BuildError naming the failing step / feature."""
    path = _write_steps(steps, name)
    args = ["run", path, "--param-check", "strict", "--results"]
    if base:
        args += ["--in", base]
    if save:
        os.makedirs(os.path.dirname(save), exist_ok=True)
        args += ["--save", save]
    rc, out, err = _sc(args)
    reply = None
    if out.strip():
        try:
            reply = json.loads(out)
        except json.JSONDecodeError:
            reply = None
    if isinstance(reply, dict) and "error" in reply:
        e = reply["error"]
        n = e.get("step")
        step = steps[n - 1] if isinstance(n, int) and 0 < n <= len(steps) else {}
        feat = step.get("params", {}).get("name") or step.get("params", {}).get("sketch") or "?"
        raise BuildError(f"SolidCraft refused step {n} of {path} ({e.get('command')}, feature '{feat}'):\n  {e.get('error')}")
    if rc != 0 or not isinstance(reply, list):
        raise BuildError(f"SolidCraft failed on {path} (exit {rc}):\n  {err.strip() or out.strip()[:2000]}")
    warnings = [f"step {i + 1} ({steps[i]['command']} '{steps[i]['params'].get('name', '')}'): {r['warning']}"
                for i, r in enumerate(reply) if isinstance(r, dict) and r.get("warning")]
    missed = [f"step {i + 1} ({steps[i]['command']} '{steps[i]['params'].get('name', '')}'): the cut/join changed no body (it missed its target)"
              for i, r in enumerate(reply)
              if isinstance(r, dict) and "changed_bodies" in r and steps[i]["params"].get("operation") in ("cut", "join") and not r["changed_bodies"]]
    if warnings or missed:
        raise BuildError("SolidCraft built the model but reported:\n  - " + "\n  - ".join(warnings + missed))
    return reply


def eval_design(path):
    """`sc eval` report of a saved design or script: {bodies, params, sketches, timeline, ...}."""
    rc, out, err = _sc(["eval", path])
    try:
        rep = json.loads(out)
    except json.JSONDecodeError:
        raise BuildError(f"SolidCraft could not open {path} (exit {rc}):\n  {err.strip()}") from None
    rep["_exit"] = rc
    return rep


def verify_design(path, s, check_bbox_kinds=("hw",), tol=1e-3):
    """Re-open the saved design and check: every expected body is there, closed, in one piece; no feature failed
    or warned; hardware bodies have exactly the bounding box Python computed from params.json (this catches a
    wrong expression).  Returns (report, problems)."""
    rep = eval_design(path)
    problems = []
    got = {b["name"]: b for b in rep.get("bodies", [])}
    for name, info in s.bodies.items():
        b = got.get(name)
        if b is None:
            problems.append(f"body '{name}' is missing from {os.path.basename(path)}")
            continue
        if not b["closed"]:
            problems.append(f"body '{name}' is not a closed solid")
        if b["kernel"]["shells"] != 1 and name not in INLAYS:
            problems.append(f"body '{name}' is in {b['kernel']['shells']} separate pieces")
        if info["kind"] in check_bbox_kinds:
            for i, ax in enumerate("XYZ"):
                for side, want in (("min", info["bbox"][0][i]), ("max", info["bbox"][1][i])):
                    if abs(b["bbox"][side][i] - want) > tol:
                        problems.append(f"body '{name}': {ax} {side} is {b['bbox'][side][i]:.4f} in SolidCraft but {want:.4f} from params.json")
    for name in got:
        if name not in s.bodies:
            problems.append(f"unexpected body '{name}' in {os.path.basename(path)}")
    for t in rep.get("timeline", []):
        if t.get("error"):
            problems.append(f"feature '{t['name']}' failed: {t['error']}")
        if t.get("warning"):
            problems.append(f"feature '{t['name']}' warns: {t['warning']}")
    for q in rep.get("params", []):
        if q.get("error"):
            problems.append(f"parameter '{q['name']}': {q['error']}")
    return rep, problems


def saved_groups(path):
    """[(folder name, number of features)] of the timeline folders stored in a saved .sc file (a zip container
    with a document.json).  `sc eval` and `sc script` do not show folders, so this reads the file itself."""
    import zipfile
    try:
        with zipfile.ZipFile(path) as z:
            doc = json.loads(z.read("document.json"))
    except (OSError, KeyError, ValueError, zipfile.BadZipFile):
        return None
    return [(g.get("name", "?"), len(g.get("features", []))) for g in doc.get("timeline_groups", [])]


def inspect_design(design, steps, name="_inspect"):
    """Run inspect.* / model.* / export steps on top of a saved design; returns their replies (design unchanged)."""
    return run_steps(steps, name, base=design)


def interference(design, bodies, exclude_pairs=(), name="_interference"):
    """[{a, b, volume_mm3, ...}] for every overlapping pair among `bodies` (exclude_pairs: [[a, b], ...]).
    Calls that run side by side need different names."""
    if len(bodies) < 2:
        return []
    r = inspect_design(design, [{"command": "inspect.interference", "params": {"bodies": list(bodies), "exclude_pairs": [list(q) for q in exclude_pairs]}}], name)[0]
    if r.get("unchecked"):
        raise BuildError(f"interference check could not check: {r['unchecked']}")
    return r["interferences"]


def box_gap(a, b):
    """Distance between two bounding boxes: the bodies in them are at least this far apart."""
    return math.sqrt(sum(max(0.0, a["min"][i] - b["max"][i], b["min"][i] - a["max"][i]) ** 2 for i in range(3)))


def all_overlaps(design, s):
    """Every overlap between two bodies of the case, or between the case and the dummy hardware.  Split into jobs that run side by
    side: front half in itself, back half in itself, each half with the hardware, front half with back half.  Together: every pair."""
    halves = {h: [n for n in [h] + s.parts + s.caps if n in s.bodies and (n == h or INLAYS.get(n, FRONT) == h)] for h in (FRONT, BACK)}
    pairs = lambda names: [[a, b] for i, a in enumerate(names) for b in names[i + 1:]]                       # noqa: E731
    jobs = []
    for h, names in halves.items():
        if names:
            jobs += [lambda h=h, names=names: interference(design, names, (), f"_overlap_{h}"),
                     lambda h=h, names=names: interference(design, names + s.hardware, pairs(names) + hardware_pairs(s), f"_overlap_{h}_hw")]
    jobs.append(lambda: interference(design, halves[FRONT] + halves[BACK], pairs(halves[FRONT]) + pairs(halves[BACK]), "_overlap_halves"))
    return [q for r in side_by_side(jobs) for q in r]


def fill_engravings(s, *shells):
    """Steps that switch the engraving of these shells off: the shell is then as if its coloured inlay were part of it, which is how
    it is once printed and painted.  The runs that move things measure many times; without the hundreds of small faces they are quick."""
    return [{"command": "timeline.suppress", "params": {"feature": ENGRAVINGS[h], "suppressed": True}} for h in shells if ENGRAVINGS[h] in s.features]


def clearance_table(design, group_a, group_b, name="_clearance"):
    """{a: {b: distance_mm}} smallest distance from every body of group_a to every body of group_b (0 = touching or overlapping)."""
    if not group_a or not group_b:
        return {}
    r = inspect_design(design, [{"command": "inspect.clearance", "params": {"bodies": list(group_a), "against": list(group_b), "nearest": len(group_b)}}], name)[0]
    if r.get("unchecked"):
        raise BuildError(f"clearance check could not measure: {r['unchecked']}")
    table = {a: {} for a in group_a}
    for a, lst in r["nearest"].items():
        for e in lst:
            table[a][e["body"]] = e["distance_mm"]
    for q in r.get("overlaps", []):
        for a, b_ in ((q["a"], q["b"]), (q["b"], q["a"])):
            if a in table:
                table[a][b_] = 0.0
    return table


def drop_in_check(design, s, shell, step=1.0):
    """Can the assembled board be lowered straight along Z into `shell`?  The whole dummy assembly (without the
    cable plug) is lifted in `step` mm steps until its deepest point is above the shell's rim; at every height the
    distance from the shell to every hardware body is measured.  Runs on top of the saved design, saves nothing.
    Returns {"positions": n, "lift": mm, "clashes": [(lift, body, mm3)], "min": {body: (smallest distance, lift)}}."""
    hw = [n for n in s.hardware if n != "hw_usb_plug"]
    z_low = min(s.bodies[n]["bbox"][0][2] for n in hw)
    z_rim = s.bodies[shell]["bbox"][1][2]
    n = int(math.ceil((z_rim - z_low + 0.5) / step))
    lifts = [(i + 1) * step for i in range(n)]

    def part(k, heights):
        first = fill_engravings(s, shell)
        steps, prev = [], 0.0
        for lift in heights:
            steps.append({"command": "solid.move", "params": {"bodies": hw, "translate": [0, 0, lift - prev]}})
            steps.append({"command": "inspect.clearance", "params": {"bodies": [shell], "against": hw, "nearest": len(hw)}})
            prev = lift
        return inspect_design(design, first + steps, f"_drop_in_{k}")[len(first) + 1::2]

    replies = gathered(side_by_side([lambda k=k, h=h: part(k, h) for k, h in enumerate(dealt_out(lifts, SC_AT_ONCE))]))
    res = {"positions": n, "step": step, "lift": n * step, "clashes": [], "min": {}}
    for lift, r in zip(lifts, replies):
        if r.get("unchecked"):
            raise BuildError(f"drop-in check could not measure at lift {lift:g}: {r['unchecked']}")
        for q in r.get("overlaps", []):
            other = q["b"] if q["a"] == shell else q["a"]
            res["clashes"].append((lift, other, q["volume_mm3"]))
        for e in r["nearest"].get(shell, []):
            if e["body"] not in res["min"] or e["distance_mm"] < res["min"][e["body"]][0]:
                res["min"][e["body"]] = (e["distance_mm"], lift)
    return res


def close_check(design, s, d, fine=0.5, coarse=1.0, snap_step=0.15):
    """Can the front shell be lowered straight along -Z onto the loaded tray (board in the back shell, cable
    plugged in)?  Runs on top of the saved design, saves nothing.

    Pass 1, snap beads suppressed: the front shell is lifted in `fine` steps over the depth of the tongue, then
    in `coarse` steps until its lowest point (the bridge tab) is above everything; at every height its distance
    to the back shell and to every hardware body is measured.  Nothing may overlap.
    Pass 2, with the beads: lifted in `snap_step` steps while the beads pass the rim.  Here the beads MUST
    overlap the back shell's wall (that is the snap: the wall springs out and back); the overlap is reported.
    Returns {"positions", "lift", "clashes": [(lift, body, mm3)], "min": {body: (smallest distance, lift)},
             "snap": {"max_mm3", "at", "from", "to", "positions"}}."""
    others = [BACK] + s.hardware + s.caps                            # the caps lie on the plungers; the inlays count as part of their shells here, see fill_engravings()

    def can_meet(a, b):
        """Everything moves straight along Z, so a can only touch b if their outlines overlap from above and b reaches higher than a's underside."""
        (a0, a1), (b0, b1) = s.bodies[a]["bbox"], s.bodies[b]["bbox"]
        return all(a0[i] < b1[i] and b0[i] < a1[i] for i in (0, 1)) and b1[2] > a0[2]

    # what is glued to the front shell travels with it; parts that cannot meet anything on the way are left out (exact, and much quicker)
    moved = [FRONT] + [n for n in s.parts if n not in INLAYS and any(can_meet(n, o) for o in others)]
    tg, sn = d["tongue"], d["snap"]
    z_low = s.bodies[FRONT]["bbox"][0][2]
    z_top = max(s.bodies[n]["bbox"][1][2] for n in others)
    depth = d["z_split"].val - tg["z_tip"].val                       # the tongue is engaged over this lift
    lifts = [fine * (i + 1) for i in range(int(math.ceil((depth + 0.5) / fine)))]
    while lifts[-1] < z_top - z_low + 0.5:
        lifts.append(lifts[-1] + coarse)
    beads = [f"fr_snap_bead_{q['name']}" for q in d["snaps"]]
    filled = fill_engravings(s, FRONT, BACK)

    def part(k, heights):
        steps = [{"command": "timeline.suppress", "params": {"feature": b_, "suppressed": True}} for b_ in beads] + filled
        prev = 0.0
        for lift in heights:
            steps.append({"command": "solid.move", "params": {"bodies": moved, "translate": [0, 0, lift - prev]}})
            steps.append({"command": "inspect.clearance", "params": {"bodies": moved, "against": others, "nearest": len(others)}})
            prev = lift
        return inspect_design(design, steps, f"_close_{k}")[len(beads) + len(filled) + 1::2]

    # pass 2: the snap itself
    span = depth - (sn["z"].val - sn["bead_d"].val / 2 - tg["z_tip"].val) + 2 * snap_step      # until the beads are above the rim
    lifts2 = [snap_step * (i + 1) for i in range(int(math.ceil(span / snap_step)))]

    def snap_pass():
        steps = list(filled)
        for _ in lifts2:
            steps.append({"command": "solid.move", "params": {"bodies": [FRONT], "translate": [0, 0, snap_step]}})
            steps.append({"command": "inspect.interference", "params": {"bodies": [FRONT, BACK]}})
        return inspect_design(design, steps, "_close_snap")[len(filled) + 1::2]

    *replies, snap_replies = side_by_side([lambda k=k, h=h: part(k, h) for k, h in enumerate(dealt_out(lifts, SC_AT_ONCE))] + [snap_pass])
    replies = gathered(replies)
    res = {"positions": len(lifts), "lift": lifts[-1], "fine": fine, "coarse": coarse, "moved": moved, "clashes": [], "min": {}}
    for i, lift in enumerate(lifts):
        r = replies[i]
        if r.get("unchecked"):
            raise BuildError(f"closing check could not measure at lift {lift:g}: {r['unchecked']}")
        for q in r.get("overlaps", []):
            res["clashes"].append((lift, f"{q['a']} x {q['b']}", q["volume_mm3"]))
        for near in r["nearest"].values():
            for e in near:
                if e["body"] not in res["min"] or e["distance_mm"] < res["min"][e["body"]][0]:
                    res["min"][e["body"]] = (e["distance_mm"], lift)
    vols = []
    for i, lift in enumerate(lifts2):
        r = snap_replies[i]
        if r.get("unchecked"):
            raise BuildError(f"snap check could not check at lift {lift:g}: {r['unchecked']}")
        vols.append((lift, sum(q["volume_mm3"] for q in r["interferences"])))
    hit = [(lift, v) for lift, v in vols if v > 1e-6]
    res["snap"] = {"positions": len(lifts2), "step": snap_step, "max_mm3": max((v for _, v in hit), default=0.0),
                   "at": max(hit, key=lambda q: q[1])[0] if hit else None,
                   "from": hit[0][0] if hit else None, "to": hit[-1][0] if hit else None, "free_above": lifts2[-1] if not vols[-1][1] > 1e-6 else None}
    return res


def press_check(design, s, p, d):
    """Do the button caps move freely?  On the built model every cap is pushed down by the travel + btn.z_tip_u (a plunger that stands
    low) and lifted by btn.z_tip_u (one that stands high), each time in the middle of its hole and pushed aside by half its air.
    It must meet neither the front shell, nor its gold ring, nor the switch body.  Returns {"down", "up", "aside", "clashes": [(where, pair, mm3)],
    "room_up": mm between rim and front face, "room_down": mm between rim and switch body}."""
    if not s.caps:
        return None
    bt = p.btn
    down, up, side = num(bt.travel) + num(bt.z_tip_u), num(bt.z_tip_u), num(p.case.cap_gap) / 2
    fixed = [FRONT] + [n for n in RINGS if n in s.bodies] + [f"hw_sw_{n}" for n, _, _ in buttons(p)]
    keep_out = [[a, b_] for i, a in enumerate(fixed) for b_ in fixed[i + 1:]]
    first = fill_engravings(s, FRONT)
    places = [(f"{'pressed' if z < 0 else 'raised'} {abs(z):.2f}{where}", [x, y, z]) for z in (-down, up) for where, x, y in (("", 0, 0), (", aside +X +Y", side, side), (", aside -X -Y", -side, -side))]
    steps, at = list(first), [0, 0, 0]
    for _, q in places:
        steps.append({"command": "solid.move", "params": {"bodies": s.caps, "translate": [round(q[i] - at[i], 6) for i in range(3)]}})
        steps.append({"command": "inspect.interference", "params": {"bodies": s.caps + fixed, "exclude_pairs": keep_out}})
        at = q
    replies = inspect_design(design, steps, "_press")[len(first) + 1::2]
    res = {"down": down, "up": up, "aside": side, "clashes": [], "room_up": d["z_front_in"].val - d["cap"]["z1"].val, "room_down": d["cap"]["z0"].val - num(bt.z_body)}
    for (what, _), r in zip(places, replies):
        if r.get("unchecked"):
            raise BuildError(f"button cap check could not check: {r['unchecked']}")
        res["clashes"] += [(what, f"{q['a']} x {q['b']}", q["volume_mm3"]) for q in r["interferences"]]
    return res


def joint_measure(design, p, d):
    """Measure the joint between the two shells on the built model (face to face, with inspect.measure) and
    compare with what the parameters ask for.  Returns [(what, expected mm, measured mm)]; raises if one differs."""
    k = p.case
    f, sn, uo, tb = d["front"], d["snap"], d["usb_open"], d["front"]["tab"]
    cx0, cx1, cy0, cy1 = (d[n].val for n in ("cav_x0", "cav_x1", "cav_y0", "cav_y1"))
    zs = d["z_split"].val
    z = (zs + sn["z"].val + sn["bead_d"].val / 2) / 2                         # between the beads and the rim
    low = min(q["y"].val for q in d["snaps"]) + sn["groove_len"].val / 2
    y_free = (low + min(uo["y0"].val, d["mic_relief"]["y0"].val)) / 2        # a Y with no snap, notch or pocket
    x_free = (f["in_x0"].val + d["pry"]["x0"].val) / 2
    gap = num(k.lip_gap)
    pairs = [("tongue to wall, left (-X) side", gap, (f["tg_x0"].val, y_free, z), (cx0, y_free, z)),
             ("tongue to wall, right (+X) side", gap, (f["tg_x1"].val, y_free, z), (cx1, y_free, z)),
             ("tongue to wall, button end (-Y)", gap, (x_free, f["tg_y0"].val, z), (x_free, cy0, z)),
             ("tongue to wall, OLED end (+Y)", gap, (x_free, f["tg_y1"].val, z), (x_free, cy1, z))]
    for q in d["snaps"]:
        fx, bz = (q["x_tongue"].val + q["x_crest"].val) / 2, (sn["bead_d"].val + num(k.snap_crest)) / 4                      # middle of the upper flanks: bead, groove
        gx, gz = (num(q["x"]) + q["x_floor"].val) / 2, (sn["groove_d"].val + sn["groove_floor"].val) / 4
        pairs.append((f"snap bead to groove, upper flank, {q['name']}", num(k.snap_clear) - num(k.snap_pull) / math.sqrt(2), (fx, q["y"].val, q["z"].val + bz), (gx, q["y"].val, q["z_groove"].val + gz)))
        pairs.append((f"snap bead to groove, {q['name']}", num(k.snap_clear), (q["x_crest"].val, q["y"].val, q["z"].val), (q["x_floor"].val, q["y"].val, q["z_groove"].val)))
    xm, zm = (num(tb["x0"]) + num(tb["x1"])) / 2, (num(tb["z0"]) + num(tb["z1"])) / 2
    pairs += [("USB bridge tab to notch, lower side", num(k.usb_tab_gap), (xm, num(tb["y0"]), zm), (xm, uo["y0"].val, zm)),
              ("USB bridge tab to notch, upper side", num(k.usb_tab_gap), (xm, num(tb["y1"]), zm), (xm, uo["y1"].val, zm)),
              ("rim to rim at the split plane", 0.0, (xm, y_free, zs), (xm, y_free, zs))]
    steps = [{"command": "inspect.measure", "params": {"items": [{"type": "face", "body": FRONT, "point": [round(v, 6) for v in a]},
                                                                  {"type": "face", "body": BACK, "point": [round(v, 6) for v in b_]}]}}
             for _, _, a, b_ in pairs]
    replies = inspect_design(design, steps, "_joint")
    out, bad = [], []
    for (what, want, _, _), r in zip(pairs, replies):
        got = r["distance_mm"]
        out.append((what, want, got))
        if abs(got - want) > 0.005:
            bad.append(f"{what}: {got:.3f} mm in the model, {want:.3f} expected from params.json")
    if bad:
        raise BuildError("the joint between the shells is not what the parameters ask for (generator bug):\n  - " + "\n  - ".join(bad))
    return out


def _stl_triangles(path):
    """Vertices of a binary STL as an (n, 3, 3) float array."""
    import numpy as np
    with open(path, "rb") as f:
        f.seek(80)
        n = int(np.frombuffer(f.read(4), dtype="<u4")[0])
        rec = np.frombuffer(f.read(n * 50), dtype=np.dtype([("n", "<f4", 3), ("v", "<f4", (3, 3)), ("a", "<u2")]))
    if len(rec) != n or n == 0:
        raise BuildError(f"{path} is not a complete binary STL")
    return rec["v"].astype("f8")


def stl_check(path):
    """Read a binary STL: {"triangles", "min": [x,y,z], "max": [x,y,z], "open_edges"}.  open_edges = 0 means every
    edge is shared by exactly two triangles (a closed, printable skin)."""
    import numpy as np
    v = _stl_triangles(path)
    uniq, idx = np.unique(np.round(v.reshape(-1, 3), 4), axis=0, return_inverse=True)
    tri = idx.reshape(-1, 3)
    edges = np.sort(np.concatenate([tri[:, [0, 1]], tri[:, [1, 2]], tri[:, [2, 0]]]), axis=1)
    _, counts = np.unique(edges, axis=0, return_counts=True)
    return {"triangles": len(v), "min": v.reshape(-1, 3).min(axis=0).tolist(), "max": v.reshape(-1, 3).max(axis=0).tolist(),
            "open_edges": int((counts != 2).sum())}


def stl_slice(v, z, x0, y0, nx, ny, res):
    """Cross-section of a mesh at height z as a boolean picture: pixel [j, i] is the point (x0 + (i + .5) res, y0 + (j + .5) res)."""
    import numpy as np
    zz = v[:, :, 2] - z
    zz[zz == 0] = 1e-9
    cut = v[(zz.min(axis=1) < 0) & (zz.max(axis=1) > 0)]
    flip = np.zeros((ny, nx + 1), np.uint8)
    if len(cut):
        h = cut[:, :, 2] - z
        h[h == 0] = 1e-9
        seg = []
        with np.errstate(divide="ignore", invalid="ignore"):           # level edges give nonsense here and are not ok, so never used
            for a, b in ((0, 1), (1, 2), (2, 0)):
                t = h[:, a] / (h[:, a] - h[:, b])
                ok = h[:, a] * h[:, b] < 0
                seg.append((cut[:, a, :2] + t[:, None] * (cut[:, b, :2] - cut[:, a, :2]), ok))
        pts = np.stack([q for q, _ in seg], 1)
        ok = np.stack([o for _, o in seg], 1)
        two = np.sort(np.argsort(~ok, axis=1, kind="stable")[:, :2], axis=1)
        p, q = pts[np.arange(len(pts)), two[:, 0]], pts[np.arange(len(pts)), two[:, 1]]
        lo, hi = np.where(p[:, 1] < q[:, 1], p[:, 1], q[:, 1]), np.where(p[:, 1] < q[:, 1], q[:, 1], p[:, 1])
        j0, j1 = np.ceil((lo - y0) / res - 0.5).astype(int).clip(0, ny), np.ceil((hi - y0) / res - 0.5).astype(int).clip(0, ny)
        rows = np.concatenate([np.arange(a, b) for a, b in zip(j0, j1)] or [np.zeros(0, int)])
        idx = np.repeat(np.arange(len(p)), j1 - j0)
        y = y0 + (rows + 0.5) * res
        x = p[idx, 0] + (y - p[idx, 1]) * (q[idx, 0] - p[idx, 0]) / (q[idx, 1] - p[idx, 1])
        np.bitwise_xor.at(flip, (rows, np.ceil((x - x0) / res - 0.5).astype(int).clip(0, nx)), 1)
    return np.bitwise_xor.accumulate(flip, axis=1)[:, :nx].astype(bool)


def far_from(mask, limit):
    """Distance (in pixels, at most `limit`) from every pixel to the nearest True pixel of the mask."""
    import numpy as np
    h, w = mask.shape
    g = np.where(mask, 0.0, float(limit))
    for i in range(1, h):
        g[i] = np.minimum(g[i], g[i - 1] + 1)
    for i in range(h - 2, -1, -1):
        g[i] = np.minimum(g[i], g[i + 1] + 1)
    g2 = g * g
    out = g2.copy()
    for k in range(1, min(limit, w)):
        out[:, k:] = np.minimum(out[:, k:], g2[:, :-k] + k * k)
        out[:, :-k] = np.minimum(out[:, :-k], g2[:, k:] + k * k)
    return np.sqrt(np.minimum(out, float(limit) ** 2))


def _free_bridge(v, tris, lo, hi, res=0.1):
    """Longest free bridge under a flat ceiling (the facets `tris` of the mesh v): twice the largest distance from a point
    of the ceiling to the material just below its level."""
    import numpy as np
    from PIL import Image, ImageDraw
    x0, y0 = lo[0] - 1.00317, lo[1] - 1.00317                 # off the round numbers, so no row runs exactly through corners
    nx, ny = int((hi[0] - lo[0] + 2) / res) + 1, int((hi[1] - lo[1] + 2) / res) + 1
    im = Image.new("L", (nx, ny), 0)
    dr = ImageDraw.Draw(im)
    for tri in v[tris]:
        dr.polygon([((x - x0) / res - 0.5, (y - y0) / res - 0.5) for x, y, _ in tri], fill=1)
    ceiling = np.array(im, bool)
    held = stl_slice(v.copy(), float(lo[2]) - 0.05, x0, y0, nx, ny, res)
    d = far_from(held, 120)[ceiling & ~held]
    return float(2 * d.max() * res) if d.size else 0.0


BRIDGE_MAX = 6.0        # mm: a free bridge this long prints cleanly on any printer with a part fan


def stl_overhangs(path, limit_deg=48.0):
    """How an STL prints as it lies (Z up, bed at Z = 0), measured on its facets:
         bed_mm2      area lying on the bed
         ceiling_mm2  area of horizontal faces looking straight down that are NOT on the bed (each needs a bridge
                      or support)
         patches      connected groups of facets that hang over by more than limit_deg from the vertical (45 is
                      the usual no-support limit; the case's 45 degree chamfers are just inside it):
                      [{"area", "min": [x,y,z], "max": [x,y,z], "width", "bridge"}].  bridge = the longest free bridge in
                      it: twice the largest distance from any point of a flat ceiling to material in the layer below.
                      width = the same as bridge for flat ceilings, for sloping patches the narrow side in plan, i.e.
                      how far the nozzle has to print into the air.  Largest first."""
    import numpy as np
    v = _stl_triangles(path)
    cr = np.cross(v[:, 1] - v[:, 0], v[:, 2] - v[:, 0])
    area = np.linalg.norm(cr, axis=1) / 2
    nz = cr[:, 2] / np.maximum(2 * area, 1e-12)
    on_bed = (np.abs(v[:, :, 2]) < 1e-4).all(axis=1)
    idx = np.where((nz < -math.sin(math.radians(limit_deg))) & ~on_bed)[0]
    res = {"bed_mm2": float(area[on_bed].sum()), "ceiling_mm2": float(area[(nz < -0.999) & ~on_bed].sum()), "limit_deg": limit_deg, "patches": []}
    if len(idx):
        _, inv = np.unique(np.round(v[idx].reshape(-1, 3), 3), axis=0, return_inverse=True)
        inv = inv.reshape(-1, 3)
        parent = list(range(int(inv.max()) + 1))

        def find(a):
            while parent[a] != a:
                parent[a] = parent[parent[a]]
                a = parent[a]
            return a

        for a, b, c in inv.tolist():                      # facets that share a corner belong to one patch
            ra = find(a)
            parent[find(b)] = ra
            parent[find(c)] = ra
        groups = {}
        for tri, corners in zip(idx.tolist(), inv.tolist()):
            groups.setdefault(find(corners[0]), []).append(tri)
        for tris in groups.values():
            pts = v[tris].reshape(-1, 3)
            lo, hi = pts.min(axis=0), pts.max(axis=0)
            q = {"area": float(area[tris].sum()), "min": lo.tolist(), "max": hi.tolist(), "width": float(min(hi[0] - lo[0], hi[1] - lo[1])), "bridge": None}
            if hi[2] - lo[2] < 0.02 and q["width"] > 0.3:
                q["bridge"] = q["width"] = min(q["width"], _free_bridge(v, tris, lo, hi))
            res["patches"].append(q)
        res["patches"].sort(key=lambda q: -q["area"])
    return res


def camera(target, yaw_deg, pitch_deg, distance, roll_deg=0.0, parallel=True):
    """SolidCraft camera.  yaw 0 = looking along +Y, +90 = camera on -X looking +X, 180 = camera on +Y;
    pitch +90 = from above (+Z), -90 = from below.  parallel=True gives a dimension-true (orthographic) picture."""
    cam = {"target": [float(t) for t in target], "yaw": math.radians(yaw_deg), "pitch": math.radians(pitch_deg), "distance": float(distance)}
    if roll_deg:
        cam["roll"] = math.radians(roll_deg)
    if parallel:
        cam["fov"] = 0
    return cam


_pictures = None                # while render_all() runs: (thread pool, [running pictures]); snapshot() then only queues them


def snapshot(design, out, **how):
    """Picture of a saved design (see _snapshot).  Inside render_all() it is queued and made side by side with others."""
    if _pictures is None:
        return _snapshot(design, out, **how)
    pool, running = _pictures
    running.append(pool.submit(_snapshot, design, out, **how))
    return out


def _snapshot(design, out, view=None, cam=None, section=None, hide=(), look=None, size=(1400, 1050)):
    """PNG of a saved design.  view: iso/front/back/top/bottom/left/right, or cam: camera(...).
    section: 'x=12.5' / 'y=39,flip' / 'z=-3' (see SOLIDCRAFT_NOTES section 5).  hide: body names left out.
    look: {body: 'opacity=0.3,color=#rrggbb'} overrides for this picture only."""
    args = ["snapshot"]
    if hide:
        args.append(_write_steps([{"command": "browser.visibility", "params": {"visible": False, "items": list(hide)}}],
                                 "_hide_" + os.path.splitext(os.path.basename(out))[0]))
    args += ["--in", design, "--out", out, "--width", str(size[0]), "--height", str(size[1]), "--no-grid", "--no-axes"]
    if cam is not None:
        args += ["--camera", json.dumps(cam)]
    else:
        args += ["--view", view or "iso"]
    if section:
        args += ["--section", section]
    for body, spec in (look or {}).items():
        args += ["--body", f"{body}:{spec}"]
    rc, o, err = _sc(args)
    if rc != 0 or not os.path.exists(out):
        raise BuildError(f"snapshot {os.path.basename(out)} failed (exit {rc}):\n  {err.strip() or o.strip()[:1000]}")
    return out


# =====================================================================================================================
# 8. outputs
# =====================================================================================================================
# The pictures made for the owner go straight into out/; every other view is a check picture in out/details/.
MAIN_PICTURES = ("look_front_and_back.png", "look_front.png", "look_back.png", "look_front_angle.png", "look_back_angle.png", "look_exploded.png", "look_print_parts.png",      # studio_pictures()
                 "compare_front.png", "compare_back.png")                                                                                       # the owner's image | the model


def pic(name):
    """Where a picture goes: out/<name> for the owner's pictures, out/details/<name> for the others."""
    folder = OUT if name in MAIN_PICTURES else DETAILS
    os.makedirs(folder, exist_ok=True)
    return os.path.join(folder, name)


def render_hardware(design, s, p, d):
    """Pictures of the dummy hardware alone (the shells, once they exist, are hidden).  The three main views are
    dimension-true and oriented like the owner's photos so they can be compared side by side."""
    hide = s.shells + s.parts + s.caps
    cx, cy = num(p.board.x) / 2, num(p.board.y) / 2
    zmid = (num(p.btn.z_tip) - num(p.board.t) - d["d_back_in"].val) / 2
    plug = {"hw_usb_plug": "opacity=0.25"}
    soft = {"hw_antenna_coax": "opacity=0.3", "hw_wire_zone": "opacity=0.3", **plug}      # so the battery shows through
    done = []
    # like photo_front.jpg: looking at the front face, buttons at the bottom
    done.append(snapshot(design, pic("hardware_front.png"), cam=camera([cx - 6, cy, 0], 0, 90, 95), hide=hide, look=plug))
    # like photo_back.jpg: looking at the back face, X mirrored (USB-C on the right), OLED end at the top
    done.append(snapshot(design, pic("hardware_back.png"), cam=camera([cx - 6, cy, 0], 180, -90, 95), hide=hide, look=soft))
    # like photo_usb_side_edge.jpg: looking at the -X (USB) edge, OLED end up, front (buttons) to the right
    done.append(snapshot(design, pic("hardware_side_usb.png"), cam=camera([0, cy, zmid], 90, 0, 80, roll_deg=90), hide=hide + ["hw_usb_plug"], look=soft))
    # like photo_bottom_edge.jpg: looking at the button-end edge, front (buttons) up
    done.append(snapshot(design, pic("hardware_bottom_edge.png"), cam=camera([cx, 0, zmid], 0, 0, 80), hide=hide + ["hw_usb_plug"], look=soft))
    # perspective views for orientation
    done.append(snapshot(design, pic("hardware_iso_front.png"), cam=camera([cx - 4, cy, 0], -35, 38, 120, parallel=False), hide=hide))
    done.append(snapshot(design, pic("hardware_iso_back.png"), cam=camera([cx - 4, cy, -5], 215, -38, 120, parallel=False), hide=hide, look=soft))
    return done


def render_back_shell(design, s, p, d):
    """Pictures of the back shell alone: outside, inside, with the board in it, the USB side, and a plan section
    through the USB socket.  (The straight-on back views are made by render_case.)"""
    if BACK not in s.bodies:
        return []
    hw = s.hardware
    others = [n for n in s.shells if n != BACK] + [n for n in s.parts if INLAYS.get(n) != BACK] + s.caps      # the front shell and everything on it
    cx, cy = (d["out_x0"].val + d["out_x1"].val) / 2, (d["out_y0"].val + d["lug"]["y_end"].val) / 2
    zb, zs = d["z_back_out"].val, d["z_split"].val
    zm = (zb + zs) / 2
    soft = {"hw_antenna_coax": "opacity=0.3", "hw_wire_zone": "opacity=0.3"}
    plug = {"hw_usb_plug": "opacity=0.35"}
    uo = d["usb_open"]
    o = pic
    done = []
    done.append(snapshot(design, o("back_shell_outside_iso.png"), cam=camera([cx, cy, zm], 215, -35, 140, parallel=False), hide=hw + others))
    # inside: straight down into the tray (seen from the front: USB side on the left), and at an angle
    done.append(snapshot(design, o("back_shell_inside.png"), cam=camera([cx, cy, zb], 0, 90, 105), hide=hw + others))
    done.append(snapshot(design, o("back_shell_inside_iso.png"), cam=camera([cx, cy, zm], -32, 52, 140, parallel=False), hide=hw + others))
    # the tray with the board assembly in it, from the front and (see-through) from the back
    done.append(snapshot(design, o("back_shell_with_board_iso.png"), cam=camera([cx, cy, 0], -32, 52, 140, parallel=False), hide=others + ["hw_usb_plug"]))
    # the -X (USB) side: socket seen through the U-notch; once with the cable plug in place
    done.append(snapshot(design, o("back_shell_usb_side.png"), cam=camera([d["out_x0"].val, cy, zm + 2], 90, 0, 80), hide=others + ["hw_usb_plug"], look=soft))
    done.append(snapshot(design, o("back_shell_usb_side_plug.png"), cam=camera([d["out_x0"].val, uo["yc"].val, uo["zc"].val + 2], 90, 0, 34), hide=others, look=soft))
    # plan section through the USB socket (looking down on the tray from the front): the plug in its notch
    done.append(snapshot(design, o("section_usb_plan.png"), cam=camera([8, uo["yc"].val, uo["zc"].val], 0, 90, 40), section=f"z={uo['zc'].val:g}", hide=others, look={**soft, **plug}))
    return done


def render_front_shell(design, s, p, d):
    """Pictures of the front shell alone: outside, and its inside (tongue, beads, bridge tab, hold-downs, collars)."""
    if FRONT not in s.bodies:
        return []
    hide = s.hardware + s.caps + [n for n in s.shells if n != FRONT] + [n for n in s.parts if INLAYS.get(n) != FRONT]
    cx, cy = (d["out_x0"].val + d["out_x1"].val) / 2, (d["out_y0"].val + d["out_y1"].val) / 2
    zm = (d["z_split"].val + d["z_front_out"].val) / 2
    o = pic
    done = []
    done.append(snapshot(design, o("front_shell_outside_iso.png"), cam=camera([cx, cy, zm], -35, 38, 135, parallel=False), hide=hide))
    # inside, straight on: seen from behind, so X is mirrored like photo_back.jpg (the USB bridge tab is on the right)
    done.append(snapshot(design, o("front_shell_inside.png"), cam=camera([cx, cy, zm], 180, -90, 100), hide=hide))
    done.append(snapshot(design, o("front_shell_inside_iso.png"), cam=camera([cx, cy, zm - 2], 205, -42, 135, parallel=False), hide=hide))
    done.append(snapshot(design, o("front_shell_inside_iso_usb.png"), cam=camera([cx, cy, zm - 2], 55, -35, 135, parallel=False), hide=hide))
    return done


def render_case(design, s, p, d):
    """Pictures of the closed case with the hardware in it: outside views, see-through views, and sections
    through the buttons + OLED, the USB socket, the BOOT push pin, the microphone tube and the joint.
    Section cut faces are hatched in each body's colour."""
    if FRONT not in s.bodies or BACK not in s.bodies:
        return []
    cx, cy = (d["out_x0"].val + d["out_x1"].val) / 2, (d["out_y0"].val + d["lug"]["y_end"].val) / 2
    zb, zf, zs = d["z_back_out"].val, d["z_front_top"].val, d["z_split"].val
    zm = (zb + zf) / 2
    soft = {"hw_antenna_coax": "opacity=0.3", "hw_wire_zone": "opacity=0.3"}
    plug = {"hw_usb_plug": "opacity=0.35"}
    glassy = {FRONT: "opacity=0.28", BACK: "opacity=0.28", **soft}
    no_plug = ["hw_usb_plug"]
    uo, bp, mp, sn = d["usb_open"], d["boot_pin"], d["mic_port"], d["snap"]
    o = pic
    done = []
    # ---- outside
    done.append(snapshot(design, o("case_front_iso.png"), cam=camera([cx, cy, zm], -35, 38, 150, parallel=False), hide=no_plug))
    # from behind, camera on the USB (-X) / keyring (+Y) corner: back face, USB opening and lug in one picture
    done.append(snapshot(design, o("case_back_iso.png"), cam=camera([cx, cy, zm], 145, -38, 150, parallel=False), hide=no_plug))
    done.append(snapshot(design, o("case_front.png"), cam=camera([cx, cy, zf], 0, 90, 105), hide=no_plug))                    # dimension-true, like photo_front.jpg
    # straight on the back face, oriented like photo_back.jpg (X mirrored: USB side on the right)
    done.append(snapshot(design, o("case_back.png"), cam=camera([cx, cy, zb], 180, -90, 105), hide=no_plug))
    done.append(snapshot(design, o("case_usb_side.png"), cam=camera([d["out_x0"].val, (d["out_y0"].val + d["out_y1"].val) / 2, zm], 90, 0, 75), hide=no_plug, look=soft))
    done.append(snapshot(design, o("case_usb_corner_iso.png"), cam=camera([cx - 10, uo["yc"].val, zm], 125, 20, 110, parallel=False), look=plug))
    # ---- see-through, hardware inside
    done.append(snapshot(design, o("case_see_through_front.png"), cam=camera([cx, cy, zf], 0, 90, 105), hide=no_plug, look=glassy))
    # from the back like photo_back.jpg; the front shell is left out so only the back-side features lie over the parts
    done.append(snapshot(design, o("case_see_through_back.png"), cam=camera([cx, cy, zb], 180, -90, 105), hide=no_plug + [FRONT],
                         look={BACK: "opacity=0.3", **soft}))
    done.append(snapshot(design, o("case_see_through_iso.png"), cam=camera([cx, cy, zm], -35, 38, 150, parallel=False), hide=no_plug, look=glassy))
    done.append(snapshot(design, o("case_see_through_back_iso.png"), cam=camera([cx, cy, zm], 145, -38, 150, parallel=False), hide=no_plug, look=glassy))
    # ---- sections
    yb = (d["out_y0"].val + d["out_y1"].val) / 2
    # through the middle button and the OLED: seen from the right-hand side, button end on the left, front face up
    done.append(snapshot(design, o("section_buttons_oled.png"), cam=camera([num(p.btn.mid_x), yb, zm], -90, 0, 72), section=f"x={num(p.btn.mid_x):g}", hide=no_plug, look=soft))
    done.append(snapshot(design, o("section_button_zoom.png"), cam=camera([num(p.btn.mid_x), num(p.btn.mid_y) + 2, zf - 4], -90, 0, 22), section=f"x={num(p.btn.mid_x):g}", hide=no_plug, look=soft))
    done.append(snapshot(design, o("section_window_zoom.png"), cam=camera([num(p.btn.mid_x), num(p.oled.lit_yc), zf - 4], -90, 0, 34), section=f"x={num(p.btn.mid_x):g}", hide=no_plug, look=soft))
    # through the USB socket, seen from the button end (USB side on the left): tray notch, cable plug, bridge tab
    done.append(snapshot(design, o("section_usb.png"), cam=camera([cx - 9, uo["yc"].val, zm], 0, 0, 78), section=f"y={uo['yc'].val:g},flip", look={**soft, **plug}))
    done.append(snapshot(design, o("section_usb_zoom.png"), cam=camera([d["cav_x0"].val + 3, uo["yc"].val, zm + 1], 0, 0, 30), section=f"y={uo['yc'].val:g},flip", look={**soft, **plug}))
    done.append(snapshot(design, o("section_boot_pin.png"), cam=camera([bp["x"].val + 3, bp["y"].val, zm], 0, 0, 34), section=f"y={bp['y'].val:g},flip", hide=no_plug, look=soft))
    done.append(snapshot(design, o("section_mic_tube.png"), cam=camera([mp["x"].val - 1, mp["y"].val, zm], 0, 0, 34), section=f"y={mp['y'].val:g},flip", hide=no_plug, look=soft))
    # the joint, enlarged: through a snap bead on the USB-side wall, and the plain tongue on the opposite wall
    q = min((q for q in d["snaps"] if q["wall"] == "-X"), key=lambda q: q["y"].val)
    y_free = (q["y"].val + sn["groove_len"].val / 2 + min(uo["y0"].val, d["mic_relief"]["y0"].val)) / 2
    done.append(snapshot(design, o("section_joint_snap.png"), cam=camera([d["cav_x0"].val + 0.6, q["y"].val, zs - 1.5], 0, 0, 12), section=f"y={q['y'].val:g},flip", hide=no_plug, look=soft))
    done.append(snapshot(design, o("section_joint_lip.png"), cam=camera([d["cav_x1"].val - 0.6, y_free, zs - 1.5], 0, 0, 12), section=f"y={y_free:g},flip", hide=no_plug, look=soft))
    return done


# ---- studio pictures (studio.py): what the finished case looks like, from the same directions as the owner's image
STUDIO = os.path.join(HERE, "studio.py")
STUDIO_AT_ONCE = 3                                         # about 1 GB of memory each
STUDIO_PICTURES = ("look_front.png", "look_back.png", "look_front_angle.png", "look_back_angle.png", "look_exploded.png", "look_print_parts.png")
REFERENCE = {"look_front.png": ("look_front_zoom.png", "compare_front.png"), "look_back.png": ("look_back_zoom.png", "compare_back.png")}


def material(name):
    """Material of a body in the studio pictures; None = not visible from outside, left out."""
    if name in (FRONT, BACK):
        return "black"
    if name in CAPS:
        return "plunger"
    if name in INLAYS:
        return "gold_paint" if name.startswith("gold") else "green_paint"
    if name in GLUED:
        return "gold" if name.startswith("gold") else "green"
    for start, mat in (("hw_oled_lit", "screen"), ("hw_oled", "glass"), ("hw_plunger", "plunger"), ("hw_sw", "plunger"), ("hw_usb_shell", "metal"), ("hw_board", "board"), ("hw_xiao", "glass"), ("hw_boot", "plunger"), ("hw_battery", "metal")):
        if name.startswith(start):
            return mat
    return None


def studio_pictures(design, s, d, size=1500):
    """The coloured presentation pictures, and each of the two flat ones beside the owner's image."""
    from PIL import Image
    folder = os.path.join(BUILD, "meshes")
    os.makedirs(folder, exist_ok=True)
    names = [n for n in s.bodies if material(n)]
    stl = {n: os.path.join(folder, n + ".stl") for n in names}
    parts = in_parts(names, SC_AT_ONCE)
    side_by_side([lambda k=k, q=q: inspect_design(design, [{"command": "file.export_stl", "params": {"path": stl[n], "bodies": [n], "quality": "fine"}} for n in q], f"_meshes_{k}")
                  for k, q in enumerate(parts)])
    cx = d["style"]["cx"]
    y_low, y_lug, y_horn = d["out_y0"].val, d["lug"]["y_end"].val, s.bodies[CROWN]["bbox"][1][1]
    w_front = (max(y_horn, y_lug) - y_low + 6) * 0.78
    w_back = (y_horn - y_low + 6) * 0.82
    mid_f, mid_b = (max(y_horn, y_lug) + y_low) / 2, (y_horn + y_low) / 2
    lift = {FRONT: 46, "gold_labels": 46, CROWN: 80, **{n: 64 for n in RINGS}, **{n: 62 for n in BRACKETS}, **{n: 68 for n in STRIPS}, **{n: 9 for n in CAPS}, BACK: -28, "gold_back_art": -28, "green_back_art": -28}
    whole = [{"stl": stl[n], "material": material(n)} for n in names]
    case_only = [q for q, n in zip(whole, names) if n not in s.hardware]            # from behind, bits of the electronics in the slots only confuse,
    case_only.append({"stl": stl["hw_board"], "material": "dark"})                  # but nobody can look through the case either
    plates, x = [], 0.0
    for f, mat in ((PRINT_COPIES[FRONT], "black"), (PRINT_COPIES[BACK], "black"), (GOLD_PLATE, "gold"), (GREEN_PLATE, "green")) + (((CAPS_PLATE, "plunger"),) if s.caps else ()):
        path = os.path.join(OUT, PRINT_DIR, f)
        q = stl_check(path)
        plates.append({"stl": path, "material": mat, "move": [x, 0, 0]})
        x += q["max"][0] + 14
    x -= 14
    jobs = {
        "look_front.png": (whole, {"kind": "flat", "target": [cx, mid_f, 0], "right": [1, 0, 0], "up": [0, 1, 0], "width_mm": w_front}, [int(size * 0.78), size]),
        "look_back.png": (case_only, {"kind": "flat", "target": [cx, mid_b, 0], "right": [-1, 0, 0], "up": [0, 1, 0], "width_mm": w_back}, [int(size * 0.82), size]),
        "look_front_angle.png": (whole, {"kind": "persp", "target": [cx, mid_f - 1, -3], "eye": [cx - 87, mid_f - 125, 205], "up": [0, 1, 0], "fov": 25, "fit": 0.05}, [int(size * 0.84), size]),
        "look_back_angle.png": (case_only, {"kind": "persp", "target": [cx, mid_b - 1, -4], "eye": [cx - 93, mid_b + 25, -215], "up": [0, 1, 0], "fov": 25, "fit": 0.05}, [int(size * 0.84), size]),
        "look_exploded.png": ([dict(q, move=[0, 0, lift.get(n, 0)]) for q, n in zip(whole, names)],
                              {"kind": "persp", "target": [cx, mid_f - 4, 26], "eye": [cx - 260, mid_f - 215, 190], "up": [0, 0.35, 0.94], "fov": 26, "fit": 0.04}, [int(size * 0.8), int(size * 1.1)]),
        "look_print_parts.png": (plates, {"kind": "persp", "target": [x / 2, 34, 4], "eye": [x / 2, -190, 300], "up": [0, 1, 0], "fov": 40, "fit": 0.06}, [int(size * 1.35), int(size * 0.6)])}
    slots = threading.BoundedSemaphore(STUDIO_AT_ONCE)

    def one(name):
        meshes, cam, wh = jobs[name]
        path = os.path.join(BUILD, "_studio_" + name[:-4] + ".json")
        with open(path, "w") as f:
            json.dump({"meshes": meshes, "camera": cam, "size": wh, "out": os.path.join(OUT, name)}, f)
        with slots:
            r = subprocess.run([sys.executable, STUDIO, path], capture_output=True, text=True)
        if r.returncode or not os.path.exists(os.path.join(OUT, name)):
            raise BuildError(f"studio picture {name} failed:\n  {r.stderr.strip()[-800:]}")
        return os.path.join(OUT, name)

    done = side_by_side([lambda n=n: one(n) for n in STUDIO_PICTURES])
    a, b_ = (Image.open(os.path.join(OUT, n)).convert("RGB") for n in ("look_front.png", "look_back.png"))      # front and back in one picture, same scale, like the owner's image
    im = Image.new("RGB", (a.width + b_.width, a.height))
    im.paste(a, (0, 0))
    im.paste(b_, (a.width, 0))
    im.save(os.path.join(OUT, "look_front_and_back.png"))
    done.append(os.path.join(OUT, "look_front_and_back.png"))
    for name, (ref, out) in REFERENCE.items():             # the owner's image on the left, the model on the right
        ref = os.path.join(HERE, "reference", ref)
        if os.path.exists(ref):
            a, b_ = Image.open(ref).convert("RGB"), Image.open(os.path.join(OUT, name)).convert("RGB")
            a = a.resize((round(a.width * b_.height / a.height), b_.height), Image.LANCZOS)
            im = Image.new("RGB", (a.width + b_.width + 16, b_.height), "white")
            im.paste(a, (0, 0))
            im.paste(b_, (a.width + 16, 0))
            im.save(os.path.join(OUT, out))
            done.append(os.path.join(OUT, out))
    return done


def render_all(design, s, p, d):
    global _pictures
    with ThreadPoolExecutor(SC_AT_ONCE) as pool:
        _pictures = (pool, [])
        try:
            done = render_hardware(design, s, p, d)
            done += render_back_shell(design, s, p, d)
            done += render_front_shell(design, s, p, d)
            done += render_case(design, s, p, d)
            for r in _pictures[1]:
                r.result()                       # raises if a picture failed
        finally:
            _pictures = None
    return done


# ---- print files, all in out/print/.  Every file lies the way it prints: lowest point on Z = 0, no supports.
PRINT_DIR = "print"
PRINT_COPIES = {FRONT: "1_front_black.stl", BACK: "2_back_black.stl"}      # shell body -> its STL file
GOLD_PLATE, GREEN_PLATE = "3_gold_parts.stl", "4_green_strips.stl"         # all glued parts of one colour on one plate
CAPS_PLATE = "5_button_caps_black.stl"                                     # the three loose button caps
COLOUR_DIR = "colour_printer"                                              # inside PRINT_DIR: for printers with several filaments
COLOUR_FILES = {FRONT: "front_black_gold.3mf", BACK: "back_black_gold_green.3mf"}          # shell + its inlays as one object, coloured
INLAY_FILES = {"gold_labels": "front_labels_gold.stl", "gold_back_art": "back_art_gold.stl", "green_back_art": "back_art_green.stl"}      # same position as the shell's STL
TURNED = (FRONT, "gold_labels") + RINGS + BRACKETS                         # printed with the side that faces the user on the bed: turned over about the X axis
PLATE_GAP = 6.0                                                            # free space between parts on a plate


def print_places(d, got):
    """Where every body goes on the print bed: {body: (turned over?, [dx, dy, dz])}.  A turned body goes (x, y, z) -> (x, -y, -z)
    first.  got = {body name: body report} of the finished design (exact sizes)."""
    lo = {n: b["bbox"]["min"] for n, b in got.items()}
    hi = {n: b["bbox"]["max"] for n, b in got.items()}
    out = {}

    def at(n, x, y):
        turned = n in TURNED
        x0, y0, z0 = lo[n] if not turned else (lo[n][0], -hi[n][1], -hi[n][2])
        out[n] = (turned, [x - x0, y - y0, -z0])
        return x + hi[n][0] - lo[n][0], y + hi[n][1] - lo[n][1]            # right and upper edge

    for shell in (FRONT, BACK):
        at(shell, 0, 0)
    for n, shell in INLAYS.items():                                        # exactly where they sit in their shell
        out[n] = out[shell]
    right, _ = at(CROWN, 0, 0)
    y = 0
    x = right + PLATE_GAP
    for n in RINGS:
        right, top = at(n, x, y)
        y = top + PLATE_GAP
    x = right + PLATE_GAP
    for n in BRACKETS:
        right, _ = at(n, x, 0)
        x = right + PLATE_GAP
    for row in (STRIPS, CAPS):
        x = 0
        for n in row:
            if n in got:
                right, _ = at(n, x, 0)
                x = right + PLATE_GAP
    return out


def bundle_3mf(path, name):
    """SolidCraft writes every body of a 3MF file as an object of its own; many slicers would spread those over the bed.
    This makes them the parts of ONE object, so shell and inlays stay exactly in place and each keeps its colour."""
    import re
    import zipfile
    with zipfile.ZipFile(path) as z:
        files = {i.filename: z.read(i) for i in z.infolist()}
    model = files["3D/3dmodel.model"].decode("utf-8")
    ids = re.findall(r'<item objectid="(\d+)"/>', model)
    if len(ids) < 2 or model.count("</resources>") != 1:
        raise BuildError(f"{path}: not the 3MF layout this program expects; the parts could not be bundled")
    whole = max(int(q) for q in re.findall(r'\bid="(\d+)"', model)) + 1
    parts = "".join(f'\n    <component objectid="{q}"/>' for q in ids)
    model = model.replace("</resources>", f' <object id="{whole}" type="model" name="{name}">\n   <components>{parts}\n   </components>\n  </object>\n </resources>', 1)
    model = re.sub(r"<build>.*?</build>", f'<build>\n  <item objectid="{whole}"/>\n </build>', model, flags=re.S)
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for n, data in files.items():
            z.writestr(n, model.encode("utf-8") if n == "3D/3dmodel.model" else data)


def read_3mf(path):
    """{part name: (colour, triangles (n, 3, 3))} of a 3MF file, and the number of objects on its bed."""
    import xml.etree.ElementTree as ET
    import zipfile

    import numpy as np
    with zipfile.ZipFile(path) as z:
        root = ET.fromstring(z.read("3D/3dmodel.model"))
    ns = "{http://schemas.microsoft.com/3dmanufacturing/core/2015/02}"
    colours = {m.get("id"): [b.get("displaycolor") for b in m] for m in root.iter(ns + "basematerials")}
    out = {}
    for o in root.iter(ns + "object"):
        mesh = o.find(ns + "mesh")
        if mesh is None:
            continue
        v = np.array([[float(q.get(a)) for a in "xyz"] for q in mesh.find(ns + "vertices")])
        f = np.array([[int(q.get(a)) for a in ("v1", "v2", "v3")] for q in mesh.find(ns + "triangles")])
        out[o.get("name")] = (colours[o.get("pid")][int(o.get("pindex"))].lower(), v[f])
    return out, len(root.findall(f"{ns}build/{ns}item"))


def export_all(design, s, d, got):
    """Files besides case.sc: STEP of everything, STEP of the case (assembled position), and the print files in out/print/.
    The steps run on top of the saved design and are not saved back, so the print copies never appear in case.sc.
    Returns (list of written paths, {print file, relative to out/print/: stl_check() result})."""
    folder = os.path.join(OUT, PRINT_DIR)
    os.makedirs(os.path.join(folder, COLOUR_DIR), exist_ok=True)
    step_all, step_case = os.path.join(OUT, "case_with_hardware.step"), os.path.join(OUT, "case.step")
    steps = [{"command": "file.export_step", "params": {"path": step_all, "bodies": s.shells + s.parts + s.caps + s.hardware}},
             {"command": "file.export_step", "params": {"path": step_case, "bodies": s.shells + s.parts + s.caps}}]
    written = [step_all, step_case]
    for n, (turned, move) in print_places(d, got).items():
        turn = {"axis": [1, 0, 0], "origin": [0, 0, 0], "angle": "180 deg"} if turned else {}
        steps.append({"command": "solid.move", "params": {"bodies": [n], "copy": True, "body_name": n + "_print", "translate": move, **turn}})
    files = {PRINT_COPIES[FRONT]: [FRONT], PRINT_COPIES[BACK]: [BACK], GOLD_PLATE: [CROWN, *RINGS, *BRACKETS], GREEN_PLATE: list(STRIPS)}
    if s.caps:
        files[CAPS_PLATE] = list(s.caps)
    files.update({f"{COLOUR_DIR}/{f}": [n] for n, f in INLAY_FILES.items()})
    for f, bodies in files.items():
        steps.append({"command": "file.export_stl", "params": {"path": os.path.join(folder, f), "bodies": [n + "_print" for n in bodies], "quality": "fine"}})
    for shell, f in COLOUR_FILES.items():
        parts = [shell] + [n for n, q in INLAYS.items() if q == shell]
        steps.append({"command": "file.export_3mf", "params": {"path": os.path.join(folder, COLOUR_DIR, f), "bodies": [n + "_print" for n in parts], "quality": "fine"}})
    written += [os.path.join(folder, f) for f in files] + [os.path.join(folder, COLOUR_DIR, f) for f in COLOUR_FILES.values()]
    for path in written:                                    # a leftover of an earlier build must not pass as this one's
        if os.path.exists(path):
            os.remove(path)
    inspect_design(design, steps, "_export")
    for path in written:
        if not os.path.exists(path) or os.path.getsize(path) == 0:
            raise BuildError(f"export did not write {path}")
    # ---- every STL closed, on the bed, and as large as its bodies
    checks = {}
    size = {n: [got[n]["bbox"]["max"][i] - got[n]["bbox"]["min"][i] for i in range(3)] for n in got}
    for f, bodies in files.items():
        q = checks[f] = stl_check(os.path.join(folder, f))
        if abs(q["min"][2]) > 1e-3 or q["open_edges"]:
            raise BuildError(f"{f}: not printable as exported (lowest point Z {q['min'][2]:.4f}, should be 0; {q['open_edges']} open edges, should be 0)")
        if min(q["min"][:2]) < -0.02:
            raise BuildError(f"{f}: lies partly outside the bed corner at X = Y = 0")
        if len(bodies) == 1 and any(abs(q["max"][i] - q["min"][i] - size[bodies[0]][i]) > 0.02 for i in range(3)):
            raise BuildError(f"{f}: exported size " + " x ".join(f"{q['max'][i] - q['min'][i]:.2f}" for i in range(3)) + ", expected " + " x ".join(f"{v:.2f}" for v in size[bodies[0]]))
        if len(bodies) > 1 and abs(q["max"][2] - max(size[n][2] for n in bodies)) > 0.02:
            raise BuildError(f"{f}: is {q['max'][2]:.2f} high, expected {max(size[n][2] for n in bodies):.2f}")
    # ---- the colour files: one object, every part present, coloured, and exactly where the STL of the shell and the inlays have it
    for shell, f in COLOUR_FILES.items():
        path = os.path.join(folder, COLOUR_DIR, f)
        bundle_3mf(path, f.split("_")[0])
        parts, objects = read_3mf(path)
        want = [shell] + [n for n, q in INLAYS.items() if q == shell]
        if objects != 1 or sorted(parts) != sorted(n + "_print" for n in want):
            raise BuildError(f"{f}: holds {objects} objects with the parts {sorted(parts)}, expected one object with {want}")
        for n in want:
            colour, tri = parts[n + "_print"]
            ref = checks[PRINT_COPIES[n] if n in PRINT_COPIES else f"{COLOUR_DIR}/{INLAY_FILES[n]}"]
            if colour[:7] != s.looks[n]["color"].lower():
                raise BuildError(f"{f}: {n} is coloured {colour}, expected {s.looks[n]['color']}")
            if any(abs(tri[:, :, i].min() - ref["min"][i]) > 0.02 or abs(tri[:, :, i].max() - ref["max"][i]) > 0.02 for i in range(3)):
                raise BuildError(f"{f}: {n} is not where its STL file has it")
    return written, checks


# why a small clearance between a shell and a dummy body is intended (shown in the report beside distances up to 0.55 mm)
CONTACT_NOTES = {(BACK, "hw_board"): "the board rests on the support posts",
                 (FRONT, "hw_board"): "hold-downs, case.hold_gap above the board",
                 (FRONT, "hw_oled_header"): "case.clear_front + hdr_pocket_d over the pin stubs",
                 (FRONT, "hw_plunger_left"): "button hole, case.hole_clear / 2", (FRONT, "hw_plunger_mid"): "button hole, case.hole_clear / 2",
                 (FRONT, "hw_plunger_right"): "button hole, case.hole_clear / 2",
                 (BACK, "hw_xiao_hdr_a"): "case.clear_back behind the pin tips", (BACK, "hw_xiao_hdr_b"): "case.clear_back behind the pin tips",
                 (BACK, "hw_boot"): "push pin, case.boot_pin_gap", (BACK, "hw_xiao_shield"): "push pin beside the shield can / tape wad",
                 (BACK, "hw_mic"): "sound tube above the solder pads",
                 (BACK, "hw_usb_plug"): "cable plug in the USB opening", (FRONT, "hw_usb_plug"): "bridge tab above the cable plug"}


def measure_lines(p, d):
    """The values that decide whether the print fits and that nobody has measured yet (their "src" is still a guess or
    a reading from a photo), each with what goes wrong and what may be tightened once it is known."""
    k = p.case
    todo = (("boot_d_top", "too tall: the push pin holds BOOT down; too low: BOOT needs a longer press", f"then set case.boot_pin_gap ({k.boot_pin_gap:g}) to 0.4"),
            ("mic_d_face", "too deep: the sound tube squeezes the microphone and its thin wires", f"then set case.mic_tube_gap ({k.mic_tube_gap:g}) to 0.8 if the wires lie flat"),
            ("mic_d_max", "the same, over the solder blobs", ""),
            ("btn_z_tip", "the button caps stand that much higher or lower", "then print only the caps again") if d["caps"] else ("btn_z_tip", "decides how far the plungers stand out of the front face", ""),
            ("xiao_pin_tip_d", "too deep: the pins hit the back face and the case does not close", f"then set case.clear_back ({k.clear_back:g}) to 0.5: the case gets thinner"),
            ("usb_dc", "the cable plug hits the upper or lower edge of its opening", f"then case.usb_open_h ({k.usb_open_h:g}) may go down to 7"),
            ("usb_yc", "the cable plug hits a side of its opening", f"then case.usb_open_w ({k.usb_open_w:g}) may go down to 13"),
            ("board_t", "thicker: the shells do not close fully", ""),
            ("oled_lit_xc", "the picture sits off centre in the window", ""),
            ("oled_lit_yc", "the lower or upper pixel rows hide behind the bezel", ""))
    out = []
    for name, why, then in todo:
        m = p.meta[name]
        if m["src"] in MEASURED:
            continue
        g, key = name.split("_", 1)
        val = num(getattr(getattr(p, g), key))
        u = m["u"] or (num(p.btn.z_tip_u) if name == "btn_z_tip" else 0)
        out.append(f"{g + '.' + key:<16} = {val:<5g} +/-{u:<4g} {why}" + (f"; {then}" if then else ""))
    return out


def slack_lines(p, d):
    """Air at the tight spots if the estimated value is off by its whole uncertainty in the bad direction."""
    k, o, u = p.case, p.oled, p.usb
    bt, floor = p.u("board_t"), num(d["d_back_in"])
    rows = [("BOOT push pin above the button cap", num(k.boot_pin_gap), p.u("boot_d_top"), "boot.d_top"),
            ("sound tube above the microphone face", num(k.mic_tube_gap), p.u("mic_d_face"), "mic.d_face"),
            ("back face behind the XIAO pin tips", floor - num(p.xiao.pin_tip_d), p.u("xiao_pin_tip_d"), "xiao.pin_tip_d"),
            ("back face behind battery + antenna", floor - num(p.ant.d_max), p.u("ant_d_max"), "ant.d_max"),
            ("hold-downs above the board", num(k.hold_gap), bt, "board.t"),
            ("front face above the OLED header stubs", num(d["hdr_air"]), p.u("oled_stub_z1") + bt, "oled.stub_z1 and board.t"),
            ("front face above the OLED glass", num(d["z_front_in"]) - num(o.glass_z1), p.u("oled_glass_z1") + bt, "oled.glass_z1 and board.t"),
            ("USB opening beside the cable plug", (num(k.usb_open_w) - num(u.plug_w)) / 2, p.u("usb_yc"), "usb.yc"),
            ("USB opening above / below the cable plug", (num(k.usb_open_h) - num(u.plug_h)) / 2, p.u("usb_dc"), "usb.dc")]
    if d["caps"]:
        rows += [("front face above the rims of the button caps", num(d["z_front_in"]) - num(d["cap"]["z1"]), num(p.btn.z_tip_u), "btn.z_tip"),
                 ("switch bodies under the caps when pressed", num(d["cap"]["z0"]) - num(p.btn.z_body) - num(p.btn.travel), num(p.btn.z_tip_u), "btn.z_tip")]
    out = [f"{'':<42} {'air':>5} {'value may be off by':>20} {'air left at worst':>18}"]
    for what, air, unc, src in rows:
        left = air - unc
        out.append(f"{what:<42} {air:>5.2f} {unc:>20.2f} {left:>18.2f}   ({src})" + ("   TOUCHES: check this first" if left < -1e-6 else ""))
    return out


def layer_lines(p, d):
    """Do the heights that matter for the fit fall on whole print layers?"""
    k, h = p.case, num(p.case.layer_h)
    zb, zf = num(d["z_back_out"]), num(d["z_front_out"])
    rows = [("back shell", "inner back face", num(d["z_back_in"]) - zb), ("back shell", "BOOT hinge", num(k.boot_hinge_t)), ("back shell", "BOOT push pin tip", num(d["boot_pin"]["z_tip"]) - zb),
            ("back shell", "sound tube end", num(d["mic_port"]["z_tube_end"]) - zb), ("back shell", "board support posts", num(d["z_board_back"]) - zb), ("back shell", "rim", num(d["z_split"]) - zb),
            ("front shell", "inner front face", zf - num(d["z_front_in"])), ("front shell", "rim", zf - num(d["z_split"])), ("front shell", "hold-downs", zf - num(k.hold_gap))]
    off = [f"{part}: {what} at {z:.2f}" for part, what, z in rows if abs(z / h - round(z / h)) > 0.02]
    if off:
        return [f"NOT on a whole {h:g} mm layer (the printer rounds them by up to {h / 2:g} mm): " + "; ".join(off)]
    return [f"all heights that matter for the fit are whole {h:g} mm layers: " + "; ".join(f"{part} {what} {z:.1f}" for part, what, z in rows)]


def thickness_lines(p, d):
    """What sets the thickness of the case, and what would have to change to make it thinner."""
    k = p.case
    floor = num(d["d_back_in"])
    need = sorted(((num(p.xiao.pin_tip_d) + num(k.clear_back), "XIAO header pin tips (xiao.pin_tip_d + case.clear_back)"),
                   (num(p.ant.d_max) + num(k.batt_free), "battery + antenna with room to swell (ant.d_max + case.batt_free)"),
                   (num(p.usb.dc) + num(k.usb_open_h) / 2, "lower edge of the USB opening (usb.dc + case.usb_open_h / 2)"),
                   (num(p.xiao.can_d) + num(k.clear_back), "tape on the XIAO (xiao.can_d + case.clear_back)")), reverse=True)
    out = [f"the case is {num(d['out_t']):.2f} thick, {num(d['cap']['z_top']) - num(d['z_back_out']) if d['caps'] else num(d['out_t']) + max(num(d['proud']), 0):.2f} over the buttons; the inside of the back face lies {floor:.2f} behind the board because of the deepest of these:"]
    out += [f"    {v:5.2f}  {what}" for v, what in need]
    if need[0][0] - need[1][0] > 0.05 and need[0][1].startswith("XIAO"):
        out.append(f"cutting the XIAO pin tips shorter saves up to {need[0][0] - need[1][0]:.2f} mm; after that the next line in the list is the limit")
    return out


def assembly_lines(p, d):
    k = p.case
    L = ["trim the white tape beside BOOT back to the shield can; move the two thin blue wires that pass BOOT a little apart and tape them down: the push pin's tip "
         f"({k.boot_pin_tip_d:g} dia) comes down between them",
         f"press the thin wires on the microphone face flat; stick a soft foam ring (hole {k.mic_tube_id:g}, about {num(k.mic_tube_gap) + 0.5:.0f} thick) round the port: it closes the {k.mic_tube_gap:g} gap to the sound tube",
         "lead the antenna cable and the green wire round the sound tube, not under it",
         "lower the board into the back shell; the foam ring may hold it up a little: press it down gently at its edges"]
    if d["caps"]:
        L.append("put the three square caps on the round plungers: the wide rim down, the long side across the case, as straight as you can by eye (a crumb of double-sided tape on a plunger keeps its cap straight and stops it rattling)")
    L.append("lower the front shell straight down" + (", look through the square holes and nudge a cap that does not find its hole with a toothpick" if d["caps"] else "") + "; then press the two halves together at each side: four clicks")
    if num(k.boot_pin_gap) > 0.5:
        L.append(f"BOOT test before closing: hold the board down with one finger on the front, beside the screen (it only lies loose on its posts), and press the end of the tab with the three lines from outside. It should move about {num(d['tab']['press']):.1f} and click. No click: glue a drop of plastic on the pin tip; always pressed: file the pin tip shorter")
    return L


def boot_line(p, d):
    return (f"BOOT: press the grooved spot on the back; the tab moves {d['tab']['press']:.2f} mm to click and pushes back with about {d['tab']['n_per_mm'] * d['tab']['press'].val:.1f} N (PETG); "
            f"stretch at the hinge {100 * d['tab']['strain_per_mm'] * d['tab']['press'].val:.1f} %" + (f", {100 * d['tab']['strain_per_mm'] * (d['tab']['press'].val + p.u('boot_d_top')):.1f} % if the button sits {p.u('boot_d_top'):g} mm lower than assumed" if p.u("boot_d_top") else ""))


def button_lines(p, d, press=None):
    """How far the caps / plungers stand out of the front face, at the nominal tip height and at both ends of its tolerance."""
    k, bt, f = p.case, p.btn, d["front"]
    L = []
    q0 = d["style"]["rings"][0]
    if d["caps"]:
        cp, size = d["cap"], lambda r: f"{r['x1'] - r['x0']:.1f} x {r['y1'] - r['y0']:.1f}"
        L.append(f"three loose square caps {size(q0['cap'])} in holes of {size(q0['mouth'])} ({k.cap_gap:g} of air all round); a blind hole {cp['socket_d']:.1f} dia, {cp['z_socket'].val - cp['z0'].val:.1f} deep, slips over the {bt.plunger_d:g} plunger")
        L.append(f"a rim {size(q0['flange'])} at the foot keeps each cap inside; it has {d['z_front_in'].val - cp['z1'].val:.2f} of air under the front face and {cp['z0'].val - num(bt.z_body):.2f} above the switch body (needed: {num(bt.z_tip_u):g} and {num(bt.travel) + num(bt.z_tip_u):.2f})")
        if press is not None:
            L.append(f"moved on the model {press['down']:.2f} down and {press['up']:.2f} up, in the middle and pushed {press['aside']:.2f} aside: " + ("nothing touches" if not press["clashes"] else "; ".join(f"{w}: {pair} {v:.3f} mm3" for w, pair, v in press["clashes"])))
        L.append(f"a finger pushes the cap directly: nothing but the switch itself (about 1.6 N) has to be pressed.  If the real plungers are higher or lower, only {CAPS_PLATE} changes (btn.z_tip)")
        L.append(f"{'btn.z_tip':>12} {'cap above the front face':>26} {'cap above the gold ring':>26}   (travel to click {bt.travel:g})")
        for tag, dz in ((f"-{bt.z_tip_u:g}", -num(bt.z_tip_u)), ("nominal", 0.0), (f"+{bt.z_tip_u:g}", num(bt.z_tip_u))):
            top = cp["z_top"].val + dz
            L.append(f"{num(bt.z_tip) + dz:>7.2f} {tag:>8} {top - d['z_front_out'].val:>+22.2f} {top - q0['top_z']:>+26.2f}")
        L.append(boot_line(p, d))
        return L
    mouth = (q0["mouth"]["x1"] - q0["mouth"]["x0"], q0["mouth"]["y1"] - q0["mouth"]["y0"])
    kind = (f"square finger dish {mouth[0]:.1f} x {mouth[1]:.1f}, {k.dish_depth:g} deep, round each hole (floor at Z {d['z_front_out'].val - num(k.dish_depth):.2f}), face thickened inside by a {k.collar_h:g} high collar" if d["dish"]
            else f"guard ring {f['guard_h']:.2f} high round each hole" if d["guard"] else "plain holes, no dish and no guard ring")
    L.append(f"hole diameter {d['hole_d']:.2f} for the {bt.plunger_d:g} plunger ({num(k.hole_clear) / 2:.2f} all round); nominal protrusion {d['proud']:+.2f} mm "
             f"(dish below {k.dish_below:g}, guard ring above {k.guard_above:g}) -> {kind}")
    L.append(f"inside, each hole has a {k.hole_lead:g} mm countersink so the plungers find the holes on closing; they enter them {num(bt.z_tip) - f['z_hole_in'].val:.2f} mm above the seat, "
             f"before the tongue reaches the tray ({d['z_split'].val - d['tongue']['z_tip'].val:.2f} mm)")
    if num(k.hole_clear) / 2 < num(k.board_clearance):
        L.append(f"note: the board may sit up to {k.board_clearance:g} mm off centre in the tray but a plunger has only {num(k.hole_clear) / 2:.2f} mm in its hole, so the three plungers centre the board when the case is closed; "
                 f"if a button drags after printing, raise case.hole_clear")
    if d["dish"]:
        L.append(f"a finger rests on the gold ring ({p.style.ring_top:g} above the face, opening {q0['inner']['x1'] - q0['inner']['x0']:.1f} x {q0['inner']['y1'] - q0['inner']['y0']:.1f}) and presses the plunger, whose tip stands {num(bt.z_tip) - q0['top_z']:+.2f} mm above the ring; the dish gives the soft skin room to follow")
    L.append(boot_line(p, d))
    L.append(f"{'btn.z_tip':>12} {'proud of the outer face':>26} {'above the dish floor / guard ring':>40}   (travel to click {bt.travel:g})")
    rest = num(k.dish_depth) if d["dish"] else -f["guard_h"].val if d["guard"] else 0.0
    for tag, dz in ((f"-{bt.z_tip_u:g}", -num(bt.z_tip_u)), ("nominal", 0.0), (f"+{bt.z_tip_u:g}", num(bt.z_tip_u))):
        pr = d["proud"].val + dz
        L.append(f"{num(bt.z_tip) + dz:>7.2f} {tag:>8} {pr:>+22.2f} {pr + rest:>36.2f}")
    return L


DENSITY = (("PLA", 1.24), ("PETG", 1.27))      # g/cm3, for the weight estimate in the report


def measured_size(d, got, shells):
    """Outer size of the closed case from the built bodies: (X, Y with the keyring lug, Y without it, Z)."""
    bb = [got[n]["bbox"] for n in shells]
    x = max(q["max"][0] for q in bb) - min(q["min"][0] for q in bb)
    y = max(q["max"][1] for q in bb) - min(q["min"][1] for q in bb)
    z = max(q["max"][2] for q in bb) - min(q["min"][2] for q in bb)
    y_plain = got[FRONT]["bbox"]["max"][1] - got[FRONT]["bbox"]["min"][1] if FRONT in got else d["out_l"].val     # the front shell has no lug
    return x, y, y_plain, z


def sn_up(k):
    """How far the closed front can lift before the upper flanks of the snap beads touch their grooves."""
    return num(k.snap_clear) * math.sqrt(2) - num(k.snap_pull)


def patch_names(d, stl_name, patches):
    """Name the overhang patches of stl_overhangs(): each is mapped from the print position back to the board
    frame and matched with the snap grooves (back shell) / snap beads (front shell), the only overhangs the
    design has on purpose.  Returns a list of names, None for a patch that matches nothing."""
    sn = d["snap"]
    out = []
    for q in patches:
        c = [(q["min"][i] + q["max"][i]) / 2 for i in range(3)]
        if stl_name == PRINT_COPIES[BACK]:
            x, y, z, what = c[0] + d["out_x0"].val, c[1] + d["out_y0"].val, c[2] + d["z_back_out"].val, "snap groove"
        elif stl_name != PRINT_COPIES[FRONT]:
            out.append(None)
            continue
        else:
            x, y, z, what = c[0] + d["out_x0"].val, d["out_y1"].val - c[1], d["z_front_top"].val - c[2], "snap bead"
        name = None
        for g in d["snaps"]:
            if abs(x - g["x"].val) < 1.0 and abs(y - g["y"].val) < g["groove_len"].val / 2 and abs(z - g["z"].val) < sn["groove_d"].val:
                name = f"{what} {g['name']}"
        out.append(name)
    return out


def support_needs(d, ovh):
    """[text] for every STL that would need supports as exported: a face looking straight down above the bed, or
    an overhang patch that is not one of the small snap beads / grooves.  Short bridges (up to BRIDGE_MAX) are fine."""
    out = []
    for name, o in ovh.items():
        names = patch_names(d, name, o["patches"])
        long = [q for q in o["patches"] if q["bridge"] is not None and q["bridge"] > BRIDGE_MAX]
        odd = [q for q, n in zip(o["patches"], names) if n is None and q["bridge"] is None and q["width"] > 0.6 and q["area"] > 1.0]
        if long:
            out.append(f"{name} needs supports as exported: {len(long)} flat face(s) look straight down with a free bridge of up to {max(q['bridge'] for q in long):.1f} mm (limit {BRIDGE_MAX:g})")
        if odd:
            out.append(f"{name} needs supports as exported: {len(odd)} sloping overhang patch(es) up to {max(q['width'] for q in odd):.1f} mm wide hang free")
    return out


def summary_lines(p, d, s, got, clash, table, drop, close, press, stl, ovh, checks):
    """The short answer first: size, buttons, shells, interference, tightest gaps, assembly, printing."""
    k, bt = p.case, p.btn
    L = []
    if not s.shells:
        return ["no shells built yet"]
    x, y, y_plain, z = measured_size(d, got, s.shells)
    L.append(f"outer size      {x:.2f} (X) x {y_plain:.2f} (Y) x {z:.2f} (Z) mm without the keyring lug; {y:.2f} long with the lug   (measured on the model)")
    how = (f"square button caps on them, top {d['cap']['z_top'].val - d['style']['rings'][0]['top_z']:.2f} above the gold rings" if d["caps"]
           else f"square finger dish {k.dish_depth:g} deep round each hole" if d["dish"]
           else f"guard ring {d['front']['guard_h']:.2f} high round each hole" if d["guard"] else "plain holes")
    L.append(f"plungers        {d['proud']:+.2f} mm proud of the outer front face (btn.z_tip {bt.z_tip:g} +/-{bt.z_tip_u:g}: {d['proud_min']:+.2f} .. {d['proud_max']:+.2f}); {how}; travel to click {bt.travel:g}")
    for n in s.shells:
        b = got[n]
        cm3 = b["volume_mm3"] / 1000
        L.append(f"{n:<15} closed: {'yes' if b['closed'] and b['kernel']['shells'] == 1 else 'NO'}   volume {cm3:.2f} cm3   (printed solid: "
                 + ", ".join(f"{cm3 * rho:.1f} g in {mat}" for mat, rho in DENSITY) + ")")
    L.append("interference    " + (f"none between the shells, the {len(s.parts)} coloured parts, the {len(s.caps)} button caps and the {len(s.hardware)} dummy hardware bodies" if not clash
                                   else "; ".join(f"{q['a']} overlaps {q['b']} by {q['volume_mm3']:.2f} mm3" for q in clash)))
    pieces = sum(got[n]["kernel"]["shells"] for n in INLAYS)
    grams = lambda names: sum(got[n]["volume_mm3"] for n in names) / 1000 * 1.24                      # noqa: E731
    L.append(f"coloured parts  {len(GLUED)} to glue on ({CROWN}, {len(RINGS)} rings, {len(BRACKETS)} brackets, {len(STRIPS)} green strips: "
             f"{grams([n for n in GLUED if n.startswith('gold')]):.1f} g gold, {grams(STRIPS):.2f} g green in PLA) and {len(INLAYS)} inlays ({pieces} pieces); all closed: "
             + ("yes" if all(got[n]["closed"] for n in s.parts) else "NO"))
    for i, n in enumerate(s.shells):
        tight = sorted((v, h) for h, v in table[n].items())[:6]
        L.append(("tightest gaps   " if i == 0 else " " * 16) + f"{n}: " + ", ".join(f"{h[3:]} {v:.2f}" for v, h in tight) + "   (full table below)")
    if drop is not None and close is not None:
        L.append("assembly        board lowered into the back shell: " + ("free" if not drop["clashes"] else "BLOCKED")
                 + "; front shell lowered onto it: " + ("free" if not close["clashes"] else "BLOCKED")
                 + "; snap beads engage the back shell's wall: " + ("yes" if close["snap"]["max_mm3"] > 0 else "NO")
                 + ("" if press is None else "; button caps move " + ("freely" if not press["clashes"] else "NOT FREELY")))
    if ovh:
        bad = support_needs(d, ovh)
        L.append("printing        " + (f"all {len(ovh)} STL files lie flat on Z = 0, are closed meshes and need no supports (see 'Printing')" if not bad else "; ".join(bad)))
    L.append(f"warnings        {len(checks.warnings)}" + (" (listed at the end)" if checks.warnings else ""))
    return L


def printing_lines(p, d, stl, ovh):
    """What the exported STL files look like to a slicer, and the smallest features the printer has to make."""
    k = p.case
    L = []
    for name, q in stl.items():
        o = ovh.get(name)
        size = [q["max"][i] - q["min"][i] for i in range(3)]
        face = {PRINT_COPIES[BACK]: "outer back face", PRINT_COPIES[FRONT]: "outer front face", GOLD_PLATE: "crown on its underside, the rings and the two brackets on their top faces",
                GREEN_PLATE: "undersides", CAPS_PLATE: "the rims at their feet"}.get(name, "outer face, in the same position as the shell")
        L.append(f"{name:<40} {size[0]:.2f} x {size[1]:.2f} x {size[2]:.2f} mm, {q['triangles']} triangles, {q['open_edges']} open edges; lies on: {face}"
                 + (f" ({o['bed_mm2']:.0f} mm2 on the bed)" if o else ""))
        if o:
            names = patch_names(d, name, o["patches"])
            known = sorted({n.rsplit(" ", 1)[0] + "s" for n in names if n})
            flat = [z for z in o["patches"] if z["bridge"] is not None]
            slope = [z for z in o["patches"] if z["bridge"] is None]
            text = f"{'':<8} flat faces printed as bridges (floors of recesses, engravings, holes): {sum(z['area'] for z in flat):.0f} mm2" + (f", the longest free bridge {max(z['bridge'] for z in flat):.1f} mm (up to {BRIDGE_MAX:g} is fine)" if flat else "")
            text += f"; other overhangs steeper than {o['limit_deg']:g} deg: "
            if slope:
                text += (f"{len(slope)}, {sum(z['area'] for z in slope):.1f} mm2 in all, the widest reaches {max(z['width'] for z in slope):.2f} mm into the air"
                         + (f" ({', '.join(known)}" + (", and others" if None in names else "") + ")" if known else ""))
            else:
                text += "none"
            L.append(text)
    bad = support_needs(d, ovh)
    L.append("supports: " + ("none needed; print every part exactly as its file lies" if not bad else "NEEDED: " + "; ".join(bad)))
    bp, mr = d["boot_pin"], d["mic_relief"]
    small = [f"BOOT push pin {k.boot_pin_d:g} dia x {bp['length']:.2f} long, its tip {k.boot_pin_tip_d:g} dia", f"slot round the BOOT tab {k.boot_tab_slot:g} wide", f"BOOT tab hinge {k.boot_hinge_t:g} thick",
             f"tongue {k.lip_w:g} thick", f"snap beads {k.snap_h:g} high", f"sound holes {k.mic_hole_d:g}", f"sound tube wall {k.mic_tube_wall:g}", f"RESET hole {k.reset_hole_d:g}"]
    if num(k.led_hole_on) >= 0.5:
        small.append(f"LED hole {k.led_hole_d:g}")
    small.append(f"wall behind the mic rim pocket {mr['wall_left']:.2f}")
    L.append("smallest features: " + "; ".join(small))
    L += layer_lines(p, d)
    L.append(f"suggested: 0.4 mm nozzle, {k.layer_h:g} mm layers (gold parts: 0.1 to 0.12, so the V and the horns come out smooth), 2 perimeters for the black parts (their 1.6 mm walls and the tongue still become solid, and no third line runs in the air over the recesses), 3 for gold and green, 20 % infill, no supports; a 3 mm brim only for the gold parts (the two brackets stand on a narrow edge); PETG for the black shells (the BOOT tab and the snaps bend); with several colours in one print use the same plastic for all of them")
    L.append("slicer: elephant-foot compensation 0.1 mm, not more (at 0.2 the narrow strips of the outer faces become thinner than a line); put the seam at a rear corner, not on the tongue or in the button holes")
    L.append("after printing: small holes come out 0.1-0.2 mm undersize (clear them with a drill bit or a pin); check that the slot round the BOOT tab is open on its three sides (the fourth side, between the two round holes, is the hinge) and that the tab springs back")
    return L


def write_report(p, d, s, rep, clash, table, part_table, drop, close, press, joint, stl, ovh, groups, checks, files):
    got = {b["name"]: b for b in rep["bodies"]}
    k = p.case
    L = ["AI Keychain case - build report", "=" * 31, ""]
    L += ["Summary", "-" * 7] + ["  " + t for t in summary_lines(p, d, s, got, clash, table, drop, close, press, stl, ovh, checks)] + [""]
    todo = measure_lines(p, d)
    if todo:
        L += ["NOT MEASURED (read from photos or typical values; only look here if something does not fit)", "-" * 91] + ["  " + t for t in todo]
        L += ["  if one of them turns out to be wrong: type the right number into params.json as \"v\", change its \"src\" to \"owner\", and build again", ""]
    L += ["What if an estimated value is wrong?  (mm)", "-" * 42] + ["  " + t for t in slack_lines(p, d)] + [""]
    L += ["Where the thickness comes from", "-" * 30] + ["  " + t for t in thickness_lines(p, d)] + [""]
    L += ["Putting it together", "-" * 19] + ["  - " + t for t in assembly_lines(p, d)] + [""]
    L += ["Case numbers derived from params.json", "-" * 37] + ["  " + t for t in derived_lines(p, d)] + [""]
    L += ["Buttons", "-" * 7] + ["  " + t for t in button_lines(p, d, press)]
    L += ["", "Joint between the two shells", "-" * 28] + ["  " + t for t in joint_lines(p, d)] + [""]
    if joint:
        L += ["Joint clearances measured on the built model (mm)", "-" * 49]
        L += [f"  {what:<38} {got_:>6.3f}   (asked for {want:.2f})" for what, want, got_ in joint] + [""]
    L += ["Shells", "-" * 6]
    if s.shells:
        for n in s.shells:
            b = got[n]
            L.append(f"  {n:<14} closed: {'yes' if b['closed'] and b['kernel']['shells'] == 1 else 'NO'}   volume {b['volume_mm3'] / 1000:.2f} cm3   "
                     f"size {b['bbox']['max'][0] - b['bbox']['min'][0]:.2f} x {b['bbox']['max'][1] - b['bbox']['min'][1]:.2f} x {b['bbox']['max'][2] - b['bbox']['min'][2]:.2f}"
                     f"   (X {b['bbox']['min'][0]:.2f}..{b['bbox']['max'][0]:.2f}, Y {b['bbox']['min'][1]:.2f}..{b['bbox']['max'][1]:.2f}, Z {b['bbox']['min'][2]:.2f}..{b['bbox']['max'][2]:.2f})")
        missing = [n for n in (FRONT, BACK) if n not in s.bodies]
        if missing:
            L.append(f"  not built yet: {', '.join(missing)}")
        x, y, y_plain, z = measured_size(d, got, s.shells)
        L.append(f"  outer size of the closed case, measured on the model: {x:.2f} (X) x {y:.2f} (Y, with the keyring lug; {y_plain:.2f} without) x {z:.2f} (Z) mm")
        for name, q in stl.items():
            L.append(f"  {name}: {q['triangles']} triangles, print orientation X {q['min'][0]:.2f}..{q['max'][0]:.2f}, Y {q['min'][1]:.2f}..{q['max'][1]:.2f}, "
                     f"Z {q['min'][2]:.2f}..{q['max'][2]:.2f}, open edges {q['open_edges']}".replace("-0.00", "0.00"))
        L.append(f"  case.sc re-opens with {len(got)} bodies, {sum(1 for t in rep.get('timeline', []))} timeline entries and {len(rep.get('params', []))} parameters, no errors; timeline folders in the file: "
                 + (", ".join(f"{n} ({c})" for n, c in groups) if groups else "none found"))
        if stl:
            L += ["", "Printing (measured on the exported STL files, as they lie: Z up, bed at Z = 0)", "-" * 78] + ["  " + t for t in printing_lines(p, d, stl, ovh)]
    else:
        L.append("  not built yet (this build contains the dummy hardware only)")
    L += ["", "Coloured parts and button caps", "-" * 30, f"  {'body':<18} {'pieces':>6} {'volume mm3':>11} {'X':>15} {'Y':>15} {'Z':>13}   nearest dummy hardware"]
    for n in s.parts + s.caps:
        b = got[n]
        mn, mx = b["bbox"]["min"], b["bbox"]["max"]
        near = sorted((v, h) for h, v in part_table[n].items() if h.startswith("hw_") and h != "hw_usb_plug")[:1]
        L.append(f"  {n:<18} {b['kernel']['shells']:>6} {b['volume_mm3']:>11.1f} {mn[0]:7.2f}..{mx[0]:<6.2f} {mn[1]:7.2f}..{mx[1]:<6.2f} {mn[2]:6.2f}..{mx[2]:<6.2f} "
                 + "; ".join(f"{h[3:]} {'at least ' * (n in INLAYS)}{v:.2f}" for v, h in near) + ("   (inlay, fills its engraving exactly)" if n in INLAYS else ""))
    L += ["", f"Dummy hardware ({len(s.hardware)} bodies; all closed single solids, sizes checked against params.json)", "-" * 14]
    L.append(f"  {'body':<20} {'X':>15} {'Y':>15} {'Z':>15}")
    for n in s.hardware:
        mn, mx = got[n]["bbox"]["min"], got[n]["bbox"]["max"]
        L.append(f"  {n:<20} {mn[0]:7.2f}..{mx[0]:<6.2f} {mn[1]:7.2f}..{mx[1]:<6.2f} {mn[2]:7.2f}..{mx[2]:<6.2f}")
    zf = max(got[n]["bbox"]["max"][2] for n in s.hardware)
    zb = min(got[n]["bbox"]["min"][2] for n in s.hardware)
    zb_fixed = min(got[n]["bbox"]["min"][2] for n in s.hardware if n != "hw_usb_plug")
    L += ["", f"  hardware stack: plunger tips Z {zf:.2f} to deepest back point Z {zb_fixed:.2f} = {zf - zb_fixed:.2f} mm (owner's rough figure: about 20)"]
    if zb < zb_fixed - 1e-6:
        L.append(f"  (the dummy cable plug overmould reaches Z {zb:.2f}; it is outside the case)")
    L += ["", "Interference", "-" * 12]
    if s.shells:
        if clash:
            L += [f"  {q['a']} x {q['b']}: {q['volume_mm3']:.3f} mm3 overlap" for q in clash]
        else:
            L.append(f"  none: both shells, all {len(s.parts)} coloured parts and the {len(s.caps)} button caps checked against each other and all {len(s.hardware)} dummy hardware bodies")
    else:
        L.append("  no shells yet, nothing to check")
    L += ["", "Smallest clearance between each shell and each dummy hardware body (mm)", "-" * 71]
    if not s.shells:
        L.append("  no shells yet")
    else:
        L.append(f"  {'body':<20}" + "".join(f"{n:>14}" for n in s.shells))
        for h in s.hardware:
            notes = [f"{n.split('_')[0]}: {CONTACT_NOTES[(n, h)]}" for n in s.shells if (n, h) in CONTACT_NOTES and table[n].get(h, 9) <= 0.55]
            L.append(f"  {h:<20}" + "".join(f"{table[n][h]:>14.2f}" if h in table[n] else f"{'-':>14}" for n in s.shells) + ("   (" + "; ".join(notes) + ")" if notes else ""))
    if drop is not None:
        L += ["", "Putting the board in (the assembled board lowered straight along Z into the back shell)", "-" * 87]
        if drop["clashes"]:
            L.append("  BLOCKED:")
            L += [f"    at {lift:g} mm above its seat: {body} overlaps the back shell by {vol:.3f} mm3" for lift, body, vol in drop["clashes"]]
        else:
            L.append(f"  free: checked at {drop['positions']} heights, every {drop['step']:g} mm from the seat up to {drop['lift']:g} mm; nothing touches the back shell on the way")
        tight = sorted((v[0], v[1], n) for n, v in drop["min"].items())[:6]
        L.append("  closest on the way down: " + "; ".join(f"{n} {dist:.2f} mm" for dist, lift, n in tight))
    if close is not None:
        L += ["", "Closing the case (the front shell lowered straight along -Z onto the tray with the board in it and the cable plugged in)", "-" * 117]
        if close["clashes"]:
            L.append("  BLOCKED (snap beads left out):")
            L += [f"    at {lift:g} mm above its seat: {pair} overlap by {vol:.3f} mm3" for lift, pair, vol in close["clashes"]]
        else:
            L.append(f"  free: with the snap beads left out, checked at {close['positions']} heights (every {close['fine']:g} mm while the tongue is engaged, then every {close['coarse']:g} mm, up to {close['lift']:g} mm); "
                     f"the front shell overlaps nothing on the way")
        tight = sorted((v[0], v[1], n) for n, v in close["min"].items())[:7]
        L.append("  closest on the way down: " + "; ".join(f"{n} {dist:.2f} mm" for dist, lift, n in tight))
        sn = close["snap"]
        if sn["max_mm3"] > 0:
            L.append(f"  snap: the four beads overlap the back shell's wall between {sn['from']:.2f} and {sn['to']:.2f} mm above the seat (most at {sn['at']:.2f} mm: {sn['max_mm3']:.2f} mm3 in total, "
                     f"{d['snap']['catch']:.2f} mm deep). This is the intended snap: the wall has to spring out by that much; seated, the beads sit in their grooves with {num(k.snap_clear):g} mm of air, their upper sides {sn_up(k):.2f} mm from the grooves' upper sides: the front cannot lift and rattle.")
        else:
            L.append("  snap: the beads never touch the back shell's wall on the way in: NOTHING HOLDS THE CASE SHUT")
    if checks.warnings:
        L += ["", "Warnings", "-" * 8] + ["  - " + w for w in checks.warnings]
    L += ["", "Files", "-" * 5] + ["  " + f for f in files]
    text = "\n".join(L) + "\n"
    with open(os.path.join(OUT, "report.txt"), "w") as f:
        f.write(text)
    return text


def _plain(x):
    """V objects and nested containers as plain JSON values."""
    if isinstance(x, V):
        return round(x.val, 6)
    if isinstance(x, dict):
        return {str(key): _plain(v) for key, v in x.items() if not callable(v)}      # style_layout keeps a few helper functions in its result
    if isinstance(x, (list, tuple)):
        return [_plain(v) for v in x]
    return x


def write_summary_json(params_path, d, s, rep, clash, table, part_table, drop, close, press, joint, stl, ovh, groups, checks):
    """The numbers of the report as work/build/summary.json, for scripts (work/verify/param_change_test.py)."""
    got = {b["name"]: b for b in rep["bodies"]}
    data = {"params": params_path, "out": OUT, "derived": _plain(d),
            "bodies": {n: {"kind": s.bodies[n]["kind"], "min": b["bbox"]["min"], "max": b["bbox"]["max"], "volume_mm3": b["volume_mm3"],
                           "closed": bool(b["closed"]), "pieces": b["kernel"]["shells"]} for n, b in got.items() if n in s.bodies},
            "timeline": {"entries": len(rep.get("timeline", [])), "errors": sum(1 for t in rep.get("timeline", []) if t.get("error")),
                         "warnings": sum(1 for t in rep.get("timeline", []) if t.get("warning")), "folders": groups},
            "interference": [{"a": q["a"], "b": q["b"], "volume_mm3": q["volume_mm3"]} for q in clash],
            "clearance": table, "part_clearance": part_table, "joint": _plain(joint), "stl": stl, "overhangs": ovh, "supports_needed": support_needs(d, ovh),
            "drop_in": None if drop is None else {"positions": drop["positions"], "clashes": _plain(drop["clashes"]), "min": _plain(drop["min"])},
            "closing": None if close is None else {"positions": close["positions"], "clashes": _plain(close["clashes"]), "min": _plain(close["min"]), "snap": close["snap"]},
            "caps": None if press is None else dict(press, clashes=_plain(press["clashes"])),
            "warnings": list(checks.warnings)}
    path = os.path.join(BUILD, "summary.json")
    with open(path, "w") as f:
        json.dump(data, f, indent=1)
    return path


GENERATED_TYPES = (".png", ".stl", ".step", ".sc", ".bak", ".txt", ".3mf", ".json")


def clean_out(keep):
    """After a full build out/ must hold exactly what this run wrote: remove older outputs (renamed pictures,
    files of an earlier version of this program, SolidCraft's .bak).  Only files of the types the build itself
    makes are removed; anything else somebody put there is left alone and returned in the second list."""
    keep = {os.path.abspath(f) for f in keep}
    removed, foreign = [], []
    for root, dirs, names in os.walk(OUT, topdown=False):
        for n in names:
            path = os.path.abspath(os.path.join(root, n))
            if path in keep:
                continue
            if n.lower().endswith(GENERATED_TYPES):
                os.remove(path)
                removed.append(path)
            else:
                foreign.append(path)
        for n in dirs:
            path = os.path.join(root, n)
            if not os.path.islink(path) and not os.listdir(path):
                os.rmdir(path)
    return removed, foreign


def dress_up(design, s, d):
    """Last touch on the finished design file, for looking at it in the desktop app (the shapes stay as they are): the
    stand-in of the cable plug is hidden, the screen is dark like in the owner's image, Home shows the case from the
    front, and two saved views show it straight from the front and from the back.  Then the file is verified again."""
    cx, y0, y1 = ((d["out_x0"] + d["out_x1"]) / 2).val, d["out_y0"].val, max(q["bbox"][1][1] for q in (s.bodies[n] for n in s.shells + s.parts))
    mid = [cx, (y0 + y1) / 2, 0]
    steps = [{"command": "browser.visibility", "params": {"visible": False, "items": ["hw_usb_plug"]}},
             {"command": "appearance.assign", "params": {"bodies": ["hw_oled_lit"], "color": "#14233f"}},
             {"command": "view.save", "params": {"name": "Case front", "camera": {**camera(mid, 0, 90, 170), "fov": math.radians(35)}}},
             {"command": "view.save", "params": {"name": "Case back", "camera": {**camera(mid, 180, -90, 170), "fov": math.radians(35)}}},
             {"command": "view.set_home", "params": {"camera": {**camera(mid, 0, 62, 175), "fov": math.radians(35)}}}]
    run_steps(steps, "dress_up", base=design, save=design)
    if os.path.exists(design + ".bak"):
        os.remove(design + ".bak")
    rep, problems = verify_design(design, s, check_bbox_kinds=("hw", "shell", "part", "cap"))
    if problems:
        raise BuildError(f"{design} is not right after the last touch for the desktop app:\n  - " + "\n  - ".join(problems))


def publish_to_documents(s):
    """Copy the design (and any STL / STEP of the case) to ~/Documents/ai_keychain_case/ for the desktop app, then
    prove the copy opens: copy it back under work/build/ (the sandboxed CLI cannot read ~/Documents) and eval it."""
    os.makedirs(os.path.join(DOCS, PRINT_DIR, COLOUR_DIR), exist_ok=True)
    for name in ("front_shell.stl", "back_shell.stl"):                    # print files of the first, plain case (made by this program)
        if os.path.exists(os.path.join(DOCS, name)):
            os.remove(os.path.join(DOCS, name))
    names = ["case.sc", "case.step"] + [os.path.join(PRINT_DIR, f) for f in (*PRINT_COPIES.values(), GOLD_PLATE, GREEN_PLATE, *([CAPS_PLATE] if s.caps else []))]
    names += [os.path.join(PRINT_DIR, COLOUR_DIR, f) for f in (*COLOUR_FILES.values(), *INLAY_FILES.values())]
    copied = []
    for name in names:
        shutil.copyfile(os.path.join(OUT, name), os.path.join(DOCS, name))
        copied.append(os.path.join(DOCS, name))
    back = os.path.join(BUILD, "_documents_copy_check.sc")
    shutil.copyfile(os.path.join(DOCS, "case.sc"), back)
    rep, problems = verify_design(back, s)
    if problems:
        raise BuildError("the copy in ~/Documents does not re-open cleanly:\n  - " + "\n  - ".join(problems))
    return copied, len(rep["bodies"])


# =====================================================================================================================
# 9. main
# =====================================================================================================================
_T0 = time.time()


def progress(msg):
    """One line per build phase with the elapsed seconds (the whole build takes about a minute)."""
    print(f"[{time.time() - _T0:5.1f} s] {msg}", flush=True)


def build_snap_beads(s, d):
    """The snap beads on the outside of the front shell's tongue, on the axes of the back shell's grooves (d['snaps']).  They come last in
    the design: the closing check switches them off, and then only these four features have to be calculated again."""
    sn = d["snap"]
    for q in d["snaps"]:
        inner, h1, h2 = q["x_tongue"] - WALL_OVERLAP * q["sg"], sn["bead_d"] / 2, sn["bead_crest"] / 2
        s.poly_y(f"fr_snap_bead_{q['name']}", FRONT, [(inner, q["z"] + h1), (q["x_tongue"], q["z"] + h1), (q["x_crest"], q["z"] + h2),
                                                      (q["x_crest"], q["z"] - h2), (q["x_tongue"], q["z"] - h1), (inner, q["z"] - h1)],
                 (q["y"] - q["bead_len"] / 2, q["y"] + q["bead_len"] / 2), kind="shell")


def build_model(p, d):
    s = Script()
    emit_parameters(s, p)
    s.begin_group()
    build_hardware(s, p)
    s.end_group("Dummy hardware")
    s.begin_group()
    build_back_shell(s, p, d)
    s.end_group("Back shell")
    s.begin_group()
    build_front_shell(s, p, d)
    s.end_group("Front shell")
    s.begin_group()
    style_front.build_front_parts(s, p, d, d["style"])
    s.end_group("Gold and green front parts, labels")
    if d["caps"]:
        s.begin_group()
        build_caps(s, p, d)
        s.end_group("Button caps")
    s.begin_group()
    style_back.build_back_art(s, p, d, d["style"])
    s.end_group("Back artwork")
    s.begin_group()
    build_snap_beads(s, d)
    s.end_group("Snap beads of the front shell")
    missing = [n for n in GLUED + tuple(INLAYS) if n not in s.bodies]
    if missing:
        raise BuildError(f"generator bug: these coloured parts were not built: {', '.join(missing)}")
    s.paint()
    return s


def main(argv):
    """python3 build_case.py                 full build of params.json into out/ (+ the copy in ~/Documents)
       python3 build_case.py --check         only read and check params.json and print the derived case numbers
       python3 build_case.py --quick         full model, exports and report, but no pictures and no insertion /
                                             closing run (about 2 minutes instead of about 5; for trying a change)
       python3 build_case.py --no-pictures   every check of a full build, but no pictures (about 3 minutes)
       python3 build_case.py --set case.cap_gap=0.5   change a number in params.json, then full build.  Also boot.d_top+=0.3 and
                                             boot.d_top-=0.3, and several --set in one go.  If the check refuses the new number,
                                             params.json stays as it was.  With --check: only try it, change nothing.
       python3 build_case.py --params FILE   TRIAL build of another parameter file: everything goes to
                                             work/trial/<file name>/out and .../build; out/ and ~/Documents are not
                                             touched.  With --check: only check FILE."""
    params_path, changes = PARAMS, []
    while "--set" in argv:
        i = argv.index("--set")
        if i + 1 >= len(argv):
            raise BuildError("--set needs a number, for example  --set case.cap_gap=0.5")
        changes.append(argv[i + 1])
        argv = argv[:i] + argv[i + 2:]
    if "--params" in argv:
        i = argv.index("--params")
        if i + 1 >= len(argv):
            raise BuildError("--params needs a file name")
        params_path = os.path.abspath(argv[i + 1])
        argv = argv[:i] + argv[i + 2:]
    quick = "--quick" in argv
    pictures_too = not quick and "--no-pictures" not in argv
    unknown = [a for a in argv if a not in ("--check", "--quick", "--no-pictures")]
    if unknown:
        raise BuildError(f"unknown option {unknown[0]} (options: --check, --quick, --no-pictures, --set NAME=NUMBER, --params FILE)")
    trial = os.path.realpath(params_path) != os.path.realpath(PARAMS)
    read_from = params_path
    if changes:                                              # tried on a copy first
        with open(params_path) as f:
            new_text, done = changed_params(f.read(), changes)
        os.makedirs(TRIALS, exist_ok=True)
        read_from = os.path.join(TRIALS, f"_set_{os.getpid()}.json")
        with open(read_from, "w") as f:
            f.write(new_text)
    try:
        p = load_params(read_from)
    finally:
        if changes:
            os.remove(read_from)
    checks = Checks()
    validate_hardware(p, checks)
    checks.finish()                       # the case numbers below only make sense for a sane device
    d = derive(p)
    validate_case(p, d, checks)
    checks.finish()
    if changes:
        if "--check" not in argv:
            with open(params_path, "w") as f:
                f.write(new_text)
        print("\n".join(("would change " if "--check" in argv else "changed in params.json: ") + q for q in done))
    if "--check" in argv:
        print("\n".join(derived_lines(p, d)))
        print("\n".join(["", "NOT MEASURED (read from photos or typical values; only look here if something does not fit):"] + ["  " + q for q in measure_lines(p, d)] if measure_lines(p, d) else []))
        for w in checks.warnings:
            print("warning: " + w)
        print(f"OK: {params_path} passes every check (nothing was built).")
        return
    if trial:
        root = os.path.join(TRIALS, os.path.splitext(os.path.basename(params_path))[0])
        use_dirs(os.path.join(root, "out"), os.path.join(root, "build"))
        progress(f"TRIAL build of {params_path}: outputs go to {root}; out/ and ~/Documents stay as they are")
    os.makedirs(OUT, exist_ok=True)
    os.makedirs(BUILD, exist_ok=True)

    s = build_model(p, d)
    progress(f"building {len(s.steps)} SolidCraft steps ({len(s.shells)} shells, {len(s.parts)} coloured parts, {len(s.caps)} button caps, {len(s.hardware)} hardware bodies) ...")
    run_steps(s.steps, "case", save=DESIGN)
    if os.path.exists(DESIGN + ".bak"):            # SolidCraft keeps the previous save; one design file is enough
        os.remove(DESIGN + ".bak")
    progress("re-opening the saved design to verify it ...")
    rep, problems = verify_design(DESIGN, s, check_bbox_kinds=("hw", "shell", "part", "cap"))
    if problems:
        raise BuildError(f"{DESIGN} was built but is not right:\n  - " + "\n  - ".join(problems))
    groups = saved_groups(DESIGN)
    folders = [q["params"]["name"] for q in s.steps if q["command"] == "timeline.group"]
    checks.warn([n for n, _ in groups or []] == folders, f"the saved design does not hold the timeline folders {folders} (found: {groups}); the model itself is unaffected")

    both = BACK in s.bodies and FRONT in s.bodies
    progress("checking interference, clearances, joint" + ("" if quick else ", putting the board in and closing the case") + "; exporting STEP / STL ...")
    got = {b["name"]: b for b in rep["bodies"]}
    clash, table, part_table, joint, drop, close, press, (exported, stl) = side_by_side([
        lambda: all_overlaps(DESIGN, s),
        lambda: clearance_table(DESIGN, s.shells, s.hardware),
        lambda: clearance_table(DESIGN, [n for n in s.parts if n not in INLAYS] + s.caps, s.shells + s.hardware, "_clearance_parts"),
        lambda: joint_measure(DESIGN, p, d) if both else None,
        lambda: drop_in_check(DESIGN, s, BACK) if BACK in s.bodies and not quick else None,
        lambda: close_check(DESIGN, s, d) if both and not quick else None,
        lambda: press_check(DESIGN, s, p, d) if both and not quick else None,
        lambda: export_all(DESIGN, s, d, got)])
    for n in s.parts:
        if n in INLAYS:                   # they lie inside the outer face of their shell: the distance of the bounding boxes says enough
            part_table[n] = {h: box_gap(got[n]["bbox"], got[h]["bbox"]) for h in s.hardware}
    progress("checking the print files ...")
    ovh = {name: stl_overhangs(os.path.join(OUT, PRINT_DIR, name)) for name in stl}
    for text in support_needs(d, ovh):
        checks.warn(False, text)
    files = [DESIGN] + exported
    if pictures_too:
        progress("rendering pictures ...")
        shots, looks = side_by_side([lambda: render_all(DESIGN, s, p, d), lambda: studio_pictures(DESIGN, s, d)])
        pictures = shots + looks
        missing = [n for n in MAIN_PICTURES if pic(n) not in pictures]
        if missing:
            raise BuildError(f"generator bug: these main pictures were not rendered: {', '.join(missing)}")
        files += pictures
    progress("hiding the cable plug and saving the views for the desktop app ...")
    dress_up(DESIGN, s, d)
    copied, n = [], None
    if not trial:
        progress("copying to ~/Documents and re-opening the copy ...")
        copied, n = publish_to_documents(s)
    report = os.path.join(OUT, "report.txt")
    with open(os.path.join(BUILD, "times.txt"), "w") as f:
        f.writelines(f"{sec:7.1f} s  {what}\n" for sec, what in sorted(SC_TIMES, reverse=True))
    text = write_report(p, d, s, rep, clash, table, part_table, drop, close, press, joint, stl, ovh, groups, checks, files + [report] + copied)
    write_summary_json(params_path, d, s, rep, clash, table, part_table, drop, close, press, joint, stl, ovh, groups, checks)
    print(text)
    if quick:
        print("NOTE: --quick build: no pictures, and the insertion / closing runs were skipped (the pictures in out/ are from an earlier full build).")
    elif not pictures_too:
        print("NOTE: no pictures were made (the pictures in out/ are from an earlier full build).")
    else:
        removed, foreign = clean_out(files + [report])
        if removed:
            print("removed older outputs from out/: " + ", ".join(os.path.relpath(f, OUT) for f in removed))
        if foreign:
            print("left alone in out/ (not made by this program): " + ", ".join(os.path.relpath(f, OUT) for f in foreign))
    print(f"OK: {len(rep['bodies'])} bodies in {DESIGN}"
          + (f"; the copy in {DOCS} re-opens with {n} bodies." if not trial else f"   (TRIAL build of {params_path}; out/ and ~/Documents were not touched)"))
    blocked = [f"{q['a']} overlaps {q['b']} by {q['volume_mm3']:.3f} mm3" for q in clash]
    if drop and drop["clashes"]:
        blocked.append("the board cannot be lowered into the back shell (see 'Putting the board in' in the report)")
    if close and close["clashes"]:
        blocked.append("the front shell cannot be lowered onto the back shell (see 'Closing the case' in the report)")
    if close and not close["snap"]["max_mm3"] > 0:
        blocked.append("the snap beads never engage the back shell's wall: nothing holds the case shut")
    if press and press["clashes"]:
        blocked.append("the button caps do not move freely (see 'Buttons' in the report)")
    if blocked:
        raise BuildError("the model was built and saved, but it does not fit:\n  - " + "\n  - ".join(blocked))


def hardware_pairs(s):
    """Every pair of dummy hardware bodies: they overlap on purpose (pins through boards, plug in socket), so the
    interference check leaves them out and reports only shell-shell and shell-hardware overlaps."""
    hw = s.hardware
    return [[a, b] for i, a in enumerate(hw) for b in hw[i + 1:]]


if __name__ == "__main__":
    try:
        main(sys.argv[1:])
    except BuildError as e:
        print("\nBUILD FAILED\n" + str(e), file=sys.stderr)
        sys.exit(1)
