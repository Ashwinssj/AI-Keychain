"""Front parts of the styled case: gold crown + screen frame, button rings, side brackets, green strips, labels.

    build_front_parts(s, p, d, layout)          s = build_case.Script, layout = style_layout.layout(p, d)

All outlines and levels come from style_layout.py, so the parts follow params.json; what is only a matter of taste (how
steep the facets are, how wide the bevels) stands in the constants below.  Everything is native SolidCraft geometry."""
import math

import style_layout as SL

GOLD, GREEN = "#d4af4a", "#2ee67a"
CROWN = "gold_crown_frame"

# ---- horns: heights above the underside of the crown (mm) at the elbow, at the knee and at the tip
EDGE = (2.3, 1.8, 1.2)      # outer edge, where the flank begins (the frame is 2.0 high: the arm stands 0.3 above it)
EDGE_IN = (1.9, 1.5, 1.2)   # inner edge: lower, so the wider inner flank is as steep as the outer one and the elbow's mitre stays crisp
RIDGE = (3.9, 3.5, 1.9)     # ridge line
ARM_END = 2.25              # lower edge of the arm where it disappears under the chevron: the arm dives a little, so the V stands clear
N_LOW, N_UP = 6, 7          # sections of the lofts elbow -> knee and knee -> tip
# ---- chevron (V), heights above the underside
CHEV_RIDGE = 4.9            # ridge down the middle, at its upper end
CHEV_OUT, CHEV_DOWN = 0.34, 0.04        # how much the two big facets fall per mm: outward (light / dark side), and toward the lower tip
CHEV_UPPER = (0.85, 0.2, 0.4)          # light band along the upper edge: width at the notch (along Y), at the wing tip, fall at the notch
CHEV_LOWER = (0.75, 0.15, 0.6)           # dark band along the lower edge: width at the tip (along Y), at the wing tip, fall at the tip
# ---- frame
BEVEL_OUT, BEVEL_IN = 0.5, 0.35         # 45 degree bevels on the top edges
CONTOUR_TOP, CONTOUR_FLOOR, CONTOUR_DEEP = 0.6, 0.45, 0.4       # groove in the frame along the lower edge of the horns (the dark line there in the image): width at the top, at the floor, depth
LINE_TOP, LINE_FLOOR, LINE_DEEP = 0.66, 0.34, 0.4     # engraved lines: width at the top, width at the floor, depth (both printed layers stay wider than a 0.4 mm line)
HOOK_DEEP = 0.32            # the two small hooks on the chin are finer: same walls, not so deep, so 0.6 wide
# ---- labels: font, and the measured boxes of its words at capital height 1: (left, right) of each word from its start point, and
# (bottom, top) over all three words.  Measured on the finished letters in SolidCraft; a different font needs new numbers
FONT = "Noto Sans Bold"            # measured with work/tools/measure_font.py
FONT_X = {"Talk": (0.02801, 2.95238), "Save": (0.06443, 3.18207), "Next": (0.12605, 3.33894)}
FONT_Y = (-0.01401, 1.06443)
LETTER_GAP = 0.18           # extra space between the letters (mm), so the black between them prints
# points of style_layout.HORN: 0 arm lower end, 1 outer corner of the elbow, 3 soft corner, 7 knee, 13 / 14 / 15 tip, 25 inner corner
# of the elbow, 26 arm upper end; points of style_layout.RIDGE: 0 tip, 4 knee, 8 elbow, 9 end of the arm under the chevron
H_ELBOW, H_SOFT, H_KNEE, H_TIP, H_TIP_IN, H_ELBOW_IN = 1, 3, 7, 13, 15, 25
R_KNEE, R_ELBOW = 4, 8


# =====================================================================================================================
# small geometry
# =====================================================================================================================
def _mix(a, b, t):
    return a + (b - a) * t


def _pt(a, b, t):
    return (_mix(a[0], b[0], t), _mix(a[1], b[1], t))


def _unit(a, b):
    n = math.dist(a, b)
    return ((b[0] - a[0]) / n, (b[1] - a[1]) / n)


def _on(a, b, q):
    """Foot of the point q on the line a-b."""
    u = _unit(a, b)
    t = (q[0] - a[0]) * u[0] + (q[1] - a[1]) * u[1]
    return (a[0] + u[0] * t, a[1] + u[1] * t)


def _meet(a, u, b, v):
    """Where the lines a + t u and b + s v cross."""
    det = u[0] * v[1] - u[1] * v[0]
    t = ((b[0] - a[0]) * v[1] - (b[1] - a[1]) * v[0]) / det
    return (a[0] + u[0] * t, a[1] + u[1] * t)


def _spline(pts, n=16):
    """Points of the smooth curve through pts (natural cubic over the chord length), n per piece."""
    m = len(pts)
    if m < 3:
        return [_pt(pts[0], pts[1], i / n) for i in range(n + 1)]
    t = [0.0]
    for a, b in zip(pts, pts[1:]):
        t.append(t[-1] + math.dist(a, b))
    h = [b - a for a, b in zip(t, t[1:])]
    cols = []
    for k in (0, 1):
        y = [q[k] for q in pts]
        # second derivatives (tridiagonal system, natural ends)
        a, b, c, r = [0.0] * m, [1.0] * m, [0.0] * m, [0.0] * m
        for i in range(1, m - 1):
            a[i], b[i], c[i] = h[i - 1], 2 * (h[i - 1] + h[i]), h[i]
            r[i] = 6 * ((y[i + 1] - y[i]) / h[i] - (y[i] - y[i - 1]) / h[i - 1])
        for i in range(1, m):
            w = a[i] / b[i - 1]
            b[i] -= w * c[i - 1]
            r[i] -= w * r[i - 1]
        z = [0.0] * m
        z[-1] = r[-1] / b[-1]
        for i in range(m - 2, -1, -1):
            z[i] = (r[i] - c[i] * z[i + 1]) / b[i]
        cols.append((y, z))
    out = []
    for i in range(m - 1):
        for j in range(n + (i == m - 2)):
            x = t[i] + h[i] * j / n
            p, q = t[i + 1] - x, x - t[i]
            out.append(tuple((z[i] * p ** 3 + z[i + 1] * q ** 3) / (6 * h[i]) + (y[i] / h[i] - z[i] * h[i] / 6) * p + (y[i + 1] / h[i] - z[i + 1] * h[i] / 6) * q
                             for y, z in cols))
    return out


def _stretch(path, l0, l1):
    """Open path with its first / last piece made longer by l0 / l1."""
    u, v = _unit(path[1], path[0]), _unit(path[-2], path[-1])
    return [(path[0][0] + u[0] * l0, path[0][1] + u[1] * l0)] + list(path) + [(path[-1][0] + v[0] * l1, path[-1][1] + v[1] * l1)]


def _reach(o, u, path):
    """Signed distance from o along the direction u to the nearest crossing with the open path."""
    best = None
    for a, b in zip(path, path[1:]):
        ax, ay, bx, by = a[0] - o[0], a[1] - o[1], b[0] - o[0], b[1] - o[1]
        ca, cb = u[0] * ay - u[1] * ax, u[0] * by - u[1] * bx
        if ca * cb <= 0 and ca != cb:
            t = ca / (ca - cb)
            r = _mix(ax, bx, t) * u[0] + _mix(ay, by, t) * u[1]
            if best is None or abs(r) < abs(best):
                best = r
    if best is None:
        raise ValueError(f"style_front: the line from {o} along {u} does not meet the horn's edge (did the traced points change?)")
    return best


def _along(path, share):
    """Point at the given share (0..1) of the path's length."""
    c = [0.0]
    for a, b in zip(path, path[1:]):
        c.append(c[-1] + math.dist(a, b))
    x = share * c[-1]
    for i in range(len(path) - 1):
        if x <= c[i + 1] or i == len(path) - 2:
            return _pt(path[i], path[i + 1], (x - c[i]) / (c[i + 1] - c[i]))


# =====================================================================================================================
# SolidCraft steps with the bookkeeping of build_case.Script
# =====================================================================================================================
UP = ([1, 0, 0], [0, 1, 0])


def _sketch(s, name, origin, axes, curves):
    """Sketch before the feature that was announced last with s._feat().  curves: ("poly" closed / "line" open / "spline", points)."""
    s.timeline.insert(len(s.timeline) - 1, name)
    s.add("sketch.create", plane={"origin": [float(v) for v in origin], "x_dir": list(axes[0]), "y_dir": list(axes[1])}, name=name)
    for kind, pts in curves:
        pts = [[round(float(x), 7), round(float(y), 7)] for x, y in pts]
        if kind == "spline":
            s.add("sketch.spline.fit_point", points=pts)
        else:
            s.add("sketch.line", points=pts, closed=kind == "poly")
    s.add("sketch.finish")


def _how(op, body):
    return {"operation": "new", "body_name": body} if op == "new" else {"operation": op, "targets": [body]}


def _extrude(s, feat, body, curves, z, op="new", taper=None):
    """Outline in the XY plane, extruded over z = (lo, hi).  The body is only registered by the caller."""
    s._feat(feat)
    _sketch(s, "sk_" + feat, (0, 0, z[0]), UP, curves)
    extra = {} if taper is None else {"taper": f"{taper:.6f} deg"}
    s.add("solid.extrude", sketch="sk_" + feat, distance=round(z[1] - z[0], 7), name=feat, **_how(op, body), **extra)


def _loft(s, feat, body, sections, op="new"):
    """Loft through upright sections [(foot point (x, y), direction (x, y), [(across, z), ...]), ...]; returns the sketch names."""
    s._feat(feat)
    names = []
    for i, (o, u, pts) in enumerate(sections):
        names.append(f"sk_{feat}_{i + 1}")
        _sketch(s, names[-1], (o[0], o[1], 0), ([u[0], u[1], 0], [0, 0, 1]), [("poly", pts)])
    s.add("solid.loft", sections=[{"sketch": n} for n in names], name=feat, **_how(op, body))
    return names


# =====================================================================================================================
# crown
# =====================================================================================================================
def _horn_plan(crown):
    """Plan view of the left horn: outline curves and the sections of its roof (o on the ridge, direction u, distance to the outer edge,
    to the inner edge, share of the way elbow -> tip) in two runs: elbow -> knee and knee -> tip."""
    at = crown["picture_to_mm"]
    h, r = [at(q) for q in SL.HORN], [at(q) for q in SL.RIDGE]
    out_low, out_up = _spline(h[H_SOFT:H_KNEE + 1]), _spline(h[H_KNEE:H_TIP + 1])
    inner = _spline(h[H_TIP_IN:H_ELBOW_IN + 1])
    edge_out = _stretch([h[H_ELBOW]] + out_low + out_up[1:], 0.5, 4)
    edge_in = _stretch(inner[::-1], 0.5, 4)
    elbow = _on(h[H_ELBOW], h[H_ELBOW_IN], r[R_ELBOW])
    ridge = _spline([elbow] + r[:R_ELBOW][::-1], 16)
    k = 16 * (R_ELBOW - R_KNEE)
    past = max(math.dist(q, r[0]) for q in h[H_TIP:H_TIP_IN + 1]) + 0.5                          # the roof reaches past the pointed tip
    ridge_low, ridge_up = ridge[:k + 1], _stretch(ridge[k:], 0, past)[1:]
    a_elbow = math.atan2(h[H_ELBOW_IN][1] - h[H_ELBOW][1], h[H_ELBOW_IN][0] - h[H_ELBOW][0])
    knee = r[R_KNEE]
    a_knee = math.atan2(knee[1] - h[H_KNEE][1], knee[0] - h[H_KNEE][0])
    a_tip = math.atan2(ridge_up[-1][1] - ridge_up[-2][1], ridge_up[-1][0] - ridge_up[-2][0]) - math.pi / 2
    l_low, l_up = (sum(math.dist(a, b) for a, b in zip(q, q[1:])) for q in (ridge_low, ridge_up))
    tk = l_low / (l_low + l_up)

    def station(o, a, t):
        u = (math.cos(a), math.sin(a))
        return o, u, -_reach(o, u, edge_out), _reach(o, u, edge_in), t

    low = [station(_along(ridge_low, x), _mix(a_elbow, a_knee, x), tk * x) for x in (i / (N_LOW - 1) for i in range(N_LOW))]
    up = [station(_along(ridge_up, x), _mix(a_knee, a_tip, x), _mix(tk, 1, x)) for x in (i / (N_UP - 1) for i in range(N_UP))]
    curves = [("line", [h[-1], h[0], h[H_ELBOW], h[H_SOFT]]), ("spline", h[H_SOFT:H_KNEE + 1]), ("spline", h[H_KNEE:H_TIP + 1]), ("line", h[H_TIP:H_TIP_IN + 1]),
              ("spline", h[H_TIP_IN:H_ELBOW_IN + 1]), ("line", h[H_ELBOW_IN:])]
    return {"h": h, "r": r, "elbow": elbow, "curves": curves, "low": low, "up": up, "tk": tk}


def _level(v, tk, t):
    """Height along the horn: smooth curve through v[0] at the elbow (t = 0), v[1] at the knee (t = tk), v[2] at the tip (t = 1)."""
    return v[0] * (t - tk) * (t - 1) / tk + v[1] * t * (t - 1) / (tk * (tk - 1)) + v[2] * t * (t - tk) / (1 - tk)


def _lean(st, tk, zu, z_low, flank):
    """Upright section of the space under one flank: the flank's line runs from beyond the horn's edge up through the ridge and on past
    the other edge.  The horn is what the spaces under the outer and under the inner flank have in common."""
    o, u, a, b, t = st
    ze, zr = zu + _level(EDGE if flank == "outer" else EDGE_IN, tk, t), zu + _level(RIDGE, tk, t)
    w, other = (a, b) if flank == "outer" else (b, a)
    k = (zr - ze) / w
    p, c = min(1.0, (ze - z_low - 0.4) / k), other + 1.6             # 1.6: the two bodies must not share a side wall
    pts = [(-w - p, z_low), (c, z_low), (c, zr + k * c), (-w - p, ze - k * p)]
    return o, u, pts if flank == "outer" else [(-x, z) for x, z in pts][::-1]


def _flip(sec, cx):
    """Section mirrored to the other horn."""
    (x, y), (ux, uy), pts = sec
    return (2 * cx - x, y), (ux, -uy), [(-a, z) for a, z in pts][::-1]


def _plane(a, b, c):
    """Height function of the plane through three points (x, y, z)."""
    v, w = [b[i] - a[i] for i in range(3)], [c[i] - a[i] for i in range(3)]
    nz = v[0] * w[1] - v[1] * w[0]
    gx, gy = (v[2] * w[1] - v[1] * w[2]) / nz, (v[0] * w[2] - v[2] * w[0]) / nz
    return lambda q: a[2] + gx * (q[0] - a[0]) + gy * (q[1] - a[1])


def _horn(s, crown, plan, side, body, hidden):
    """One horn with its arm: a block with the traced outline, cut to a roof.  In the roof two flank surfaces meet in the ridge: the outer
    one has a crease at the knee, the inner one runs through smoothly, as in the image; the arm has two plane flanks and meets the horn in
    the mitre of the elbow."""
    zu, cx = crown["under_z"], crown["cx"]
    zl = zu - 0.5
    m = (lambda q: q) if side == "left" else (lambda q: _flip(q, cx))
    flip = (lambda pts: pts) if side == "left" else (lambda pts: [(2 * cx - x, y) for x, y in pts])
    h, elbow, tk = plan["h"], plan["elbow"], plan["tk"]
    # ---- block, with the chamfer round its underside: one point on every edge there (straight pieces: the middle, curves: a traced point).
    # The chamfer comes first: on the finished horn, next to the curved flanks, SolidCraft refuses it for some parameters
    _extrude(s, f"crown_horn_outline_{side}", body, [(k, flip(q)) for k, q in plan["curves"]], (zu, zu + 9))
    spots = []
    for kind, q in plan["curves"]:
        spots += [q[len(q) // 2]] if kind == "spline" else [_pt(a, b, 0.5) for a, b in zip(q, q[1:])]
    s.bodies[body] = {"kind": "part", "bbox": [[0, 0, 0], [0, 0, 0]]}
    s.chamfer(f"crown_horn_foot_{side}", body, [(*q, zu) for q in flip(spots)], crown["foot"])
    # ---- roof: the space under the outer flank and under the inner flank
    roof = body + "_roof"
    under = lambda st, flank: m(_lean(st, tk, zu, zl, flank))                        # noqa: E731
    hidden += _loft(s, f"crown_horn_low_{side}", roof, [under(q, "outer") for q in plan["low"]])
    hidden += _loft(s, f"crown_horn_up_{side}", roof, [under(q, "outer") for q in plan["up"]], op="join")
    # the inner body is larger at the bottom and at both ends: faces that lie in each other confuse the intersection
    inner = [_lean(q, tk, zu, zl - 0.3, "inner") for q in plan["low"] + plan["up"][1:]]
    ahead = lambda sec, x: ((sec[0][0] - sec[1][1] * x, sec[0][1] + sec[1][0] * x), sec[1], sec[2])      # noqa: E731  same section, moved toward the tip
    inner = [ahead(inner[0], -0.6)] + inner + [ahead(inner[-1], 0.6)]
    hidden += _loft(s, f"crown_horn_inside_{side}", body + "_in", [m(q) for q in inner])
    _combine(s, f"crown_horn_ridge_{side}", roof, [body + "_in"], "intersect")
    # ---- arm: the lower flank is the plane through its lower edge and the elbow's ridge point; the ridge runs on it toward the chevron
    o, u, a, b, _ = plan["low"][0]
    z_edge, z_top = zu + EDGE[0], zu + RIDGE[0]
    lower = _plane((*h[H_ELBOW], z_edge), (*h[0], zu + ARM_END), (*elbow, z_top))
    end = _meet(elbow, _unit(elbow, plan["r"][-1]), h[0], _unit(h[0], h[-1]))
    upper = _plane((*elbow, z_top), (*end, lower(end)), (*h[H_ELBOW_IN], zu + EDGE_IN[0]))
    parts = []
    for q, v, x0, x1 in ((o, u, -a - 1.0, b + 1.0), (end, _unit(h[0], h[-1]), -math.dist(end, h[0]) - 1.0, math.dist(end, h[-1]) + 1.0)):
        on = lambda x: (q[0] + v[0] * x, q[1] + v[1] * x)                             # noqa: E731, B023
        parts.append(m((q, v, [(x0, zl), (x1, zl), (x1, upper(on(x1))), (0.0, lower(q)), (x0, lower(on(x0)))])))
    hidden += _loft(s, f"crown_arm_{side}", roof, parts, op="join")
    _combine(s, f"crown_horn_{side}", body, [roof], "intersect")


def _contour(s, crown, plan):
    """Groove in the frame's face along the lower edge of both horns, so they stand clear of the frame like in the image.  It is cut
    twice as wide, centred on the edge, before the horns join the frame: they fill the other half."""
    h, cx, zt = plan["h"], crown["cx"], crown["frame_top_z"]
    u = _unit(h[H_ELBOW], h[H_ELBOW + 1])
    path = [(h[H_ELBOW + 1][0] + 2 * u[0], h[H_ELBOW + 1][1] + 2 * u[1]), h[H_ELBOW], h[0]]            # it runs out through the frame's upper edge
    slope = math.degrees(math.atan((CONTOUR_TOP - CONTOUR_FLOOR) / CONTOUR_DEEP))
    _extrude(s, "crown_lines_under_horns", CROWN, [("poly", _band(q, 2 * CONTOUR_FLOOR)) for q in (path, [(2 * cx - x, y) for x, y in path])],
             (zt - CONTOUR_DEEP, zt + 0.1), op="cut", taper=slope)


def _facet(s, feat, body, a, b, c):
    """Cut everything above the plane through the points a, b, c (x, y, z) off the body."""
    v, w = [b[i] - a[i] for i in range(3)], [c[i] - a[i] for i in range(3)]
    n = [v[1] * w[2] - v[2] * w[1], v[2] * w[0] - v[0] * w[2], v[0] * w[1] - v[1] * w[0]]
    if n[2] < 0:
        n = [-t for t in n]
    ln, lv = math.sqrt(sum(t * t for t in n)), math.sqrt(sum(t * t for t in v))
    n, x = [t / ln for t in n], [t / lv for t in v]
    y = [n[1] * x[2] - n[2] * x[1], n[2] * x[0] - n[0] * x[2], n[0] * x[1] - n[1] * x[0]]
    s._feat(feat)
    _sketch(s, "sk_" + feat, a, (x, y), [("poly", [(-40, -40), (40, -40), (40, 40), (-40, 40)])])
    s.add("solid.extrude", sketch="sk_" + feat, distance=12, name=feat, operation="cut", targets=[body])


def _chevron_planes(crown):
    """The three planes of the right wing, each as three points (x, y, z): big facet, band along the upper edge, band along the lower edge."""
    zu, cx = crown["under_z"], crown["cx"]
    right = [q for q in crown["chevron"] if q[0] > cx + 1e-6]
    tip, notch = sorted((q for q in crown["chevron"] if abs(q[0] - cx) < 1e-6), key=lambda q: q[1])
    w_up, w_low = sorted(right, key=lambda q: -q[1])                 # the two ends of the blunt wing tip: on the upper / lower edge
    top = (cx, notch[1] - CHEV_UPPER[0])
    big = lambda q: zu + CHEV_RIDGE - CHEV_OUT * (q[0] - cx) - CHEV_DOWN * (top[1] - q[1])          # noqa: E731
    on = lambda q: (*q, big(q))                                                                     # noqa: E731
    v = _unit(w_up, w_low)
    foot, up_w, low_w = (cx, tip[1] + CHEV_LOWER[0]), (w_up[0] + v[0] * CHEV_UPPER[1], w_up[1] + v[1] * CHEV_UPPER[1]), (w_low[0] - v[0] * CHEV_LOWER[1], w_low[1] - v[1] * CHEV_LOWER[1])
    return (tip, w_low, w_up, notch), {"big": (on(top), on(foot), on(w_low)), "upper": (on(top), on(up_w), (*notch, big(top) - CHEV_UPPER[2])),
                                       "lower": (on(foot), on(low_w), (*tip, big(foot) - CHEV_LOWER[2]))}


def _chevron(s, crown, body):
    """The V: per wing one big facet falling from the middle ridge to the wing tip, a light band along the upper edge and a steep narrow
    one along the lower edge."""
    zu, cx = crown["under_z"], crown["cx"]
    outline, planes = _chevron_planes(crown)
    for side, m in (("right", lambda q: q), ("left", lambda q: (2 * cx - q[0], *q[1:]))):
        half = body if side == "right" else body + "_left"
        _extrude(s, f"crown_v_{side}", half, [("poly", [m(q) for q in outline])], (zu, zu + CHEV_RIDGE + 1))
        for name, pts in planes.items():
            _facet(s, f"crown_v_{name}_{side}", half, *(m(q) for q in pts))
    _combine(s, "crown_v", body, [body + "_left"])
    s.bodies[body] = {"kind": "part", "bbox": [[0, 0, 0], [0, 0, 0]]}
    tip = sorted((q for q in crown["chevron"] if q[0] > cx + 1e-6), key=lambda q: -q[1])[:2]                  # the narrow wing tip leaves less room
    s.chamfer("crown_v_foot", body, _middles(crown["chevron"], zu), min(crown["foot"], 0.46 * math.dist(*tip)))


def _combine(s, feat, body, tools, op="join"):
    s._feat(feat)
    s.add("solid.combine", target=body, tools=tools, operation=op, name=feat)


def _band(path, w, cut=False):
    """Outline of a line of width w along an open path: ends square, corners mitred.  cut: where the path turns back sharply the outer
    corner is cut off, so the sloping walls of the groove make no long spike there."""
    sides = ([], [])
    for i, q in enumerate(path):
        u = _unit(path[i - 1], q) if i else None
        v = _unit(q, path[i + 1]) if i + 1 < len(path) else None
        u, v = u or v, v or u
        m = (-(u[1] + v[1]), u[0] + v[0])
        k = w / (m[0] * -u[1] + m[1] * u[0]) / 2
        turn = u[0] * v[1] - u[1] * v[0]                             # > 0 = to the left, so the right side is the outer one
        for j, g in ((0, 1), (1, -1)):
            if cut and u[0] * v[0] + u[1] * v[1] < -0.5 and turn * g < 0:
                sides[j].extend((q[0] - g * t[1] * w / 2 + e * t[0] * w / 2, q[1] + g * t[0] * w / 2 + e * t[1] * w / 2) for t, e in ((u, 1), (v, -1)))
            else:
                sides[j].append((q[0] + g * m[0] * k, q[1] + g * m[1] * k))
    return sides[0] + sides[1][::-1]


def _short(path, first=False, last=False):
    """Path that stops just before the middle of the line it runs into, so its end does not stick out on that line's far side (45 degrees)."""
    c = (LINE_TOP - LINE_FLOOR) / 2 - 0.2 * LINE_TOP
    q = list(path)
    if first:
        u = _unit(q[0], q[1]); q[0] = (q[0][0] + u[0] * c, q[0][1] + u[1] * c)
    if last:
        u = _unit(q[-1], q[-2]); q[-1] = (q[-1][0] + u[0] * c, q[-1][1] + u[1] * c)
    return q


def _frame_lines(crown):
    """Engraved lines of the frame, traced from the image and tied to the frame's own corners: (name, depth, open paths); the paths of one
    group do not cross each other.  All slanted pieces run at 45 degrees."""
    cx, op, fr = crown["cx"], crown["opening"], crown["frame"]
    left = [q for q in fr if q[0] < cx - 1e-6]                                  # C chin, L lower corner, S step, B / A upper corner
    y_top, y_bot = max(y for _, y in fr), sorted(y for _, y in left)[0]
    fx = min(x for x, _ in left)
    b_y, s_y = max(y for x, y in left if x < fx + 1e-6), min(y for x, y in left if x < fx + 1e-6)
    a_x = min(x for x, y in left if y > y_top - 1e-6)
    low = min((q for q in left if q[1] < y_bot + 1e-6), key=lambda q: q[0])
    xa, xb = op["x0"] - 1.45, fx + 1.25                                         # the two upright lines of the cheek
    # upper corner: line from the bevel's inner edge toward the opening's corner; and the long one that starts at the cheek's corner
    e0 = (a_x - 0.25, y_top - 0.95)
    e = [e0, (e0[0] + 3.1, e0[1] - 3.1)]
    a0 = (fx + 0.5, b_y - 0.2)
    ya = a0[1] - (xa - a0[0])
    yb = s_y + 4.3                                                              # where the slanted line leaves the short upright one
    loop = _short([a0, (xa, ya), (xa, yb - (xa - xb)), (xb, yb)], last=True)
    # short upright line, slanted across the cheek, down the side and out through the lower corner
    yc = yb - 1.72
    k = low[0] + low[1] + 2.64                                                  # x + y along the lower corner's line
    side = [(xb, yb + 3.1), (xb, yc), (xa, yc - (xa - xb)), (xa, k - xa), (k - y_bot + 0.6, y_bot - 0.6)]
    d0 = (xb - 0.15, yc - 1.6)
    step = _short([d0, (xa, d0[1] - (xa - d0[0]))], last=True)
    # chin: the line above it dips to the diamond's lower corner; the hooked one makes its upper corner
    yf, yt, yl = op["y0"] - 1.46, op["y0"] - 1.0, y_bot - 0.5
    f = _short([(k - yf, yf), (cx - (yf - yl), yf), (cx, yl)], first=True)
    yv, yg = y_bot + 1.2, op["y0"] - 2.8
    g = [(cx - 9.4, yg), (cx - (yt - yv) - (yg - yv), yg), (cx - (yt - yv), yv), (cx, yt)]
    hook = _short([(cx - 6.1, yg), (cx - 5.0, yg - 1.1), (cx - 6.0, yg - 1.1)], first=True)       # slanted stroke that turns back into a short foot
    m = lambda path: [(2 * cx - x, y) for x, y in path]                         # noqa: E731
    both = lambda *paths: [q for path in paths for q in (path, m(path))]        # noqa: E731
    return [("cheeks", LINE_DEEP, both(loop, step, e)), ("sides", LINE_DEEP, both(side)), ("chin", LINE_DEEP, [f + m(f)[::-1][1:]]),
            ("diamond", LINE_DEEP, [g + m(g)[::-1][1:]]), ("hooks", HOOK_DEEP, both(hook))]


def _engrave(s, crown):
    """The lines are cut as grooves with sloping walls: they catch the light like in the image and print cleanly."""
    zt, over = crown["frame_top_z"], 0.1
    t = math.degrees(math.atan((LINE_TOP - LINE_FLOOR) / 2 / LINE_DEEP))
    for name, deep, paths in _frame_lines(crown):
        _extrude(s, "crown_lines_" + name, CROWN, [("poly", _band(q, LINE_FLOOR, cut=name == "hooks")) for q in paths], (zt - deep, zt + over), op="cut", taper=t)


def _middles(poly, z):
    return [((a[0] + b[0]) / 2, (a[1] + b[1]) / 2, z) for a, b in zip(poly, poly[1:] + poly[:1])]


def _crown(s, layout):
    crown = layout["crown"]
    zu, zt, op = crown["under_z"], crown["frame_top_z"], crown["opening"]
    # ---- frame plate with its bevels
    s.poly_z("crown_frame", CROWN, crown["frame"], (zu, zt), kind="part", holes=[op])
    s.chamfer("crown_frame_bevel", CROWN, _middles(crown["frame"], zt), BEVEL_OUT)
    s.chamfer("crown_opening_bevel", CROWN, ((op["x0"] + op["x1"]) / 2, op["y0"], zt), BEVEL_IN)
    s.chamfer("crown_frame_foot", CROWN, _middles(crown["frame"], zu) + [((op["x0"] + op["x1"]) / 2, op["y0"], zu)], crown["foot"])
    # ---- horns and chevron, each a body of its own first
    plan, hidden = _horn_plan(crown), []
    _contour(s, crown, plan)
    for side in ("left", "right"):
        _horn(s, crown, plan, side, f"horn_{side}", hidden)
    _chevron(s, crown, "chevron")
    _combine(s, "crown_all", CROWN, ["horn_left", "horn_right", "chevron"])
    for n in ("horn_left", "horn_right", "chevron"):                 # used up by the join
        del s.bodies[n]
    _engrave(s, crown)
    s.boxes_z("crown_rib_grooves", CROWN, crown["rib_grooves"], (zu - 1, crown["rib_groove_top_z"]), op="cut")
    xs, ys = [x for x, _ in crown["outer"]], [y for _, y in crown["outer"]]
    s.bodies[CROWN]["bbox"] = [[min(xs), min(ys), zu], [max(xs), max(ys), zu + CHEV_RIDGE]]
    s.add("browser.visibility", visible=False, items=hidden)
    s.look(CROWN, GOLD)


# =====================================================================================================================
# button rings, side brackets, light strips
# =====================================================================================================================
RING_BEVEL = (0.3, 0.15)    # top edges of the rings: outside, inside; leaves 0.75 on the print bed (they print upside down)
SIDE_BEVEL = 0.3            # visible top edges of the gold brackets; leaves 0.8 = two nozzle lines on the print bed (they print upside down)
STRIP_BEVEL = 0.25          # visible top edges of the green strips
STRIP_FOOT = 0.2            # chamfer round the underside of the green strips: room for a swollen first layer in the 0.2 wide gap; leaves 0.8 on the bed


def _rings(s, layout):
    """Each ring: a flat band on top of the face, and a narrower foot under it that stands in the recess."""
    for q in layout["rings"]:
        name, z0, zf, z1 = f"gold_ring_{q['name']}", q["under_z"], q["face_z"], q["top_z"]
        s.rr_z(name + "_band", name, q["outer"], (zf, z1), kind="part", hole=q["inner"])
        s.rr_z(name + "_foot", name, q["outer"], (z0, zf + 0.1), kind="part", hole=q["foot_inner"])
        rim = lambda r, z: ((r["x0"] + r["x1"]) / 2, r["y0"], z)      # noqa: E731
        s.chamfer(name + "_bevel_out", name, rim(q["outer"], z1), RING_BEVEL[0])
        s.chamfer(name + "_bevel_in", name, rim(q["inner"], z1), RING_BEVEL[1])
        s.boxes_z(name + "_notches", name, q["notches"], (z0 - 1, zf), op="cut")
        s.look(name, GOLD)


def _shift(path, w):
    """Open path moved sideways by w (positive = to the left of its direction), corners mitred."""
    n = len(path)
    out = []
    for i, q in enumerate(path):
        u = _unit(path[i - 1], q) if i else _unit(q, path[1])
        v = _unit(q, path[i + 1]) if i + 1 < n else u
        m = (-(u[1] + v[1]), u[0] + v[0])
        k = w / (m[0] * -u[1] + m[1] * u[0])
        out.append((q[0] + m[0] * k, q[1] + m[1] * k))
    return out


def _bevel_path(s, feat, body, path, free, z, b):
    """45 degree bevel along an open run of top edges: cuts a widening strip that lies beside the edges, on the `free` side (1 = left of
    the path, -1 = right).  The bevel runs out at both ends of the path.  (solid.chamfer refuses some of these short corners.)"""
    long = _stretch(path, 1.0, 1.0)
    _extrude(s, feat, body, [("poly", long + _shift(long, 1.2 * free)[::-1])], (z - b, z + 0.1), op="cut", taper=45)


def _runs(poly, other):
    """The outline of poly without the pieces where it meets `other`: open paths, in the outline's direction."""
    n = len(poly)
    joint = [SL.poly_gap([_pt(poly[i], poly[(i + 1) % n], 0.5)] * 3, other) < 0.15 for i in range(n)]
    out = []
    for i in range(n):
        if joint[i] and not joint[(i + 1) % n]:
            k, path = i + 1, [poly[(i + 1) % n]]
            while not joint[k % n]:
                path.append(poly[(k + 1) % n])
                k += 1
            out.append(path)
    return out


def _sides(s, layout):
    for side, q in layout["side"].items():
        for name, color, poly, other, z1, b in ((f"gold_side_{side}", GOLD, q["gold"], q["green"], q["gold_top_z"], SIDE_BEVEL),
                                                (f"green_side_{side}", GREEN, q["green"], q["gold"], q["green_top_z"], STRIP_BEVEL)):
            z0 = q["floor_z"]
            if color == GREEN:                                                # lowest slice: from a smaller outline out to the full one
                _extrude(s, name + "_foot", name, [("poly", SL.offset(poly, -STRIP_FOOT))], (z0, z0 + STRIP_FOOT), taper=45)
                xs, ys = [x for x, _ in poly], [y for _, y in poly]
                s.bodies[name] = {"kind": "part", "bbox": [[min(xs), min(ys), z0], [max(xs), max(ys), z0 + STRIP_FOOT]]}
                z0 += STRIP_FOOT
            s.poly_z(name + "_body", name, poly, (z0, z1), kind="part")
            for i, path in enumerate(_runs(poly, other)):                     # counter-clockwise outline: the free side is on the right
                _bevel_path(s, f"{name}_bevel_{i + 1}", name, path, -1, z1, b)
            s.look(name, color)
        s.poly_z(f"gold_side_{side}_bar", f"gold_side_{side}", q["gold_bar"], (q["bar_z0"], q["floor_z"] + 0.4), kind="part")


def _labels(s, layout, shell):
    """Talk / Save / Next: gold letters that fill an engraving of exactly their own shape in the front shell.  One body in twelve pieces."""
    name, rows = "gold_labels", layout["labels"]
    gaps = {q["text"]: LETTER_GAP * (len(q["text"]) - 1) for q in rows}
    size = min(min(q["max_h"] for q in rows) / (FONT_Y[1] - FONT_Y[0]), *((q["max_w"] - gaps[q["text"]]) / (FONT_X[q["text"]][1] - FONT_X[q["text"]][0]) for q in rows))
    y = sum(q["cy"] for q in rows) / len(rows) - size * (FONT_Y[0] + FONT_Y[1]) / 2                    # one baseline for all
    z0, z1 = rows[0]["z_floor"], rows[0]["z_face"]
    s._feat(name + "_letters")
    sk = "sk_" + name
    s.timeline.insert(len(s.timeline) - 1, sk)
    s.add("sketch.create", plane={"origin": [0, 0, z0], "x_dir": UP[0], "y_dir": UP[1]}, name=sk)
    box = []
    for q in rows:
        a, b = (size * v for v in FONT_X[q["text"]])
        x = q["cx"] - (a + b + gaps[q["text"]]) / 2
        s.add("sketch.text", text=q["text"], at=[round(x, 6), round(y, 6)], height=round(size, 6), font=FONT, letter_spacing=LETTER_GAP)
        box += [x + a, x + b + gaps[q["text"]]]
    s.add("sketch.finish")
    s.add("solid.extrude", sketch=sk, distance=round(z1 - z0, 7), operation="new", body_name=name, name=name + "_letters")
    n = sum(len(q["text"]) for q in rows)
    _combine(s, name + "_one_body", name, [f"{name} ({i})" for i in range(2, n + 1)])
    s.bodies[name] = {"kind": "part", "bbox": [[min(box), y + size * FONT_Y[0], z0], [max(box), y + size * FONT_Y[1], z1]]}
    s._feat(name + "_engraving")
    s.add("solid.combine", target=shell, tools=[name], operation="cut", keep_tools=True, name=name + "_engraving")
    s.look(name, GOLD)


def build_front_parts(s, p, d, layout):
    _crown(s, layout)
    _rings(s, layout)
    _sides(s, layout)
    _labels(s, layout, "front_shell")
