"""External Python, private CI. Draw two pinnate blades, not two plant portraits."""
import math
from pathlib import Path
import random
import sys

import numpy as np
from PIL import Image

from form import LANE, ROOT, SIZE, SPAN, axis, half_uv

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import common

SS = 4


def color3(r, g, b):
    return np.array((r, g, b), np.float32)


def paint_lane(lane):
    # Local x is measured across the rachis; y and t run tip->heel and heel->tip.
    # Work in small bounding strips for the pinnae, at sub-pixel sample centres.
    rng = random.Random(734 + lane)
    y = (np.arange(SIZE*SS, dtype=np.float32) + .5) / SS
    t = (ROOT-y) / SPAN
    spine = np.array([axis(v, lane)-LANE*lane for v in t], np.float32)
    x = ((np.arange(LANE*SS, dtype=np.float32) + .5) / SS)[None, :] - spine[:, None]
    rgb = np.zeros((len(t), LANE*SS, 3), np.float32)
    alpha = np.zeros(x.shape, bool)
    # Forest trail: an olive sun face next to a deep bottle-green fold. Pigment,
    # not a baked direction of sunlight: the ribbon is free to turn in the scene.
    dark = color3(46, 79, 52) if lane == 0 else color3(59, 82, 43)
    light = color3(126, 158, 69) if lane == 0 else color3(157, 171, 79)
    n = (15, 12)[lane]
    for i in range(n):
        f = i/(n-1)
        base = .105 + .78*(.98*f + .02*f*f)
        for side in (-1, 1):
            # Opposite, but not a zipper: one side attaches a few mm ahead,
            # and younger terminal pinnae have a steeper rake and shorter costa.
            attach = base + side*.008 + rng.uniform(-.004, .004)
            sweep = (.085 - .036*f + .014*math.sin(math.pi*f)) * rng.uniform(.90, 1.06)
            reach = min(half_uv(attach), half_uv(attach+sweep)) * rng.uniform(.84, .96)
            breadth = (15 + 3*lane - 5*f) * rng.uniform(.91, 1.07)
            warmth = rng.uniform(-.10, .10) + .13*lane
            # Upward arch of each costa, scalloped into shallow pinnules. Scale
            # the serrations down near the stalk so there is one joined rachis.
            rows = slice(max(0, int((ROOT-SPAN*(attach+sweep)-breadth-4)*SS)),
                         min(SIZE*SS, int((ROOT-SPAN*attach+breadth+5)*SS)))
            s = np.clip(side*x[rows]/reach, 0, 1)
            rib = ROOT - SPAN*(attach + sweep*(.65*s + .35*s*s)) - 3*np.sin(np.pi*s)
            d = y[rows, None] - rib
            w = breadth*(.20+2.45*np.sqrt(s))*(1-s)**1.25
            phase = (6 + (i % 3))*s + .17*f
            tooth = np.clip((phase % 1) * 1.45, 0, 1)
            scallop = 1 - (.51+.06*lane) * tooth * np.minimum(1, 6*s)
            upper = d < 0
            edge = np.where(upper, .88 + .12*np.sin(np.pi*s), scallop)
            inside = (side*x[rows] >= 0) & (side*x[rows] < reach) & (abs(d) < w*edge)
            # Broad value masses survive minification. The secondary veins are
            # oblique and subtle; they should disappear before the paired teeth.
            rel = np.clip(d / np.maximum(w, .01), -1, 1)
            mix = .25 + .26*s + .17*f + .16*upper + .13*(-rel) + warmth
            vein = np.exp(-((np.remainder(phase - .60*abs(rel) + .5, 1)-.5)/.075)**2)
            mix += .07*vein + .12*np.exp(-(d/(1.15-.55*s))**2) - .09*(abs(rel)**3)
            color = dark + np.clip(mix, 0, 1)[..., None]*(light-dark)
            rgb[rows][inside] = color[inside]
            alpha[rows] |= inside

    # A single supple stipe continues through all pairs into an entire apical
    # spear. Widen the shoulder of the spear, don't end the blade with a blunt cut.
    tt = np.clip(t, 0, 1)[:, None]
    apex = np.clip((tt-.879)/.121, 0, 1)
    width = ((3.8-2.5*tt) * (1-apex) + 10*np.maximum(0, np.sin(np.pi*apex))**.87)
    inside = (t[:, None] >= 0) & (t[:, None] <= 1) & (abs(x) < width)
    k = np.clip(tt/.23, 0, 1)
    stipe = color3(115, 92, 51)*(1-k[..., None]) + color3(136, 155, 73)*k[..., None]
    rel = x / np.maximum(width, .12)
    folded = (-.15*np.clip(rel,-1,1) + .13*np.exp(-((rel+.26)/.22)**2))
    ribcol = (1+folded[..., None])*stipe
    rgb[inside] = ribcol[inside]
    alpha |= inside
    # Box-integrate COVERED samples only (linear, straight alpha). Do not mix
    # the black workspace into fine teeth before the mip builder sees them.
    cov = alpha.reshape(SIZE, SS, LANE, SS).mean((1, 3), dtype=np.float32)
    mass = common.srgb_to_linear(np.clip(rgb/255, 0, 1)).reshape(SIZE, SS, LANE, SS, 3).mean((1, 3))
    return mass / np.maximum(cov[..., None], 1.e-9), cov


def make_texture(out):
    if SIZE != common.LAYER_SIZE:
        raise ValueError('forest_frond needs the 512 texture array')
    lanes = [paint_lane(j) for j in range(2)]
    lin, a = (np.concatenate(vals, axis=1) for vals in zip(*lanes))
    rgb = common.linear_to_srgb(common.dilate_color(lin, a))
    rgba = np.uint8(np.dstack((rgb, a))*255 + .5)
    Image.fromarray(rgba).save(out / 'forest_frond.png')
    # Build the compressed mips from exactly the same 8-bit source embedded in Blender.
    source = rgba.astype(np.float32)/255
    layer = common.Layer('forest_frond', source[..., :3], source[..., 3], cutout=True)
    common.write_texture_pak(out / 'forest_frond.pak', [layer])


if __name__ == '__main__':
    make_texture(Path(sys.argv[1]))
