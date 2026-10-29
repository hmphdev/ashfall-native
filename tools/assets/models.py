"""Poly Haven glTF models -> decimated, game-ready meshes (UVs kept) in engine vertex layout."""
import json
import os
import warnings

import numpy as np
import trimesh

from common import Mesh, ph_gltf
from textures import pbr_layer


def _decimate(pos, faces, uv, target):
    """Quadric edge collapse that respects UV seams (pymeshlab). Returns pos, faces, wedge uvs (F,3,2).
    Vertices are welded by position first and UVs passed per wedge (face corner): scanned assets split
    vertices on every UV seam, and as open boundaries those seams would block every collapse."""
    wuv = uv[faces]
    if len(faces) <= target:
        return pos, faces, wuv
    import pymeshlab
    key = np.round(pos * 1e5).astype(np.int64)
    _, first, inv = np.unique(key, axis=0, return_index=True, return_inverse=True)
    wpos, wfaces = pos[first], inv.reshape(-1)[faces]
    ok = (wfaces[:, 0] != wfaces[:, 1]) & (wfaces[:, 1] != wfaces[:, 2]) & (wfaces[:, 0] != wfaces[:, 2])
    wfaces, wuv = wfaces[ok], wuv[ok]
    # The Mesh constructor can't set per-wedge texture indices, the OBJ importer can (via a material)
    import tempfile
    ms = pymeshlab.MeshSet()
    with tempfile.TemporaryDirectory() as tmp:
        with open(os.path.join(tmp, "m.mtl"), "w") as f:
            f.write("newmtl m\nmap_Kd t.png\n")
        with open(os.path.join(tmp, "m.obj"), "w") as f:
            f.write("mtllib m.mtl\nusemtl m\n")
            f.write("".join(f"v {x:.6f} {y:.6f} {z:.6f}\n" for x, y, z in wpos))
            f.write("".join(f"vt {u:.6f} {v:.6f}\n" for u, v in wuv.reshape(-1, 2)))
            f.write("".join(f"f {a + 1}/{3 * i + 1} {b + 1}/{3 * i + 2} {c + 1}/{3 * i + 3}\n"
                            for i, (a, b, c) in enumerate(wfaces)))
        ms.load_new_mesh(os.path.join(tmp, "m.obj"))
    ms.meshing_decimation_quadric_edge_collapse_with_texture(
        targetfacenum=int(target), qualitythr=0.4, extratcoordw=1.0, preserveboundary=True,
        boundaryweight=1.5, optimalplacement=True, preservenormal=True, planarquadric=True)
    m = ms.current_mesh()
    return m.vertex_matrix(), m.face_matrix(), m.wedge_tex_coord_matrix().reshape(-1, 3, 2)


def _unweld(pos, faces, wuv, crease_deg=55):
    """Splits vertices on UV seams and hard creases; returns flat arrays for Mesh.add."""
    fn = np.cross(pos[faces[:, 1]] - pos[faces[:, 0]], pos[faces[:, 2]] - pos[faces[:, 0]])
    area = np.linalg.norm(fn, axis=1, keepdims=True)
    fn_unit = fn / np.maximum(area, 1e-12)
    # area-weighted smooth normals per position
    vn = np.zeros_like(pos)
    for k in range(3):
        np.add.at(vn, faces[:, k], fn)
    vn /= np.maximum(np.linalg.norm(vn, axis=1, keepdims=True), 1e-12)
    corner_pos = faces.reshape(-1)
    corner_uv = wuv.reshape(-1, 2)
    corner_n = vn[corner_pos]
    face_n = np.repeat(fn_unit, 3, 0)
    hard = (corner_n * face_n).sum(1) < np.cos(np.radians(crease_deg))
    corner_n = np.where(hard[:, None], face_n, corner_n)
    key = np.concatenate([corner_pos[:, None].astype(np.float64), np.round(corner_uv * 8192),
                          np.round(corner_n * 64)], 1)
    uniq, inverse = np.unique(key, axis=0, return_inverse=True)
    inverse = inverse.reshape(-1)
    first = np.zeros(len(uniq), np.int64)
    first[inverse[::-1]] = np.arange(len(inverse))[::-1]
    return pos[corner_pos[first]], corner_n[first], corner_uv[first], inverse.reshape(-1, 3)


def import_model(name, asset, target_tris, layers_out, split=False, tint=(1, 1, 1), emissive_parts=(),
                 recenter=True, rough_scale=1.0, saturation=1.0, scale=1.0):
    """Returns a list of Mesh. With split=True every glTF mesh node becomes its own Mesh
    (name_0, name_1, ...), which is how the rock sets ship."""
    path = ph_gltf(asset)
    with open(path) as f:
        gl = json.load(f)
    mat_tex = {}
    for m in gl["materials"]:
        tex = m.get("pbrMetallicRoughness", {}).get("baseColorTexture")
        uri = gl["images"][gl["textures"][tex["index"]]["source"]]["uri"] if tex else ""
        base = os.path.basename(uri)
        prefix = base[len(asset) + 1:].split("diff")[0] if base.startswith(asset) else ""
        mat_tex[m["name"]] = prefix
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        scene = trimesh.load(path)
    geoms = scene.dump(concatenate=False) if isinstance(scene, trimesh.Scene) else [scene]

    groups = [[g] for g in geoms] if split else [geoms]
    total_faces = sum(len(g.faces) for g in geoms)
    meshes = []
    for gi, group in enumerate(groups):
        mesh = Mesh(f"{name}_{gi}" if split else name)
        all_pos = np.concatenate([g.vertices for g in group]) * scale
        lo, hi = all_pos.min(0), all_pos.max(0)
        offset = np.array([(lo[0] + hi[0]) / 2, lo[1], (lo[2] + hi[2]) / 2]) if recenter else np.zeros(3)
        group_faces = sum(len(g.faces) for g in group)
        for g in group:
            mat = g.visual.material.name
            prefix = mat_tex.get(mat, "")
            lname = f"{name}_{prefix.rstrip('_')}" if prefix else name
            if lname not in layers_out:
                layers_out[lname] = pbr_layer(lname, asset, prefix, tint=tint, rough_scale=rough_scale,
                                              saturation=saturation)
            uv = np.asarray(g.visual.uv, np.float64)
            uv = np.column_stack([uv[:, 0], 1 - uv[:, 1]])  # trimesh flips V to GL convention; undo
            share = target_tris * len(g.faces) / (group_faces if split else total_faces)
            pos, faces, wuv = _decimate(np.asarray(g.vertices) * scale - offset, np.asarray(g.faces), uv,
                                        max(12, share))
            p, n, t, idx = _unweld(pos, faces, wuv)
            emis = 0.9 if any(e in mat for e in emissive_parts) else 0.0
            mesh.add(p, n, t, idx, lname, emis=emis, outline=0.0 if emis > 0 else 1.0)
        meshes.append(mesh)
        print(f"  model {mesh.name}: {mesh.tris()} tris")
    return meshes
