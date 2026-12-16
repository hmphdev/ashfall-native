# Supplemental replacement tree packs

Build two separate game packs from the nine **previously CI-approved** mesh exports and the exact 512px bark image copied into `source/`. This is a repack only: no Blender, rendering, network, original authoring checkout, or source-asset regeneration is needed. The exact external authoring revision is [`hmphdev/ashfall-house-render` commit `52e9c07b98a2db8cbb0e92349e28d10dd95414a8`](https://github.com/hmphdev/ashfall-house-render/commit/52e9c07b98a2db8cbb0e92349e28d10dd95414a8). The source PAKs were copied from `/root/trees/bark-final/tree_lods/lod{0,1,2}/ashfall_trees_{oak_a,oak_b,pine_a}.pak`; the PNG and its provenance markdown were copied unchanged from that authoring checkout's `assets/`. See `source/bark_oak_surplus.md` for image creation, processing, original image hash and the note about checking usage rights before shipping.

## Reproduce and verify

From the `ashfall-native` root, with Python 3, NumPy, Pillow, and the **`etcpak` Python package** (ETC2 RGBA8/EAC RG11 compression) installed:

```sh
python3 -B tools/assets/replacement_trees/verify.py --build --out-dir /tmp/ashfall-tree-packs
```

`verify.py --build` snapshots existing assets, runs the builder and then validates the result. To build alone, use `python3 -B tools/assets/replacement_trees/build.py --out-dir /tmp/ashfall-tree-packs`; omit `--build` to verify existing outputs. The output directory must be outside the repository; the builder refuses to overwrite an existing pack, including symlinks/hardlinks. Choose an empty or new output directory for each build. Only `tree_meshes.pak` and `tree_textures.pak` are published; neither the copied inputs nor game assets are modified. The builder checks the source SHA-256 manifest and the base texture pack hash before writing. It uses `merge_pak.read_mesh_pak` and `write_mesh_pak_merged`, and `common.Layer`/`write_texture_pak` from this repository.

Tested with CPython 3.13, NumPy 2.5.5, Pillow 13.0.0 and etcpak 0.9.15 on Linux/aarch64. For byte-for-byte texture reproduction use the same dependency versions/platform and native tools; ETC2 compressor implementations or architecture may change compressed bytes. The verifier independently reconstructs the authoring formula and compares the encoded streams, checks each binary vertex (after resolving and remapping its layer by name), index, stored bounding box, mesh name/count, indices, cutout classification and triangle count. It validates texture layers, flags, offsets and every mip's dimensions and input alpha/normal; rebuilds in a temporary directory and checks output hashes; exercises overwrite/symlink guards; and hashes existing game assets, asset-tool files and `tools/audio` before and after the tests. Source checksums are checked on every build and test.

| CI source | LOD0 / LOD1 / LOD2 output mesh name | Triangles |
| --- | --- | --- |
| `oak_a` | `af_oak_0` / `af_oak_mid_0` / `af_oak_far_0` | 3467 / 1190 / 953 |
| `oak_b` | `af_oak_1` / `af_oak_mid_1` / `af_oak_far_1` | 2639 / 926 / 739 |
| `pine_a` | `af_pine_0` / `af_pine_mid_0` / `af_pine_far_0` | 3148 / 1583 / 593 |

## Separate pack semantics

`tree_meshes.pak` is a supplemental ASHM v1 with only nine replacement meshes; its local vertex-layer bytes index its own four-name table and must be remapped by **name**, not treated as global texture slices. `tree_textures.pak` is a supplemental ASHT v1 with **one** layer, `bark_oak_surplus`. It is not a replacement for the base `textures.pak`: `bark_pine`, `anime_leaf_clump`, and `anime_pine_clump` are already in the 157-layer base. The three replacement pine LODs now reference `pine_sprig` instead of the legacy atlas. Append `pine_sprig.pak` (see `../pine_sprig/`) before strict tree mesh loading. Firs, redwoods and oaks retain their previous materials, and the nine meshes retain their exact vertices and triangles. Bark is image-oriented 512×512 sRGB RGB, constant roughness alpha 0.95, `normal=None` (neutral RG normal chain), and `cutout=False`, exactly as `bark_image_layer.py`; foliage cutout flags are taken from its resolved texture. The texture pack has 10 mip levels as appropriate for 512px.

The loader must first load the base textures, then append the supplemental texture layer without replacing the base or invalidating its existing slices, and resolve the mesh string table against that combined texture table before loading the supplemental meshes. Load base meshes before supplemental meshes if the latter should override names, and select matching full/mid/far variants consistently. Merely putting either pack into the app does not by itself establish those semantics: the game revision/integration must support supplemental texture append and mesh loading. This builder does not alter, package or install anything in the app.

## Input SHA-256 hashes

All paths are relative to `source/`. `SHA256SUMS` is the machine-checked manifest (the builder checks every entry and rejects missing or extra names).

| File | SHA-256 |
| --- | --- |
| `bark_oak_surplus.png` | `e6a8efd0bcc6a8cef7c177d97a081d09867026cbfdf9bcb03afe26d0ecfbb618` |
| `bark_oak_surplus.md` | `66d7bcc38d94c320b8fc5bda2d20f1082296de0b139c04f5af30328708822600` |
| `lod0/ashfall_trees_oak_a.pak` | `c22dc25dfc4255062507f60dfb17dc29bf804cd528a78e1cd33e3252579bf1d1` |
| `lod0/ashfall_trees_oak_b.pak` | `0a8bab6f2b70b7281845a4c528b7247ea7344255933cd85c350ed960bfb489a9` |
| `lod0/ashfall_trees_pine_a.pak` | `816740939b25fac0de55715050f192867b3eec41d9931e2e63ef38e202bfc6e5` |
| `lod1/ashfall_trees_oak_a.pak` | `f0be328430c020d3a069c5918c3cd4c0a9b22b21009981eb44610cfc1ca087a2` |
| `lod1/ashfall_trees_oak_b.pak` | `84d1db02a75fcfbcbd91d79ff43b1e9c2751e73b2d8cbdf0c42cd622e00d03fe` |
| `lod1/ashfall_trees_pine_a.pak` | `0bbedac0be61abe7068c776ac3dcdcef17567a117b98fe0692568db9d9477832` |
| `lod2/ashfall_trees_oak_a.pak` | `f3e900bf140ef63cdb8adf01a6cdc39d9b595cd2f43e90fb3b35c23442d2d846` |
| `lod2/ashfall_trees_oak_b.pak` | `62a5516566e8ba10c31171e9eb055432984b969a55e608ddfe782e95f942606c` |
| `lod2/ashfall_trees_pine_a.pak` | `23278c485fc27f0b2da6bc23b9738610d5ef822535dc81433c4c258dece6f67e` |

The required `app/src/main/assets/textures.pak` SHA-256 is `64b41d7efa3f29b5441b99c55f0416bb2df4643c153fdcf32aef9d38a2554eb1`; a different base requires an explicit compatibility review rather than silently producing mismatched packs.
