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
    "Paper bark": 0xFFF4DF, "Cool bark": 0xD3D6CA, "Root bark": 0x817768,
    "Charcoal scar": 0x423A3B, "Weathered scar": 0x96867C,
    "Leaf shadow": 0x3F772F, "Leaf jade": 0x59A142, "Leaf spring": 0x79B747,
    "Leaf lime": 0x9DC74F, "Leaf sun": 0xC0D75E,
}
# (mesh id, seed, trunk height, girth, width, horizontal display position)
VARIANTS = (
    ("fork", 27, 6.7, 0.24, 2.25, -4.5),
    ("spire", 51, 8.6, 0.23, 1.65, 0.4),
    ("clump", 86, 4.15, 0.145, 1.25, 4.0),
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


def clip_panel(points, side):
    """Clip a scar against one half of a bark quad's diagonal, u = v."""
    result = []
    for a, b in zip(points[-1:] + points[:-1], points):
        da, db = side * (a[0] - a[1]), side * (b[0] - b[1])
        if da * db < 0:
            t = da / (da - db)
            result.append((a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t))
        if db >= 0:
            result.append(b)
    return result


class Birch:
    def __init__(self, seed, height):
        self.rng = random.Random(seed)
        self.height = height
        self.bark = bmesh.new()
        self.bark.faces.layers.int.new("tone")
        self.scars = {}
        self.leaves = {}

    def scar(self, panel, out, width, thickness, tone):
        """A jagged lenticel in panel UV space, conformed to the bark triangles."""
        u, v = self.rng.uniform(width, 1 - width), self.rng.uniform(0.17, 0.83)
        profile = [(u - width, v), (u - width * 0.62, v - thickness * 0.38),
                   (u + width * 0.22, v - thickness), (u + width, v - thickness * 0.25),
                   (u + width * 0.71, v + thickness * 0.48), (u - width * 0.30, v + thickness)]
        if tone not in self.scars:
            self.scars[tone] = bmesh.new()
        bm = self.scars[tone]
        a, b, c, d = panel
        for side in (1, -1):
            poly = clip_panel(profile, side)
            if len(poly) < 3:
                continue
            verts = []
            for x, y in poly:
                p = (a * (1 - x) + b * (x - y) + c * y if side == 1
                     else a * (1 - y) + c * x + d * (y - x))
                verts.append(bm.verts.new(p + out * 0.0025))
            bm.faces.new(verts)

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

        pale_columns = [rng.random() > 0.21 for _ in range(sides)]
        for i in range(len(points) - 1):
            for j in range(sides):
                k = (j + 1) % sides
                a, b, c, d = rings[i][j], rings[i][k], rings[i + 1][k], rings[i + 1][j]
                tone = 2 if roots or points[i + 1].z < 0.20 else (0 if pale_columns[j] else 1)
                for corners in ((a, b, c), (a, c, d)):
                    face = self.bark.faces.new(corners)
                    face[layer] = tone
                    face.smooth = True
                if tone != 2 and rng.random() < scars:
                    panel = [v.co for v in (a, b, c, d)]
                    out = (b.co - a.co).cross(c.co - a.co).normalized()
                    dark = rng.random() < 0.60
                    self.scar(panel, out, rng.uniform(0.31, 0.48), rng.uniform(0.017, 0.066),
                              "Charcoal scar" if dark else "Weathered scar")
        self.bark.faces.new(list(reversed(rings[0])))[layer] = 2
        self.bark.faces.new(rings[-1])[layer] = 1

    def lobe(self, center, scale, heading, tone, detail=2):
        rng = self.rng
        label = tuple(PALETTE)[5 + tone]
        if label not in self.leaves:
            self.leaves[label] = bmesh.new()
        bm = self.leaves[label]
        side = UP.cross(heading)
        verts = bmesh.ops.create_icosphere(bm, subdivisions=detail, radius=1.0)["verts"]
        for v in verts:
            x, y, z = v.co
            r = rng.uniform(0.86, 1.14)
            v.co = center + r * (heading * (x * scale[0]) + side * (y * scale[1])
                                 + UP * (z * scale[2]))

    def spray(self, center, direction, size, high):
        """Small offset lobes break up the rim of every main canopy cluster."""
        rng = self.rng
        for i in range(4):
            a = rng.uniform(-1.4, 1.4) + (math.pi if i == 3 else 0)
            d = direction * math.cos(a) + UP.cross(direction) * math.sin(a)
            distance = rng.uniform(0.36, 0.86) * size
            p = center + d * distance + UP * (rng.uniform(-0.30, 0.28) * size)
            s = size * rng.uniform(0.33, 0.57)
            self.lobe(p, (s, s * 0.78, s * 0.61), d, rng.choice((1, 2, 2, 3)) + high, detail=1)
        self.lobe(center, (size, size * 0.72, size * 0.60), direction, 1 + high)
        self.lobe(center + UP * (size * 0.33) + direction * (size * 0.13),
                  (size * 0.76, size * 0.59, size * 0.48), direction, 2 + high)

    def stem(self, height, radius, spread, start, heading, lean, levels):
        rng = self.rng
        side = UP.cross(heading)
        pts = [start + UP * (height * t) + heading * (lean * (0.45 * t + 0.55 * t * t))
               + side * (lean * 0.22 * math.sin(t * math.tau))
               for t in (i / 11 for i in range(12))]
        radii = taper(radius, len(pts))
        radii[0] *= 1.48
        self.tube(pts, radii, 9, scars=0.73 if height > 5 else 0.50)
        az = rng.uniform(0, math.tau)
        for j in range(levels):
            t = 0.40 + 0.49 * j / (levels - 1)
            start = along(pts, t)
            d = radial(az + GOLDEN_ANGLE * j + rng.uniform(-0.24, 0.24))
            # Wider, lower boughs taper towards the airy leader. Each forks into a smaller tuft.
            envelope = 1.05 - (j / (levels - 1)) ** 1.5 * 0.74
            reach = spread * envelope * rng.uniform(0.82, 1.12)
            branch = bend(start, reach, height * rng.uniform(0.10, 0.18), d, rng.uniform(-0.24, 0.24))
            branch_r = radius * (0.36 - 0.20 * t) * rng.uniform(0.85, 1.2)
            self.tube(branch, taper(branch_r, len(branch)), 5, scars=0.09)
            s = spread * rng.uniform(0.37, 0.51) * (1.15 - 0.43 * j / (levels - 1))
            high = int(branch[-1].z > self.height * 0.72)
            self.spray(branch[-1], d, s, high)
            if j < levels - 1:
                dart = radial(az + GOLDEN_ANGLE * j + rng.choice((-1, 1)) * rng.uniform(0.65, 1.0))
                twig = bend(along(branch, 0.58), reach * 0.37, height * 0.085, dart, 0.08, count=3)
                self.tube(twig, taper(branch_r * 0.48, len(twig), tip=0.003), 4)
                self.spray(twig[-1], dart, s * 0.66, high)
        self.spray(pts[-1], heading, spread * 0.36, 1)

    def build(self, variant, h, radius, width):
        for i in range(5):
            d = radial(math.tau * i / 5 + self.rng.uniform(-0.30, 0.30))
            root = bend(Vector((0, 0, radius * 0.7)), radius * self.rng.uniform(2.2, 3.5),
                        -radius * 1.05, d, 0.025, count=4)
            self.tube(root, taper(radius * 0.50, len(root)), 5, roots=True)
        self.stem(h, radius, width, Vector((0, 0, -radius * 0.45)), radial(0.24),
                  {"fork": 0.72, "spire": 0.30, "clump": 0.69}[variant],
                  {"fork": 6, "spire": 9, "clump": 4}[variant])
        if variant == "fork":
            self.stem(h * 0.66, radius * 0.61, width * 0.79, Vector((0.06, 0, h * 0.17)),
                      radial(2.9), 1.24, 5)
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
            object_from_bmesh(tone, bm, (tone,), wind=0.55, outline=0.13)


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
    assert 1000 < len(pos) < 8500, (name, len(pos))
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
