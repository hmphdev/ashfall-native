#!/usr/bin/env python3
"""Turn image-generated card art into engine-ready cutout layers + crossed-card meshes.

The swamp's thin-plant card families (reeds, ferns) are drawn by an image model
rather than painted procedurally, because a card is drawn ONCE and never repeats - its job is art, not
tiling. The tiling ground layers stay procedural: a generated texture would show its edge as a
chessboard every 2.8 m. Structural things (dead trees) are NOT cards: a 3D form flattened to one
baked-lit billboard reads as a sticker, so snags use the procedural stylized_vegetation.deadtree
meshes instead.

Input: one PNG per family in tools/assets/src/cards/, with a native alpha channel (Nano Banana
produces one when asked). Falls back to keying a flat solid magenta background if the PNG is opaque.

Output: one 512 px cutout layer per card, plus a crossed-card mesh, merged into copies of the paks.
One card per 512 slice rather than packing a 2x2 sheet, because the world texture array is a fixed
512 px per layer - packing quadrants would throw away 4x the texels.

    python3 tools/assets/build_cards.py <meshes.pak in> <textures.pak in> <out dir>

Card spec (see SWAMP_CARD_PROMPTS.md): v0 = tip, v1 = base, flat cut base at the bottom edge.
"""
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from common import LAYER_SIZE, Layer, Mesh, dilate_color  # noqa: E402
import merge_pak  # noqa: E402

SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "src", "cards")

# name -> (file, world height in metres, planes, wind strength, sink, seed)
#   height is the tall axis of the SPRITE's own artwork, so a 4 m snag and a 0.7 m fern both fit.
CARDS = {
    "card_reed":     ("reeds.png",    1.55, 3, 0.95, 0.10, 11),
    "card_fern":     ("fern.png",     0.72, 3, 0.55, 0.06, 23),
    # card_deadtree was cut: snags are 3D procedural deadtree_ meshes now (see biome.cpp swamp).
}

MARGIN = 6      # texels of padding around the sprite inside its 512 slice
FEATHER = 0.6   # alpha feather sigma, texels


def _key_magenta(rgb):
    """Fallback for an opaque PNG on flat magenta: alpha = 1 - clip(min(R,B) - G, 0, 1)."""
    f = rgb.astype(np.float32) / 255.0
    mag = np.clip(np.minimum(f[..., 0], f[..., 2]) - f[..., 1], 0.0, 1.0)
    a = np.clip(1.0 - mag * 1.15, 0.0, 1.0)
    a = np.clip((a - 0.04) / (0.96 - 0.04), 0.0, 1.0)
    # unpremultiply against magenta, then despill
    M = np.array([1.0, 0.0, 1.0], np.float32)
    for c in range(3):
        f[..., c] = np.clip((f[..., c] - (1.0 - a) * M[c]) / np.maximum(a, 1e-3), 0.0, 1.0)
    gmax = f[..., 1] * 1.10 + 0.02
    f[..., 0] = np.minimum(f[..., 0], np.maximum(gmax, f[..., 0] * 0.35))
    f[..., 2] = np.minimum(f[..., 2], np.maximum(gmax, f[..., 2] * 0.35))
    return f, a


def _dilate_square(rgb, alpha):
    """Bleed opaque colour into transparent texels so mips and bilinear never pull the empty area in.

    Deliberately NOT common.dilate_color: that one halves rows and columns together, so it only works
    on a square power-of-two image, and card art arrives at whatever aspect the model produced. This
    is a blur-and-fill: at each pass, empty texels take the weighted mean of the filled ones near them,
    then join the filled set. Six passes cover plenty for a 512 slice, and it never drops a row.
    """
    rgb = rgb.copy()
    al = alpha
    filled = al > 0.02
    if not filled.any():
        return rgb
    for _ in range(6):
        w = filled.astype(np.float32)
        num = np.stack([ndimage.gaussian_filter(rgb[..., c] * w, 2.5) for c in range(3)], -1)
        den = ndimage.gaussian_filter(w, 2.5)
        fill = num / np.maximum(den, 1e-6)[..., None]
        new = (~filled) & (den > 0.02)
        for c in range(3):
            rgb[..., c] = np.where(new, fill[..., c], rgb[..., c])
        filled = filled | new
    return np.clip(rgb, 0, 1)


def _load_card(path):
    """-> (rgb float 0..1 HxWx3, alpha float 0..1 HxW)."""
    im = Image.open(path).convert("RGBA")
    a = np.asarray(im)
    alpha = a[..., 3]
    if alpha.min() > 250:
        print(f"  {os.path.basename(path)}: no alpha, keying magenta")
        return _key_magenta(a[..., :3])
    rgb = a[..., :3].astype(np.float32) / 255.0
    al = alpha.astype(np.float32) / 255.0
    # RGB must be bled into the transparent texels or mips and bilinear pull the empty area's colour
    # into the edge as a dark fringe. The model leaves those texels black, so this matters a lot.
    rgb = _dilate_square(rgb, al)
    return np.clip(rgb, 0, 1), al


def _fit_slice(rgb, alpha):
    """Crop to the sprite, scale so the tall axis fits the slice minus margins, centre it, pin the
    flat cut base to the BOTTOM of the slice (v1 = base, so the mesh can put the base on the ground)."""
    ys, xs = np.where(alpha > 0.06)
    if not len(ys):
        raise SystemExit("card is fully transparent")
    y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
    rgb = rgb[y0:y1, x0:x1]
    al = alpha[y0:y1, x0:x1]
    h, w = al.shape

    inner = LAYER_SIZE - 2 * MARGIN
    scale = inner / max(h, w)
    nw, nh = max(1, int(round(w * scale))), max(1, int(round(h * scale)))

    out_rgb = np.zeros((LAYER_SIZE, LAYER_SIZE, 3), np.float32)
    out_a = np.zeros((LAYER_SIZE, LAYER_SIZE), np.float32)
    ox = (LAYER_SIZE - nw) // 2
    oy = LAYER_SIZE - MARGIN - nh            # base pinned near the bottom
    rs = np.stack([np.asarray(Image.fromarray(rgb[..., c], "F").resize((nw, nh), Image.LANCZOS))
                   for c in range(3)], -1)
    as_ = np.asarray(Image.fromarray(al, "F").resize((nw, nh), Image.LANCZOS))
    out_rgb[oy:oy + nh, ox:ox + nw] = rs
    out_a[oy:oy + nh, ox:ox + nw] = as_

    out_a = ndimage.gaussian_filter(out_a, FEATHER)
    out_a[out_a < 0.05] = 0.0
    return out_rgb, np.clip(out_a, 0, 1), w / float(h)


def _normal_from_alpha(alpha, strength=2.2):
    """A card is a flat picture, so the only relief that makes sense is a dome off its own silhouette:
    edges tip away, the middle faces the viewer. Without it a card shades as a flat sticker."""
    dz = ndimage.distance_transform_edt(alpha > 0.35)
    h = np.sqrt(np.clip(dz / max(float(dz.max()), 1.0), 0, 1)) * strength
    gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * 0.5
    gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * 0.5
    n = np.stack([-gx, -gy, np.ones_like(h)], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    return n[..., :2].astype(np.float32)


def _card_mesh(name, height, planes, wind, sink, aspect):
    """Crossed tapered cards, v0 = tip / v1 = base, with a root-dark -> tip-bright gradient.

    `aspect` is the SPRITE's own width/height (from its alpha bounds), so a 4 m dead snag gets a 4 m
    tall card that is ~0.9 m wide instead of a 3.4 m wide billboard. A square quad on tall art is what
    put metre-wide tree trunks in the middle of the swamp.

    The flat painted base is BURIED (sink) rather than alpha-faded: the art's bottom edge is thick
    root colour, so a buried band reads as root, not as a cut-off.
    """
    import math
    rng = np.random.default_rng(hash(name) & 0xffff)
    m = Mesh(name)
    half_w = height * aspect * 0.5
    pos, nrm, uv, idx, col, wnd = [], [], [], [], [], []
    for k in range(planes):
        a = k * math.pi / planes + rng.uniform(-0.15, 0.15)
        dx, dzz = math.cos(a), math.sin(a)
        side = np.array([-dzz, 0, dx])
        lean = rng.uniform(-0.06, 0.06)
        # UV convention: v=0 is the TIP (top of the image) and v=1 is the BASE
        # (bottom). _fit_slice pins the art's cut base to the bottom of the slice, so a quad vertex at
        # t=1 (top of the card) must sample v=0. This was inverted, which stood every card upside down.
        quad = [(-half_w, 0.0, 1.0), (half_w, 0.0, 1.0), (half_w, 1.0, 0.0), (-half_w, 1.0, 0.0)]
        base = len(pos)
        for (sx, v, t) in quad:
            p = np.array([side[0] * sx + dx * lean * height, height * t - sink, side[2] * sx + dzz * lean * height])
            pos.append(p)
            nrm.append(np.array([dx * 0.35, 1.0, dzz * 0.35]))
            uv.append((0.5 + sx / (2 * half_w) * 0.5, v))
            # root dark -> tip bright; a card in shade needs the root to sit down
            g = 0.72 + 0.28 * t
            col.append(np.array([g * 0.94, g, g * 0.88]))
            wnd.append(wind * t)
        idx += [base, base + 1, base + 2, base, base + 2, base + 3]
    m.add(np.array(pos), np.array(nrm), np.array(uv), np.array(idx), name, color=np.array(col),
          wind=np.array(wnd))
    return m


def main(argv):
    if len(argv) != 4:
        print(__doc__)
        return 2
    mesh_in, tex_in, out_dir = argv[1:]

    layers, meshes = [], []
    for name, (fn, height, planes, wind, sink, seed) in CARDS.items():
        path = os.path.join(SRC, fn)
        if not os.path.exists(path):
            print(f"  SKIP {name}: {path} not found")
            continue
        rgb, alpha = _load_card(path)
        rgb, alpha, aspect = _fit_slice(rgb, alpha)
        nrm = _normal_from_alpha(alpha)
        # Layer(name, albedo, ALPHA, normal, cutout): the third argument is coverage, not roughness.
        # Passing a roughness ramp there made every card fully opaque, so each one drew as a solid
        # pale rectangle behind its leaves.
        layers.append(Layer(name, rgb, alpha, nrm, cutout=True))
        meshes.append(_card_mesh(name, height, planes, wind, sink, aspect))
        cov = float((alpha > 0.5).mean())
        print(f"  {name:14s} {fn:16s} coverage {100 * cov:4.1f}%  height {height:.2f} m  "
              f"width {height * aspect:.2f} m  planes {planes}")

    if not layers:
        print("nothing to build")
        return 1

    os.makedirs(out_dir, exist_ok=True)
    tex_out = os.path.join(out_dir, "textures.pak")
    mesh_out = os.path.join(out_dir, "meshes.pak")
    merge_pak.merge_textures(tex_in, tex_out, layers)
    merge_pak.merge_meshes(mesh_in, mesh_out, meshes)
    print(f"textures -> {tex_out} ({os.path.getsize(tex_out)} B)")
    print(f"meshes   -> {mesh_out} ({os.path.getsize(mesh_out)} B)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))