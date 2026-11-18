#!/usr/bin/env python3
"""Build an original stylized timber wolf in Blender and export Ashfall assets."""

import argparse
import json
import math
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


def ellipsoid(name, part, loc, scale, mat, segments=12, rings=8):
    bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=2, radius=1.0, location=loc)
    obj = bpy.context.object
    obj.name = name
    obj.scale = scale
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    for poly in obj.data.polygons:
        poly.use_smooth = False
    obj.data.materials.append(mat)
    obj["wolf_part"] = part
    return obj


def loft_mesh(name, part, stations, mat, sides=8):
    verts, faces = [], []
    for y, z, rx, rz in stations:
        for k in range(sides):
            angle = 2.0 * math.pi * k / sides + math.pi / sides
            verts.append((rx * math.cos(angle), y, z + rz * math.sin(angle)))
    for row in range(len(stations) - 1):
        for k in range(sides):
            a = row * sides + k
            b = row * sides + (k + 1) % sides
            faces.append((a, a + sides, b + sides, b))
    faces.extend([tuple(range(sides)),
                  tuple(reversed(tuple((len(stations) - 1) * sides + k for k in range(sides))))])
    mesh = bpy.data.meshes.new(name + "_Mesh")
    mesh.from_pydata(verts, [], faces)
    mesh.update()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    obj.data.materials.append(mat)
    obj["wolf_part"] = part
    return obj


def torso_mesh():
    stations = [(-0.66, 0.49, 0.035, 0.055), (-0.56, 0.51, 0.105, 0.13),
                (-0.40, 0.54, 0.15, 0.17), (-0.20, 0.53, 0.135, 0.15),
                (0.02, 0.54, 0.14, 0.16), (0.20, 0.59, 0.16, 0.20),
                (0.36, 0.63, 0.12, 0.16), (0.43, 0.65, 0.055, 0.09)]
    return loft_mesh("Wolf_Torso", "body", stations, FUR, sides=6)


def head_mesh():
    stations = [(0.48, 0.77, 0.115, 0.11), (0.58, 0.81, 0.14, 0.15),
                (0.72, 0.82, 0.12, 0.12), (0.83, 0.79, 0.075, 0.075)]
    return loft_mesh("Wolf_Head", "head", stations, FUR, sides=6)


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
    torso_mesh()

    # Neck rises from the shoulders and reaches forward into a distinct canine head.
    tapered_between("Neck", "body", (0, 0.24, 0.58), (0, 0.56, 0.77), 0.19, 0.13, FUR, 8)
    head_mesh()
    # A long wedge muzzle sits into the sloping brow instead of reading as a separate tube.
    tapered_between("Muzzle", "head", (0, 0.75, 0.785), (0, 1.00, 0.75), 0.078, 0.034, LIGHT, 8)
    ellipsoid("Lower_Jaw", "head", (0, 0.88, 0.728), (0.052, 0.13, 0.026), DARK, 8, 5)
    ellipsoid("Nose", "head", (0, 1.015, 0.754), (0.043, 0.038, 0.032), BLACK, 8, 5)

    # Tall triangular ears, splayed slightly to either side.
    for side, label in ((1, "L"), (-1, "R")):
        tapered_between("Ear_" + label, "head", (side * 0.085, 0.61, 0.89),
                        (side * 0.12, 0.57, 1.07), 0.052, 0.002, DARK, 6)
        ellipsoid("EyeSocket_" + label, "head", (side * 0.112, 0.70, 0.824),
                  (0.018, 0.035, 0.027), DARK, 8, 5)
        ellipsoid("Eye_" + label, "head", (side * 0.126, 0.71, 0.827),
                  (0.011, 0.022, 0.017), AMBER, 8, 5)
        ellipsoid("Pupil_" + label, "head", (side * 0.134, 0.716, 0.827),
                  (0.006, 0.013, 0.014), BLACK, 8, 5)

    # Lifted tail, swept from the rump into a fine tip in one continuous faceted surface.
    tail = loft_mesh("Wolf_Tail", "tail", [
        (-0.48, 0.57, 0.085, 0.085), (-0.66, 0.50, 0.075, 0.075),
        (-0.83, 0.56, 0.060, 0.060), (-0.98, 0.72, 0.042, 0.042),
        (-1.11, 0.88, 0.004, 0.004)], FUR, sides=6)

    # Each leg has an upper muscle, a narrow angled shin and a broad planted paw.
    for side, sx in ((1, 0.17), (-1, -0.17)):
        for front, y in ((True, 0.29), (False, -0.42)):
            suffix = ("F" if front else "B") + ("L" if side > 0 else "R")
            leg, shin, foot = "leg" + suffix, "shin" + suffix, "foot" + suffix
            stride = 0.16 if side > 0 else -0.16
            if front:
                hip = (sx * 0.62, y - 0.015, 0.49)
                knee = (sx * 0.88, y + stride, 0.31)
                ankle = (sx * 0.90, y + stride * 1.35, 0.08)
            else:
                hip = (sx * 0.62, y + 0.015, 0.47)
                knee = (sx * 0.90, y - stride * 0.7, 0.28)
                ankle = (sx * 0.92, y - stride * 1.2, 0.08)
            # The outer upper-leg mesh bridges the joint for a continuous idle silhouette.
            tapered_between("UpperLeg_" + suffix, leg, hip, ankle,
                            0.12 if not front else 0.095, 0.038, FUR, 6)
            # Keep the shin part within the outer leg volume so the rig joint has no visible rest seam.
            tapered_between("Shin_" + suffix, shin, knee, ankle, 0.032, 0.024, DARK, 6)
            foot_y = ankle[1] + 0.075
            ellipsoid("Paw_" + suffix, foot, (ankle[0], foot_y, 0.07),
                      (0.065, 0.12, 0.055), FUR, 8, 5)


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
