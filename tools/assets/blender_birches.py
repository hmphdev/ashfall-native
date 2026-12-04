#!/usr/bin/env python3
"""Build an original stylized birch set in Blender (GitHub Actions only).

Exports an editable grove, individual origin-centered GLBs, a multi-mesh ASHM
pak, and the laid-out grove for Ashfall's GLSL showcase renderer. Everything is
colored with ordinary materials; there are no external textures to ship.
"""

import argparse
import math
import random
import sys
from pathlib import Path

import bmesh
import bpy
import numpy as np
from mathutils import Vector

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bpy_asset_kit as kit
import common


UP = Vector((0, 0, 1))
GOLDEN_ANGLE = math.pi * (3 - math.sqrt(5))
PALETTE = {
    "Paper bark": 0xFFF4E4, "Cool bark": 0xE2DDCB, "Root bark": 0x796B61,
    "Charcoal scar": 0x403337, "Weathered scar": 0xA49686,
    "Leaf shadow": 0x5A9958, "Leaf jade": 0x79B65D, "Leaf spring": 0x98C963,
    "Leaf lime": 0xBBD96B, "Leaf sun": 0xD3E27E,
}
LEAF_TONES = ("Leaf shadow", "Leaf jade", "Leaf spring", "Leaf lime", "Leaf sun")
# (mesh id, seed, trunk height, girth, width, horizontal display position)
VARIANTS = (
    ("fork", 27, 6.7, 0.24, 2.17, -4.85),
    ("spire", 51, 8.6, 0.22, 1.68, 0.4),
    ("clump", 86, 4.25, 0.138, 1.16, 4.30),
)


def radial(angle):
    return Vector((math.cos(angle), math.sin(angle), 0))


def taper(radius, count, tip=0.006):
    return [tip + radius * (1 - i / (count - 1)) ** 1.23 for i in range(count)]


def along(points, t):
    k = t * (len(points) - 1)
    i = min(int(k), len(points) - 2)
    return points[i].lerp(points[i + 1], k - i)


def bend(start, reach, rise, direction, bow, count=5):
    side = UP.cross(direction)
    return [start + direction * (reach * t) + side * (bow * math.sin(t * math.pi))
            + UP * (rise * (0.68 * t + 0.32 * t * t))
            for t in (i / (count - 1) for i in range(count))]


def clip_polygon(points, distance):
    """Keep the portion of a polygon on the positive side of a line."""
    result = []
    for a, b in zip(points[-1:] + points[:-1], points):
        da, db = distance(a), distance(b)
        if da * db < 0:
            t = da / (da - db)
            result.append((a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t))
        if db >= 0:
            result.append(b)
    return result


class Birch:
    def __init__(self, seed, height):
        self.rng = random.Random(seed)
        self.foliage_rng = random.Random(seed * 103 + 53)
        self.height = height
        self.bark = bmesh.new()
        self.bark.faces.layers.int.new("tone")
        self.scars = {}
        self.leaves = {}

    def scar(self, panel, out, u, v, width, thickness, tone):
        """A jagged lenticel in panel UV space, conformed to the bark triangles."""
        profile = [(u - width, v), (u - width * 0.62, v - thickness * 0.38),
                   (u + width * 0.22, v - thickness), (u + width, v - thickness * 0.25),
                   (u + width * 0.71, v + thickness * 0.48), (u - width * 0.30, v + thickness)]
        # The long scars can cross the corner between neighboring trunk facets.
        for shift, side in ((0, 1), (1, -1)):
            profile = clip_polygon(profile, lambda p: side * (p[0] - shift))
        if len(profile) < 3:
            return
        if tone not in self.scars:
            self.scars[tone] = bmesh.new()
        bm = self.scars[tone]
        a, b, c, d = panel
        for side in (1, -1):
            poly = clip_polygon(profile, lambda p: side * (p[0] - p[1]))
            if len(poly) < 3:
                continue
            points = []
            for x, y in poly:
                p = (a * (1 - x) + b * (x - y) + c * y if side == 1
                     else a * (1 - y) + c * x + d * (y - x))
                points.append(p + out * 0.0025)
            # Grazing a panel edge can leave an effectively zero-area sliver.
            p = points[0]
            for q, r in zip(points[1:], points[2:]):
                if (q - p).cross(r - p).length > 1e-7:
                    bm.faces.new([bm.verts.new(v) for v in (p, q, r)])

    def tube(self, points, radii, sides, scars=0.0, roots=False):
        rng = self.rng
        layer = self.bark.faces.layers.int["tone"]
        rings = []
        phase = rng.uniform(0, math.tau)
        for i, (p, r) in enumerate(zip(points, radii)):
            tangent = (points[min(i + 1, len(points) - 1)] - points[max(i - 1, 0)]).normalized()
            ref = Vector((1, 0, 0)) if i == 0 else x
            x = (ref - tangent * ref.dot(tangent)).normalized()
            if not x.length:
                x = Vector((0, 1, 0)).cross(tangent).normalized()
            y = tangent.cross(x)
            rings.append([self.bark.verts.new(p + (x * math.cos(a) + y * math.sin(a)) * r)
                          for a in (phase + k * math.tau / sides for k in range(sides))])

        pale_columns = [rng.random() > 0.17 for _ in range(sides)]
        for i in range(len(points) - 1):
            panels = []
            for j in range(sides):
                k = (j + 1) % sides
                a, b, c, d = rings[i][j], rings[i][k], rings[i + 1][k], rings[i + 1][j]
                tone = 2 if roots or points[i + 1].z < 0.20 else (0 if pale_columns[j] else 1)
                for corners in ((a, b, c), (a, c, d)):
                    face = self.bark.faces.new(corners)
                    face[layer] = tone
                    face.smooth = True
                panels.append([v.co for v in (a, b, c, d)])
            if not scars or points[i + 1].z < 0.20:
                continue
            for j in range(sides):
                if rng.random() >= scars:
                    continue
                u, v = rng.random(), rng.uniform(0.12, 0.88)
                eye = rng.random() < 0.15
                width = rng.uniform(0.48, 0.84) if eye else rng.uniform(0.21, 0.55)
                thickness = rng.uniform(0.027, 0.057) if eye else rng.uniform(0.008, 0.024)
                tone = "Charcoal scar" if eye or rng.random() < 0.59 else "Weathered scar"
                for step in range(math.floor(u - width), math.floor(u + width) + 1):
                    panel = panels[(j + step) % sides]
                    a, b, c, _ = panel
                    out = (b - a).cross(c - a).normalized()
                    self.scar(panel, out, u - step, v, width, thickness, tone)
        self.bark.faces.new(list(reversed(rings[0])))[layer] = 2
        self.bark.faces.new(rings[-1])[layer] = 1

    def blade(self, center, heading, pitch, bank, size, tone):
        """Pointed birch leaf: broad shoulders, a shallow crease, and an opaque back."""
        label = LEAF_TONES[tone]
        if label not in self.leaves:
            self.leaves[label] = bmesh.new()
        bm = self.leaves[label]
        tip = (heading + UP * pitch).normalized()
        side = (heading.cross(UP) + UP * bank).normalized()
        side = (side - tip * side.dot(tip)).normalized()
        normal = side.cross(tip)
        p = center - tip * (size * 0.40)
        rim = [bm.verts.new(p + size * (tip * u + side * v)) for u, v in (
            (0, 0), (0.27, 0.32), (0.61, 0.28), (1, 0), (0.62, -0.28), (0.27, -0.32))]
        ridge = bm.verts.new(p + size * (tip * 0.45 + normal * 0.065))
        for a, b in zip(rim, rim[1:] + rim[:1]):
            bm.faces.new((a, b, ridge))
        bm.faces.new(list(reversed(rim)))

    def spray(self, center, direction, size, density=1.0):
        """Five offset swirls of folded leaves; no solid blobs under the canopy."""
        rng = self.foliage_rng
        across = UP.cross(direction)
        # Each spray fans out from the branch with smaller turned-down leaves on its rim.
        for frond in range(5):
            angle = (frond - 2) * 0.79 + rng.uniform(-0.17, 0.17)
            flow = direction * math.cos(angle) + across * math.sin(angle)
            side = UP.cross(flow)
            anchor = center - direction * (size * 0.33) + flow * (size * 0.46)
            count = max(6, round(14 * density))
            phase = rng.uniform(0, math.tau)
            for i in range(count):
                u = (i + 0.5) / count
                a = i * GOLDEN_ANGLE + phase
                x, y = math.cos(a) * math.sqrt(u), math.sin(a) * math.sqrt(u)
                z = rng.uniform(-0.65, 0.70) * (1 - 0.31 * u)
                p = anchor + size * (flow * (0.72 * x) + side * (0.47 * y)
                                     + UP * (0.83 * z - 0.21 * x))
                bearing = angle + rng.uniform(-1.25, 1.25) + 0.39 * y
                heading = direction * math.cos(bearing) + across * math.sin(bearing)
                high = max(0.0, min(1.0, p.z / self.height))
                light = 0.37 + 0.87 * high + 1.67 * z + 0.56 * u + rng.uniform(-0.37, 0.37)
                tone = max(0, min(4, round(light * 1.55)))
                self.blade(p, heading, rng.uniform(-0.72, 0.40) - 0.32 * x,
                           rng.uniform(-0.78, 0.78), size * rng.uniform(0.37, 0.62) * (1 - 0.21 * u),
                           tone)

    def stem(self, height, radius, spread, start, heading, lean, levels):
        rng = self.rng
        side = UP.cross(heading)
        pts = [start + UP * (height * t) + heading * (lean * (0.45 * t + 0.55 * t * t))
               + side * ((0.08 + lean * 0.23) * math.sin(t * math.tau))
               for t in (i / 11 for i in range(12))]
        radii = taper(radius, len(pts))
        radii[0] *= 1.48 if start.z < 0 else 0.84
        self.tube(pts, radii, 10, scars=0.70 if height > 5 else 0.56)
        az = rng.uniform(0, math.tau)
        for j in range(levels):
            level = j / (levels - 1)
            t = 0.39 + 0.53 * level + rng.uniform(-0.023, 0.023)
            attach = along(pts, t)
            angle = az + GOLDEN_ANGLE * j + rng.uniform(-0.31, 0.31)
            d = radial(angle)
            # Lower branches are spreading; the leader gathers into a loose tapered crown.
            envelope = (0.84 + 0.25 * math.sin(level * math.pi)) * (1 - 0.58 * level ** 1.55)
            reach = spread * envelope * rng.uniform(0.83, 1.10)
            branch = bend(attach, reach, height * rng.uniform(0.085, 0.16), d, rng.uniform(-0.24, 0.24))
            branch_r = radius * (0.37 - 0.23 * t) * rng.uniform(0.76, 1.12)
            self.tube(branch, taper(branch_r, len(branch)), 6, scars=0.08)
            s = spread * rng.uniform(0.58, 0.70) * (1 - 0.20 * level)
            self.spray(branch[-1], d, s)
            dart = radial(angle + rng.choice((-1, 1)) * rng.uniform(0.68, 1.16))
            twig = bend(along(branch, 0.51), reach * 0.34, height * rng.uniform(0.06, 0.12),
                        dart, 0.07, count=3)
            self.tube(twig, taper(branch_r * 0.48, len(twig), tip=0.002), 4)
            self.spray(twig[-1], dart, s * 0.79, density=0.72)
            if 0 < j < levels - 1 and j % 2:
                # Inner foliage joins the outer sprays without making a solid wall.
                point = along(branch, 0.31) + UP * (s * 0.36)
                self.spray(point, radial(angle + 1.6), s * 0.68, density=0.48)
        self.spray(pts[-1], heading, spread * 0.53, density=0.90)

    def build(self, variant, h, radius, width):
        for i in range(5):
            d = radial(math.tau * i / 5 + self.rng.uniform(-0.30, 0.30))
            root = bend(Vector((0, 0, radius * 0.7)), radius * self.rng.uniform(2.2, 3.5),
                        -radius * 1.05, d, 0.025, count=4)
            self.tube(root, taper(radius * 0.50, len(root)), 5, roots=True)
        self.stem(h, radius, width, Vector((0, 0, -radius * 0.45)), radial(0.24),
                  {"fork": 1.03, "spire": 0.48, "clump": 0.66}[variant],
                  {"fork": 7, "spire": 10, "clump": 4}[variant])
        if variant == "fork":
            self.stem(h * 0.72, radius * 0.67, width * 0.72, Vector((0.07, 0.01, h * 0.16)),
                      radial(2.9), 1.52, 5)
        if variant == "clump":
            self.stem(h * 0.81, radius * 0.78, width * 0.78, Vector((-0.10, 0.03, -0.06)),
                      radial(2.8), 1.08, 3)
            self.stem(h * 0.67, radius * 0.68, width * 0.65, Vector((0.03, 0.10, -0.05)),
                      radial(1.6), 0.96, 3)

    def finish(self, collection, mats):
        def object_from_bmesh(name, bm, labels, wind=0.0, outline=0.0):
            mesh = bpy.data.meshes.new(name)
            bm.normal_update()
            bm.to_mesh(mesh)
            bm.free()
            for label in labels:
                mesh.materials.append(mats[label])
            obj = bpy.data.objects.new(name, mesh)
            obj["birch_wind"] = wind
            obj["birch_outline"] = outline
            collection.objects.link(obj)
            return obj

        bark_labels = tuple(PALETTE)[:3]
        layer = self.bark.faces.layers.int["tone"]
        for face in self.bark.faces:
            face.material_index = face[layer]
        object_from_bmesh("Bark", self.bark, bark_labels, outline=0.72)
        for tone, bm in self.scars.items():
            object_from_bmesh(tone, bm, (tone,))
        for tone, bm in self.leaves.items():
            object_from_bmesh(tone, bm, (tone,), wind=0.48)


def make_materials():
    mats = {}
    for label, hex_color in PALETTE.items():
        mat = kit.get_material("flat", tint_hex=hex_color, rough=0.92)
        mat.name = label
        rgb = tuple(common.srgb_to_linear(np.array(kit.srgb_hex(hex_color))))
        mat.diffuse_color = (*rgb, 1)
        bsdf = mat.node_tree.nodes.get("Principled BSDF")
        bsdf.inputs["Base Color"].default_value = (*rgb, 1)
        bsdf.inputs["Roughness"].default_value = 0.92
        mats[label] = mat
    return mats


def local_records(collection):
    """Export each material's loop triangles with Ashfall's Y-up reflected winding."""
    records = []
    for obj in collection.objects:
        mesh = obj.data
        mesh.calc_loop_triangles()
        tris = mesh.loop_triangles
        for slot, mat in enumerate(mesh.materials):
            faces = [tri for tri in tris if tri.material_index == slot]
            if not faces:
                continue
            pos, nrm = [], []
            for tri in faces:
                poly = mesh.polygons[tri.polygon_index]
                for j in (0, 2, 1):
                    v = mesh.vertices[tri.vertices[j]]
                    pos.append((v.co.x, v.co.z, v.co.y))
                    n = v.normal if poly.use_smooth else tri.normal
                    nrm.append((n.x, n.z, n.y))
            pos = np.asarray(pos, np.float32)
            tint = np.broadcast_to(np.asarray(mat["ash_tint"], np.float32), pos.shape).copy()
            records.append(dict(name=f"{obj.name}: {mat.name}", layer="flat", pos=pos,
                                nrm=np.asarray(nrm, np.float32), uv=np.zeros((len(pos), 2), np.float32),
                                col=tint, rough=0.92, metal=0.0, emissive=0.0,
                                wind=obj["birch_wind"], outline=obj["birch_outline"]))
    return records


def validate(name, records, height):
    pos = np.concatenate([r["pos"] for r in records]).reshape(-1, 3, 3)
    assert 4000 < len(pos) < 22000, (name, len(pos))
    assert np.isfinite(pos).all()
    crosses = np.cross(pos[:, 1] - pos[:, 0], pos[:, 2] - pos[:, 0])
    assert np.min(np.linalg.norm(crosses, axis=1)) > 1e-8, f"{name}: degenerate triangle"
    normals = np.concatenate([r["nrm"] for r in records]).reshape(-1, 3, 3)
    assert np.allclose(np.linalg.norm(normals, axis=2), 1.0, atol=1e-4)
    assert np.all((crosses * normals[:, 0]).sum(axis=1) >= -1e-7), f"{name}: back-facing normals"
    assert pos[:, :, 1].min() < 0 and height < pos[:, :, 1].max() < height * 1.22
    print(f"[birches] {name}: {len(pos):,} triangles, {pos[:, :, 1].max():.2f} m tall", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", default="bpy_scene.npz")
    parser.add_argument("--blend", default="ashfall_birches.blend")
    parser.add_argument("--pak", default="ashfall_birches.pak")
    parser.add_argument("--asset-name", default="ashfall_birches")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else [])
    kit.reset_scene()
    mats = make_materials()
    grove, meshes, lineup = [], [], []
    for variant, seed, height, radius, width, display_x in VARIANTS:
        name = f"{args.asset_name}_{variant}"
        collection = bpy.data.collections.new(name)
        bpy.context.scene.collection.children.link(collection)
        tree = Birch(seed, height)
        tree.build(variant, height, radius, width)
        tree.finish(collection, mats)
        records = local_records(collection)
        validate(name, records, height)
        meshes.append(kit.export_ashfall_mesh(name, records))
        # GLBs and pak use ground-level pivots; only the showcase scene is laid out.
        bpy.ops.object.select_all(action="DESELECT")
        for obj in collection.objects:
            obj.select_set(True)
        bpy.ops.export_scene.gltf(filepath=str(Path(args.blend).resolve().with_name(f"{name}.glb")),
                                  export_format="GLB", use_selection=True)
        lineup.append((collection, display_x))
        for record in records:
            grove.append({**record, "pos": record["pos"] + np.array([display_x, 0, 0], np.float32)})

    for collection, x in lineup:
        for obj in collection.objects:
            obj.location.x = x
    bpy.ops.wm.save_as_mainfile(filepath=str(Path(args.blend).resolve()))
    common.write_mesh_pak(args.pak, meshes)
    kit.export_npz(args.out, grove)


if __name__ == "__main__":
    main()
