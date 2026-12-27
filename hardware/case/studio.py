#!/usr/bin/env python3
"""Studio pictures of the case: light, soft shadow, metal, glow and ink lines, on a blueprint background like the owner's image.
Needs only numpy and PIL.  It reads exported meshes and changes nothing about the model.

    python3 studio.py job.json

job = {"meshes": [{"stl": path, "material": name, "move": [dx, dy, dz]}, ...],
       "camera": {"kind": "flat", "target": [x,y,z], "right": [..], "up": [..], "width_mm": w}
              or {"kind": "persp", "target": [x,y,z], "eye": [x,y,z], "up": [..], "fov": degrees}
              + optional "fit": free margin (0.06 = 6 % of the picture): moves and zooms so that everything fills the picture,
       "size": [width, height] in pixels, "out": path of the PNG}
build_case.py writes such jobs and runs three at a time.  Materials: see MATERIALS."""
import json
import math
import sys

import numpy as np
from PIL import Image, ImageFilter


def srgb(h):
    c = np.array([int(h[i:i + 2], 16) / 255 for i in (1, 3, 5)])
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def norm(v):
    v = np.asarray(v, float)
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-12)


# colour (linear), kind, gloss
MATERIALS = {
    "black": dict(col=srgb("#161a1e"), metal=0.0, spec=0.030, gloss=18),
    "gold": dict(col=srgb("#e4bb5e"), metal=1.0, spec=1.0, gloss=30),
    "gold_paint": dict(col=srgb("#d9b154"), metal=0.55, spec=0.6, gloss=18),
    "green": dict(col=srgb("#2ee67a"), metal=0.0, spec=0.03, gloss=20, glow=0.95),
    "green_paint": dict(col=srgb("#2ee67a"), metal=0.0, spec=0.02, gloss=20, glow=0.55),
    "screen": dict(col=srgb("#060c16"), metal=0.0, spec=0.02, gloss=160),
    "glass": dict(col=srgb("#07090e"), metal=0.0, spec=0.03, gloss=90),
    "plunger": dict(col=srgb("#1d2025"), metal=0.0, spec=0.05, gloss=40),
    "metal": dict(col=srgb("#b9bdc4"), metal=0.8, spec=0.9, gloss=50),
    "board": dict(col=srgb("#b98d4f"), metal=0.0, spec=0.03, gloss=10),
    "dark": dict(col=srgb("#050608"), metal=0.0, spec=0.0, gloss=10),       # the inside of the case, seen through its slots
}


def camera_flat(target, right, up, width_mm, size):
    """Straight-on (parallel) camera: right / up = world directions of the picture's axes; width_mm = width of the picture."""
    r, u = norm(right), norm(up)
    return dict(kind="flat", t=np.array(target, float), r=r, u=u, back=np.cross(r, u), scale=size[0] / width_mm, size=size)


def camera_persp(target, eye, up, fov_deg, size):
    t, e = np.array(target, float), np.array(eye, float)
    b = norm(e - t)
    r = norm(np.cross(np.asarray(up, float), b))
    return dict(kind="persp", t=t, e=e, r=r, u=np.cross(b, r), back=b, f=size[0] / 2 / math.tan(math.radians(fov_deg) / 2), size=size)


def fit(cam, P, margin=0.06):
    """Moves the picture and zooms so that the points P fill it, with a free margin (part of the shorter side) all round."""
    W, H = cam["size"]
    q = project(cam, P, 1)[:, :2]
    lo, hi = q.min(0), q.max(0)
    free = margin * min(W, H)
    k = min((W - 2 * free) / (hi[0] - lo[0]), (H - 2 * free) / (hi[1] - lo[1]))
    x, y = cam.get("mid", (W / 2, H / 2))
    mid = (W / 2 - ((lo[0] + hi[0]) / 2 - x) * k, H / 2 - ((lo[1] + hi[1]) / 2 - y) * k)
    zoom = {"scale": cam["scale"] * k} if cam["kind"] == "flat" else {"f": cam["f"] * k}
    return dict(cam, mid=mid, **zoom)


def project(cam, P, ss):
    """World points -> (x, y in pixels of the supersampled picture, nearness: larger = closer)."""
    mx, my = (v * ss for v in cam.get("mid", (cam["size"][0] / 2, cam["size"][1] / 2)))
    if cam["kind"] == "flat":
        q = P - cam["t"]
        k = cam["scale"] * ss
        return np.stack([mx + (q @ cam["r"]) * k, my - (q @ cam["u"]) * k, q @ cam["back"]], -1)
    q = P - cam["e"]
    z = -(q @ cam["back"])
    k = cam["f"] * ss / z
    return np.stack([mx + (q @ cam["r"]) * k, my - (q @ cam["u"]) * k, 1.0 / z], -1)          # 1/z is linear on the screen


def raster(S, W, H, chunk=6_000_000):
    """z-buffer of screen triangles S (n, 3, 3).  Returns (triangle index per pixel or -1, nearness).  Works row by row: only
    pixels that a triangle really covers are touched, whatever its shape."""
    zb = np.full(W * H, -np.inf, np.float32)
    ib = np.full(W * H, -1, np.int32)
    S = np.take_along_axis(S, np.argsort(S[:, :, 1], axis=1)[:, :, None], 1)               # corners a, b, c from top to bottom
    a, b, c = S[:, 0], S[:, 1], S[:, 2]
    det = (b[:, 0] - a[:, 0]) * (c[:, 1] - a[:, 1]) - (c[:, 0] - a[:, 0]) * (b[:, 1] - a[:, 1])
    j0 = np.clip(np.ceil(a[:, 1] - 0.5), 0, H).astype(np.int64)
    j1 = np.clip(np.floor(c[:, 1] - 0.5), -1, H - 1).astype(np.int64)
    rows = np.where((np.abs(det) > 1e-9) & (S[:, :, 0].max(1) > 0) & (S[:, :, 0].min(1) < W), np.maximum(j1 - j0 + 1, 0), 0)
    det = np.where(np.abs(det) > 1e-9, det, 1.0)
    gx = ((b[:, 2] - a[:, 2]) * (c[:, 1] - a[:, 1]) - (c[:, 2] - a[:, 2]) * (b[:, 1] - a[:, 1])) / det      # slope of the nearness along x and y
    gy = ((c[:, 2] - a[:, 2]) * (b[:, 0] - a[:, 0]) - (b[:, 2] - a[:, 2]) * (c[:, 0] - a[:, 0])) / det
    lo, hi = S[:, :, 2].min(1), S[:, :, 2].max(1)
    ends = np.cumsum(rows)
    first = 0
    n = len(S)
    while first < n:                                                                       # a batch of triangles with at most 1.5 million rows
        done = ends[first - 1] if first else 0
        last = max(int(np.searchsorted(ends, done + 1_500_000, side="right")), first + 1)
        k = np.repeat(np.arange(first, last), rows[first:last])
        start = np.repeat(ends[first:last] - rows[first:last] - done, rows[first:last])
        y = j0[k] + (np.arange(len(k)) - start)
        first = last
        if not len(k):
            continue
        yc = y + 0.5
        A, B_, C = a[k], b[k], c[k]
        with np.errstate(divide="ignore", invalid="ignore"):
            x_long = A[:, 0] + (yc - A[:, 1]) / (C[:, 1] - A[:, 1]) * (C[:, 0] - A[:, 0])
            upper = A[:, 0] + (yc - A[:, 1]) / (B_[:, 1] - A[:, 1]) * (B_[:, 0] - A[:, 0])
            lower = B_[:, 0] + (yc - B_[:, 1]) / (C[:, 1] - B_[:, 1]) * (C[:, 0] - B_[:, 0])
        x_short = np.where(yc < B_[:, 1], upper, lower)
        x_short = np.where(np.isfinite(x_short), x_short, B_[:, 0])
        i0 = np.clip(np.ceil(np.minimum(x_long, x_short) - 0.5 - 1e-6), 0, W).astype(np.int64)
        i1 = np.clip(np.floor(np.maximum(x_long, x_short) - 0.5 + 1e-6), -1, W - 1).astype(np.int64)
        wide = np.maximum(i1 - i0 + 1, 0)
        keep = wide > 0
        k, y, yc, i0, wide = k[keep], y[keep], yc[keep], i0[keep], wide[keep]
        z0 = a[k, 2] + gx[k] * (i0 + 0.5 - a[k, 0]) + gy[k] * (yc - a[k, 1])               # nearness at the first pixel of the row
        sums = np.cumsum(wide)
        r = 0
        while r < len(k):
            base = sums[r - 1] if r else 0
            e = max(int(np.searchsorted(sums, base + chunk, side="right")), r + 1)
            w = wide[r:e]
            step = np.arange(int(w.sum())) - np.repeat(sums[r:e] - w - base, w)
            kk = np.repeat(k[r:e], w)
            z = np.clip(np.repeat(z0[r:e], w) + np.repeat(gx[k[r:e]], w) * step, lo[kk], hi[kk]).astype(np.float32)
            pix = np.repeat(y[r:e] * W + i0[r:e], w) + step
            np.maximum.at(zb, pix, z)
            m = z == zb[pix]
            ib[pix[m]] = kk[m]
            r = e
    return ib.reshape(H, W), zb.reshape(H, W)


KEY = norm([-0.55, 0.62, 0.95])              # in camera axes (right, up, toward the viewer): light from the upper left, like the image
FILL = norm([0.75, 0.15, 0.7])
RIM = norm([0.3, 0.9, -0.15])
KEY32, FILL32, RIM32 = (q.astype(np.float32) for q in (KEY, FILL, RIM))


def blur(a, r, times=1):
    """Box blur of a float picture (H, W) or (H, W, c) with radius r pixels, along both axes, repeated."""
    r = max(int(round(r)), 1)
    for _ in range(times):
        for ax in (0, 1):
            pad = [(0, 0)] * a.ndim
            pad[ax] = (r + 1, r)
            c = np.cumsum(np.pad(a, pad, mode="edge"), axis=ax, dtype=np.float64)
            n = a.shape[ax]
            hi, lo = np.arange(2 * r + 1, 2 * r + 1 + n), np.arange(0, n)
            a = ((np.take(c, hi, axis=ax) - np.take(c, lo, axis=ax)) / (2 * r + 1)).astype(np.float32)
    return a


def resize(a, size):
    """Bilinear resize of a float picture to size = (W, H)."""
    if a.ndim == 3:
        return np.stack([resize(a[..., c], size) for c in range(a.shape[2])], -1)
    return np.asarray(Image.fromarray(a.astype(np.float32)).resize(size, Image.BILINEAR))


def environment(R, gloss):
    """Brightness of the studio in direction R (camera axes), softened for the material's gloss."""
    KEY, FILL, RIM = KEY32, FILL32, RIM32
    y = R[..., 1]
    g = 0.03 + 0.24 * np.clip(y * 0.5 + 0.5, 0, 1) ** 1.6
    soft = 1.0 / gloss
    k = 1 / (0.16 + soft)                                      # a wide lamp: facets turned to the upper left are light, those turned away dark, like in the image
    g = g + 1.45 * np.exp(k * (R @ KEY - 1))
    g = g + 0.05 * np.exp(1.3 * k * (R @ FILL - 1))
    g = g + 0.55 * np.exp(1.6 * k * (R @ RIM - 1))
    return g


class Scene:
    def __init__(self):
        self.parts = []

    def add(self, tris, material, name=None):
        t = np.asarray(tris, float)
        n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
        good = np.linalg.norm(n, axis=1) > 1e-12
        self.parts.append((t[good], norm(n[good]), material, name or material))
        return self

    def render(self, path, cam, ss=2, background="blueprint", ink=True, shadow=True, glow=True, exposure=1.0, grid_mm=10.0):
        T = np.concatenate([p[0] for p in self.parts])
        N = np.concatenate([p[1] for p in self.parts])
        pid = np.concatenate([np.full(len(p[0]), i) for i, p in enumerate(self.parts)])
        W, H = cam["size"][0] * ss, cam["size"][1] * ss
        S = project(cam, T.reshape(-1, 3), ss).reshape(-1, 3, 3)
        toward = (N * (cam["back"] if cam["kind"] == "flat" else cam["e"] - T.mean(1))).sum(1) > 0
        T_all, N_all = T, N
        T, N, pid, S = T[toward], N[toward], pid[toward], S[toward]                        # closed bodies: faces turned away are never seen
        ib, zb = raster(S, W, H)
        hit = ib >= 0
        # ---- world position and normal of every pixel
        mx, my = (v * ss for v in cam.get("mid", (cam["size"][0] / 2, cam["size"][1] / 2)))
        iy, ix = np.nonzero(hit)
        px, py = (ix + 0.5 - mx), (iy + 0.5 - my)
        if cam["kind"] == "flat":
            k = cam["scale"] * ss
            P = cam["t"] + (px / k)[:, None] * cam["r"] - (py / k)[:, None] * cam["u"] + zb[hit][:, None] * cam["back"]
            V = np.broadcast_to(cam["back"], P.shape)
            mm_px = 1 / k
            depth = np.where(hit, zb, -1e3).astype(np.float32)
        else:
            z = 1.0 / zb[hit]
            k = cam["f"] * ss
            P = cam["e"] + ((px * z / k)[:, None] * cam["r"] - (py * z / k)[:, None] * cam["u"] - z[:, None] * cam["back"])
            V = norm(cam["e"] - P)
            mm_px = float(np.median(z)) / k
            depth = np.full((H, W), -1e3, np.float32)
            depth[hit] = -z
        P, V = P.astype(np.float32), V.astype(np.float32)                                    # half the memory, twice the speed
        tri = ib[hit]
        n = N[tri].astype(np.float32)
        n = np.where((n * V).sum(1, keepdims=True) < 0, -n, n)
        M = np.stack([cam["r"], cam["u"], cam["back"]], 1).astype(np.float32)                 # world -> camera axes
        nc, vc = n @ M, V @ M
        part = pid[tri]
        # ---- ambient occlusion from the depth picture, at half size
        h = 2
        D = depth[::h, ::h]
        ao = np.zeros_like(D)
        dirs = 14
        radii = [r for r in (0.5, 1.1, 2.2, 4.2, 7.5)]
        for q in range(dirs):
            a_ = math.pi * 2 * (q + 0.35) / dirs
            top = np.zeros_like(D)
            for r in radii:
                dx, dy = int(round(math.cos(a_) * r / mm_px / h)), int(round(math.sin(a_) * r / mm_px / h))
                if dx == 0 and dy == 0:
                    continue
                sh = np.roll(D, (-dy, -dx), (0, 1))
                dz = sh - D
                far = np.hypot(dx, dy) * h * mm_px
                s = dz / np.sqrt(dz * dz + far * far)
                s = np.where(dz > 14, 0, s)
                np.maximum(top, s * (1 - 0.06 * r), out=top)
            ao += top
        ao = 1 - np.clip(ao / dirs, 0, 1)
        ao = resize(blur(ao, 1), (W, H))[hit]
        ao = np.clip(ao, 0.0, 1) ** 1.25
        # ---- shadow of the key light
        lit = np.ones(len(P), np.float32)
        Lw = M @ KEY
        if shadow:
            r2 = norm(np.cross([0.13, 0.31, 0.94] if abs(Lw[2]) < 0.9 else [0, 1, 0], Lw))
            u2 = np.cross(Lw, r2)
            A = T_all[N_all @ Lw > 0].reshape(-1, 3)
            sx, sy = A @ r2, A @ u2
            size = 2600
            sc = size / max(sx.max() - sx.min(), sy.max() - sy.min()) * 0.98
            f = lambda Q: np.stack([(Q @ r2 - sx.min()) * sc + 10, (Q @ u2 - sy.min()) * sc + 10, Q @ Lw], -1)
            _, zs = raster(f(A).reshape(-1, 3, 3), size + 20, size + 20)
            q = f(P + n * 0.09).astype(np.float32)
            tot = np.zeros(len(P), np.float32)
            offs = [(r * math.cos(t_), r * math.sin(t_)) for r, m in ((0.0, 1), (0.16, 6), (0.34, 9)) for t_ in [2 * math.pi * i / m + r for i in range(m)]]
            for ox, oy in offs:
                sx_ = np.clip(q[:, 0] + ox * sc, 0, size + 19).astype(np.int32)
                sy_ = np.clip(q[:, 1] + oy * sc, 0, size + 19).astype(np.int32)
                tot += (q[:, 2] + 0.10 >= zs[sy_, sx_])
            lit = tot / len(offs)
        # ---- light
        ndl = np.clip(nc @ KEY32, 0, 1) * lit
        ndf = np.clip(nc @ FILL32, 0, 1)
        up = nc[:, 1] * 0.5 + 0.5
        diff = (1.55 * ndl + 0.42 * ndf + (0.34 + 0.30 * up) * ao)
        sky = np.clip(nc[:, 1], 0, 1) * (0.35 + 0.65 * ao)                   # light from above: the upper bevels of the black body stand out
        R = 2 * (nc * vc).sum(1, keepdims=True) * nc - vc
        fres = (1 - np.clip((nc * vc).sum(1), 0, 1)) ** 5
        out = np.zeros((len(P), 3), np.float32)
        glowmap = np.zeros((H, W, 3), np.float32)
        gl = np.zeros((len(P), 3), np.float32)
        for i, (_, _, mat, _) in enumerate(self.parts):
            m = part == i
            if not m.any():
                continue
            q = MATERIALS[mat]
            col = q["col"].astype(np.float32)
            env = environment(R[m], q["gloss"]) * (0.35 + 0.65 * ao[m]) * (0.55 + 0.45 * lit[m])
            spec = q["spec"] + (1 - q["spec"]) * fres[m] * 0.55
            if q["metal"] > 0:
                metal = (col[None] * (1.75 * env)[:, None] + 0.20 * col[None] * diff[m][:, None])
                plain = col[None] * diff[m][:, None] * 0.62 + (0.05 + 0.4 * fres[m] * 0.55)[:, None] * env[:, None]
                c_ = q["metal"] * metal + (1 - q["metal"]) * plain
            else:
                c_ = col[None] * (diff[m] + 1.5 * sky[m])[:, None] + (spec * env)[:, None]
            if q.get("glow"):
                c_ = c_ * (1 - q["glow"] * 0.6) + col[None] * q["glow"] * 1.25
                gl[m] = col[None] * q["glow"]
            out[m] = c_
        img = np.zeros((H, W, 3), np.float32)
        # ---- background
        if background == "blueprint":
            g = np.linspace(0, 1, H)[:, None, None]
            img[:] = srgb("#16253a") * (1 - g) + srgb("#0e1626") * g
            k = (cam["scale"] if cam["kind"] == "flat" else cam["f"] / np.linalg.norm(cam["e"] - cam["t"])) * ss
            for axis, mid in ((1, mx), (0, my)):
                pos = np.arange(-200, 200) * grid_mm * k + mid
                for q in pos:
                    q = int(round(q))
                    if 0 <= q < (W if axis == 1 else H) - ss:
                        sl = (slice(None), slice(q, q + ss)) if axis == 1 else (slice(q, q + ss), slice(None))
                        img[sl] = img[sl] * 0.82 + srgb("#6f8bb0") * 0.10
        elif isinstance(background, str):
            img[:] = srgb(background)
        img[hit] = out * exposure
        # ---- ink lines at outlines and steps, like the drawing
        if ink:
            pm = np.full((H, W), -1, np.int32)
            pm[hit] = part
            line = np.zeros((H, W), np.float32)
            nn = np.zeros((H, W, 3), np.float32)
            nn[hit] = nc
            flush = np.array([m.endswith("_paint") for _, _, m, _ in self.parts] + [False])       # inlays lie level with the black round them: no line there
            black = np.array([m == "black" for _, _, m, _ in self.parts] + [False])
            for dy, dx in ((0, 1), (1, 0), (1, 1), (1, -1)):
                q = np.roll(pm, (dy, dx), (0, 1))
                line = np.maximum(line, ((q != pm) & ~(flush[q] & black[pm]) & ~(flush[pm] & black[q])) * 1.0)
                dz = np.abs(np.roll(depth, (dy, dx), (0, 1)) - depth)
                line = np.maximum(line, np.clip((dz - 0.28) / 0.4, 0, 1) * 0.75)
            w = 2 * max(1, round(0.11 / mm_px)) + 1                                         # line about 0.22 mm wide on the model
            e = Image.fromarray((line * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(w)).filter(ImageFilter.GaussianBlur(0.4 * ss))
            e = np.asarray(e, np.float32) / 255
            img *= (1 - 0.9 * np.clip(e * 1.1, 0, 1))[..., None]
        # ---- glow of the green parts
        if glow and gl.any():
            glowmap[hit] = gl
            small = resize(glowmap, (W // 4, H // 4))
            for rad, amt in ((0.6, 0.35), (1.6, 0.30)):
                img += amt * resize(blur(small, rad / mm_px / 4 * 0.6, 3), (W, H))
        img = np.clip(img, 0, None)
        img = img * (1 + img / 6.0) / (1 + img)                             # soft shoulder
        img = np.clip(img * 1.22, 0, 1)
        img = np.where(img <= 0.0031308, img * 12.92, 1.055 * img ** (1 / 2.4) - 0.055)
        im = Image.fromarray((img * 255 + 0.5).astype(np.uint8)).resize(cam["size"], Image.LANCZOS)
        im.save(path)
        return path


def read_stl(path):
    """Triangles (n, 3, 3) of a binary STL."""
    with open(path, "rb") as f:
        f.seek(80)
        n = int(np.frombuffer(f.read(4), dtype="<u4")[0])
        rec = np.frombuffer(f.read(n * 50), dtype=np.dtype([("n", "<f4", 3), ("v", "<f4", (3, 3)), ("a", "<u2")]))
    return rec["v"].astype("f8")


def main(path):
    with open(path) as f:
        job = json.load(f)
    sc = Scene()
    for m in job["meshes"]:
        sc.add(read_stl(m["stl"]) + np.array(m.get("move", [0, 0, 0]), float), m["material"])
    c, size = job["camera"], tuple(job["size"])
    if c["kind"] == "flat":
        cam = camera_flat(c["target"], c["right"], c["up"], c["width_mm"], size)
    else:
        cam = camera_persp(c["target"], c["eye"], c["up"], c["fov"], size)
    if c.get("fit") is not None:
        cam = fit(cam, np.concatenate([p[0].reshape(-1, 3) for p in sc.parts]), c["fit"])
    print(sc.render(job["out"], cam))


if __name__ == "__main__":
    main(sys.argv[1])
