#!/usr/bin/env python3
"""Preview the baked attack clips (combat_clips.npz from blender_combat.py) on the real
rigid-part characters, with the sword drawn from the baked blade capsule.

    python3 tools/assets/preview_combat.py out.png [names...]   # default: mara tobin

Rows = timeline frames (chamber, whip, contact, follow-through, settle); each row poses the
characters side by side exactly as the engine would (rotations about pivots via rig.world,
the same contract as preview_rig.py), plus the blade capsule in world space.
"""
import os
import sys
import warnings

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
warnings.filterwarnings("ignore")

import numpy as np  # noqa: E402
from PIL import Image, ImageDraw  # noqa: E402

import rig  # noqa: E402
from anime import RECIPES, Generator  # noqa: E402
from PIL import Image  # noqa: E402
from preview_characters import render  # noqa: E402
from preview_rig import pose_items  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
X, Y, Z = (1, 0, 0), (0, 1, 0), (0, 0, 1)

SWORD_IMG = Image.new('RGB', (4, 4), (150, 150, 155))  # flat steel grey


def sword_items(base, tip, part_of=None):
    """A cheap octagonal blade prism between base and tip (character space, world-pinned)."""
    d = np.asarray(tip, float) - np.asarray(base, float)
    L = np.linalg.norm(d)
    if L < 1e-5:
        return []
    d = d / L
    side = np.cross(d, [0., 1., 0.])
    if np.linalg.norm(side) < 1e-6:
        side = np.array([1., 0., 0.])
    side = side / np.linalg.norm(side)
    up2 = np.cross(side, d)
    r = .035
    ang = np.linspace(0, 2 * np.pi, 8, endpoint=False)
    P = [np.asarray(base, float) + side * (np.cos(a) * r) + up2 * (np.sin(a) * r) for a in ang]
    P += [np.asarray(tip, float) + side * (np.cos(a) * r) + up2 * (np.sin(a) * r) for a in ang]
    P = np.array(P)
    N = np.array([side * np.cos(a) + up2 * np.sin(a) for a in ang])
    N = np.concatenate([N, N])
    I = []
    for i in range(8):
        a, b = i, (i + 1) % 8
        I.extend([a, 8 + a, 8 + b, a, 8 + b, b])
    UV = np.zeros((len(P), 2)) + .5
    part = np.full(len(P), 0 if part_of is None else part_of, np.uint8)
    return [dict(P=P, N=N, UV=UV, I=np.array(I, np.uint32), img=SWORD_IMG,
                 C=np.ones((len(P), 3)) * .8, outline=True, face=False, part=part)]


def main():
    args = [a for a in sys.argv[1:]]
    out = args[0] if args else "combat_preview.png"
    names = args[1:] or ["mara", "tobin"]
    data = np.load(os.path.join(HERE, "combat_clips.npz"), allow_pickle=False)
    R, root, base, tip = data["R"], data["root"], data["base"], data["tip"]
    slots = [str(s) for s in data["slots"]]
    seg = data["segments"]
    frames = len(R)
    keyframes = [0, 4, 8, 12, 14, 15, 16, 17, 18, 19, 22, 26, 31, frames - 1]

    gen = Generator()
    built = {}
    for n in names:  # build each character once; pose_items copies per frame
        built[n] = gen.build(n, RECIPES[n])
    rows = []
    labels = []
    for f in keyframes:
        state = "windup" if f < seg[1] else ("active" if f < seg[2] else "recovery")
        chars = []
        for n in names:
            mesh, layers, items = built[n]
            rg = mesh.rig
            name_to_idx = {nm: i for i, (nm, _) in enumerate(rg["parts"])}
            local = {}
            for si, sn in enumerate(slots):
                if sn in name_to_idx:
                    local[sn] = R[f, si]
            its, _ = pose_items(items, rg, local)
            # root offset rides the whole body (the engine puts it in the body matrix)
            its = [dict(i, P=i["P"] + root[f], N=i["N"]) for i in its]
            chars.append(its + sword_items(base[f], tip[f], name_to_idx.get("hips", 0)))
        rows.append([sum(chars, [])])
        labels.append(f"{state} {f}")

    tile_w, tile_h = 420, 460
    sheet = Image.new("RGB", (tile_w * len(names), tile_h * len(rows)))
    for r, (row, label) in enumerate(zip(rows, labels)):
        p = f"{HERE}/_tmp_row.png"
        eye = (1.7, 1.15, 3.4) if r % 2 == 0 else (-1.9, 1.25, 3.2)
        render(row, p, tile_w * len(names), tile_h, cam_eye=eye, cam_tgt=(0, 1.0, .15), fov=34)
        im = Image.open(p)
        sheet.paste(im, (0, r * tile_h))
        dr = ImageDraw.Draw(sheet)
        dr.text((6, r * tile_h + 6), label, fill=(255, 255, 255))
        os.remove(p)
    sheet.save(out)
    print("wrote", out)


if __name__ == "__main__":
    main()
