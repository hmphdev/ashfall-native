#!/usr/bin/env python3
"""Lush meadow grass for PLAINS ("grass_l" family): wide, bright lime-yellow blades in thick tufts,
after the Stylized Nature MegaKit preview. Same technique as the engine's blade tufts (one solid
triangle per blade, no texture, root-dark to tip-light in vertex colour, wind rising to the tip),
so the blade program and the near-field ring treat it exactly like grass_*.

The family name keeps the "grass_" prefix on purpose: World::scatter and buildGrassRing pick their
blade rule by it. Meshes: grass_l0..4, the
same blade counts and heights as grass_0..4 (no far set, like grass_).

  python3 grass_lush.py <meshes.pak in> <meshes.pak out>     (textures are untouched)
"""
import math
import sys

import numpy as np

import common

# sRGB ramp root -> tip. The blade shader squares the vertex colour (to linear) before lighting.
RAMP = [(0.0, (0.10, 0.26, 0.03)), (0.35, (0.28, 0.56, 0.05)), (0.7, (0.50, 0.80, 0.08)),
        (1.0, (0.66, 0.92, 0.16))]


def _ramp(t):
    pos = [s[0] for s in RAMP]
    cols = np.array([s[1] for s in RAMP], np.float32)
    return np.array([np.interp(t, pos, cols[:, c]) for c in range(3)], np.float32)


def tuft(name, height, seed, blades=12, spread=0.12, lean=0.42, width=0.075):
    """`width` is the blade's half-width at the root as a fraction of its height (the old tufts
    were ~0.025: thin needles; the preview's grass is broad and soft)."""
    rng = np.random.default_rng(seed)
    m = common.Mesh(name)
    pos, nrm, uv, idx, col, wind = [], [], [], [], [], []
    for k in range(blades):
        a = rng.uniform(0, 2 * math.pi)
        r = spread * math.sqrt(rng.uniform(0, 1))
        bx, bz = math.cos(a) * r, math.sin(a) * r
        h = height * rng.uniform(0.7, 1.1)
        face = a + rng.uniform(-0.7, 0.7)
        side = np.array([-math.sin(face), 0, math.cos(face)])
        out = np.array([math.cos(face), 0, math.sin(face)])
        hw = h * width * rng.uniform(0.8, 1.2)
        tip = np.array([bx, h, bz]) + out * (h * lean * rng.uniform(0.5, 1.1))
        b0 = len(pos)
        pos += [np.array([bx, 0, bz]) - side * hw, np.array([bx, 0, bz]) + side * hw, tip]
        nrm += [np.array([out[0] * 0.18, 1.0, out[2] * 0.18])] * 3
        uv += [(0.0, 0.0)] * 3
        idx += [b0, b0 + 1, b0 + 2]
        bright = rng.uniform(0.9, 1.1)
        cr, ct = _ramp(0.25) * bright, _ramp(0.98) * bright
        col += [cr, cr, ct]
        wind += [0.0, 0.0, 1.0]
    m.add(np.array(pos), np.array(nrm), np.array(uv), np.array(idx), "flat", color=np.array(col),
          wind=np.array(wind))
    return m


def build():
    cfg = [(0.62, 13, 0.12), (0.70, 12, 0.13), (0.55, 14, 0.11), (0.78, 11, 0.13), (0.66, 12, 0.14)]
    out = [tuft(f"grass_l{i}", h, 2700 + i, blades=n, spread=sp) for i, (h, n, sp) in enumerate(cfg)]
    return out


if __name__ == "__main__":
    import merge_pak
    merge_pak.merge_meshes(sys.argv[1], sys.argv[2], build())
