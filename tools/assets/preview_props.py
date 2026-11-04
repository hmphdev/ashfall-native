#!/usr/bin/env python3
"""Preview the living-world props (props.py): a labelled lineup in rows, each prop on a 1 m grid tile with
its name, triangle count and size in metres.

    python3 tools/assets/preview_props.py out.png
"""
import math
import os
import sys
import warnings

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
warnings.filterwarnings("ignore")

import numpy as np  # noqa: E402
from PIL import Image, ImageDraw  # noqa: E402

import props  # noqa: E402
import rig  # noqa: E402
from preview_characters import render  # noqa: E402

TW, TH = 420, 420


def items(mesh, off=np.zeros(3)):
    return [dict(P=v["p"].astype(np.float64) + off, N=v["n"][:, :3].astype(np.float64) / 127,
                 UV=v["uv"].astype(np.float64), I=idx, img=rig.white(),
                 C=np.clip(v["c"][:, :3] / 255.0 * (1 + 0.6 * v["emis"][:, None] / 255), 0, 1.5),
                 outline=bool(v["n"][0, 3]), face=False) for v, idx in mesh.parts]


def grid(size):
    """A flat 1 m checker under the prop, so the size reads."""
    n = int(math.ceil(size / 2)) + 1
    P, C, I = [], [], []
    for i in range(-n, n):
        for j in range(-n, n):
            o = len(P)
            P += [[i, 0, j], [i + 1, 0, j], [i + 1, 0, j + 1], [i, 0, j + 1]]
            C += [[0.42, 0.36, 0.32] if (i + j) % 2 else [0.5, 0.44, 0.38]] * 4
            I += [o, o + 2, o + 1, o, o + 3, o + 2]
    P = np.array(P, float) + [0, -0.002, 0]
    return dict(P=P, N=np.tile([0, 1.0, 0], (len(P), 1)), UV=np.zeros((len(P), 2)), I=np.array(I), img=rig.white(),
                C=np.array(C), outline=False, face=False)


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "props_preview.png"
    ms = props.build()
    cols = 6
    rows = (len(ms) + cols - 1) // cols
    sheet = Image.new("RGB", (TW * cols, TH * rows), (40, 36, 44))
    keep = []
    for k, m in enumerate(ms):
        lo = np.min([v["p"].min(0) for v, _ in m.parts], 0)
        hi = np.max([v["p"].max(0) for v, _ in m.parts], 0)
        c = (lo + hi) / 2
        r = max(np.linalg.norm(hi - lo) / 2, 0.15)
        d = np.array([0.75, 0.55, 1.0])
        d /= np.linalg.norm(d)
        eye = c + d * r / math.tan(math.radians(15)) * 1.05
        its = items(m) + [grid(max(hi - lo))]
        keep.append(its)
        p = f"{out}.tile.png"
        render([its], p, TW, TH, cam_eye=tuple(eye), cam_tgt=tuple(c), fov=30)
        t = Image.open(p).copy()
        os.remove(p)
        dr = ImageDraw.Draw(t)
        sz = hi - lo
        dr.text((8, 6), m.name, fill=(255, 255, 255))
        dr.text((8, 20), f"{m.tris()} tris   {sz[0]:.2f} x {sz[1]:.2f} x {sz[2]:.2f} m", fill=(230, 220, 200))
        sheet.paste(t, ((k % cols) * TW, (k // cols) * TH))
    sheet.save(out)
    print("wrote", out)
