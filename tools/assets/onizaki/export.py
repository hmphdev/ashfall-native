"""Private bpy intake of one hash-locked, unmodified shape-key Basis; no rendering."""
import hashlib
import json
import sys
from pathlib import Path

import bpy
import numpy as np


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def coords(items):
    points = np.empty((len(items), 3), np.float32)
    items.foreach_get('co', points.ravel())
    return points.astype(np.float64)


def material_info(slot):
    mat = slot.material
    images = sorted({node.image.name for node in mat.node_tree.nodes
                     if node.type == 'TEX_IMAGE' and node.image}) if mat.use_nodes else []
    return dict(name=mat.name, image_datablocks=images, diffuse_color=list(mat.diffuse_color))


def export(out):
    assert bpy.app.background and not bpy.context.preferences.filepaths.use_scripts_auto_execute
    assert bpy.app.version[:3] == (4, 0, 2), bpy.app.version_string
    blend = Path(bpy.data.filepath)
    assert blend.name == 'Anime Base Female.blend'
    obj = bpy.context.scene.objects['Character']  # Do not enumerate meshes to export!
    mesh = obj.data
    assert mesh.name == 'Plane.007' and not obj.modifiers and not obj.find_armature()
    assert [s.name for s in obj.material_slots] == ['Head Skin', 'Body Skin']
    assert len(mesh.uv_layers) == 1 and mesh.uv_layers.active.name == 'UVMap'
    keys = mesh.shape_keys
    basis = keys.reference_key
    shapes = [k for k in keys.key_blocks if k != basis]
    assert keys.use_relative and basis.name == 'Basis' and all(k.value == 0 for k in shapes)
    assert all(k.relative_key == basis for k in shapes), 'Unexpected relative-key hierarchy'
    basis_co = coords(basis.data)
    np.testing.assert_allclose(coords(mesh.vertices), basis_co, rtol=0, atol=1e-6)

    # Column-vector homogeneous matrices, stored row-major. No unit/size normalization.
    # The original looks toward Blender -Y; in its own object frame the face is +Z.
    W = np.array(obj.matrix_world)
    B = np.array([[1, 0, 0, 0], [0, 0, 1, 0], [0, -1, 0, 0], [0, 0, 0, 1.]], np.float64)
    raw = basis_co @ (B @ W)[:3, :3].T + (B @ W)[:3, 3]
    lo, hi = raw.min(axis=0), raw.max(axis=0)
    B[:3, 3] -= [(lo[0]+hi[0])/2, lo[1], (lo[2]+hi[2])/2]
    M = B @ W
    A = M[:3, :3]
    pos = basis_co @ A.T + M[:3, 3]

    # Each key includes the source vertex, split normal and UV (not just position).
    # Keep the original Blender loop-triangulation and group triangles by material slot.
    mesh.calc_normals_split()
    mesh.calc_loop_triangles()
    uv_data = mesh.uv_layers.active.data
    normal_matrix = np.linalg.inv(A).T
    dedup, vertices, normals, uv, triangles, mats, polys, loops = {}, [], [], [], [], [], [], []
    reflected = np.linalg.det(A) < 0
    for tri in sorted(mesh.loop_triangles, key=lambda t: t.material_index):
        ids = []
        corners = tuple(tri.loops)
        if reflected:
            corners = (corners[0], corners[2], corners[1])
        for li in corners:
            loop = mesh.loops[li]
            vi = loop.vertex_index
            normal = tuple(loop.normal)
            tex = tuple(uv_data[li].uv)
            key = (vi, normal, tex)
            if key not in dedup:
                dedup[key] = len(vertices)
                vertices.append(vi)
                normals.append(normal)
                uv.append(tex)
            ids.append(dedup[key])
        triangles.append(ids)
        mats.append(tri.material_index)
        polys.append(tri.polygon_index)
        loops.append(corners)
    v = np.array(vertices, np.int32)
    n = np.asarray(normals) @ normal_matrix.T
    n /= np.linalg.norm(n, axis=1)[:, None]
    groups = list(obj.vertex_groups)
    weights = np.zeros((len(pos), len(groups)), np.float32)
    membership = np.zeros(weights.shape, bool)
    for vert in mesh.vertices:
        for g in vert.groups:
            weights[vert.index, g.group] = g.weight
            membership[vert.index, g.group] = True

    # Deltas have no translation. Retain key settings (including any group mask).
    delta = np.stack([(coords(k.data) - basis_co) @ A.T for k in shapes]).astype(np.float32)
    # Some authored points are not polygon corners. Preserve them and every
    # original edge separately rather than invent triangles, UVs or normals.
    loose = np.setdiff1d(np.arange(len(pos), dtype=np.int32), v)
    textures = ['Character_Face.png', 'Character_Body.png']
    arrays = dict(p=pos[v].astype(np.float32), n=n.astype(np.float32), uv=np.array(uv, np.float32),
                  i=np.array(triangles, np.int32), material=np.array(mats, np.int32),
                  material_name=np.array([s.name for s in obj.material_slots]),
                  material_texture=np.array(textures), source_vertex=v,
                  source_polygon=np.array(polys, np.int32), source_loop=np.array(loops, np.int32),
                  group_name=np.array([g.name for g in groups]), group_weight=weights[v], group_member=membership[v],
                  source_edge=np.array([tuple(e.vertices) for e in mesh.edges], np.int32),
                  loose_vertex=loose, loose_p=pos[loose].astype(np.float32),
                  loose_group_weight=weights[loose], loose_group_member=membership[loose],
                  loose_shape_delta=delta[:, loose],
                  shape_name=np.array([k.name for k in shapes]), shape_delta=delta[:, v],
                  shape_value=np.array([k.value for k in shapes], np.float32),
                  shape_min=np.array([k.slider_min for k in shapes], np.float32),
                  shape_max=np.array([k.slider_max for k in shapes], np.float32),
                  shape_mask=np.array([k.vertex_group for k in shapes]),
                  world_to_fit=B, object_to_fit=M)
    np.savez_compressed(out/'base.npz', **arrays)
    inventory = json.loads((out/'inventory.json').read_text())
    provenance = dict(author='David Onizaki', title='Genshin-style anime female base mesh for Blender',
                      source_url='https://sketchfab.com/3d-models/genshin-style-anime-female-base-mesh-for-blender-c2d6727e8c9742feb9a4a3bccac6e0e0',
                      license='CC BY 4.0', license_url='https://creativecommons.org/licenses/by/4.0/',
                      archive='genshin-style-anime-female-base-mesh-for-blender.zip',
                      archive_sha256='ac53901b9ea9683ebf09ab0aaab4c16e6e53ccd977badfc625f9d6fd0e1ac729',
                      rar='source/animebasecharacterfemale.rar', rar_sha256=sha256(blend.parent/'source.rar'),
                      blend=blend.name, blend_sha256=sha256(blend),
                      atlas_sha256={name: sha256(out/name) for name in textures},
                      changes='Original shape-key Basis only; triangulation, per-corner attribute splits, world-space axis conversion and sole/bounds centring. No rescale, decimation, rigging, texture edit or rendering.')
    metadata = dict(schema=1, provenance=provenance, source_inventory=inventory, object=obj.name, mesh=mesh.name,
                    variant='Single tall, adult-proportioned editable original Character / Basis, not the Sketchfab Preview scene.',
                    excluded='Temp Outline is a coincident display shell. Sphere and Origin Sphere are helpers. Lights are not geometry.',
                    pose='Original unrigged A-pose, all 28 non-Basis channels at their saved zero values.',
                    units='Source Blender world units, no height normalization.', scene_unit_settings=dict(
                        system=bpy.context.scene.unit_settings.system, scale_length=bpy.context.scene.unit_settings.scale_length),
                    basis='x = Blender +X, y = Blender +Z, z = Blender -Y; x/z bounds centre at 0, floor y=0, right-handed. Column-vector transforms stored row-major.',
                    bounds=[arrays['p'].min(axis=0).tolist(), arrays['p'].max(axis=0).tolist()],
                    source_vertices=len(mesh.vertices), source_edges=len(mesh.edges),
                    vertices_without_faces=len(loose), polygons=len(mesh.polygons), vertices=len(v), triangles=len(triangles),
                    uv_layer=mesh.uv_layers.active.name, materials=[material_info(s) for s in obj.material_slots],
                    triangle_counts=np.bincount(mats).tolist(), has_armature=False, bones=[],
                    groups='Source anatomical masks, NOT bone weights. No bone rest/pose landmarks exist.',
                    shape_basis=basis.name, shape_relative_to='Basis',
                    shapes=[dict(name=k.name, value=k.value, min=k.slider_min, max=k.slider_max,
                                 mask=k.vertex_group, muted=k.mute, relative=k.relative_key.name) for k in shapes])
    (out/'base.json').write_text(json.dumps(metadata, indent=2, ensure_ascii=False) + '\n')
    print('Selected', obj.name, mesh.name, metadata['vertices'], 'seam vertices,', len(triangles), 'triangles')


if __name__ == '__main__':
    export(Path(sys.argv[sys.argv.index('--') + 1]))
