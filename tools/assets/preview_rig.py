#!/usr/bin/env python3
"""Preview the rigid-part rigs: each character posed by hand (idle, walk, attack swing; beasts idle, run,
lunge), rotating its
parts about their pivots exactly as the engine will (rig.json). Uses preview_characters.py's toon renderer.

    python3 tools/assets/preview_rig.py out.png [names...]       # default: mara tobin rook wolf
    python3 tools/assets/preview_rig.py --rest out.png [names...] # every rotation zero, framed like
                                                                  # preview_characters.py (for diffing)

Writes out.png (three-quarter view, pivots marked on the idle copy) and out_side.png (side view).
Pivot markers: red = parts with a joint cap, yellow = the rest.
"""
import math
import os
import sys
import warnings

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
warnings.filterwarnings("ignore")

import numpy as np  # noqa: E402
from PIL import Image, ImageDraw  # noqa: E402

import beast  # noqa: E402
import rig  # noqa: E402
from anime import RECIPES, Generator  # noqa: E402
from preview_characters import look_at, persp, render  # noqa: E402

R = rig._rot
X, Y, Z = (1, 0, 0), (0, 1, 0), (0, 0, 1)  # characters face +Z; their left is +X

# local rotations (degrees) per part; positive about X swings a hanging limb backwards
POSES = {
    "idle": {"forearm_L": R(X, -12), "forearm_R": R(X, -12), "head": R(Y, 8), "torso": R(X, 2)},
    "walk": {"thigh_L": R(X, -28), "shin_L": R(X, 12), "foot_L": R(X, -8),
             "thigh_R": R(X, 22), "shin_R": R(X, 38), "foot_R": R(X, 10),
             "upperarm_L": R(X, 24), "forearm_L": R(X, -12), "upperarm_R": R(X, -26), "forearm_R": R(X, -30),
             "hips": R(Y, 6), "torso": R(Y, -10) @ R(X, 4)},
    "attack": {"hips": R(Y, 14), "torso": R(Y, -30) @ R(X, 10),  # mid-strike, right-handed
               "upperarm_R": R(Y, 25) @ R(X, -80), "forearm_R": R(X, -25), "hand_R": R(Z, 10),
               "upperarm_L": R(X, -45) @ R(Z, 10), "forearm_L": R(X, -75),
               "thigh_L": R(X, -40), "shin_L": R(X, 38), "foot_L": R(X, 4),
               "thigh_R": R(X, 26), "shin_R": R(X, 14), "foot_R": R(X, -12),
               "head": R(Y, 18)},
}

# quadrupeds: same convention (face +Z, positive about X swings a hanging leg backwards, raises the tail)
BEAST_POSES = {
    "idle": {"head": R(Y, 12) @ R(X, 6), "tail": R(X, -8)},
    "run": {"body": R(X, -4), "head": R(X, -10), "tail": R(X, 35),  # gallop, extended phase
            "legFL": R(X, -50), "shinFL": R(X, -15), "footFL": R(X, -20),
            "legFR": R(X, -30), "shinFR": R(X, 15), "footFR": R(X, -10),
            "legBL": R(X, 45), "shinBL": R(X, -20), "footBL": R(X, 25),
            "legBR": R(X, 30), "shinBR": R(X, -5), "footBR": R(X, 10)},
    "lunge": {"body": R(X, -6), "head": R(X, 18) @ R(Y, -8), "tail": R(X, 15),  # going for the throat
              "legFL": R(X, -60), "shinFL": R(X, 20), "footFL": R(X, -25),
              "legFR": R(X, -45), "shinFR": R(X, 35), "footFR": R(X, -20),
              "legBL": R(X, -25), "shinBL": R(X, 30), "footBL": R(X, -10),
              "legBR": R(X, -10), "shinBR": R(X, 20), "footBR": R(X, -5)},
}


def pose_items(items, rg, local, offset=(0, 0, 0)):
    """Rigidly moves every vertex of the draw items by its part's transform."""
    G, _ = rig.world(rg["parts"], rg["pivots"], local)
    Rs = np.stack([g[0] for g in G])
    ts = np.stack([g[1] for g in G])
    out = []
    for it in items:
        k = it["part"]
        P = np.einsum("vij,vj->vi", Rs[k], it["P"]) + ts[k] + offset
        N = np.einsum("vij,vj->vi", Rs[k], it["N"])
        out.append(dict(it, P=P, N=N))
    pivots = np.array([g[0] @ p + g[1] for g, p in zip(G, rg["pivots"])]) + offset
    return out, pivots


def mark(path, pts, cam_eye, cam_tgt, fov, colours):
    img = Image.open(path)
    W, H = img.size
    VP = persp(fov, W / H, 0.05, 50) @ look_at(np.array(cam_eye, float), np.array(cam_tgt, float))
    dr = ImageDraw.Draw(img)
    for p, c in zip(pts, colours):
        q = VP @ np.append(p, 1)
        x, y = (q[0] / q[3] * 0.5 + 0.5) * W, (0.5 - q[1] / q[3] * 0.5) * H
        dr.ellipse([x - 5, y - 5, x + 5, y + 5], fill=c, outline=(20, 10, 20), width=2)
    img.save(path)


def build(gen, n):
    """-> (mesh, draw items, pose table) for a character recipe or a beast."""
    if n in beast.BEASTS:
        mesh, items = beast.BEASTS[n]()
        return mesh, items, BEAST_POSES
    mesh, _, items = gen.build(n, RECIPES[n])
    return mesh, items, POSES


def sheet(gen, names, out):
    base, ext = os.path.splitext(out)
    for view, (eye, tgt, suffix) in {"front": ((2.2, 1.25, 4.6), (0, 0.8, 0), ""),
                                     "side": ((5.2, 1.1, 0.0), (0, 0.8, 0), "_side")}.items():
        tiles = []
        for n in names:
            mesh, items, table = build(gen, n)
            poses = list(table)
            rg = mesh.rig
            capped = {[p for p, _ in rg["parts"]].index(c) for c, _ in rg["caps"]}
            chars, marks = [], []
            for i, p in enumerate(poses):
                # copies side by side along the view's horizontal axis
                long = n in beast.BEASTS  # a wolf is longer than it is wide
                off = (np.array([(i - 1) * (1.0 if long else 0.95), 0, 0]) if view == "front"
                       else np.array([0, 0, (1 - i) * (1.7 if long else 1.1)]))
                its, piv = pose_items(items, rg, table[p], off)
                chars.append(its)
                if i == 0:
                    marks = piv
            path = f"{base}_{len(tiles)}{suffix}.png"
            render([sum(chars, [])], path, 1200, 700, cam_eye=eye, cam_tgt=tgt, fov=34)
            mark(path, marks, eye, tgt, 34, [(230, 40, 40) if k in capped else (250, 210, 60)
                                             for k in range(len(marks))])
            tiles.append(Image.open(path))
            os.remove(path)
        img = Image.new("RGB", (1200, 700 * len(tiles)))
        for i, t in enumerate(tiles):
            img.paste(t, (0, i * 700))
        img.save(f"{base}{suffix}{ext}")
        print("wrote", f"{base}{suffix}{ext}")


if __name__ == "__main__":
    args = sys.argv[1:]
    rest = "--rest" in args
    args = [a for a in args if a != "--rest"]
    out = args[0] if args else "rig_preview.png"
    names = args[1:] or ["mara", "tobin", "rook", "wolf"]
    gen = Generator()
    if rest:
        # zero rotations through the rig transform, framed exactly like preview_characters.py's lineup
        chars = []
        for n in names:
            mesh, _, items = gen.build(n, RECIPES[n])
            chars.append(pose_items(items, mesh.rig, {})[0])
        render(chars, out, 1600, 900, cam_eye=(0, 0.95, 4.2), cam_tgt=(0, 0.82, 0), fov=28)
        print("wrote", out)
    else:
        sheet(gen, names, out)
