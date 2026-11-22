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


def sculpted_profile(name, part, sections, colors):
    """Stitch half-sections from belly to crown, mirroring the facet diagonals."""
    width = len(sections[0])
    stride = 2 * (width - 1)
    verts = []
    for section in sections:
        verts.extend(section)
        verts.extend((-x, y, z) for x, y, z in reversed(section[1:-1]))

    faces, tints = [], []
    for i in range(len(sections) - 1):
        for k, (first, second) in enumerate(colors[i]):
            for mirror in (False, True):
                a, b = ((-k) % stride, (-k - 1) % stride) if mirror else (k, k + 1)
                a, b = a + i * stride, b + i * stride
                pair = ((a, a + stride, b + stride), (a, b + stride, b))
                faces.extend(f[::-1] if mirror else f for f in pair)
                tints.extend((first, second))
    end = len(verts) - stride
    faces.extend((tuple(range(stride)), tuple(end + k for k in reversed(range(stride)))))
    tints.extend((colors[0][0][0], colors[-1][0][0]))
    return faceted(name, part, verts, faces, tints)


def tuft(name, part, root, tip, colors):
    verts = [Vector(p) for p in (*root, tip)]
    faces = [(0, 1, 3), (1, 2, 3), (2, 0, 3), (0, 2, 1)]
    if (verts[1] - verts[0]).cross(verts[3] - verts[0]).dot(verts[2] - verts[0]) > 0:
        faces = [f[::-1] for f in faces]
    faceted(name, part, verts, faces, colors)


def solid(color):
    return lambda i, k: (color, color)


def build_wolf():
    # The coat is the outer surface of the torso. Pull the upper folds back toward
    # the spine and keep the chest low and forward to avoid a collar of spikes.
    sculpted_profile("Ribs, chest and swept ruff", "body", [
        ((0, -.61, .49), (.046, -.61, .509), (.069, -.61, .553), (.062, -.61, .589), (.040, -.61, .608), (0, -.61, .620)),
        ((0, -.45, .458), (.099, -.49, .493), (.141, -.468, .554), (.125, -.437, .631), (.084, -.412, .685), (0, -.430, .701)),
        ((0, -.23, .502), (.086, -.24, .527), (.126, -.265, .587), (.113, -.285, .646), (.072, -.286, .691), (0, -.285, .713)),
        ((0, .010, .402), (.110, -.043, .454), (.170, -.068, .553), (.162, -.090, .659), (.108, -.110, .711), (0, -.117, .740)),
        ((0, .237, .357), (.121, .171, .406), (.187, .159, .535), (.187, .081, .657), (.124, .077, .741), (0, .097, .784)),
        # Recessed returns and rearward points make two fur folds in the same surface.
        ((0, .374, .416), (.135, .247, .444), (.217, .113, .550), (.217, .048, .709), (.143, .048, .782), (0, .090, .826)),
        ((0, .450, .499), (.122, .331, .496), (.173, .235, .611), (.161, .212, .712), (.109, .249, .797), (0, .249, .845)),
        ((0, .528, .608), (.128, .386, .589), (.201, .236, .708), (.189, .157, .821), (.129, .194, .872), (0, .210, .923)),
        ((0, .594, .738), (.108, .485, .722), (.151, .392, .792), (.140, .357, .879), (.093, .387, .938), (0, .379, .973)),
        ((0, .626, .794), (.068, .626, .811), (.099, .626, .848), (.089, .626, .907), (.058, .626, .951), (0, .626, .967)),
    ], [
        ((SHADOW, SHADOW), (COAT, SHADOW), (SADDLE, COAT), (SADDLE, COAT), (SADDLE, SADDLE)),
        ((SHADOW, SHADOW), (COAT, SHADOW), (COAT, SADDLE), (SADDLE, COAT), (COAT, SADDLE)),
        ((SHADOW, SHADOW), (COAT, SHADOW), (COAT, COAT), (SADDLE, COAT), (SADDLE, SADDLE)),
        ((SHADOW, SHADOW), (COAT, SHADOW), (COAT, COAT), (SADDLE, COAT), (COAT, SADDLE)),
        ((SILVER, SHADOW), (SILVER, COAT), (RUFF, COAT), (RUFF, SILVER), (SILVER, COAT)),
        ((SILVER, COAT), (COAT, SHADOW), (COAT, SADDLE), (COAT, SHADOW), (COAT, SADDLE)),
        ((SILVER, RUFF), (RUFF, SILVER), (RUFF, SILVER), (CREAM, SILVER), (RUFF, SILVER)),
        ((RUFF, SILVER), (SILVER, RUFF), (SILVER, COAT), (COAT, SHADOW), (SILVER, COAT)),
        ((RUFF, CREAM), (RUFF, SILVER), (SILVER, RUFF), (SILVER, RUFF), (RUFF, RUFF)),
    ])

    skull = [
        ((0, .428, .812), (.073, .428, .826), (.111, .428, .856), (.111, .428, .902), (.073, .428, .957), (0, .428, .979)),
        ((0, .547, .777), (.109, .475, .794), (.169, .456, .846), (.147, .501, .932), (.093, .520, 1.001), (0, .541, 1.031)),
        ((0, .642, .801), (.093, .619, .816), (.144, .586, .853), (.131, .597, .946), (.091, .609, .989), (0, .624, 1.018)),
        ((0, .749, .830), (.064, .731, .835), (.086, .716, .857), (.078, .736, .922), (.052, .714, .954), (0, .705, .968)),
        ((0, .865, .850), (.042, .859, .851), (.052, .860, .869), (.049, .862, .903), (.035, .862, .918), (0, .863, .926)),
        ((0, .894, .856), (.030, .894, .859), (.039, .894, .873), (.035, .894, .893), (.025, .894, .906), (0, .894, .911)),
    ]
    sculpted_profile("Skull, cheek folds and muzzle", "head", skull, [
        ((RUFF, SILVER), (RUFF, SILVER), (SILVER, SHADOW), (SILVER, COAT), (COAT, SILVER)),
        ((RUFF, CREAM), (CREAM, RUFF), (RUFF, SILVER), (SILVER, COAT), (COAT, SILVER)),
        ((RUFF, RUFF), (SHADOW, SHADOW), (RUFF, SILVER), (SILVER, RUFF), (RUFF, SILVER)),
        ((RUFF, RUFF), (SHADOW, SHADOW), (RUFF, CREAM), (SILVER, RUFF), (RUFF, RUFF)),
        ((NOSE, NOSE),) * 5,
    ])

    for side, label in ((1, "L"), (-1, "R")):
        def mirrored(points):
            return [(side * x, y, z) for x, y, z in points]

        tuft("Ear " + label, "head", mirrored([
            (0.042, 0.605, 0.985), (0.117, 0.592, 0.955), (0.079, 0.478, 0.969),
        ]), (side * 0.104, 0.507, 1.143), (EAR, SILVER, SHADOW, SILVER))

        # Seat the dark eye and amber iris on the upper cheek triangle.
        cheek, brow, bridge = map(Vector, (skull[2][2], skull[2][3], skull[3][3]))
        normal = (bridge - cheek).cross(brow - cheek).normalized()

        def eye_point(t, depth, offset):
            return brow.lerp(bridge, t).lerp(cheek, depth) + normal * offset

        eye = [eye_point(.19, .15, .001), eye_point(.73, .19, .001), eye_point(.42, .38, .001),
               eye_point(.61, .20, .002), eye_point(.43, .20, .002), eye_point(.42, .32, .002)]
        faces = [(0, 2, 1), (3, 4, 5)]
        faceted("Eye " + label, "head", mirrored(eye),
                [f[::-1] for f in faces] if side < 0 else faces, (NOSE, EYE))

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
        # Overlap the rigid rig parts at the knee and inside the paw so the
        # silhouette stays full at the joints without changing their pivots.
        loft("Upper leg " + label, leg, [(hip - upper * 0.027, 0.053, 0.071),
             (hip.lerp(knee, 0.28), 0.070 if hind else 0.074, 0.113 if hind else 0.089),
             (hip.lerp(knee, 0.73), 0.061, 0.086 if hind else 0.070),
             (knee, 0.051 if hind else 0.054, 0.057 if hind else 0.059),
             (knee + upper * 0.036, 0.036, 0.040)],
             lambda i, k: (COAT, SILVER if hind and i == 0 and k in (0, 2, 3, 5) else COAT), sides=6)
        loft("Lower leg " + label, shin, [(knee - lower * 0.037, 0.036, 0.040),
             (knee, 0.048 if hind else 0.051, 0.050 if hind else 0.056),
             (knee.lerp(hock, 0.37), 0.047 if hind else 0.048, 0.053 if hind else 0.052),
             (hock, 0.035 if hind else 0.039, 0.039 if hind else 0.043),
             (ankle + Vector((0, 0, -0.013)), 0.031 if hind else 0.033, 0.035 if hind else 0.037)],
             lambda i, k: (SHADOW, SHADOW) if k in (3, 4) else (COAT, COAT), sides=6)
        x, y, _ = ankle
        loft("Paw " + label, foot, [((x, y - 0.053, 0.034), 0.034, 0.036),
             ((x, y + 0.002, 0.043), 0.048, 0.046),
             ((x, y + 0.065, 0.031), 0.045, 0.033),
             ((x, y + 0.087, 0.025), 0.034, 0.026)], solid(COAT), sides=8, profile=True)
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
