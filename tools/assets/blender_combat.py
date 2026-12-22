#!/usr/bin/env python3
"""Blender authoring scene for the baked combat clips — runs INSIDE Blender, in CI only
(BLENDER_CI_RENDERING.md: never run Blender locally). Builds an armature whose bones sit at
the rig pivots (tools/assets/rig.py contract), keys the baked clip frame by frame as
quaternion pose keys (linear, 60 fps, exact replay of combat_clips.txt), and keys a blade
object onto the baked capsule so the swing can be scrubbed in the Blender GUI.

Pure stdlib: Blender's bundled python has no numpy/pip. Data comes from the plain-text twin
combat_clips.txt that tools/assets/combat_anim.py writes next to the npz.

    blender -b --factory-startup --python-exit-code 1 -P tools/assets/blender_combat.py -- \
        --blend out/combat_light.blend
"""
import argparse
import json
import os
import sys

import bpy
from mathutils import Matrix, Vector

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))

# character space (+Z forward, +X left, +Y up) -> blender (+Y forward, -X right, +Z up):
# swap y and z. Rotations conjugate by the same permutation (a reflection flips the rotation
# sense, which the conjugation performs automatically).
P = Matrix(((1, 0, 0, 0), (0, 0, 1, 0), (0, 1, 0, 0), (0, 0, 0, 1)))

# (name, parent) — mirrors rig.PARTS' humanoid 15; inlined so Blender needs no numpy via rig.py
PARTS = [("hips", None), ("torso", "hips"), ("head", "torso"),
         ("upperarm_L", "torso"), ("forearm_L", "upperarm_L"), ("hand_L", "forearm_L"),
         ("upperarm_R", "torso"), ("forearm_R", "upperarm_R"), ("hand_R", "forearm_R"),
         ("thigh_L", "hips"), ("shin_L", "thigh_L"), ("foot_L", "shin_L"),
         ("thigh_R", "hips"), ("shin_R", "thigh_R"), ("foot_R", "shin_R")]


def to_bl(v):
    return Vector((v[0], v[2], v[1]))


def load_clips(path):
    """-> frames: [{name: (R 3x3 rows, character space), root, base, tip}]
    Reads the light clip only; an N_HEAVY block (if present) stops the read."""
    frames = []
    cur = {}
    with open(path) as fh:
        for line in fh:
            t = line.split()
            if not t:
                continue
            if t[0] == "N_HEAVY":
                break
            if t[0] == "N":
                pass  # frame count implied by the B lines
            elif t[0] == "R":
                cur = {"root": [float(x) for x in t[1:4]]}
            elif t[0] == "S":
                v = [float(x) for x in t[2:11]]
                cur[t[1]] = (v[0:3], v[3:6], v[6:9])  # three ROWS (mathutils takes rows)
            elif t[0] == "B":
                cur["base"], cur["tip"] = [float(x) for x in t[1:4]], [float(x) for x in t[4:7]]
                frames.append(cur)
                cur = {}
    return frames


def avg_pivots():
    with open(os.path.join(ROOT, "app/src/main/assets/rig.json")) as fh:
        data = json.load(fh)
    names = [n for n, _ in PARTS]
    acc = {n: [] for n in names}
    for entry in data.values():
        d = {p["name"]: p["pivot"] for p in entry["parts"]}
        if all(n in d for n in names):
            for n in names:
                acc[n].append([float(x) for x in d[n]])
    return {n: Vector([sum(c[i] for c in v) / len(v) for i in range(3)]) for n, v in acc.items()}


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument("--blend", default="combat_light.blend")
    ap.add_argument("--clips", default=os.path.join(HERE, "combat_clips.txt"))
    args = ap.parse_args(argv)

    frames = load_clips(args.clips)
    pivots = avg_pivots()

    # ---------------------------------------------------------------- armature
    arm_data = bpy.data.armatures.new("combat_rig")
    arm_obj = bpy.data.objects.new("combat_rig", arm_data)
    bpy.context.collection.objects.link(arm_obj)
    bpy.context.view_layer.objects.active = arm_obj
    bpy.ops.object.mode_set(mode="EDIT")
    bones = {}
    for name, parent in PARTS:
        b = arm_data.edit_bones.new(name)
        head = to_bl(pivots[name])
        b.head = head
        b.tail = head + Vector((0, 0.12, 0))  # straight up: rest frame stays world-aligned
        if parent in bones:
            b.parent = bones[parent]
            b.use_connect = False
        bones[name] = b
    bpy.ops.object.mode_set(mode="OBJECT")

    # ---------------------------------------------------------------- pose keys
    for fi, frame in enumerate(frames):
        for name, _ in PARTS:
            if name not in frame:
                continue
            pb = arm_obj.pose.bones[name]
            pv = to_bl(pivots[name])
            r = Matrix((frame[name][0], frame[name][1], frame[name][2])).to_4x4()
            r_bl = P @ r @ P  # blender space (conjugated)
            pb.matrix = Matrix.Translation(pv) @ r_bl @ Matrix.Translation(-pv)
            pb.keyframe_insert("rotation_quaternion", frame=fi + 1)
            pb.keyframe_insert("location", frame=fi + 1)
        bpy.context.view_layer.update()

    # ---------------------------------------------------------------- blade
    import math
    mesh = bpy.data.meshes.new("blade")
    L, r = 1.06, .035
    ring = [(math.cos(2 * math.pi * i / 8) * r, math.sin(2 * math.pi * i / 8) * r) for i in range(8)]
    verts = [(-0.086, 0, 0)] + [(x, y, 0) for x, y in ring] + \
            [(-0.086, L, 0)] + [(x, y, L) for x, y in ring]
    faces = [[0, 1 + i, 1 + (i + 1) % 8] for i in range(8)]
    faces += [[9, 10 + (i + 1) % 8, 10 + i] for i in range(8)]
    faces += [[1 + i, 1 + (i + 1) % 8, 10 + (i + 1) % 8, 10 + i] for i in range(8)]
    mesh.from_pydata([tuple(v) for v in verts], [], faces)
    blade = bpy.data.objects.new("blade", mesh)
    bpy.context.collection.objects.link(blade)

    for fi, frame in enumerate(frames):
        b = to_bl(frame["base"])
        t = to_bl(frame["tip"])
        d = t - b
        q = Vector((0, 0, 1)).rotation_difference(d.normalized() if d.length > 1e-5 else Vector((0, 0, 1)))
        blade.matrix_world = Matrix.Translation(b) @ q.to_matrix().to_4x4() @ \
            Matrix.Diagonal((1, 1, max(d.length, 1e-5), 1))
        blade.keyframe_insert("location", frame=fi + 1)
        blade.keyframe_insert("rotation_quaternion", frame=fi + 1)
        blade.keyframe_insert("scale", frame=fi + 1)

    # a ground reference so the root motion reads
    bpy.ops.mesh.primitive_plane_add(size=6, location=(0, 0, 0))
    sun = bpy.data.lights.new("sun", 'SUN')
    sun.energy = 4
    sun_obj = bpy.data.objects.new("sun", sun)
    sun_obj.rotation_euler = (0.9, 0.2, 0.6)
    bpy.context.collection.objects.link(sun_obj)

    os.makedirs(os.path.dirname(os.path.abspath(args.blend)) or ".", exist_ok=True)
    bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(args.blend))
    print("wrote", args.blend)


if __name__ == "__main__":
    main()
