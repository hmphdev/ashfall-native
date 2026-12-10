#!/usr/bin/env python3
"""Hand-painted (procedural) anime skies for the engine's equirect sky format.

    build_painted_sky(name, out_path, style)   # style: 'dusk' (village) or 'ember' (wastes)

    python3 tools/assets/stylized_sky.py       # writes sky_dusk.sky / sky_ember.sky + previews
                                               # -> /tmp/claude-0/ashfall_wf/sky/

Writes exactly what textures.build_sky writes (and engine/assets.cpp SkyData::load reads):
'ASHS', u32 version 1, u32 width, u32 height, 8 floats (sun azimuth rad, sun elevation rad,
zenith rgb linear, horizon rgb linear), then ETC2 SRGB8 RGB blocks of a 2048x1024 equirect
(row 0 = zenith, v = 0.5 - el/pi, u = atan2(z, x)/(2 pi) + 0.5).

Everything is generated per *direction*, never per texel, so there is no seam at u = 0/1 and no
stretching towards the zenith:
  * the sky is a painted gradient over elevation that blends from a "sun side" to an "away side"
    palette with the angle to the sun, plus a soft glow around the sun and a very gentle,
    large-scale value wash (no grain);
  * cumulus clouds are clusters of round puffs laid out in each cloud's own tangent plane. Their
    silhouette is a smooth union of the puffs (flat, slightly rounded base) and they are lit as
    little spheres from the real sun direction, then quantised into 2-3 painted value bands with
    soft edges (shadow / mid / lit + a thin rim where the sun is behind them);
  * high cirrus are tapered, slightly curved brush strokes, lit on their sun-facing edge.
The texture is normalised so the brightest sky lands near 0.8 linear; the engine multiplies by its
per-biome skyScale and adds the analytic sun disc and horizon haze.
"""
import math
import os
import struct
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from common import etc2_rgb, linear_to_srgb, srgb_to_linear  # noqa: E402

OUT_DIR = "/tmp/claude-0/ashfall_wf/sky"
W, H = 2048, 1024
DEG = math.pi / 180.0


# ---------------------------------------------------------------- small helpers

def hexc(h):
    h = h.lstrip("#")
    return np.array([int(h[i:i + 2], 16) / 255.0 for i in (0, 2, 4)], np.float32)


def sstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def mix(a, b, t):
    t = np.asarray(t, np.float32)
    if t.ndim and np.ndim(a) and np.shape(a)[-1] == 3 and t.shape[-1:] != (3,):
        t = t[..., None]
    return a + (b - a) * t


def ramp(x, stops):
    """Smooth (cosine-eased) colour ramp. stops: [(x, '#hex'), ...] with increasing x."""
    xs = np.array([s[0] for s in stops], np.float32)
    cs = np.stack([hexc(s[1]) for s in stops])
    x = np.clip(x, xs[0], xs[-1])
    i = np.clip(np.searchsorted(xs, x, side="right") - 1, 0, len(xs) - 2)
    t = (x - xs[i]) / (xs[i + 1] - xs[i])
    t = t * t * (3 - 2 * t)
    return cs[i] + (cs[i + 1] - cs[i]) * t[..., None]


def _hash3(ix, iy, iz, seed):
    h = (ix.astype(np.uint32) * np.uint32(73856093)) ^ (iy.astype(np.uint32) * np.uint32(19349663)) \
        ^ (iz.astype(np.uint32) * np.uint32(83492791)) ^ np.uint32(seed * 2654435761 & 0xFFFFFFFF)
    h ^= h >> np.uint32(13)
    h *= np.uint32(0x5BD1E995)
    h ^= h >> np.uint32(15)
    return (h & np.uint32(0xFFFFFF)).astype(np.float32) / float(0xFFFFFF)


def vnoise3(p, seed=0):
    """Smooth 3D value noise in 0..1 (p: ...x3). Continuous in direction space -> seamless."""
    fl = np.floor(p)
    f = p - fl
    f = f * f * f * (f * (f * 6 - 15) + 10)
    i = fl.astype(np.int64)
    out = 0.0
    for dx in (0, 1):
        for dy in (0, 1):
            for dz in (0, 1):
                w = (f[..., 0] if dx else 1 - f[..., 0]) * (f[..., 1] if dy else 1 - f[..., 1]) * \
                    (f[..., 2] if dz else 1 - f[..., 2])
                out = out + w * _hash3(i[..., 0] + dx, i[..., 1] + dy, i[..., 2] + dz, seed)
    return out


def fbm3(p, octaves=3, seed=0):
    s, a, tot = 0.0, 1.0, 0.0
    for o in range(octaves):
        s = s + a * vnoise3(p * (2.0 ** o), seed + o * 17)
        tot += a
        a *= 0.5
    return s / tot


def direction(az, el):
    """Engine convention: d = (cos el cos az, sin el, cos el sin az); u = atan2(z, x)/2pi + 0.5."""
    ce = np.cos(el)
    return np.stack([ce * np.cos(az), np.sin(el), ce * np.sin(az)], -1).astype(np.float32)


def equirect_dirs(w=W, h=H):
    u = (np.arange(w, dtype=np.float32) + 0.5) / w
    v = (np.arange(h, dtype=np.float32) + 0.5) / h
    az = (u - 0.5) * 2 * math.pi
    el = (0.5 - v) * math.pi
    AZ, EL = np.meshgrid(az, el)
    return direction(AZ, EL), EL


def frame(az_deg, el_deg):
    """Tangent frame at a direction: c (centre), e (right/east), up (towards zenith)."""
    c = direction(np.float32(az_deg * DEG), np.float32(el_deg * DEG))
    e = np.cross(np.array([0, 1, 0], np.float32), c)
    e = -e / np.linalg.norm(e)  # +x on screen = increasing azimuth when looking at c
    up = np.cross(e, c)
    up = up / np.linalg.norm(up) * (1 if up[1] >= 0 else -1)
    e = np.cross(c, up)
    e = e / np.linalg.norm(e)
    return c, e, up


# ---------------------------------------------------------------- palettes

STYLES = {
    "dusk": dict(
        sun_az=0.0, sun_el=3.5,
        # elevation (deg) -> sRGB, on the side of the sun and away from it
        sun_side=[(-12, "#40344a"), (-3, "#8e6670"), (0, "#e0a07a"), (3, "#d8936e"), (8, "#c47c72"),
                  (15, "#9e6c82"), (25, "#76628e"), (40, "#52528c"), (60, "#383e7a"), (90, "#282c60")],
        away_side=[(-12, "#342c44"), (-3, "#6a5470"), (0, "#9a7088"), (5, "#8a6a8c"), (12, "#726696"),
                   (25, "#56548c"), (45, "#3e407c"), (90, "#282c60")],
        glow=[("#ffe4b4", 3.5, 0.65), ("#f4b27c", 11.0, 0.5), ("#da8c72", 30.0, 0.28)],
        wash=0.035,
        # cloud bands: shadow / mid / lit / rim, for clouds away from the sun -> near it
        cloud_away=("#5e5688", "#9a6e90", "#dc9888", "#f6c8a4"),
        cloud_near=("#6a567c", "#b07070", "#eeaa72", "#ffe2aa"),
        cloud_top="#7270a6",      # sky bounce on upward faces in shadow
        cloud_haze=0.5,            # how much the lowest clouds melt into the horizon colour
        under_light=0.3,           # extra light from below (sun is under the clouds)
        bands=(0.42, 0.64),
    ),
    "ember": dict(
        sun_az=0.0, sun_el=5.0,
        sun_side=[(-12, "#2a1414"), (-3, "#6a2a22"), (0, "#d0703e"), (3, "#c45a36"), (8, "#a8442e"),
                  (16, "#823430"), (28, "#5c2a2e"), (45, "#40222a"), (65, "#2e1c24"), (90, "#261820")],
        away_side=[(-12, "#201010"), (-3, "#4a2020"), (0, "#8a3a2e"), (5, "#78342c"), (14, "#5c2a2a"),
                   (30, "#422228"), (55, "#2e1c24"), (90, "#261820")],
        glow=[("#ffd08a", 3.5, 0.6), ("#f08a4a", 10.0, 0.5), ("#c8502e", 28.0, 0.3)],
        wash=0.05,
        # ash smoke, not storm cloud: close to the sky's own reds so it reads as distant
        cloud_away=("#5a2a2c", "#76322e", "#a0442e", "#d06638"),
        cloud_near=("#62302c", "#86382c", "#c0563a", "#ffa060"),
        cloud_top="#5a2c30",
        cloud_haze=0.65,
        under_light=0.9,           # the glowing ground lights the ash clouds from below
        bands=(0.48, 0.68),
    ),
    "day": dict(  # plains, mountains: a clear anime summer sky, deep blue zenith, towering white cumulus
        sun_az=0.0, sun_el=40.0,
        sun_side=[(-12, "#8aa0b8"), (-3, "#b9cfe0"), (0, "#e6eff2"), (5, "#d0e4f0"), (15, "#9ecaee"),
                  (30, "#70aae6"), (50, "#4c8ad8"), (70, "#3c76cc"), (90, "#346ac2")],
        away_side=[(-12, "#8a9cb4"), (-3, "#b4c8dc"), (0, "#dce8f0"), (6, "#bcd6ec"), (16, "#8cbce8"),
                   (32, "#5e9ade"), (55, "#4482d4"), (90, "#346ac2")],
        glow=[("#fffbe8", 3.0, 0.7), ("#fff2cc", 10.0, 0.3), ("#e8f0f8", 30.0, 0.15)],
        wash=0.03,
        cloud_away=("#8c9cbc", "#bac8de", "#f2f5f9", "#ffffff"),
        cloud_near=("#98a2bc", "#c6cede", "#fff8ee", "#fffff6"),
        cloud_top="#d4e2f4", cloud_haze=0.35, under_light=0.05, bands=(0.40, 0.62),
    ),
    "arid": dict(  # desert: a pale, hot, hazy sky bleached near the horizon, very few clouds
        sun_az=0.0, sun_el=50.0,
        sun_side=[(-12, "#b8a890"), (-3, "#e2d4b4"), (0, "#f4ecd6"), (5, "#eae6d8"), (15, "#cadeea"),
                  (30, "#a0c6e4"), (55, "#7cb0de"), (90, "#6c9ed6")],
        away_side=[(-12, "#b0a494"), (-3, "#dcd2bc"), (0, "#efe8d8"), (6, "#dde2dc"), (18, "#b4d0e4"),
                   (36, "#8cbae0"), (90, "#6c9ed6")],
        glow=[("#fffef0", 4.0, 0.8), ("#fff4d2", 14.0, 0.4), ("#f8f0e0", 40.0, 0.2)],
        wash=0.025,
        cloud_away=("#a8aec0", "#cfd2da", "#f8f6f2", "#ffffff"),
        cloud_near=("#b0aeb8", "#d8d4d4", "#fffaf0", "#fffff8"),
        cloud_top="#e0e8f2", cloud_haze=0.5, under_light=0.1, bands=(0.40, 0.62),
    ),
    "cold": dict(  # snowy mountains: a low winter sun, pale blue-grey sky, a broken stratus deck
        sun_az=0.0, sun_el=14.0,
        sun_side=[(-12, "#8a94a8"), (-3, "#b6becc"), (0, "#e2e4ea"), (5, "#d6dce6"), (15, "#b8c8dc"),
                  (30, "#98b0d2"), (55, "#7e9ac6"), (90, "#6e8aba")],
        away_side=[(-12, "#848ca0"), (-3, "#aab2c4"), (0, "#d4d8e2"), (6, "#c0cadc"), (18, "#a0b4d2"),
                   (36, "#849ec8"), (90, "#6e8aba")],
        glow=[("#fff6ea", 3.0, 0.6), ("#f6e6d8", 12.0, 0.3), ("#e8e4ea", 32.0, 0.15)],
        wash=0.03,
        cloud_away=("#7c8498", "#a4acbe", "#dde2ea", "#f4f6fa"),
        cloud_near=("#8a8ea0", "#b4b4c2", "#f2e8e2", "#fff6ec"),
        cloud_top="#c8d0e0", cloud_haze=0.55, under_light=0.15, bands=(0.42, 0.64),
    ),
    "golden": dict(  # forests: late afternoon, warm gold low in the west, clean blue overhead
        sun_az=0.0, sun_el=16.0,
        sun_side=[(-12, "#6a5a58"), (-3, "#c09878"), (0, "#f2c890"), (4, "#f2d6a6"), (10, "#dcdac6"),
                  (20, "#aac6da"), (35, "#80acda"), (60, "#5c8ecc"), (90, "#4c7ec2")],
        away_side=[(-12, "#6a6a7a"), (-3, "#a8aab8"), (0, "#d8d4cc"), (6, "#c2cdd8"), (18, "#96b6d8"),
                   (35, "#6e9ed4"), (90, "#4c7ec2")],
        glow=[("#fff0c8", 3.5, 0.7), ("#ffd898", 12.0, 0.45), ("#f0c088", 32.0, 0.25)],
        wash=0.035,
        cloud_away=("#7a86a8", "#b0b6ca", "#f4ecdc", "#fffaf0"),
        cloud_near=("#8a7c88", "#c69c8a", "#ffd8a2", "#fff0c8"),
        cloud_top="#c4d0e8", cloud_haze=0.4, under_light=0.15, bands=(0.42, 0.64),
    ),
    "tropic": dict(  # jungle, coast: humid and hazy, a teal-blue zenith melting into a milky green-white horizon
        sun_az=0.0, sun_el=52.0,
        sun_side=[(-12, "#a8bcb4"), (-3, "#d4e2d6"), (0, "#f0f4e6"), (5, "#e0ecde"), (15, "#b4dcd8"),
                  (30, "#7cc0d2"), (55, "#4ea0cc"), (90, "#3c8cc0")],
        away_side=[(-12, "#9cb4ae"), (-3, "#c8dcd2"), (0, "#e4eee0"), (6, "#cde4de"), (18, "#98ccd8"),
                   (36, "#64b0d0"), (55, "#4898c8"), (90, "#3c8cc0")],
        glow=[("#fffbe4", 3.0, 0.7), ("#fff4cc", 11.0, 0.35), ("#eaf4e8", 34.0, 0.25)],
        wash=0.03,
        cloud_away=("#8aa4b4", "#b8ccd6", "#f0f6f6", "#ffffff"),
        cloud_near=("#98aab6", "#c6d4d8", "#fffaee", "#fffff4"),
        cloud_top="#d4e8f0", cloud_haze=0.6, under_light=0.08, bands=(0.40, 0.62),
    ),
    "blossom": dict(  # cherry grove: a soft spring morning, pastel blue overhead, pink-cream haze low
        sun_az=0.0, sun_el=30.0,
        sun_side=[(-12, "#b8a8b4"), (-3, "#e4cccc"), (0, "#f8e4dc"), (5, "#f4e2e2"), (15, "#d2dcee"),
                  (30, "#9cc2ea"), (55, "#76a8e0"), (90, "#5e94d6")],
        away_side=[(-12, "#aca4b4"), (-3, "#dcc8cc"), (0, "#efdede"), (6, "#e2dcec"), (18, "#bcd0ec"),
                   (36, "#8ab4e6"), (55, "#6ea2dc"), (90, "#5e94d6")],
        glow=[("#fff6e8", 3.2, 0.7), ("#ffe4d0", 12.0, 0.4), ("#f8d8dc", 34.0, 0.25)],
        wash=0.03,
        cloud_away=("#9aa2c0", "#c8cee2", "#f8f2f4", "#ffffff"),
        cloud_near=("#a4a2bc", "#d6c8d6", "#ffeee6", "#fffaf0"),
        cloud_top="#e2e8f6", cloud_haze=0.4, under_light=0.1, bands=(0.40, 0.62),
    ),
    "murk": dict(  # swamp: a low, heavy, green-grey stratus deck with a pale smeared sun
        # sun_el must track Biome::sunElevationDeg (biome.cpp): the renderer re-aligns the sky's AZIMUTH
        # to the biome's sun but never its elevation, so a mismatch here paints the glow in the wrong
        # place. Was 26, the biome is now 32.
        sun_az=0.0, sun_el=32.0,
        # The horizon was near-achromatic (B/R 1.02, chroma 0.135) which is why the same band read as a
        # neutral white wall once fog and exposure lifted it. Same luminances, real chroma: the horizon
        # now leans green-teal toward the sun and cool slate away from it. A swamp horizon is algae and
        # wet haze, not milk.
        sun_side=[(-12, "#6f8578"), (-3, "#9cb49c"), (0, "#c2d4b4"), (5, "#b2c6b4"), (15, "#94b2b6"),
                  (30, "#7c9aaa"), (55, "#64849c"), (90, "#547494")],
        away_side=[(-12, "#6a8076"), (-3, "#8fa698"), (0, "#b0c2ae"), (6, "#a0b4ac"), (18, "#88a4ac"),
                   (36, "#7290a4"), (55, "#628498"), (90, "#547494")],
        glow=[("#f6f2d8", 3.5, 0.5), ("#e4e6c4", 13.0, 0.35), ("#cfd8c2", 36.0, 0.2)],
        wash=0.04,
        cloud_away=("#6c7a80", "#92a0a4", "#c4ceca", "#e4eae4"),
        cloud_near=("#78827c", "#a0aaa2", "#d8dcc8", "#f2f2dc"),
        cloud_top="#a8b8bc", cloud_haze=0.35, under_light=0.05, bands=(0.42, 0.64),
    ),
}


# ---------------------------------------------------------------- the painted sky

def paint_gradient(d, el, sun, st):
    el_deg = el / DEG
    cosang = np.clip(d @ sun, -1, 1)
    ang = np.arccos(cosang) / DEG
    # how "sunward" a direction is: wide azimuthal falloff, painted not physical
    f = sstep(150.0, 10.0, ang) ** 1.3
    col = mix(ramp(el_deg, st["away_side"]), ramp(el_deg, st["sun_side"]), f)
    for c, width, amt in st["glow"]:
        g = np.exp(-ang / width) * amt
        col = mix(col, hexc(c), np.clip(g, 0, 1))
    # very soft large-scale value wash so big flat areas feel painted rather than digital
    wash = fbm3(d * 2.2, 3, seed=5) - 0.5
    col = col * (1.0 + st["wash"] * 2.0 * wash[..., None])
    return col, ang


class Cumulus:
    """A cloud = puffs (x, y, r) in degrees in the tangent plane of (az, el).

    The silhouette follows a dome envelope (flatter for decks: `flat` > 2) whose outline is made of
    puffs of varying size; big interior puffs fill the body. `flat` = envelope exponent."""

    def __init__(self, az, el, width, height, seed, squash=1.0, flat=2.0, base_soft=0.6, lumpy=1.0, tilt=0.0):
        self.az, self.el, self.squash, self.tilt = az, el, squash, tilt
        self.base_soft = base_soft
        rng = np.random.default_rng(seed)
        hw = width * 0.5
        # every cloud its own silhouette: an off-centre peak, sometimes a second dome, its own puff sizes
        # (fine and frothy, or a few big chunks) and its own amount of knobs
        skew = rng.uniform(-0.35, 0.35)
        peak = skew * hw
        twin = rng.random() < 0.4
        twin_x, twin_h = rng.choice([-1, 1]) * rng.uniform(0.35, 0.6) * hw, rng.uniform(0.5, 0.8)
        r_lo, r_hi = [(0.12, 0.22), (0.16, 0.30), (0.22, 0.38)][int(rng.integers(3))]
        knobs = rng.uniform(0.35, 0.8)

        def dome(x, c, half, h):
            return h * np.clip(1 - np.abs((x - c) / half) ** flat, 0, 1) ** 0.5

        def top(x):
            half = hw + (peak if x < peak else -peak)  # each side reaches the cloud's edge
            t = dome(x, peak, max(half, hw * 0.3), height)
            if twin:
                t = max(t, dome(x, twin_x, hw * 0.45, height * twin_h))
            return t

        puffs = []
        # interior fill
        n_in = max(2, int(math.ceil(width / (height * rng.uniform(0.7, 1.2)))))
        for i in range(n_in):
            x = ((i + 0.5) / n_in * 2 - 1) * hw * 0.8
            t = float(top(x))
            r = max(height * 0.25, t * 0.62)
            puffs.append((x, t * 0.38, r))
        # outline: walk along the envelope with puffs of varying size
        x = -hw * 0.97
        while x < hw * 0.97:
            t = float(top(x))
            prof = t / height
            r = height * rng.uniform(r_lo, r_hi) * (0.55 + 0.45 * prof) * lumpy
            r = max(r, height * 0.1)
            puffs.append((x, max(r * 0.7, t - r * 0.85), r))
            x += r * rng.uniform(1.0, 1.5)
        # small knobs on the upper outline for a crisp, painted silhouette
        extra = []
        for (px, py, r) in puffs[n_in:]:
            if rng.random() < knobs * lumpy:
                a = rng.uniform(0.5, 2.6)
                rr = r * rng.uniform(0.38, 0.55)
                extra.append((px + math.cos(a) * r * 0.82, py + math.sin(a) * r * 0.82, rr))
        self.puffs = np.array(puffs + extra, np.float32)
        self.width, self.height = width, height
        self.extent = hw + height * 0.6

    def paint(self, col, d, sun, st, alpha_out=None):
        c, e, up = frame(self.az, self.el)
        # pixels whose direction is near the cloud (cheap cull)
        cos_lim = math.cos(min(80.0, self.extent * 1.6) * DEG)
        dc = d @ c
        m = dc > cos_lim
        idx = np.nonzero(m)
        dd = d[idx]
        z = dd @ c
        px = (dd @ e) / z / DEG          # gnomonic coords in "degrees"
        py = (dd @ up) / z / DEG
        if self.tilt:
            ct, stl = math.cos(self.tilt * DEG), math.sin(self.tilt * DEG)
            px, py = px * ct + py * stl, -px * stl + py * ct
        py = py / self.squash
        P = self.puffs
        qx = (px[:, None] - P[None, :, 0]) / P[None, :, 2]
        qy = (py[:, None] - P[None, :, 1]) / P[None, :, 2]
        q2 = qx * qx + qy * qy
        # silhouette: smooth union of discs, measured in degrees
        sd = (np.sqrt(q2) - 1.0) * P[None, :, 2]
        k = 0.5 + 0.06 * self.height
        sdu = -k * np.log(np.sum(np.exp(-sd / k), 1) + 1e-12)
        # flat, slightly rounded base
        base = -py + 0.0
        bs = self.base_soft
        sdu = np.maximum(sdu, base) if bs <= 0 else (sdu + base + np.sqrt((sdu - base) ** 2 + bs * bs)) * 0.5
        edge = 0.18 + 0.012 * self.height
        a = sstep(edge, -edge, sdu)
        # pseudo 3D normal from the puff spheres: soft-max over puff heights keeps crisp creases
        hgt = np.sqrt(np.clip(1 - q2, 0, 1)) * P[None, :, 2] + P[None, :, 2] * 0.15
        hgt = np.where(q2 < 1, hgt, -1e3)
        wts = np.exp((hgt - hgt.max(1, keepdims=True)) / (0.08 * self.height + 0.05))
        wts /= wts.sum(1, keepdims=True)
        nz_p = np.sqrt(np.clip(1 - q2, 0.0, 1))
        nx = np.sum(wts * qx, 1)
        ny = np.sum(wts * qy, 1)
        nz = np.sum(wts * nz_p, 1)
        # blend with the normal of the whole cloud body (a half dome) so light reads as one big
        # form with puffy detail, instead of every puff getting its own terminator
        gx = px / (self.width * 0.5)
        gy = py / self.height
        gz = np.sqrt(np.clip(1.15 - gx * gx - gy * gy, 0.05, 1))
        bw = 0.62
        nx, ny, nz = nx * (1 - bw) + gx * bw, ny * (1 - bw) + (gy - 0.25) * bw, nz * (1 - bw) + gz * bw
        # near the flat base the cloud faces downwards
        bottom = sstep(self.height * 0.22, 0.0, py)
        ny = ny - bottom * 0.7
        nl = np.sqrt(nx * nx + ny * ny + nz * nz) + 1e-6
        nx, ny, nz = nx / nl, ny / nl, nz / nl
        # light in the cloud's frame: x = e, y = up, z = towards the viewer (-c)
        L = np.array([sun @ e, sun @ up, -(sun @ c)], np.float32)
        L[1] -= st["under_light"]
        L /= np.linalg.norm(L)
        lam = (nx * L[0] + ny * L[1] + nz * L[2]) * 0.5 + 0.5
        near = float(sstep(-0.2, 0.95, float(sun @ c)))  # 1: sun right behind the cloud
        sh, md, lt, rm = [mix(hexc(a_), hexc(b_), near) for a_, b_ in zip(st["cloud_away"], st["cloud_near"])]
        b1, b2 = st["bands"]
        w = 0.035
        cc = np.broadcast_to(sh, (len(lam), 3)).copy()
        # bounce from the sky on up-facing shadow areas (cool), painterly value drift inside bands
        cc = mix(cc, hexc(st["cloud_top"]), np.clip(ny, 0, 1) * 0.5 * (1 - near * 0.5))
        cc = mix(cc, md, sstep(b1 - w, b1 + w, lam))
        cc = mix(cc, lt, sstep(b2 - w, b2 + w, lam))
        cc = cc * (0.94 + 0.1 * lam)[:, None]
        # rim: a thin bright band on the silhouette facing the sun when it is behind / beside the cloud
        Lxy = np.array([L[0], L[1]], np.float32)
        Lxy /= np.linalg.norm(Lxy) + 1e-6
        facing = np.clip(nx * Lxy[0] + ny * Lxy[1], 0, 1)
        rimw = 0.18 + 0.02 * self.height
        rim_band = sstep(-rimw * 1.7, -rimw * 0.9, sdu) * facing * (0.35 + 0.65 * near)
        rim_band = sstep(0.25, 0.4, rim_band)
        cc = mix(cc, rm, rim_band)
        # aerial perspective: low clouds melt into the horizon colour
        el_px = np.arcsin(np.clip(dd[:, 1], -1, 1)) / DEG
        low = sstep(9.0, 0.0, el_px) * st["cloud_haze"]
        sky_here = col[idx]
        cc = mix(cc, sky_here, low)
        out = mix(sky_here, cc, a)
        col[idx] = out
        if alpha_out is not None:
            alpha_out[idx] = np.maximum(alpha_out[idx], a)


class Stroke:
    """A tapered, slightly curved high-cloud brush stroke (cirrus) in the tangent plane of (az, el)."""

    def __init__(self, az, el, length, thick, angle=0.0, bend=0.0, seed=0, n=2, spread=2.2, alpha=0.75):
        self.alpha = alpha
        self.az, self.el, self.length, self.thick, self.angle, self.bend = az, el, length, thick, angle, bend
        rng = np.random.default_rng(seed)
        # several parallel strands of different lengths and offsets
        self.strands = [(rng.uniform(-0.25, 0.25) * length, i * thick * spread * rng.uniform(0.8, 1.2),
                         length * rng.uniform(0.45, 1.0), thick * rng.uniform(0.5, 1.0)) for i in range(n)]

    def paint(self, col, d, sun, st):
        c, e, up = frame(self.az, self.el)
        m = (d @ c) > math.cos(min(70.0, self.length * 0.9) * DEG)
        idx = np.nonzero(m)
        dd = d[idx]
        z = dd @ c
        px = (dd @ e) / z / DEG
        py = (dd @ up) / z / DEG
        ca, sa = math.cos(self.angle * DEG), math.sin(self.angle * DEG)
        x, y = px * ca + py * sa, -px * sa + py * ca
        a = np.zeros_like(x)
        lit = np.zeros_like(x)
        for ox, oy, ln, th in self.strands:
            t = (x - ox) / (ln * 0.5)
            yc = oy + self.bend * t * t * ln * 0.1
            prof = np.clip(1 - t * t, 0, 1) ** 0.6
            half = th * prof
            dist = np.abs(y - yc) - half
            soft = 0.25 + th * 0.35
            ai = sstep(soft, -soft * 0.4, dist) * sstep(-1.0, -0.8, -np.abs(t))
            a = np.maximum(a, ai)
            # the edge towards the sun (below for a low sun) catches light
            lit = np.maximum(lit, ai * sstep(0.1, -0.6, (y - yc) / (half + 1e-3)))
        sunv = np.array([sun @ e, sun @ up], np.float32)
        near = float(sstep(-0.3, 0.9, float(sun @ c)))
        sh, md, lt, rm = [mix(hexc(a_), hexc(b_), near) for a_, b_ in zip(st["cloud_away"], st["cloud_near"])]
        base = mix(sh, md, 0.55)
        cc = mix(np.broadcast_to(base, (len(x), 3)), mix(md, lt, 0.6 + 0.4 * near), sstep(0.35, 0.55, lit))
        sky_here = col[idx]
        # thin clouds: a bit translucent so they stay "high" and light
        col[idx] = mix(sky_here, cc, a * self.alpha)


# ---------------------------------------------------------------- compositions

def _dusk_clouds():
    C = Cumulus
    cl = [
        # sun side: low banks either side of the sun (backlit: dark bodies with gold rims)
        C(26, 4.0, 30, 7, seed=1, squash=0.7, flat=3),
        C(52, 6.0, 24, 9, seed=2, squash=0.8),
        C(-30, 4.5, 26, 7, seed=3, squash=0.7, flat=3),
        C(-10, 12.0, 12, 4, seed=4, squash=0.8, flat=3),
        # flanks: big towering cumulus, lit warmly on the sun side
        C(98, 6.0, 36, 22, seed=5, squash=0.95),
        C(-95, 5.0, 42, 19, seed=6, squash=0.95),
        C(-62, 21.0, 16, 5, seed=7, squash=0.8, flat=3),
        C(68, 24.0, 13, 4.5, seed=8, squash=0.8, flat=3),
        # away from the sun: front-lit pink giants on the opposite horizon
        C(168, 5.0, 46, 24, seed=9, squash=0.95),
        C(-148, 5.0, 32, 14, seed=10, squash=0.9),
        C(-172, 19.0, 15, 5, seed=11, squash=0.8, flat=3),
        C(132, 15.0, 18, 6, seed=12, squash=0.85, flat=3),
        C(-122, 27.0, 12, 4, seed=13, squash=0.8, flat=3),
    ]
    strokes = [
        # thin glowing streaks across the setting sun
        Stroke(-6, 2.2, 36, 0.35, angle=0, bend=0.05, seed=31, n=2, spread=3.0, alpha=0.9),
        Stroke(14, 7.5, 30, 0.3, angle=2, bend=-0.05, seed=32, n=2, spread=3.5, alpha=0.85),
        # soft high wisps
        Stroke(-22, 31, 46, 1.4, angle=6, bend=0.25, seed=21),
        Stroke(32, 40, 56, 1.3, angle=-10, bend=-0.3, seed=22),
        Stroke(118, 37, 50, 1.2, angle=12, bend=0.3, seed=23),
        Stroke(-112, 45, 46, 1.1, angle=-6, bend=0.2, seed=24),
        Stroke(176, 34, 40, 1.2, angle=4, bend=-0.25, seed=25),
        Stroke(4, 60, 44, 1.0, angle=22, bend=0.25, seed=26, n=1),
        Stroke(-62, 57, 36, 1.0, angle=8, bend=-0.25, seed=28, n=1),
    ]
    return cl, strokes


def _ember_clouds():
    C = Cumulus
    cl = []
    rng = np.random.default_rng(77)
    # a heavy, broken deck of ash clouds all round, lit red from below
    for i in range(14):
        az = -180 + i * (360 / 14) + rng.uniform(-6, 6)
        cl.append(C(az, rng.uniform(7, 11), rng.uniform(22, 32), rng.uniform(6, 8), seed=100 + i,
                    squash=0.65, flat=3.5, base_soft=1.2))
    # a few towering ash plumes on the horizon
    cl += [C(-46, 2.0, 20, 26, seed=301, squash=1.0, flat=1.6),
           C(120, 2.0, 24, 22, seed=302, squash=1.0, flat=1.6),
           C(-138, 2.0, 18, 18, seed=303, squash=1.0, flat=1.6)]
    strokes = [Stroke(-2, 2.5, 40, 0.4, angle=0, bend=0.05, seed=41, n=2, spread=3.0, alpha=0.9)]
    return cl, strokes


def _fair_clouds(seed, n_low, n_mid, n_strokes, low_w=(18, 30), low_h=(7, 13), mid_flat=3.0, deck=0):
    """Fair-weather sky: towering cumulus spread round the horizon, flatter mid-level clouds, cirrus
    strokes high up; `deck` adds a broken low stratus layer (winter)."""
    C = Cumulus
    rng = np.random.default_rng(seed)
    cl = []
    for i in range(n_low):
        az = -180 + (i + rng.uniform(0.2, 0.8)) * 360 / n_low
        el, w, h = rng.uniform(3.0, 7.0), rng.uniform(*low_w), rng.uniform(*low_h)
        cl.append(C(az, el, w, h, seed=seed + i, squash=rng.uniform(0.45, 0.95), lumpy=1.5))
        if h > 8 and rng.random() < 0.7:  # a tower growing out of the top: the classic summer cumulus
            cl.append(C(az + rng.uniform(-0.15, 0.15) * w, el + h * 0.45, w * rng.uniform(0.45, 0.6), h * 0.75,
                        seed=seed + 300 + i, squash=0.95, lumpy=1.6, flat=1.7))
    for i in range(n_mid):
        az = -180 + (i + rng.uniform(0.1, 0.9)) * 360 / max(n_mid, 1)
        cl.append(C(az, rng.uniform(16, 34), rng.uniform(9, 16), rng.uniform(3, 5), seed=seed + 50 + i,
                    squash=0.8, flat=mid_flat))
    for i in range(deck):
        az = -180 + (i + rng.uniform(0, 1)) * 360 / deck
        cl.append(C(az, rng.uniform(7, 12), rng.uniform(20, 30), rng.uniform(4, 6), seed=seed + 100 + i,
                    squash=0.65, flat=3.5, base_soft=1.0))
        cl[-1].deck = True
    strokes = []
    for i in range(n_strokes):
        strokes.append(Stroke(rng.uniform(-180, 180), rng.uniform(22, 40), rng.uniform(30, 46), rng.uniform(0.9, 1.3),
                              angle=rng.uniform(-15, 15), bend=rng.uniform(-0.3, 0.3), seed=seed + 200 + i))
    return cl, strokes


COMPOSE = {
    "day": lambda: _fair_clouds(500, 11, 8, 4),
    "arid": lambda: _fair_clouds(600, 3, 1, 6, low_w=(20, 30), low_h=(5, 8)),
    "cold": lambda: _fair_clouds(700, 7, 5, 2, low_h=(6, 10), deck=12),
    "golden": lambda: _fair_clouds(800, 10, 6, 5),
    "tropic": lambda: _fair_clouds(900, 9, 5, 3, low_h=(6, 10)),
    "blossom": lambda: _fair_clouds(1000, 7, 7, 4, low_h=(4, 7)),
    # The 16-cloud deck sat at elevation 7-12 deg, which the sky shader's horizon haze used to erase
    # entirely (it reached 12.7 deg). The haze band is now 0-7.4 deg, so the deck is lifted and spread
    # to 4-18 deg where it can actually be seen.
    "murk": lambda: _fair_clouds(1100, 6, 10, 10, low_h=(4, 7), deck=18),
}


def _ember_overcast(col, d, el, sun, st):
    """A dark smoky ceiling around the zenith with a ragged, painted lower edge."""
    el_deg = el / DEG
    n = fbm3(d * 3.0 + np.array([1.3, 0.0, 2.1], np.float32), 3, seed=31)
    edge = 66.0 + (n - 0.5) * 16.0
    a = sstep(edge - 2.0, edge + 2.0, el_deg)
    inner = sstep(edge + 2.0, edge + 9.0, el_deg)
    under = hexc("#7a2c28")
    body = mix(hexc("#4a2226"), hexc("#341a20"), sstep(60, 90, el_deg))
    swirl = fbm3(d * 6.0, 2, seed=37)
    body = mix(body, hexc("#4a2026"), sstep(0.55, 0.62, swirl) * 0.6)
    c = mix(under, body, inner)
    col[:] = mix(col, c, a)


def with_satellites(clouds, seed):
    """2-3 small detached puffs beside each puffy cumulus (not the flat decks), each with its own seed,
    so a cloud never stands alone in the same shape twice."""
    rng = np.random.default_rng(seed)
    out = list(clouds)
    for k, c in enumerate(clouds):
        if c.width < 10 or c.squash < 0.5 or getattr(c, "deck", False):
            continue
        for j in range(int(rng.integers(2, 4))):
            side = rng.choice([-1, 1])
            w = c.width * rng.uniform(0.12, 0.28)
            out.append(Cumulus(c.az + side * (c.width * 0.5 + w * rng.uniform(0.2, 0.9)),
                               max(1.5, c.el + rng.uniform(-0.2, 0.6) * c.height),
                               w, c.height * rng.uniform(0.25, 0.45), seed=seed * 31 + k * 7 + j * 1009 + 1,
                               squash=rng.uniform(0.45, 0.95), lumpy=rng.uniform(0.9, 1.5)))
    return out


def more_cirrus(strokes, n, seed):
    """Extra high cirrus strokes (thin, faint, scattered over the upper sky)."""
    rng = np.random.default_rng(seed)
    return strokes + [Stroke(rng.uniform(-180, 180), rng.uniform(26, 62), rng.uniform(24, 50), rng.uniform(0.6, 1.1),
                             angle=rng.uniform(-20, 20), bend=rng.uniform(-0.35, 0.35), seed=seed + i,
                             n=int(rng.integers(1, 4)), alpha=rng.uniform(0.45, 0.75)) for i in range(n)]


def paint_sky(style):
    st = STYLES[style]
    d, el = equirect_dirs()
    sun = direction(np.float32(st["sun_az"] * DEG), np.float32(st["sun_el"] * DEG))
    col, ang = paint_gradient(d, el, sun, st)
    if style == "dusk":
        clouds, strokes = _dusk_clouds()
    elif style == "ember":
        _ember_overcast(col, d, el, sun, st)
        clouds, strokes = _ember_clouds()
    else:
        clouds, strokes = COMPOSE[style]()
    if style != "ember":  # ember's sky is a smoke ceiling: its few clouds stay as they are
        clouds = with_satellites(clouds, sum(map(ord, style)))
        strokes = more_cirrus(strokes, {"dusk": 4, "murk": 4}.get(style, 6), 4000 + sum(map(ord, style)))
    for s in strokes:
        s.paint(col, d, sun, st)
    # far clouds first so near (big, low) ones overlap them
    for c in sorted(clouds, key=lambda c: -c.el):
        c.paint(col, d, sun, st)
    # the sun itself: a soft painted core (the engine adds its own analytic disc on top)
    core = np.exp(-ang / 1.2)
    col = mix(col, hexc(st["glow"][0][0]), np.clip(core, 0, 1) * 0.8)
    # below the horizon: fade to a darker haze colour (terrain and fog cover it anyway)
    return np.clip(col, 0, 1), sun, st


# ---------------------------------------------------------------- output

def build_painted_sky(name, out_path, style):
    """Paint the sky `style` (a STYLES key) and write it in the engine .sky format.
    Returns the sRGB float image (H x W x 3) for previews."""
    rgb, sun, st = paint_sky(style)
    lin = srgb_to_linear(rgb)
    # normalise: the brightest sky (99.5th percentile, upper hemisphere) lands near 0.8 linear
    lum = lin[: H // 2] @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    ref = float(np.percentile(lum, 99.5))
    lin = lin * (0.8 / max(ref, 1e-4)) if ref > 0.8 else lin
    lin = np.clip(lin, 0, 1)
    rgb = linear_to_srgb(lin).astype(np.float32)
    zen = lin[: H // 6].reshape(-1, 3).mean(0)
    hor = lin[int(H * 0.44): H // 2].reshape(-1, 3).mean(0)
    sun_az = math.atan2(float(sun[2]), float(sun[0]))
    sun_el = math.asin(float(sun[1]))
    data = etc2_rgb((rgb * 255 + 0.5).astype(np.uint8))
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(struct.pack("<4sIII", b"ASHS", 1, W, H))
        f.write(struct.pack("<8f", sun_az, sun_el, *zen, *hor))
        f.write(data)
    print(f"  sky {name} ({style}): sun az {math.degrees(sun_az):.1f} el {math.degrees(sun_el):.1f} "
          f"zenith {np.round(zen, 4)} horizon {np.round(hor, 4)}")
    return rgb, dict(sun_az=sun_az, sun_el=sun_el, zenith=zen, horizon=hor)


# ---------------------------------------------------------------- previews (mimic the engine sky shader)

BIOME = {  # skyScale, sunColor, exposure, grade, fogTint, lift (deg) - from engine/biome.cpp
    "dusk": (1.25, (1.0, 0.6, 0.32), 1.5, (1.015, 1.0, 0.965), (1, 1, 1), 6.0),
    "ember": (1.1, (1.0, 0.42, 0.2), 1.6, (1.04, 0.98, 0.93), (1.1, 0.85, 0.75), 6.0),
    "day": (1.0, (1.0, 0.94, 0.84), 1.3, (1.0, 1.0, 1.0), (1, 1, 1), 4.0),
    "arid": (1.0, (1.0, 0.92, 0.78), 1.25, (1.02, 1.0, 0.97), (1, 1, 1), 4.0),
    "cold": (1.0, (1.0, 0.86, 0.76), 1.3, (0.98, 1.0, 1.03), (1, 1, 1), 5.0),
    "golden": (1.1, (1.0, 0.78, 0.5), 1.4, (1.02, 1.0, 0.97), (1, 1, 1), 5.0),
    "tropic": (1.0, (1.0, 0.95, 0.82), 1.3, (1.0, 1.01, 0.99), (1, 1, 1), 4.0),
    "blossom": (1.0, (1.0, 0.9, 0.8), 1.3, (1.02, 1.0, 1.0), (1, 1, 1), 4.0),
    "murk": (1.0, (0.96, 0.92, 0.78), 1.2, (0.98, 1.0, 0.97), (1, 1, 1), 4.0),
}


def _aces(c, exposure):
    inm = np.array([[0.59719, 0.35458, 0.04823], [0.07600, 0.90834, 0.01566], [0.02840, 0.13383, 0.83777]])
    outm = np.array([[1.60475, -0.53108, -0.07367], [-0.10208, 1.10813, -0.00605], [-0.00327, -0.07276, 1.07602]])
    v = (c * (exposure / 0.6)) @ inm.T
    a = v * (v + 0.0245786) - 0.000090537
    b = v * (0.983729 * v + 0.4329510) + 0.238081
    return np.clip((a / b) @ outm.T, 0, 1)


def render_view(rgb, info, style, yaw_deg, pitch_deg=8.0, fov=90.0, w=960, h=540, hills=True):
    """Pinhole render of the sky the way renderer.cpp/shaders.h draw it (yaw relative to the sun)."""
    scale, sun_col, expo, grade, fog_tint, lift = BIOME[style]
    lin = srgb_to_linear(rgb)
    lift_r = lift * DEG
    sun_el = info["sun_el"] + lift_r
    sun_dir = direction(np.float32(0.0), np.float32(sun_el))  # preview: world sun at az 0
    rot = info["sun_az"] / (2 * math.pi)
    yaw, pitch = yaw_deg * DEG, pitch_deg * DEG
    f = direction(np.float32(yaw), np.float32(pitch))
    r = np.cross(f, [0, 1, 0]).astype(np.float32)
    r /= np.linalg.norm(r)
    u = np.cross(r, f)
    tx = math.tan(fov * DEG / 2)
    xs = (np.arange(w) + 0.5) / w * 2 - 1
    ys = 1 - (np.arange(h) + 0.5) / h * 2
    X, Y = np.meshgrid(xs * tx, ys * tx * h / w)
    dd = f + X[..., None] * r + Y[..., None] * u
    dd /= np.linalg.norm(dd, axis=-1, keepdims=True)
    el = np.arcsin(np.clip(dd[..., 1], -1, 1))
    el = el - lift_r * np.cos(el)
    uu = (np.arctan2(dd[..., 2], dd[..., 0]) / (2 * math.pi) + 0.5 + rot) % 1.0
    vv = 0.5 - el / math.pi
    # bilinear sample
    fx, fy = uu * W - 0.5, np.clip(vv * H - 0.5, 0, H - 1.001)
    x0, y0 = np.floor(fx).astype(int), np.floor(fy).astype(int)
    ax, ay = (fx - x0)[..., None], (fy - y0)[..., None]
    x0 %= W
    x1 = (x0 + 1) % W
    col = (lin[y0, x0] * (1 - ax) + lin[y0, x1] * ax) * (1 - ay) + (lin[y0 + 1, x0] * (1 - ax) + lin[y0 + 1, x1] * ax) * ay
    col = col * scale
    s = np.clip(dd @ sun_dir, 0, 1)
    disc = np.array(sun_col) * 1.6
    col = col + disc * (s ** 900 * 6 + s ** 60 * 0.35)[..., None]
    fog = np.array(info["horizon"]) * np.array(fog_tint) * scale
    fog_sun = fog * np.array([1.7, 1.2, 0.8])
    haze = 1 - sstep(-0.02, 0.22, dd[..., 1])
    fogc = fog + (fog_sun - fog) * (s ** 6)[..., None]
    col = col + (fogc - col) * (haze * haze * 0.9)[..., None]
    if hills:  # a flat painted hill silhouette so the horizon reads like in game
        hx = np.arctan2(dd[..., 2], dd[..., 0])
        hill = 0.6 * DEG + (np.sin(hx * 7 + 1) * 0.6 + np.sin(hx * 17) * 0.25 + 0.7) * DEG
        mask = sstep(0.0005, -0.0005, np.arcsin(np.clip(dd[..., 1], -1, 1)) - hill)
        hillc = fog * 0.75
        col = col + (hillc - col) * mask[..., None]
    # finalize (shaders.h kFinalize)
    uvx, uvy = np.meshgrid(np.arange(w) / w, np.arange(h) / h)
    dvig = np.sqrt((uvx - 0.5) ** 2 + (uvy - 0.5) ** 2)
    col = col * (0.74 + 0.26 * sstep(0.86, 0.22, dvig))[..., None]
    lum = col @ np.array([0.299, 0.587, 0.114])
    col = col + (lum[..., None] - col) * 0.06
    col = col * np.array(grade)
    col = np.sqrt(_aces(col, expo))
    return np.clip(col, 0, 1)


def _characters():
    """Cut the anime lineup out of its (row-constant) gradient background for side-by-side checks."""
    path = "/tmp/claude-0/vrm/v6.png"
    if not os.path.exists(path):
        return None
    im = np.asarray(Image.open(path).convert("RGB"), np.float32) / 255.0
    bg = np.median(np.concatenate([im[:, :60], im[:, -60:]], 1), 1)[:, None, :]
    diff = np.abs(im - bg).max(-1)
    a = sstep(0.03, 0.07, diff)
    from scipy import ndimage
    a = ndimage.binary_closing(a > 0.5, iterations=3).astype(np.float32)
    a = ndimage.binary_fill_holes(a > 0.5).astype(np.float32)
    a = ndimage.gaussian_filter(a, 0.7)
    return im, a


def composite_characters(view, chars, height_frac=0.62):
    if chars is None:
        return view
    im, a = chars
    h, w = view.shape[:2]
    ys, xs = np.nonzero(a > 0.5)
    im, a = im[ys.min():ys.max() + 1, xs.min():xs.max() + 1], a[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
    th = int(h * height_frac)
    tw = int(im.shape[1] * th / im.shape[0])
    im = np.asarray(Image.fromarray((im * 255).astype(np.uint8)).resize((tw, th), Image.LANCZOS), np.float32) / 255
    a = np.asarray(Image.fromarray((a * 255).astype(np.uint8)).resize((tw, th), Image.LANCZOS), np.float32) / 255
    out = view.copy()
    x0, y0 = (w - tw) // 2, h - th - int(h * 0.04)
    region = out[y0:y0 + th, x0:x0 + tw]
    out[y0:y0 + th, x0:x0 + tw] = region * (1 - a[..., None]) + im * a[..., None]
    return out


def save(img, path):
    Image.fromarray((np.clip(img, 0, 1) * 255 + 0.5).astype(np.uint8)).save(path)


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    chars = _characters()
    for style in (sys.argv[1:] or ("dusk", "ember", "day", "arid", "cold", "golden", "tropic", "blossom", "murk")):
        rgb, info = build_painted_sky(style, os.path.join(OUT_DIR, f"sky_{style}.sky"), style)
        eq = np.asarray(Image.fromarray((rgb * 255 + 0.5).astype(np.uint8)).resize((1024, 512), Image.LANCZOS))
        Image.fromarray(eq).save(os.path.join(OUT_DIR, f"{style}_equirect.png"))
        views = []
        for tag, yaw, pitch in (("sun", 0, 8), ("away", 180, 8), ("side", 90, 12), ("up", 30, 55)):
            v = render_view(rgb, info, style, yaw, pitch)
            save(v, os.path.join(OUT_DIR, f"{style}_view_{tag}.png"))
            views.append(v)
        save(composite_characters(views[0], chars), os.path.join(OUT_DIR, f"{style}_chars_sun.png"))
        save(composite_characters(views[1], chars), os.path.join(OUT_DIR, f"{style}_chars_away.png"))
        # 2x2 sheet: sun / away / side / up
        top = np.concatenate(views[:2], 1)
        bot = np.concatenate(views[2:], 1)
        save(np.concatenate([top, bot], 0)[::2, ::2], os.path.join(OUT_DIR, f"{style}_views.png"))
    print("previews in", OUT_DIR)


if __name__ == "__main__":
    main()
