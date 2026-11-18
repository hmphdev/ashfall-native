#!/usr/bin/env python3
"""
blender_wolf.py
===============
Builds a stylized Ashfall wolf in headless Blender (`bpy` / `bmesh`), then exports
the same three artifacts as `blender_house.py`:

    blender -b --factory-startup -P blender_wolf.py -- \
        --out bpy_scene.npz --blend wolf.blend --pak wolf.pak --asset-name wolf

The wolf is authored in Blender coordinates (X right, Y forward, Z up) at roughly
0.82 m at the withers. It is a single static mesh with colour zones (grey fur,
cream underside and muzzle, dark saddle/socks/tail tip) and a heavy silhouette
broken by low-poly fur tufts. That is deliberate: it matches the engine's cel
shader and inverted-hull ink outline, and it stays cheap enough for the beast
roster later.

Everything here follows tools/assets/BLENDER_CI_RENDERING.md:
  * organic forms are lofted tubes, not smooth-shaded boxes;
  * all UVs are triplanar from bpy_asset_kit;
  * the ink outline is on the body, and off for eyes, nose and inner ears;
  * the asset is only ever rendered in GitHub Actions, never locally.
"""

import argparse
import math
import os
import sys

import numpy as np

import bpy
import bmesh
from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy_asset_kit as kit


# ---------------------------------------------------------------- palette

# Keep the large fur zones bright enough for the engine's cel ramp. The shader
# supplies the shadow; these are local sRGB albedo colours, not baked lighting.
FUR       = 0xAAA3A0
FUR_DARK  = 0x756E6B
CREAM     = 0xE4D8C7
SOCK      = 0x595452
TAIL_TIP  = 0x3F3A39
NOSE      = 0x1D1919
AMBER     = 0xD19A3D
PUPIL     = 0x0E0C0D
INNER_EAR = 0xC58F91
MOUTH     = 0x302729


def mat(tint, rough=0.95, outline=1.0, emis=0.0):
    return kit.get_material("flat", tint_hex=tint, rough=rough, outline=outline, emissive=emis)


M_FUR = M_DARK = M_CREAM = M_SOCK = M_TAIL_TIP = None
M_NOSE = M_AMBER = M_PUPIL = M_SOCKET = M_INNER = M_MOUTH = M_GLINT = None


def make_materials():
    """Created after `reset_scene()`: factory settings wipe any material made at import time."""
    global M_FUR, M_DARK, M_CREAM, M_SOCK, M_TAIL_TIP
    global M_NOSE, M_AMBER, M_PUPIL, M_SOCKET, M_INNER, M_MOUTH, M_GLINT
    M_FUR = mat(FUR)
    M_DARK = mat(FUR_DARK)
    M_CREAM = mat(CREAM)
    M_SOCK = mat(SOCK)
    M_TAIL_TIP = mat(TAIL_TIP)
    M_NOSE = mat(NOSE, rough=0.55)
    M_AMBER = mat(AMBER, rough=0.35, outline=0.0, emis=0.0)
    M_PUPIL = mat(PUPIL, rough=0.4, outline=0.0)
    M_SOCKET = mat(FUR_DARK, rough=0.65, outline=0.0)
    M_INNER = mat(INNER_EAR, rough=0.9, outline=0.0)
    M_MOUTH = mat(MOUTH, rough=0.9, outline=0.0)
    M_GLINT = mat(CREAM, rough=0.45, outline=0.0)


# ---------------------------------------------------------------- geometry helpers

def _frame(t):
    """A stable orthonormal frame around a tube tangent (returns side, up)."""
    t = Vector(t).normalized()
    ref = Vector((0.0, 0.0, 1.0))
    if abs(t.dot(ref)) > 0.92:
        ref = Vector((0.0, 1.0, 0.0))
    side = ref.cross(t).normalized()
    up = t.cross(side).normalized()
    return side, up


def tube(name, path, radii, material, segs=12, caps=True, smooth=True, tile=0.7, ao=None):
    """Loft an elliptical tube along `path`. `radii` is [(rx, rz), ...] per path point."""
    pts = [Vector(p) for p in path]
    bm = bmesh.new()
    rings = []

    for i, p in enumerate(pts):
        if i == 0:
            tangent = pts[1] - pts[0]
        elif i == len(pts) - 1:
            tangent = pts[-1] - pts[-2]
        else:
            tangent = pts[i + 1] - pts[i - 1]
        side, up = _frame(tangent)
        rx, rz = radii[i]
        ring = []
        for j in range(segs):
            a = 2.0 * math.pi * j / segs
            ring.append(bm.verts.new(p + side * (rx * math.cos(a)) + up * (rz * math.sin(a))))
        rings.append(ring)

    bm.verts.ensure_lookup_table()
    for i in range(len(rings) - 1):
        for j in range(segs):
            a = rings[i][j]
            b = rings[i][(j + 1) % segs]
            c = rings[i + 1][(j + 1) % segs]
            d = rings[i + 1][j]
            bm.faces.new((a, b, c, d))

    if caps:
        for ring, p, first in ((rings[0], pts[0], True), (rings[-1], pts[-1], False)):
            c = bm.verts.new(p)
            for j in range(segs):
                a = ring[j]
                b = ring[(j + 1) % segs]
                bm.faces.new((c, b, a) if first else (c, a, b))

    return kit.create_mesh_object(name, bm, material, auto_uv_tile=tile,
                                  shade_smooth=smooth, ao_range=ao)


def ellipsoid(name, center, radii, material, segs=16, rings=10, tile=1.0):
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=segs, v_segments=rings, radius=1.0)
    return kit.create_mesh_object(name, bm, material, location=center, scale=radii,
                                  auto_uv_tile=tile, shade_smooth=True)


def spike(name, base, tip, radius, material, flatten=0.55, segs=4, smooth=False):
    """A low-poly fur tuft: a four-sided cone, flattened across its thickness."""
    return tube(name, [base, tip], [(radius, radius * flatten), (0.002, 0.002)],
                material, segs=segs, caps=True, smooth=smooth, tile=0.6)


def ear(sign):
    """A broad, forward-facing wolf ear built as a closed triangular wedge."""
    # The old ear was almost a side-on triangle. This one has a real X/Z silhouette
    # and a shallow Y thickness, so it reads from both the hero and front cameras.
    inner_x, outer_x = 0.038 * sign, 0.126 * sign
    y_front, y_back = 0.500, 0.458
    base_z, tip_z = 0.875, 1.015
    tip_x = 0.085 * sign
    front = [(inner_x, y_front, base_z), (outer_x, y_front, base_z + 0.006),
             (tip_x, y_front, tip_z)]
    back = [(x, y_back, z) for x, _, z in front]

    bm = bmesh.new()
    v = [bm.verts.new(p) for p in front + back]
    bm.faces.new((v[0], v[1], v[2]))
    bm.faces.new((v[5], v[4], v[3]))
    bm.faces.new((v[0], v[2], v[5], v[3]))
    bm.faces.new((v[2], v[1], v[4], v[5]))
    bm.faces.new((v[1], v[0], v[3], v[4]))
    kit.create_mesh_object(f"ear_{'L' if sign > 0 else 'R'}", bm, M_FUR,
                           auto_uv_tile=0.5, shade_smooth=False, bevel_width=0.003, bevel_segs=1)

    # A smaller inset triangle gives the ears a clear inner plane without an outline.
    inset = [(inner_x + 0.012 * sign, y_front + 0.003, base_z + 0.018),
             (outer_x - 0.014 * sign, y_front + 0.003, base_z + 0.018),
             (tip_x, y_front + 0.003, tip_z - 0.025)]
    bm = bmesh.new()
    a = [bm.verts.new(p) for p in inset]
    b = [bm.verts.new((x, y_front - 0.002, z)) for x, y, z in inset]
    bm.faces.new((a[0], a[1], a[2]))
    bm.faces.new((b[2], b[1], b[0]))
    for i in range(3):
        j = (i + 1) % 3
        bm.faces.new((a[i], a[j], b[j], b[i]))
    kit.create_mesh_object(f"ear_inner_{'L' if sign > 0 else 'R'}", bm, M_INNER,
                           auto_uv_tile=0.4, shade_smooth=False)


def paw(name, x, y, material):
    kit.add_rounded_box(name, 0.095, 0.155, 0.070, material,
                        loc=(x, y, 0.044), bevel=0.022, segs=2, tile=0.5)
    for k, dx in enumerate((-0.030, 0.0, 0.030)):
        ellipsoid(f"{name}_toe{k}", (x + dx, y + 0.072, 0.030),
                  (0.023, 0.036, 0.028), material, segs=10, rings=6)


def build_wolf():
    make_materials()

    # ---- body: a deep chest, tucked loin and heavy haunch ----
    tube("wolf_body",
         [(0, -0.560, 0.635), (0, -0.500, 0.650), (0, -0.390, 0.650),
          (0, -0.220, 0.638), (0, -0.020, 0.635), (0, 0.160, 0.655),
          (0, 0.300, 0.670), (0, 0.390, 0.685)],
         [(0.060, 0.075), (0.112, 0.125), (0.150, 0.165), (0.145, 0.158),
          (0.154, 0.178), (0.165, 0.190), (0.158, 0.185), (0.112, 0.135)],
         M_FUR, segs=16, tile=0.8, ao=(0.34, 0.86, 0.70, 1.0, -999, 1.0))

    # A broad pale belly gives the torso a readable underside instead of a flat seam.
    tube("wolf_belly",
         [(0, -0.340, 0.505), (0, -0.170, 0.490), (0, 0.020, 0.488),
          (0, 0.190, 0.515), (0, 0.315, 0.548)],
         [(0.100, 0.022), (0.120, 0.026), (0.125, 0.028), (0.112, 0.025), (0.078, 0.018)],
         M_CREAM, segs=14, tile=0.6, ao=(0.30, 0.76, 0.60, 1.0, -999, 1.0))

    # ---- neck, skull and muzzle ----
    tube("wolf_neck",
         [(0, 0.280, 0.690), (0, 0.335, 0.755), (0, 0.390, 0.825),
          (0, 0.445, 0.855)],
         [(0.130, 0.145), (0.118, 0.135), (0.105, 0.120), (0.082, 0.094)],
         M_FUR, segs=14, tile=0.7, ao=(0.52, 0.90, 0.78, 1.0, -999, 1.0))
    ellipsoid("wolf_skull", (0.0, 0.495, 0.865), (0.112, 0.118, 0.110),
              M_FUR, segs=16, rings=10, tile=0.65)
    # Broad cheek pads carry the skull into a short, blunt canine muzzle.
    for sign in (-1.0, 1.0):
        ellipsoid("wolf_cheek", (0.060 * sign, 0.515, 0.835), (0.060, 0.082, 0.062),
                  M_FUR, segs=12, rings=8, tile=0.55)
    tube("wolf_muzzle",
         [(0, 0.535, 0.835), (0, 0.570, 0.820), (0, 0.605, 0.798),
          (0, 0.635, 0.780), (0, 0.658, 0.770)],
         [(0.098, 0.083), (0.093, 0.078), (0.080, 0.068), (0.066, 0.057), (0.052, 0.047)],
         M_CREAM, segs=14, tile=0.55)
    tube("wolf_jaw",
         [(0, 0.540, 0.765), (0, 0.575, 0.751), (0, 0.615, 0.744), (0, 0.650, 0.746)],
         [(0.068, 0.043), (0.061, 0.038), (0.050, 0.032), (0.038, 0.024)],
         M_CREAM, segs=12, tile=0.5)
    tube("wolf_mouth",
         [(0, 0.548, 0.748), (0, 0.582, 0.737), (0, 0.620, 0.735), (0, 0.650, 0.741)],
         [(0.050, 0.0055), (0.043, 0.005), (0.034, 0.004), (0.023, 0.003)],
         M_MOUTH, segs=6, caps=True, smooth=False, tile=0.4)
    ellipsoid("wolf_nose", (0.0, 0.669, 0.770), (0.038, 0.028, 0.029),
              M_NOSE, segs=12, rings=8, tile=0.35)

    for sign in (-1.0, 1.0):
        ear(sign)
        # Layered eyes sit on the front of the skull, with the pupil centered in the iris.
        x = 0.064 * sign
        # Compact almond-shaped eyes sit partly inside the skull instead of reading
        # as round beads attached to the face.
        # The eye sits just proud of the skull's front plane: readable at game
        # distance, but still a flat canine eye rather than a bead.
        # Flat layered details follow the skull surface. Keeping the Y depth tiny
        # prevents the eyes from reading as spherical beads in the outline pass.
        ellipsoid("wolf_eye_socket", (x, 0.608, 0.872), (0.024, 0.0015, 0.012),
                  M_SOCKET, segs=12, rings=8, tile=0.35)
        ellipsoid("wolf_eye_iris", (x, 0.610, 0.872), (0.011, 0.001, 0.008),
                  M_AMBER, segs=12, rings=8, tile=0.3)
        ellipsoid("wolf_eye_pupil", (x, 0.611, 0.872), (0.004, 0.0008, 0.007),
                  M_PUPIL, segs=8, rings=6, tile=0.25)
        ellipsoid("wolf_eye_glint", (x - 0.004 * sign, 0.612, 0.876),
                  (0.0018, 0.0005, 0.002), M_GLINT, segs=6, rings=4, tile=0.2)

    # ---- cheek and chest ruff ----
    for sign in (-1.0, 1.0):
        # The skull and muzzle provide the cheek transition; no separate cheek
        # blob is needed, since it reads as a round growth at this scale.
        spike("wolf_ruff_low", (0.092 * sign, 0.350, 0.720), (0.128 * sign, 0.285, 0.620),
              0.034, M_CREAM, flatten=0.70)
        spike("wolf_ruff_mid", (0.082 * sign, 0.385, 0.785), (0.120 * sign, 0.320, 0.700),
              0.031, M_CREAM, flatten=0.65)
        spike("wolf_ruff_top", (0.064 * sign, 0.410, 0.835), (0.102 * sign, 0.350, 0.765),
              0.025, M_FUR, flatten=0.60)
    for y, z, r in ((0.355, 0.680, 0.040), (0.320, 0.625, 0.034), (0.285, 0.575, 0.025)):
        spike("wolf_chest_tuft", (0.0, y, z), (0.0, y - 0.055, z - 0.075), r,
              M_CREAM, flatten=0.60, segs=5)

    # ---- four articulated legs: offset joints create a convincing canine stance ----
    for sign in (-1.0, 1.0):
        x = 0.105 * sign
        tube("wolf_front_upper",
             [(x, 0.265, 0.670), (x, 0.255, 0.525), (x + 0.006 * sign, 0.245, 0.375)],
             [(0.060, 0.070), (0.052, 0.062), (0.043, 0.050)],
             M_FUR, segs=11, tile=0.5, ao=(0.28, 0.65, 0.68, 1.0, -999, 1.0))
        ellipsoid("wolf_front_knee", (x + 0.006 * sign, 0.245, 0.365),
                  (0.047, 0.050, 0.050), M_FUR, segs=10, rings=6, tile=0.4)
        tube("wolf_front_lower",
             [(x + 0.006 * sign, 0.245, 0.365), (x + 0.010 * sign, 0.265, 0.190),
              (x + 0.010 * sign, 0.285, 0.090)],
             [(0.038, 0.043), (0.031, 0.034), (0.027, 0.030)],
             M_SOCK, segs=10, tile=0.5, ao=(0.0, 0.42, 0.62, 1.0, -999, 1.0))
        paw("wolf_front_paw", x + 0.010 * sign, 0.318, M_SOCK)

        x = 0.108 * sign
        tube("wolf_hind_upper",
             [(x, -0.360, 0.655), (x + 0.018 * sign, -0.405, 0.510),
              (x + 0.012 * sign, -0.445, 0.365)],
             [(0.068, 0.078), (0.060, 0.070), (0.046, 0.054)],
             M_FUR, segs=11, tile=0.5, ao=(0.28, 0.65, 0.68, 1.0, -999, 1.0))
        ellipsoid("wolf_hind_hock", (x + 0.012 * sign, -0.445, 0.350),
                  (0.050, 0.055, 0.052), M_FUR, segs=10, rings=6, tile=0.4)
        tube("wolf_hind_lower",
             [(x + 0.012 * sign, -0.445, 0.350), (x + 0.018 * sign, -0.470, 0.190),
              (x + 0.008 * sign, -0.425, 0.090)],
             [(0.040, 0.045), (0.030, 0.034), (0.027, 0.030)],
             M_SOCK, segs=10, tile=0.5, ao=(0.0, 0.42, 0.62, 1.0, -999, 1.0))
        paw("wolf_hind_paw", x + 0.008 * sign, -0.365, M_SOCK)

    # ---- tail: a lifted, full brush rather than a thin drooping tube ----
    tail_path = [(0, -0.470, 0.685), (0, -0.590, 0.705), (0, -0.710, 0.680),
                 (0, -0.820, 0.620), (0, -0.920, 0.545), (0, -1.000, 0.500),
                 (0, -1.055, 0.535)]
    tail_radii = [(0.040, 0.050), (0.075, 0.085), (0.095, 0.105),
                  (0.102, 0.112), (0.087, 0.095), (0.060, 0.068), (0.015, 0.020)]
    tube("wolf_tail", tail_path, tail_radii, M_FUR, segs=14, tile=0.7,
         ao=(0.28, 0.70, 0.76, 1.0, -999, 1.0))
    tube("wolf_tail_tip",
         [(0, -0.925, 0.545), (0, -1.005, 0.500), (0, -1.070, 0.525)],
         [(0.065, 0.072), (0.046, 0.052), (0.014, 0.018)],
         M_TAIL_TIP, segs=10, tile=0.6)
    for i, (base, tip) in enumerate((
            ((0.0, -0.650, 0.700), (0.0, -0.700, 0.755)),
            ((0.0, -0.785, 0.650), (0.0, -0.845, 0.710)),
            ((0.0, -0.900, 0.565), (0.0, -0.965, 0.615)))):
        spike(f"wolf_tail_lock_{i}", base, tip, 0.026, M_DARK, flatten=0.65, segs=5)


def export_scene(out_path, kind="creature", subject="wolf"):
    records = kit.evaluate_scene_records()
    total = sum(len(r["pos"]) // 3 for r in records)
    np.savez_compressed(out_path, objects=np.array(records, dtype=object),
                        kind=np.array(kind), subject=np.array(subject),
                        height=np.array(0.82, dtype=np.float32))
    print(f"[wolf] Exported {len(records)} objects ({total:,} triangles) -> {out_path}")
    return records


def main():
    argv = sys.argv
    argv = argv[argv.index("--") + 1:] if "--" in argv else argv[1:]
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default="bpy_scene.npz")
    parser.add_argument("--blend", default="")
    parser.add_argument("--pak", default="")
    parser.add_argument("--asset-name", default="wolf")
    args = parser.parse_args(argv)

    kit.reset_scene()
    build_wolf()

    if args.blend:
        bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(args.blend))
        print(f"[wolf] Saved Blender file -> {args.blend}")

    records = export_scene(args.out)

    if args.pak:
        kit.export_ashm_pak(args.pak, asset_name=args.asset_name, records=records)


if __name__ == "__main__":
    main()
