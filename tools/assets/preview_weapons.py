#!/usr/bin/env python3
"""Preview the hand-held weapons (weapons.py) side by side, standing on their grip axis, from the palm
side (+Z), edge-on (+X) and from the shield-face side (-Z). Crosses mark each grip origin. A last row
holds them in a character's hands: shield on the left forearm raised to guard, sword in the right.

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

GAP = 0.6


def items(mesh, off, M=np.eye(3)):
    out = []
    for v, idx in mesh.parts:
        out.append(dict(P=v["p"].astype(np.float64) @ M.T + off, N=(v["n"][:, :3].astype(np.float64) / 127) @ M.T,
                        UV=v["uv"].astype(np.float64), I=idx, img=rig.white(), C=v["c"][:, :3] / 255.0,
                        outline=bool(v["n"][0, 3]), face=False))
    return out


def grip_frame(hand_pts, wrist, left):
    """Rest-pose grip frame of a hanging hand (columns: grip X, Y, Z in character space): +Y with the thumb
    (forward), +Z out of the palm (towards the body), X down the hand."""
    down = hand_pts.mean(0) - wrist
    down /= np.linalg.norm(down)
    y = np.array([0, 0, 1.0]) - down * down[2]
    y /= np.linalg.norm(y)
    z = np.cross(down, y)  # left hand (+X side): palm towards -X
    return np.stack([down, y, z], 1), wrist + down * 0.075


def held(out, W=1400):
    """tobin raising a round shield and holding a sword; then the kite shield. Two copies side by side."""
    import preview_rig as pr
    from anime import RECIPES, Generator
    gen = Generator()
    mesh, its, _ = pr.build(gen, "tobin")
    rg = mesh.rig
    names = [n for n, _ in rg["parts"]]
    R, X, Y, Z = pr.R, pr.X, pr.Y, pr.Z
    pose = {"upperarm_L": R(X, -30) @ R(Z, 12), "forearm_L": R(X, -80),
            "upperarm_R": R(X, -20), "forearm_R": R(X, -50), "torso": R(Y, -8)}
    G, _ = rig.world(rg["parts"], rg["pivots"], pose)
    allP = np.concatenate([it["P"] for it in its])
    allK = np.concatenate([it["part"] for it in its])
    ws = weapons.build(["wpn_shield_round", "wpn_shield_kite", "wpn_sword", "wpn_axe"])
    by = {m.name: m for m in ws}
    scene = []
    for i, (shield, weapon) in enumerate((("wpn_shield_round", "wpn_sword"), ("wpn_shield_kite", "wpn_axe"))):
        off = np.array([(i - 0.5) * 1.1, 0, 0])
        posed, _ = pr.pose_items(its, rg, pose, off)
        scene += posed
        for side, wname in (("L", shield), ("R", weapon)):
            k = names.index(f"hand_{side}")
            F, o = grip_frame(allP[allK == k], rg["pivots"][k], side == "L")
            Rk, tk = G[k]
            scene += items(by[wname], Rk @ o + tk + off, Rk @ F)
    pr._KEEP.append(scene)
    eye, tgt = (2.2, 1.35, 3.4), (0, 0.95, 0)
    render([scene], out, W, 800, cam_eye=eye, cam_tgt=tgt, fov=34)


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "weapons_preview.png"
    ms = weapons.build()
    W = int(160 * len(ms) * GAP / 0.55)
    span = (len(ms) - 1) * GAP
    dist = max(4.2, span * 0.55 / np.tan(np.radians(17)) * 0.9)
    rows = []
    for view, eye, axis, sgn in (("palm", (0, 0.5, dist), 0, 1), ("edge", (dist, 0.5, 0), 2, -1),
                                 ("face", (0, 0.5, -dist), 0, -1)):
        its, grips = [], []
        for i, m in enumerate(ms):
            off = np.zeros(3)
            off[axis] = (i - (len(ms) - 1) / 2) * GAP * sgn
            off[1] = 0.55  # spears are long: lift everything so the butts clear the ground
            its += items(m, off)
            grips.append(off)
        p = f"{out}.{view}.png"
        render([its], p, W, 800, cam_eye=eye, cam_tgt=(0, 0.75, 0), fov=34)
        cross(p, grips, eye, (0, 0.75, 0), 34)
        rows.append(Image.open(p).copy())
        os.remove(p)
    p = f"{out}.held.png"
    held(p, W)
    rows.append(Image.open(p).copy())
    os.remove(p)
    sheet = Image.new("RGB", (max(r.size[0] for r in rows), sum(r.size[1] for r in rows)))
    y = 0
    for r in rows:
        sheet.paste(r, (0, y))
        y += r.size[1]
    sheet.save(out)
    print("wrote", out)
