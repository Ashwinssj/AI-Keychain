"""Shared layout of the styled case: every outline and level the shells, the gold / green parts and the artwork have in common.

    import build_case as B, style_layout
    p = B.load_params();  d = B.derive(p)          # derive() already calls layout(); the result is d["style"]
    st = d["style"]                                # or: st = style_layout.layout(p, d)

WHO USES IT
    build_case.py    cuts the bodies' outline, bevels, recesses and grooves from it (both black shells)
    style_front.py   gold crown + frame, button rings, side brackets, green strips, labels
    style_back.py    the timeline tree on the back face
Nothing here draws in SolidCraft; it only returns numbers.  All in mm, board frame (X right, Y up toward the keyring,
Z out of the front).  A polygon is a list of (x, y), counter-clockwise, not closed (the last point is not repeated).
Points are plain floats, except in "body" and in "side" -> "groove", where they are build_case.V values (float(v) works).

WHERE THE SHAPES COME FROM
    The crown was traced from reference/look_front_zoom.png (pixel numbers below are of that picture) and is mapped onto the
    real window and the real body, so it follows when params.json changes.  All sizes that may be tuned are in params.json,
    group "style".

    layout(p, d) -> {
      "cx"            X of the mirror line of body, crown, brackets and keyring lug
      "body":  {outline (16 points, with the waists), octagon (8 points, without them), waist {side: polygon to cut},
                waist_foot {side: polygon of the bevel cut at z0}, slots [(name, polygon)], ...}
      "front": {face_z, bevel, panel_line [polygons], panel_line_depth, clear_inside (polygon: stay inside it)}
      "crown": {outer (outside of everything gold), frame, opening (rounded rectangle), horn_left/right, chevron, ridges, recess,
                island, tip_recess, ribs / rib_grooves [(x0, x1, y0, y1)], under_z, rib_groove_top_z, foot, frame_top_z, ...}
      "rings": [{name, cx, cy, outer/inner/foot_inner/recess_outer/recess_inner/mouth/floor (rounded rectangles), under_z, face_z, top_z}]
      "labels": [{name, text, cx, cy, max_w, max_h, z_floor, z_face}]
      "side":  {left/right: {groove, gold, gold_bar, green, wall_x, z levels}}
      "back":  {face_z, floor_t, engrave_d, panel_line, area, grille, corner_marks, keepouts [...]}
    }
    A rounded rectangle is {"x0", "x1", "y0", "y1", "r"}."""
import math

S2 = math.sqrt(2)
T8 = S2 - 1                     # tan(22.5 deg): how a 45 degree corner moves when its edges are offset by 1

TEXTS = {"left": "Talk", "mid": "Save", "right": "Next"}


# =====================================================================================================================
# small polygon tools (plain floats)
# =====================================================================================================================
def flat(poly):
    """The polygon as plain float pairs."""
    return [(float(x), float(y)) for x, y in poly]


def area(poly):
    """Signed area: positive = counter-clockwise."""
    q = flat(poly)
    return sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(q, q[1:] + q[:1])) / 2


def ccw(poly):
    return list(poly) if area(poly) > 0 else list(reversed(poly))


def bbox(poly):
    q = flat(poly)
    return min(x for x, _ in q), min(y for _, y in q), max(x for x, _ in q), max(y for _, y in q)


def inside(pt, poly):
    """Is the point inside the polygon (even-odd rule; undefined exactly on the edge)?"""
    x, y = pt
    q, hit = flat(poly), False
    for (x0, y0), (x1, y1) in zip(q, q[1:] + q[:1]):
        if (y0 > y) != (y1 > y) and x < x0 + (y - y0) * (x1 - x0) / (y1 - y0):
            hit = not hit
    return hit


def offset(poly, dist, mitre=3.0):
    """Counter-clockwise polygon grown by dist (negative = shrunk).  Corners stay sharp up to `mitre` x dist, longer
    spikes are cut off square.  Meant for small distances: it does not remove loops a large offset would make."""
    q = ccw(flat(poly))
    out = []
    for i, b in enumerate(q):
        a, c = q[i - 1], q[(i + 1) % len(q)]
        u, v = (b[0] - a[0], b[1] - a[1]), (c[0] - b[0], c[1] - b[1])
        lu, lv = math.hypot(*u), math.hypot(*v)
        n1, n2 = (u[1] / lu, -u[0] / lu), (v[1] / lv, -v[0] / lv)          # outward normals of the two edges
        dot = n1[0] * n2[0] + n1[1] * n2[1]
        k = dist / (1 + dot) if dot > -0.999999 else math.inf
        m = (n1[0] + n2[0], n1[1] + n2[1])
        turn = u[0] * v[1] - u[1] * v[0]
        if abs(k) * math.hypot(*m) <= mitre * abs(dist) or turn * dist < 0:
            out.append((b[0] + m[0] * k, b[1] + m[1] * k))
        else:                                                              # spike: square cut at dist beyond the corner
            t1, t2 = (u[0] / lu, u[1] / lu), (v[0] / lv, v[1] / lv)
            half = math.acos(max(-1.0, min(1.0, dot))) / 2
            e = dist * math.tan(half / 2)
            out += [(b[0] + n1[0] * dist + t1[0] * e, b[1] + n1[1] * dist + t1[1] * e), (b[0] + n2[0] * dist - t2[0] * e, b[1] + n2[1] * dist - t2[1] * e)]
    return out


def union(a, b):
    """Outside outline of two overlapping simple polygons (edges in general position: no two edges on one line)."""
    a, b = ccw(flat(a)), ccw(flat(b))

    def pieces(q, other):
        out = []
        for p0, p1 in zip(q, q[1:] + q[:1]):
            cuts = [0.0, 1.0]
            for r0, r1 in zip(other, other[1:] + other[:1]):
                dx, dy, ex, ey = p1[0] - p0[0], p1[1] - p0[1], r1[0] - r0[0], r1[1] - r0[1]
                det = dx * ey - dy * ex
                if abs(det) < 1e-12:
                    continue
                t = ((r0[0] - p0[0]) * ey - (r0[1] - p0[1]) * ex) / det
                s = ((r0[0] - p0[0]) * dy - (r0[1] - p0[1]) * dx) / det
                if 0 < t < 1 and 0 <= s <= 1:
                    cuts.append(t)
            cuts = sorted(set(cuts))
            for t0, t1 in zip(cuts, cuts[1:]):
                m = (t0 + t1) / 2
                if not inside((p0[0] + (p1[0] - p0[0]) * m, p0[1] + (p1[1] - p0[1]) * m), other):
                    out.append(tuple((round(p0[0] + (p1[0] - p0[0]) * t, 7), round(p0[1] + (p1[1] - p0[1]) * t, 7)) for t in (t0, t1)))
        return out

    nxt = {}
    for s, e in pieces(a, b) + pieces(b, a):
        nxt[s] = e
    loops = []
    while nxt:
        s, e = nxt.popitem()
        loop = [s]
        while e != s:
            loop.append(e)
            e = nxt.pop(e)
        loops.append(loop)
    q = max(loops, key=lambda w: abs(area(w)))
    # drop points in the middle of a straight run
    return [b_ for a_, b_, c_ in zip(q[-1:] + q[:-1], q, q[1:] + q[:1])
            if abs((b_[0] - a_[0]) * (c_[1] - b_[1]) - (b_[1] - a_[1]) * (c_[0] - b_[0])) > 1e-7]


def _seg_gap(a, b, c, e):
    """Distance between the segments a-b and c-e (0 when they cross)."""
    def pt(p, u, v):
        dx, dy = v[0] - u[0], v[1] - u[1]
        w = dx * dx + dy * dy
        s = 0.0 if w == 0 else max(0.0, min(1.0, ((p[0] - u[0]) * dx + (p[1] - u[1]) * dy) / w))
        return math.hypot(p[0] - u[0] - s * dx, p[1] - u[1] - s * dy)

    def side(p, u, v):
        return (v[0] - u[0]) * (p[1] - u[1]) - (v[1] - u[1]) * (p[0] - u[0])

    if side(a, c, e) * side(b, c, e) < 0 and side(c, a, b) * side(e, a, b) < 0:
        return 0.0
    return min(pt(a, c, e), pt(b, c, e), pt(c, a, b), pt(e, a, b))


def poly_gap(a, b):
    """Smallest distance between the outlines of two polygons (0 when they cross).  Does not notice one lying inside the other."""
    a, b = flat(a), flat(b)
    return min(_seg_gap(p, q, r, s) for p, q in zip(a, a[1:] + a[:1]) for r, s in zip(b, b[1:] + b[:1]))


def rrect(x0, x1, y0, y1, r):
    return {"x0": float(x0), "x1": float(x1), "y0": float(y0), "y1": float(y1), "r": float(r)}


def grow_rrect(q, e):
    """Rounded rectangle grown by e on every side (negative = smaller)."""
    return rrect(q["x0"] - e, q["x1"] + e, q["y0"] - e, q["y1"] + e, max(q["r"] + e, 0.3))


def rrect_poly(q, steps=6):
    """Rounded rectangle as a polygon (for previews and overlap tests)."""
    out = []
    for cx, cy, a0 in ((q["x1"] - q["r"], q["y0"] + q["r"], -90), (q["x1"] - q["r"], q["y1"] - q["r"], 0), (q["x0"] + q["r"], q["y1"] - q["r"], 90), (q["x0"] + q["r"], q["y0"] + q["r"], 180)):
        for i in range(steps + 1):
            t = math.radians(a0 + 90 * i / steps)
            out.append((cx + q["r"] * math.cos(t), cy + q["r"] * math.sin(t)))
    return out


# =====================================================================================================================
# the parts of the layout
# =====================================================================================================================
def _body(p, d):
    """Outside of both black shells.  u = distance outward from the plain wall of the waist (negative = inward);
    the 45 degree flank between waist and shoulder is the line y = waist_y1 + u (upper) / waist_y0 - u (lower)."""
    st, k = p.style, p.case
    ox0, ox1, oy0, oy1 = d["out_x0"], d["out_x1"], d["out_y0"], d["out_y1"]
    wx0, wx1, wy0, wy1 = d["wall_x0"], d["wall_x1"], d["waist_y0"], d["waist_y1"]
    c, g = st.corner_cut * 1, st.grow * 1
    octagon = [(ox0 + c, oy0), (ox1 - c, oy0), (ox1, oy0 + c), (ox1, oy1 - c), (ox1 - c, oy1), (ox0 + c, oy1), (ox0, oy1 - c), (ox0, oy0 + c)]
    outline = octagon[:3] + [(ox1, wy0 - g), (wx1, wy0), (wx1, wy1), (ox1, wy1 + g)] + octagon[3:7] + [(ox0, wy1 + g), (wx0, wy1), (wx0, wy0), (ox0, wy0 - g)] + octagon[7:]
    b = {"outline": outline, "octagon": octagon, "waist": {}, "waist_foot": {}, "slots": [], "slits": [], "x": {}}
    for side, X in (("left", lambda u: wx0 - u), ("right", lambda u: wx1 + u)):
        b["x"][side] = X
        far = g + 1.0
        b["waist"][side] = ccw_v([(X(0), wy0), (X(far), wy0 - far), (X(far), wy1 + far), (X(0), wy1)])
        # the bevel of the back face along the waist: cut polygon at 0.2 below the back face; it narrows by 45 degrees going up
        e, far = st.waist_bevel + 0.2, g + 3.0
        b["waist_foot"][side] = ccw_v([(X(-e), wy0 - e * T8), (X(far), wy0 - far - e * S2), (X(far), wy1 + far + e * S2), (X(-e), wy1 + e * T8)])
        # slots that leave the original thin wall free to bend behind the shoulders; they run out into the waist
        s, sk = st.flex_slot * 1, (g - st.flex_slot) * S2
        up = lambda u: oy1 - c + g - u - sk                 # noqa: E731   parallel to the corner cut, one skin thickness inside it
        lo = lambda u: oy0 + c - g + u + sk                 # noqa: E731
        b["slots"].append((f"{side}_high", ccw_v([(X(0), wy1 - 1), (X(s), wy1 - 1), (X(s), up(s)), (X(0), up(0))])))
        b["slots"].append((f"{side}_low", ccw_v([(X(0), lo(0)), (X(s), lo(s)), (X(s), wy0 + 1), (X(0), wy0 + 1)])))
        # relief cut through the thin wall at the corner end of the upper slot: from there to the waist the wall is a free
        # tongue.  It stays clear of the support post in that corner, which would hold the wall fast
        y1 = p.board.y - k.ledge_w - 0.05
        y1 = y1 if num_(y1) < num_(up(0)) else up(0)
        inn = (d["cav_x0"] + 0.4) if side == "left" else (d["cav_x1"] - 0.4)
        b["slits"].append((side, (inn, X(s / 2)) if side == "right" else (X(s / 2), inn), (y1 - st.flex_slit, y1)))
    lowest, wanted = d["z_back_in"] + k.floor_chamfer, d["z_split"] - st.flex_depth
    b["slot_z0"] = wanted if num_(wanted) > num_(lowest) else lowest
    b["skin"] = g - st.flex_slot
    return b


def num_(v):
    """Number of a V value or a plain number."""
    return v.val if hasattr(v, "val") else float(v)


def ccw_v(poly):
    """ccw() that keeps V values."""
    return list(poly) if area(poly) > 0 else list(reversed(poly))


def _band(outer, inner):
    """Closed polygon between two open paths that run side by side."""
    return ccw(flat(outer) + list(reversed(flat(inner))))


def _front_line(p, d, body):
    """The thin panel line of the front face: parallel to the octagon, one piece above and one below the waists.  Its ends
    run into the side grooves; the crown recess cuts across the upper piece (same depth)."""
    st = p.style
    i0 = float(st.front_bevel) + float(st.front_land)
    i1 = i0 + float(st.line_w)
    ox0, ox1, oy0, oy1 = (float(d[n]) for n in ("out_x0", "out_x1", "out_y0", "out_y1"))
    wy0, wy1, c, g = float(d["waist_y0"]), float(d["waist_y1"]), float(st.corner_cut), float(st.grow)
    mid = (float(st.strip_w) + 2 * float(st.gap)) * S2 / 2             # from the flank line to the middle of the side groove, along Y

    def path(i, top):
        s, y_edge, y_end = (1, oy1, wy1 + g - i - mid) if top else (-1, oy0, wy0 - g + i + mid)
        return [(ox0 + i, y_end), (ox0 + i, y_edge - s * (c + T8 * i)), (ox0 + c + T8 * i, y_edge - s * i),
                (ox1 - c - T8 * i, y_edge - s * i), (ox1 - i, y_edge - s * (c + T8 * i)), (ox1 - i, y_end)]

    clear = offset(body["octagon"], -i1)
    return {"panel_line": [_band(path(i0, True), path(i1, True)), _band(path(i0, False), path(i1, False))], "line_inset": (i0, i1), "clear_inside": clear}


# ---- the crown, in pixels of reference/look_front_zoom.png (left half; 787.5 is the middle)
PX_CX = 787.5
PX_OPEN = (717.0, 1250.0)       # upper / lower edge of the frame's opening
PX_CHEEK = 195.0                # outermost edge of the frame
PX_TOP = 597.0                  # upper edge of the frame
PX_BODY_TOP = 443.0
# horn: outside edge from the arm's lower corner up to the tip, then the inside edge down to the elbow and the arm's upper edge
HORN = [(755, 698), (420, 648), (360, 592), (325, 546), (305, 497), (289, 440), (272, 375), (261, 328), (267, 292), (283, 248), (306, 199), (334, 152), (366, 108), (398, 66),
        (424, 42), (428, 60),
        (414, 100), (402, 150), (393, 200), (387, 250), (386, 292), (394, 332), (414, 380), (446, 438), (474, 487), (500, 526), (640, 553), (735, 588)]
# the ridge along the middle of horn and arm (tip -> elbow -> under the chevron), for the facets; the two bend facets start at its points
RIDGE = [(410, 70), (375, 130), (348, 190), (328, 255), (321, 322), (336, 380), (372, 460), (410, 530), (455, 593), (700, 664)]
CHEVRON = [(787.5, 757), (548, 461), (555, 453), (787.5, 597)]          # tip in the opening, wing tip (0.44 mm wide), notch


def _crown(p, d):
    st, k, w = p.style, p.case, {n: float(v) for n, v in d["window"].items()}
    cx = (float(d["out_x0"]) + float(d["out_x1"])) / 2
    m, gap = float(st.open_margin), float(st.gap)
    # opening: symmetric about the body although the window sits a little to the right, so the gold part is symmetric
    half = max(cx - (w["x0"] - m), w["x1"] + m - cx)
    op = rrect(cx - half, cx + half, w["y0"] - m, w["y1"] + m, float(st.open_r))
    # outside of the frame: as far out as the green side strips allow
    groove_in = float(d["wall_x0"]) + float(st.strip_in) + float(st.strip_w) / 2 + gap
    fx = groove_in + float(st.side_land) + gap
    sx = (cx - fx) / (PX_CX - PX_CHEEK)
    top = op["y1"] + float(st.frame_top)
    sy = (float(d["out_y1"]) - top) / (PX_TOP - PX_BODY_TOP) * float(st.crown_stretch)

    def at(q):                                                  # picture -> board frame, for everything from the frame's upper edge up
        return cx - (PX_CX - q[0]) * sx, top + (PX_TOP - q[1]) * sy

    def mirror(poly):
        return ccw([(2 * cx - x, y) for x, y in poly])

    # ---- frame outline: cut upper corners, wide cheeks, step inward at mid height, cut lower corners, chin
    cut, step, low = float(st.frame_cut), float(st.frame_step), float(st.frame_cut_low)
    y_step = op["y1"] - (970 - PX_OPEN[0]) / (PX_OPEN[1] - PX_OPEN[0]) * (op["y1"] - op["y0"]) + 0.6
    y_bot = op["y0"] - float(st.frame_bottom)
    chin_w, chin_h = 72 * sx, float(st.chin_h)
    left = [(cx - chin_w, y_bot), (fx + step + low, y_bot), (fx + step, y_bot + low), (fx + step, y_step - step), (fx, y_step), (fx, top - cut), (fx + cut, top)]
    frame = ccw(left + [(2 * cx - x, y) for x, y in reversed(left)] + [(cx, y_bot - chin_h)])
    # ---- horns and chevron
    horn_l = ccw([at(q) for q in HORN])
    chev = [at(q) for q in CHEVRON]
    # the chevron's tip: its place in the opening counts, not the stretch of the part above
    chev[0] = (cx, op["y1"] - float(st.chevron_dip))
    chevron = ccw([chev[0], chev[1], chev[2], chev[3], (2 * cx - chev[2][0], chev[2][1]), (2 * cx - chev[1][0], chev[1][1])])
    outer = union(union(union(frame, horn_l), mirror(horn_l)), chevron)
    # ---- recess in the black face: the outline plus the gap; inside, the black island round the window stays
    island = grow_rrect(op, -gap)
    y_in = op["y1"] - gap
    tip = [(cx, chev[0][1] - gap * 1.6)]
    slope = (chev[1][0] - chev[0][0]) / (chev[1][1] - chev[0][1])          # dx per dy of the chevron's lower edge
    reach = y_in + 0.5 - tip[0][1]
    tip += [(cx - slope * reach, y_in + 0.5), (cx + slope * reach, y_in + 0.5)]
    ridge = [at(q) for q in RIDGE]
    recess = offset(outer, gap)
    bevel_y = float(d["out_y1"]) - float(st.front_bevel)
    ribs = _seat_ribs(st, cx, outer, op, bevel_y - 0.1, bevel_y + float(st.recess_d))      # under the horns they run up to the bevel of the top edge
    g = float(st.seat_rib_gap)
    return {"cx": cx, "outer": outer, "frame": frame, "opening": op, "horn_left": horn_l, "horn_right": mirror(horn_l), "chevron": chevron,
            "ridge_left": ridge, "ridge_right": [(2 * cx - x, y) for x, y in ridge],
            "recess": recess, "island": island, "tip_recess": ccw(tip),
            # ribs left standing in the recess, and the grooves for them in the underside of the gold part: (x0, x1, y0, y1)
            "ribs": ribs, "rib_grooves": [(x0 - g, x1 + g, y0 - g, y1 + g) for x0, x1, y0, y1 in ribs], "rib_groove_top_z": float(d["z_front_out"]) - float(st.recess_d) + float(st.seat_groove_d),
            "recess_z": float(d["z_front_out"]) - float(st.recess_d), "under_z": float(d["z_front_out"]) - float(st.recess_d), "face_z": float(d["z_front_out"]),
            "frame_top_z": float(d["z_front_out"]) + 1.6, "chevron_top_z": float(d["z_front_out"]) + 3.0, "horn_ridge_z": float(d["z_front_out"]) + 3.4,
            "bevel_start_y": bevel_y, "foot": float(st.foot), "lit_top_y": float(p.oled.lit_yc) + float(p.oled.lit_h) / 2,
            "scale": (sx, sy), "picture_to_mm": at, "horn_tip_y": max(y for _, y in horn_l), "groove_edge_x": groove_in}


def _seat_ribs(st, cx, gold, opening, y_max, y_edge):
    """Thin ribs that stay standing in the crown's recess, up to the level of the face: (x0, x1, y0, y1).  Printed face down
    the recess floor is a bridge; the ribs keep every bridge short, and they lock the crown in place (it has matching,
    wider grooves).  gold = outline of the crown, opening = its window.  A long bar runs above and below the window and down
    behind both cheeks, branches go from it into the wide places.  Every groove stays seat_rib_wall inside the gold, so none
    shows from outside: the ribs are shortened until that is so.  Where a horn crosses the top edge, the rib under it gets a
    side step up to y_edge: the outermost lines of the front would hang free over the whole width of the horn there."""
    w, pitch, gap, wall, root = float(st.seat_rib_w), float(st.seat_rib_pitch), float(st.seat_rib_gap), float(st.seat_rib_wall), 0.45
    top, bot = opening["y1"] + wall + gap, opening["y0"] - wall - gap            # inner edges of the bars
    left = opening["x0"] - wall - gap
    edges = list(zip(gold, gold[1:] + gold[:1]))

    def apart(p, a, b):
        """Distance from the point p to the line piece a-b."""
        dx, dy = b[0] - a[0], b[1] - a[1]
        t = max(0.0, min(1.0, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / (dx * dx + dy * dy)))
        return math.hypot(p[0] - a[0] - t * dx, p[1] - a[1] - t * dy)

    def fits(x0, x1, y0, y1):
        """Does the groove for this rib keep `wall` of gold all round (the window side is taken care of by top / bot / left)?"""
        q = [(x0 - gap, y0 - gap), (x1 + gap, y0 - gap), (x1 + gap, y1 + gap), (x0 - gap, y1 + gap)]
        for (ax, ay), (bx, by) in edges:                             # no corner of the outline inside the groove, no edge too close
            if q[0][0] - wall < ax < q[1][0] + wall and q[0][1] - wall < ay < q[2][1] + wall and \
                    math.hypot(max(q[0][0] - ax, 0, ax - q[1][0]), max(q[0][1] - ay, 0, ay - q[2][1])) < wall - 1e-9:
                return False
            if any(apart(c, (ax, ay), (bx, by)) < wall - 1e-9 for c in q):
                return False
            for (cx_, cy_), (dx_, dy_) in zip(q, q[1:] + q[:1]):     # the outline runs right through the groove
                side = lambda px, py, a=(ax, ay), b=(bx, by): (b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0])
                other = lambda px, py, a=(cx_, cy_), b=(dx_, dy_): (b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0])
                if side(cx_, cy_) * side(dx_, dy_) < 0 and other(ax, ay) * other(bx, by) < 0:
                    return False
        inside = 0                                                    # one corner inside the outline: the whole groove is
        x, y = q[0]
        for (ax, ay), (bx, by) in edges:
            if (ay > y) != (by > y) and x < ax + (y - ay) / (by - ay) * (bx - ax):
                inside ^= 1
        return bool(inside)

    def longest(make, reach):
        """The longest make(length) that fits, trying lengths from `reach` down in steps of 0.05."""
        while reach > w and not fits(*make(reach)):
            reach -= 0.05
        return make(round(reach, 4)) if reach > w else None

    out = [longest(lambda r: (cx - r, cx + r, top, top + w), 40.0), longest(lambda r: (cx - r, cx + r, bot - w, bot), 40.0)]      # the bars above and below
    cheek = longest(lambda r: (left - w, left, top + root - r, top + root), top - bot)                                          # behind the cheeks
    if cheek:
        out += [cheek, (2 * cx - left, 2 * cx - left + w, cheek[2], cheek[3])]
    for i in range(int((cx - left) / pitch + 0.5)):                                                                              # branches up into the crown
        tries = [longest(lambda r, x=(i + 0.5) * pitch + aside: (cx - x - w / 2, cx - x + w / 2, top + w - root, top + w + r), y_max - top - w)
                 for aside in (0, -0.2, 0.2, -0.4, 0.4, -0.6, 0.6, -0.8, 0.8)]                                                       # a little aside if it can get longer there
        r = max((q for q in tries if q), key=lambda q: q[3] - 0.3 * abs(cx - (i + 0.5) * pitch - (q[0] + q[1]) / 2), default=None)
        if r and r[3] > top + w + 1.0:
            out += [r, (2 * cx - r[1], 2 * cx - r[0], r[2], r[3])]
            if y_edge - 1.5 < r[3] < y_edge - 0.3:
                steps = [longest(lambda n, x=x: (*x, r[3] - 1.0, r[3] - 1.0 + n), y_edge - r[3] + 1.0) for x in ((r[0] - 1.1, r[0] + 0.25), (r[1] - 0.25, r[1] + 1.1))]
                e = max((q for q in steps if q), key=lambda q: q[3], default=None)
                if e and e[3] > r[3] + 0.3:
                    out += [e, (2 * cx - e[1], 2 * cx - e[0], e[2], e[3])]
    out.append(longest(lambda r: (cx - w / 2, cx + w / 2, bot - w - r, bot - w + root), 10.0))                                    # one down into the chin
    return [r for r in out if r]


def _rings(p, d):
    """Gold rings round the buttons, the recess they sit in, and the square button hole (or finger dish) inside them.  A ring is
    L-shaped: its foot stands in the recess, its top reaches ring_lip further in, over the black rim that stands round the hole.
    Four small ribs cross each recess; the foot has notches for them."""
    st, k = p.style, p.case
    b = p.btn
    names = (("left", b.left_x, b.left_y), ("mid", b.mid_x, b.mid_y), ("right", b.right_x, b.right_y))
    pitch = min(abs(float(names[i + 1][1]) - float(names[i][1])) for i in range(2))
    w, h = min(float(st.ring_w), pitch - 2 * float(st.gap) - 1.6), float(st.ring_h)
    gap, band, zf = float(st.gap), float(st.ring_band), float(d["z_front_out"])
    out = []
    for name, x, y in names:
        x, y = float(x), float(y)
        outer = rrect(x - w / 2, x + w / 2, y - h / 2, y + h / 2, float(st.ring_r))
        inner = grow_rrect(outer, -band)
        foot = grow_rrect(inner, float(st.ring_lip))
        r_in = grow_rrect(foot, -float(st.ring_seat))
        mouth = grow_rrect(r_in, -float(st.key_lip))
        mouth["r"] = float(st.key_r)
        # one rib across the recess in the middle of each side: it ties the black rim to the face from the first printed layer on and
        # keeps the lines over the recess short; the foot of the ring has wider notches there
        r_out, rw, rg = grow_rrect(outer, gap), float(st.seat_rib_w) / 2, float(st.seat_rib_gap)
        ribs = [(x - rw, x + rw, r_out["y0"] - 0.2, r_in["y0"] + 0.2), (x - rw, x + rw, r_in["y1"] - 0.2, r_out["y1"] + 0.2),
                (r_out["x0"] - 0.2, r_in["x0"] + 0.2, y - rw, y + rw), (r_in["x1"] - 0.2, r_out["x1"] + 0.2, y - rw, y + rw)]
        notches = [(x - rw - rg, x + rw + rg, outer["y0"] - 0.5, foot["y0"] + 0.1), (x - rw - rg, x + rw + rg, foot["y1"] - 0.1, outer["y1"] + 0.5),
                   (outer["x0"] - 0.5, foot["x0"] + 0.1, y - rw - rg, y + rw + rg), (foot["x1"] - 0.1, outer["x1"] + 0.5, y - rw - rg, y + rw + rg)]
        run = float(k.dish_depth) * math.tan(math.radians(float(k.dish_angle)))
        floor = grow_rrect(mouth, -run)
        out.append({"name": name, "cx": x, "cy": y, "ribs": ribs, "notches": notches, "outer": outer, "inner": inner, "foot_inner": foot, "recess_outer": grow_rrect(outer, gap), "recess_inner": r_in,
                    "mouth": mouth, "floor": floor, "collar": grow_rrect(mouth, float(st.collar_margin)),
                    "cap": grow_rrect(mouth, -float(k.cap_gap)), "flange": grow_rrect(mouth, float(k.cap_flange_w) - float(k.cap_gap)),
                    "under_z": zf - float(st.recess_d) + float(st.bar_glue), "top_z": zf + float(st.ring_top), "face_z": zf})
    return out


def _side(p, d, body):
    """Waist brackets.  In u (outward from the waist wall): gold bar outside the wall, slanted ends over the face, green strip."""
    st = p.style
    wy0, wy1, gap = d["waist_y0"], d["waist_y1"], float(st.gap)
    a, sw = float(st.strip_in), float(st.strip_w)
    gw = sw + 2 * gap                                            # groove width
    zf = float(d["z_front_out"])
    e0, e1, eg = gap * S2, (gap + sw) * S2, gw * S2             # the slanted band, measured along Y from the flank line
    uj = -float(st.strip_joint)                                  # where gold and green meet, on the band's middle line
    out = {}
    for side in ("left", "right"):
        X = body["x"][side]
        up, dn = (lambda u, e: wy1 + u - e), (lambda u, e: wy0 - u + e)
        i, o = -(a + gw / 2), -(a - gw / 2)                      # inner / outer edge of the groove's upright part
        groove = [(X(0.5), up(0.5, 0)), (X(i), up(i, 0)), (X(i), dn(i, 0)), (X(0.5), dn(0.5, 0)), (X(0.5), dn(0.5, eg)), (X(o), dn(o, eg)), (X(o), up(o, eg)), (X(0.5), up(0.5, eg))]

        def end(e, shift):                                       # point of the butt joint on the band edge e; shift < 0 = the green side
            return uj + (e - eg / 2) / 2 + shift

        F = lambda u, y: (float(X(u)), float(y))                 # noqa: E731
        g0, g1, js = float(st.bar_glue), float(st.bar_out), 0.05 / S2
        ga, gb, ra, rb = end(e0, js), end(e1, js), end(e0, -js), end(e1, -js)
        gold = [F(g1, up(g1, e0)), F(ga, up(ga, e0)), F(gb, up(gb, e1)), F(g0, up(g0, e1)), F(g0, dn(g0, e1)), F(gb, dn(gb, e1)), F(ga, dn(ga, e0)), F(g1, dn(g1, e0))]
        bar = [F(g1, up(g1, e0)), F(g0, up(g0, e0)), F(g0, dn(g0, e0)), F(g1, dn(g1, e0))]
        si, so = -(a + sw / 2), -(a - sw / 2)
        green = [F(ra, up(ra, e0)), F(si, up(si, e0)), F(si, dn(si, e0)), F(ra, dn(ra, e0)), F(rb, dn(rb, e1)), F(so, dn(so, e1)), F(so, up(so, e1)), F(rb, up(rb, e1))]
        out[side] = {"groove": ccw_v(groove), "gold": ccw(gold), "gold_bar": ccw(bar), "green": ccw(green), "wall_x": float(X(0)),
                     "floor_z": zf - float(st.strip_groove_d), "bar_z0": float(d["z_split"]) + 0.2, "face_z": zf, "gold_top_z": zf + float(st.side_top), "green_top_z": zf + float(st.side_top) / 2,
                     "rib": float(st.strip_rib), "groove_inner_x": float(X(i))}
    return out


def hexagon_holes(cx, cy, pitch, rings=3, corners=False):
    """Centres of a hexagonal hole pattern with a column along Y through the middle, nearest first."""
    out = []
    for q in range(-rings, rings + 1):
        for r in range(-rings, rings + 1):
            if abs(q + r) > rings:
                continue
            ring = max(abs(q), abs(r), abs(q + r))
            if not corners and ring == rings and 0 in (q, r, q + r):
                continue
            out.append((cx + pitch * q * math.sqrt(3) / 2, cy + pitch * (r + q / 2)))
    return sorted(out, key=lambda h: (round(math.hypot(h[0] - cx, h[1] - cy), 6), h))


def _back(p, d, body):
    st, k = p.style, p.case
    n = float
    zb, ft, eng = n(d["z_back_out"]), n(k.face_t), n(st.engrave_d)
    # ---- panel line: parallel to the whole outline (waists too), open beside the charge-LED hole
    i0 = n(st.back_bevel) + n(st.line_land)
    i1 = i0 + n(st.line_w)
    a, b_ = offset(body["outline"], -i0), offset(body["outline"], -i1)
    led = (n(d["led"]["x"]), n(d["led"]["y"]))
    led_r = n(k.led_hole_d) / 2 + n(k.edge_relief)
    led_on = n(k.led_hole_on) >= 0.5
    # start at the lower end of the left waist (point 13 of the outline) and go round to its upper end (point 12)
    order = list(range(13, 16)) + list(range(0, 13))
    x0, x1 = a[13][0], b_[13][0]
    hit = led_on and x0 - led_r - 0.7 < led[0] < x1 + led_r + 0.7 and a[13][1] < led[1] < a[12][1]
    h = led_r + 0.9
    if hit:
        path = lambda q, x: [(x, max(led[1] - h, q[13][1] + 0.1))] + [q[i] for i in order] + [(x, min(led[1] + h, q[12][1] - 0.1))]      # noqa: E731
        lines = [_band(path(a, x0), path(b_, x1))]
        loops = None
    else:
        lines, loops = [], (a, b_)
    # ---- microphone grille
    mx, my = n(d["mic_port"]["x"]), n(d["mic_port"]["y"])
    hd, pitch = n(k.mic_hole_d), n(k.mic_hole_pitch)
    holes = hexagon_holes(mx, my, pitch)
    through = [q for q in holes if math.hypot(q[0] - mx, q[1] - my) + hd / 2 <= n(k.mic_tube_id) / 2 + 1e-9]
    blind = [q for q in holes if q not in through]
    r_in = max(math.hypot(q[0] - mx, q[1] - my) for q in holes) + hd / 2 + 0.5
    grille = {"cx": mx, "cy": my, "through": through, "blind": blind, "hole_d": hd, "blind_depth": n(st.blind_d), "ring_r0": r_in, "ring_r1": r_in + n(st.line_w), "ring_depth": eng}
    # ---- corner marks (look like screw holes)
    m = n(st.mark_inset)
    ox0, ox1, oy0, oy1 = (n(d[q]) for q in ("out_x0", "out_x1", "out_y0", "out_y1"))
    marks = [(ox0 + m, oy0 + m), (ox1 - m, oy0 + m), (ox1 - m, oy1 - m), (ox0 + m, oy1 - m)]
    # deep enough to look like dark holes, but the pad behind them stays 0.5 clear of the deepest part on the board
    mark_depth = max(n(st.blind_d), min(n(st.mark_deep), n(d["d_back_in"]) - n(p.ant.d_max) + ft - 1.3))
    # ---- what the artwork has to respect
    t, sl, land = d["tab"], n(k.boot_tab_slot), n(st.art_land)
    er = n(k.edge_relief)
    y0, y1, xf, xh = n(t["y0"]), n(t["y1"]), n(t["x_free"]), n(t["x_hinge"])
    keep = [
        {"name": "BOOT slot", "kind": "slot", "note": "through the face, chamfered; U round the flap: outside this rectangle and inside 'BOOT flap' is free",
         "outer": (xf - sl - er, xh + sl + er, y0 - 2 * sl + 0.1 - er, y1 + 2 * sl - 0.1 + er), "inner": (xf + er, xh, y0 + er, y1 - er), "face_left": 0.0},
        {"name": "BOOT flap", "kind": "rect", "rect": (xf + er, xh - n(k.boot_hinge_len) - 0.5, y0 + er, y1 - er), "note": "may be engraved, at most engrave_d deep; three V grooves lie at X %s" %
         ", ".join(f"{n(d['boot_pin']['x']) + n(k.boot_groove_pitch) * i:.2f}" for i in (-1, 0, 1)), "face_left": ft - eng, "may_engrave": True},
        {"name": "BOOT hinge", "kind": "rect", "rect": (xh - n(k.boot_hinge_len) - 0.5, xh + 0.5, y0 - sl, y1 + sl), "note": f"only {n(k.boot_hinge_t):g} thick: never engrave", "face_left": n(k.boot_hinge_t)},
        {"name": "RESET hole", "kind": "circle", "cx": n(d["reset"]["x"]), "cy": n(d["reset"]["y"]), "r": n(k.reset_hole_d) / 2 + er, "note": "a ring node may go round it", "face_left": 0.0},
        {"name": "microphone grille", "kind": "circle", "cx": mx, "cy": my, "r": grille["ring_r1"], "note": "disc outline included", "face_left": ft - n(st.blind_d)}]
    if led_on:
        keep.append({"name": "LED hole", "kind": "circle", "cx": led[0], "cy": led[1], "r": led_r, "note": "a ring node may go round it; the panel line is open there", "face_left": 0.0})
    keep += [{"name": f"corner mark {i}", "kind": "circle", "cx": x, "cy": y, "r": n(st.mark_d) / 2 + n(st.mark_rim), "note": "blind, a pad behind it", "face_left": max(0.8, ft - mark_depth)} for i, (x, y) in enumerate(marks)]
    keep.append({"name": "panel line", "kind": "inside_polygon", "polygon": offset(body["outline"], -(i1 + land)), "note": "all artwork stays inside this polygon", "face_left": ft - eng})
    return {"face_z": zb, "floor_t": ft, "engrave_d": eng, "engrave_top_z": zb + eng, "left_under_engraving": ft - eng, "min_left": 0.8, "land": land,
            "panel_line": lines, "panel_line_loops": loops, "line_inset": (i0, i1), "area": offset(body["outline"], -(i1 + land)), "grille": grille,
            "corner_marks": marks, "mark_d": n(st.mark_d), "mark_depth": mark_depth, "keepouts": keep}


def layout(p, d):
    """All shared outlines and levels; see the head of this file."""
    st = p.style
    body = _body(p, d)
    front = {"face_z": float(d["z_front_out"]), "bevel": float(st.front_bevel), "panel_line_depth": float(st.engrave_d), "engrave_d": float(st.engrave_d), **_front_line(p, d, body)}
    crown = _crown(p, d)
    rings = _rings(p, d)
    side = _side(p, d, body)
    # ---- labels: centred between the ring recess and the panel line
    labels = []
    y_line = float(d["out_y0"]) + front["line_inset"][1]
    for q in rings:
        y_ring = q["recess_outer"]["y0"]
        room = y_ring - y_line
        land = float(st.label_land)
        labels.append({"name": q["name"], "text": TEXTS[q["name"]], "cx": q["cx"], "cy": (y_ring + y_line) / 2, "max_w": q["outer"]["x1"] - q["outer"]["x0"], "max_h": room - 2 * land,
                       "y_ring": y_ring, "y_line": y_line, "z_face": front["face_z"], "z_floor": front["face_z"] - float(st.engrave_d)})
    return {"cx": crown["cx"], "gap": float(st.gap), "body": body, "front": front, "crown": crown, "rings": rings, "labels": labels, "side": side, "back": _back(p, d, body)}
