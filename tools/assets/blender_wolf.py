#!/usr/bin/env python3
"""Model and export the faceted Ashfall wolf. Blender space: +Y forward, +Z up."""

import argparse
import json
import math
import os
import sys

import bpy
from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy_asset_kit as kit


PARTS = [("body", -1), ("head", 0), ("tail", 0)]
for side in ("FL", "FR", "BL", "BR"):
    i = len(PARTS)
    PARTS.extend((("leg" + side, 0), ("shin" + side, i), ("foot" + side, i + 1)))
PART_INDEX = {name: i for i, (name, _) in enumerate(PARTS)}

COAT = 0x898886
SADDLE = 0x6E706F
SHADOW = 0x71716E
SILVER = 0xAAA9A2
RUFF = 0xC5C2B7
CREAM = 0xD7D1C0
EAR = 0x827A72
NOSE = 0x393735
EYE = 0xC09958


def faceted(name, part, verts, faces, colors):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(verts, [], faces)
    mesh.update()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    obj["ash_rig_part"] = part
    obj["ash_face_tints"] = True
    slots = {}
    for face, tint in zip(mesh.polygons, colors):
        if tint not in slots:
            slots[tint] = len(slots)
            mat = kit.get_material("flat", tint_hex=tint, rough=0.94, outline=0.24)
            rgb = kit.srgb_hex(tint)
            rgba = tuple(c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4 for c in rgb) + (1.0,)
            mat.diffuse_color = rgba
            mat.node_tree.nodes.get("Principled BSDF").inputs["Base Color"].default_value = rgba
            mat.node_tree.nodes.get("Principled BSDF").inputs["Roughness"].default_value = 0.94
            mesh.materials.append(mat)
        face.material_index = slots[tint]
    return obj


def loft(name, part, stations, colors, sides=8, *, profile=False):
    """Build closed cross-sections: (center, half width, half depth/height)."""
    centers = [Vector(s[0]) for s in stations]
    verts, faces, tints = [], [], []
    for i, (c, (_, rx, rz)) in enumerate(zip(centers, stations)):
        tangent = (centers[min(i + 1, len(centers) - 1)] - centers[max(0, i - 1)]).normalized()
        if profile:  # vertical sections preserve the drawn side profile
            tangent = Vector((0, 1 if tangent.y > 0 else -1, 0))
        right = (Vector((1, 0, 0)) - tangent * tangent.x).normalized()
        cross = right.cross(tangent)
        for k in range(sides):
            a = (k + 0.5) * 2 * math.pi / sides
            verts.append(c + right * (rx * math.cos(a)) + cross * (rz * math.sin(a)))
    for i in range(len(stations) - 1):
        for k in range(sides):
            a, b = i * sides + k, i * sides + (k + 1) % sides
            faces.extend(((a, a + sides, b + sides), (a, b + sides, b)))
            tints.extend(colors(i, k))
    end = len(verts) - sides
    faces.extend((tuple(range(sides)), tuple(end + k for k in reversed(range(sides)))))
    tints.extend((colors(0, 0)[0], colors(len(stations) - 2, 0)[0]))
    return faceted(name, part, verts, faces, tints)


def profile(name, part, sections, colors, sides=8):
    return loft(name, part, [((0, y, (top + bottom) / 2), w, (top - bottom) / 2)
                              for y, top, bottom, w in sections], colors, sides, profile=True)


def tuft(name, part, root, tip, colors):
    # A broad face and two narrow return faces give each fur lock a deliberate fold.
    verts = [Vector(p) for p in (*root, tip)]
    faces = [(0, 1, 3), (1, 2, 3), (2, 0, 3), (0, 2, 1)]
    if (verts[1] - verts[0]).cross(verts[3] - verts[0]).dot(verts[2] - verts[0]) > 0:
        faces = [f[::-1] for f in faces]
    faceted(name, part, verts, faces, colors)


def solid(color):
    return lambda i, k: (color, color)


def build_wolf():
    def flank(i, k):
        if i >= 5:
            return (SILVER, RUFF) if k in (0, 3, 4, 7) else (SILVER, SILVER)
        if k in (1, 2):
            return SADDLE, COAT
        if k in (5, 6):
            return SHADOW, SHADOW
        return COAT, SILVER if (i, k) in ((2, 0), (2, 3), (4, 4), (4, 7)) else COAT

    profile("Ribs and neck", "body", [  # Y, crown, belly, half width
        (-0.61, 0.61, 0.48, 0.066), (-0.49, 0.69, 0.46, 0.115),
        (-0.32, 0.72, 0.47, 0.139), (-0.14, 0.71, 0.43, 0.150),
        (0.12, 0.79, 0.36, 0.161), (0.29, 0.86, 0.39, 0.155),
        (0.43, 0.94, 0.62, 0.122), (0.60, 0.99, 0.79, 0.076),
    ], flank)

    def mask(i, k):
        if i == 4:
            return NOSE, NOSE
        if k in (5, 6):
            return SHADOW, SILVER
        return (CREAM, RUFF) if i >= 2 else (SILVER, RUFF)

    profile("Skull and wedge muzzle", "head", [
        (0.41, 0.91, 0.78, 0.085), (0.55, 1.03, 0.77, 0.124),
        (0.68, 0.986, 0.815, 0.101), (0.78, 0.919, 0.824, 0.066),
        (0.96, 0.891, 0.837, 0.040), (0.99, 0.879, 0.847, 0.027),
    ], mask)

    for side, label in ((1, "L"), (-1, "R")):
        def mirrored(points):
            return [(side * x, y, z) for x, y, z in points]

        tuft("Ear " + label, "head", mirrored([
            (0.025, 0.603, 0.969), (0.119, 0.598, 0.956), (0.087, 0.479, 0.961),
        ]), (side * 0.119, 0.486, 1.144), (EAR, SILVER, SHADOW, SILVER))
        tuft("Eye " + label, "head", mirrored([
            (0.110, 0.613, 0.922), (0.103, 0.678, 0.928), (0.107, 0.664, 0.907),
        ]), (side * 0.119, 0.655, 0.919), (NOSE, EYE, NOSE, NOSE))
        for i, (root, tip) in enumerate((
            (((0.037, 0.50, 0.953), (0.129, 0.49, 0.899), (0.104, 0.38, 0.844)), (0.130, 0.24, 0.939)),
            (((0.095, 0.444, 0.879), (0.143, 0.37, 0.765), (0.124, 0.29, 0.702)), (0.156, 0.13, 0.837)),
            (((0.105, 0.414, 0.758), (0.134, 0.329, 0.621), (0.112, 0.269, 0.548)), (0.143, 0.177, 0.703)),
            (((0.081, 0.40, 0.673), (0.137, 0.298, 0.565), (0.084, 0.263, 0.527)), (0.116, 0.265, 0.420)),
        )):
            tuft(f"Ruff {label} {i + 1}", "body", mirrored(root), mirrored((tip,))[0],
                 (CREAM if i in (0, 3) else SILVER, RUFF, COAT, SILVER))

    profile("Swept tail", "tail", [
        (-0.47, 0.625, 0.52, 0.058), (-0.64, 0.56, 0.47, 0.060),
        (-0.82, 0.60, 0.48, 0.072), (-1.00, 0.78, 0.55, 0.083),
        (-1.13, 0.99, 0.72, 0.050), (-1.16, 1.08, 1.052, 0.004),
    ], lambda i, k: (SADDLE, SILVER if k in (4, 5, 6) else COAT), sides=6)

    pivots = {"body": (0, 0.0, 0.58), "head": (0, 0.53, 0.87), "tail": (0, -0.52, 0.57)}
    for label, (hip, knee, hock, ankle) in {
        "FL": ((0.102, 0.227, 0.665), (0.139, 0.307, 0.388), (0.121, 0.270, 0.144), (0.121, 0.293, 0.058)),
        "FR": ((-0.102, 0.227, 0.665), (-0.135, 0.181, 0.399), (-0.122, 0.092, 0.153), (-0.126, 0.066, 0.058)),
        "BL": ((0.094, -0.447, 0.626), (0.127, -0.306, 0.421), (0.136, -0.596, 0.211), (0.139, -0.582, 0.058)),
        "BR": ((-0.094, -0.447, 0.626), (-0.127, -0.253, 0.414), (-0.134, -0.423, 0.228), (-0.137, -0.402, 0.058)),
    }.items():
        hip, knee, hock, ankle = map(Vector, (hip, knee, hock, ankle))
        hind = label.startswith("B")
        leg, shin, foot = (p + label for p in ("leg", "shin", "foot"))
        pivots.update({leg: hip, shin: knee, foot: ankle})
        upper = (knee - hip).normalized()
        lower = (hock - knee).normalized()
        loft("Upper leg " + label, leg, [(hip - upper * 0.027, 0.045, 0.064),
             (hip.lerp(knee, 0.28), 0.065 if hind else 0.052, 0.113 if hind else 0.063),
             (knee, 0.035, 0.039), (knee + upper * 0.039, 0.022, 0.024)],
             lambda i, k: (COAT, SILVER if i == 0 and k in (0, 2, 3, 5) else COAT), sides=6)
        loft("Lower leg " + label, shin, [(knee - lower * 0.025, 0.025, 0.028),
             (knee + lower * 0.027, 0.033, 0.035), (hock, 0.022, 0.025),
             (ankle + Vector((0, 0, -0.018)), 0.015, 0.018)], solid(SHADOW), sides=6)
        x, y, _ = ankle
        loft("Paw " + label, foot, [((x, y - 0.038, 0.034), 0.024, 0.036),
             ((x, y + 0.017, 0.039), 0.042, 0.042),
             ((x, y + 0.081, 0.027), 0.032, 0.029)], solid(COAT), sides=8, profile=True)
    return pivots


def export_rig(records, pivots, asset_name, out_path):
    vertex_parts = [PART_INDEX[r["part"]] for r in records for _ in r["pos"]]
    if set(vertex_parts) != set(PART_INDEX.values()):
        raise ValueError("wolf mesh is missing rig parts")
    parts = []
    for name, parent in PARTS:
        x, y, z = pivots[name]
        parts.append(dict(name=name, parent=parent, pivot=[round(float(v), 5) for v in (x, z, y)]))
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump({asset_name: dict(parts=parts, vertexPart=vertex_parts)}, f, separators=(",", ":"))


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
    pivots = build_wolf()
    if args.blend:
        bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(args.blend))
    records = kit.export_npz(args.out)
    if args.pak:
        kit.export_ashm_pak(args.pak, asset_name=args.asset_name, records=records)
    if args.rig:
        export_rig(records, pivots, args.asset_name, args.rig)


if __name__ == "__main__":
    main()
