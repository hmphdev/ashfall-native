"""Painted tileable ground and bark layers for the extra biomes (swamp, savanna, coast, cherry grove,
badlands, jungle). Same language as stylized_surfaces.py: soft value patches in a few painted steps,
a handful of confident vector details, no photo grain, no baked light.

    biome_layers() -> {name: common.Layer}

Layers (all 512 px, alpha = roughness):
  ground_mud       dark wet swamp mud: olive-brown patches, algae, glossy puddles, reed stubs and sticks
  dry_earth        red-ochre packed earth with a partial crack network and pale pebbles
  ground_savanna   golden dry-grass floor with tufts, seed heads and bare earth specks
  beach_sand       pale ivory sand, soft ripples, tiny shells
  shingle          wet sand packed with rounded pebbles (tide line)
  ground_petals    spring meadow with drifts of fallen pink petals
  terracotta       badlands ground: wavy stripes of red, orange, cream, maroon and white, dried cracks
  mesa_rock        badlands cliff / hoodoo strata: bold bands, vertical fluting, talus lips
  ground_jungle    dark saturated green floor: big fallen leaves, roots, moss, bright sprouts
  bark_palm        ringed palm trunk with chevron leaf scars
  bark_cherry      dark purple-brown cherry bark with pale horizontal lenticels
"""
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from stylized_surfaces import (  # noqa: E402
    C, Paint, S, _XX, _YY, bands, blur, brush, cells, finish, fbm, luma, mix, noise, over, per_cell, ramp,
    smoothstep, walk, warp)


def _speckle(p, hp, rng, n, size, cols, alb, shadow=0.45, shape="ellipse", hscale=1.0, wobble=0.12):
    """Rounded pebbles / flakes with a dark under-rim (the painted-ink look used by path_dirt)."""
    for _ in range(n):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        r = rng.uniform(*size)
        rot = rng.uniform(0, math.pi)
        col = cols[int(rng.integers(len(cols)))] * rng.uniform(0.9, 1.08)
        under = alb[int(y) % S, int(x) % S] * shadow
        p.ellipse(x, y + 0.7, r + 1.2, r * 0.75 + 1.2, under, rot=rot, wobble=wobble, rng=rng, seg=14)
        p.ellipse(x, y, r, r * 0.75, col, rot=rot, wobble=wobble * 0.8, rng=rng, seg=14)
        p.ellipse(x - r * 0.15, y - r * 0.15, r * 0.5, r * 0.34, col * 1.1, rot=rot, seg=10)
        hp.ellipse(x, y, r, r * 0.75, hscale, rot=rot, seg=12)


# =============================================================== swamp

def ground_mud():
    """Wet swamp mud: dark olive-brown in soft patches, green algae scum, glossy brown-teal puddles with a
    painted highlight rim, drowned sticks and reed stubs."""
    rng = np.random.default_rng(3101)
    # Low contrast and a finer patch scale on purpose: this is a tiling ground layer, and big dark/light
    # blocks (the old 0.16..0.33 ramp) stamped a chessboard across the swamp the moment it repeated.
    # BRIGHTNESS IS THE FIX HERE, not contrast. Measured end to end: this layer's albedo mean luma is
    # 53 sRGB, and after the murk hemisphere light, the sun, exposure 1.35 and ACES it lands on screen at
    # about 44 - against 120 for ground_grass and 141 for path_dirt through the identical pipeline. Real
    # wet earth reads at 90-140. The layer was not "dark and moody", it was almost black with an olive
    # cast, which is the whole difference between a swamp that looks rotten and one that looks broken.
    # The 84/33/12 patch scales and the 5 bands stay: the chessboard came from 120-150 px blobs, not
    # from amplitude at these scales, so lifting the ramp costs nothing in tiling.
    v = fbm(201, [(84, 0.5), (33, 0.32), (12, 0.18)])
    v = warp(v, (noise(202, 50) - 0.5) * 30, (noise(203, 50) - 0.5) * 30)
    b = bands(v, 5, 0.5)
    # Hue moved from 44 deg (olive/mustard) to about 33 deg (wet earth brown). 44 is a green-yellow
    # push that reads as sick, not wet.
    alb = ramp(b, [(0, C(0.32, 0.26, 0.18)), (0.5, C(0.40, 0.33, 0.23)), (1, C(0.48, 0.40, 0.29))])
    algae = bands(smoothstep(0.55, 0.68, noise(204, 100)), 2, 0.6)
    alb = mix(alb, ramp(b, [(0, C(0.24, 0.30, 0.14)), (1, C(0.36, 0.42, 0.20))]), algae * 0.30)
    pud_n = noise(205, 130) + 0.03 * (noise(206, 28) - 0.5)
    pud = smoothstep(0.62, 0.74, pud_n)
    rim = smoothstep(0.58, 0.64, pud_n) * (1 - pud)
    # Puddles go DARK and cool instead of nudging sideways: standing water reads as water because it
    # is a dark mirror, and 4% darker than the mud was never going to say that.
    alb = mix(alb, C(0.16, 0.14, 0.10), pud * 0.85)
    alb = mix(alb, alb * C(1.45, 1.40, 1.25), rim * 0.60)                        # wet lip
    alb *= brush(207, 0.035, scale=4, length=3, angle=0.5)[..., None]
    p, hp = Paint(), Paint(1)
    for _ in range(7):  # drowned sticks
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        tw = walk(rng, x, y, rng.uniform(0, 2 * math.pi), 6, 8, 0.18)
        p.line(tw, C(0.14, 0.11, 0.07), 3.6)
        p.line(tw, C(0.45, 0.35, 0.24), 3.0)
        hp.line(tw, 1.0, 3.0)
    for _ in range(46):  # cut reed stubs: little pale rings with a dark centre
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        r = rng.uniform(3.0, 5.0)
        p.ellipse(x, y + 0.5, r + 1.2, r * 0.8 + 1.2, C(0.13, 0.11, 0.07), seg=10)
        p.ellipse(x, y, r, r * 0.8, C(0.72, 0.68, 0.44), seg=10)
        p.ellipse(x, y, r * 0.45, r * 0.35, C(0.30, 0.32, 0.16), seg=8)
        hp.ellipse(x, y, r, r * 0.8, 1.0, seg=8)
    alb = over(alb, p)
    hr, _ = hp.get()
    # The normal was nearly flat: |n.xy| p95 measured 0.055, eight times flatter than ground_forest's
    # 0.45, so the cel terminator never broke across the mud and it shaded as one dead value. Mud is
    # lumpy; the relief is most of what makes a wet surface catch the light.
    h = b * 0.9 + hr[..., 0] * 1.0 - pud * 0.5
    rough = 0.92 - 0.38 * pud  # puddles are glossy
    return finish("ground_mud", alb, rough, h, 7.5)


# =============================================================== savanna

def dry_earth():
    """Red-ochre packed earth: warm patches, a partial polygon crack network with pale lips, pale pebbles."""
    rng = np.random.default_rng(3201)
    v = fbm(211, [(150, 0.55), (55, 0.3), (20, 0.15)])
    v = warp(v, (noise(212, 70) - 0.5) * 30, (noise(213, 70) - 0.5) * 30)
    b = bands(v, 4, 0.45)
    alb = ramp(b, [(0, C(0.50, 0.28, 0.18)), (0.5, C(0.60, 0.35, 0.22)), (1, C(0.70, 0.44, 0.28))])
    pale = bands(smoothstep(0.60, 0.70, noise(214, 120)), 2, 0.6)
    alb = mix(alb, alb * C(1.12, 1.08, 1.0) + C(0.04, 0.03, 0.02), pale * 0.6)
    pts = rng.random((46, 2))
    ids, d = cells(pts, warp_px=5, warp_scale=50, seed=3201)
    alb *= per_cell(ids, rng.uniform(0.93, 1.07, len(pts)))[..., None]
    keep = smoothstep(0.5, 0.6, noise(215, 90))
    w = 0.8 + 1.8 * noise(216, 40)
    crack = smoothstep(w + 1.0, w, d) * keep
    lip = smoothstep(w + 5, w + 1.2, d) * keep
    alb = mix(alb, alb * 1.14, lip * 0.45)
    alb = mix(alb, C(0.34, 0.17, 0.11), crack * 0.8)
    alb *= brush(217, 0.03, scale=4, length=4, angle=0.2)[..., None]
    p, hp = Paint(), Paint(1)
    _speckle(p, hp, rng, 34, (1.8, 4.5), [C(0.78, 0.66, 0.52), C(0.68, 0.55, 0.44), C(0.62, 0.52, 0.46)], alb)
    alb = over(alb, p)
    hr, _ = hp.get()
    h = b * 0.6 + np.sqrt(np.clip(d / 20, 0, 1)) * 0.35 - crack * 0.7 + blur(hr[..., 0], 1.0) * 1.0
    rough = np.full((S, S), 0.94, np.float32)
    return finish("dry_earth", alb, rough, h, 3.0)


def ground_savanna():
    """Dry-grass floor: straw gold and olive-tan patches, radiating dry tufts, seed heads and bare red
    earth specks (partner of dry_earth)."""
    rng = np.random.default_rng(3301)
    v = fbm(221, [(150, 0.55), (60, 0.3), (22, 0.15)])
    v = warp(v, (noise(222, 60) - 0.5) * 30, (noise(223, 60) - 0.5) * 30)
    b = bands(v, 4, 0.45)
    alb = ramp(b, [(0, C(0.44, 0.38, 0.18)), (0.45, C(0.56, 0.49, 0.24)), (1, C(0.70, 0.62, 0.32))])
    green = bands(smoothstep(0.62, 0.72, noise(224, 130)), 2, 0.6)
    alb = mix(alb, alb * C(0.78, 1.0, 0.72), green * 0.5)
    bare = smoothstep(0.66, 0.72, noise(225, 100))
    alb = mix(alb, ramp(b, [(0, C(0.50, 0.30, 0.19)), (1, C(0.62, 0.40, 0.26))]), bands(bare, 2, 0.6) * 0.35)
    alb *= brush(226, 0.03, scale=4, length=3, angle=1.0)[..., None]
    p, hp = Paint(), Paint(1)
    for i in range(190):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        local = alb[int(y) % S, int(x) % S]
        dark = i % 3 != 0
        col = local * (0.88 if dark else 1.15) * (C(1, 1, 1) if dark else C(1.04, 1.03, 0.9))
        nbl = int(rng.integers(3, 6))
        a0 = rng.uniform(0, 2 * math.pi)
        for k in range(nbl):
            a = a0 + k * 2 * math.pi / nbl + rng.normal(0, 0.3)
            L = rng.uniform(5, 11)
            tip = (x + math.cos(a) * L, y + math.sin(a) * L)
            mid = (x + math.cos(a + 0.25) * L * 0.5, y + math.sin(a + 0.25) * L * 0.5)
            p.poly([(x + math.cos(a + 1.57) * 1.2, y + math.sin(a + 1.57) * 1.2), mid, tip,
                    (x + math.cos(a - 1.57) * 1.2, y + math.sin(a - 1.57) * 1.2)], col)
            hp.line([(x, y), tip], 0.6, 1.4)
    for _ in range(22):  # seed heads: short bright dashes
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        a = rng.uniform(0, math.pi)
        p.line([(x, y), (x + math.cos(a) * 4, y + math.sin(a) * 4)], C(0.86, 0.78, 0.46), 1.5)
    _speckle(p, hp, rng, 14, (1.5, 3.2), [C(0.60, 0.40, 0.28), C(0.72, 0.58, 0.42)], alb)
    alb = over(alb, p)
    hr, _ = hp.get()
    h = b * 0.8 + hr[..., 0] * 0.8
    rough = np.full((S, S), 0.93, np.float32)
    return finish("ground_savanna", alb, rough, h, 2.5)


# =============================================================== coast

def beach_sand():
    """Pale ivory beach sand: soft warm-white patches, gentle low ripples with a faint cool lee, a few tiny
    shells and dark specks."""
    rng = np.random.default_rng(3401)
    v = fbm(231, [(170, 0.5), (60, 0.3), (22, 0.2)])
    b = bands(v, 4, 0.5)
    alb = ramp(b, [(0, C(0.80, 0.73, 0.58)), (0.5, C(0.88, 0.82, 0.67)), (1, C(0.95, 0.91, 0.78))])
    ph = 22 * _YY / S + 3 * _XX / S + (noise(232, 90) - 0.5) * 3.4
    rip = 0.5 + 0.5 * np.sin(2 * math.pi * ph)
    lee = 0.5 + 0.5 * np.sin(2 * math.pi * (ph - 0.2))
    crest = smoothstep(0.82, 0.96, rip) * smoothstep(0.35, 0.6, noise(233, 70))
    shade = smoothstep(0.86, 0.98, lee) * smoothstep(0.35, 0.6, noise(233, 70))
    alb = mix(alb, alb * C(1.05, 1.05, 1.04), crest * 0.6)
    alb = mix(alb, alb * C(0.86, 0.86, 0.9), shade * 0.5)
    alb *= brush(234, 0.02, scale=4, length=4, angle=0.0)[..., None]
    p, hp = Paint(), Paint(1)
    for i in range(34):  # specks of dark mineral sand
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        r = rng.uniform(0.8, 1.6)
        p.ellipse(x, y, r, r * 0.8, C(0.55, 0.48, 0.38), seg=6)
    shell = [C(0.98, 0.95, 0.9), C(0.96, 0.80, 0.76), C(0.92, 0.88, 0.80)]
    for i in range(16):  # small shells: a fan with a darker rim
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        r = rng.uniform(2.4, 4.2)
        rot = rng.uniform(0, 2 * math.pi)
        col = shell[i % 3]
        p.ellipse(x, y + 0.6, r + 1.1, r * 0.9 + 1.1, C(0.58, 0.50, 0.40), rot=rot, seg=10)
        p.ellipse(x, y, r, r * 0.9, col, rot=rot, point=0.3, seg=10)
        for k in (-1, 0, 1):
            a = rot + k * 0.5
            p.line([(x, y), (x + math.cos(a) * r * 0.9, y + math.sin(a) * r * 0.9)], col * 0.82, 0.7)
        hp.ellipse(x, y, r, r * 0.9, 1.0, seg=8)
    alb = over(alb, p)
    hr, _ = hp.get()
    h = rip * 0.35 + b * 0.5 + hr[..., 0] * 0.5
    rough = np.full((S, S), 0.95, np.float32)
    return finish("beach_sand", alb, rough, h, 1.8)


def shingle():
    """Tide-line shingle: damp grey-tan sand packed with rounded pebbles in greys, ochres and whites."""
    rng = np.random.default_rng(3501)
    v = fbm(241, [(130, 0.55), (50, 0.3), (20, 0.15)])
    b = bands(v, 3, 0.5)
    alb = ramp(b, [(0, C(0.40, 0.36, 0.29)), (0.5, C(0.49, 0.44, 0.35)), (1, C(0.57, 0.52, 0.42))])
    wet = smoothstep(0.55, 0.68, noise(242, 100))
    alb = mix(alb, alb * 0.82, wet * 0.6)
    alb *= brush(243, 0.03, scale=4, length=3, angle=0.3)[..., None]
    p, hp = Paint(), Paint(1)
    cols = [C(0.62, 0.60, 0.56), C(0.50, 0.50, 0.50), C(0.72, 0.68, 0.60), C(0.58, 0.50, 0.42),
            C(0.80, 0.78, 0.72), C(0.40, 0.42, 0.44), C(0.66, 0.58, 0.46)]
    _speckle(p, hp, rng, 190, (3.0, 8.5), cols, alb, shadow=0.38, wobble=0.1)
    _speckle(p, hp, rng, 60, (6.5, 12), cols, alb, shadow=0.36, wobble=0.1)
    alb = over(alb, p)
    hr, _ = hp.get()
    h = b * 0.3 + blur(hr[..., 0], 1.0) * 1.6
    rough = 0.84 - 0.12 * wet
    return finish("shingle", alb, rough, h, 3.5)


# =============================================================== cherry grove

def ground_petals():
    """Spring meadow floor: soft fresh green with drifts of fallen pink petals and a few white ones."""
    rng = np.random.default_rng(3601)
    v = fbm(251, [(150, 0.55), (60, 0.3), (22, 0.15)])
    v = warp(v, (noise(252, 60) - 0.5) * 30, (noise(253, 60) - 0.5) * 30)
    b = bands(v, 4, 0.45)
    alb = ramp(b, [(0, C(0.30, 0.44, 0.20)), (0.45, C(0.40, 0.55, 0.26)), (1, C(0.52, 0.66, 0.32))])
    drift = smoothstep(0.42, 0.56, noise(254, 90))
    alb = mix(alb, mix(alb, C(0.92, 0.72, 0.76), 0.18), bands(drift, 3, 0.5) * 0.5)  # pink wash under the drifts
    alb *= brush(255, 0.03, scale=4, length=3, angle=1.0)[..., None]
    p, hp = Paint(), Paint(1)
    for i in range(240):  # little grass tufts (as in ground_grass, fewer)
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        local = alb[int(y) % S, int(x) % S]
        col = local * (0.8 if i % 3 else 1.15)
        a0 = rng.uniform(0, 2 * math.pi)
        for k in range(4):
            a = a0 + k * 1.57 + rng.normal(0, 0.3)
            L = rng.uniform(5, 9)
            tip = (x + math.cos(a) * L, y + math.sin(a) * L)
            mid = (x + math.cos(a + 0.25) * L * 0.5, y + math.sin(a + 0.25) * L * 0.5)
            p.poly([(x + math.cos(a + 1.57) * 1.2, y + math.sin(a + 1.57) * 1.2), mid, tip,
                    (x + math.cos(a - 1.57) * 1.2, y + math.sin(a - 1.57) * 1.2)], col)
    pet = [C(0.97, 0.74, 0.80), C(0.94, 0.62, 0.72), C(0.99, 0.86, 0.88), C(0.90, 0.52, 0.64), C(1.0, 0.95, 0.95)]
    n = 0
    while n < 900:
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        if rng.random() > 0.15 + 0.85 * drift[int(y) % S, int(x) % S]:
            continue
        n += 1
        L = rng.uniform(2.8, 4.6)
        rot = rng.uniform(0, math.pi)
        col = pet[int(rng.integers(len(pet)))] * rng.uniform(0.94, 1.04)
        p.ellipse(x, y + 0.5, L + 0.8, L * 0.55 + 0.8, C(0.42, 0.26, 0.28), rot=rot, point=0.5, seg=10)
        p.ellipse(x, y, L, L * 0.55, col, rot=rot, point=0.5, seg=10)
        hp.ellipse(x, y, L, L * 0.55, 0.6, rot=rot, seg=8)
    alb = over(alb, p)
    hr, _ = hp.get()
    h = b * 0.8 + hr[..., 0] * 0.6
    rough = np.full((S, S), 0.93, np.float32)
    return finish("ground_petals", alb, rough, h, 2.0)


# =============================================================== badlands

_TERRA = [C(0.64, 0.34, 0.25), C(0.78, 0.53, 0.35), C(0.80, 0.66, 0.52), C(0.55, 0.33, 0.30), C(0.84, 0.72, 0.58)]


def terracotta():
    """Badlands ground: wavy contour stripes (5 per tile) of brick red, orange, cream, maroon and chalk, a
    painted dark line between stripes, dried-clay cracks in the pale ones. Stripes follow a warped
    horizontal axis so the ground reads as eroded strata laid flat."""
    rng = np.random.default_rng(3701)
    t = 5 * _YY / S + (noise(261, 100) - 0.5) * 0.9 + (noise(262, 40) - 0.5) * 0.25
    band = np.floor(t).astype(np.int64) % 5
    alb = np.array(_TERRA, np.float32)[band]
    v = bands(fbm(263, [(110, 0.6), (40, 0.4)]), 3, 0.5)
    alb *= (0.92 + 0.16 * v)[..., None]
    f = t - np.floor(t)
    seam = smoothstep(0.07, 0.0, f) + smoothstep(0.93, 1.0, f)
    lip = smoothstep(0.07, 0.17, f) * smoothstep(0.34, 0.17, f)
    alb = mix(alb, alb * 1.12, lip * 0.5)
    alb = mix(alb, C(0.32, 0.15, 0.12), np.clip(seam, 0, 1) * 0.7)
    ids, d = cells(rng.random((60, 2)), warp_px=4, warp_scale=40, seed=3701)
    pale = smoothstep(0.7, 0.85, luma(alb))
    keep = smoothstep(0.38, 0.5, noise(264, 70)) * (0.35 + 0.65 * pale)
    crack = smoothstep(1.7, 0.5, d) * keep
    alb = mix(alb, alb * 0.5, crack * 0.8)
    alb *= brush(265, 0.03, scale=4, length=4, angle=0.0)[..., None]
    p, hp = Paint(), Paint(1)
    _speckle(p, hp, rng, 24, (1.6, 3.8), [C(0.80, 0.64, 0.5), C(0.60, 0.36, 0.28)], alb)
    alb = over(alb, p)
    hr, _ = hp.get()
    h = (band % 3) * 0.2 + v * 0.3 - np.clip(seam, 0, 1) * 0.5 - crack * 0.5 + hr[..., 0] * 0.6
    rough = np.full((S, S), 0.93, np.float32)
    return finish("terracotta", alb, rough, h, 3.0, soften=1.0)


def mesa_rock():
    """Badlands cliff and hoodoo skin (image top = up): 7 bold strata of maroon, brick, orange, cream and
    purple-grey, vertical weathering flutes dropping from each ledge, a dark joint between strata and a
    light lip under every ledge."""
    rng = np.random.default_rng(3801)
    t = 7 * _YY / S + (noise(271, 90) - 0.5) * 0.9
    band = np.floor(t).astype(np.int64) % 7
    pal = np.array([C(0.58, 0.28, 0.22), C(0.80, 0.44, 0.27), C(0.90, 0.78, 0.60), C(0.46, 0.24, 0.26),
                    C(0.72, 0.36, 0.24), C(0.86, 0.60, 0.38), C(0.62, 0.40, 0.38)], np.float32)
    alb = pal[band]
    f = t - np.floor(t)
    # flutes: vertical streaks darker where they cut into the stratum, stronger near the lower edge
    flute = 0.5 + 0.5 * np.sin(2 * math.pi * (11 * _XX / S + (noise(272, 60) - 0.5) * 3.0))
    flute = bands(flute, 4, 0.5)
    alb *= (1.0 - 0.16 * flute * (0.4 + 0.6 * f))[..., None]
    alb *= (0.92 + 0.16 * bands(fbm(273, [(120, 0.6), (40, 0.4)]), 3, 0.5))[..., None]
    seam = smoothstep(0.06, 0.0, f) + smoothstep(0.94, 1.0, f)
    lip = smoothstep(0.08, 0.18, f) * smoothstep(0.30, 0.18, f)
    alb = mix(alb, alb * 1.15, lip * 0.55)
    alb = mix(alb, C(0.26, 0.12, 0.10), np.clip(seam, 0, 1) * 0.85)
    alb *= brush(274, 0.03, scale=4, length=4, angle=1.57)[..., None]
    h = bands(flute, 3, 0.5) * 0.5 + (band % 3) * 0.2 - np.clip(seam, 0, 1) * 0.6 + lip * 0.3
    rough = np.full((S, S), 0.9, np.float32)
    return finish("mesa_rock", alb, rough, h, 4.5, soften=1.0)


# =============================================================== jungle

def ground_jungle():
    """Jungle floor: deep saturated greens in broad patches, big fallen leaves (some yellowing), tangled
    roots, damp moss and a few bright young sprouts."""
    rng = np.random.default_rng(3901)
    v = fbm(281, [(130, 0.55), (50, 0.3), (18, 0.15)])
    v = warp(v, (noise(282, 60) - 0.5) * 30, (noise(283, 60) - 0.5) * 30)
    b = bands(v, 4, 0.45)
    alb = ramp(b, [(0, C(0.10, 0.17, 0.07)), (0.5, C(0.17, 0.27, 0.10)), (1, C(0.25, 0.38, 0.14))])
    soil = bands(smoothstep(0.62, 0.72, noise(284, 110)), 2, 0.6)
    alb = mix(alb, ramp(b, [(0, C(0.20, 0.15, 0.09)), (1, C(0.30, 0.23, 0.13))]), soil * 0.7)
    alb *= brush(285, 0.035, scale=4, length=3, angle=0.7)[..., None]
    p, hp = Paint(), Paint(1)
    for _ in range(11):  # roots
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        tw = walk(rng, x, y, rng.uniform(0, 2 * math.pi), 9, 8, 0.22)
        p.line(tw, C(0.07, 0.05, 0.03), 4.6)
        p.line(tw, C(0.27, 0.19, 0.11), 3.0)
        p.line(tw, C(0.36, 0.26, 0.15), 1.0)
        hp.line(tw, 1.0, 4.0)
    leaf = [C(0.12, 0.30, 0.10), C(0.18, 0.40, 0.13), C(0.10, 0.24, 0.10), C(0.30, 0.46, 0.16), C(0.50, 0.50, 0.17),
            C(0.40, 0.28, 0.12)]
    for i in range(240):
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        L = rng.uniform(8, 16)
        W = L * rng.uniform(0.38, 0.5)
        rot = rng.uniform(0, math.pi)
        col = leaf[int(rng.integers(len(leaf)))] * rng.uniform(0.85, 1.08)
        p.ellipse(x, y, L + 1.0, W + 1.0, col * 0.4, rot=rot, point=0.6, seg=16)
        p.ellipse(x, y, L, W, col, rot=rot, point=0.6, seg=16)
        p.line([(x - math.cos(rot) * L * 0.85, y - math.sin(rot) * L * 0.85),
                (x + math.cos(rot) * L * 0.85, y + math.sin(rot) * L * 0.85)], col * 1.3, 0.9)
        hp.ellipse(x, y, L, W, 1.0, rot=rot, point=0.6, seg=12)
    for _ in range(22):  # sprouts: bright two-leaf seedlings
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        a = rng.uniform(0, 2 * math.pi)
        for k in (-1, 1):
            p.ellipse(x + math.cos(a + k * 1.2) * 3, y + math.sin(a + k * 1.2) * 3, 3.4, 1.9,
                      C(0.46, 0.66, 0.22), rot=a + k * 1.2, point=0.6, seg=10)
    alb = over(alb, p)
    hr, _ = hp.get()
    h = b * 0.6 + hr[..., 0] * 0.9 + soil * 0.2
    rough = np.full((S, S), 0.93, np.float32)
    return finish("ground_jungle", alb, rough, h, 2.6)


# =============================================================== bark (U around the trunk, V along it)

def bark_palm():
    """Palm trunk: ringed segments (16 rings per tile) of warm tan-grey, each ring a shallow chevron scar
    (the old frond base) with a dark under-line and light top lip, faint vertical fibres."""
    rng = np.random.default_rng(4001)
    n = 16
    ph = n * _YY / S + 0.3 * np.abs(((_XX / S * 3) % 1.0) - 0.5) * 2 - 0.15  # chevron: rings dip between 3 points
    ph = ph + (noise(291, 40) - 0.5) * 0.25
    f = ph - np.floor(ph)
    ring = np.floor(ph).astype(np.int64)
    base = np.array([C(0.60, 0.50, 0.38), C(0.55, 0.46, 0.35), C(0.64, 0.54, 0.41), C(0.52, 0.44, 0.34)], np.float32)
    alb = base[ring % 4]
    alb *= (0.9 + 0.2 * f[..., None])           # each segment lightens towards its top
    fib = bands(noise(292, 3, aniso=0.08, angle=0.0), 4, 0.5)
    alb *= (0.94 + 0.1 * fib)[..., None]
    line = smoothstep(0.1, 0.0, f) + smoothstep(0.9, 1.0, f) * 0.0
    lip = smoothstep(0.12, 0.28, f) * smoothstep(0.45, 0.28, f)
    alb = mix(alb, C(0.22, 0.17, 0.12), np.clip(line, 0, 1) * 0.8)
    alb = mix(alb, alb * 1.14, lip * 0.5)
    alb *= brush(293, 0.04, scale=3, length=0.12, angle=0.0)[..., None]
    h = f * 0.7 - line * 0.7 + fib * 0.2
    rough = np.full((S, S), 0.9, np.float32)
    return finish("bark_palm", alb, rough, h, 5.0)


def bark_cherry():
    """Cherry bark: dark smooth purple-brown with bold pale horizontal lenticels, long shallow vertical
    streaks and the odd lichen patch."""
    rng = np.random.default_rng(4101)
    v = bands(noise(301, 3, aniso=0.15, angle=0.0), 4, 0.5)
    v2 = bands(fbm(302, [(90, 0.6), (30, 0.4)]), 3, 0.5)
    alb = ramp(v * 0.6 + v2 * 0.4, [(0, C(0.20, 0.14, 0.15)), (0.5, C(0.30, 0.21, 0.21)), (1, C(0.40, 0.29, 0.28))])
    lich = bands(smoothstep(0.70, 0.78, noise(303, 50)), 2, 0.6)
    alb = mix(alb, C(0.40, 0.44, 0.32), lich * 0.3)
    alb *= brush(304, 0.04, scale=3, length=0.15, angle=0.0)[..., None]
    p, hp = Paint(), Paint(1)
    for _ in range(95):  # lenticels: horizontal pale dashes with a dark edge
        x, y = rng.uniform(0, S), rng.uniform(0, S)
        L = rng.uniform(10, 30)
        p.line([(x - L / 2, y + 0.6), (x + L / 2, y + 0.6)], C(0.10, 0.07, 0.08), 3.4)
        p.line([(x - L / 2, y), (x + L / 2, y)], C(0.74, 0.60, 0.55) * rng.uniform(0.85, 1.05), 2.0)
        hp.line([(x - L / 2, y), (x + L / 2, y)], 1.0, 2.6)
    alb = over(alb, p)
    hr, _ = hp.get()
    h = v * 0.5 + v2 * 0.3 + hr[..., 0] * 0.6
    rough = np.full((S, S), 0.88, np.float32)
    return finish("bark_cherry", alb, rough, h, 4.0)


RECIPES = {
    "ground_mud": ground_mud, "dry_earth": dry_earth, "ground_savanna": ground_savanna,
    "beach_sand": beach_sand, "shingle": shingle, "ground_petals": ground_petals,
    "terracotta": terracotta, "mesa_rock": mesa_rock, "ground_jungle": ground_jungle,
    "bark_palm": bark_palm, "bark_cherry": bark_cherry,
}

# Mean albedo luminance targets (same scale as stylized_surfaces.LEVELS)
LEVELS = {
    "ground_mud": 0.26, "dry_earth": 0.40, "ground_savanna": 0.50, "beach_sand": 0.60, "shingle": 0.46,
    "ground_petals": 0.40, "terracotta": 0.44, "mesa_rock": 0.46, "ground_jungle": 0.17,
    "bark_palm": 0.46, "bark_cherry": 0.27,
}


def biome_layers(only=None):
    from stylized_surfaces import level
    out = {}
    for name, fn in RECIPES.items():
        if only and name not in only:
            continue
        layer = fn()
        if name in LEVELS:
            level(layer, LEVELS[name])
        assert layer.name == name and layer.albedo.shape == (S, S, 3) and layer.normal.shape == (S, S, 2)
        out[name] = layer
    return out


if __name__ == "__main__":
    import time
    from stylized_surfaces import contact_sheet
    out_dir = "/tmp/claude-0/ashfall_wf/biome_art"
    os.makedirs(out_dir, exist_ok=True)
    t0 = time.time()
    layers = biome_layers(sys.argv[1:] or None)
    contact_sheet(layers, os.path.join(out_dir, "ground_sheet.png"), cell=420)
    contact_sheet(layers, os.path.join(out_dir, "ground_sheet_lit.png"), cell=420, lit=True)
    print(f"wrote {out_dir}/ground_sheet.png in {time.time() - t0:.0f}s")
