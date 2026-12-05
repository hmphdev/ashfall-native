#!/usr/bin/env python3
"""Blender authoring scene for the baked combat clips — runs INSIDE Blender, in CI only
(BLENDER_CI_RENDERING.md: never run Blender locally). Builds an armature whose bones sit at
the rig pivots (tools/assets/rig.py contract), keys the baked clip frame by frame as
quaternion pose keys (linear, 60 fps, exact replay of combat_clips.npz), and parents a blade
object to the baked capsule so the swing can be scrubbed in the Blender GUI.

    blender -b --factory-startup --python-exit-code 1 -P tools/assets/blender_combat.py -- \
        --blend out/combat_light.blend
"""
import argparse
import os
import sys

import numpy as np
import bpy
from mathutils import Matrix, Vector

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import rig  # noqa: E402

# engine/character space (+Z forward, +X left, +Y up) -> blender (+Y forward, -X sword side
# right, +Z up): swap y and z. Rotations conjugate by the same permutation (a reflection flips
# the rotation sense, which the conjugation below performs automatically).
P = Matrix(((1, 0, 0, 0), (0, 0, 1, 0), (0, 1, 0, 0), (0, 0, 0, 1)))


def to_bl(v):
    return Vector((v[0], v[2], v[1]))


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument("--blend", default="combat_light.blend")
    args = ap.parse_args(argv)

    data = np.load(os.path.join(HERE, "combat_clips.npz"))
    R, root, base, tip = data["R"], data["root"], data["base"], data["tip"]
    slots = [str(s) for s in data["slots"]]
    frames = len(R)
    pivots = {name: Vector(pv) for name, pv in zip(slots, data["pivots"])}

    # ---------------------------------------------------------------- armature
    arm_data = bpy.data.armatures.new("combat_rig")
    arm_obj = bpy.data.objects.new("combat_rig", arm_data)
    bpy.context.collection.objects.link(arm_obj)
    bpy.context.view_layer.objects.active = arm_obj
    bpy.ops.object.mode_set(mode="EDIT")
    bones = {}
    for name, parent, _ in rig.PARTS:
        if name not in pivots:
            continue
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
    scene = bpy.context.scene
    scene.render.fps = 60
    for fi in range(frames):
        for si, name in enumerate(slots):
            if name not in bones:
                continue
            pb = arm_obj.pose.bones[name]
            pv = to_bl(pivots[name])
            r = Matrix(R[fi, si].tolist()).to_4x4()  # character space
            r_bl = P @ r @ P                          # blender space (conjugated)
            pb.matrix = Matrix.Translation(pv) @ r_bl @ Matrix.Translation(-pv)
            pb.keyframe_insert("rotation_quaternion", frame=fi + 1)
            pb.keyframe_insert("location", frame=fi + 1)
        bpy.context.view_layer.update()

    # ---------------------------------------------------------------- blade
    mesh = bpy.data.meshes.new("blade")
    L, r = 1.06, .035
    ring = [(np.cos(a) * r, np.sin(a) * r, 0) for a in np.linspace(0, 2 * np.pi, 9)][:8]
    verts = [(-0.086, 0, 0)] + [(x, y, 0) for x, y in ring] + \
            [(-0.086, L, 0)] + [(x, y, L) for x, y in ring]
    faces = [[0, 1 + i, 1 + (i + 1) % 8] for i in range(8)]
    faces += [[9, 10 + (i + 1) % 8, 10 + i] for i in range(8)]
    faces += [[1 + i, 1 + (i + 1) % 8, 10 + (i + 1) % 8, 10 + i] for i in range(8)]
    mesh.from_pydata([tuple(v) for v in verts], [], faces)
    blade = bpy.data.objects.new("blade", mesh)
    bpy.context.collection.objects.link(blade)

    def align_z(d):
        d = d.normalized()
        q = Vector((0, 0, 1)).rotation_difference(d)
        return q.to_matrix().to_4x4()

    for fi in range(frames):
        b = to_bl(base[fi])
        t = to_bl(tip[fi])
        d = t - b
        blade.matrix_world = Matrix.Translation(b) @ align_z(d) @ Matrix.Diagonal((1, 1, max(d.length, 1e-5), 1))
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
