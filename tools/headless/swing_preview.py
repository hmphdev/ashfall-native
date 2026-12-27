#!/usr/bin/env python3
"""CPU-only 2D preview of the engine's real swing capsules (no Blender, no GPU).

    python3 tools/headless/swing_preview.py out/swing.gif
"""
import os
import subprocess
import sys

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))


def frames(binary):
    out = subprocess.check_output([binary], text=True)
    for line in out.splitlines():
        p = line.split()
        yield (p[0], p[1], int(p[2]), [float(x) for x in p[3:6]], [float(x) for x in p[6:9]])


def draw(f, trail, size=(420, 300)):
    clip, state, frame, base, tip = f
    im = Image.new("RGB", size, (22, 24, 30))
    d = ImageDraw.Draw(im)
    # Two views: side (Z right, Y up) on the left, front (X right, Y up) on the right.
    for vx, ox, title in ((2, 105, "side"), (0, 315, "front")):
        sc, ground = 95.0, 250
        d.line((ox - 95, ground, ox + 95, ground), fill=(70, 75, 90), width=1)
        d.line((ox, 30, ox, ground), fill=(45, 50, 62), width=1)
        def pt(v, y):
            return (ox + v * sc, ground - y * sc)
        for b0, t0 in trail:
            d.line((pt(b0[vx], b0[1]), pt(t0[vx], t0[1])), fill=(120, 60, 60), width=1)
        b, t = pt(base[vx], base[1]), pt(tip[vx], tip[1])
        d.line((b, t), fill=(225, 80, 80), width=4)
        d.ellipse((b[0] - 4, b[1] - 4, b[0] + 4, b[1] + 4), fill=(250, 220, 140))
        d.text((ox - 90, 8), title, fill=(180, 185, 200))
    d.text((8, size[1] - 18), f"{clip} {state} f{frame}", fill=(230, 230, 230))
    return im


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "swing.gif"
    binary = os.path.join("/tmp", "ashfall_swing_preview")
    subprocess.check_call([
        "g++", "-std=c++17", "-O2", "-iquote", os.path.join(ROOT, "app/src/main/cpp/engine"),
        os.path.join(HERE, "swing_preview.cpp"),
        os.path.join(ROOT, "app/src/main/cpp/engine/combat.cpp"),
        "-o", binary,
    ])
    all_frames = list(frames(binary))
    images = []
    recent = {"light": [], "heavy": []}
    for f in all_frames:
        images.append(draw(f, recent[f[0]]))
        recent[f[0]].append((f[3], f[4]))
        if len(recent[f[0]]) > 8:
            recent[f[0]].pop(0)
    os.makedirs(os.path.dirname(os.path.abspath(out)) or ".", exist_ok=True)
    images[0].save(out, save_all=True, append_images=images[1:], duration=33, loop=0)
    print("wrote", out, len(images), "frames")


if __name__ == "__main__":
    main()
