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

Layers: grass_painted0..3, one 512 px cutout layer per clump (the world texture array is a fixed
        512 px, so a clump gets its own slice rather than a quarter of a shared atlas - four times
        the texels of a packed 2x2 sheet). v0 = blade tips, v1 = base, like anime_grass.
Meshes:  grass_painted0..3, crossed cards, one per layer - the family the plains scatter uses.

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
LAYER = "grass_painted"   # layers are grass_painted0..3
ATLAS = common.LAYER_SIZE  # the array is a fixed size; every layer is this
MARGIN = 6                # px of air around the clump, so bilinear never samples past the edge
SINK = 0.14               # metres the card base is buried, hiding the flat painted bottom edge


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


def build_layers():
    """Key the sheet, cut the four clumps and fit each to its own 512 layer.

    Returns [(name, Layer, rect)] with rect = (u0, v0, u1, v1, aspect) into that layer. A clump
    keeps its aspect: the taller / wider ones just get more or less of the square.
    """
    src = np.asarray(Image.open(SOURCE).convert("RGB")).astype(np.float32) / 255.0
    rgba = key_magenta(src)

    quads = [("A", 0, 0), ("B", 512, 0), ("C", 0, 512), ("D", 512, 512)]
    out = []
    for i, (name, qx, qy) in enumerate(quads):
        sub = rgba[qy:qy + 512, qx:qx + 512]
        bx0, by0, bx1, by1 = _tight(sub)
        crop = rgba[qy + by0:qy + by1, qx + bx0:qx + bx1]
        ch, cw = crop.shape[:2]
        aspect = cw / ch

        # Fit the clump inside the square, base pinned to the bottom edge so the card plants on the
        # ground exactly where its geometry says it does.
        side = ATLAS - 2 * MARGIN
        ww = side if aspect >= 1.0 else side * aspect
        hh = side / aspect if aspect >= 1.0 else side
        img = Image.fromarray((crop * 255).clip(0, 255).astype(np.uint8), "RGBA")
        img = img.resize((max(int(round(ww)), 1), max(int(round(hh)), 1)), Image.LANCZOS)

        canvas = np.zeros((ATLAS, ATLAS, 4), np.float32)
        ca = np.asarray(img).astype(np.float32) / 255.0
        nh, nw = ca.shape[:2]
        xi0 = (ATLAS - nw) // 2
        yi0 = ATLAS - MARGIN - nh
        canvas[yi0:yi0 + nh, xi0:xi0 + nw] = ca

        # Transparent texels must carry the nearby paint colour, or mips and bilinear pull a dark
        # halo onto the blade edges.
        alb = common.dilate_color(canvas[..., :3], canvas[..., 3])
        alpha = canvas[..., 3]

        # Dome-ish normal from the alpha: blades and seed heads catch the light like the rounded
        # clump they were painted as, instead of lying flat as a card.
        height = ndimage.gaussian_filter(alpha, 3.0)
        gy, gx = np.gradient(height)
        nrm = np.stack([-gx, -gy], -1) * 12.0
        mag = np.linalg.norm(nrm, axis=-1, keepdims=True)
        nrm = nrm / np.maximum(1.0, mag / 0.45)

        name = f"{LAYER}{i}"
        rect = (xi0 / ATLAS, yi0 / ATLAS, (xi0 + nw) / ATLAS, (yi0 + nh) / ATLAS, aspect)
        out.append((name, common.Layer(name, alb, alpha, nrm, cutout=True), rect))
        print(f"  {name}: {nw}x{nh} in {ATLAS}, aspect {aspect:.2f}, "
              f"opaque {float((alpha > 0.5).mean()):.3f}, "
              f"rect ({rect[0]:.4f}, {rect[1]:.4f}, {rect[2]:.4f}, {rect[3]:.4f})")
    return out


# ---------------------------------------------------------------- meshes

def card_clump(name, layer, rect, height, seed, planes=3, wind_max=1.0):
    """Crossed cards showing one painted clump, `height` metres tall.

    The clump art is cut off flat at its base, so the card's own bottom edge is a straight line of
    paint that shows as a flat wedge against the ground when the cards cross in the open. SINK buries
    that edge: the base sits this far under the terrain, and the clump's painted base is thick enough
    that the buried band is all root colour rather than a visible cut.
    """
    rng = np.random.default_rng(seed)
    m = common.Mesh(name)
    u0, v0, u1, v1, aspect = rect
    w = height * aspect
    for k in range(planes):
        ang = k * np.pi / planes + rng.uniform(-0.2, 0.2)
        d = np.array([np.cos(ang), 0.0, np.sin(ang)])
        pos, nrm, uv, wind, col = [], [], [], [], []
        for s, t in ((-0.5, 0.0), (0.5, 0.0), (0.5, 1.0), (-0.5, 1.0)):
            pos.append(d * (w * s) + np.array([0.0, height * t - SINK, 0.0]))
            # normals lean up and out: the clump shades like a little dome, not like flat cards
            nrm.append(np.array([d[0] * s * 0.6, 1.0, d[2] * s * 0.6]))
            uv.append((u0 + (u1 - u0) * (s + 0.5), v1 + (v0 - v1) * t))
            wind.append(t * wind_max)
            # root dark, tip bright, the same grade the blade shader assumes
            col.append([0.66 + 0.16 * t, 0.68 + 0.16 * t, 0.62 + 0.14 * t])
        m.add(np.array(pos), np.array(nrm), np.array(uv), np.array([0, 1, 2, 0, 2, 3]),
              layer, color=np.array(col, np.float32), wind=np.array(wind, np.float32))
    return m


# Heights and wind weights: A is knee-high meadow grass, B a low flower clump, C a broadleaf
# rosette, D the tall pale seed heads.
VARIANTS = [("A", 0.62, 3, 0.9), ("B", 0.42, 4, 0.75), ("C", 0.50, 3, 0.8), ("D", 0.95, 4, 1.0)]


def build():
    cut = build_layers()
    meshes = []
    for (name, layer, rect), (key, height, planes, wmax) in zip(cut, VARIANTS):
        meshes.append(card_clump(name, name, rect, height, 3100 + len(meshes),
                                 planes=planes, wind_max=wmax))
    return meshes, [layer for _, layer, _ in cut]


if __name__ == "__main__":
    import merge_pak

    if len(sys.argv) != 4:
        raise SystemExit(__doc__.splitlines()[-1].strip())
    meshes_pak, textures_pak, out_dir = sys.argv[1:]
    os.makedirs(out_dir, exist_ok=True)
    meshes, layers = build()
    merge_pak.merge_textures(textures_pak, os.path.join(out_dir, "textures.pak"), layers)
    merge_pak.merge_meshes(meshes_pak, os.path.join(out_dir, "meshes.pak"), meshes)