#!/usr/bin/env python3
"""
bpy_asset_kit.py
================
Reusable Blender (`bpy` / `bmesh`) -> Ashfall Engine asset builder & exporter.

Lets you author any 3D building, prop, weapon, or environment piece in pure
Blender Python without relying on third-party CC0/free asset packs, and exports:
  1. `.blend` file (for inspection or manual tweaking in Blender)
  2. `.npz` scene archive (for `render_showcase.py` in-engine turntable/beauty renders)
  3. `common.Mesh` / `ASHM` `.pak` binary (directly loadable by Ashfall's C++
     `MeshPak::load()` or mergeable into `meshes.pak` via `merge_pak.py`).

Coordinate Conventions:
  - Inside Blender (`bpy` / `bmesh`):
      X = right (+X), Y = front (+Y), Z = up (+Z)
  - Exported Ashfall Engine (`common.VERTEX` / `shaders.h`):
      X = right (+X), Y = up (+Y), Z = front (+Z)
      (Triangle winding is automatically reversed `(0, 2, 1)` on export.)
"""

import math
import os
import struct
import numpy as np

import bpy
import bmesh
from mathutils import Vector, Matrix, Euler


# ==============================================================================
# 1. ASHFALL PALETTE & MATERIAL PRESETS
# ==============================================================================
# Tuned for Ashfall's `stylized_surfaces.py` layers so textures never crush to black.
ASHFALL_MATERIALS = {
    "plaster":       dict(layer="plaster",           tint=0xFFF6EA, rough=0.92, metal=0.00, emissive=0.0, outline=1.0, cutout=False),
    "plaster_warm":  dict(layer="plaster",           tint=0xFAECDC, rough=0.92, metal=0.00, emissive=0.0, outline=1.0, cutout=False),
    "beam":          dict(layer="beam",              tint=0xBCA894, rough=0.88, metal=0.00, emissive=0.0, outline=1.0, cutout=False),
    "beam_dark":     dict(layer="beam",              tint=0x9E8A78, rough=0.88, metal=0.00, emissive=0.0, outline=1.0, cutout=False),
    "planks":        dict(layer="planks",            tint=0xE2D0BC, rough=0.88, metal=0.00, emissive=0.0, outline=1.0, cutout=False),
    "planks_dark":   dict(layer="planks",            tint=0xB89878, rough=0.88, metal=0.00, emissive=0.0, outline=1.0, cutout=False),
    "roof":          dict(layer="shingles",          tint=0xFFFFFF, rough=0.88, metal=0.00, emissive=0.0, outline=1.0, cutout=False),
    "roof_trim":     dict(layer="shingles",          tint=0xF0E6DC, rough=0.88, metal=0.00, emissive=0.0, outline=1.0, cutout=False),
    "stone":         dict(layer="stone_wall",        tint=0xF0EAE2, rough=0.92, metal=0.00, emissive=0.0, outline=1.0, cutout=False),
    "stone_dark":    dict(layer="stone_wall",        tint=0xD8D0C6, rough=0.92, metal=0.00, emissive=0.0, outline=1.0, cutout=False),
    "bark":          dict(layer="bark_pine",         tint=0xC8B8A8, rough=0.92, metal=0.00, emissive=0.0, outline=1.0, cutout=False),
    "linen_red":     dict(layer="linen",             tint=0xC44838, rough=0.95, metal=0.00, emissive=0.0, outline=0.6, cutout=False),
    "linen_cream":   dict(layer="linen",             tint=0xF2E6D4, rough=0.95, metal=0.00, emissive=0.0, outline=0.6, cutout=False),
    "leather":       dict(layer="leather",           tint=0xA8744C, rough=0.82, metal=0.00, emissive=0.0, outline=1.0, cutout=False),
    "iron":          dict(layer="flat",              tint=0x363A40, rough=0.45, metal=0.85, emissive=0.0, outline=1.0, cutout=False),
    "steel":         dict(layer="flat",              tint=0x98A2AE, rough=0.35, metal=0.90, emissive=0.0, outline=1.0, cutout=False),
    "gold":          dict(layer="flat",              tint=0xE8BE52, rough=0.42, metal=0.80, emissive=0.0, outline=1.0, cutout=False),
    "win_lit":       dict(layer="flat",              tint=0xFFC46B, rough=0.30, metal=0.00, emissive=1.15, outline=0.0, cutout=False),
    "win_warm":      dict(layer="flat",              tint=0xFFAE52, rough=0.30, metal=0.00, emissive=1.10, outline=0.0, cutout=False),
    "foliage":       dict(layer="anime_leaf_clump",  tint=0x74B84A, rough=1.00, metal=0.00, emissive=0.0, outline=0.0, cutout=True),
}


def reset_scene():
    """Clear the Blender scene to a clean metric startup state."""
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.unit_settings.system = 'METRIC'
    scene.unit_settings.scale_length = 1.0


def srgb_hex(h):
    """Convert 0xRRGGBB integer to sRGB float tuple (r, g, b) in 0..1."""
    return (
        ((h >> 16) & 255) / 255.0,
        ((h >> 8) & 255) / 255.0,
        (h & 255) / 255.0,
    )


def get_material(layer_name, tint_hex=0xFFFFFF, rough=0.92, metal=0.0,
                 emissive=0.0, wind=0.0, outline=1.0, cutout=False):
    """Create or fetch a Blender material carrying Ashfall shader metadata."""
    key = f"{layer_name}_{tint_hex:06x}_{rough:.2f}_{metal:.2f}_{emissive:.2f}_{outline:.2f}"
    if key in bpy.data.materials:
        return bpy.data.materials[key]
    mat = bpy.data.materials.new(name=key)
    mat.use_nodes = True
    r, g, b = srgb_hex(tint_hex)
    mat.diffuse_color = (r, g, b, 1.0)
    mat["ash_layer"] = layer_name
    mat["ash_tint"] = (r, g, b)
    mat["ash_rough"] = float(rough)
    mat["ash_metal"] = float(metal)
    mat["ash_emissive"] = float(emissive)
    mat["ash_wind"] = float(wind)
    mat["ash_outline"] = float(outline)
    mat["ash_cutout"] = bool(cutout)
    return mat


def get_preset_material(preset_name, **overrides):
    """Fetch one of the standard `ASHFALL_MATERIALS` presets with optional overrides."""
    cfg = dict(ASHFALL_MATERIALS[preset_name])
    cfg.update(overrides)
    return get_material(
        cfg["layer"],
        tint_hex=cfg["tint"],
        rough=cfg["rough"],
        metal=cfg["metal"],
        emissive=cfg["emissive"],
        wind=cfg.get("wind", 0.0),
        outline=cfg["outline"],
        cutout=cfg["cutout"],
    )


# ==============================================================================
# 2. PROCEDURAL `BMESH` / `BPY` PRIMITIVE & ARCHITECTURAL HELPERS
# ==============================================================================

def create_mesh_object(name, bm, mat, location=(0, 0, 0), rotation=(0, 0, 0), scale=(1, 1, 1),
                       auto_uv_tile=1.4, rot90_uv=False, shade_smooth=False,
                       bevel_width=0.0, bevel_segs=2, ao_range=None, recalc_normals=True):
    """Convert a BMesh into a Blender Object with UVs, optional bevel, and Ashfall AO metadata."""
    if bevel_width > 0.0:
        bmesh.ops.bevel(
            bm,
            geom=list(bm.edges),
            offset=bevel_width,
            segments=bevel_segs,
            profile=0.5,
            affect='EDGES',
        )

    bm.faces.ensure_lookup_table()
    if recalc_normals:
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.normal_update()

    uv_layer = bm.loops.layers.uv.verify()
    if auto_uv_tile is not None:
        for face in bm.faces:
            n = face.normal
            ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
            for loop in face.loops:
                v = loop.vert.co
                if ax > ay and ax > az:
                    u, w = v.y / auto_uv_tile, -v.z / auto_uv_tile
                elif az > ay:
                    u, w = v.x / auto_uv_tile, v.y / auto_uv_tile
                else:
                    u, w = v.x / auto_uv_tile, -v.z / auto_uv_tile
                if rot90_uv:
                    u, w = w, -u
                loop[uv_layer].uv = (u, w)

    for face in bm.faces:
        face.smooth = shade_smooth

    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()

    obj = bpy.data.objects.new(name, mesh)
    obj.location = Vector(location)
    obj.rotation_euler = Euler(rotation, 'XYZ')
    obj.scale = Vector(scale)
    obj.data.materials.append(mat)
    if ao_range is not None:
        obj["ash_ao_range"] = [float(x) if x is not None else -999.0 for x in ao_range]
    bpy.context.collection.objects.link(obj)
    return obj


def add_rounded_box(name, sx, sy, sz, mat, loc=(0, 0, 0), rot=(0, 0, 0),
                    bevel=0.035, segs=2, tile=1.4, rot90=False, ao_range=None):
    """Create a beveled box (X=width, Y=depth, Z=height) with crisp flat face normals."""
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=(sx, sy, sz), verts=bm.verts)
    if bevel > 0.0:
        bmesh.ops.bevel(
            bm,
            geom=list(bm.edges),
            offset=min(bevel, min(sx, sy, sz) * 0.35),
            segments=segs,
            profile=0.5,
            affect='EDGES',
        )
    return create_mesh_object(name, bm, mat, location=loc, rotation=rot,
                              auto_uv_tile=tile, rot90_uv=rot90, shade_smooth=False, ao_range=ao_range)


def add_beam_between(name, p_a, p_b, thickness, mat, bevel=0.018, tile=1.4):
    """Create a chamfered timber beam spanning from 3D point p_a to p_b (Blender Z-up)."""
    va = Vector(p_a)
    vb = Vector(p_b)
    diff = vb - va
    length = diff.length
    if length < 1e-4:
        return None
    mid = (va + vb) * 0.5
    quat = diff.normalized().to_track_quat('Z', 'Y')
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=(thickness, thickness, length), verts=bm.verts)
    if bevel > 0.0:
        bmesh.ops.bevel(
            bm,
            geom=list(bm.edges),
            offset=min(bevel, thickness * 0.28),
            segments=1,
            profile=0.5,
            affect='EDGES',
        )
    return create_mesh_object(name, bm, mat, location=mid,
                              rotation=quat.to_euler('XYZ'),
                              auto_uv_tile=tile, rot90_uv=True, shade_smooth=False)


def add_cylinder(name, r_bottom, r_top, depth, segs, mat, loc=(0, 0, 0), rot=(0, 0, 0),
                 cap_ends=True, tile=1.2, rot90=False, shade_smooth=True):
    """Create a cylinder or cone in Blender Z-up coordinates."""
    bm = bmesh.new()
    bmesh.ops.create_cone(
        bm,
        cap_ends=cap_ends,
        cap_tris=True,
        segments=segs,
        radius1=r_bottom,
        radius2=r_top,
        depth=depth,
    )
    return create_mesh_object(name, bm, mat, location=loc, rotation=rot,
                              auto_uv_tile=tile, rot90_uv=rot90, shade_smooth=shade_smooth)


# ==============================================================================
# 3. EXPORTERS: `.NPZ` (FOR SHOWCASE RENDERER) & `COMMON.MESH` / `.PAK` (FOR ENGINE)
# ==============================================================================

def evaluate_scene_records():
    """
    Evaluate all mesh objects in the active Blender scene and convert them to
    Ashfall engine coordinates (`ash_x = bl_x`, `ash_y = bl_z`, `ash_z = bl_y`)
    with reversed triangle winding `(0, 2, 1)`.
    """
    depsgraph = bpy.context.evaluated_depsgraph_get()
    records = []

    for obj in bpy.context.scene.objects:
        if obj.type != 'MESH':
            continue
        eval_obj = obj.evaluated_get(depsgraph)
        mesh = eval_obj.to_mesh()
        mesh.calc_loop_triangles()

        mat_world = obj.matrix_world
        normal_mat = mat_world.to_3x3().inverted_safe().transposed()
        uv_layer = mesh.uv_layers.active.data if mesh.uv_layers.active else None
        ao_range = obj.get("ash_ao_range", None)
        face_tints = obj.get("ash_face_tints", False)
        if face_tints:
            tints = [tuple(m.get("ash_tint", (1.0, 1.0, 1.0))) for m in mesh.materials]

        n_tris = len(mesh.loop_triangles)
        if n_tris == 0:
            eval_obj.to_mesh_clear()
            continue

        pos = np.zeros((n_tris * 3, 3), dtype=np.float32)
        nrm = np.zeros((n_tris * 3, 3), dtype=np.float32)
        uv = np.zeros((n_tris * 3, 2), dtype=np.float32)
        col = np.ones((n_tris * 3, 3), dtype=np.float32)

        verts = mesh.vertices
        loops = mesh.loops

        vi = 0
        for tri in mesh.loop_triangles:
            fn_world = (normal_mat @ tri.normal).normalized()
            tint_tri = tints[tri.material_index] if face_tints else (1.0, 1.0, 1.0)
            for li in (tri.loops[0], tri.loops[2], tri.loops[1]):
                loop = loops[li]
                v = verts[loop.vertex_index]
                wp = mat_world @ v.co
                wn = (normal_mat @ v.normal).normalized()
                n_out = wn if tri.use_smooth else fn_world

                pos[vi] = (wp.x, wp.z, wp.y)
                nrm[vi] = (n_out.x, n_out.z, n_out.y)
                if uv_layer is not None:
                    u_val, v_val = uv_layer[li].uv
                    uv[vi] = (u_val, v_val)
                if ao_range is not None:
                    lo_z, hi_z, lo_ao, hi_ao, top_z, top_ao = ao_range
                    z_loc = v.co.z
                    t = np.clip((z_loc - lo_z) / max(hi_z - lo_z, 1e-4), 0.0, 1.0)
                    t = t * t * (3.0 - 2.0 * t)
                    ao = lo_ao + (hi_ao - lo_ao) * t
                    if top_z > -900.0 and z_loc > top_z - 0.5:
                        t2 = np.clip((z_loc - (top_z - 0.5)) / 0.5, 0.0, 1.0)
                        t2 = t2 * t2 * (3.0 - 2.0 * t2)
                        ao *= (1.0 - (1.0 - top_ao) * t2)
                    col[vi] = (ao, ao, ao)
                col[vi] *= tint_tri
                vi += 1

        mat = obj.data.materials[0] if obj.data.materials else None
        layer_name = mat.get("ash_layer", "plaster") if mat else "plaster"
        tint = tuple(mat.get("ash_tint", (1.0, 1.0, 1.0))) if mat else (1.0, 1.0, 1.0)
        rough = float(mat.get("ash_rough", 0.9)) if mat else 0.9
        metal = float(mat.get("ash_metal", 0.0)) if mat else 0.0
        emissive = float(mat.get("ash_emissive", 0.0)) if mat else 0.0
        wind = float(mat.get("ash_wind", 0.0)) if mat else 0.0
        outline = float(mat.get("ash_outline", 1.0)) if mat else 1.0

        if not face_tints:
            col *= np.array(tint, dtype=np.float32)[None, :]

        records.append({
            "name": obj.name,
            "part": obj.get("ash_rig_part", ""),
            "layer": layer_name,
            "pos": pos,
            "nrm": nrm,
            "uv": uv,
            "col": col,
            "rough": rough,
            "metal": metal,
            "emissive": emissive,
            "wind": wind,
            "outline": outline,
        })
        eval_obj.to_mesh_clear()

    return records


def export_npz(out_path, records=None):
    """Save evaluated Blender scene records to `.npz` for `render_showcase.py`."""
    if records is None:
        records = evaluate_scene_records()
    np.savez_compressed(out_path, objects=np.array(records, dtype=object))
    total_tris = sum(len(r["pos"]) // 3 for r in records)
    print(f"[bpy_asset_kit] Exported {len(records)} objects ({total_tris:,} tris) -> {out_path}")
    return records


def export_ashfall_mesh(asset_name, records=None):
    """
    Convert the evaluated Blender scene into a single `common.Mesh` instance
    using Ashfall's 32-byte `common.VERTEX` layout so it can be written directly
    to `meshes.pak` or merged via `merge_pak.py`.
    """
    import common
    if records is None:
        records = evaluate_scene_records()

    m = common.Mesh(asset_name)
    for rec in records:
        n_v = len(rec["pos"])
        idx = np.arange(n_v, dtype=np.uint32)
        m.add(
            rec["pos"],
            rec["nrm"],
            rec["uv"],
            idx,
            rec["layer"],
            color=rec["col"],
            rough=rec["rough"],
            emis=rec["emissive"],
            wind=rec["wind"],
            metal=rec["metal"],
            outline=rec["outline"],
        )
    return m


def export_ashm_pak(out_pak_path, asset_name="ashfall_house_hero", records=None):
    """Write a standalone `ASHM` mesh pak containing the exported `bpy` asset."""
    import common
    mesh = export_ashfall_mesh(asset_name, records=records)
    common.write_mesh_pak(out_pak_path, [mesh])
    print(f"[bpy_asset_kit] Wrote engine-ready ASHM pak ({asset_name}) -> {out_pak_path}")
    return mesh
