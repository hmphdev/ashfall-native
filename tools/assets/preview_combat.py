#!/usr/bin/env python3
"""Preview the baked attack clips (combat_clips.npz from blender_combat.py) on the real
rigid-part characters, with the sword drawn from the baked blade capsule.

    python3 tools/assets/preview_combat.py out.png [names...]   # default: mara tobin
    python3 tools/assets/preview_combat.py --gif out [names...] # out_light.gif, out_heavy.gif

Filmstrip rows = timeline frames (chamber, whip, contact, follow-through, settle).
GIF mode = every frame of both clips, posed exactly as the engine would (rotations
about pivots via rig.world, the same contract as preview_rig.py), plus the blade capsule.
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


def character_items(built, names, slots, R_f, root_f, base_f, tip_f):
    """Pose each character on one frame exactly as the engine would."""
    chars = []
    for n in names:
        mesh, layers, items = built[n]
        rg = mesh.rig
        name_to_idx = {nm: i for i, (nm, _) in enumerate(rg["parts"])}
        local = {}
        for si, sn in enumerate(slots):
            if sn in name_to_idx:
                local[sn] = R_f[si]
        its, _ = pose_items(items, rg, local)
        # root offset rides the whole body (the engine puts it in the body matrix)
        its = [dict(i, P=i["P"] + root_f, N=i["N"]) for i in its]
        chars.append(its + sword_items(base_f, tip_f, name_to_idx.get("hips", 0)))
    return sum(chars, [])


def make_gifs(prefix, names):
    data = np.load(os.path.join(HERE, "combat_clips.npz"), allow_pickle=False)
    slots = [str(s) for s in data["slots"]]
    gen = Generator()
    built = {n: gen.build(n, RECIPES[n]) for n in names}
    tile_w, tile_h = 360, 400
    for clip, suffix in (("light", ""), ("heavy", "_heavy")):
        R, root, base, tip = (data[k + suffix] for k in ("R", "root", "base", "tip"))
        seg = data["segments" + suffix]
        frames = []
        for f in range(len(R)):
            items = character_items(built, names, slots, R[f], root[f], base[f], tip[f])
            p = f"{HERE}/_tmp_row.png"
            render([items], p, tile_w * len(names), tile_h,
                   cam_eye=(1.7, 1.15, 3.4), cam_tgt=(0, 1.0, .15), fov=34)
            im = Image.open(p).convert("RGB")
            os.remove(p)
            dr = ImageDraw.Draw(im)
            state = "windup" if f < seg[1] else ("active" if f < seg[2] else "recovery")
            dr.text((8, 8), f"{clip} {state} f{f}", fill=(255, 255, 255))
            frames.append(im)
        out = f"{prefix}_{clip}.gif"
        frames[0].save(out, save_all=True, append_images=frames[1:], duration=33, loop=0)
        print("wrote", out, f"({len(frames)} frames)")


def main():
    args = [a for a in sys.argv[1:]]
    gif = args and args[0] == "--gif"
    if gif:
        prefix = args[1] if len(args) > 1 else "combat"
        names = args[2:] or ["mara"]
        make_gifs(prefix, names)
        return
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
        rows.append([character_items(built, names, slots, R[f], root[f], base[f], tip[f])])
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
