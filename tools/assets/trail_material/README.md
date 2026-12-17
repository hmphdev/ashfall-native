# `trail_packed` — conifer trail, 3.8 m × 3.8 m

Archived art study, not shipped. The game uses the original `path_dirt` from `textures.pak`.

Run from the repository root **in private CI only**. Substitute a scratch output directory for `<outdir>`:

```sh
blender -b --factory-startup --python-exit-code 1 -P tools/assets/trail_material/author.py -- <outdir>
python tools/assets/trail_material/pack.py <outdir>/maps.npz <outdir>/trail_textures.pak
```

The first command needs distro Blender (`apt install blender`) with its `bpy` and NumPy. The second uses an **external Python 3** environment with `numpy`, `Pillow`, `etcpak` and the repository's `tools/assets/common.py`. No external assets, GPU, render engine, or display server. Fixed PCG64 seeds; pin the Blender, NumPy and packer versions in CI for reproducible map/pack bytes.

**Mapping.** U crosses the path once; V advances one repeat per 3.8 m. The middle is compact umber earth. A few split stones survive wear there; gravel trains and paired or broken dry needles collect predominantly at U ≈ .12–.31 and .69–.88. Let the road geometry/shader fade the layer at 0/1 and bring it fully in at .28/.72. Do not use texture alpha for that fade: it is roughness everywhere.

**Master.** `trail.blend` opens on the soil bed and linked, individually positioned specimens at actual scale. The slate and granite are plane-cleaved solids, not pebble stamps. The needles are cambered, tapered meshes. A separate swatch scene has the packed-in baked images on a 1:1 UV quad; inspect in Material Preview, or inspect the image datablocks directly. `earth.py` controls soil colour, height and shoulder masks; `master.py` controls source shapes and placement.

**Bake.** `project.py` height-tests Blender loop triangles against the fine earth, including translated geometry across tile cuts. Exposed faces have quarry colour, mineral variation and dusty contacts in albedo; the normal is derived separately from the visible relief in metres. Each texel integrates 4×4 subpixels (linear-light colour, mean roughness, renormalized normals). CI prints visible material area in the centre and on the shoulders, independently rebakes a strip across the V cut, and checks both agreement and the seam step against interior steps. The first and last rows are neighbouring samples, not duplicate borders.

**Handoff.** `maps.npz` contains float32 arrays indexed `[v,u]`, without a row flip: `albedo` (512×512×3, sRGB), `roughness` (512×512, linear), `normal_xy` (512×512×2, signed tangent XY, +Y = +V). `pack.py` validates these and uses `common.Layer` / `common.write_texture_pak` for one opaque `trail_packed` layer with a full ETC2 RGBA / EAC RG normal mip chain. The pack is standalone; neither command merges or installs engine assets.
