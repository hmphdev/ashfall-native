#!/usr/bin/env python3
"""CPU-only preview of the actual first-person in-game swing (viewmodel_map + sword_grip).
No Blender, no GPU, no GL context — compiles the shared engine headers and draws with Pillow.

    python3 tools/headless/swing_preview.py out/swing.gif
"""
import os
import subprocess
import sys

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
W, H = 300, 640
ASPECT, FOVY = W / H, 84.0
PROJ_X = (1.0 / __import__("math").tan(FOVY * __import__("math").pi / 360.0)) / ASPECT
PROJ_Y = 1.0 / __import__("math").tan(FOVY * __import__("math").pi / 360.0)


def frames(binary):
    for line in subprocess.check_output([binary], text=True).splitlines():
        p = line.split()
        v = [float(x) for x in p[4:]]
        yield dict(clip=p[0], state=p[1], frame=int(p[2]), hits=int(p[3]),
                   side=v[0], low=v[1], depth=v[2], axis=v[3:6], world_base=v[6:9],
                   second=v[9], arms=[list(v[10 + 9 * a: 10 + 9 * (a + 1)]) for a in range(2)])



def project(p):
    """Camera-space point -> screen (camera looks -Z, +X right, +Y up)."""
    z = -p[2]
    if z < 0.05:
        z = 0.05
    return (W * 0.5 + p[0] * PROJ_X * W * 0.5 / z,
            H * 0.5 - p[1] * PROJ_Y * H * 0.5 / z)


def draw(f, trail):
    im = Image.new("RGB", (W, H), (34, 40, 52))
    d = ImageDraw.Draw(im)
    # simple horizon / ground so the swing reads against the world
    d.rectangle((0, 0, W, H // 2), fill=(58, 70, 88))
    d.rectangle((0, H // 2, W, H), fill=(66, 62, 54))
    d.line((0, H // 2, W, H // 2), fill=(92, 96, 104), width=2)

    side, low, depth = f["side"], f["low"], f["depth"]
    base = (side, low, -depth)
    tip = tuple(base[i] + f["axis"][i] for i in range(3))

    # slash echo trail: last 12 camera-space blades, fading with age
    for k, (b0, t0) in enumerate(trail):
        c = 110 + int(100 * (k + 1) / max(len(trail), 1))
        d.line((project(b0), project(t0)), fill=(c, int(c * .62), int(c * .62)), width=2)

    # both arms: shoulder -> elbow -> wrist; the off-hand drops out when released
    for a, col in enumerate(((226, 184, 158), (210, 168, 142))):
        sh, el, wr = (project(f["arms"][a][i * 3:i * 3 + 3]) for i in range(3))
        if a == 1 and f["second"] <= 0.0:
            wr = (sh[0] * .7 + W * .15, sh[1] + 110)
            el = ((sh[0] + wr[0]) * .5, (sh[1] + wr[1]) * .5 + 20)
        for p, q in ((sh, el), (el, wr)):
            d.line((p, q), fill=(24, 24, 28), width=17)
            d.line((p, q), fill=col, width=13)
        d.ellipse((wr[0] - 9, wr[1] - 9, wr[0] + 9, wr[1] + 9), fill=(235, 195, 165), outline=(24, 24, 28))

    b, t = project(base), project(tip)
    # steel blade with dark outline
    d.line((b, t), fill=(22, 24, 30), width=11)
    d.line((b, t), fill=(210, 220, 230), width=7)
    d.ellipse((b[0] - 6, b[1] - 6, b[0] + 6, b[1] + 6), fill=(180, 140, 70), outline=(24, 24, 28))
    # guard crossbar
    dx, dy = t[0] - b[0], t[1] - b[1]
    L = max((dx * dx + dy * dy) ** 0.5, 1.0)
    nx, ny = -dy / L * 11, dx / L * 11
    d.line((b[0] - nx, b[1] - ny, b[0] + nx, b[1] + ny), fill=(170, 140, 80), width=4)

    flags = ("SIDE-CLAMP " if f["hits"] & 1 else "") + ("LOW-CLAMP" if f["hits"] & 2 else "")
    d.text((8, 8), f"{f['clip']} {f['state']} f{f['frame']}", fill=(240, 240, 240))
    d.text((8, 24), f"side {side:+.2f}  low {low:+.2f}  d {depth:.2f}", fill=(190, 200, 215))
    if flags:
        d.text((8, 40), flags, fill=(255, 120, 100))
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
    images, trail = [], {"light": [], "heavy": []}
    for f in all_frames:
        b = (f["side"], f["low"], -f["depth"])
        t = tuple(b[i] + f["axis"][i] for i in range(3))
        images.append(draw(f, trail[f["clip"]]))
        trail[f["clip"]].append((b, t))
        if len(trail[f["clip"]]) > 12:
            trail[f["clip"]].pop(0)
    os.makedirs(os.path.dirname(os.path.abspath(out)) or ".", exist_ok=True)
    images[0].save(out, save_all=True, append_images=images[1:], duration=33, loop=0)
    clamped = sum(1 for f in all_frames if f["hits"])
    print("wrote", out, len(images), "frames;", clamped, "clamped frames")


if __name__ == "__main__":
    main()
