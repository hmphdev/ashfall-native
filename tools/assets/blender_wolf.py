#!/usr/bin/env python3
"""Build an original stylized timber wolf in Blender and export Ashfall assets."""

import argparse
import json
import os
import sys

import bpy
from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy_asset_kit as kit


PARTS = [
    ("body", -1), ("head", 0), ("tail", 0),
    ("legFL", 0), ("shinFL", 3), ("footFL", 4),
    ("legFR", 0), ("shinFR", 6), ("footFR", 7),
    ("legBL", 0), ("shinBL", 9), ("footBL", 10),
    ("legBR", 0), ("shinBR", 12), ("footBR", 13),
]
PART_INDEX = {name: i for i, (name, _) in enumerate(PARTS)}


def material(name, color):
    rgb = tuple(int(color[i:i + 2], 16) for i in (1, 3, 5))
    return kit.get_material("flat", tint_hex=(rgb[0] << 16) | (rgb[1] << 8) | rgb[2],
                            rough=0.94, outline=1.0)


FUR = LIGHT = DARK = BLACK = AMBER = None


def create_materials():
    global FUR, LIGHT, DARK, BLACK, AMBER
    FUR = material("Wolf_Fur", "#77727b")
    LIGHT = material("Wolf_Light_Fur", "#b2a9a5")
    DARK = material("Wolf_Dark_Fur", "#39343b")
    BLACK = material("Wolf_Nose_Eyes", "#17151a")
    AMBER = material("Wolf_Eyes", "#d59a3f")


def ellipsoid(name, part, loc, scale, mat, segments=20, rings=12):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=segments, ring_count=rings, radius=1.0, location=loc)
    obj = bpy.context.object
    obj.name = name
    obj.scale = scale
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    for poly in obj.data.polygons:
        poly.use_smooth = True
    obj.data.materials.append(mat)
    obj["wolf_part"] = part
    return obj


def tapered_between(name, part, start, end, radius_start, radius_end, mat, vertices=12):
    a, b = Vector(start), Vector(end)
    delta = b - a
    bpy.ops.mesh.primitive_cone_add(vertices=vertices, radius1=radius_start, radius2=radius_end,
                                    depth=delta.length, location=(a + b) * 0.5)
    obj = bpy.context.object
    obj.name = name
    obj.rotation_mode = "QUATERNION"
    obj.rotation_quaternion = delta.to_track_quat("Z", "Y")
    for poly in obj.data.polygons:
        poly.use_smooth = len(poly.vertices) <= 4
    obj.data.materials.append(mat)
    obj["wolf_part"] = part
    return obj


def wolf():
    # Blender coordinates: X width, +Y forward, Z up. Withers are about 0.72 m high.
    ellipsoid("Torso", "body", (0, -0.08, 0.52), (0.235, 0.46, 0.245), FUR, 24, 16)
    ellipsoid("Shoulder_Mass", "body", (0, 0.23, 0.55), (0.255, 0.265, 0.285), FUR, 20, 14)
    ellipsoid("Haunch_Mass", "body", (0, -0.39, 0.52), (0.245, 0.27, 0.255), FUR, 20, 14)
    # Keep the shoulders, ribs, and haunch in the same fur mass so the torso reads continuously.

    # Neck rises from the shoulders and reaches forward into a distinct canine head.
    tapered_between("Neck", "head", (0, 0.28, 0.56), (0, 0.58, 0.77), 0.205, 0.15, FUR, 16)
    ellipsoid("Cheeks", "head", (0, 0.59, 0.755), (0.17, 0.18, 0.17), FUR, 20, 14)
    ellipsoid("Cranium", "head", (0, 0.66, 0.81), (0.155, 0.18, 0.145), FUR, 20, 14)
    # Long, narrowing muzzle with pale lower jaw and black nose at its tip.
    tapered_between("Muzzle", "head", (0, 0.70, 0.785), (0, 0.96, 0.72), 0.102, 0.052, LIGHT, 12)
    ellipsoid("Lower_Jaw", "head", (0, 0.82, 0.685), (0.075, 0.17, 0.043), DARK, 16, 10)
    ellipsoid("Nose", "head", (0, 0.985, 0.733), (0.061, 0.052, 0.045), BLACK, 12, 8)

    # Tall triangular ears, splayed slightly to either side.
    for side, label in ((1, "L"), (-1, "R")):
        tapered_between("Ear_" + label, "head", (side * 0.095, 0.62, 0.88),
                        (side * 0.145, 0.59, 1.075), 0.075, 0.004, DARK, 10)
        ellipsoid("EyeSocket_" + label, "head", (side * 0.139, 0.728, 0.812),
                  (0.025, 0.052, 0.039), DARK, 12, 8)
        ellipsoid("Eye_" + label, "head", (side * 0.157, 0.74, 0.818),
                  (0.016, 0.032, 0.026), AMBER, 12, 8)
        ellipsoid("Pupil_" + label, "head", (side * 0.169, 0.747, 0.818),
                  (0.009, 0.019, 0.020), BLACK, 10, 6)

    # Tail slopes down from the rump and tapers into a dark tip.
    tapered_between("Tail_Base", "tail", (0, -0.54, 0.57), (0, -0.76, 0.43), 0.12, 0.09, FUR, 14)
    tapered_between("Tail_Middle", "tail", (0, -0.73, 0.45), (0, -0.91, 0.32), 0.095, 0.065, LIGHT, 12)
    tapered_between("Tail_Tip", "tail", (0, -0.88, 0.34), (0, -1.03, 0.255), 0.067, 0.012, DARK, 10)

    # Each leg has an upper muscle, a narrow angled shin and a broad planted paw.
    for side, sx in ((1, 0.17), (-1, -0.17)):
        for front, y in ((True, 0.29), (False, -0.42)):
            suffix = ("F" if front else "B") + ("L" if side > 0 else "R")
            leg, shin, foot = "leg" + suffix, "shin" + suffix, "foot" + suffix
            if front:
                hip = (sx, y, 0.54)
                knee = (sx * 1.03, y + 0.005, 0.31)
                ankle = (sx * 1.04, y + 0.025, 0.12)
            else:
                hip = (sx, y, 0.52)
                knee = (sx * 1.08, y + 0.11, 0.30)
                ankle = (sx * 1.05, y + 0.035, 0.12)
            ellipsoid("UpperLeg_" + suffix, leg, hip, (0.13, 0.17 if front else 0.19, 0.20), FUR, 16, 12)
            tapered_between("Shin_" + suffix, shin, knee, ankle, 0.078, 0.052, FUR, 12)
            ellipsoid("Paw_" + suffix, foot, (sx * 1.04, y + 0.105, 0.075),
                      (0.092, 0.145, 0.068), FUR, 14, 10)
            # Toe ridges give the feet a paw silhouette at the gameplay camera distance.
            for toe in (-1, 0, 1):
                ellipsoid("Toe_%s_%d" % (suffix, toe), foot,
                          (sx * 1.04 + toe * 0.042, y + 0.205, 0.066),
                          (0.035, 0.055, 0.044), FUR, 10, 6)


def fuse_fur_forms():
    groups = {}
    for obj in list(bpy.context.scene.objects):
        if obj.type == "MESH" and obj.get("wolf_part"):
            key = (obj["wolf_part"], obj.data.materials[0].name)
            groups.setdefault(key, []).append(obj)

    for (part, _), objects in groups.items():
        if len(objects) < 2:
            continue
        bpy.ops.object.select_all(action="DESELECT")
        for obj in objects:
            obj.select_set(True)
        bpy.context.view_layer.objects.active = objects[0]
        bpy.ops.object.join()
        merged = bpy.context.object
        merged.name = "Wolf_" + part + "_Fur"
        remesh = merged.modifiers.new("Blend_Fur_Forms", "REMESH")
        remesh.mode = "VOXEL"
        remesh.voxel_size = 0.024
        remesh.use_smooth_shade = True
        bpy.context.view_layer.objects.active = merged
        bpy.ops.object.modifier_apply(modifier=remesh.name)
        for polygon in merged.data.polygons:
            polygon.use_smooth = True
        merged["wolf_part"] = part


def export_rig(records, out_path):
    vertex_parts = []
    for rec in records:
        part = rec["part"]
        if part not in PART_INDEX:
            raise ValueError("unassigned wolf rig part: " + part)
        vertex_parts.extend([PART_INDEX[part]] * len(rec["pos"]))
    pivots_bl = {
        "body": (0, 0.52, -0.05), "head": (0, 0.58, 0.68), "tail": (0, -0.54, 0.57),
        "legFL": (0.17, 0.29, 0.54), "shinFL": (0.17, 0.295, 0.31), "footFL": (0.17, 0.395, 0.075),
        "legFR": (-0.17, 0.29, 0.54), "shinFR": (-0.17, 0.295, 0.31), "footFR": (-0.17, 0.395, 0.075),
        "legBL": (0.17, -0.42, 0.52), "shinBL": (0.184, -0.31, 0.30), "footBL": (0.178, -0.315, 0.075),
        "legBR": (-0.17, -0.42, 0.52), "shinBR": (-0.184, -0.31, 0.30), "footBR": (-0.178, -0.315, 0.075),
    }
    parts = []
    for name, parent in PARTS:
        x, z, y = pivots_bl[name]
        parts.append({"name": name, "parent": parent, "pivot": [x, z, y]})
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump({"wolf": {"parts": parts, "vertexPart": vertex_parts}}, f, separators=(",", ":"))


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default="bpy_scene.npz")
    parser.add_argument("--blend", default="")
    parser.add_argument("--pak", default="")
    parser.add_argument("--asset-name", default="wolf")
    parser.add_argument("--rig", default="wolf_rig.json")
    args = parser.parse_args(argv)

    kit.reset_scene()
    create_materials()
    wolf()
    fuse_fur_forms()
    if args.blend:
        bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(args.blend))
        print("[wolf] Saved Blender file -> " + args.blend)

    records = kit.export_npz(args.out)
    if args.pak:
        kit.export_ashm_pak(args.pak, asset_name=args.asset_name, records=records)
    if args.rig:
        export_rig(records, args.rig)
        print("[wolf] Wrote rig manifest -> " + args.rig)


if __name__ == "__main__":
    main()
