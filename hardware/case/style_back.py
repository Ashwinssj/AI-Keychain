"""Back artwork: the "timeline tree" with the horned figure on its throne, as gold and green inlays in the back face.

    build_back_art(s, p, d, layout)     adds the bodies gold_back_art and green_back_art and cuts the same shapes out of back_shell
    shapes(p, d, layout)                the finished 2D shapes (for work/style_back/check2d.py)

HOW IT WORKS
    1. design() lists simple overlapping pieces: strokes (lines with mitred corners), discs with holes (ring nodes), dots and
       polygons.  Every line of the picture has its line here; they were traced in work/style_back/trace.py.
    2. union() joins the pieces of one colour to clean outlines made of straight lines and true arcs.
    3. build_back_art() draws these outlines as sketches: per colour one sketch for the first piece (makes the body) and one for
       all others (joined to it), then both bodies are cut out of the back shell (the tools are kept as inlays).

COORDINATES in this file: u to the right AS SEEN FROM THE BACK, measured from the mirror line (u = cx - X), v = Y.  mm."""
import math
import style_layout as SL

GOLD, GREEN = "#d4af4a", "#2ee67a"

# ---- line widths and nodes
W_BOLD = 0.95           # gold branches (not 1.0: as wide as the open middle of a ring node, which the CAD kernel cannot subtract)
W_GREEN = 0.7           # green lines
W_THIN = 0.7            # thin twigs and roots, gold or green
W_FIG = 0.75            # lines of the figure and its throne
RING_BOLD = (1.3, 0.5)      # ring node of a bold gold line: outer radius, radius of the open middle
RING_THIN = (1.2, 0.5)      # ring node of a green or a thin gold line
DOT = 0.85              # radius of a filled node
# ---- free black strips
GAP = 0.65              # between two lines
LAND = 0.6              # between a line and the grille or the round ends of the BOOT slot
RIM = 0.35              # between the bevel of the RESET / LED hole and the ring node round it (the hole is a bevel wider than that inside)
END = 0.8               # between the bevel of the BOOT slot and the lines that run into it
# ---- figure
FIG_W = 20.0            # width of the throne's foot
FIG_H = 24.9            # height of the throne, foot to peak
ROOT_H = 9.2            # room for the roots below it, down to the edge of the art area

S2 = math.sqrt(2)


# =====================================================================================================================
# 1. small 2D kit: strokes and the union of polygons and discs with true arcs
# =====================================================================================================================
def _unit(a, b):
    x, y = b[0] - a[0], b[1] - a[1]
    n = math.hypot(x, y)
    return x / n, y / n


def _meet(p, u, q, v):
    """Crossing point of the lines p + t u and q + s v."""
    det = u[0] * v[1] - u[1] * v[0]
    t = ((q[0] - p[0]) * v[1] - (q[1] - p[1]) * v[0]) / det
    return p[0] + u[0] * t, p[1] + u[1] * t


def stroke(pts, w, cut0=None, cut1=None, limit=2.7):
    """Outline (counter-clockwise polygon) of a line of width w with mitred corners.  cut0 / cut1: direction of the edge at the start /
    end when it is not square to the line.  A corner sharper than limit (tip distance / half width) is cut off square there."""
    h = w / 2
    dirs = [_unit(a, b) for a, b in zip(pts, pts[1:])]
    sides = []
    for sg in (-1, 1):                                                   # right side, left side
        nrm = [(-sg * e[1], sg * e[0]) for e in dirs]                    # points away from the line on that side
        off = lambda i, k: (pts[i][0] + nrm[k][0] * h, pts[i][1] + nrm[k][1] * h)            # noqa: E731
        q = [_meet(off(0, 0), dirs[0], pts[0], cut0) if cut0 else off(0, 0)]
        for i in range(1, len(pts) - 1):
            e, f = dirs[i - 1], dirs[i]
            cr = e[0] * f[1] - e[1] * f[0]
            if abs(cr) < 1e-9:
                continue
            m = _meet(off(i, i - 1), e, off(i, i), f)
            far = math.hypot(m[0] - pts[i][0], m[1] - pts[i][1]) / h
            if cr * sg < 0 and far > limit:                              # outside of a sharp corner: cut it off
                b = _unit(pts[i], m)
                c = (pts[i][0] + b[0] * h * limit, pts[i][1] + b[1] * h * limit)
                x = (-b[1], b[0])
                q += [_meet(off(i, i - 1), e, c, x), _meet(off(i, i), f, c, x)]
            else:
                q.append(m)
        k = len(dirs) - 1
        q.append(_meet(off(k + 1, k), dirs[k], pts[-1], cut1) if cut1 else off(k + 1, k))
        sides.append(q)
    return SL.ccw(sides[0] + sides[1][::-1])


class _Shape:
    """A polygon (counter-clockwise points) or a disc (centre, radius)."""

    def __init__(self, poly=None, disc=None):
        self.poly, self.disc = poly, disc
        if poly:
            self.box = SL.bbox(poly)
        else:
            x, y, r = disc
            self.box = (x - r, y - r, x + r, y + r)

    def holds(self, q):
        if self.disc:
            return math.hypot(q[0] - self.disc[0], q[1] - self.disc[1]) < self.disc[2]
        return SL.inside(q, self.poly)


def _split(a, b, cuts_a, cuts_b):
    """Crossing points of the outlines of shapes a and b; each is noted on both, as the same pair of numbers."""
    def lines(s):
        return list(enumerate(zip(s.poly, s.poly[1:] + s.poly[:1])))

    if a.disc and b.disc:
        (x0, y0, r0), (x1, y1, r1) = a.disc, b.disc
        dd = math.hypot(x1 - x0, y1 - y0)
        if not abs(r0 - r1) < dd < r0 + r1:
            return
        t = (dd * dd + r0 * r0 - r1 * r1) / (2 * dd)
        h = math.sqrt(r0 * r0 - t * t)
        ex, ey = (x1 - x0) / dd, (y1 - y0) / dd
        for sg in (-1, 1):
            q = (x0 + ex * t - sg * ey * h, y0 + ey * t + sg * ex * h)
            cuts_a.append((0, math.atan2(q[1] - y0, q[0] - x0) % (2 * math.pi), q))
            cuts_b.append((0, math.atan2(q[1] - y1, q[0] - x1) % (2 * math.pi), q))
    elif b.disc:
        x, y, r = b.disc
        for i, (p, q) in lines(a):
            dx, dy, fx, fy = q[0] - p[0], q[1] - p[1], p[0] - x, p[1] - y
            A, B, C = dx * dx + dy * dy, fx * dx + fy * dy, fx * fx + fy * fy - r * r
            root = B * B - A * C
            if root <= 0:
                continue
            for sg in (-1, 1):
                t = (-B + sg * math.sqrt(root)) / A
                if 0 < t < 1:
                    m = (p[0] + dx * t, p[1] + dy * t)
                    cuts_a.append((i, t, m))
                    cuts_b.append((0, math.atan2(m[1] - y, m[0] - x) % (2 * math.pi), m))
    elif a.disc:
        _split(b, a, cuts_b, cuts_a)
    else:
        for i, (p, q) in lines(a):
            for j, (r, s) in lines(b):
                dx, dy, ex, ey = q[0] - p[0], q[1] - p[1], s[0] - r[0], s[1] - r[1]
                det = dx * ey - dy * ex
                if abs(det) < 1e-12:
                    continue
                t = ((r[0] - p[0]) * ey - (r[1] - p[1]) * ex) / det
                w = ((r[0] - p[0]) * dy - (r[1] - p[1]) * dx) / det
                if 0 < t < 1 and 0 < w < 1:
                    m = (p[0] + dx * t, p[1] + dy * t)
                    cuts_a.append((i, t, m))
                    cuts_b.append((j, w, m))


def union(shapes):
    """Joined outlines of overlapping shapes (no two edges may lie on one line).  Returns loops: ("circle", x, y, r) or a list of
    segments ("line", start, end) / ("arc", start, middle, end, (x, y, r)); outside loops run counter-clockwise, holes clockwise."""
    cuts = [[] for _ in shapes]
    for i, a in enumerate(shapes):
        for j in range(i + 1, len(shapes)):
            b = shapes[j]
            if a.box[0] < b.box[2] and b.box[0] < a.box[2] and a.box[1] < b.box[3] and b.box[1] < a.box[3]:
                _split(a, b, cuts[i], cuts[j])
    loops, open_ = [], {}
    for i, a in enumerate(shapes):
        near = [b for j, b in enumerate(shapes) if j != i and a.box[0] < b.box[2] and b.box[0] < a.box[2] and a.box[1] < b.box[3] and b.box[1] < a.box[3]]
        pieces = []
        if a.disc:
            x, y, r = a.disc
            cs = sorted(cuts[i], key=lambda c: c[1])
            if not cs:
                if not any(b.holds((x + r, y)) for b in near):
                    loops.append(("circle", x, y, r))
                continue
            for (_, t0, q0), (_, t1, q1) in zip(cs, cs[1:] + cs[:1]):
                t1 += 2 * math.pi if t1 <= t0 else 0
                m = (x + r * math.cos((t0 + t1) / 2), y + r * math.sin((t0 + t1) / 2))
                pieces.append(("arc", q0, m, q1, a.disc))
        else:
            for k, (p, q) in enumerate(zip(a.poly, a.poly[1:] + a.poly[:1])):
                on = [p] + [c[2] for c in sorted((c for c in cuts[i] if c[0] == k), key=lambda c: c[1])] + [q]
                pieces += [("line", s, e) for s, e in zip(on, on[1:])]
        for g in pieces:
            m = g[2] if g[0] == "arc" else ((g[1][0] + g[2][0]) / 2, (g[1][1] + g[2][1]) / 2)
            if not any(b.holds(m) for b in near):
                if g[1] in open_:
                    raise ValueError(f"back artwork: two outlines start at {g[1]}")
                open_[g[1]] = g
    while open_:
        _, g = open_.popitem()
        loop = [g]
        while g[-2 if g[0] == "arc" else -1] != loop[0][1]:
            end = g[-2 if g[0] == "arc" else -1]
            if end not in open_:
                raise ValueError(f"back artwork: outline is open at {end}")
            g = open_.pop(end)
            loop.append(g)
        out = []                                                          # one line for two that run on straight
        for g in loop:
            if out and g[0] == out[-1][0] == "line":
                (a, b), c = out[-1][1:3], g[2]
                if abs((b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0])) < 1e-9:
                    out[-1] = ("line", a, c)
                    continue
            out.append(g)
        loops.append(out)
    return loops


def flatten(loop, tol=0.004):
    """The loop as a plain polygon (arcs as short chords, tol = largest error)."""
    def arc(x, y, r, t0, t1):
        n = max(2, math.ceil(abs(t1 - t0) / (2 * math.acos(1 - tol / r))))
        return [(x + r * math.cos(t0 + (t1 - t0) * i / n), y + r * math.sin(t0 + (t1 - t0) * i / n)) for i in range(n)]

    if loop[0] == "circle":
        return arc(*loop[1:], 0, 2 * math.pi)
    out = []
    for g in loop:
        if g[0] == "line":
            out.append(g[1])
        else:
            _, a, _, b, (x, y, r) = g
            t0, t1 = math.atan2(a[1] - y, a[0] - x), math.atan2(b[1] - y, b[0] - x)
            out += arc(x, y, r, t0, t1 + (2 * math.pi if t1 <= t0 else 0))
    return out


def loop_box(loop):
    """Exact (u0, v0, u1, v1) of a loop (the chords of flatten() stay a hair inside the round ends)."""
    if loop[0] == "circle":
        _, x, y, r = loop
        return (x - r, y - r, x + r, y + r)
    pts = []
    for g in loop:
        pts += [g[1], g[2] if g[0] == "line" else g[3]]
        if g[0] == "arc":
            _, a, _, b, (x, y, r) = g
            t0, t1 = math.atan2(a[1] - y, a[0] - x), math.atan2(b[1] - y, b[0] - x)
            t1 += 2 * math.pi if t1 <= t0 else 0
            pts += [(x + r * math.cos(k * math.pi / 2), y + r * math.sin(k * math.pi / 2)) for k in range(-2, 7) if t0 < k * math.pi / 2 < t1]
    return (min(q[0] for q in pts), min(q[1] for q in pts), max(q[0] for q in pts), max(q[1] for q in pts))


def loop_area(loop):
    """Exact area inside the loop: positive for an outside, negative for a hole."""
    if loop[0] == "circle":
        return math.pi * loop[3] ** 2
    a = SL.area([g[1] for g in loop])
    for g in loop:
        if g[0] == "arc":
            _, p, _, q, (x, y, r) = g
            t = (math.atan2(q[1] - y, q[0] - x) - math.atan2(p[1] - y, p[0] - x)) % (2 * math.pi)
            a += r * r * (t - math.sin(t)) / 2
    return a


# =====================================================================================================================
# 2. the drawing
# =====================================================================================================================
class _Art:
    """Collects the overlapping pieces of the drawing, per colour."""

    def __init__(self):
        self.parts = {"gold": [], "green": []}      # shapes to join
        self.holes = {"gold": [], "green": []}      # open middles of the ring nodes: (u, v, r)
        self.windows = []                           # other openings: (colour, polygon)

    def poly(self, col, pts):
        self.parts[col].append(_Shape(poly=SL.ccw(pts)))

    def disc(self, col, c, r):
        self.parts[col].append(_Shape(disc=(c[0], c[1], r)))

    def ring(self, col, c, node):
        self.disc(col, c, node[0])
        self.holes[col].append((c[0], c[1], node[1]))

    def line(self, col, pts, w, start=None, end=None, cut0=None, cut1=None, limit=2.7):
        """A line; start / end: None (square end, or cut along cut0 / cut1), a ring (outer, inner radius) or a dot (radius)."""
        pts = list(pts)
        for at, node in ((0, start), (-1, end)):
            if node is None:
                continue
            c = pts[at]
            back = (node[0] + node[1]) / 2 if isinstance(node, tuple) else node * 0.5          # the line stops inside the node's material
            e = _unit(c, pts[1 if at == 0 else -2])
            pts[at] = (c[0] + e[0] * back, c[1] + e[1] * back)
            if isinstance(node, tuple):
                self.ring(col, c, node)
            else:
                self.disc(col, c, node)
        self.poly(col, stroke(pts, w, cut0, cut1, limit))


def anchors(p, d, layout):
    """Everything on the back face the drawing has to respect, in u / v."""
    cx, bk, k = layout["cx"], layout["back"], p.case
    keep = {q["name"]: q for q in bk["keepouts"]}
    a = {"cx": cx, "area": SL.ccw([(cx - x, y) for x, y in bk["area"]])}
    x0, x1, y0, y1 = keep["BOOT slot"]["outer"]
    a["slot"] = (cx - x1, cx - x0, y0, y1)                                                   # left, right, bottom, top of the U-shaped slot
    sl, er = float(k.boot_tab_slot), float(k.edge_relief)
    a["slot_r"] = sl + er                                                                    # its round ends, on the left
    a["slot_edge"] = (y0 + sl - 0.1, y1 - sl + 0.1)                                          # outer edge of its long straight sides
    x0, x1, y0, y1 = keep["BOOT flap"]["rect"]
    a["flap"] = (cx - x1, cx - x0, y0, y1)                                                   # the part that may be engraved
    gd, gp, gx = float(k.boot_groove_d), float(k.boot_groove_pitch), float(d["boot_pin"]["x"])
    a["grooves"] = sorted((cx - gx - gp * i - gd, cx - gx - gp * i + gd) for i in (-1, 0, 1)) if gd > 0 else []
    for n, name in (("reset", "RESET hole"), ("led", "LED hole"), ("mic", "microphone grille")):
        q = keep.get(name)
        a[n] = (cx - q["cx"], q["cy"], q["r"]) if q else None
    us, vs = [q[0] for q in a["area"]], [q[1] for q in a["area"]]
    a["bottom"], a["top"], a["wide"] = min(vs), max(vs), max(us)
    a["waist"] = min(abs(q[0]) for q in a["area"] if min(vs) + 6 < q[1] < max(vs) - 6)       # half width of the area in the waist
    return a


def _curve(pts, n=5):
    """Smooth curve through the points (Catmull-Rom), n short chords between two of them; the ends stay sharp."""
    q = [pts[0]] + list(pts) + [pts[-1]]
    out = []
    for i in range(1, len(q) - 2):
        p0, p1, p2, p3 = q[i - 1:i + 3]
        for k in range(n):
            t = k / n
            out.append(tuple(0.5 * (2 * p1[j] + (p2[j] - p0[j]) * t + (2 * p0[j] - 5 * p1[j] + 4 * p2[j] - p3[j]) * t * t + (3 * p1[j] - p0[j] - 3 * p2[j] + p3[j]) * t ** 3) for j in (0, 1)))
    return out + [tuple(pts[-1])]


def _way(u, v, *steps):
    """Points of a line that runs level ("u", to this u), upright ("v", to this v) or at 45 degrees: ("/u", u), ("/v", v) = up to the
    right or down to the left, ("x u", u), ("x v", v) = down to the right or up to the left, until it has reached this u or v."""
    out = [(u, v)]
    for kind, x in steps:
        sg = {"/": 1, "x": -1}.get(kind[0], 0)
        if kind[-1] == "u":
            u, v = x, v + sg * (x - u)
        else:
            u, v = (u + sg * (x - v) if sg else u), x
        out.append((u, v))
    return out


def _mirror(pts):
    return [(-u, v) for u, v in pts]


def _until(pts, circle, r):
    """The line pts up to the point where it comes nearer than r to the middle of the circle."""
    cu, cv = circle[:2]
    out = [pts[0]]
    for (x0, y0), (x1, y1) in zip(pts, pts[1:]):
        dx, dy, fx, fy = x1 - x0, y1 - y0, x0 - cu, y0 - cv
        A, B, C = dx * dx + dy * dy, fx * dx + fy * dy, fx * fx + fy * fy - r * r
        root = B * B - A * C
        t = (-B - math.sqrt(root)) / A if root > 0 else 2
        if 0 < t < 1:
            return out + [(x0 + dx * t, y0 + dy * t)]
        out.append((x1, y1))
    return out


def _open_ring(c, ro, ri, cut, step=5):
    """Outline of a ring (outer, inner radius) round c that is cut off upright at u = cut, so it is open to that side."""
    out = []
    for r, turn in ((ro, 1), (ri, -1)):
        t = math.acos((cut - c[0]) / r)
        n = math.ceil(math.degrees(2 * math.pi - 2 * t) / step)
        arc = [(c[0] + r * math.cos(t + (2 * math.pi - 2 * t) * i / n), c[1] + r * math.sin(t + (2 * math.pi - 2 * t) * i / n)) for i in range(n + 1)]
        out += arc[::turn]
    return out


def _figure(art, vb):
    """The horned figure on its throne.  Points in mm from the middle of the foot (x outward, y up), traced from
    reference/look_figure_zoom.png and moved apart where the lines would be too close to print.  Returns what the branches need to
    know about the throne: outer edge of its posts, height of its corners, tip of its foot, upper edge of its roof."""
    kx, ky = FIG_W / 20.0, FIG_H / 24.9
    P = lambda q, sg=1: (sg * q[0] * kx, vb + q[1] * ky)                                     # noqa: E731
    w = W_FIG

    def both(pts, **how):
        for sg in (-1, 1):
            cuts = {c: (sg * how[c][0], how[c][1]) for c in ("cut0", "cut1") if c in how}
            art.line("gold", [P(q, sg) for q in pts], w, **cuts)

    # ---- figure: neck, shoulder, upper arm, forearm, hand
    arm = [(1.2, 17.7), (1.2, 15.7), (3.5, 15.05), (5.0, 11.85), (6.75, 11.05), (7.15, 9.8)]
    both(arm)
    # ---- throne: roof and posts; the posts run into the upper arms
    along = (arm[3][0] - arm[2][0], arm[3][1] - arm[2][1])
    tip, corner = (0.5, 24.95), (4.13, 21.7)
    both([tip, corner, (corner[0], arm[2][1] + (corner[0] - arm[2][0]) * along[1] / along[0])], cut0=(0, 1), cut1=along)
    both([(5.92, 9.7), (5.92, 6.3)], cut1=(1, -1))                                           # inner post of the arm rest
    both([(4.32, 7.2), (6.35, 0.3)])                                                          # strut
    # ---- foot, pedestal, arm rest, then the figure's lower contour: forearm, armpit, waist, thigh, leg, boot, and back on the other side
    half = [(5.42, 0.375), (9.2, 0.375), (7.3, 2.95), (7.3, 7.55), (8.0, 8.25), (8.0, 9.8), (5.0, 9.8), (3.75, 10.4), (2.5, 11.95), (2.12, 10.4), (2.13, 9.13), (3.3, 8.82), (4.05, 8.35), (4.4, 7.7),
            (3.12, 1.65), (4.05, 0.375), (2.44, 0.375), (1.65, 0.8), (2.3, 6.5)]
    art.line("gold", [P(q) for q in half] + [P((0, 7.0))] + [P(q, -1) for q in half[::-1]], w, limit=2.6)
    t = math.tan(math.radians(28))
    for y0, x1 in ((13.95, 2.56), (12.42, 3.78)):                                            # double V collar
        art.line("gold", [P((-x1, y0 + x1 * t)), P((0, y0)), P((x1, y0 + x1 * t))], W_THIN)
    # ---- helmet: horns, crest and side walls in one piece, V-shaped face opening, chin
    horn_out = _curve([(0.83, 23.1), (1.76, 22.5), (2.15, 21.9), (2.3, 21.2), (2.29, 20.6), (2.19, 19.95), (2.0, 19.3), (1.7, 18.72)])
    horn_in = _curve([(0.84, 19.38), (1.16, 19.78), (1.42, 20.35), (1.53, 21.0), (1.43, 21.6), (1.15, 22.1), (0.83, 23.1)])
    side = horn_in[:-1] + horn_out + [(1.63, 18.35), (1.5, 16.2), (1.0, 16.117)]
    art.poly("gold", [P((0, 19.95))] + [P(q) for q in side] + [P((0, 15.07))] + [P(q, -1) for q in side[::-1]])
    art.windows.append(("gold", [P(q) for q in ((0.91, 18.2), (0.83, 16.95), (0, 16.08), (-0.83, 16.95), (-0.91, 18.2), (0, 17.36))]))
    slope = (corner[1] - tip[1]) * ky / ((corner[0] - tip[0]) * kx)
    roof = lambda u: vb + tip[1] * ky + slope * (abs(u) - tip[0] * kx) + w / 2 * math.hypot(1, slope)                   # noqa: E731
    edges = []                                                                               # outer edges of upper arm and forearm: a point, the direction away from the arm
    for q0, q1 in ((arm[2], arm[3]), (arm[3], arm[4])):
        (x0, y0), t = P(q0), _unit(P(q0), P(q1))
        edges.append(((x0 - t[1] * w / 2, y0 + t[0] * w / 2), (-t[1], t[0])))
    return {"arm": edges, "post": corner[0] * kx + w / 2, "corner": vb + corner[1] * ky, "foot": 10.0 * kx, "side": (1.9 * kx, -2.575 * ky), "roof": roof, "slope": slope}


def _chip_end(a, u, w, side):
    """Where an upright line of width w at u, coming from below (side -1) or above (+1), has to end at the slot of the BOOT flap."""
    L, _, B, T = a["slot"]
    r = a["slot_r"]
    v = a["slot_edge"][0] - END if side < 0 else a["slot_edge"][1] + END
    du = max(0.0, abs(u - (L + r)) - w / 2)
    if du < r + LAND:                                                                        # it meets a round end of the slot
        h = math.sqrt((r + LAND) ** 2 - du ** 2)
        v = min(v, B + r - h) if side < 0 else max(v, T - r + h)
    return v


def _tree(art, a, f, vb):
    """Branches and roots.  Every line has the name it has in work/style_back/trace.py.  Coordinates are written for the right side;
    _mirror() turns them to the left.  The openings decide what differs from the picture: the BOOT flap is a chip the trunk runs through, the
    RESET and the LED hole sit in ring nodes, and the branch that would hit the microphone grille starts again above it."""
    L, R, B, T = a["slot"]
    hb, hg, ht = W_BOLD / 2, W_GREEN / 2, W_THIN / 2
    up, level, rise = (0, 1), (1, 0), (1, 1)
    gold = lambda pts, **k: art.line("gold", pts, W_BOLD, **k)                                # noqa: E731
    thin = lambda pts, **k: art.line("gold", pts, W_THIN, **k)                                # noqa: E731
    green = lambda pts, **k: art.line("green", pts, W_GREEN, **k)                             # noqa: E731
    twig = lambda pts, **k: art.line("green", pts, W_THIN, **k)                               # noqa: E731
    low = lambda u, w: _chip_end(a, u, w, -1)                                                 # noqa: E731
    high = lambda u, w: _chip_end(a, u, w, 1)                                                 # noqa: E731
    top, waist = a["top"], a["waist"]
    gu, gv, gr = a["mic"]
    ru, rv, rr = a["reset"]
    rim = (rv - f["roof"](ru)) / math.hypot(1, f["slope"]) - LAND - W_THIN - rr               # what the roof leaves
    rim = max(0.2, min(RIM, rim))
    node = (rr + rim + W_THIN, rr + rim)                                                      # ring node round the RESET hole
    e = f["post"] + GAP                                                                       # the branches start this far from the middle
    v_c = f["corner"] - 0.2                                                                   # height where the uppermost one (C) starts

    # =================== trunk: upright lines between the roof and the chip, over the chip, and out of its top
    pitch, room = W_BOLD + GAP + 0.05, (ru - node[0] + hb) / 2                                # distance of the bars; what the RESET node leaves for it
    a_right = room >= W_BOLD + 0.6
    pitch = min(pitch, room) if a_right else pitch
    over = GAP * math.hypot(1, f["slope"])                                                    # upright size of a black strip along the roof
    gold([(0, f["roof"](0.5) + GAP), (0, low(0, W_BOLD))])                                     # trunk
    gold([(-pitch, f["roof"](pitch) + over), (-pitch, low(-pitch, W_BOLD))], cut0=(-1, f["slope"]))         # A left
    if a_right:
        gold([(pitch, f["roof"](pitch) + over), (pitch, low(pitch, W_BOLD))], cut0=(1, f["slope"]))          # A right
    x7 = pitch + hb + GAP + hg
    xb = x7 + hg + GAP + hb
    green([(-x7, f["roof"](x7) + over), (-x7, low(-x7, W_GREEN))], cut0=(-1, f["slope"]))      # 7 left
    v_b = lambda u: max(f["roof"](u - hb) + over, v_c + max(0.0, u + hb - e) + (hb + GAP) * S2)                         # noqa: E731   lower end of B: over the roof's corner and C
    v1 = low(-xb, W_BOLD)
    gold(_way(-xb, v_b(xb), ("v", v1 - 2.1), ("x v", v1)), cut1=level)                         # B left
    if rv - node[0] > v_b(ru) + 0.2:
        gold([(ru, v_b(ru)), (ru, rv - (node[0] + node[1]) / 2)])                             # B right: ends in the node round the RESET hole
    art.ring("gold", (ru, rv), node)
    # ---- on the flap, between its hinge and its three grip grooves
    f0, f1, v0, v1 = a["flap"]
    f1 = min([f1] + [g0 for g0, _ in a["grooves"]])
    if f0 <= -hb and hb + 0.4 <= f1:
        gold([(0, v0 + 0.5), (0, v1 - 0.5)])                                                  # trunk
    u6, r6 = hb + GAP + 0.6, 0.6
    if u6 + r6 + 0.4 <= f1:
        twig([(u6, v0 + 0.5), (u6, v1 - 0.5 - r6)], end=r6)                                   # 6 right
    # ---- crown
    gold([(0, high(0, W_BOLD)), (0, top - 0.3 - RING_BOLD[0])], end=RING_BOLD)                 # trunk
    for sg in (-1, 1):
        q = _way(7.15, high(sg * 7.15, W_BOLD), ("v", T + 2.8), ("/u", 9.85))
        gold(q if sg > 0 else _mirror(q), end=RING_BOLD)                                       # A
    twig(_way(-5.6, high(-5.6, W_THIN), ("v", T + 1.4), ("/u", -4.5), ("v", top - 2.8)), end=RING_THIN)                  # 3 left
    twig([(-2.3, high(-2.3, W_THIN)), (-2.3, T + 4.3)], end=RING_THIN)                       # 4 left
    u5, v5 = hb + GAP, T + 2.05
    twig(_way(u5, v5, ("/u", 4.4), ("v", v5 + 5.3)), end=RING_THIN, cut0=up)                  # 5 right, starts at the trunk
    twig([(2.2, v5 + 2.2 - u5), (2.2, v5 + 3.8)], end=0.65)                                   # under the bridge: the end with the dot is green in the picture
    q = (ht + GAP) / S2
    thin(_way(2.2 + q, v5 + 2.2 - u5 - q, ("x u", 4.1), ("v", high(4.1, W_THIN))))             # under the bridge, lower part

    # =================== the fan beside the throne: start heights (1.5 wide pitch, measured square to the lines) and levels
    d1, d2 = (hb + hg + GAP) * S2, (W_GREEN + GAP) * S2
    c, n9, n8 = v_c, v_c - d1, v_c - d1 - d2
    dd = n8 - d1
    n10 = dd - d1 - 0.1
    lc, l9, l8, ld, l10 = v_c + 4.2, v_c + 2.05, v_c + 0.52, v_c - 1.8, v_c - 3.8
    drop = max(0.0, (node[0] + hb + LAND) * S2 - (rv - ru + e - c))                           # the right fan starts lower when the RESET node needs the room

    def begin(n, h):
        """Start of a branch of half width h that rises at 45 degrees and passes u = e at height n: there, or further out where an arm is in the way."""
        u = max([e] + [(GAP + x * nx + (y - n + e + h * S2) * ny) / (nx + ny) for (x, y), (nx, ny) in f["arm"]])
        return u, n + u - e

    for turn, dv in ((_mirror, 0.0), (list, drop)):
        green(turn(_way(*begin(n10 - dv, hg), ("/v", l10), ("u", 11.9), ("x v", l10 - 4.3))), end=RING_THIN, cut0=up)        # 10
        gold(turn(_way(12.3, ld, ("x v", ld - 3.5), ("u", 21.3))), end=RING_BOLD)              # E
        thin(turn(_way(16.2, ld - 3.4, ("/u", 18.4))))                                        # e
    # ---- right side
    gold(_way(e, c - drop, ("/v", lc), ("u", 11.6), ("/v", lc + 6.4), ("u", 20.2), ("/u", waist - 1.5)), end=RING_BOLD, cut0=up)                     # C right
    green(_way(e, n9 - drop, ("/v", l9), ("u", 13.2)), cut0=up)                                # 9 right
    green(_way(e, n8 - drop, ("/v", l8), ("u", 13.5), ("/u", 16.4)), end=RING_THIN, cut0=up)   # 8 right
    d_r = _way(*begin(dd - drop, hb), ("/v", ld), ("u", 15.0))
    h1, dot_u, h = 37.1, 21.4, 2.1                                                            # level and end of 1 right; how far above D's level part d leaves it
    if a["led"]:
        lu, lv, lr = a["led"]
        ro, ri, cut = lr + RIM + 0.75, lr + RIM, waist - 0.05                                 # node round the charge LED, open to the edge of the case
        gold(d_r + _way(*d_r[-1], ("/v", lv), ("u", lu - (ro + ri) / 2))[1:], cut0=up)         # D right
        art.poly("gold", _open_ring((lu, lv), ro, ri, cut))
        dot_u = min(dot_u, lu - math.sqrt(max(0.0, (ro + DOT + GAP) ** 2 - (h1 - lv) ** 2)))
        h = min(h, lv - math.sqrt((ro + RING_THIN[0] + GAP) ** 2 - (lu - waist + 1.3) ** 2) - ld + 1.5)
    else:
        gold(d_r + _way(*d_r[-1], ("/u", waist - 3.5), ("u", waist - 1.4))[1:], end=RING_BOLD, cut0=up)
    thin(_way(15.0 + h, ld + h, ("u", 18.9), ("x u", 20.4), ("u", waist - 1.3)), end=RING_THIN)          # d right
    off = (hb + GAP) * S2                                                                     # level or upright distance of a line end from the middle of C's slope
    slope_c = lc - 11.6                                                                       # C's slope: v = u + slope_c
    twig(_way(h1 + 0.8 - slope_c + off, h1 + 0.8, ("u", 18.2), ("x v", h1), ("u", dot_u)), end=DOT, cut0=rise)             # 1 right
    x2 = R + LAND + hg                                                                        # 2 right: up along the free end of the flap
    b2 = c - e + d1 + 0.15
    u0 = ru + node[0] + GAP
    green(_way(u0, u0 + b2, ("/u", x2), ("v", T - 1.7), ("/u", x2 + 0.9), ("v", T + 1.8)), end=DOT, cut0=up)
    xt, v11 = R + 3.8, 44.0                                                                   # where the upright twig meets number 11
    twig(_way(xt - 1.4, v11 - 1.4, ("/u", xt + 2.9)), end=RING_THIN)                          # 11 right
    v = max(xt - 1.3 + slope_c + off, lc + hb + GAP + ht)                                     # end just over C's slope
    twig(_way(xt, v11, ("v", v + 2.25), ("/u", xt - 1.3), ("v", v)), cut1=rise)                # top right: its lower part is green in the picture
    thin(_way(xt, v11 + (ht + GAP) * S2, ("v", v11 + 4.9), ("/u", xt + 2.7)), end=RING_THIN, cut0=rise)                     # top right, upper part
    u = xt + 2.3
    thin([(u, max(42.3, u + slope_c + (RING_THIN[0] + GAP + hb) * S2)), (u, u + slope_c)], start=RING_THIN)                 # c right
    # ---- left side: what would hit the grille ends before it
    q = _until(_mirror(_way(e, c, ("/v", c + 9))), a["mic"], gr + GAP + RING_BOLD[0])
    gold(q, end=RING_BOLD, cut0=up)                                                           # C left
    q8 = _until(_mirror(_way(e, n8, ("/v", l8), ("u", 14.9))), a["mic"], gr + GAP + RING_THIN[0])
    green(q8, end=RING_THIN, cut0=up)                                                         # 8 left
    q9 = _until(_mirror(_way(e, n9, ("/v", l9), ("u", 13.2))), q[-1], RING_BOLD[0] + GAP + hg)
    green(_until(q9, q8[-1], RING_THIN[0] + GAP + hg), cut0=up)                                # 9 left
    u0 = xb + hb + GAP
    green(_way(-u0, c + u0 - e + (RING_BOLD[0] + GAP + hg) * S2, ("x v", low(L + a["slot_r"], W_GREEN))), cut0=up, cut1=level)                      # 2 left: between B left and the node of C left
    v = v_c + 2.1                                                                             # D left: as high as the grille allows
    while math.hypot(gu + 15.9 + v - ld, gv - v - hb) < gr + GAP:
        v -= 0.05
    gold(_mirror(_way(e, dd, ("/v", ld), ("u", 15.9), ("/v", v), ("u", waist - 1.4))), end=RING_BOLD, cut0=up)
    v = min(ld + 0.1, v - RING_BOLD[0] - GAP - RING_THIN[0])
    thin(_mirror(_way(17.2, ld + 1.3, ("u", 19.2), ("x v", v), ("u", waist - 1.4))), end=RING_THIN)                         # d left
    # ---- upper left: what C left carries in the picture, over the grille
    b = gu + gv + (gr + 1.1 + hb) * S2                                                        # the slope: u + v = b
    v = T - 2.6
    gold(_way(L - LAND, v, ("u", b - v), ("x u", min(-18.5, b - v - 5.25))), end=RING_BOLD)    # C left, second part
    thin(_way(-12.0, v, ("v", v + 2.6), ("x u", -13.6), ("v", v + 7.4)), end=RING_THIN)        # c left
    twig(_way(b - v - 2.9 - off, v + 2.9, ("u", b - v - 6.4), ("x u", -22.1)), end=RING_THIN, cut0=(1, -1))                 # 1 left
    q = high(-8.65, W_GREEN)
    green(_way(-8.65, q, ("v", q + 0.3), ("x u", -10.4)), end=DOT)                             # 2 left, upper end

    # =================== roots
    y = vb - GAP                                                                              # they start here
    gold([(0, y), (0, a["bottom"] + 0.2 + RING_BOLD[0])], end=RING_BOLD)                       # root trunk
    g1, g2 = 1.525, 3.05
    for turn in (list, _mirror):
        gold(turn(_way(g2, y, ("v", 6.9), ("x v", 4.05), ("u", 9.0), ("x v", 0.95))), end=RING_BOLD)                        # root b
        thin(turn(_way(5.7, 4.25, ("x u", 7.0), ("v", 0.8))), end=RING_THIN)                   # root c
        twig(turn(_way(4.75, y, ("x v", 5.6), ("u", 11.5), ("x v", 2.3))), end=DOT, cut0=level)                            # root 2
        thin(turn(_way(6.8, y, ("x v", 7.05), ("u", 13.4), ("x v", 3.95), ("u", 18.6))), end=RING_THIN, cut0=level)         # root a
        sx, sy = f["side"]
        u0 = f["foot"] + ht * sx / sy - GAP * math.hypot(sx, sy) / sy
        twig(turn(_way(u0, vb + ht, ("u", 15.9), ("x v", vb - 1.7), ("u", 22.0))), end=RING_THIN, cut0=turn([f["side"]])[0])                 # root 1
    twig(_mirror(_way(g1, y, ("v", 5.1), ("x u", 4.0), ("v", 0.45))), end=DOT)                # root 3 left
    twig([(g1, y), (g1, 2.75)])                                                              # root 3 right with its stub
    twig(_way(g1, 5.1, ("x u", 4.0), ("v", 0.45)), end=DOT)


def design(p, d, layout):
    """All pieces of the drawing."""
    a, art = anchors(p, d, layout), _Art()
    vb = a["bottom"] + ROOT_H
    f = _figure(art, vb)
    _tree(art, a, f, vb)
    return a, art


def shapes(p, d, layout):
    """The finished shapes: {"gold": [piece, ...], "green": [...]}; piece = {"loops": [outside, hole, ...]} (see union())."""
    a, art = design(p, d, layout)
    out = {}
    for col, parts in art.parts.items():
        loops = union(parts) if parts else []
        solid = [q for q in loops if loop_area(q) > 0]
        holes = [q for q in loops if loop_area(q) <= 0] + [("circle", u, v, r) for u, v, r in art.holes[col]]
        for c, poly in art.windows:
            if c == col:
                q = SL.ccw(poly)[::-1]
                holes.append([("line", s, e) for s, e in zip(q, q[1:] + q[:1])])
        pieces = [{"loops": [q], "flat": flatten(q)} for q in solid]
        for h in holes:
            pt = flatten(h)[0]
            home = min((q for q in pieces if SL.inside(pt, q["flat"])), key=lambda q: abs(SL.area(q["flat"])), default=None)
            if home is None:
                raise ValueError(f"back artwork: the opening at {pt} lies in no {col} shape")
            home["loops"].append(h)
        out[col] = pieces
    return out


# =====================================================================================================================
# 3. SolidCraft
# =====================================================================================================================
def _draw(s, loop, X):
    """Adds one closed outline (see union()) to the open sketch; X turns (u, v) into board coordinates."""
    if loop[0] == "circle":
        s.add("sketch.circle.center", center=X(loop[1:3]), diameter=2 * loop[3])
        return
    if all(g[0] == "line" for g in loop):
        s.add("sketch.line", points=[X(g[1]) for g in loop], closed=True)
        return
    k = next(i for i, g in enumerate(loop) if g[0] == "arc")
    run = []                                                                                 # neighbouring straight edges, drawn as one polyline
    for g in loop[k:] + loop[:k]:
        if g[0] == "line":
            run = (run or [X(g[1])]) + [X(g[2])]
            continue
        if run:
            s.add("sketch.line", points=run)
            run = []
        s.add("sketch.arc.three_point", start=X(g[1]), through=X(g[2]), end=X(g[3]))
    if run:
        s.add("sketch.line", points=run)


def build_back_art(s, p, d, layout):
    """Adds the inlay bodies gold_back_art and green_back_art and cuts the same shapes out of back_shell."""
    bk, cx = layout["back"], layout["cx"]
    z0, z1 = float(bk["face_z"]), float(bk["engrave_top_z"])
    X = lambda q: [round(cx - q[0], 6), round(q[1], 6)]                                      # noqa: E731
    art = shapes(p, d, layout)
    for col, body, colour in (("gold", "gold_back_art", GOLD), ("green", "green_back_art", GREEN)):
        s._feat(body + "_shapes")
        sk = "sk_" + body
        s.timeline.insert(len(s.timeline) - 1, sk)
        s.add("sketch.create", plane={"origin": [0, 0, z0], "x_dir": [1, 0, 0], "y_dir": [0, 1, 0]}, name=sk)
        for piece in art[col]:
            for loop in piece["loops"]:
                _draw(s, loop, X)
        s.add("sketch.finish")
        s.add("solid.extrude", sketch=sk, distance=round(z1 - z0, 6), operation="new", body_name=body, name=body + "_shapes")
        n = len(art[col])                                                                    # one body per piece: "body", "body (2)", ...
        if n > 1:
            s._feat(body + "_one_body")
            s.add("solid.combine", target=body, tools=[f"{body} ({i})" for i in range(2, n + 1)], operation="join", name=body + "_one_body")
        box = [loop_box(piece["loops"][0]) for piece in art[col]]                                # u runs against X
        s.bodies[body] = {"kind": "part", "bbox": [[cx - max(q[2] for q in box), min(q[1] for q in box), z0], [cx - min(q[0] for q in box), max(q[3] for q in box), z1]]}
        s.look(body, colour)
    s._feat("back_art_engraving")
    s.add("solid.combine", target="back_shell", tools=["gold_back_art", "green_back_art"], operation="cut", keep_tools=True, name="back_art_engraving")
