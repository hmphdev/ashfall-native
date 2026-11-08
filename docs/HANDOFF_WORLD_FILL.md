# Handoff: fill the world (CC0 trees, better grass, far fill, new horse)

You are continuing work on Ashfall (C++ GLES 3.0 engine + Kotlin/Compose app, Android). Target phones:
Redmi 12C (Mali-G52 MC2, 720p) and Redmi Note 8 (Adreno 610, 1080p). Both run ~50 fps on BALANCED
now, ~60 with upscaling. **Don't lose that.** Read `docs/OPTIMIZING.md` first: it explains the
shader rules (registers ≤ 32 on Mali, no `discard` outside cutout programs, etc.).

Goal, from the owner:
1. The world feels empty, especially in the distance. Fill it.
2. Grass should look better while staying cheap, and read as grass far away.
3. Replace the procedural trees with real CC0 models.
4. Replace the procedural horse with a real CC0 model.

---

## 1. What we already know (don't re-investigate)

### Why it's empty
In `app/src/main/cpp/engine/world.cpp`, `World::scatter()`:

```cpp
if (lod > 0 && (small || clut)) return;      // far chunks drop ALL grass clumps, bushes, small props
...
if (lod > 0) {
    if (far.empty()) continue;               // far chunks drop any family without a "<family>far_N" mesh
```

Far chunks are everything past ~80 m (`kNearLod` in `engine.cpp`). Families **with** far meshes in
the current pak: `acacia_far_ cherry_far_ deadtree_far_ grass_far_ jungle_far_ snowgrass_far_ willow_far_`.
Families **without** (so they vanish past ~80 m): `oak_ pine_ fir_ palm_ cactus_ redwood_ snowpine_`,
`boulder`, `rock_set_`, `rock_moss_`, plus every bush, fern and clump.

Also the plains density is low: `biome.cpp`, PLAINS, `{"oak_", 22, ...}` with clustering
(`clusterScale 0.04, clusterBias 0.55`) gives a few copses. Just letting far chunks draw the full
oak mesh was tested: almost no visible change, because there are too few oaks. **Both** density and far
versions are needed.

### Scatter rule fields (`biome.h`, `struct ScatterRule`)
`{family, count, rMin, rMax, sMin, sMax, collide, keepOut, clusterScale, clusterBias, tintLo, tintHi,
sink, wind, onPath, tilt}` plus `nearWater`. Density = `count / (π (rMax² − rMin²))` per m².
`family` is a mesh-name prefix: `"oak_"` picks `oak_0, oak_1, ...`; the far version is looked up as
`"oak_far_"` (prefix + `far_`).

Families are routed to batches by name (`world.cpp`): `isSmall()` → grass batch (cutout clumps),
`isClutter()` → clutter batches, names starting `grass_`/`snowgrass_` → blade batch (opaque thin
blades), everything else → opaque/foliage. Check `isSmall`/`isClutter` before naming new families.

### Downloaded CC0 assets
On the phone: `/root/roleplay-cli/native/backups/cc0_models.tgz` (44 MB). Contents:
- `glTF/*.gltf + .bin + .png`: **Stylized Nature MegaKit (Standard)** by Quaternius, CC0
  (`License_Standard.txt`). Source: https://opengameart.org/content/stylized-nature-megakit
- `Farm Animals by @Quaternius/OBJ/Horse.obj/.mtl`: CC0 (`License.txt`), faceted low-poly from 2018.
  **Fallback only.**

Triangle counts of the useful MegaKit models:

| Model | Tris | Materials (textures) |
|---|---|---|
| CommonTree_1..5 | 6265, 5648, 3505, 4066, 3182 | Bark_NormalTree, Leaves_NormalTree (`Leaves_NormalTree_C.png`, alpha) |
| Pine_1..5 | 3947, 3648, 4964, 3370, 1646 | Bark_NormalTree, Leaves_Pine (`Leaf_Pine_C.png`) |
| TwistedTree_1..5 | ~9–10k each | **too heavy**, skip or decimate hard |
| DeadTree_1..5 | ~5.7–6.5k | Bark_DeadTree |
| Bush_Common / _Flowers | 900 / 1368 | Leaves_TwistedTree_C / Leaves_NormalTree_C + Flowers |
| Grass_Common_Short/Tall, Grass_Wispy_Short/Tall | 155 / 326 / 494 / 622 | Grass.png |
| Flower_3_Group, Flower_4_Group (+ _Single) | 755, 1690 | Leaves.png + Flowers.png |
| Clover_1/2, Fern_1, Plant_1(_Big), Plant_7(_Big) | 48–615 | Leaves.png |
| Rock_Medium_1..3, Pebble_* | 48–522 | Rocks_Diffuse / PathRocks_Diffuse |

The bark PNGs are 4–6 MB each (likely 2048²+); the game's texture layers are 512² (`LAYER_SIZE` in
`tools/assets/common.py`). Downscale.

### The better horse (not downloaded)
Quaternius **Ultimate Animated Animals** (CC0, glTF, has `Horse.gltf` and `Horse_White.gltf`):
https://quaternius.com/packs/ultimateanimatedanimals.html. Its Google Drive said "quota exceeded".
Ask the owner to download `glTF/Horse.gltf` on the phone, or retry later.

---

## 2. How assets get into the game

- Built by `tools/assets/build_assets.py` into `app/src/main/assets/` (`meshes.pak`, `textures.pak`,
  `rig.json`, `sky_*.sky`), **committed via Git LFS**. CI does not build them.
- The full build needs a download cache (`tools/assets/.cache`, Poly Haven + VRM bodies) that **isn't
  on any machine now**, and Python packages `numpy scipy Pillow trimesh moderngl pymeshlab etcpak`.
  None of the last five are installed on the phone or the cloud box.
- Recommended: **don't full-rebuild.** Write `tools/assets/merge_pak.py` that reads the existing
  paks, adds or replaces meshes and texture layers, and writes them back. Then you only need
  `numpy`, `Pillow` and `etcpak` (plus a decimator, see step 3).

### Formats (read the code, don't guess)
- Texture pak: written by `write_texture_pak` in `tools/assets/common.py`, read by
  `TexturePak::load` in `app/src/main/cpp/engine/assets.cpp`. Magic `ASHT`, version 1, size, levels,
  then per layer: name (u8 length + bytes), flags (bit 0 = cutout), a u32, then albedo offset/length
  and normal offset/length. Albedo is **ETC2 RGBA8 sRGB** (alpha = roughness for opaque layers,
  coverage for cutout layers), normal is **EAC RG11**, every mip, 16 bytes per 4×4 block.
- Mesh pak: written by `write_mesh_pak` in `common.py`, read by the mesh loader in `assets.cpp`.
  Vertex layout (`mesh.h`, 32 bytes):

```cpp
float px, py, pz;
int8_t nx, ny, nz, nw;     // nw = ink outline width 0..127 (0 = no outline: leaves, grass, flat things)
uint8_t r, g, b, a;        // sRGB vertex colour; a = metalness (keep 0) or decal alpha
float u, v;
uint8_t layer, rough, emis, wind;  // texture layer (remapped to array slice), roughness, emissive (255 = unlit), wind/foliage weight
```

  Meshes reference layers **by name**; the loader remaps. Check `Mesh` in `common.py` for how
  `layer`/`rough`/`wind` are filled.

### Conventions that matter (from `tools/assets/STYLE_GUIDE.md`, section 3D; read it)
- Metres, +Y up, standing on the origin. Trees: trunk base at y = 0, slightly below is fine.
- **Leaves and grass: `nw = 0`** (no ink outline); trunks, rocks, horse: outline width as in existing meshes.
- **Leaf normals**: don't keep the model's per-card normals. Use "away from the crown centre" blends,
  as `oak()` in `stylized_vegetation.py` does (`0.6 * unit(p - clump) + 0.4 * unit(p - crown) + up 0.08`).
  Per-card normals make cel lighting flicker into stripes.
- **Wind byte**: 0 at the trunk base, rising with height and distance from the trunk (see `wind_fn`
  in `oak()`): about `0.18 + 0.5 * radial + 0.3 * height`. Grass: 0 at the root, 1 at the tip.
- **Roughness byte**: matte (≥ 0.75, i.e. ≥ 192) for bark, leaves, grass, rocks. The renderer
  detects matte layers at startup and uses a cheaper terrain shader; glossy values cost registers.
- **Cutout layers** (alpha-tested leaves) go in the foliage batch and pay a depth prepass. Keep
  leaf cards few and large; overdraw from leaves is the expensive part on Mali.
- Texture painting: the game is cel-shaded; textures must not bake strong lighting. MegaKit textures
  are already stylized, but check for baked AO/highlights and flatten if needed.

---

## 3. Step-by-step plan

Do them in this order; each step is useful on its own. After every step: build, run headless
screenshots (section 4), compare, then copy to the phone for a perf report.

### Step 1: merge tool + one tree, end to end
1. `tools/assets/megakit.py`: parse glTF yourself (JSON + `.bin`, accessors by `bufferView`,
   `byteOffset`, `componentType`), apply node transforms, get POSITION/NORMAL/TEXCOORD_0/indices per
   primitive and material → texture PNG.
2. Make texture layers: `mk_bark_normal`, `mk_leaves_normal` (cutout), `mk_leaves_pine` (cutout), ...
   512², alpha premultiplied edges dilated (see `dilate_color` in `common.py`) so mips don't halo.
3. Convert `CommonTree_1` to a `Mesh` named `mk_oak_0` with the conventions above.
4. `tools/assets/merge_pak.py`: load both paks, append, write. **Back up the old paks first.**
5. In `biome.cpp` PLAINS, temporarily replace `"oak_"` with `"mk_oak_"`. Headless shot, look.

### Step 2: far versions (the actual fix for emptiness)
For every tree family you add, also add `<family>far_N`, **≤ 300 triangles each**:
- Trunk: 4–5 sided tube, 2 segments.
- Crown: 3–6 large leaf cards (or a low icosphere + 2 cards), same layer, same normals trick.
- Or decimate (pymeshlab `meshing_decimation_quadric_edge_collapse_with_texture`, as in
  `models.py:_decimate`); cards don't decimate well, so hand-built is usually better.

Also add far versions for `boulder`, `rock_set_`, bushes. Then in `world.cpp` the
`if (lod > 0 && (small || clut)) return;` line can allow bushes when a far family exists.

Budget check: far chunks are ~70 of the 81 loaded. 10 far trees × 300 tris × 70 = 210k triangles.
That's acceptable only with `≤ 300` tris; watch `tris` in the headless output.

### Step 3: density
In `biome.cpp`: raise oak/pine counts (try 2–3×), add bush and flower-bush rules near copse edges
(same `clusterScale` so they gather around trees), add rock clusters. Fill the *middle* distance:
the eye reads "full" from 30–150 m.

### Step 4: grass
- Near (blades, `grass_*`): keep the solid thin-blade tufts, they're cheap. Add MegaKit
  `Grass_Wispy_*` and `Flower_*_Group` as a new **small** family (cutout clump batch) at modest density
  for variety, not as a replacement.
- Far: grass can't be geometry at 100 m on these GPUs. Do it in the **terrain shader**
  (`kLitFSBody`, `uMode == 5` block in `shaders.h`): there is already a `grassy` factor with wind waves
  and a detail texture. Add a large-scale world-space noise that varies the green between lush/dark
  and dry/yellow patches, and optional flower specks. **Check registers with malioc after**
  (the terrain matte program must stay ≤ 32 on Mali-G52; see OPTIMIZING.md §5.1).
- Make the blade colour at its fade-out distance match the terrain colour under it, so the edge where
  blades end isn't visible.

### Step 5: horse
1. Get `Horse.gltf` (Ultimate Animated Animals). Use the bind pose (or the first idle frame).
2. Scale to ~1.55 m at the withers, facing +Z, standing at the origin (match `beast.py:horse()`).
3. Per vertex: `wind` byte = **head weight** (characters use it to blend body → head matrix), so set
   ~1 on the head and neck and 0 elsewhere (from the skin weights of the neck/head bones, or by
   position along the neck). Vertex alpha = breathing weight (upper body). See `uSkin == 1` in
   `kLitVS` (`shaders.h`).
4. Rig parts in `rig.json` (`rig.py`): beasts need part names (`body`, `head`, `tail`, `legFL`...) and one
   part byte per vertex. Map from the dominant bone of each vertex. Run `tools/verify_rig.py`.
5. Also produce `horse_lod1` and `horse_lod2` (`lod.py`), as for the other beasts.
6. Keep the name `horse`: the engine looks it up by name (`engine.cpp`, `world.cpp`).

---

## 4. Verifying (mandatory)

```bash
# headless renderer (desktop GLES via Mesa llvmpipe)
cmake -S tools/headless -B build/headless && cmake --build build/headless -j
ASH_SHOTS="open1:300:0:0:0;open2:-300:200:1.0:0;@forest:0:0:0.6:0" build/headless/headless out 1650 720 1
```

Shot format: `name:dx:dz:yaw:pitch` relative to the spawn (or `@biome` to find one). Each line
prints `tris Nk (op .. cl .. ter .. fol .. gr ..)`: compare before/after.
`open1` is the open plains, the clearest "empty" view.

Perf on the phone: Pause → Perf report, **same spot, same world**. Compare the GPU-time column.
Rules of thumb: BALANCED must stay ≥ 45 fps on the 12C. If a step costs more than ~2 ms GPU, make
it a setting (the Graphics menu is in `ui/Menu.kt` → `GraphicsMenu`, values in
`GraphicsSettings.kt`, sent through `NativeEngine.setGraphics` → `jni_bridge.cpp` → `Quality`).

---

## 5. Traps

- Don't add `discard` to any opaque shader path; use the preprocessor (`#if FIXED_MODE == ...`).
- Leaf cards with per-face normals look striped under cel lighting: use the crown-centre normals.
- Big alpha cards up close are the main GPU cost on Mali: few, large cards; trunk/core opaque.
- Two near/far scatters must draw the same random numbers (see the comment in `scatter()`), or trees
  jump when a chunk changes detail level. Add new rules at the **end** of a biome's list, or change
  the `ruleIndex` hashing deliberately.
- `meshes.pak` / `textures.pak` are LFS: commit them with LFS, check `git lfs ls-files`.
- Keep CC0 license files next to the source models in `tools/assets/` and credit Quaternius in
  `build_assets.py`'s docstring (not required by CC0, but the repo credits every source).

---

## 6. The target look: lush and alive (like the MegaKit preview)

The owner loves the MegaKit preview (`Preview_1.jpg` in `backups/cc0_models.tgz`). That look comes from
**what's placed**, not from shaders, so aim for it with placement. Concrete rules:

1. **No bare ground within ~40 m.** Every square metre near the player has something: short grass
   everywhere, and every few metres a taller clump, a flower group, a clover patch or a pebble.
   Use the MegaKit small pieces (`Grass_Wispy_*`, `Flower_3/4_Group`, `Clover_*`, `Plant_*`, `Fern_1`,
   `Pebble_*`) as **small** families, clustered (`clusterScale`), not evenly sprinkled.
2. **Layers at every distance.** The eye should see something at 5 m (grass, flowers), 15–30 m
   (bushes, rocks, single trees), 50–150 m (copses, groups of 3–8 trees with bushes at their edge) and
   on the horizon (tree lines, far versions). The middle band is what's missing most today.
3. **Clusters, not scatter.** Trees in copses with bushes and ferns gathered around the trunks; flowers
   in patches of 5–20; rocks in groups of 2–4 with grass around them. Use the same `clusterScale` noise
   for a copse's trees and its undergrowth so they line up.
4. **Colour variety.** The same tree in 2–3 tints (fresh green, deep green, autumn orange/red) via
   `tintLo`/`tintHi` or separate tinted meshes; pink and yellow flower patches against the green.
   Contrast is what reads as "lush". Keep tints per biome (autumn copses in forest/plains, not desert).
5. **Rolling terrain.** Raise `hillAmp`/`bumpAmp` for PLAINS in `biome.cpp` a little so hills stack
   behind each other and hide the horizon. Check that roads and villages still sit well.
6. **Life.** The engine already has creatures (birds, insects, leaves: `FrameParams::creatures`,
   `ambient.cpp`) and wildlife (deer, rabbit, boar, crow from `beast.py`, placed in `world.cpp`).
   Raise their counts in green biomes, add butterflies near flower patches, and put a few grazing
   deer or rabbits in open meadows. Moving things make a place feel alive more than anything static.

Budget reminder: near the player, cutout leaf/grass cards cost the most on Mali. Prefer the solid
blade grass and opaque cores for the bulk, cards for accents. Measure each step with the perf
report (GPU-time column), same spot, same world.
