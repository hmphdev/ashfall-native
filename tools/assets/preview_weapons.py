#!/usr/bin/env python3
"""Preview the hand-held weapons (weapons.py) side by side, standing on their grip axis, from the palm
side (+Z) and edge-on (+X). Crosses mark each grip origin.

    python3 tools/assets/preview_weapons.py out.png
"""
import os
import sys
import warnings

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
warnings.filterwarnings("ignore")

import numpy as np  # noqa: E402
from PIL import Image  # noqa: E402

import rig  # noqa: E402
import weapons  # noqa: E402
from preview_characters import render  # noqa: E402
from preview_viewmodel import cross  # noqa: E402


def items(mesh, off):
    out = []
    for v, idx in mesh.parts:
        out.append(dict(P=v["p"].astype(np.float64) + off, N=v["n"][:, :3].astype(np.float64) / 127,
                        UV=v["uv"].astype(np.float64), I=idx, img=rig.white(), C=v["c"][:, :3] / 255.0,
                        outline=bool(v["n"][0, 3]), face=False))
    return out


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "weapons_preview.png"
    ms = weapons.build()
    rows = []
    for view, eye, axis in (("palm", (0, 0.5, 4.2), 0), ("edge", (4.2, 0.5, 0), 2)):
        its, grips = [], []
        for i, m in enumerate(ms):
            off = np.zeros(3)
            off[axis] = (i - (len(ms) - 1) / 2) * 0.55 * (1 if axis == 0 else -1)
            off[1] = 0.55  # spears are long: lift everything so the butts clear the ground
            its += items(m, off)
            grips.append(off)
        p = f"{out}.{view}.png"
        render([its], p, 1400, 800, cam_eye=eye, cam_tgt=(0, 0.75, 0), fov=34)
        cross(p, grips, eye, (0, 0.75, 0), 34)
        rows.append(Image.open(p).copy())
        os.remove(p)
    sheet = Image.new("RGB", (1400, 800 * len(rows)))
    for i, r in enumerate(rows):
        sheet.paste(r, (0, i * 800))
    sheet.save(out)
    print("wrote", out)
