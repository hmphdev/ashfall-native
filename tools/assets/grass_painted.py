#!/usr/bin/env python3
"""Painted grass cards: image-generated clumps, keyed and packed into a cutout atlas layer.

The clumps are painted art (src/grass_sheet_source.png, a 2x2 sheet generated on flat magenta),
not procedural painting: on the terrain they read as the same hand-painted foliage language as the
birch leaves, which the procedural blade-clump generator cannot reach.

The key is exact, not a heuristic. The sheet's backdrop is pure magenta (Gemini's flat #FF00FF),
and no colour in the artwork has magenta in it, so

    alpha = 1 - clamp(min(R, B) - G, 0, 1)

is a matte with no guessing: background 1 -> alpha 0, any green/straw/white paint -> alpha 1. The
same test rejects pink/iliac blade edges that leaked onto the backdrop, then those pixels are
un-premultiplied against magenta to get the true paint colour back and desaturated so nothing reads
as a pink fringe against the ground.

Layer:  grass_painted  1024 px cutout atlas, 2x2, v0 = blade tips, v1 = base (like anime_grass).
Meshes: grass_painted0..3, crossed cards in the four variants, the family the plains scatter uses.

  python3 grass_painted.py <meshes.pak in> <textures.pak in> <out dir>
"""
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import common  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE = os.path.join(HERE, "src", "grass_sheet_source.png")
LAYER = "grass_painted"
ATLAS = 1024

# Atlas rect per clump: (u0, v0, u1, v1, aspect). v0 = tips, v1 = base.
# Filled in by build_layer() so the numbers always match the packed sheet.
RECTS = []


# ---------------------------------------------------------------- keying

def key_magenta(rgb):
    """RGBA float 0..1 from the flat-magenta sheet. Exact matte, then despill."""
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    magenta = np.clip(np.minimum(r, b) - g, 0, 1)      # 1 on the backdrop, ~0 on paint
    a = np.clip(1.0 - magenta * 1.15, 0, 1)            # 1.15 sharpens the soft edge
    a[a < 0.04] = 0.0
    a[a > 0.96] = 1.0

    # Drop specks only; never fill interior holes - the gaps between blades must stay clear or a
    # card turns into a solid silhouette.
    lab, n = ndimage.label(a > 0.5)
    if n:
        sizes = ndimage.sum(a > 0.5, lab, range(1, n + 1))
        keep = np.zeros(n + 1, bool)
        keep[1:][sizes > 6000] = True
        a *= keep[lab]

    a = ndimage.gaussian_filter(a, 0.5)
    a[a < 0.04] = 0.0

    # Un-premultiply the magenta that bled into the soft edge, then cap R/B at the green level so no
    # pixel can read as a pink fringe once the card is over dirt.
    m = np.array([1.0, 0.0, 1.0], np.float32)
    safe = np.maximum(a, 1e-3)[..., None]
    f = np.clip((rgb - (1.0 - a[..., None]) * m) / safe, 0, 1)
    cap = f[..., 1] * 1.10 + 0.02            # green's own level, a shade loose
    f[..., 0] = np.minimum(f[..., 0], np.maximum(cap, f[..., 0] * 0.35))
    f[..., 2] = np.minimum(f[..., 2], np.maximum(cap, f[..., 2] * 0.35))
    f = np.where(a[..., None] > 0.02, f, 0.0)
    return np.dstack([f, np.clip(a, 0, 1)]).astype(np.float32)


def _tight(rgba, pad=8):
    """Bounding box of the opaque island inside one quadrant, with a little air."""
    ys, xs = np.where(rgba[..., 3] > 0.5)
    h, w = rgba.shape[:2]
    return (max(xs.min() - pad, 0), max(ys.min() - pad, 0),
            min(xs.max() + pad, w), min(ys.max() + pad, h))


def build_layer():
    """Key the sheet, pack the four clumps into a 1024 atlas, return (Layer, rects)."""
    src = np.asarray(Image.open(SOURCE).convert("RGB")).astype(np.float32) / 255.0
    rgba = key_magenta(src)

    quads = [("A", 0, 0), ("B", 512, 0), ("C", 0, 512), ("D", 512, 512)]
    boxes = {}
    for name, x0, y0 in quads:
        sub = rgba[y0:y0 + 512, x0:x0 + 512]
        bx0, by0, bx1, by1 = _tight(sub)
        boxes[name] = (x0 + bx0, y0 + by0, x0 + bx1, y0 + by1)

    canvas = np.zeros((ATLAS, ATLAS, 4), np.float32)
    rows = [["A", "B"], ["C", "D"]]
    rh = ATLAS // 2
    rects = []
    for r, row in enumerate(rows):
        widths = [((boxes[n][2] - boxes[n][0]) / (boxes[n][3] - boxes[n][1])) * (rh - 8) for n in row]
        scale = min(1.0, (ATLAS - 8 * len(row)) / sum(widths))
        x = 0.0
        for n, w in zip(row, widths):
            x0, y0, x1, y1 = boxes[n]
            ww, hh = w * scale, (rh - 8) * scale
            yy = r * rh + (rh - 4 - hh)
            cell = Image.fromarray((rgba[y0:y1, x0:x1] * 255).clip(0, 255).astype(np.uint8), "RGBA")
            cell = cell.resize((max(int(round(ww)), 1), max(int(round(hh)), 1)), Image.LANCZOS)
            ca = np.asarray(cell).astype(np.float32) / 255.0
            ch, cw = ca.shape[:2]
            yi0, xi0 = int(round(yy)), int(round(x + 4))
            canvas[yi0:yi0 + ch, xi0:xi0 + cw] = ca
            rects.append((xi0 / ATLAS, yi0 / ATLAS, (xi0 + cw) / ATLAS, (yi0 + ch) / ATLAS,
                          (x1 - x0) / (y1 - y0)))
            x += ww + 8

    # Transparent texels must carry the nearby paint colour, or mips and bilinear filtering pull a
    # dark halo onto the blades' edges.
    alb = common.dilate_color(canvas[..., :3], canvas[..., 3])
    alpha = canvas[..., 3]

    # Dome-ish normal from the alpha: blades and seed heads catch the light like the rounded clump
    # they came from, rather than lying flat as a card.
    height = ndimage.gaussian_filter(alpha, 3.0)
    gy, gx = np.gradient(height)
    nrm = np.stack([-gx, -gy], -1) * 12.0
    mag = np.linalg.norm(nrm, axis=-1, keepdims=True)
    nrm = nrm / np.maximum(1.0, mag / 0.45)

    layer = common.Layer(LAYER, alb, alpha, nrm, cutout=True)
    print(f"grass_painted: atlas {ATLAS}px, opaque {float((alpha > 0.5).mean()):.3f}, "
          f"{len(rects)} clumps")
    for n, r in zip("ABCD", rects):
        print(f"  {n}: ({r[0]:.4f}, {r[1]:.4f}, {r[2]:.4f}, {r[3]:.4f}, {r[4]:.2f})")
    return layer, rects


# ---------------------------------------------------------------- meshes

def card_clump(name, rect, height, seed, planes=3, wind_max=1.0):
    """Crossed cards showing one atlas clump, `height` metres tall, base at y=0."""
    rng = np.random.default_rng(seed)
    m = common.Mesh(name)
    u0, v0, u1, v1, aspect = rect
    w = height * aspect
    for k in range(planes):
        ang = k * np.pi / planes + rng.uniform(-0.2, 0.2)
        d = np.array([np.cos(ang), 0.0, np.sin(ang)])
        pos, nrm, uv, wind, col = [], [], [], [], []
        for s, t in ((-0.5, 0.0), (0.5, 0.0), (0.5, 1.0), (-0.5, 1.0)):
            pos.append(d * (w * s) + np.array([0.0, height * t - 0.03, 0.0]))
            # normals lean up and out: the clump shades like a little dome, not like flat cards
            nrm.append(np.array([d[0] * s * 0.6, 1.0, d[2] * s * 0.6]))
            uv.append((u0 + (u1 - u0) * (s + 0.5), v1 + (v0 - v1) * t))
            wind.append(t * wind_max)
            # root dark, tip bright, the same grade the blade shader assumes
            col.append([0.66 + 0.16 * t, 0.68 + 0.16 * t, 0.62 + 0.14 * t])
        m.add(np.array(pos), np.array(nrm), np.array(uv), np.array([0, 1, 2, 0, 2, 3]),
              LAYER, color=np.array(col, np.float32), wind=np.array(wind, np.float32))
    return m


# Heights and wind weights: A is knee-high meadow grass, B a low flower clump, C a broadleaf
# rosette, D the tall pale seed heads.
VARIANTS = [("A", 0.62, 3, 0.9), ("B", 0.42, 4, 0.75), ("C", 0.50, 3, 0.8), ("D", 0.95, 4, 1.0)]


def build():
    layer, rects = build_layer()
    meshes = []
    for i, (key, height, planes, wmax) in enumerate(VARIANTS):
        meshes.append(card_clump(f"{LAYER}{i}", rects[i], height, 3100 + i, planes=planes, wind_max=wmax))
    return meshes, [layer]


if __name__ == "__main__":
    import merge_pak

    if len(sys.argv) != 4:
        raise SystemExit(__doc__.splitlines()[-1].strip())
    meshes_pak, textures_pak, out_dir = sys.argv[1:]
    os.makedirs(out_dir, exist_ok=True)
    meshes, layers = build()
    merge_pak.merge_textures(textures_pak, os.path.join(out_dir, "textures.pak"), layers)
    merge_pak.merge_meshes(meshes_pak, os.path.join(out_dir, "meshes.pak"), meshes)