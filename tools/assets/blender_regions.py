#!/usr/bin/env python3
"""Ashfall regional kit. Build in Blender CI and export reusable, ground-centred meshes."""
import argparse
import math
import os
import random
import sys

import bmesh
import bpy
import numpy as np
from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bpy_asset_kit import (add_beam_between, add_rounded_box,
                           create_mesh_object, evaluate_scene_records,
                           export_ashfall_mesh, get_material, get_preset_material,
                           reset_scene)


def box(name, xyz, size, mat, bevel=0.0, **kw):
    return add_rounded_box(name, *size, mat, loc=xyz, bevel=bevel, segs=1, **kw)


def beam(name, a, b, width, mat):
    return add_beam_between(name, a, b, width, mat, bevel=0)


def poly(name, points, faces, mat, tile=1.4, closed=True):
    bm = bmesh.new()
    vs = [bm.verts.new(p) for p in points]
    for f in faces:
        bm.faces.new([vs[i] for i in f])
    return create_mesh_object(name, bm, mat, auto_uv_tile=tile, recalc_normals=closed)


def profile(name, section, start, end, mat, along_y=True, tile=1.4):
    """Extrude a cross-section in XZ (or YZ). Used for solid roofs and arched panels."""
    pts = [(x, y, z) if along_y else (y, x, z) for y in (start, end) for x, z in section]
    n = len(section)
    return poly(name, pts, [tuple(range(n)), tuple(range(n, 2*n))] +
                [(i, (i+1) % n, n+(i+1) % n, n+i) for i in range(n)], mat, tile)


def arch(name, x, y, base, width, height, mat):
    r = width / 2
    section = [(-r, 0), (r, 0)] + [(r*math.cos(i*math.pi/8), height-r+r*math.sin(i*math.pi/8))
                                    for i in range(9)]
    return profile(name, [(x+u, base+v) for u, v in section], y, y+0.05, mat)


def door(x, y, z, wood, trim, iron):
    arch('Door surround', x, y, z, 1.23, 2.09, trim)
    arch('Oak door', x, y+0.045, z, 0.97, 1.96, wood)
    for h in (0.42, 1.36):
        box('Strap hinge', (x-0.19, y+0.106, z+h), (0.53, 0.03, 0.055), iron)
    box('Latch', (x+0.29, y+0.13, z+0.93), (0.13, 0.055, 0.08), iron, 0.014)


def window(x, y, z, w, h, trim, shutters, glass):
    box('Window frame', (x, y+0.045, z), (w+0.17, 0.13, h+0.17), trim, 0.018)
    box('Glass', (x, y+0.108, z), (w, 0.024, h), glass)
    box('Mullion', (x, y+0.134, z), (0.05, 0.048, h), trim)
    box('Transom', (x, y+0.144, z+0.018), (w, 0.05, 0.052), trim)
    box('Sill', (x, y+0.102, z-h/2-0.10), (w+0.27, 0.28, 0.075), trim, 0.015)
    if shutters:
        for s in (-1, 1):
            sx = x+s*(0.13+w*0.71)
            box('Shutter', (sx, y+0.055, z), (w*0.40, 0.10, h+0.05), shutters, 0.012)
            box('Shutter brace', (sx, y+0.113, z-0.19*h), (w*0.39, 0.035, 0.06), trim)


def chimney(x, y, bottom, top, stone, cap):
    box('Chimney stack', (x, y, (top+bottom)/2), (0.60, 0.64, top-bottom), stone, 0.045)
    box('Chimney crown', (x, y, top), (0.77, 0.79, 0.16), cap, 0.024)
    box('Flue', (x, y, top+0.087), (0.38, 0.40, 0.024), get_material('flat', 0x343238))


def inn():
    stone, beam_mat, wood, iron, glass = [get_preset_material(n) for n in
                                          ('stone', 'beam', 'planks', 'iron', 'win_lit')]
    walls = get_preset_material('plaster')
    slate = get_preset_material('roof', tint=0xD6DEFF)
    lacquer = get_preset_material('planks', tint=0x83C6C0)
    gold = get_preset_material('gold')
    box('Coursed foundation', (0, 0, 0.10), (5.65, 5.23, 0.55), stone, 0.045)
    box('Lower floor', (0, 0, 1.62), (5.5, 5.1, 2.5), walls, 0.045,
        ao_range=(-1.25, 1.25, 0.76, 1, 1.25, 0.9))
    box('Jettied upper floor', (0, 0, 3.90), (5.82, 5.37, 2.10), walls, 0.04,
        ao_range=(-1.05, 1.05, 0.8, 1, 1.05, 0.92))
    for side in (-1, 1):
        y = side*2.69
        box('Jetty beam', (0, y, 2.86), (5.92, 0.23, 0.24), beam_mat, 0.021)
        for x in (-2.65, -0.76, 0.76, 2.65):
            beam('Lower post', (x, side*2.56, 0.36), (x, side*2.56, 2.79), 0.16, beam_mat)
            box('Jetty corbel', (x, side*2.62, 2.65), (0.16, 0.33, 0.25), beam_mat, 0.02)
        for x in (-2.85, -1.04, 1.04, 2.85):
            beam('Upper post', (x, y, 2.86), (x, y, 4.96), 0.14, beam_mat)
        for x in (-2.8, 2.8):
            beam('Knee brace', (x, y, 2.96), (x*0.69, y, 3.52), 0.112, beam_mat)
    for x in (-1.86, 0, 1.86):
        window(x, 2.685, 4.03, 0.67, 0.80, beam_mat, lacquer, glass)
    # Street-facing gables rather than the game's usual ridge parallel to the road.
    profile('Gable infill', [(-2.91, 4.92), (2.91, 4.92), (0, 7.01)], -2.68, 2.68, walls)
    profile('Overhung slate', [(-3.14, 4.79), (0, 7.04), (3.14, 4.79), (3.14, 4.97),
                               (0, 7.23), (-3.14, 4.97)], -2.97, 2.98, slate, tile=1.95)
    for y in (-2.98, 2.99):
        for s in (-1, 1):
            beam('Bargeboard', (0, y, 7.15), (s*3.15, y, 4.87), 0.14, beam_mat)
        beam('King post', (0, y*0.90, 4.94), (0, y*0.90, 7.02), 0.17, beam_mat)
        beam('Gable tie', (-2.8, y*0.90, 4.96), (2.8, y*0.90, 4.96), 0.16, beam_mat)
    window(0, 2.685, 5.89, 0.60, 0.79, beam_mat, None, glass)
    # Side frame and small return windows keep the rear and sides readable.
    for s in (-1, 1):
        x = s*2.919
        for y in (-2.53, 0, 2.53):
            beam('Side stud', (x, y, 2.89), (x, y, 4.98), 0.14, beam_mat)
        box('Side jetty', (x, 0, 2.86), (0.18, 5.38, 0.25), beam_mat)
        box('Side rail', (x, 0, 4.65), (0.14, 5.38, 0.14), beam_mat)
    back_glass = get_material('flat', 0x516470, outline=0)
    box('Rear glass', (0, -2.73, 3.98), (1.12, 0.11, 0.90), back_glass, 0.045)
    box('Rear sill', (0, -2.74, 3.47), (1.37, 0.23, 0.12), beam_mat, 0.02)
    door(0, 2.55, 0.36, wood, beam_mat, iron)
    box('Stone threshold', (0, 2.72, 0.12), (1.55, 0.42, 0.26), stone, 0.037)
    for x in (-1.68, 1.68):
        window(x, 2.55, 1.64, 0.78, 0.83, beam_mat, lacquer, glass)
    beam('Sign bracket', (1.05, 2.58, 2.72), (1.05, 2.99, 2.72), 0.059, iron)
    box('Hanging sign', (1.05, 2.955, 2.45), (0.62, 0.085, 0.43), lacquer, 0.047)
    box('Sign diamond', (1.05, 3.013, 2.45), (0.19, 0.035, 0.19), gold, 0.018,
        rot=(0, math.pi/4, 0))
    chimney(1.92, -1.35, 5.20, 6.99, stone, get_preset_material('stone_dark'))


def marsh_house():
    beam_mat, wood, stone, iron, glass = [get_preset_material(n) for n in
                                         ('beam', 'planks', 'stone_dark', 'iron', 'win_lit')]
    cedar = get_preset_material('planks', tint=0xC9CFB0)
    jade = get_preset_material('roof', tint=0xB7DFB6)
    trim = get_preset_material('planks', tint=0x87BEB6)
    for x in (-1.97, 1.97):
        for y in (-2.10, 1.46, 2.70):
            box('Stone pier', (x, y, 0.04), (0.54, 0.56, 0.39), stone, 0.065)
            beam('Pile', (x, y, 0.13), (x, y, 1.16 if y < 2 else 3.34), 0.26, beam_mat)
        for a, b in ((-2.1, 1.46), (1.46, 2.70)):
            beam('Underfloor brace', (x, a, 0.31), (x, b, 1.07), 0.14, beam_mat)
    box('Deck edge', (0, 0.26, 1.09), (4.55, 5.45, 0.18), beam_mat, 0.023)
    box('Floorboards', (0, 0.26, 1.21), (4.67, 5.56, 0.12), wood, 0.018)
    box('Weatherboard walls', (0, -0.45, 2.34), (4.18, 4.08, 2.14), cedar, 0.038,
        ao_range=(-1.07, 1.07, 0.77, 1, 1.07, 0.9))
    # Irregular board edges are geometry near the door, not a second texture layer.
    for i in range(8):
        h = 1.40+i*0.25
        for x in (-1.37, 1.37):
            box('Weatherboard lap', (x, 1.601, h), (1.45, 0.055, 0.075), cedar)
    for x in (-2.06, 2.06):
        beam('Wall post', (x, 1.61, 1.26), (x, 1.61, 3.39), 0.14, beam_mat)
        beam('Porch knee', (x*0.955, 2.70, 2.68), (x*0.955, 2.24, 3.08), 0.092, beam_mat)
        beam('Deck rail', (x, 2.77, 1.99), (x*0.42, 2.77, 1.99), 0.10, trim)
        for f in (0.47, 0.66, 0.83):
            beam('Deck spindle', (x*f, 2.77, 1.25), (x*f, 2.77, 1.99), 0.057, trim)
    for i in range(5):
        level = 1.16*(i+1)/5
        box('Entry stair', (0, 3.84-i*0.19, level/2-0.06), (1.34, 0.28, level+0.12), wood, 0.018)
    # Split roof: a tall shoulder at the back and a long, shallow porch canopy at the front.
    profile('Asymmetrical gable', [(-2.5, 3.36), (1.59, 3.36), (1.59, 3.78), (-1.17, 5.04), (-2.5, 3.54)], -2.08, 2.08,
            cedar, along_y=False)
    roof = [(-2.75, 3.20), (-1.17, 4.98), (2.96, 3.10), (3.08, 3.27),
            (-1.17, 5.18), (-2.79, 3.4)]
    profile('Saltbox roof', roof, -2.42, 2.42, jade, along_y=False, tile=1.7)
    for x in (-2.43, 2.43):
        for (y0, z0), (y1, z1) in zip(roof[:2], roof[1:3]):
            beam('Eave edge', (x, y0, z0+0.10), (x, y1, z1+0.10), 0.12, beam_mat)
    for x in (-1.91, -1.26, -0.63, 0, 0.63, 1.26, 1.91):
        beam('Exposed porch rib', (x, 1.62, 3.60), (x, 3.02, 3.08), 0.09, beam_mat)
    door(0, 1.61, 1.26, wood, beam_mat, iron)
    for x in (-1.37, 1.37):
        window(x, 1.63, 2.44, 0.65, 0.74, beam_mat, trim, glass)
    box('Rear shutter', (0, -2.52, 2.41), (1.18, 0.10, 0.82), trim, 0.037)
    chimney(1.53, -1.11, 3.55, 5.52, stone, iron)


def ring_stack(name, rings, mat, n=9, squash=1.0, phase=0.0, seed=0, jitter=0.0, tile=1.4):
    rng = random.Random(seed)
    pts = []
    for z, r, x, y in rings:
        for i in range(n):
            a = phase+2*math.pi*i/n
            radius = r*rng.uniform(1-jitter, 1+jitter)
            pts.append((x+radius*math.cos(a), y+squash*radius*math.sin(a), z))
    faces = [tuple(range(n-1, -1, -1)), tuple(range(len(pts)-n, len(pts)))]
    for j in range(0, len(pts)-n, n):
        for i in range(n):
            k = (i+1) % n
            faces.append((j+i, j+k, j+n+k, j+n+i))
    return poly(name, pts, faces, mat, tile)


def reed_house():
    stone = get_preset_material('stone_dark', tint=0xE6CAB0)
    clay = get_preset_material('plaster', tint=0xE4AB78)
    trim = get_preset_material('beam')
    wood = get_preset_material('planks')
    iron = get_preset_material('iron')
    glass = get_preset_material('win_warm')
    roof = get_material('planks', 0xE5BA79)
    straw = get_material('planks', 0xF9CA82)
    ring_stack('Stone foot', [(-0.14, 2.21, 0, 0), (0.35, 2.18, 0, 0)], stone, n=16)
    ring_stack('Round limewashed walls', [(0.34, 2.14, 0, 0), (2.44, 1.99, 0, 0)], clay, n=16)
    # Stepped, slightly irregular reed courses with a broad shade skirt.
    rings = [(2.17, 2.46), (2.42, 2.52), (2.80, 2.16), (3.17, 1.76),
             (3.53, 1.34), (3.87, 0.94), (4.17, 0.56), (4.44, 0.20)]
    ring_stack('Reed roof core', [(z, r-0.055, 0, 0) for z, r in rings], roof, n=20, seed=27, jitter=0.015)
    for i in range(1, len(rings)-1):
        z, r = rings[i]
        h, rt = rings[i+1]
        ring_stack('Reed course', [(z-0.08, r+0.09, 0, 0), (z+0.025, r+0.06, 0, 0),
                                 (h+0.018, rt-0.018, 0, 0)],
                   roof if i % 3 == 0 else straw, n=20, seed=i+61, jitter=0.023, tile=1.15)
    ring_stack('Ridge binding', [(4.40, 0.23, 0, 0), (4.55, 0.19, 0, 0), (4.68, 0.10, 0, 0)], trim, n=10)
    # Front stone surround masks the seam where the round wall meets the flat door.
    door(0, 2.12, 0.29, wood, stone, iron)
    box('Threshold', (0, 2.14, 0.12), (1.41, 0.49, 0.28), stone, 0.048)
    for x in (-1.17, 1.17):
        window(x, 1.80, 1.52, 0.38, 0.52, trim, None, glass)
    for s in (-1, 1):
        box('Air slot', (s*2.07, 0, 1.74), (0.08, 0.48, 0.29), trim, 0.015)
    box('Back vent', (0, -2.10, 1.68), (0.42, 0.072, 0.48), trim, 0.025)


def woody_tube(name, points, radii, bark, sides):
    points = [Vector(p) for p in points]
    vs, faces = [], []
    for i, (p, r) in enumerate(zip(points, radii)):
        axis = (points[min(i+1, len(points)-1)] - points[max(i-1, 0)]).normalized()
        u = axis.cross(Vector((0, 1, 0))).normalized()
        v = axis.cross(u)
        vs += [p + r*(u*math.cos(a*math.tau/sides)+v*math.sin(a*math.tau/sides))
               for a in range(sides)]
    for j in range(0, len(vs)-sides, sides):
        faces += [(j+i, j+(i+1) % sides, j+sides+(i+1) % sides, j+sides+i) for i in range(sides)]
    faces += [tuple(range(sides-1, -1, -1)), tuple(range(len(vs)-sides, len(vs)))]
    return poly(name, vs, faces, bark, tile=1.05)


def oak(far=False):
    bark = get_material('bark_oak', 0xDDCCB4)
    woody_tube('Swept trunk', [(0, 0, -0.24), (-0.21, 0.04, 1.19), (0.02, 0, 2.5),
                              (0.62, 0.16, 3.95), (1.50, 0.14, 5.05), (2.46, 0.24, 5.67)],
               [0.64, 0.46, 0.35, 0.29, 0.16, 0.045], bark, 7)
    branches = [([(0.02, 0, 2.5), (-0.73, 0.22, 3.64), (-1.55, 0.36, 4.31)], [0.26, 0.19, 0.055]),
                ([(0.46, 0.1, 3.6), (1.03, -1.05, 4.54), (1.47, -1.85, 4.93)], [0.25, 0.16, 0.05]),
                ([(0.62, 0.16, 3.95), (1.28, 1.2, 4.71), (2.29, 1.71, 5.18)], [0.24, 0.16, 0.06]),
                ([(1.50, 0.14, 5.05), (1.56, -0.08, 6.18), (1.75, -0.28, 6.79)], [0.19, 0.11, 0.039])]
    for pts, rs in branches:
        woody_tube('Fork', pts, rs, bark, 5 if far else 6)
    if not far:
        for angle in (0.3, 1.7, 2.8, 4.5, 5.7):
            x, y = math.cos(angle), math.sin(angle)
            woody_tube('Exposed root', [(0, 0, 0.32), (0.67*x, 0.67*y, 0.08), (1.08*x, 1.08*y, -0.14)],
                       [0.20, 0.16, 0.055], bark, 5)
    palettes = (0xB6D38D, 0x91BB78, 0xD6DB86)
    clumps = [(-1.35, 0.38, 4.63, 1.88), (0.07, 0.68, 5.24, 1.72),
              (1.57, -1.62, 5.11, 1.71), (2.73, -0.36, 5.72, 1.82),
              (2.19, 1.60, 5.42, 1.88), (1.71, -0.15, 6.62, 1.75),
              (3.43, 0.21, 5.88, 1.39)]
    for i, (x, y, z, r) in enumerate(clumps):
        leafy = get_material('anime_leaf_clump', palettes[i % 3], outline=0, wind=0.28, cutout=True)
        for j, angle in enumerate((0.22, 1.21, 2.32) if not far else (0.22, 1.93)):
            u = Vector((math.cos(angle), math.sin(angle), 0)) * r
            v = Vector((-math.sin(angle)*0.37, math.cos(angle)*0.37, 0.70)) * r
            c = Vector((x, y, z+0.12*j))
            bm = bmesh.new()
            face = bm.faces.new([bm.verts.new(p) for p in (c-u-v, c+u-v, c+u+v, c-u+v)])
            uv = bm.loops.layers.uv.verify()
            for loop, t in zip(face.loops, ((0, 1), (1, 1), (1, 0), (0, 0))):
                loop[uv].uv = t
            create_mesh_object('Oak canopy', bm, leafy, auto_uv_tile=None, recalc_normals=False)


def moss_split(far=False):
    slate = get_material('rock_cliff', 0xC4D0CC, outline=0.65)
    moss = get_material('rock_cliff', 0xAAC27E, outline=0.48)
    rocks = [(-0.51, 0.03, 0.98, 1.37), (0.74, -0.15, 0.67, 0.79),
             (0.43, 0.79, 0.42, 0.43)] if not far else [(-0.51, 0.03, 0.98, 1.37), (0.74, -0.15, 0.67, 0.79)]
    for i, (x, y, r, h) in enumerate(rocks):
        k = 21+i
        ring_stack('Fractured stone', [(-0.22, r*0.78, x, y), (h*0.30, r, x, y),
                                      (h*0.84, r*0.80, x-0.13, y+0.10), (h, r*0.44, x-0.25, y+0.10)],
                   slate, squash=0.84, phase=0.16, seed=k, jitter=0.16, tile=1.22)
        ring_stack('Moss crown', [(h*0.85, r*0.73, x-0.14, y+0.10),
                                 (h+0.03, r*0.49, x-0.25, y+0.10), (h+0.085, r*0.26, x-0.29, y+0.10)],
                   moss, squash=0.86, phase=0.16, seed=k, jitter=0.14, tile=0.8)


def red_ledge(far=False):
    mats = [get_material('mesa_rock', c, outline=0.65) for c in (0xD0AF99, 0xF2D6AF, 0xE1BB9B)]
    # The overhanging upper slab is eroded harder on the left; strata are true profile changes.
    pillars = ((0.37, -0.05, 1.0, 1), (-0.88, 0.33, 0.59, -0.6)) if not far else ((0.37, -0.05, 1.0, 1),)
    for i, (x, y, scale, lean) in enumerate(pillars):
        rs = [(z*scale, r*scale, x+shift*lean, y) for z, r, shift in
              [(-0.20, 0.82, 0), (0.29, 0.87, 0), (0.71, 0.53, 0.07),
               (0.96, 0.49, 0.14), (1.12, 0.71, 0.17), (1.28, 0.79, 0.24),
               (1.51, 0.64, 0.31), (1.56, 0.37, 0.38)]]
        ring_stack('Eroded pedestal', rs, mats[i], n=8, squash=0.73, phase=0.27, seed=59+i,
                   jitter=0.06, tile=1.6)
        z, r, xx, yy = rs[4]
        ring_stack('Pale sediment lip', [(z-0.05, r*0.89, xx, yy), (z+0.011, r*1.14, xx, yy),
                                         (z+0.075, r*1.11, xx+0.03, yy)],
                   mats[2-i], n=8, squash=0.74, phase=0.27, seed=33+i, jitter=0.035)


# Blender X/Y positions used only for the showcase; pak meshes keep a local origin.
ASSETS = (
    ('region_inn', inn, (-7.5, 0.35, 0), 3300),
    ('region_marsh_house', marsh_house, (0, 0, 0), 2200),
    ('region_reed_house', reed_house, (7.0, 1.25, 0), 2000),
    ('region_wind_oak_0', oak, (-3.9, -5.5, 0), 500),
    ('region_wind_oak_far_0', lambda: oak(True), None, 320),
    ('region_moss_0', moss_split, (-10.5, 4.2, 0), 360),
    ('region_moss_far_0', lambda: moss_split(True), None, 180),
    ('region_ledge_0', red_ledge, (9.3, 5.3, 0), 360),
    ('region_ledge_far_0', lambda: red_ledge(True), None, 220),
)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', default='bpy_scene.npz')
    ap.add_argument('--blend')
    ap.add_argument('--pak')
    ap.add_argument('--asset-name', default='ashfall_regions')
    args = ap.parse_args(sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else [])
    from common import write_mesh_pak

    reset_scene()
    scene = bpy.context.scene
    root = scene.collection
    asset_groups = {}
    active = bpy.context.collection
    for name, build, origin, budget in ASSETS:
        before = set(active.objects)
        build()
        group = bpy.data.collections.new(name)
        root.children.link(group)
        for obj in sorted(set(active.objects)-before, key=lambda obj: obj.name):
            group.objects.link(obj)
            active.objects.unlink(obj)
            asset_groups[obj.name] = name

    grouped = {name: [] for name, *_ in ASSETS}
    for rec in evaluate_scene_records():
        grouped[asset_groups[rec['name']]].append(rec)
    models, preview = [], []
    for name, _, origin, budget in ASSETS:
        records = grouped[name]
        m = export_ashfall_mesh(name, records)
        if origin is not None and not 0 < m.tris() <= budget:
            raise RuntimeError(f'{name}: {m.tris()} triangles (budget {budget})')
        if origin is None and m.tris() <= 0:
            raise RuntimeError(f'{name}: empty preview mesh')
        for r in records:
            pts = r['pos'].reshape(-1, 3, 3)
            area = np.linalg.norm(np.cross(pts[:, 1]-pts[:, 0], pts[:, 2]-pts[:, 0]), axis=1)
            if not np.isfinite(pts).all() or (area < 1e-8).any():
                raise RuntimeError(f'{name}/{r["name"]}: invalid triangle')
        print(f'{name}: {m.tris()} triangles')
        models.append(m)
        if origin is None:
            bpy.data.collections[name].hide_viewport = bpy.data.collections[name].hide_render = True
            continue
        for obj in bpy.data.collections[name].objects:
            obj.location += Vector(origin)
        for r in records:
            preview.append(dict(r, pos=r['pos']+np.asarray((origin[0], origin[2], origin[1]), np.float32)))
    np.savez_compressed(args.out, objects=np.asarray(preview, dtype=object), showcase='regions')
    if args.blend:
        # Open directly on the kit instead of Blender's small default grid view.
        for screen in bpy.data.screens:
            for area in screen.areas:
                if area.type == 'VIEW_3D':
                    view = area.spaces.active.region_3d
                    view.view_distance = 27
                    view.view_location = (0, 0, 2.5)
                    view.view_rotation = Vector((0.15, 1, 0.24)).to_track_quat('Z', 'Y')
                    area.spaces.active.shading.color_type = 'MATERIAL'
        bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(args.blend))
    if args.pak:
        write_mesh_pak(args.pak, models)


if __name__ == '__main__':
    main()
