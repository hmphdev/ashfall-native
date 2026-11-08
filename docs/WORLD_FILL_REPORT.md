# World fill report — steps 1–3 (MegaKit tree pipeline, far versions, density)

Done by the world-fill lead session (kimi-k3 + subagents) on 2026-11-07/08. Scope: handoff steps 1–3
only. Grass (step 4) and the horse (step 5) were **not** started.

## What changed, file by file

- `tools/assets/megakit.py` (new): minimal glTF reader (JSON + .bin, accessors via
  bufferView/byteOffset/componentType/byteStride, recursive node TRS/matrix transforms, UVs stored
  unflipped per the pak convention); `make_layer()` (512² layers, `dilate_color` on cutouts);
  `tree_mesh()` (MegaKit tree → engine Mesh: bark = glTF normals + outline 1.0 + wind ramp 0→~0.35,
  leaves = k-means crown clumps with the `0.6 clump / 0.4 crown / +up 0.08` normal blend and the
  handoff wind ramp, baked COLOR_0 AO multiplied into vertex colour, everything matte rough 255);
  `far_oak()` (≤300-tri far version from the real crown stats: 5-sided 2-segment trunk + 5 clump
  cards + 20-tri core); `plant_mesh()` / `pebble_mesh()` for smalls. `SRC` overridable via
  `ASH_MEGAKIT_SRC`.
- `tools/assets/farkit.py` (new): far versions for existing procedural families — `boulder_far_0`
  (80 tris), `rock_set_far_0/1` (240/160), `bush_far_0/1` (24), bboxes matched to the near families
  so the lod-boundary slope test accepts the same spots.
- `tools/assets/merge_pak.py` (new): appends/replaces meshes + layers into NEW pak files (never in
  place; refuses in==out). Texture merge parses the directory and stream-copies old blobs in 4 MB
  chunks; mesh pak is fully rewritten with a merged string table and per-vertex layer remap.
  `--selftest` round-trips and verifies byte-identical blobs and per-field vertex/index equality.
- `app/src/main/cpp/engine/world.cpp`: `scatter()` — clutter families with a far set now draw in far
  chunks, routed to the skyline batches (`farClut`; the clutter batches are gated by kClutterFar and
  would never show); `isSmall()` += `flower`, `clover_`; `isClutter()` += `pebble_`. RNG streams are
  per-rule and untouched for existing rules.
- `app/src/main/cpp/engine/biome.cpp`: PLAINS `oak_`→`mk_oak_` (count 22→90, bias 0.55→0.48, wider
  warm/cool tints), `pine_` 6→14, `rock_set_` 12→20, `boulder` 6→10, `hillAmp` 3.5→4.2,
  `bumpAmp` 0.6→0.7; six rules APPENDED at the end of PLAINS (copse undergrowth `bush_`/`fern_`
  sharing the oaks' clusterScale 0.04; `flower3_` 44, `flower4_` 22, `clover_` 50, `pebble_` 44).
  FOREST `oak_`→`mk_oak_` count 40→22 (unclustered, 6265-tri near mesh), CHERRY `oak_`→`mk_oak_`
  count 6 unchanged. The procedural `oak_`/`oak_far_` meshes remain in the pak, unused.
- `tools/assets/build_assets.py`: docstring credits the Quaternius Stylized Nature MegaKit (CC0).
- `app/src/main/assets/meshes.pak` / `textures.pak`: 295→312 meshes, 152→157 layers
  (+`mk_bark_normal`, `mk_leaves_normal`, `mk_flowers`, `mk_leaves`, `mk_pathrocks`). 59.9→60.5 MB /
  106.3→107.7 MB. LFS files — commit with LFS.
- `docs/shots/`: baseline_*, step3_*, final_* PNGs.

## New Python deps (installed with `uv pip install --system --break-system-packages`)

- `etcpak` (required by common.py compression; the box didn't have it).
- `pymeshlab` was tried for bark decimation: its plugins need system `libOpenGL.so.0` (absent), so
  **no decimation was done** and mk_oak_0 keeps 6265 tris.

## Shots and triangle counts (640×400 headless, same spots)

| shot | baseline | after step 2 (far) | final |
|---|---|---|---|
| open1 (plains village edge) | 111k (op 50 cl 7 ter 21 fol 1 clc 1 gr 16) | 139k | 237k (op 127 cl 10 ter 21 fol 42 clc 1 gr 21) |
| open2 (badlands) | 94k | — | 130k (op 84 cl 18) |
| @forest (Ironwell Hold city) | 416k | — | 520k (op 249 fol 40) |
| s3 / t3 / g3 (extra plains views) | 168k / 100k / 192k at count-50 stage | — | 256k / 195k / 228k |

Per-mesh costs: mk_oak_0 6265 / mk_oak_1 3505 / mk_oak_2 3182 tris (near), mk_oak_far_* 50,
boulder_far 80, rock_set_far 160–240, bush_far 24. All far meshes ≤ 300 tris as required.
Textures stayed 512²; matte-layer detection still passes (123 of 157 matte).

## Reviewer findings and resolutions

1. megakit TRS compose order (`S@R` instead of `R@S`) — fixed; harmless for the shipped models (no
   node transforms) but wrong for future ones.
2. merge selftest didn't compare vertex/index bytes — fixed (per-field + index equality).
3. `SRC` hard-coded — fixed (env var).
4. far/near footprint mismatch (boulder, rock_set) causing lod-boundary acceptance pop — fixed by
   matching bboxes to the near families.
5. "Step assets never merged" (twice — flagged at each review before the merge had run) — process
   note; merges applied after each review, with fresh backups (`backups/paks_step1/2/3` +
   `paks_20261107_2249`).
6. Final holistic review: **no problems**; verified the opaque far rocks route to the opaque batch
   (place() splits by the layer's cutout flag, not the target pointer), RNG parity, appended rules,
   outline/rough/wind conventions. Notes carried forward: single near variant (addressed by adding
   mk_oak_1/2 mid-report), `cherry_far_1` at 302 tris is pre-existing and untouched.

## What still looks wrong (blunt)

- **Middle band (30–150 m) is better but not Preview-dense.** Count 90/bias 0.48 gives real copses
  and a treeline, yet open field views (open1 centre) still read grass-dominated between copses.
  Raising count further is one number away (`biome.cpp` PLAINS `mk_oak_` rule) but every +10 costs
  ~7k near tris while mk_oak_0 is 6265 tris.
- **mk_oak_0 is 10× over the style-guide tree budget.** Near-chunk oaks dominate the +126k open1
  delta. Decimate bark with pymeshlab on a machine with libOpenGL (target ~1200 tris), or accept.
- **Horse renders black-speckled** in all shots (pre-existing; step 5 replaces it anyway).
- Flower patches are visible but modest; clover reads only at close range. Step 4's grass work
  (terrain-shader far grass + wispy clumps) is what will close the remaining "bare ground" gap.
- FOREST city view at 520k tris (baseline 416k) is the worst case; the city itself dominates.

## Next steps

1. **Phone perf report first (owner)**: same spot, same world, BALANCED on the 12C. If GPU time grew
   > ~2 ms: the levers are (a) PLAINS mk_oak_ count 90→60, (b) bark decimation, (c) a Graphics-menu
   "vegetation density" setting (ui/Menu.kt GraphicsMenu → GraphicsSettings.kt →
   NativeEngine.setGraphics → jni_bridge.cpp → Quality) scaling the new rules' counts.
2. Handoff step 4 (grass): MegaKit Grass_Wispy_* as smalls + terrain-shader far-grass colour noise.
3. Handoff step 5 (horse): needs the Ultimate Animated Animals `Horse.gltf` download (owner).
4. Optional polish: MegaKit pine conversion (mk_pine_) — `tree_mesh()` is ready; needs a
   mk_leaves_pine layer + far versions; procedural pines still in use and already have far meshes.

## Follow-up review (2026-11-08)

- **Bark decimated.** `megakit.decimate_bark()` (pymeshlab texture-aware quadric collapse, welded
  first so UV seams don't tear, UVs split back per corner, AO colour carried). pymeshlab needed the
  system package `libopengl0` (`apt-get install -y libopengl0`). Bark 4345/1705/1882 → 900/600/600:
  mk_oak_0 6265 → 2819, mk_oak_1 3505 → 2399, mk_oak_2 3182 → 1900 tris. Shots look the same.
- Same spots, 640×400: open1 237k → 214k, @forest 520k → 500k, g3 228k → 196k, s3 256k → 226k,
  t3 195k → 180k. Paks before this change: `backups/paks_k3_final/`.
- The black-speckled horse is pre-existing: a build of 762211c (before the perf patches) renders it
  the same way in headless. It may be llvmpipe-only; step 5 replaces the horse anyway.
- Views are still about 2× the baseline triangle count (open1 111k → 214k). Earlier the 12C held
  ~50 fps at 289k tris in a plains scene, so this should be fine, but measure: run the perf report
  on the 12C and check the GPU-time column before tuning further.

## Lush pass (2026-11-08, toward MegaKit Preview_1)

- New `tools/assets/lush.py` (merge_pak.py now merges it after megakit + farkit):
  - autumn trees `mkred_` / `mkorange_` / `mkgold_` (TwistedTree_*, ~10 m, bark 700 tris, leaf cards
    thinned to 55% and grown 1.2×; ~2000–2360 tris), each colour its own family with its own
    `_far_` set (50 tris) so a tree keeps its colour at the LOD swap;
  - slim green oaks mk_oak_3/4 (CommonTree_2/4);
  - big mossy rocks `mkrock_` (+ `mkrock_far_` decimated to 110 tris);
  - bushes `mkbush_` (green + pink flowers, 918 tris) and `mkbushau_` (orange/red, 450 tris),
    leaf cards halved and grown 1.25×;
  - `mkfern_`, `mkplant_`, `mushroom_` (decimated to 220), opaque grass clumps `mkgrass_` (lime),
    `mkgrassau_` (orange) and `mkgrassgd_` (gold), using Grass.png's colour columns;
  - layers mk_bark_twisted, mk_rocks, mk_grass, mk_mushrooms, mk_leaves_red/orange/gold.
- `megakit.py`: `thin_cards()`, `far_oak(scale=)`, `tree_mesh(leaf_keep=)`.
- `world.cpp`: the new smalls/clutter are registered in isSmall/isClutter; `mkgrass*` use the
  tall-grass cull distance, `mkfern_` the fern one.
- `biome.cpp` PLAINS: grass_ blades 0.9–2.0 → 0.55–1.2 (knee-high, so the undergrowth shows;
  also less fill); mk_oak_ 90 → 115; rules appended for all of the above. Autumn stands use their own
  cluster field (scale 0.03) so they form separate groves with orange grass and bushes under them.
- Triangles, 960×540, same spots (before this pass → after): open1 214k → 276k, s3 226k → 304k;
  new open-meadow spots p1 317k, p2 279k, p3 342k; @forest 500k → 496k.
- Backups: `backups/paks_dec/` (paks before this pass), `backups/world.cpp.k3`,
  `backups/biome.cpp.k3`, `backups/merge_pak.py.k3`, `backups/megakit.py.k3`.

Still not like the preview:
- Close range is mostly green grass. The preview's foreground is a composed scene; flowers and
  ferns here are small and spread out. Next levers: a path/dirt terrain layer, tinted ground patches
  under the autumn groves, bigger flower clusters right at the copse edges.
- Lighting/colour grade (warm haze, saturated yellows) is untouched.
- Open meadows are now 280–340k tris. The 12C held ~50 fps at 289k, so measure it on the phone.
  If it drops: mk_oak_ 115 → 90, the mkgrass* counts, or add a "vegetation density" option.
