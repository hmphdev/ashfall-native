#!/usr/bin/env python3
"""
blender_house.py
================
Builds a detailed, showcase-quality 3D Ashfall House and surrounding village
vignette entirely using Blender's Python API (`bpy` & `bmesh`), then exports
the generated scene to `bpy_scene.npz` (or `.blend`) so it can be rendered
with Ashfall's exact GLSL cel-shading, normal-mapping, shadow-mapping,
inverted-hull ink outline, and ACES tonemapping pipeline.

Run inside Blender:
    blender -b -P blender_house.py -- --out bpy_scene.npz --blend ashfall_house.blend
Or via standalone `bpy` module:
    python3 blender_house.py --out bpy_scene.npz
"""

import argparse
import math
import os
import sys

import numpy as np

import bpy
import bmesh
from mathutils import Vector, Matrix, Euler


# ==============================================================================
# 1. SCENE RESET & HELPERS
# ==============================================================================

def reset_scene():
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


def get_or_create_material(layer_name, tint_hex=0xFFFFFF, rough=0.92, metal=0.0,
                           emissive=0.0, wind=0.0, outline=1.0, cutout=False):
    """Create a Blender material carrying Ashfall engine material metadata."""
    key = f"{layer_name}_{tint_hex:06x}_{rough:.2f}_{metal:.2f}_{emissive:.2f}_{outline:.2f}"
    if key in bpy.data.materials:
        return bpy.data.materials[key]
    mat = bpy.data.materials.new(name=key)
    mat.use_nodes = True
    r, g, b = srgb_hex(tint_hex)
    mat.diffuse_color = (r, g, b, 1.0)
    # Store custom properties for the Ashfall shader exporter
    mat["ash_layer"] = layer_name
    mat["ash_tint"] = (r, g, b)
    mat["ash_rough"] = float(rough)
    mat["ash_metal"] = float(metal)
    mat["ash_emissive"] = float(emissive)
    mat["ash_wind"] = float(wind)
    mat["ash_outline"] = float(outline)
    mat["ash_cutout"] = bool(cutout)
    return mat


def planar_uv_bm(bm, uv_layer, tile=1.4, rot90=False, world_matrix=None):
    """Apply Ashfall's exact triplanar-by-dominant-normal UV mapping to a BMesh."""
    for face in bm.faces:
        n = face.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        for loop in face.loops:
            v = loop.vert.co
            if ax > ay and ax > az:
                u, w = v.z / tile, -v.y / tile
            elif ay > az:
                u, w = v.x / tile, v.z / tile
            else:
                u, w = v.x / tile, -v.y / tile
            if rot90:
                u, w = w, -u
            loop[uv_layer].uv = (u, w)


def set_vertex_ao_bm(bm, col_layer, lo_y, hi_y, lo_ao=0.62, hi_ao=1.0, top_y=None, top_ao=0.80):
    """Bake vertical ambient occlusion gradient into BMesh loop color layer."""
    span = max(hi_y - lo_y, 1e-4)
    for face in bm.faces:
        for loop in face.loops:
            y = loop.vert.co.z  # Note: in Blender local/world space Z is up!
            t = np.clip((y - lo_y) / span, 0.0, 1.0)
            t = t * t * (3.0 - 2.0 * t)
            ao = lo_ao + (hi_ao - lo_ao) * t
            if top_y is not None and y > top_y - 0.55:
                t2 = np.clip((y - (top_y - 0.55)) / 0.55, 0.0, 1.0)
                t2 = t2 * t2 * (3.0 - 2.0 * t2)
                ao *= (1.0 - (1.0 - top_ao) * t2)
            loop[col_layer] = (ao, ao, ao, 1.0)


def create_mesh_object(name, bm, mat, location=(0, 0, 0), rotation=(0, 0, 0), scale=(1, 1, 1),
                       auto_uv_tile=1.4, rot90_uv=False, shade_smooth=True, bevel_width=0.0, bevel_segs=2,
                       ao_range=None, recalc_normals=True):
    """Convert a BMesh into a Blender Object with UVs, vertex colors, optional bevel, and material."""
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
        # Note: in Blender Z is up, Y is depth, X is width.
        # Map planar UVs matching Ashfall's convention:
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
    """Create a beveled box of dimensions (sx, sy, sz) in Blender (X=width, Y=depth, Z=height)."""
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
    """Create a chamfered timber beam spanning from 3D point p_a to p_b (Blender Z-up coords)."""
    va = Vector(p_a)
    vb = Vector(p_b)
    diff = vb - va
    length = diff.length
    if length < 1e-4:
        return None
    mid = (va + vb) * 0.5
    direction = diff.normalized()
    # Align local Z axis along the beam length
    quat = direction.to_track_quat('Z', 'Y')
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
    col_layer = bm.loops.layers.color.verify()
    for f in bm.faces:
        for l in f.loops:
            l[col_layer] = (1.0, 1.0, 1.0, 1.0)
    obj = create_mesh_object(name, bm, mat, location=mid,
                             rotation=quat.to_euler('XYZ'),
                             auto_uv_tile=tile, rot90_uv=True, shade_smooth=False)
    return obj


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
    col_layer = bm.loops.layers.color.verify()
    for f in bm.faces:
        for l in f.loops:
            l[col_layer] = (1.0, 1.0, 1.0, 1.0)
    return create_mesh_object(name, bm, mat, location=loc, rotation=rot,
                              auto_uv_tile=tile, rot90_uv=rot90, shade_smooth=shade_smooth)


# ==============================================================================
# 2. SHOWCASE ASHFALL HOUSE BUILDER (Using bpy & bmesh)
# ==============================================================================

def build_showcase_house(origin=(0.0, 0.0, 0.0), yaw=0.0):
    """
    Construct the Hero Ashfall Half-Timbered House (2-storey medieval fantasy inn/cottage
    with rich timber framing, sculpted stone plinth, coursed roof tiles, side porch awning,
    stone chimney with terracotta pots, arched oak door with iron hardware, glowing mullioned
    windows with shutters & flower boxes, and surrounding yard props).

    Coordinate convention inside Blender:
      X = width (left/right)
      Y = depth (+Y is front, facing the road / camera)
      Z = height (+Z is up)
    """
    # Materials matching Ashfall's exact surface layers & palette
    # Note: the `beam`, `shingles`, and `stone_wall` textures already have rich painted dark tones
    # so we use bright warm tints (like world.cpp's 0x9c8a78 and 0xe8e0d8) so they don't multiply to black.
    mat_plaster = get_or_create_material("plaster", 0xFFF6EA, rough=0.92, outline=1.0)
    mat_plaster_warm = get_or_create_material("plaster", 0xFAECDC, rough=0.92, outline=1.0)
    mat_beam = get_or_create_material("beam", 0xBCA894, rough=0.88, outline=1.0)
    mat_beam_dark = get_or_create_material("beam", 0x9E8A78, rough=0.88, outline=1.0)
    mat_planks = get_or_create_material("planks", 0xE2D0BC, rough=0.88, outline=1.0)
    mat_planks_dark = get_or_create_material("planks", 0xB89878, rough=0.88, outline=1.0)
    mat_roof = get_or_create_material("shingles", 0xFFFFFF, rough=0.88, outline=1.0)
    mat_roof_trim = get_or_create_material("shingles", 0xF0E6DC, rough=0.88, outline=1.0)
    mat_stone = get_or_create_material("stone_wall", 0xF0EAE2, rough=0.92, outline=1.0)
    mat_stone_dark = get_or_create_material("stone_wall", 0xD8D0C6, rough=0.92, outline=1.0)
    mat_iron = get_or_create_material("flat", 0x363A40, rough=0.45, metal=0.85, outline=1.0)
    mat_gold = get_or_create_material("flat", 0xE8BE52, rough=0.42, metal=0.80, outline=1.0)
    mat_win_lit = get_or_create_material("flat", 0xFFC46B, rough=0.30, emissive=1.15, outline=0.0)
    mat_win_warm = get_or_create_material("flat", 0xFFAE52, rough=0.30, emissive=1.10, outline=0.0)
    mat_linen_red = get_or_create_material("linen", 0xC44838, rough=0.95, outline=0.6)
    mat_linen_cream = get_or_create_material("linen", 0xF2E6D4, rough=0.95, outline=0.6)
    mat_foliage = get_or_create_material("anime_leaf_clump", 0x74B84A, rough=1.0, outline=0.0, cutout=True)
    mat_bush_green = get_or_create_material("flat", 0x4E8E38, rough=0.92, outline=0.5)
    mat_flower_red = get_or_create_material("flat", 0xE84A38, rough=0.9, outline=0.4)
    mat_flower_gold = get_or_create_material("flat", 0xF5C238, rough=0.9, outline=0.4)
    mat_flower_blue = get_or_create_material("flat", 0x5898E8, rough=0.9, outline=0.4)

    # Parent empty so we can position/rotate the whole house cleanly if desired
    root = bpy.data.objects.new("AshfallHeroHouse", None)
    root.location = Vector(origin)
    root.rotation_euler = Euler((0.0, 0.0, yaw), 'XYZ')
    bpy.context.collection.objects.link(root)

    def parent_to_root(obj):
        if obj is not None:
            obj.parent = root
        return obj

    # Core dimensions (in metres, faithful to Ashfall's 2-storey village hall / cottage)
    W = 5.60       # ground floor width (X)
    D = 5.20       # ground floor depth (Y)
    H1 = 2.85      # ground floor plaster height
    H2 = 2.15      # upper floor jetty height
    JETTY = 0.24   # upper floor overhang on front/back & sides
    W2 = W + JETTY * 2.0
    D2 = D + JETTY * 2.0
    ROOF_H = 2.25  # gable roof rise above upper floor
    Z0 = 0.48      # plinth top height above ground

    # ------------------------------------------------------------------
    # A. STONE FOUNDATION PLINTH & CORNER QUOINS
    # ------------------------------------------------------------------
    parent_to_root(add_rounded_box(
        "Plinth_Core", W + 0.34, D + 0.34, Z0 + 0.22, mat_stone,
        loc=(0.0, 0.0, (Z0 - 0.12) * 0.5), bevel=0.05, segs=2, tile=1.4,
        ao_range=(-(Z0 + 0.22) * 0.5, (Z0 + 0.22) * 0.5, 0.60, 1.0, None, 1.0)
    ))
    # Stepped lower stone skirt
    parent_to_root(add_rounded_box(
        "Plinth_Skirt", W + 0.52, D + 0.52, 0.24, mat_stone_dark,
        loc=(0.0, 0.0, 0.08), bevel=0.04, segs=2, tile=1.4
    ))
    # Sculpted stone corner blocks & foundation blocks around the perimeter
    rng = np.random.default_rng(101)
    for sx in (-1.0, 1.0):
        for sy in (-1.0, 1.0):
            for kz, zh in enumerate((0.16, 0.36)):
                bw = 0.55 if (kz % 2 == 0) else 0.42
                bd = 0.42 if (kz % 2 == 0) else 0.55
                parent_to_root(add_rounded_box(
                    f"PlinthQuoin_{sx:+.0f}_{sy:+.0f}_{kz}",
                    bw, bd, 0.19, mat_stone,
                    loc=(sx * (W * 0.5 + 0.02), sy * (D * 0.5 + 0.02), zh),
                    bevel=0.03, segs=2, tile=1.3
                ))

    # ------------------------------------------------------------------
    # B. GROUND FLOOR LIME-PLASTER WALLS (with AO gradient)
    # ------------------------------------------------------------------
    parent_to_root(add_rounded_box(
        "Walls_GroundFloor", W, D, H1, mat_plaster,
        loc=(0.0, 0.0, Z0 + H1 * 0.5), bevel=0.06, segs=3, tile=1.5,
        ao_range=(-H1 * 0.5, H1 * 0.5, 0.64, 1.0, H1 * 0.5, 0.82)
    ))

    # ------------------------------------------------------------------
    # C. UPPER STOREY JETTIED WALLS & GABLE PRISMS
    # ------------------------------------------------------------------
    Z1 = Z0 + H1
    parent_to_root(add_rounded_box(
        "Walls_UpperFloor", W2, D2, H2, mat_plaster_warm,
        loc=(0.0, 0.0, Z1 + H2 * 0.5), bevel=0.06, segs=3, tile=1.5,
        ao_range=(-H2 * 0.5, H2 * 0.5, 0.76, 1.0, H2 * 0.5, 0.80)
    ))

    # Moulded timber jetty bressummer (floor band) & carved corbel brackets
    for side in range(4):
        if side in (0, 2):
            sy = 1.0 if side == 0 else -1.0
            parent_to_root(add_rounded_box(
                f"JettyBeam_FB_{side}", W2 + 0.18, 0.24, 0.22, mat_beam_dark,
                loc=(0.0, sy * (D * 0.5 + JETTY * 0.5 + 0.02), Z1),
                bevel=0.025, segs=2, tile=1.4, rot90=True
            ))
            # Carved jetty consoles / brackets under the overhang
            n_brackets = 6
            for bi in range(n_brackets):
                bx = -W * 0.5 + 0.25 + bi * (W - 0.50) / (n_brackets - 1)
                parent_to_root(add_rounded_box(
                    f"JettyCorbel_FB_{side}_{bi}", 0.14, 0.26, 0.30, mat_beam,
                    loc=(bx, sy * (D * 0.5 + 0.11), Z1 - 0.18),
                    bevel=0.02, segs=1, tile=1.2
                ))
        else:
            sx = 1.0 if side == 1 else -1.0
            parent_to_root(add_rounded_box(
                f"JettyBeam_LR_{side}", 0.24, D2 + 0.18, 0.22, mat_beam_dark,
                loc=(sx * (W * 0.5 + JETTY * 0.5 + 0.02), 0.0, Z1),
                bevel=0.025, segs=2, tile=1.4
            ))
            for bi in range(5):
                by = -D * 0.5 + 0.35 + bi * (D - 0.70) / 4.0
                parent_to_root(add_rounded_box(
                    f"JettyCorbel_LR_{side}_{bi}", 0.26, 0.14, 0.30, mat_beam,
                    loc=(sx * (W * 0.5 + 0.11), by, Z1 - 0.18),
                    bevel=0.02, segs=1, tile=1.2
                ))

    # Gable triangles (left -X and right +X ends of the upper roof)
    Z2 = Z1 + H2
    bm_gable = bmesh.new()
    hx = W2 * 0.5 - 0.01
    hy = D2 * 0.5
    # Build both left & right gable walls in one BMesh with explicit outward normals
    for sx in (-1.0, 1.0):
        v0 = bm_gable.verts.new((sx * hx, -hy, Z2 - 0.03))
        v1 = bm_gable.verts.new((sx * hx,  hy, Z2 - 0.03))
        v2 = bm_gable.verts.new((sx * hx, 0.0, Z2 + ROOF_H))
        # For sx > 0 (+X outward): (v1-v0)=(0,+2hy,0), (v2-v0)=(0,+hy,+ROOF_H) -> cross = (+2hy*ROOF_H, 0, 0) = +X!
        # For sx < 0 (-X outward): (v2, v1, v0) -> cross = -X!
        if sx > 0:
            bm_gable.faces.new((v0, v1, v2))
        else:
            bm_gable.faces.new((v2, v1, v0))
    bm_gable.faces.ensure_lookup_table()
    parent_to_root(create_mesh_object("Walls_Gables", bm_gable, mat_plaster_warm,
                                      auto_uv_tile=1.5, shade_smooth=False, recalc_normals=False,
                                      ao_range=(Z2 - 0.03, Z2 + ROOF_H, 0.90, 0.98, None, 1.0)))

    # ------------------------------------------------------------------
    # D. RICH HALF-TIMBER FRAMING (Ground Floor, Upper Floor, Gable Trusses)
    # ------------------------------------------------------------------
    post_t = 0.16
    stud_t = 0.13
    brace_t = 0.11

    # Ground floor corner posts, sills, wall plates, studs, and X/diagonal braces
    for sx in (-1.0, 1.0):
        for sy in (-1.0, 1.0):
            px = sx * (W * 0.5 - 0.02)
            py = sy * (D * 0.5 - 0.02)
            parent_to_root(add_beam_between(
                f"Post_GF_{sx:+.0f}_{sy:+.0f}",
                (px, py, Z0), (px, py, Z1), post_t, mat_beam_dark
            ))

    # Ground floor 4 wall frames
    for side in range(4):
        if side in (0, 2):  # Front (+Y) and Back (-Y)
            sy = 1.0 if side == 0 else -1.0
            fy = sy * (D * 0.5 + 0.01)
            span = W
            # Bottom sill & middle girt
            parent_to_root(add_beam_between(
                f"Sill_GF_FB_{side}", (-span * 0.5 - 0.05, fy, Z0 + 0.05),
                (span * 0.5 + 0.05, fy, Z0 + 0.05), stud_t, mat_beam_dark
            ))
            parent_to_root(add_beam_between(
                f"Girt_GF_FB_{side}", (-span * 0.5, fy, Z0 + H1 * 0.46),
                (span * 0.5, fy, Z0 + H1 * 0.46), stud_t * 0.9, mat_beam
            ))
            # Intermediate vertical studs (framing door and windows on front wall)
            stud_xs = (-1.85, -0.72, 0.72, 1.85) if side == 0 else (-1.75, 0.0, 1.75)
            for si, xk in enumerate(stud_xs):
                parent_to_root(add_beam_between(
                    f"Stud_GF_FB_{side}_{si}", (xk, fy, Z0 + 0.05), (xk, fy, Z1), stud_t, mat_beam
                ))
            # Diagonal braces at outer bays
            for bsx in (-1.0, 1.0):
                parent_to_root(add_beam_between(
                    f"Brace_GF_FB_{side}_{bsx:+.0f}",
                    (bsx * (span * 0.5 - 0.06), fy, Z0 + 0.12),
                    (bsx * 1.85, fy, Z1 - 0.08),
                    brace_t, mat_beam
                ))
        else:  # Left (-X) and Right (+X)
            sx = 1.0 if side == 1 else -1.0
            fx = sx * (W * 0.5 + 0.01)
            span = D
            parent_to_root(add_beam_between(
                f"Sill_GF_LR_{side}", (fx, -span * 0.5 - 0.05, Z0 + 0.05),
                (fx, span * 0.5 + 0.05, Z0 + 0.05), stud_t, mat_beam_dark
            ))
            parent_to_root(add_beam_between(
                f"Girt_GF_LR_{side}", (fx, -span * 0.5, Z0 + H1 * 0.46),
                (fx, span * 0.5, Z0 + H1 * 0.46), stud_t * 0.9, mat_beam
            ))
            for si, yk in enumerate((-1.55, 0.0, 1.55)):
                parent_to_root(add_beam_between(
                    f"Stud_GF_LR_{side}_{si}", (fx, yk, Z0 + 0.05), (fx, yk, Z1), stud_t, mat_beam
                ))
            for bsy in (-1.0, 1.0):
                parent_to_root(add_beam_between(
                    f"Brace_GF_LR_{side}_{bsy:+.0f}",
                    (fx, bsy * (span * 0.5 - 0.06), Z0 + 0.12),
                    (fx, bsy * 1.55, Z1 - 0.08),
                    brace_t, mat_beam
                ))

    # Upper floor corner posts, studs, girts, and diamond/herringbone bracing
    for sx in (-1.0, 1.0):
        for sy in (-1.0, 1.0):
            px = sx * (W2 * 0.5 - 0.02)
            py = sy * (D2 * 0.5 - 0.02)
            parent_to_root(add_beam_between(
                f"Post_UF_{sx:+.0f}_{sy:+.0f}",
                (px, py, Z1), (px, py, Z2), post_t, mat_beam_dark
            ))

    for side in range(4):
        if side in (0, 2):
            sy = 1.0 if side == 0 else -1.0
            fy = sy * (D2 * 0.5 + 0.01)
            span = W2
            # Top wall plate & mid rail
            parent_to_root(add_beam_between(
                f"Plate_UF_FB_{side}", (-span * 0.5 - 0.08, fy, Z2 - 0.04),
                (span * 0.5 + 0.08, fy, Z2 - 0.04), post_t, mat_beam_dark
            ))
            parent_to_root(add_beam_between(
                f"Rail_UF_FB_{side}", (-span * 0.5, fy, Z1 + 0.65),
                (span * 0.5, fy, Z1 + 0.65), stud_t * 0.88, mat_beam
            ))
            for si, xk in enumerate((-2.15, -0.82, 0.82, 2.15)):
                parent_to_root(add_beam_between(
                    f"Stud_UF_FB_{side}_{si}", (xk, fy, Z1), (xk, fy, Z2), stud_t, mat_beam
                ))
            # Decorative V-braces in the center bay & corner braces
            for bsx in (-1.0, 1.0):
                parent_to_root(add_beam_between(
                    f"Brace_UF_Corner_{side}_{bsx:+.0f}",
                    (bsx * (span * 0.5 - 0.06), fy, Z1 + 0.08),
                    (bsx * 2.15, fy, Z2 - 0.06), brace_t, mat_beam
                ))
                parent_to_root(add_beam_between(
                    f"Brace_UF_Center_{side}_{bsx:+.0f}",
                    (0.0, fy, Z1 + 0.08),
                    (bsx * 0.82, fy, Z1 + 0.65), brace_t * 0.9, mat_beam
                ))
        else:
            sx = 1.0 if side == 1 else -1.0
            fx = sx * (W2 * 0.5 + 0.01)
            span = D2
            parent_to_root(add_beam_between(
                f"Plate_UF_LR_{side}", (fx, -span * 0.5 - 0.08, Z2 - 0.04),
                (fx, span * 0.5 + 0.08, Z2 - 0.04), post_t, mat_beam_dark
            ))
            parent_to_root(add_beam_between(
                f"Rail_UF_LR_{side}", (fx, -span * 0.5, Z1 + 0.68),
                (fx, span * 0.5, Z1 + 0.68), stud_t * 0.88, mat_beam
            ))
            for si, yk in enumerate((-1.65, -0.58, 0.58, 1.65)):
                parent_to_root(add_beam_between(
                    f"Stud_UF_LR_{side}_{si}", (fx, yk, Z1), (fx, yk, Z2), stud_t, mat_beam
                ))
            for bsy in (-1.0, 1.0):
                parent_to_root(add_beam_between(
                    f"Brace_UF_LR_{side}_{bsy:+.0f}",
                    (fx, bsy * (span * 0.5 - 0.06), Z1 + 0.08),
                    (fx, bsy * 1.65, Z2 - 0.06), brace_t, mat_beam
                ))

    # Gable King-Post & Queen-Post Trusses on Left (-X) and Right (+X) Gables
    for sx in (-1.0, 1.0):
        gx = sx * (W2 * 0.5 + 0.02)
        # King post
        parent_to_root(add_beam_between(
            f"Gable_KingPost_{sx:+.0f}", (gx, 0.0, Z2), (gx, 0.0, Z2 + ROOF_H - 0.05),
            stud_t, mat_beam_dark
        ))
        # Collar tie beam mid-gable
        collar_z = Z2 + ROOF_H * 0.46
        collar_y = (D2 * 0.5) * (1.0 - 0.46)
        parent_to_root(add_beam_between(
            f"Gable_Collar_{sx:+.0f}", (gx, -collar_y, collar_z), (gx, collar_y, collar_z),
            stud_t * 0.9, mat_beam
        ))
        # Curved/angled struts from king post base to rafters
        for sy in (-1.0, 1.0):
            parent_to_root(add_beam_between(
                f"Gable_Strut_{sx:+.0f}_{sy:+.0f}",
                (gx, 0.0, Z2 + 0.08),
                (gx, sy * collar_y * 0.95, collar_z),
                brace_t, mat_beam
            ))
            parent_to_root(add_beam_between(
                f"Gable_RafterBeam_{sx:+.0f}_{sy:+.0f}",
                (gx, sy * (D2 * 0.5 + 0.08), Z2 - 0.04),
                (gx, 0.0, Z2 + ROOF_H + 0.02),
                post_t * 0.92, mat_beam_dark
            ))

    # ------------------------------------------------------------------
    # E. MAIN GABLE ROOF + OVERLAPPING COURSED SHINGLES + EXPOSED RAFTERS + BARGEBOARDS
    # ------------------------------------------------------------------
    OVER_X = 0.46  # gable overhang
    OVER_Y = 0.54  # eave overhang
    half_d = D2 * 0.5
    slope = ROOF_H / half_d
    roof_span_x = W2 + OVER_X * 2.0

    for sy in (-1.0, 1.0):
        eave = Vector((0.0, sy * (half_d + OVER_Y), Z2 - OVER_Y * slope))
        ridge = Vector((0.0, 0.0, Z2 + ROOF_H))
        slope_vec = ridge - eave
        slope_len = slope_vec.length
        slope_dir = slope_vec.normalized()
        # Normal pointing outward from the roof slope
        nrm = Vector((0.0, sy * abs(slope_dir.z), abs(slope_dir.y))).normalized()
        ang_x = math.atan2(slope_dir.z, slope_dir.y) if sy < 0 else math.atan2(-slope_dir.z, -slope_dir.y)
        # Use exact rotation matrix for roof plane:
        # Local Y runs from eave to ridge (or vice versa), local X along roof width, local Z along nrm
        y_axis = (ridge - eave).normalized() if sy < 0 else (eave - ridge).normalized()
        x_axis = Vector((1.0, 0.0, 0.0))
        z_axis = x_axis.cross(y_axis).normalized()
        rot_mat = Matrix((x_axis, y_axis, z_axis)).transposed()
        rot_eul = rot_mat.to_euler('XYZ')

        center = (eave + ridge) * 0.5 + z_axis * 0.08
        parent_to_root(add_rounded_box(
            f"RoofSlope_Main_{sy:+.0f}",
            roof_span_x, slope_len + 0.18, 0.18, mat_roof,
            loc=center, rot=rot_eul, bevel=0.035, segs=2, tile=1.55
        ))

        # Exposed rafter tails & purlins under the eaves
        n_rafters = 9
        for ri in range(n_rafters):
            rx = -roof_span_x * 0.5 + 0.28 + ri * (roof_span_x - 0.56) / (n_rafters - 1)
            r_start = Vector((rx, sy * (half_d - 0.15), Z2 + 0.15 * slope - 0.05))
            r_end = Vector((rx, sy * (half_d + OVER_Y + 0.08), Z2 - (OVER_Y + 0.08) * slope - 0.05))
            parent_to_root(add_beam_between(
                f"RafterTail_{sy:+.0f}_{ri}", r_start, r_end, 0.11, mat_beam_dark
            ))

        # Carved bargeboards at both gable ends
        for sx in (-1.0, 1.0):
            bx = sx * (roof_span_x * 0.5 - 0.06)
            b_eave = Vector((bx, sy * (half_d + OVER_Y + 0.06), Z2 - (OVER_Y + 0.06) * slope + 0.04))
            b_ridge = Vector((bx, 0.0, Z2 + ROOF_H + 0.08))
            parent_to_root(add_beam_between(
                f"Bargeboard_{sx:+.0f}_{sy:+.0f}", b_eave, b_ridge, 0.15, mat_beam_dark
            ))

    # Heavy timber ridge beam and carved gable finials
    parent_to_root(add_cylinder(
        "Roof_RidgeRoll", 0.12, 0.12, roof_span_x + 0.16, 10, mat_beam_dark,
        loc=(0.0, 0.0, Z2 + ROOF_H + 0.11), rot=(0.0, math.pi * 0.5, 0.0), tile=1.4
    ))
    n_crest = 11
    for ki in range(n_crest):
        kx = -roof_span_x * 0.5 + 0.30 + ki * (roof_span_x - 0.60) / (n_crest - 1)
        parent_to_root(add_rounded_box(
            f"RidgeTile_{ki}", 0.36, 0.24, 0.12, mat_beam,
            loc=(kx, 0.0, Z2 + ROOF_H + 0.14), bevel=0.025, segs=2, tile=1.2
        ))
    # Gable spire finials at both ends of the ridge
    for sx in (-1.0, 1.0):
        fx = sx * (roof_span_x * 0.5 + 0.02)
        parent_to_root(add_cylinder(
            f"GableFinial_{sx:+.0f}", 0.09, 0.03, 0.62, 8, mat_beam_dark,
            loc=(fx, 0.0, Z2 + ROOF_H + 0.34), tile=1.0
        ))
        parent_to_root(add_cylinder(
            f"GableFinialCap_{sx:+.0f}", 0.07, 0.0, 0.18, 8, mat_gold,
            loc=(fx, 0.0, Z2 + ROOF_H + 0.70), tile=1.0
        ))

    # ------------------------------------------------------------------
    # F. FRONT DORMER WINDOW ON THE ROOF (+Y slope)
    # ------------------------------------------------------------------
    dorm_w = 1.45
    dorm_d = 1.35
    dorm_h = 1.15
    dorm_y = half_d * 0.44
    dorm_z = Z2 + ROOF_H * 0.38
    parent_to_root(add_rounded_box(
        "Dormer_Body", dorm_w, dorm_d, dorm_h, mat_plaster_warm,
        loc=(0.0, dorm_y, dorm_z), bevel=0.04, segs=2, tile=1.4
    ))
    # Dormer corner posts & gable beams
    for sx in (-1.0, 1.0):
        parent_to_root(add_beam_between(
            f"Dormer_Post_{sx:+.0f}",
            (sx * (dorm_w * 0.5 - 0.02), dorm_y + dorm_d * 0.5, dorm_z - dorm_h * 0.5),
            (sx * (dorm_w * 0.5 - 0.02), dorm_y + dorm_d * 0.5, dorm_z + dorm_h * 0.5),
            0.12, mat_beam_dark
        ))
        # Dormer mini-roof slope
        d_eave = Vector((sx * (dorm_w * 0.5 + 0.22), dorm_y + 0.08, dorm_z + dorm_h * 0.36))
        d_ridge = Vector((0.0, dorm_y + 0.08, dorm_z + dorm_h * 0.5 + 0.48))
        d_len = (d_ridge - d_eave).length
        d_ang = math.atan2(d_ridge.z - d_eave.z, abs(d_eave.x)) * sx
        parent_to_root(add_rounded_box(
            f"Dormer_Roof_{sx:+.0f}", d_len + 0.14, dorm_d + 0.42, 0.10, mat_roof,
            loc=((d_eave + d_ridge) * 0.5 + Vector((0, 0.0, 0.04))),
            rot=(0.0, d_ang, 0.0), bevel=0.02, segs=1, tile=1.3
        ))
    # Dormer glowing window
    parent_to_root(add_rounded_box(
        "Dormer_WindowPane", 0.72, 0.06, 0.76, mat_win_lit,
        loc=(0.0, dorm_y + dorm_d * 0.5 + 0.02, dorm_z + 0.04), bevel=0.015, segs=1
    ))
    parent_to_root(add_rounded_box(
        "Dormer_WindowSill", 0.96, 0.20, 0.08, mat_stone,
        loc=(0.0, dorm_y + dorm_d * 0.5 + 0.08, dorm_z - 0.38), bevel=0.015, segs=1
    ))
    for bar in ((0.0, 0.0, 0.06, 0.76), (0.0, 0.0, 0.72, 0.06),
                (-0.38, 0.0, 0.08, 0.82), (0.38, 0.0, 0.08, 0.82),
                (0.0, 0.39, 0.84, 0.08)):
        parent_to_root(add_rounded_box(
            f"Dormer_Bar_{bar[0]:.2f}_{bar[1]:.2f}", bar[2], 0.08, bar[3], mat_beam_dark,
            loc=(bar[0], dorm_y + dorm_d * 0.5 + 0.05, dorm_z + 0.04 + bar[1]), bevel=0.01, segs=1
        ))

    # ------------------------------------------------------------------
    # G. TALL STONE CHIMNEY STACK WITH CORBELS & CHIMNEY POTS
    # ------------------------------------------------------------------
    ch_x = W * 0.5 + 0.18
    ch_y = -D * 0.22
    # Base breast rising from foundation through roof
    parent_to_root(add_rounded_box(
        "Chimney_Base", 0.92, 1.18, 3.20, mat_stone,
        loc=(ch_x, ch_y, 1.55), bevel=0.045, segs=2, tile=1.35,
        ao_range=(-1.60, 1.60, 0.65, 1.0, None, 1.0)
    ))
    parent_to_root(add_rounded_box(
        "Chimney_MidShaft", 0.76, 0.92, 2.80, mat_stone,
        loc=(ch_x - 0.04, ch_y, 4.30), bevel=0.04, segs=2, tile=1.35
    ))
    parent_to_root(add_rounded_box(
        "Chimney_UpperStack", 0.66, 0.78, 2.35, mat_stone,
        loc=(ch_x - 0.08, ch_y, 6.45), bevel=0.035, segs=2, tile=1.35
    ))
    # Stepped stone necking & crown cap
    parent_to_root(add_rounded_box(
        "Chimney_Band1", 0.88, 1.04, 0.14, mat_stone_dark,
        loc=(ch_x - 0.04, ch_y, 3.12), bevel=0.025, segs=1, tile=1.2
    ))
    parent_to_root(add_rounded_box(
        "Chimney_CrownLower", 0.80, 0.92, 0.14, mat_stone_dark,
        loc=(ch_x - 0.08, ch_y, 7.52), bevel=0.025, segs=1, tile=1.2
    ))
    parent_to_root(add_rounded_box(
        "Chimney_CrownCap", 0.88, 1.00, 0.16, mat_stone,
        loc=(ch_x - 0.08, ch_y, 7.66), bevel=0.03, segs=2, tile=1.2
    ))
    # Twin terracotta chimney pots
    for py_off in (-0.20, 0.20):
        parent_to_root(add_cylinder(
            f"Chimney_Pot_{py_off:+.2f}", 0.13, 0.11, 0.46, 10, mat_roof_trim,
            loc=(ch_x - 0.08, ch_y + py_off, 7.94), tile=1.0
        ))
        parent_to_root(add_cylinder(
            f"Chimney_PotRim_{py_off:+.2f}", 0.15, 0.15, 0.07, 10, mat_roof,
            loc=(ch_x - 0.08, ch_y + py_off, 8.16), tile=1.0
        ))

    # ------------------------------------------------------------------
    # H. FRONT ENTRY DOOR, TIMBER PORCH CANOPY, STONE STEPS & LANTERN
    # ------------------------------------------------------------------
    door_y = D * 0.5
    # Recessed dark timber door frame & planked door leaf
    parent_to_root(add_rounded_box(
        "Door_Leaf", 1.06, 0.11, 2.04, mat_planks_dark,
        loc=(0.0, door_y + 0.05, Z0 + 1.02), bevel=0.02, segs=2, tile=1.2, rot90=True
    ))
    # Vertical plank battens on the door
    for di in range(-2, 3):
        parent_to_root(add_rounded_box(
            f"Door_PlankSeam_{di}", 0.025, 0.03, 1.96, mat_beam_dark,
            loc=(di * 0.21, door_y + 0.10, Z0 + 1.02), bevel=0.005, segs=1
        ))
    # Heavy timber jambs & arched lintel
    for sx in (-1.0, 1.0):
        parent_to_root(add_rounded_box(
            f"Door_Jamb_{sx:+.0f}", 0.16, 0.22, 2.14, mat_beam_dark,
            loc=(sx * 0.60, door_y + 0.08, Z0 + 1.07), bevel=0.02, segs=1, tile=1.3, rot90=True
        ))
    parent_to_root(add_rounded_box(
        "Door_Lintel", 1.48, 0.26, 0.20, mat_beam_dark,
        loc=(0.0, door_y + 0.10, Z0 + 2.12), bevel=0.025, segs=2, tile=1.3
    ))
    # Wrought-iron strap hinges & ring handle
    for hz in (Z0 + 0.52, Z0 + 1.54):
        parent_to_root(add_rounded_box(
            f"Door_Hinge_{hz:.2f}", 0.68, 0.03, 0.07, mat_iron,
            loc=(-0.18, door_y + 0.11, hz), bevel=0.008, segs=1
        ))
    parent_to_root(add_cylinder(
        "Door_HandlePlate", 0.065, 0.065, 0.03, 10, mat_iron,
        loc=(0.34, door_y + 0.115, Z0 + 1.02), rot=(math.pi * 0.5, 0.0, 0.0)
    ))
    parent_to_root(add_cylinder(
        "Door_KnockerRing", 0.05, 0.05, 0.04, 10, mat_gold,
        loc=(0.34, door_y + 0.14, Z0 + 0.98), rot=(math.pi * 0.5, 0.0, 0.0)
    ))

    # Two-tier stone entry steps with cheek blocks
    parent_to_root(add_rounded_box(
        "Step_Upper", 1.72, 0.68, 0.26, mat_stone,
        loc=(0.0, door_y + 0.36, 0.26), bevel=0.035, segs=2, tile=1.3
    ))
    parent_to_root(add_rounded_box(
        "Step_Lower", 2.02, 1.05, 0.20, mat_stone_dark,
        loc=(0.0, door_y + 0.58, 0.08), bevel=0.035, segs=2, tile=1.3
    ))

    # Pitched timber entry porch canopy above the door (under the jetty)
    porch_w = 1.96
    porch_d = 0.88
    porch_z = Z0 + 2.38
    parent_to_root(add_rounded_box(
        "Porch_Hood", porch_w, porch_d, 0.11, mat_roof,
        loc=(0.0, door_y + porch_d * 0.5 + 0.04, porch_z),
        rot=(-0.32, 0.0, 0.0), bevel=0.02, segs=1, tile=1.3
    ))
    for sx in (-1.0, 1.0):
        parent_to_root(add_beam_between(
            f"Porch_Brace_{sx:+.0f}",
            (sx * 0.78, door_y + 0.06, porch_z - 0.52),
            (sx * 0.78, door_y + porch_d - 0.06, porch_z - 0.08),
            0.10, mat_beam_dark
        ))

    # Hanging Tavern/Inn Sign + Wrought Iron Lantern on the front facade
    sign_x = 1.08
    sign_y = door_y + 0.42
    sign_z = Z0 + 2.28
    parent_to_root(add_beam_between(
        "Sign_Arm", (sign_x, door_y + 0.02, sign_z), (sign_x, sign_y + 0.48, sign_z),
        0.07, mat_iron
    ))
    parent_to_root(add_beam_between(
        "Sign_Brace", (sign_x, door_y + 0.02, sign_z - 0.38), (sign_x, sign_y + 0.28, sign_z),
        0.045, mat_iron
    ))
    parent_to_root(add_rounded_box(
        "Sign_Board", 0.06, 0.68, 0.48, mat_planks,
        loc=(sign_x, sign_y + 0.16, sign_z - 0.32), bevel=0.015, segs=1, tile=1.1
    ))
    parent_to_root(add_rounded_box(
        "Sign_Emblem", 0.075, 0.34, 0.24, mat_gold,
        loc=(sign_x, sign_y + 0.16, sign_z - 0.32), bevel=0.01, segs=1
    ))

    # Warm glowing wall lantern on the left side of the door
    lant_x = -0.92
    lant_y = door_y + 0.34
    lant_z = Z0 + 1.88
    parent_to_root(add_beam_between(
        "WallLantern_Arm", (lant_x, door_y + 0.02, lant_z + 0.20),
        (lant_x, lant_y + 0.06, lant_z + 0.20), 0.045, mat_iron
    ))
    parent_to_root(add_beam_between(
        "WallLantern_Bracket", (lant_x, door_y + 0.02, lant_z - 0.04),
        (lant_x, lant_y - 0.02, lant_z + 0.20), 0.035, mat_iron
    ))
    parent_to_root(add_cylinder(
        "WallLantern_Cap", 0.14, 0.03, 0.10, 8, mat_iron,
        loc=(lant_x, lant_y, lant_z + 0.09)
    ))
    parent_to_root(add_cylinder(
        "WallLantern_Core", 0.075, 0.09, 0.20, 8, mat_win_lit,
        loc=(lant_x, lant_y, lant_z - 0.05)
    ))
    parent_to_root(add_cylinder(
        "WallLantern_Base", 0.06, 0.095, 0.06, 8, mat_iron,
        loc=(lant_x, lant_y, lant_z - 0.17)
    ))

    # ------------------------------------------------------------------
    # I. GLAZED MULLIONED WINDOWS, SHUTTERS & FLOWER BOXES
    # ------------------------------------------------------------------
    def build_window(tag, wx, wy, wz, face_dir, win_w=0.92, win_h=1.02,
                     shutter=True, flowerbox=False, lit=True):
        """
        face_dir: 0 = Front (+Y), 2 = Back (-Y), 1 = Right (+X), 3 = Left (-X)
        """
        w_root = bpy.data.objects.new(f"WinGroup_{tag}", None)
        w_root.location = Vector((wx, wy, wz))
        rot_z = {0: 0.0, 2: math.pi, 1: -math.pi * 0.5, 3: math.pi * 0.5}[face_dir]
        w_root.rotation_euler = Euler((0.0, 0.0, rot_z), 'XYZ')
        w_root.parent = root
        bpy.context.collection.objects.link(w_root)

        def w_child(o):
            if o is not None:
                o.parent = w_root
            return o

        # Glowing glass pane (+Y local is outward from wall)
        w_child(add_rounded_box(
            f"WinPane_{tag}", win_w, 0.06, win_h,
            mat_win_lit if lit else mat_win_warm,
            loc=(0.0, 0.03, 0.0), bevel=0.015, segs=1
        ))
        # Outer timber frame & mullions
        ft = 0.085
        frames = [
            (0.0,  win_h * 0.5 + ft * 0.35, win_w + ft * 1.8, ft, 0.11),  # top lintel
            (0.0, -win_h * 0.5 - ft * 0.35, win_w + ft * 1.8, ft, 0.11),  # bottom rail
            (-win_w * 0.5 - ft * 0.35, 0.0, ft, win_h + ft, 0.10),        # left jamb
            ( win_w * 0.5 + ft * 0.35, 0.0, ft, win_h + ft, 0.10),        # right jamb
            (0.0, 0.0, 0.055, win_h, 0.08),                               # center vertical mullion
            (0.0, 0.06, win_w, 0.055, 0.08),                              # horizontal transom
        ]
        for fi, (fx, fz, sx_f, sz_f, sy_f) in enumerate(frames):
            w_child(add_rounded_box(
                f"WinFrame_{tag}_{fi}", sx_f, sy_f, sz_f, mat_beam_dark,
                loc=(fx, 0.06, fz), bevel=0.01, segs=1, tile=1.2
            ))
        # Stone sill
        w_child(add_rounded_box(
            f"WinSill_{tag}", win_w + 0.30, 0.24, 0.09, mat_stone,
            loc=(0.0, 0.10, -win_h * 0.5 - 0.09), bevel=0.02, segs=1, tile=1.3
        ))
        # Louvred/planked wooden shutters swung open on either side
        if shutter:
            sh_w = win_w * 0.48
            for sx in (-1.0, 1.0):
                w_child(add_rounded_box(
                    f"WinShutter_{tag}_{sx:+.0f}", sh_w, 0.05, win_h + 0.04, mat_planks,
                    loc=(sx * (win_w * 0.5 + sh_w * 0.5 + 0.08), 0.07, 0.0),
                    rot=(0.0, 0.0, -sx * 0.28), bevel=0.012, segs=1, tile=1.1, rot90=True
                ))
        # Window flower box with lush greenery & bright blossoms
        if flowerbox:
            fb_z = -win_h * 0.5 - 0.19
            w_child(add_rounded_box(
                f"WinFlowerBox_{tag}", win_w + 0.18, 0.26, 0.18, mat_planks_dark,
                loc=(0.0, 0.15, fb_z), bevel=0.02, segs=1, tile=1.1
            ))
            # Foliage & flower puffs inside the box
            fl_mats = (mat_flower_red, mat_flower_gold, mat_flower_blue)
            for fi in range(5):
                fx = -win_w * 0.40 + fi * (win_w * 0.80) / 4.0
                w_child(add_rounded_box(
                    f"WinBoxBush_{tag}_{fi}", 0.22, 0.20, 0.16, mat_bush_green,
                    loc=(fx, 0.15, fb_z + 0.11), bevel=0.06, segs=2
                ))
                w_child(add_rounded_box(
                    f"WinBoxBloom_{tag}_{fi}", 0.11, 0.11, 0.10, fl_mats[fi % 3],
                    loc=(fx, 0.18, fb_z + 0.19), bevel=0.035, segs=2
                ))

    # Ground floor windows (Front, Left, Back)
    for wx in (-1.58, 1.58):
        build_window(f"GF_Front_{wx:+.1f}", wx, D * 0.5, Z0 + 1.52, 0,
                     win_w=0.84, win_h=0.94, shutter=True, flowerbox=True, lit=True)
    for wy in (-1.10, 1.10):
        build_window(f"GF_Left_{wy:+.1f}", -W * 0.5, wy, Z0 + 1.52, 3,
                     win_w=0.84, win_h=0.92, shutter=True, flowerbox=False, lit=True)
    build_window("GF_Back", -1.25, -D * 0.5, Z0 + 1.52, 2,
                 win_w=0.88, win_h=0.92, shutter=True, flowerbox=False, lit=True)

    # Upper floor windows (Front, Left, Right, Back) + Gable Attic Windows
    for wx in (-1.50, 0.0, 1.50):
        build_window(f"UF_Front_{wx:+.1f}", wx, D2 * 0.5, Z1 + 1.15, 0,
                     win_w=0.84 if wx != 0 else 0.96, win_h=0.94,
                     shutter=(wx != 0), flowerbox=(wx == 0), lit=True)
    for wy in (-1.12, 1.12):
        build_window(f"UF_Left_{wy:+.1f}", -W2 * 0.5, wy, Z1 + 1.15, 3,
                     win_w=0.80, win_h=0.90, shutter=True, flowerbox=False, lit=True)
    build_window("UF_Right_Front", W2 * 0.5, 1.15, Z1 + 1.15, 1,
                 win_w=0.80, win_h=0.90, shutter=True, flowerbox=False, lit=True)
    for wx in (-1.40, 1.40):
        build_window(f"UF_Back_{wx:+.1f}", wx, -D2 * 0.5, Z1 + 1.15, 2,
                     win_w=0.82, win_h=0.90, shutter=True, flowerbox=False, lit=False)

    # Gable attic lancet windows
    build_window("Gable_Left_Attic", -W2 * 0.5, 0.0, Z2 + ROOF_H * 0.25, 3,
                 win_w=0.64, win_h=0.72, shutter=False, flowerbox=False, lit=True)

    # ------------------------------------------------------------------
    # J. SIDE TIMBER PERGOLA / MERCHANT AWNING & STACKED FIREWOOD SHED (-X side)
    # ------------------------------------------------------------------
    # Striped cloth merchant awning on the front-left corner (+Y / -X)
    awn_x = -W * 0.5 - 0.95
    awn_y = 0.45
    awn_w = 1.75
    awn_d = 2.65
    awn_z_hi = Z0 + 2.38
    awn_z_lo = Z0 + 1.88
    # Timber posts supporting the side awning
    for py in (awn_y - awn_d * 0.44, awn_y + awn_d * 0.44):
        parent_to_root(add_beam_between(
            f"Awning_Post_{py:+.2f}",
            (awn_x - awn_w * 0.42, py, 0.0),
            (awn_x - awn_w * 0.42, py, awn_z_lo),
            0.12, mat_beam_dark
        ))
        parent_to_root(add_rounded_box(
            f"Awning_PostBase_{py:+.2f}", 0.24, 0.24, 0.22, mat_stone,
            loc=(awn_x - awn_w * 0.42, py, 0.11), bevel=0.03, segs=1
        ))
        parent_to_root(add_beam_between(
            f"Awning_Rafter_{py:+.2f}",
            (-W * 0.5, py, awn_z_hi),
            (awn_x - awn_w * 0.52, py, awn_z_lo - 0.05),
            0.10, mat_beam
        ))
    parent_to_root(add_beam_between(
        "Awning_FrontPlate",
        (awn_x - awn_w * 0.42, awn_y - awn_d * 0.48, awn_z_lo),
        (awn_x - awn_w * 0.42, awn_y + awn_d * 0.48, awn_z_lo),
        0.11, mat_beam_dark
    ))
    # Alternating red & cream cloth stripes on the awning roof
    n_stripes = 7
    stripe_len = awn_d / n_stripes
    awn_tilt = math.atan2(awn_z_hi - awn_z_lo, awn_w)
    for si in range(n_stripes):
        sy_pos = (awn_y - awn_d * 0.5) + (si + 0.5) * stripe_len
        parent_to_root(add_rounded_box(
            f"Awning_Stripe_{si}",
            awn_w + 0.18, stripe_len + 0.02, 0.055,
            mat_linen_red if (si % 2 == 0) else mat_linen_cream,
            loc=(-W * 0.5 - awn_w * 0.48, sy_pos, (awn_z_hi + awn_z_lo) * 0.5 + 0.04),
            rot=(0.0, -awn_tilt, 0.0), bevel=0.015, segs=1, tile=1.2
        ))

    # Stacked firewood log pile under the back-left eaves
    wp_x = -W * 0.5 - 0.42
    wp_y = -1.55
    mat_bark = get_or_create_material("bark_pine", 0xC8B8A8, rough=0.92, outline=1.0)
    mat_log_end = get_or_create_material("planks", 0xD2B084, rough=0.90, outline=1.0)
    for layer_idx in range(4):
        n_logs = 5 - layer_idx
        for li in range(n_logs):
            ly = wp_y + (li - (n_logs - 1) * 0.5) * 0.22 + rng.uniform(-0.015, 0.015)
            lz = 0.11 + layer_idx * 0.19
            lr = 0.10 + rng.uniform(-0.01, 0.01)
            llen = 0.88 + rng.uniform(-0.04, 0.04)
            parent_to_root(add_cylinder(
                f"Firewood_{layer_idx}_{li}", lr, lr, llen, 8, mat_bark,
                loc=(wp_x, ly, lz), rot=(0.0, math.pi * 0.5, rng.uniform(-0.04, 0.04)),
                cap_ends=True, tile=0.9, rot90=True
            ))

    # ------------------------------------------------------------------
    # K. STONE WELL, WOODEN FENCE, COBBLESTONE PATH & YARD VIGNETTE
    # ------------------------------------------------------------------
    # Charming stone well with shingled canopy to the front-right of the house
    well_x = 4.45
    well_y = 2.65
    parent_to_root(add_cylinder(
        "Well_Curb", 0.92, 0.88, 0.78, 14, mat_stone,
        loc=(well_x, well_y, 0.39), cap_ends=True, tile=1.2
    ))
    parent_to_root(add_cylinder(
        "Well_Rim", 0.98, 0.98, 0.12, 14, mat_stone_dark,
        loc=(well_x, well_y, 0.78), cap_ends=True, tile=1.2
    ))
    for sx in (-0.82, 0.82):
        parent_to_root(add_beam_between(
            f"Well_Post_{sx:+.2f}",
            (well_x + sx, well_y, 0.75), (well_x + sx, well_y, 2.28),
            0.13, mat_beam_dark
        ))
    parent_to_root(add_cylinder(
        "Well_Spindle", 0.07, 0.07, 1.68, 8, mat_beam,
        loc=(well_x, well_y, 1.65), rot=(0.0, math.pi * 0.5, 0.0), tile=1.0
    ))
    for sy in (-1.0, 1.0):
        parent_to_root(add_rounded_box(
            f"Well_Roof_{sy:+.0f}", 2.15, 0.88, 0.08, mat_roof,
            loc=(well_x, well_y + sy * 0.34, 2.32),
            rot=(-sy * 0.54, 0.0, 0.0), bevel=0.02, segs=1, tile=1.2
        ))

    # Split-rail wooden fence enclosing the cottage yard
    fence_posts = [
        (-5.6, -3.8), (-5.6, -1.2), (-5.6, 1.4), (-5.6, 3.8),
        (-3.2, 4.4), (-1.45, 4.4),
        (1.65, 4.4), (3.8, 4.4), (5.8, 4.0), (6.2, 1.6), (6.0, -1.4), (5.6, -3.8)
    ]
    for pi, (fx, fy) in enumerate(fence_posts):
        parent_to_root(add_cylinder(
            f"Fence_Post_{pi}", 0.085, 0.07, 1.18, 7, mat_beam_dark,
            loc=(fx, fy, 0.56),
            rot=(rng.uniform(-0.03, 0.03), rng.uniform(-0.03, 0.03), rng.uniform(0, 3.14)),
            tile=1.1, rot90=True
        ))
    fence_segments = [(0, 1), (1, 2), (2, 3), (3, 4), (4, 5), (6, 7), (7, 8), (8, 9), (9, 10), (10, 11)]
    for a_i, b_i in fence_segments:
        ax, ay = fence_posts[a_i]
        bx, by = fence_posts[b_i]
        for rz in (0.44, 0.88):
            parent_to_root(add_beam_between(
                f"Fence_Rail_{a_i}_{b_i}_{rz:.2f}",
                (ax, ay, rz), (bx, by, rz), 0.075, mat_beam
            ))

    # Freestanding wrought-iron street lantern by the front gate
    lamp_x = -2.85
    lamp_y = 4.65
    parent_to_root(add_cylinder(
        "StreetLamp_Base", 0.15, 0.11, 0.22, 8, mat_iron, loc=(lamp_x, lamp_y, 0.11)
    ))
    parent_to_root(add_cylinder(
        "StreetLamp_Pole", 0.06, 0.042, 2.75, 8, mat_iron, loc=(lamp_x, lamp_y, 1.38)
    ))
    parent_to_root(add_beam_between(
        "StreetLamp_Arm", (lamp_x, lamp_y, 2.65), (lamp_x + 0.48, lamp_y, 2.65), 0.04, mat_iron
    ))
    parent_to_root(add_cylinder(
        "StreetLamp_Cap", 0.18, 0.04, 0.14, 8, mat_iron, loc=(lamp_x + 0.46, lamp_y, 2.52)
    ))
    parent_to_root(add_cylinder(
        "StreetLamp_Glow", 0.10, 0.12, 0.26, 8, mat_win_lit, loc=(lamp_x + 0.46, lamp_y, 2.34)
    ))
    parent_to_root(add_cylinder(
        "StreetLamp_Bottom", 0.08, 0.12, 0.08, 8, mat_iron, loc=(lamp_x + 0.46, lamp_y, 2.18)
    ))

    # Stepping stones leading from the road to the front steps
    step_stones = [
        (0.0, 3.65, 0.82, 0.56),
        (0.12, 4.42, 0.76, 0.54),
        (-0.08, 5.18, 0.84, 0.58),
        (0.06, 5.95, 0.78, 0.52),
        (-0.10, 6.72, 0.86, 0.60),
    ]
    for si, (sx, sy, sw, sd) in enumerate(step_stones):
        parent_to_root(add_rounded_box(
            f"SteppingStone_{si}", sw, sd, 0.09, mat_stone,
            loc=(sx, sy, 0.035), rot=(0.0, 0.0, rng.uniform(-0.12, 0.12)),
            bevel=0.025, segs=2, tile=1.3
        ))

    return root


# ==============================================================================
# 3. EXPORT BLENDER SCENE TO ENGINE-COMPATIBLE NUMPY ARCHIVE
# ==============================================================================

def export_bpy_scene_to_npz(out_path):
    """
    Evaluate all mesh objects in the Blender scene via `bpy.context.evaluated_depsgraph_get()`,
    convert Blender coordinates (X right, +Y front, +Z up) into Ashfall engine coordinates
    (X right, +Y up, +Z front), and save vertices, normals, UVs, vertex colors, and material
    properties to `out_path`.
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
            # Blender -> Ashfall coordinate transform:
            #   ash_x =  bl_x
            #   ash_y =  bl_z  (height up)
            #   ash_z =  bl_y  (depth front)
            # Handedness flips when swapping Y and Z, so reverse triangle winding (0, 2, 1)!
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
                vi += 1

        mat = obj.data.materials[0] if obj.data.materials else None
        layer_name = mat.get("ash_layer", "plaster") if mat else "plaster"
        tint = tuple(mat.get("ash_tint", (1.0, 1.0, 1.0))) if mat else (1.0, 1.0, 1.0)
        rough = float(mat.get("ash_rough", 0.9)) if mat else 0.9
        metal = float(mat.get("ash_metal", 0.0)) if mat else 0.0
        emissive = float(mat.get("ash_emissive", 0.0)) if mat else 0.0
        wind = float(mat.get("ash_wind", 0.0)) if mat else 0.0
        outline = float(mat.get("ash_outline", 1.0)) if mat else 1.0

        # Apply material tint into vertex color (in sRGB, just like Ashfall's MeshBuilder)
        col *= np.array(tint, dtype=np.float32)[None, :]

        records.append({
            "name": obj.name,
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

    np.savez_compressed(out_path, objects=np.array(records, dtype=object))
    total_tris = sum(len(r["pos"]) // 3 for r in records)
    print(f"[bpy] Exported {len(records)} Blender mesh objects ({total_tris:,} triangles) -> {out_path}")


def main():
    argv = sys.argv
    if "--" in argv:
        argv = argv[argv.index("--") + 1:]
    else:
        argv = argv[1:]

    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default="bpy_scene.npz", help="Output .npz geometry archive")
    parser.add_argument("--blend", default="", help="Optional .blend file to save")
    parser.add_argument("--pak", default="", help="Optional Ashfall ASHM .pak file to export")
    parser.add_argument("--asset-name", default="ashfall_house_hero", help="Mesh name inside the ASHM .pak")
    args = parser.parse_args(argv)

    reset_scene()
    build_showcase_house(origin=(0.0, 0.0, 0.0), yaw=0.0)

    if args.blend:
        bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(args.blend))
        print(f"[bpy] Saved Blender file -> {args.blend}")

    export_bpy_scene_to_npz(args.out)

    if args.pak:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import bpy_asset_kit
        bpy_asset_kit.export_ashm_pak(args.pak, asset_name=args.asset_name)


if __name__ == "__main__":
    main()
