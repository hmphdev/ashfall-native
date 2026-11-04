#!/usr/bin/env python3
"""Preview the first-person viewmodels from the camera (origin, looking down -Z), with the same toon
renderer as preview_characters.py. Crosses mark the contract's hand positions (+-0.18, -0.25, -0.35).

    python3 tools/assets/preview_viewmodel.py out.png   # columns vm_sword | vm_axe | vm_spear | vm_club |
                                                        # vm_bow (+ vm_bow_arrow); rows: first person, view
                                                        # lowered 12 degrees, right side, fist close-up
"""
import os
import sys
import warnings

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
warnings.filterwarnings("ignore")

import numpy as np  # noqa: E402
from PIL import Image, ImageDraw  # noqa: E402

import viewmodel  # noqa: E402
from preview_characters import look_at, persp, render  # noqa: E402

FOV = 62  # engine.cpp: vertical FOV for aspect > 1.7 (70 at 4:3-ish, 84 in portrait)


def items_of(mesh, layers):
    """Engine mesh -> preview draw items (one per part)."""
    out = []
    for v, idx in mesh.parts:
        lname = mesh.layers[v["layer"][0]]
        img = Image.fromarray((layers[lname].albedo * 255).astype(np.uint8))
        out.append(dict(P=v["p"].astype(np.float64), N=v["n"][:, :3].astype(np.float64) / 127, UV=v["uv"].astype(np.float64),
                        I=idx, img=img, C=v["c"][:, :3] / 255.0, outline=bool(v["n"][0, 3]), face=False))
    return out


def cross(path, pts, eye, tgt, fov, up_ok=True):
    img = Image.open(path)
    W, H = img.size
    VP = persp(fov, W / H, 0.01, 50) @ look_at(np.array(eye, float), np.array(tgt, float))
    dr = ImageDraw.Draw(img)
    for p in pts:
        q = VP @ np.append(p, 1)
        x, y = (q[0] / q[3] * 0.5 + 0.5) * W, (0.5 - q[1] / q[3] * 0.5) * H
        dr.line([x - 9, y, x + 9, y], fill=(80, 230, 255), width=2)
        dr.line([x, y - 9, x, y + 9], fill=(80, 230, 255), width=2)
    img.save(path)


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "viewmodel_preview.png"
    meshes, layers = viewmodel.build()
    base, ext = os.path.splitext(out)
    hands = [viewmodel.HAND * [1, 1, 1], viewmodel.HAND * [-1, 1, 1]]
    tiles = []
    extra = {"vm_bow": "vm_bow_arrow"}  # drawn together; the arrow is its own mesh
    by_name = {m.name: m for m in meshes}
    for m in meshes:
        if m.name in extra.values():
            continue
        its = items_of(m, layers) + (items_of(by_name[extra[m.name]], layers) if m.name in extra else [])
        row = []
        # first person: eye at the origin looking down -Z, at the engine's landscape (16:9) field of view
        p = f"{base}_{m.name}.png"
        render([its], p, 960, 540, cam_eye=(0, 0, 0), cam_tgt=(0, 0, -1), fov=FOV)
        cross(p, hands, (0, 0, 0), (0, 0, -1), FOV)
        row.append(Image.open(p).copy())
        # the same with the view lowered by 12 degrees, to see the fists the contract puts at the frame's edge
        tgt = (0, -np.tan(np.radians(12)), -1)
        render([its], p, 960, 540, cam_eye=(0, 0, 0), cam_tgt=tgt, fov=FOV)
        cross(p, hands, (0, 0, 0), tgt, FOV)
        row.append(Image.open(p).copy())
        # from the right side, to judge the grip and the weapon angle
        render([its], p, 960, 540, cam_eye=(1.6, -0.1, -0.35), cam_tgt=(0, -0.1, -0.35), fov=40)
        cross(p, hands[:1], (1.6, -0.1, -0.35), (0, -0.1, -0.35), 40)
        row.append(Image.open(p).copy())
        # close-up of the fist on the grip (the left one for the bow)
        hand = viewmodel.HAND * ([-1, 1, 1] if m.name == "vm_bow" else 1)
        eye = hand + ((0.25 if m.name == "vm_bow" else -0.25), 0.12, -0.3)
        render([its], p, 960, 540, cam_eye=tuple(eye), cam_tgt=tuple(hand), fov=30)
        row.append(Image.open(p).copy())
        os.remove(p)
        tiles.append(row)
    tw, th = 640, 360  # tiles scaled down so five columns stay a reasonable sheet
    sheet = Image.new("RGB", (tw * len(tiles), th * len(tiles[0])))
    for i, row in enumerate(tiles):
        for j, t in enumerate(row):
            sheet.paste(t.resize((tw, th), Image.LANCZOS), (i * tw, j * th))
    sheet.save(out)
    print("wrote", out)
