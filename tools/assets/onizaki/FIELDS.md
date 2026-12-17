# Onizaki private fitting buffer

Source: David Onizaki, [Genshin-style Anime Female Base Mesh for Blender](https://sketchfab.com/3d-models/genshin-style-anime-female-base-mesh-for-blender-c2d6727e8c9742feb9a4a3bccac6e0e0), [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). The source and transformation record is in `base.json`. This is fitting input, not a character pack.

Load `base.npz` with `np.load(path, allow_pickle=False)`. All IDs are zero-based. There is one original `Character`, at its saved neutral Basis, with no preview exemplars, outline or helper meshes.

| Field | Meaning |
|---|---|
| `p[V,3], n[V,3]` | Positions and unit split normals. Right-handed: x lateral (Blender +X), y up, +z forward (Blender −Y). Unscaled world units; sole at y=0; x/z bounds centred. |
| `uv[V,2]` | Original active Blender UVMap, origin lower-left, no flip. To sample a PNG with top-down rows, use 1−v for the image y coordinate. Split UVs and split normals have distinct vertex rows. |
| `i[T,3], material[T]` | Original loop triangles, grouped by material. Use `i[material == m]` for submesh m; triangle order follows original winding. |
| `material_name[M], material_texture[M]` | Head Skin → Character_Face.png; Body Skin → Character_Body.png. Both files are byte-for-byte from the supplied ZIP. |
| `source_vertex[V], source_polygon[T], source_loop[T,3]` | Blender mesh vertex, polygon and loop IDs. Source-vertex repeats indicate split copies; fit shared source positions together, but keep UVs/normals per split. |
| `source_edge[E,2], loose_vertex[L], loose_p[L,3]` | Original edges (source-vertex IDs); IDs and positions of any source vertices not used by triangles. `loose_shape_delta[K,L,3]`, `loose_group_weight[L,G]`, `loose_group_member[L,G]` preserve their other data. No normal/UV is invented for them. |
| `group_name[G], group_weight[V,G], group_member[V,G]` | Original anatomical vertex groups, raw weights and membership. Masks can overlap; do not normalize. No armature, skinning or bone landmarks in this mesh. |
| `shape_name[K], shape_delta[K,V,3]` | 28 non-Basis keys in authored order. Deltas relative to Basis in fit axes and units. For key k use `p + value * shape_delta[k]`, applying its vertex-group mask if `shape_mask[k]` is nonempty. Multiple relative-key deltas add. Normals are the Basis normals; recompute after deforming. |
| `shape_value/min/max[K], shape_mask[K]` | Actual fields: `shape_value`, `shape_min`, `shape_max`, `shape_mask`. Saved slider value, authored limits and optional group name. |
| `world_to_fit[4,4], object_to_fit[4,4]` | Float64 homogeneous column-vector transforms, row-major matrices. World vs object-local Blender coordinates → fit coordinates. |

Private extraction: [run 49983728939](https://github.com/hmphdev/ashfall-house-render/actions/runs/49983728939), isolated dispatch SHA `3e6c08e79a0af3bca4fd9c8ff8af3a7ff30c820c`. Attempts 1 and 2 produced byte-identical `base.npz` and `base.json`. `SHA256SUMS` identifies the downloaded geometry, metadata and original texture bytes.

## Reproduce (private CI only)

1. In an isolated checkout of **private hmphdev/ashfall-house-render** on a new `intake/onizaki-*` branch, copy `.github/workflows/private-onizaki-bake.yml` and this directory’s `intake.sh`, `inventory.py`, `export.py` and `verify.py`. Put the supplied ZIP at `intake-source/genshin-style-anime-female-base-mesh-for-blender.zip`. No other inputs or native files needed.
2. Push that disposable branch only. The job checks both archive hashes and PNG hashes and reads only the non-preview .blend using background Blender 4.0.2 with `--factory-startup --disable-autoexec`. It does not render or execute embedded scripts. The result is a private draft release, not an Actions artifact or a native commit.
3. Download `base.npz`, `base.json` and `SHA256SUMS` from the run’s `onizaki-intake-<run_id>-<attempt>` draft. Extract the two PNGs directly from the ZIP’s `textures/` directory. In the resulting folder run `sha256sum -c SHA256SUMS` and `python3 verify.py .` (NumPy only). The private draft and branch may then be removed.
