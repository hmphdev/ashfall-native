"""Hand-painted (procedural) tileable surface layers for the anime-styled world.

Every layer here is painted from scratch with numpy/PIL: soft value patches, a few confident vector
"brush" details (cracks, leaves, shingles, stones) and an ink-like dark edge where shapes meet. Nothing
is photographic, nothing is per-texel noise, and nothing bakes a strong light direction (the engine's
cel shader does the lighting). Each layer has a gentle normal map derived from its painted height field.

    surface_layers() -> {name: common.Layer}   # plaster, beam, planks, shingles, stone_wall, ...

    python3 tools/assets/stylized_surfaces.py   # contact sheet -> /tmp/claude-0/ashfall_wf/surfaces/sheet.png

Conventions (see common.Layer): albedo sRGB 0..1, alpha = roughness (>= 0.75 is matte), normal xy in tangent
space with +x along +U and +y along +V (V grows DOWN the image). All layers tile seamlessly: noise is
filtered in the Fourier domain (periodic by construction), cells use a periodic k-d tree and vector shapes
are drawn with wrap-around copies.

UV orientation in the engine (world.cpp): walls/plinths are box-projected with the image's top = up;
beams have U along the beam; door planks are 1 tile wide x 2 m tall; roof slabs have shingle rows along U
(~2 m per tile); terrain tiles every ~2.4 m; bark tubes wrap U around the trunk, V along it.
"""
import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw
from scipy import ndimage
from scipy.spatial import cKDTree

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import LAYER_SIZE, Layer  # noqa: E402

S = LAYER_SIZE
_FY, _FX = np.meshgrid(np.fft.fftfreq(S), np.fft.fftfreq(S), indexing="ij")  # cycles per texel
_YY, _XX = np.mgrid[0:S, 0:S].astype(np.float32)


# =============================================================== painting toolkit

def C(*rgb):
    return np.array(rgb, np.float32)


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def mix(a, b, t):
    t = np.asarray(t, np.float32)
    if t.ndim == 2 and np.ndim(a) >= 1 and (np.ndim(a) == 3 or np.ndim(b) == 3 or np.shape(a) == (3,)):
        t = t[..., None]
    return a + (b - a) * t


def blur(a, sx, sy=None, angle=0.0):
    """Periodic (wrap-around) gaussian blur via FFT; sx/sy in texels along the rotated axes."""
    sy = sx if sy is None else sy
    ca, sa = math.cos(angle), math.sin(angle)
    fu = _FX * ca + _FY * sa
    fv = -_FX * sa + _FY * ca
    H = np.exp(-2 * math.pi ** 2 * ((sx * fu) ** 2 + (sy * fv) ** 2)).astype(np.float32)
    if a.ndim == 2:
        return np.real(np.fft.ifft2(np.fft.fft2(a) * H)).astype(np.float32)
    return np.stack([blur(a[..., c], sx, sy, angle) for c in range(a.shape[2])], -1)


def noise(seed, scale, aniso=1.0, angle=0.0):
    """Smooth periodic noise with features ~scale texels; mean 0.5, std ~0.17 (soft-clipped to 0..1)."""
    rng = np.random.default_rng(seed)
    n = blur(rng.standard_normal((S, S)).astype(np.float32), scale * 0.5 * aniso, scale * 0.5, angle)
    n = (n - n.mean()) / (n.std() + 1e-8)
    return np.clip(0.5 + 0.17 * n, 0, 1)


def fbm(seed, octaves, aniso=1.0, angle=0.0):
    """Sum of noise octaves [(scale, weight), ...], renormalised to mean 0.5 std ~0.17."""
    n = sum(w * (noise(seed + i * 101, s, aniso, angle) - 0.5) for i, (s, w) in enumerate(octaves))
    n = n / (n.std() + 1e-8)
    return np.clip(0.5 + 0.17 * n, 0, 1).astype(np.float32)


def bands(v, n, soft=0.2):
    """Soft posterise: n flat value steps with smooth transitions (painted patches, not gradients)."""
    x = v * n
    f = np.floor(x)
    t = smoothstep(0.5 - soft * 0.5, 0.5 + soft * 0.5, x - f)
    return np.clip((f + t) / n, 0, 1)


def ramp(v, stops):
    """Gradient map: v (HxW) -> RGB through [(t, (r,g,b)), ...]."""
    ts = [s[0] for s in stops]
    out = np.stack([np.interp(v, ts, [s[1][c] for s in stops]) for c in range(3)], -1)
    return out.astype(np.float32)


def warp(a, dx, dy, order=1):
    """Samples a (HxW or HxWxC) at (x+dx, y+dy) with wrap-around (dx, dy in texels)."""
    coords = [(_YY + dy), (_XX + dx)]
    if a.ndim == 2:
        return ndimage.map_coordinates(a, coords, order=order, mode="grid-wrap").astype(a.dtype)
    return np.stack([ndimage.map_coordinates(a[..., c], coords, order=order, mode="grid-wrap")
                     for c in range(a.shape[2])], -1).astype(a.dtype)


def luma(rgb):
    return rgb @ np.array([0.299, 0.587, 0.114], np.float32)


def brush(seed, amount, scale=6.0, length=4.0, angle=0.3):
    """Very low-amplitude stroke texture (stretched soft noise, posterised): the 'paint' on a flat fill."""
    b = bands(noise(seed, scale, aniso=length, angle=angle), 5, 0.5)
    return 1 + (b - 0.5) * 2 * amount


def normal_from_height(h, strength):
    """Tangent-space normal xy from a periodic height field (texel units * strength)."""
    gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * 0.5 * strength
    gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * 0.5 * strength
    n = np.stack([-gx, -gy, np.ones_like(h)], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    return n[..., :2].astype(np.float32)


def finish(name, albedo, rough, height, strength, soften=0.8):
    h = blur(height.astype(np.float32), soften) if soften else height
    return Layer(name, np.clip(albedo, 0, 1), np.clip(rough, 0, 1), normal_from_height(h, strength))


class Paint:
    """Supersampled wrap-around vector painting. Shapes overwrite (painter's order); get() returns the
    premultiplied colour and the coverage at layer size. Coordinates are in layer texels."""

    def __init__(self, chans=3, ss=3):
        self.ss, self.n = ss, S * ss
        self.ch = [Image.new("F", (self.n, self.n), 0.0) for _ in range(chans)]
        self.cv = Image.new("F", (self.n, self.n), 0.0)
        self.dr = [ImageDraw.Draw(c) for c in self.ch] + [ImageDraw.Draw(self.cv)]

    def _each(self, pts, pad):
        pts = np.asarray(pts, np.float64).reshape(-1, 2) * self.ss
        lo, hi = pts.min(0) - pad * self.ss, pts.max(0) + pad * self.ss
        for ox in (-self.n, 0, self.n):
            for oy in (-self.n, 0, self.n):
                if hi[0] + ox < 0 or lo[0] + ox > self.n or hi[1] + oy < 0 or lo[1] + oy > self.n:
                    continue
                yield [tuple(p) for p in (pts + (ox, oy))]

    def _vals(self, color):
        color = np.atleast_1d(np.asarray(color, np.float32))
        return [float(c) for c in color] + [1.0]

    def poly(self, pts, color):
        vals = self._vals(color)
        for q in self._each(pts, 0):
            for d, v in zip(self.dr, vals):
                d.polygon(q, fill=v)

    def line(self, pts, color, width):
        vals = self._vals(color)
        w = max(1, int(round(width * self.ss)))
        for q in self._each(pts, width):
            for d, v in zip(self.dr, vals):
                d.line(q, fill=v, width=w, joint="curve")
                if w > 2:  # round caps
                    r = w / 2
                    for p in (q[0], q[-1]):
                        d.ellipse([p[0] - r, p[1] - r, p[0] + r, p[1] + r], fill=v)

    def ellipse(self, cx, cy, rx, ry, color, rot=0.0, wobble=0.0, rng=None, seg=20, point=0.0):
        """Rotated ellipse polygon; wobble roughens the outline; point > 0 sharpens both ends (leaf)."""
        a = np.linspace(0, 2 * math.pi, seg, endpoint=False)
        r = np.ones(seg)
        if wobble and rng is not None:
            r = r + rng.uniform(-wobble, wobble, seg)
        x = np.cos(a) * rx * r
        y = np.sin(a) * ry * r * (1 - point * np.abs(np.cos(a)) ** 2) if point else np.sin(a) * ry * r
        cr, sr = math.cos(rot), math.sin(rot)
        self.poly(np.stack([cx + x * cr - y * sr, cy + x * sr + y * cr], -1), color)

    def get(self):
        def down(im):
            a = np.asarray(im, np.float32)
            return a.reshape(S, self.ss, S, self.ss).mean((1, 3))
        cov = down(self.cv)
        return np.stack([down(c) for c in self.ch], -1), cov


def over(base, paint):
    """Composites a Paint over base (HxWxC or HxW)."""
    rgb, a = paint.get()
    if base.ndim == 2:
        return base * (1 - a) + rgb[..., 0]
    return base * (1 - a[..., None]) + rgb


def walk(rng, x, y, ang, steps, step, turn, drift=0.0):
    """Random-walk polyline (cracks, grain strokes, twigs)."""
    pts = [(x, y)]
    for _ in range(steps):
        ang += rng.normal(0, turn) + drift
        x += math.cos(ang) * step
        y += math.sin(ang) * step
        pts.append((x, y))
    return pts


def cells(points, stretch=(1.0, 1.0), warp_px=0.0, warp_scale=40.0, seed=0):
    """Periodic Voronoi on points (N,2) in [0,1): returns (ids, d) where d = distance in texels from the
    cell border (exact, wrap-aware), with optional noise-warped (irregular, hand-drawn) borders."""
    sx, sy = stretch
    pts = np.mod(np.asarray(points, np.float64), 1.0) * (sx, sy)
    tree = cKDTree(pts, boxsize=(sx, sy))
    u, v = (_XX + 0.5) / S, (_YY + 0.5) / S
    if warp_px:
        u = u + (noise(seed + 1, warp_scale) - 0.5) * 2 * warp_px / S
        v = v + (noise(seed + 2, warp_scale) - 0.5) * 2 * warp_px / S
    q = np.stack([np.mod(u, 1.0) * sx, np.mod(v, 1.0) * sy], -1).reshape(-1, 2)
    _, ids = tree.query(q, k=1)
    ids = ids.reshape(S, S)
    return ids, border_distance(ids)


def border_distance(ids):
    """Distance (texels) from each texel to the nearest border between different ids, wrap-aware."""
    edge = np.zeros(ids.shape, bool)
    for ax in (0, 1):
        for sh in (1, -1):
            edge |= ids != np.roll(ids, sh, ax)
    d = ndimage.distance_transform_edt(np.tile(~edge, (3, 3)))[S:2 * S, S:2 * S]
    return d.astype(np.float32)


def per_cell(ids, values):
    """Broadcast per-cell values (N,) or (N,C) to the texel grid."""
    return np.asarray(values, np.float32)[ids]


# =============================================================== village: buildings

def plaster():
    """Warm cream lime plaster: big soft tone patches, trowel strokes, rising damp and a few cracks near
    the bottom of the tile (walls map ~1.5 m per tile, image top = up)."""
    rng = np.random.default_rng(101)
    v = fbm(1, [(160, 0.6), (60, 0.3), (24, 0.1)])
    b = bands(v, 4, 0.55)
    alb = ramp(b, [(0, C(0.83, 0.76, 0.64)), (0.5, C(0.90, 0.84, 0.72)), (1, C(0.95, 0.90, 0.80))])
    cool = smoothstep(0.6, 0.75, noise(2, 140))
    alb = mix(alb, alb * C(0.95, 0.97, 1.02), cool * 0.6)
    alb *= brush(3, 0.018, scale=10, length=5, angle=0.15)[..., None]
    # grime / rising damp: soft irregular patches that favour the lower half of the tile but stay periodic
    # (walls are not aligned to the tile, the engine darkens the wall foot with vertex AO anyway)
    low = 0.5 + 0.5 * np.cos(2 * math.pi * (_YY / S - 0.82))
    damp = smoothstep(0.66, 0.76, noise(4, 70) * 0.55 + noise(5, 24) * 0.25 + low * 0.35)
    damp = bands(damp, 3, 0.7)
    alb = mix(alb, alb * C(0.88, 0.85, 0.77), damp * 0.45)
    h = b * 0.6 + noise(7, 6) * 0.15
    # cracks: dark hairline with a pale lip on one side, mostly in the lower half
    p, hp = Paint(), Paint(1)
    for i in range(4):
        x, y = rng.uniform(0, S), rng.uniform(S * 0.55, S * 0.95) if i < 3 else rng.uniform(0, S * 0.5)
        main = walk(rng, x, y, rng.uniform(-2.2, -0.9), int(rng.integers(6, 11)), rng.uniform(6, 9), 0.45)
        p.line([(a + 1.0, b_ + 1.0) for a, b_ in main], C(0.95, 0.91, 0.82), 1.2)
        p.line(main, C(0.45, 0.37, 0.30), 1.1)
        hp.line(main, 1.0, 1.6)
        for k in range(1, len(main) - 2, 3):
            br = walk(rng, *main[k], rng.uniform(-math.pi, math.pi), 3, 5, 0.5)
            p.line(br, C(0.56, 0.48, 0.40), 0.9)
    alb = over(alb, p)
    _, hc = hp.get()
    h -= hc * 0.5
    rough = 0.9 + 0.06 * v
    return finish("plaster", alb, rough, h, 3.0)


def beam():
    """Dark timber with long painted grain strokes along U (beams map their length to U)."""
    rng = np.random.default_rng(202)
    # ring pattern: stretched along U, warped
    g = noise(11, 30, aniso=10)
    wav = (_YY / S * 9 + g * 3.0) % 1.0
    ring = smoothstep(0.0, 0.25, wav) * smoothstep(1.0, 0.6, wav)
    v = bands(fbm(12, [(120, 0.6), (40, 0.4)], aniso=6), 3, 0.6)
    alb = ramp(v, [(0, C(0.40, 0.28, 0.19)), (1, C(0.54, 0.39, 0.26))])
    alb = mix(alb, alb * C(0.80, 0.76, 0.74), (1 - bands(ring, 2, 0.6)) * 0.55)
    alb *= brush(13, 0.03, scale=3, length=14, angle=0.0)[..., None]
    p, hp = Paint(), Paint(1)
    # knots with grain flowing around them
    knots = [(rng.uniform(0, S), rng.uniform(0, S)) for _ in range(2)]
    for kx, ky in knots:
        p.ellipse(kx, ky, 15, 8, C(0.30, 0.20, 0.13), wobble=0.12, rng=rng)
        p.ellipse(kx, ky, 9, 5, C(0.42, 0.29, 0.19), wobble=0.12, rng=rng)
        p.ellipse(kx, ky, 4, 2.5, C(0.25, 0.16, 0.10))
        hp.ellipse(kx, ky, 14, 7, 1.0)
    # long painted grain strokes, dark and a few light ones
    for i in range(34):
        y = rng.uniform(0, S)
        x = rng.uniform(0, S)
        pts = [(x + t, y + math.sin(t / rng.uniform(40, 90) + rng.uniform(0, 6)) * 2.5)
               for t in np.linspace(0, rng.uniform(140, 380), 24)]
        for kx, ky in knots:  # bend around knots
            pts = [(px, py + 18 * np.sign(py - ky) * math.exp(-((px - kx) / 26) ** 2 - ((py - ky) / 16) ** 2))
                   for px, py in pts]
        light = i % 4 == 0
        p.line(pts, C(0.62, 0.47, 0.32) if light else C(0.27, 0.18, 0.12), 1.3 if light else rng.uniform(1.0, 1.8))
        if not light:
            hp.line(pts, -1.0, 1.4)
    alb = over(alb, p)
    hr, hc = hp.get()
    h = ring * 0.25 + v * 0.3 + hr[..., 0]
    rough = 0.84 + 0.08 * (1 - v)
    return finish("beam", alb, rough, h, 2.2)


def planks():
    """Vertical door planks (door = 1 tile wide, 2 m tall): seams, grain along V, nail rows."""
    rng = np.random.default_rng(303)
    widths = np.array([1.0, 0.85, 1.1, 0.95, 1.05])
    edges = np.concatenate([[0], np.cumsum(widths / widths.sum() * S)])
    ids = np.searchsorted(edges[1:-1], _XX + 0.5, side="right")
    tones = rng.uniform(-1, 1, len(widths))
    base = C(0.66, 0.50, 0.34)
    alb = np.zeros((S, S, 3), np.float32)
    h = np.zeros((S, S), np.float32)
    g = noise(21, 200, aniso=0.06)  # long along V, ~6 texels across
    for i in range(len(widths)):
        m = ids == i
        col = base * (1 + 0.07 * tones[i]) * C(1, 1 - 0.02 * tones[i], 1 - 0.05 * tones[i])
        wav = ((_XX - edges[i]) / S * 7 + g * 2.5 + i * 0.37) % 1.0
        ring = bands(smoothstep(0, 0.3, wav) * smoothstep(1, 0.7, wav), 2, 0.6)
        c = mix(col * 0.84, col, ring)
        alb[m] = c[m]
        h[m] = ring[m] * 0.2
    alb *= brush(22, 0.015, scale=4, length=0.06, angle=0.0)[..., None]
    alb *= (0.94 + 0.12 * bands(noise(23, 150), 3, 0.6))[..., None]
    p, hp = Paint(), Paint(1)
    # long grain strokes along V
    for _ in range(40):
        i = int(rng.integers(len(widths)))
        x = rng.uniform(edges[i] + 5, edges[i + 1] - 5)
        y = rng.uniform(0, S)
        L = rng.uniform(120, 360)
        ph = rng.uniform(0, 6)
        pts = [(x + math.sin(t / 70 + ph) * 2.0, y + t) for t in np.linspace(0, L, 20)]
        p.line(pts, C(0.40, 0.28, 0.18), rng.uniform(0.9, 1.5))
        hp.line(pts, -0.6, 1.2)
    # seams: ink-dark gap with a light lip on the right plank's edge
    for e in edges:
        p.line([(e, -4), (e, S + 4)], C(0.20, 0.13, 0.08), 3.2)
        p.line([(e + 2.6, -4), (e + 2.6, S + 4)], C(0.78, 0.63, 0.45), 1.1)
        hp.line([(e, -4), (e, S + 4)], -3.0, 4.0)
    # nail rows (battens behind)
    for ny in (S * 0.12, S * 0.88):
        for i in range(len(widths)):
            for f in (0.3, 0.7):
                x = edges[i] + (edges[i + 1] - edges[i]) * f + rng.uniform(-3, 3)
                y = ny + rng.uniform(-3, 3)
                p.ellipse(x, y, 3.6, 3.6, C(0.18, 0.15, 0.14), seg=12)
                p.ellipse(x - 0.8, y - 0.8, 1.4, 1.4, C(0.48, 0.44, 0.42), seg=8)
                hp.ellipse(x, y, 3.6, 3.6, 1.0, seg=12)
    alb = over(alb, p)
    hr, hc = hp.get()
    h = h * (1 - hc) + hr[..., 0]
    rough = np.full((S, S), 0.84, np.float32)
    return finish("planks", alb, rough, h, 2.0)


def shingles():
    """Slate shingles in clear rows along U (~2 m per tile, 8 rows of ~25 cm). Each shingle: a lighter top,
    flat body, darker foot and an ink-dark shadow gap under its rounded bottom edge; gentle per-shingle
    colour drift and the odd mossy one. Rows never overlap in the image, so the tile wraps cleanly."""
    rng = np.random.default_rng(404)
    rows = 6
    rh = S / rows
    slate = [C(0.43, 0.46, 0.55), C(0.46, 0.48, 0.56), C(0.48, 0.47, 0.52), C(0.41, 0.44, 0.52)]
    moss = C(0.45, 0.50, 0.36)
    p, hp = Paint(), Paint(1)
    alb = np.zeros((S, S, 3), np.float32) + C(0.13, 0.13, 0.18)  # shadow under each butt edge
    for r in range(rows):
        top = r * rh + 1.0
        x = rng.uniform(0, S)
        x0 = x
        while x < x0 + S - 1:
            w = rng.uniform(72, 108)
            if x + w > x0 + S - 55:
                w = x0 + S - x
            bot = (r + 1) * rh - rng.uniform(3.5, 6.5)
            col = slate[int(rng.integers(len(slate)))] * rng.uniform(0.94, 1.06)
            if rng.random() < 0.03:
                col = mix(col, moss, 0.5)
            g = 1.8  # gap between neighbours
            rad = rng.uniform(10, 17)
            sk = rng.uniform(-1.2, 1.2)
            xa, xb = x + g, x + w - g
            def shape(ins, top_):
                r_ = max(rad - ins, 1.0)
                L = [(xa + ins + r_ - r_ * math.cos(t), bot - ins - r_ + r_ * math.sin(t) + sk)
                     for t in np.linspace(0, math.pi / 2, 6)]
                R = [(xb - ins - r_ + r_ * math.cos(t), bot - ins - r_ + r_ * math.sin(t) - sk)
                     for t in np.linspace(math.pi / 2, 0, 6)]
                return [(xa + ins, top_)] + L + R + [(xb - ins, top_)]
            outline, inner = shape(0, top), shape(1.3, top)
            p.poly(outline, col * 0.5)  # ink rim
            p.poly(inner, col * 0.84)                                                  # foot
            p.poly([(px, min(py, bot - rh * 0.26)) for px, py in inner], col)          # body
            p.poly([(px, min(py, top + rh * 0.20)) for px, py in inner], col * 1.12)   # top
            hp.poly(outline, 0.5)
            hp.poly(inner, 1.0)
            if rng.random() < 0.10:  # chip / crack accent
                cx = rng.uniform(xa + 10, xb - 10)
                p.line([(cx, bot - 2), (cx + rng.uniform(-5, 5), bot - rng.uniform(9, 18))], col * 0.55, 1.1)
            x += w
    alb = over(alb, p)
    hr, _ = hp.get()
    # height rises toward each shingle's butt edge, then drops into the shadow gap
    yy = (_YY % rh) / rh
    h = hr[..., 0] * (0.35 + 0.65 * yy)
    alb *= brush(41, 0.022, scale=4, length=3, angle=0.0)[..., None]
    alb *= (0.96 + 0.08 * bands(noise(42, 170), 3, 0.6))[..., None]
    rough = 0.72 + 0.14 * (1 - hr[..., 0])
    return finish("shingles", alb, rough, h, 3.0)


def _round_cells(ids, gap, radius, seed, gap_var=0.0):
    """Rounds Voronoi cells into pebble shapes: blurring the border-distance field softens the (convex)
    corners while the gaps between neighbours stay open. Returns (inside_dist, mask)."""
    d0 = blur(border_distance(ids), radius)
    g = gap * (1 + gap_var * (noise(seed + 9, 50) - 0.5) * 2)
    return d0 - g, smoothstep(g, g + 1.4, d0)


def _stones(seed, rows, cols, jitter, palette, mortar, size_px, warp_px=5.0, moss=None, gap=4.0, round_px=4.0):
    """Rounded painted stones in roughly coursed rows on a periodic Voronoi layout."""
    rng = np.random.default_rng(seed)
    pts = []
    for r in range(rows):
        off = rng.uniform(0, 1) / cols
        for c in range(cols):
            pts.append(((c + 0.5 + rng.uniform(-jitter, jitter)) / cols + off,
                        (r + 0.5 + rng.uniform(-jitter * 0.6, jitter * 0.6)) / rows))
    pts = np.array(pts)
    ids, _ = cells(pts, warp_px=warp_px, warp_scale=size_px * 0.6, seed=seed)
    d, stone = _round_cells(ids, gap, round_px, seed, gap_var=0.5)
    n = len(pts)
    pal = np.array(palette, np.float32)
    col = pal[rng.integers(len(pal), size=n)] * rng.uniform(0.93, 1.07, (n, 1))
    if moss is not None:
        mm = rng.random(n) < 0.08
        col[mm] = col[mm] * 0.65 + np.asarray(moss) * 0.35
    dome = np.sqrt(np.clip(d / (size_px * 0.3), 0, 1))
    alb = per_cell(ids, col)
    # painted form: darker rim, flat body, a soft lighter crown (no light direction)
    form = bands(dome, 3, 0.55)
    alb = alb * (0.74 + 0.26 * form)[..., None] * (0.95 + 0.1 * bands(noise(seed + 5, 22), 3, 0.6))[..., None]
    m = mortar * (0.9 + 0.2 * bands(noise(seed + 6, 30), 3, 0.6))[..., None]
    alb = mix(m, alb, stone)
    h = dome * stone - (1 - stone) * 0.2 + noise(seed + 7, 8) * 0.06 * stone
    return alb, h, stone, ids, d, rng


def stone_wall():
    """Rounded fieldstones with recessed mortar (foundations, chimneys; ~1.4 m per tile)."""
    pal = [C(0.62, 0.58, 0.53), C(0.57, 0.55, 0.54), C(0.64, 0.59, 0.51), C(0.55, 0.53, 0.53), C(0.60, 0.56, 0.52)]
    alb, h, stone, ids, d, rng = _stones(505, 6, 5, 0.32, pal, C(0.40, 0.36, 0.31), 90,
                                         moss=C(0.40, 0.47, 0.28))
    p = Paint()
    for _ in range(9):  # a few painted cracks / highlight ticks on stones
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        if stone[int(y) % S, int(x) % S] < 0.9 or d[int(y) % S, int(x) % S] < 10:
            continue
        pts = walk(rng, x, y, rng.uniform(0, 2 * math.pi), 3, 4, 0.5)
        p.line(pts, C(0.33, 0.30, 0.28), 1.0)
    alb = over(alb, p)
    rough = 0.82 + 0.12 * (1 - stone)
    return finish("stone_wall", alb, rough, h, 6.0, soften=1.2)


# =============================================================== village: ground

def ground_grass():
    """Meadow green: soft painted patches, small radiating tufts, clover and flower dots. Harmonises with
    ground_forest (they are splat-blended) - both share the same dark olive base tone."""
    rng = np.random.default_rng(606)
    # Patch scale and contrast are deliberately small and low: a ground layer repeats every ~2.6 m, and
    # the eye reads a repeat in proportion to how much a tile differs from its neighbour across the frame.
    # Big high-contrast blobs (the old 0.27..0.47 ramp over 150-texel noise) tiled into a plain chessboard
    # over the meadow. Flatter, finer patching still gives the ground colour variation where the blades
    # thin out, which is all this layer is for - the blades carry the detail.
    v = fbm(31, [(88, 0.5), (34, 0.32), (13, 0.18)])
    v = warp(v, (noise(32, 46) - 0.5) * 26, (noise(33, 46) - 0.5) * 26)
    b = bands(v, 5, 0.5)
    alb = ramp(b, [(0, C(0.31, 0.43, 0.18)), (0.5, C(0.36, 0.49, 0.20)), (1, C(0.42, 0.54, 0.24))])
    dry = smoothstep(0.58, 0.70, noise(34, 130))
    alb = mix(alb, alb * C(1.12, 1.04, 0.85), bands(dry, 2, 0.6) * 0.65)
    alb *= brush(35, 0.03, scale=4, length=3, angle=1.0)[..., None]
    p, hp = Paint(), Paint(1)
    # tufts: little radiating blade fans, darker and lighter than their patch
    for i in range(320):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        local = alb[int(y) % S, int(x) % S]
        dark = i % 3 != 0
        col = local * (0.88 if dark else 1.06) * (C(1, 1, 1) if dark else C(1.02, 1.03, 0.92))
        nbl = int(rng.integers(3, 6))
        base_ang = rng.uniform(0, 2 * math.pi)
        for k in range(nbl):
            a = base_ang + k * 2 * math.pi / nbl + rng.normal(0, 0.3)
            L = rng.uniform(5, 10)
            tip = (x + math.cos(a) * L, y + math.sin(a) * L)
            mid = (x + math.cos(a + 0.25) * L * 0.5, y + math.sin(a + 0.25) * L * 0.5)
            p.poly([(x + math.cos(a + 1.57) * 1.3, y + math.sin(a + 1.57) * 1.3), mid, tip,
                    (x + math.cos(a - 1.57) * 1.3, y + math.sin(a - 1.57) * 1.3)], col)
            hp.line([(x, y), tip], 0.6, 1.5)
    # clover: three round leaves
    for _ in range(26):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        a0 = rng.uniform(0, 2 * math.pi)
        for k in range(3):
            a = a0 + k * 2.094
            p.ellipse(x + math.cos(a) * 2.6, y + math.sin(a) * 2.6, 2.6, 2.6, C(0.24, 0.40, 0.18), seg=10)
        p.ellipse(x, y, 0.9, 0.9, C(0.42, 0.56, 0.26), seg=6)
    # flowers: small clusters of dots (white, butter yellow, pale violet)
    flower = [C(0.94, 0.93, 0.86), C(0.96, 0.84, 0.40), C(0.78, 0.70, 0.90), C(0.94, 0.93, 0.86)]
    for i in range(30):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        col = flower[i % len(flower)]
        for _ in range(int(rng.integers(2, 6))):
            fx, fy = x + rng.normal(0, 5), y + rng.normal(0, 5)
            r = rng.uniform(1.6, 2.4)
            p.ellipse(fx, fy + 0.6, r + 0.7, r + 0.7, C(0.22, 0.34, 0.15), seg=10)
            p.ellipse(fx, fy, r, r, col, seg=10)
            p.ellipse(fx, fy, r * 0.35, r * 0.35, C(0.95, 0.78, 0.35) if i % 4 != 1 else C(0.85, 0.55, 0.25), seg=6)
            hp.ellipse(fx, fy, r, r, 1.0, seg=8)
    alb = over(alb, p)
    hr, _ = hp.get()
    h = b * 0.8 + hr[..., 0] * 0.8
    rough = np.full((S, S), 0.93, np.float32)
    return finish("ground_grass", alb, rough, h, 2.5)


def ground_forest():
    """Forest floor: dark earthy brown-green with moss patches, painted fallen leaves, needles, twigs."""
    rng = np.random.default_rng(707)
    # Same reasoning as ground_grass: finer, flatter patching so the 2.6 m tile does not stamp a
    # high-contrast camouflage print over the forest floor. The leaf litter below carries the detail.
    v = fbm(41, [(80, 0.5), (32, 0.32), (12, 0.18)])
    b = bands(v, 5, 0.5)
    alb = ramp(b, [(0, C(0.25, 0.23, 0.16)), (0.5, C(0.29, 0.26, 0.17)), (1, C(0.33, 0.30, 0.19))])
    moss = bands(smoothstep(0.58, 0.70, noise(42, 90)), 2, 0.6)
    alb = mix(alb, ramp(b, [(0, C(0.27, 0.33, 0.17)), (1, C(0.31, 0.37, 0.18))]), moss * 0.5)
    alb *= brush(43, 0.035, scale=4, length=3, angle=0.6)[..., None]
    p, hp = Paint(), Paint(1)
    # needles and twigs first (under leaves)
    for _ in range(260):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        a = rng.uniform(0, math.pi)
        L = rng.uniform(5, 10)
        p.line([(x, y), (x + math.cos(a) * L, y + math.sin(a) * L)], C(0.45, 0.30, 0.17) * rng.uniform(0.8, 1.15), 1.0)
    for _ in range(9):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        tw = walk(rng, x, y, rng.uniform(0, 2 * math.pi), 8, 7, 0.25)
        p.line(tw, C(0.14, 0.10, 0.07), 3.2)
        p.line(tw, C(0.36, 0.26, 0.17), 1.8)
        hp.line(tw, 1.0, 3.0)
        br = walk(rng, *tw[4], rng.uniform(0, 2 * math.pi), 3, 6, 0.3)
        p.line(br, C(0.33, 0.24, 0.16), 1.3)
    leaf_cols = [C(0.62, 0.43, 0.20), C(0.55, 0.30, 0.16), C(0.44, 0.32, 0.20), C(0.55, 0.48, 0.28), C(0.48, 0.24, 0.14)]
    for i in range(300):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        L, W = rng.uniform(5, 10), 0
        W = L * rng.uniform(0.4, 0.55)
        rot = rng.uniform(0, math.pi)
        col = leaf_cols[int(rng.integers(len(leaf_cols)))] * rng.uniform(0.8, 1.05)
        if moss[int(y) % S, int(x) % S] > 0.5 and rng.random() < 0.6:
            continue
        p.ellipse(x, y, L + 1.0, W + 1.0, col * 0.45, rot=rot, point=0.6, seg=16)  # ink rim
        p.ellipse(x, y, L, W, col, rot=rot, point=0.6, seg=16)
        p.line([(x - math.cos(rot) * L * 0.8, y - math.sin(rot) * L * 0.8),
                (x + math.cos(rot) * L * 0.8, y + math.sin(rot) * L * 0.8)], col * 0.7, 0.8)
        hp.ellipse(x, y, L, W, 1.0, rot=rot, point=0.6, seg=12)
    alb = over(alb, p)
    hr, _ = hp.get()
    h = b * 0.6 + hr[..., 0] * 0.7 + moss * 0.3
    rough = np.full((S, S), 0.95, np.float32)
    return finish("ground_forest", alb, rough, h, 2.5)


def path_dirt():
    """Worn earth between the grass: warm ochre soil, a little grit, a few half-buried stones.

    This layer covers more screen than any other - it is the whole ground wherever the splat pulls toward
    B, which on the plains is most of the middle distance - and the old version tiled badly. Two things
    were wrong with it, both visible in-game as a chessboard across the meadow:

      * the patch value swung from 0.45 to 0.64 across blobs ~140-150 texels across, so on a 3 m tile the
        same big light/dark blot landed every 3 m. Tiling is readable in proportion to how few tiles fit
        in the eye's span, so big features BEAT SMALL ONES for looking wrong. The patching is now much
        finer and much lower in contrast (0.50..0.62), which the eye reads as soil rather than as a pattern.
      * 46 bright pebbles made a dot grid once the tile repeated. Grit is now drawn as many tiny, low
        contrast specks that disappear into the surface, plus a handful of larger stones that are dull and
        half-buried, and the pale footer streaks are gone - they were the horizontal lines in the lattice.

    Kept warm and slightly variegated: flat single-hue brown is what made the far ground look dead.
    """
    rng = np.random.default_rng(808)
    # finer, low-contrast patch structure, warped so no blob has a readable outline
    v = fbm(51, [(70, 0.5), (28, 0.32), (11, 0.18)])
    v = warp(v, (noise(52, 46) - 0.5) * 30, (noise(53, 46) - 0.5) * 30)
    b = bands(v, 5, 0.5)
    alb = ramp(b, [(0, C(0.50, 0.41, 0.31)), (0.5, C(0.56, 0.47, 0.35)), (1, C(0.62, 0.53, 0.40))])
    # Big, very soft hue drift: some earth is redder, some is greyer. Low frequency and low amplitude, so
    # it varies the ground over tens of metres without introducing a repeat of its own.
    warm = noise(55, 150)
    alb = mix(alb, alb * C(1.10, 0.98, 0.86), smoothstep(0.45, 0.72, warm) * 0.55)
    cool = noise(56, 120)
    alb = mix(alb, alb * C(0.94, 0.97, 1.05), smoothstep(0.50, 0.75, cool) * 0.35)
    alb *= brush(54, 0.022, scale=3, length=4, angle=0.0)[..., None]
    p, hp = Paint(), Paint(1)
    # Grit: many small, dull specks. They give the surface tooth at close range and mip into a soft
    # mottle at distance, instead of resolving into a dot grid.
    gcol = [C(0.60, 0.53, 0.43), C(0.46, 0.38, 0.29), C(0.66, 0.58, 0.46), C(0.52, 0.44, 0.34)]
    for i in range(520):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        r = rng.uniform(0.7, 1.9)
        p.ellipse(x, y, r, r * rng.uniform(0.7, 1.0), gcol[int(rng.integers(len(gcol)))],
                  rot=rng.uniform(0, math.pi), seg=6)
    # A handful of larger stones, half buried: dark under-rim, dull grey-brown face, no white highlight.
    sc = [C(0.58, 0.55, 0.50), C(0.50, 0.46, 0.41), C(0.54, 0.48, 0.40)]
    for _ in range(11):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        r = rng.uniform(3.0, 6.0)
        rot = rng.uniform(0, math.pi)
        col = sc[int(rng.integers(len(sc)))]
        p.ellipse(x, y + 0.9, r + 1.1, r * 0.7 + 1.1, C(0.34, 0.26, 0.19), rot=rot, wobble=0.14, rng=rng, seg=14)
        p.ellipse(x, y, r, r * 0.7, col, rot=rot, wobble=0.12, rng=rng, seg=14)
        p.ellipse(x - r * 0.2, y - r * 0.22, r * 0.45, r * 0.3, col * 1.06, rot=rot, seg=10)
        hp.ellipse(x, y, r, r * 0.7, 0.55, rot=rot, seg=12)
    alb = over(alb, p)
    hr, _ = hp.get()
    rough = 0.93 + 0.04 * (1 - b)
    # Gentle: the old strength 2.5 over these blobs gave the ground enough relief to catch the low sun
    # as a pattern, which is half of why the far field looked like a ploughed field.
    return finish("path_dirt", alb, rough, b * 0.5 + blur(hr[..., 0], 1.0) * 0.7, 1.5)


# =============================================================== bark (U around the trunk, V along it)

def _bark(name, seed, cols, rows, stretch, plate_cols, furrow, furrow_w, accent=None, rough=0.93, lichen=None,
          strength=4.0, hfur=0.45, strokes=C(1.12, 1.1, 1.06)):
    """Bark plates: a vertically stretched periodic Voronoi; furrows along V are wide and vary in width,
    cross cracks are thin, so plates read as long vertical scales. U wraps around the trunk."""
    rng = np.random.default_rng(seed)
    pts = []
    for r in range(rows):
        off = rng.uniform(0, 1)
        for c in range(cols):
            pts.append(((c + off + rng.uniform(-0.3, 0.3)) / cols, (r + rng.uniform(-0.3, 0.3)) / rows))
    ids, _ = cells(np.array(pts), stretch=(1.0, stretch), warp_px=5, warp_scale=36, seed=seed)
    vert = (ids != np.roll(ids, 1, 1)) | (ids != np.roll(ids, -1, 1))
    horiz = ((ids != np.roll(ids, 1, 0)) | (ids != np.roll(ids, -1, 0))) & ~vert
    dv = ndimage.distance_transform_edt(np.tile(~vert, (3, 3)))[S:2 * S, S:2 * S].astype(np.float32)
    dh = ndimage.distance_transform_edt(np.tile(~horiz, (3, 3)))[S:2 * S, S:2 * S].astype(np.float32)
    dv, dh = blur(dv, 1.2), blur(dh, 1.2)
    fw = furrow_w * (0.35 + 1.3 * noise(seed + 3, 50, aniso=0.3))
    plate = smoothstep(fw, fw + 1.6, dv) * smoothstep(fw * hfur, fw * hfur + 1.4, dh)
    dd = np.minimum(dv - fw, dh - fw * hfur)
    dome = np.sqrt(np.clip(dd / 12, 0, 1))
    n = len(pts)
    pal = np.array(plate_cols, np.float32)
    pc = pal[rng.integers(len(pal), size=n)] * rng.uniform(0.93, 1.07, (n, 1))
    alb = per_cell(ids, pc)
    alb *= (0.8 + 0.2 * bands(dome, 3, 0.5))[..., None]
    alb *= brush(seed + 4, 0.045, scale=3, length=0.12, angle=0.0)[..., None]
    if lichen is not None:
        lm = bands(smoothstep(0.64, 0.74, noise(seed + 5, 55)), 2, 0.6) * plate
        alb = mix(alb, lichen, lm * 0.55)
    # a few painted vertical highlight strokes on the plates
    p = Paint()
    for _ in range(70):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        if dome[int(y) % S, int(x) % S] < 0.6:
            continue
        L = rng.uniform(8, 22)
        p.line([(x, y), (x + rng.uniform(-1.5, 1.5), y + L)], alb[int(y) % S, int(x) % S] * strokes, rng.uniform(1.2, 2.0))
    alb = over(alb, p)
    fur = np.asarray(furrow, np.float32) * (0.85 + 0.3 * noise(seed + 6, 20))[..., None]
    if accent is not None:  # ember-tinted cores in some furrows (charred bark)
        core = smoothstep(fw * 0.7, 0.0, np.minimum(dv, dh / max(hfur, 0.3))) * smoothstep(0.64, 0.72, noise(seed + 7, 45))
        fur = mix(fur, accent, smoothstep(0.35, 0.6, core))
    alb = mix(fur, alb, plate)
    h = dome * plate - (1 - plate) * 0.3
    rgh = rough + 0.04 * (1 - plate)
    return finish(name, alb, rgh, h, strength)


def bark_pine():
    """Scaly red-brown pine plates."""
    return _bark("bark_pine", 909, cols=6, rows=5, stretch=0.4,
                 plate_cols=[C(0.53, 0.35, 0.25), C(0.57, 0.39, 0.28), C(0.50, 0.33, 0.25), C(0.58, 0.42, 0.31)],
                 furrow=C(0.18, 0.11, 0.08), furrow_w=3.6, hfur=0.4)


def bark_oak():
    """Grey-brown ridged bark: long ridges, deep furrows, a little moss."""
    return _bark("bark_oak", 1010, cols=9, rows=3, stretch=0.2,
                 plate_cols=[C(0.44, 0.39, 0.33), C(0.48, 0.42, 0.35), C(0.42, 0.38, 0.33), C(0.49, 0.45, 0.38)],
                 furrow=C(0.16, 0.13, 0.11), furrow_w=4.5, lichen=C(0.40, 0.47, 0.25), strength=5.0, hfur=0.35)


def bark_charred():
    """Alligatored char: blocky near-black plates with ashy sheen strokes, ember-red accents deep in some
    cracks (albedo only - the dead trees are not emissive)."""
    return _bark("bark_charred", 1111, cols=8, rows=8, stretch=0.85,
                 plate_cols=[C(0.11, 0.10, 0.10), C(0.14, 0.12, 0.11), C(0.17, 0.15, 0.14), C(0.12, 0.11, 0.11)],
                 furrow=C(0.035, 0.03, 0.03), furrow_w=2.6, accent=C(0.62, 0.15, 0.05),
                 rough=0.9, hfur=0.8, strokes=C(1.7, 1.65, 1.6))


# =============================================================== cloth (near-neutral; tinted by vertex colour)

def _cloth(name, pattern, amp, seed, rough, strength, base=0.86):
    v = bands(noise(seed, 120), 3, 0.6)
    val = base * (1 + (pattern - 0.5) * 2 * amp) * (0.97 + 0.06 * v)
    alb = np.repeat(val[..., None], 3, -1) * C(1.0, 0.995, 0.985)
    return finish(name, alb, np.full((S, S), rough, np.float32) + 0.03 * v, pattern, strength, soften=0.6)


def wool():
    """Soft herringbone twill."""
    period, col_w = 16.0, 32
    col = (_XX // col_w).astype(np.int32)
    sgn = np.where(col % 2 == 0, 1.0, -1.0)
    t = (_YY + sgn * _XX) / period
    pat = 0.5 + 0.5 * np.sin(2 * math.pi * t)
    pat = blur(bands(pat, 3, 0.6), 0.8)
    seam = smoothstep(0, 2.0, np.abs((_XX % col_w) - col_w / 2 + 0.5) - col_w / 2 + 2.5)
    pat = mix(pat, 0.3, seam * 0.5)
    return _cloth("wool", pat, 0.05, 61, 0.95, 0.5)


def linen():
    """Plain weave with irregular slubs: soft, low contrast."""
    rng = np.random.default_rng(62)
    period = 8.0
    slub_y = blur(rng.standard_normal((S, S)).astype(np.float32), 60, 0.6)
    slub_x = blur(rng.standard_normal((S, S)).astype(np.float32), 0.6, 60)
    wy = 0.5 + 0.5 * np.sin(2 * math.pi * _YY / period + slub_y * 3)
    wx = 0.5 + 0.5 * np.sin(2 * math.pi * _XX / period + slub_x * 3)
    check = np.where(((_XX // period) + (_YY // period)) % 2 == 0, wx, wy)
    pat = blur(0.5 * check + 0.25 * (wx + wy) * 0.5 + 0.25 * smoothstep(-1, 1, slub_y / (slub_y.std() + 1e-6)), 0.7)
    return _cloth("linen", pat, 0.04, 63, 0.96, 0.5)


def knit():
    """Columns of V-shaped knit stitches."""
    cw, rh = 16.0, 12.0
    lx = (_XX % cw) / cw - 0.5
    ly = (_YY % rh) / rh
    t = ly - np.abs(lx) * 1.1
    stitch = smoothstep(0.0, 0.25, t) * smoothstep(1.0, 0.65, t)
    stitch *= smoothstep(0.5, 0.40, np.abs(lx))
    gap = smoothstep(0.06, 0.0, np.abs(lx))
    pat = np.clip(stitch * 0.85 + 0.15 - gap * 0.3, 0, 1)
    pat = blur(pat, 0.7)
    return _cloth("knit", pat, 0.07, 64, 0.97, 0.8)


def leather():
    """Fine pebble grain, a few soft creases and worn lighter areas; slight sheen."""
    rng = np.random.default_rng(65)
    pts = rng.random((900, 2))
    ids, d = cells(pts, warp_px=1.5, warp_scale=10, seed=65)
    grain = smoothstep(0.0, 3.5, d)
    p = Paint(1)
    for _ in range(10):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        pts_ = walk(rng, x, y, rng.uniform(0, math.pi), 10, 9, 0.2)
        p.line(pts_, 1.0, 2.0)
    cr, _ = p.get()
    crease = blur(cr[..., 0], 1.5)
    pat = np.clip(grain * 0.7 + 0.3 - crease * 0.6, 0, 1)
    worn = bands(smoothstep(0.55, 0.7, noise(66, 90)), 2, 0.6)
    lyr = _cloth("leather", pat, 0.045, 67, 0.6, 0.6, base=0.80)
    lyr.albedo = np.clip(lyr.albedo * (1 + 0.06 * worn)[..., None], 0, 1)
    lyr.alpha = np.clip(lyr.alpha + 0.1 * worn, 0, 1)
    return lyr


# =============================================================== Ember Wastes

def ash_ground():
    """Grey-black ash with soft wind drifts, a few painted ripple crests and scattered cinders."""
    rng = np.random.default_rng(1212)
    d = fbm(71, [(170, 0.5), (70, 0.35), (25, 0.15)], aniso=2.2, angle=0.35)
    d = warp(d, (noise(72, 80) - 0.5) * 40, (noise(73, 80) - 0.5) * 40)
    b = bands(d, 5, 0.5)
    alb = ramp(b, [(0, C(0.20, 0.19, 0.19)), (0.5, C(0.31, 0.30, 0.29)), (0.8, C(0.40, 0.38, 0.36)),
                   (1, C(0.48, 0.46, 0.43))])
    warm = smoothstep(0.6, 0.75, noise(74, 120))
    alb = mix(alb, alb * C(1.08, 0.98, 0.92), warm * 0.5)
    alb *= brush(75, 0.03, scale=5, length=4, angle=0.35)[..., None]
    p, hp = Paint(), Paint(1)
    # painted crest highlights: a thin lighter rim on the up-side of every drift band step
    crest = np.clip(bands(d, 5, 0.5) - bands(warp(d, 0, 3), 5, 0.5), 0, 1)
    alb = mix(alb, alb * 1.18, smoothstep(0.02, 0.12, blur(crest, 0.8)) * 0.8)
    for i in range(70):  # cinders and char lumps
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        r = rng.uniform(1.8, 3.6) if i % 6 else rng.uniform(4, 7)
        col = C(0.10, 0.09, 0.09) if i % 9 else C(0.46, 0.19, 0.09)
        p.ellipse(x, y, r, r * rng.uniform(0.6, 1.0), col, rot=rng.uniform(0, 3), wobble=0.2, rng=rng, seg=10)
        hp.ellipse(x, y, r, r * 0.8, 0.8, seg=10)
    alb = over(alb, p)
    hr, _ = hp.get()
    h = b * 1.2 + hr[..., 0] * 0.6
    rough = np.full((S, S), 0.97, np.float32)
    return finish("ash_ground", alb, rough, h, 2.5)


def ash_rock():
    """Cracked dark stone (splat-blended with ash_ground on wastes terrain): big continuous rock masses
    in a few painted value steps, a partial crack network (only some cell borders split, with varying
    width), branching hairline cracks, and ash settled in the low spots so it melts into ash_ground."""
    rng = np.random.default_rng(1313)
    v = fbm(84, [(180, 0.55), (70, 0.3), (26, 0.15)])
    v = warp(v, (noise(85, 70) - 0.5) * 30, (noise(86, 70) - 0.5) * 30)
    b = bands(v, 4, 0.45)
    alb = ramp(b, [(0, C(0.20, 0.19, 0.19)), (0.5, C(0.28, 0.26, 0.25)), (1, C(0.36, 0.33, 0.31))])
    pts = rng.random((26, 2))
    ids, d = cells(pts, warp_px=6, warp_scale=50, seed=1313)
    n = len(pts)
    alb *= per_cell(ids, rng.uniform(0.92, 1.08, n))[..., None]
    # only part of the network is split, with a width that swells and thins along the crack
    keep = smoothstep(0.42, 0.52, noise(87, 90))
    width = 0.6 + 2.6 * noise(88, 40)
    crack = smoothstep(width + 1.2, width, d) * keep
    halo = smoothstep(width + 7, width + 1.5, d) * keep
    p, hp = Paint(), Paint(1)
    for _ in range(11):  # branching hairlines
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        cr = walk(rng, x, y, rng.uniform(0, 2 * math.pi), int(rng.integers(4, 9)), 8, 0.55)
        p.line(cr, C(0.10, 0.09, 0.09), rng.uniform(1.0, 1.8))
        hp.line(cr, 1.0, 1.8)
        for k in range(2, len(cr) - 1, 3):
            br = walk(rng, *cr[k], rng.uniform(0, 2 * math.pi), 3, 6, 0.5)
            p.line(br, C(0.12, 0.11, 0.11), 0.9)
    alb = mix(alb, alb * 1.25, halo * 0.45)            # worn, ashy lips along the big cracks
    alb = mix(alb, C(0.07, 0.065, 0.065), crack)
    alb = over(alb, p)
    # ash settled in the low parts (shared colour with ash_ground's mid tone)
    dust = bands(smoothstep(0.30, 0.18, v), 2, 0.6)
    alb = mix(alb, C(0.33, 0.32, 0.30), dust * 0.8)
    alb *= brush(82, 0.03, scale=4, length=3, angle=1.2)[..., None]
    _, hc = hp.get()
    h = b * 0.8 + np.sqrt(np.clip(d / 30, 0, 1)) * 0.4 - crack * 0.8 - hc * 0.5 - dust * 0.2
    rough = 0.8 + 0.15 * np.maximum(dust, crack)
    return finish("ash_rock", alb, rough, h, 5.0, soften=1.0)


def ruin_wall():
    """Weathered stacked stone blocks: courses of varying height, running bond, chipped corners,
    dark gaps, a few cracks and soot."""
    rng = np.random.default_rng(1414)
    heights = rng.uniform(0.8, 1.2, 5)
    ys = np.concatenate([[0], np.cumsum(heights / heights.sum() * S)])
    ids = np.zeros((S, S), np.int32)
    cols = []
    k = 0
    for r in range(5):
        x = rng.uniform(0, S)
        x0 = x
        while x < x0 + S - 1:
            w = rng.uniform(85, 160)
            if x + w > x0 + S - 50:
                w = x0 + S - x
            xs = np.mod(_XX[0] - x, S) < w
            rowm = (_YY[:, 0] >= ys[r]) & (_YY[:, 0] < ys[r + 1])
            ids[np.ix_(rowm, xs)] = k
            cols.append((x, ys[r], w, ys[r + 1]))
            k += 1
            x += w
    # irregular, weathered borders
    ids = warp(ids.astype(np.float32), (noise(91, 40) - 0.5) * 14 + (noise(97, 12) - 0.5) * 4,
               (noise(92, 40) - 0.5) * 14 + (noise(98, 12) - 0.5) * 4, order=0).astype(np.int32)
    d = border_distance(ids)
    pal = np.array([C(0.52, 0.49, 0.46), C(0.47, 0.45, 0.44), C(0.56, 0.51, 0.45), C(0.44, 0.42, 0.42),
                    C(0.50, 0.46, 0.42)], np.float32)
    bc = pal[rng.integers(len(pal), size=k)] * rng.uniform(0.9, 1.08, (k, 1))
    alb = per_cell(ids, bc)
    gap = 3.0
    block = smoothstep(gap, gap + 1.5, d)
    bevel = np.clip((d - gap) / 10, 0, 1)
    alb *= (0.78 + 0.22 * bands(bevel, 2, 0.5))[..., None]
    alb *= (0.92 + 0.14 * bands(noise(93, 45), 3, 0.6))[..., None]
    soot = bands(smoothstep(0.55, 0.72, noise(94, 110)), 2, 0.6)
    alb = mix(alb, alb * C(0.55, 0.52, 0.52), soot * 0.6)
    alb = mix(C(0.16, 0.14, 0.14), alb, block)
    p, hp = Paint(), Paint(1)
    for (bx, by0, bw, by1) in cols:  # bitten corners: weathered blocks lose chunks at their corners
        if rng.random() < 0.45:
            cx, cy = (bx, bx + bw)[rng.integers(2)], (by0, by1)[rng.integers(2)]
            r = rng.uniform(9, 20)
            a = np.linspace(0, 2 * math.pi, 9, endpoint=False)
            rr = r * rng.uniform(0.6, 1.1, 9)
            pts = np.stack([cx + np.cos(a) * rr, cy + np.sin(a) * rr * 0.8], -1)
            p.poly(pts, C(0.22, 0.20, 0.19))
            p.poly(cx + (pts - (cx, cy)) * 0.82 + 0.6, C(0.36, 0.34, 0.33))
            hp.poly(pts, 1.0)
    for _ in range(12):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        cr = walk(rng, x, y, rng.uniform(0, 2 * math.pi), int(rng.integers(3, 7)), 6, 0.5)
        p.line([(a + 1.1, b_ + 1.1) for a, b_ in cr], C(0.62, 0.58, 0.54), 1.0)
        p.line(cr, C(0.18, 0.16, 0.16), 1.3)
        hp.line(cr, 1.0, 1.6)
    for _ in range(14):  # pits / chips
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        r = rng.uniform(3, 7)
        p.ellipse(x, y, r, r * 0.7, C(0.30, 0.28, 0.27), rot=rng.uniform(0, 3), wobble=0.25, rng=rng, seg=10)
        hp.ellipse(x, y, r, r * 0.7, 1.0, seg=10)
    alb = over(alb, p)
    alb *= brush(95, 0.03, scale=4, length=4, angle=0.0)[..., None]
    _, hc = hp.get()
    h = np.sqrt(bevel) * block - (1 - block) * 0.3 - hc * 0.5 + noise(96, 12) * 0.1
    rough = 0.88 + 0.08 * (1 - block)
    return finish("ruin_wall", alb, rough, h, 5.0, soften=1.0)



# =============================================================== plains, desert, mountains, snow, redwoods

def sand():
    """Warm desert sand: big soft value patches and wind ripples (periodic sine crests, warped) with a
    painted light crest and a cool shadowed lee on every ripple."""
    rng = np.random.default_rng(1515)
    v = fbm(91, [(170, 0.5), (60, 0.3), (22, 0.2)])
    b = bands(v, 4, 0.5)
    alb = ramp(b, [(0, C(0.72, 0.55, 0.36)), (0.5, C(0.81, 0.65, 0.44)), (1, C(0.89, 0.76, 0.54))])
    ph = 30 * _YY / S + 2 * _XX / S + (noise(92, 90) - 0.5) * 3.0
    rip = 0.5 + 0.5 * np.sin(2 * math.pi * ph)
    lee = 0.5 + 0.5 * np.sin(2 * math.pi * (ph - 0.18))
    crest = smoothstep(0.80, 0.95, rip) * smoothstep(0.35, 0.6, noise(93, 70))
    shade = smoothstep(0.85, 0.97, lee) * smoothstep(0.35, 0.6, noise(93, 70))
    alb = mix(alb, alb * C(1.10, 1.08, 1.04), crest * 0.7)
    alb = mix(alb, alb * C(0.84, 0.82, 0.88), shade * 0.55)
    alb *= brush(94, 0.025, scale=4, length=4, angle=0.0)[..., None]
    p, hp = Paint(), Paint(1)
    for _ in range(26):  # a few small pebbles
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        r = rng.uniform(1.5, 3.5)
        col = C(0.62, 0.50, 0.38) * rng.uniform(0.85, 1.1)
        p.ellipse(x, y + 0.6, r + 0.8, r * 0.7 + 0.8, C(0.48, 0.36, 0.25), wobble=0.15, rng=rng, seg=10)
        p.ellipse(x, y, r, r * 0.7, col, wobble=0.12, rng=rng, seg=10)
        hp.ellipse(x, y, r, r * 0.7, 1.0, seg=8)
    alb = over(alb, p)
    hr, _ = hp.get()
    h = rip * 0.5 + b * 0.5 + hr[..., 0] * 0.5
    rough = np.full((S, S), 0.95, np.float32)
    return finish("sand", alb, rough, h, 2.0)


def sandstone():
    """Layered desert rock: horizontal strata of cream, ochre and rust (6 per tile), a dark line
    between strata, partial vertical joints and weathered lighter lips."""
    rng = np.random.default_rng(1616)
    t = 6 * _YY / S + (noise(95, 90) - 0.5) * 1.1
    band = np.floor(t).astype(np.int64) % 6
    pal = np.array([C(0.78, 0.56, 0.38), C(0.70, 0.45, 0.30), C(0.84, 0.66, 0.47), C(0.66, 0.40, 0.27),
                    C(0.80, 0.60, 0.42), C(0.73, 0.50, 0.34)], np.float32)
    alb = pal[band]
    v = bands(fbm(96, [(120, 0.6), (40, 0.4)]), 3, 0.5)
    alb *= (0.9 + 0.2 * v)[..., None]
    f = t - np.floor(t)
    seam = smoothstep(0.06, 0.0, f) + smoothstep(0.94, 1.0, f)
    lip = smoothstep(0.06, 0.16, f) * smoothstep(0.30, 0.16, f)
    alb = mix(alb, alb * 1.14, lip * 0.6)
    alb = mix(alb, C(0.36, 0.22, 0.15), np.clip(seam, 0, 1) * 0.85)
    # vertical joints: borders of tall cells, only where the noise lets them through
    ids, d = cells(rng.random((18, 2)), stretch=(1.0, 0.35), warp_px=4, warp_scale=40, seed=1616)
    vert = (ids != np.roll(ids, 1, 1)) | (ids != np.roll(ids, -1, 1))
    dv = ndimage.distance_transform_edt(np.tile(~vert, (3, 3)))[S:2 * S, S:2 * S].astype(np.float32)
    joint = smoothstep(2.0, 0.6, dv) * smoothstep(0.45, 0.55, noise(97, 60))
    alb = mix(alb, C(0.34, 0.21, 0.14), joint * 0.85)
    alb *= brush(98, 0.03, scale=4, length=4, angle=0.0)[..., None]
    h = (band % 3) * 0.25 + v * 0.3 - np.clip(seam, 0, 1) * 0.6 - joint * 0.5
    rough = np.full((S, S), 0.92, np.float32)
    return finish("sandstone", alb, rough, h, 4.0, soften=1.0)


def rock_cliff():
    """Grey mountain granite: big angular masses in a few cool value steps, a partial crack network
    with light weathered lips, hairline cracks and yellow-green lichen spots (splat partner of
    meadow and snow on mountain slopes)."""
    rng = np.random.default_rng(1717)
    v = fbm(101, [(180, 0.55), (70, 0.3), (26, 0.15)])
    v = warp(v, (noise(102, 70) - 0.5) * 30, (noise(103, 70) - 0.5) * 30)
    b = bands(v, 4, 0.4)
    alb = ramp(b, [(0, C(0.36, 0.37, 0.40)), (0.5, C(0.47, 0.48, 0.50)), (1, C(0.58, 0.58, 0.58))])
    pts = rng.random((22, 2))
    ids, d = cells(pts, warp_px=5, warp_scale=60, seed=1717)
    n = len(pts)
    alb *= per_cell(ids, rng.uniform(0.9, 1.1, n))[..., None]
    # faceted look: each cell gets a flat lighter top-left and darker bottom-right half
    ang = rng.uniform(0, 2 * math.pi, n)
    cx, cy = per_cell(ids, pts[:, 0] * S), per_cell(ids, pts[:, 1] * S)
    dx = np.mod(_XX - cx + S / 2, S) - S / 2
    dy = np.mod(_YY - cy + S / 2, S) - S / 2
    facet = np.cos(per_cell(ids, ang)) * dx + np.sin(per_cell(ids, ang)) * dy
    alb *= (1.0 + 0.07 * np.sign(facet))[..., None]
    keep = smoothstep(0.40, 0.50, noise(104, 90))
    width = 0.7 + 2.2 * noise(105, 40)
    crack = smoothstep(width + 1.2, width, d) * keep
    halo = smoothstep(width + 6, width + 1.5, d) * keep
    alb = mix(alb, alb * 1.22, halo * 0.5)
    alb = mix(alb, C(0.17, 0.17, 0.19), crack)
    p, hp = Paint(), Paint(1)
    for _ in range(10):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        cr = walk(rng, x, y, rng.uniform(0, 2 * math.pi), int(rng.integers(4, 9)), 8, 0.5)
        p.line(cr, C(0.22, 0.22, 0.24), rng.uniform(1.0, 1.6))
        hp.line(cr, 1.0, 1.6)
    lich = [C(0.62, 0.62, 0.36), C(0.50, 0.56, 0.34), C(0.70, 0.66, 0.46)]
    for i in range(40):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        r = rng.uniform(2, 6)
        p.ellipse(x, y, r, r * rng.uniform(0.6, 1.0), lich[i % 3], rot=rng.uniform(0, 3), wobble=0.3, rng=rng, seg=12)
    alb = over(alb, p)
    alb *= brush(106, 0.03, scale=4, length=3, angle=1.0)[..., None]
    _, hc = hp.get()
    h = b * 0.8 + np.sqrt(np.clip(d / 30, 0, 1)) * 0.5 - crack * 0.8 - hc * 0.5 + 0.15 * np.sign(facet)
    rough = 0.86 + 0.08 * crack
    return finish("rock_cliff", alb, rough, h, 5.0, soften=1.0)


def snow():
    """Soft snow: broad drifts in three cool value steps (blue-violet in the hollows, warm white on the
    crests), a few wind scallops and tiny sparkle dots."""
    rng = np.random.default_rng(1818)
    v = fbm(111, [(200, 0.55), (80, 0.3), (28, 0.15)], aniso=1.6, angle=0.3)
    v = warp(v, (noise(112, 80) - 0.5) * 30, (noise(113, 80) - 0.5) * 30)
    b = bands(v, 3, 0.5)
    alb = ramp(b, [(0, C(0.70, 0.76, 0.88)), (0.5, C(0.84, 0.88, 0.95)), (1, C(0.96, 0.96, 0.97))])
    crest = np.clip(bands(v, 3, 0.5) - bands(warp(v, 0, 4), 3, 0.5), 0, 1)
    alb = mix(alb, C(1.0, 0.99, 0.97), smoothstep(0.02, 0.12, blur(crest, 1.0)) * 0.7)
    p = Paint()
    for _ in range(140):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        r = rng.uniform(0.6, 1.2)
        p.ellipse(x, y, r, r, C(1.0, 1.0, 1.0), seg=6)
    for _ in range(18):  # little blue pits (old footprints, fallen clumps)
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        r = rng.uniform(3, 6)
        p.ellipse(x, y, r, r * 0.7, C(0.74, 0.80, 0.92), rot=rng.uniform(0, 3), wobble=0.2, rng=rng, seg=12)
    alb = over(alb, p)
    h = b * 1.2 + v * 0.4
    rough = np.full((S, S), 0.85, np.float32)
    return finish("snow", alb, rough, h, 2.0)


def bark_redwood():
    """Redwood: long fibrous red-brown ridges with deep narrow furrows running the full length."""
    return _bark("bark_redwood", 1414, cols=13, rows=2, stretch=0.1,
                 plate_cols=[C(0.52, 0.26, 0.17), C(0.58, 0.31, 0.20), C(0.47, 0.23, 0.15), C(0.62, 0.35, 0.23)],
                 furrow=C(0.19, 0.08, 0.06), furrow_w=3.0, hfur=0.25, strength=5.0)


def cactus():
    """Saguaro skin (U around the stem, V along it): 4 rounded ribs per tile, light rib crests,
    dark grooves, and rows of pale spine clusters along each crest."""
    rng = np.random.default_rng(1919)
    rib = 0.5 + 0.5 * np.cos(2 * math.pi * 4 * (_XX + 0.5) / S)
    b = bands(rib, 4, 0.4)
    alb = ramp(b, [(0, C(0.16, 0.26, 0.14)), (0.5, C(0.27, 0.40, 0.20)), (1, C(0.40, 0.52, 0.26))])
    alb *= (0.94 + 0.12 * bands(noise(121, 90, aniso=0.2), 3, 0.5))[..., None]
    p, hp = Paint(), Paint(1)
    for k in range(4):
        x0 = (k + 0.5 / 4 * 0) * S / 4
        for j in range(16):
            y = (j + 0.5 * (k % 2)) * S / 16 + rng.normal(0, 1.5)
            x = x0 + rng.normal(0, 1.0)
            p.ellipse(x, y, 2.4, 2.4, C(0.44, 0.40, 0.30), seg=8)
            for a in (0.4, 1.9, 3.4, 4.9):
                aa = a + rng.normal(0, 0.2)
                p.line([(x, y), (x + math.cos(aa) * 6, y + math.sin(aa) * 6)], C(0.92, 0.88, 0.72), 1.0)
            hp.ellipse(x, y, 2.4, 2.4, 1.0, seg=8)
    alb = over(alb, p)
    hr, _ = hp.get()
    h = rib * 1.0 + hr[..., 0] * 0.4
    rough = np.full((S, S), 0.82, np.float32)
    return finish("cactus", alb, rough, h, 6.0)


def water_ripple():
    """Not a surface: the water shader's pattern. R = a warped caustic / ripple-line network (cell
    borders), G and B = two soft noises (ripple tint and break-up); the normal map is a gentle,
    rounded wave field for the reflection wobble."""
    rng = np.random.default_rng(2020)
    ids, d = cells(rng.random((34, 2)), warp_px=10, warp_scale=60, seed=2020)
    line = smoothstep(3.2, 0.8, d)
    g = noise(131, 80)
    bch = noise(132, 40)
    alb = np.stack([line, g, bch], -1)
    wave = blur(np.sqrt(np.clip(d / 18, 0, 1)), 2.0) + noise(133, 50) * 0.5
    return Layer("water_ripple", alb, np.full((S, S), 0.2, np.float32), normal_from_height(wave, 3.0))


# =============================================================== entry point

RECIPES = {
    "plaster": plaster, "beam": beam, "planks": planks, "shingles": shingles, "stone_wall": stone_wall,
    "ground_grass": ground_grass, "ground_forest": ground_forest, "path_dirt": path_dirt,
    "bark_pine": bark_pine, "bark_oak": bark_oak, "bark_charred": bark_charred,
    "wool": wool, "linen": linen, "knit": knit, "leather": leather,
    "ash_ground": ash_ground, "ash_rock": ash_rock, "ruin_wall": ruin_wall,
    "sand": sand, "sandstone": sandstone, "rock_cliff": rock_cliff, "snow": snow,
    "bark_redwood": bark_redwood, "cactus": cactus, "water_ripple": water_ripple,
}


# Mean albedo luminance per layer, calibrated against the photo layers the engine's exposure, fog and
# lighting were tuned with (painted layers sit a little brighter/cleaner, but in the same value range).
LEVELS = {
    "plaster": 0.76, "planks": 0.40, "path_dirt": 0.40, "ground_forest": 0.33, "stone_wall": 0.45,
    "ruin_wall": 0.31, "ash_ground": 0.28, "ash_rock": 0.26, "bark_charred": 0.14,
    "sand": 0.56, "sandstone": 0.46, "rock_cliff": 0.42, "snow": 0.80, "cactus": 0.30, "bark_redwood": 0.30,
}


def level(layer, target):
    """Scales albedo so its mean luminance hits target (hue and painted contrast kept)."""
    m = float(luma(layer.albedo).mean())
    layer.albedo = np.clip(layer.albedo * (target / max(m, 1e-4)), 0, 1).astype(np.float32)
    return layer


def surface_layers(only=None):
    """All painted surface layers, {name: Layer}. `only` optionally restricts to a subset of names."""
    out = {}
    for name, fn in RECIPES.items():
        if only and name not in only:
            continue
        layer = fn()
        if name in LEVELS:
            level(layer, LEVELS[name])
        assert layer.name == name and layer.albedo.shape == (S, S, 3) and layer.alpha.shape == (S, S)
        assert layer.normal is not None and layer.normal.shape == (S, S, 2)
        out[name] = layer
    return out


# =============================================================== preview

def _lit(layer, light=(-0.5, -0.6, 0.62)):
    """Cel-ish flat-plane shade of a layer with its normal map (to check the normals read well)."""
    n = layer.normal
    nz = np.sqrt(np.clip(1 - (n ** 2).sum(-1), 0, 1))
    L = np.array(light, np.float32)
    L /= np.linalg.norm(L)
    ndl = n[..., 0] * L[0] + n[..., 1] * L[1] + nz * L[2]
    lit = smoothstep(0.35, 0.45, ndl)
    shade = C(0.62, 0.52, 0.66)
    return np.clip(layer.albedo * (shade + (1 - shade) * lit[..., None]), 0, 1)


def contact_sheet(layers, path, cell=300, lit=False):
    from PIL import ImageFont
    names = list(layers)
    cols = 6
    rows = (len(names) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * cell, rows * (cell + 22)), (30, 28, 36))
    dr = ImageDraw.Draw(sheet)
    try:
        font = ImageFont.truetype("DejaVuSans.ttf", 15)
    except OSError:
        font = ImageFont.load_default()
    for i, n in enumerate(names):
        l = layers[n]
        a = _lit(l) if lit else l.albedo
        t = np.tile(a, (2, 2, 1))
        im = Image.fromarray((t * 255 + 0.5).astype(np.uint8)).resize((cell, cell), Image.LANCZOS)
        x, y = (i % cols) * cell, (i // cols) * (cell + 22)
        sheet.paste(im, (x, y + 22))
        dr.text((x + 6, y + 3), n, fill=(235, 230, 220), font=font)
    sheet.save(path)


if __name__ == "__main__":
    import time
    out_dir = "/tmp/claude-0/ashfall_wf/surfaces"
    os.makedirs(out_dir, exist_ok=True)
    t0 = time.time()
    only = sys.argv[1:] or None
    layers = surface_layers(only)
    contact_sheet(layers, os.path.join(out_dir, "sheet.png"))
    contact_sheet(layers, os.path.join(out_dir, "sheet_lit.png"), lit=True)
    for n, l in layers.items():
        Image.fromarray((np.tile(l.albedo, (2, 2, 1)) * 255 + 0.5).astype(np.uint8)).save(os.path.join(out_dir, f"{n}.png"))
    print(f"wrote {out_dir}/sheet.png in {time.time() - t0:.0f}s")
