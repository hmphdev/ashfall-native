# Trails and Vistas Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make wandering the plains stumble into composed, varied vista moments anywhere, connected by real seeded dirt trails between settlements, with routing rigging ready for future NPC travel.

**Architecture:** Two new pure functions-of-seed layers in `WorldGen` (trail graph, vista sites); scatter gains site/trail affinity fields so families co-locate around sites; trails render as clipped decal ribbons plus a build-time terrain splat weight shift so the road reads at any distance; a headless `ASH_WORLDTEST` mode asserts the geometry contracts without GL.

**Tech stack:** C++17 engine (`app/src/main/cpp/engine`), headless harness (`tools/headless`, Mesa llvmpipe), no new dependencies, no new pack assets.

**Spec:** `docs/superpowers/specs/2026-11-08-trails-vistas-design.md` — read it first; this plan argues from it.

## Global Constraints

- Scatter rule lists are append-only: the per-rule RNG stream is keyed by rule index (`world.cpp:919`); never insert a rule in the middle. Count edits on existing rules are allowed.
- Zero growth in `textures.pak` / `meshes.pak`; no new pack meshes; dressing reuses existing meshes.
- Seed purity: every new `WorldGen` query is a pure function of seed + position; near/mid/far chunks and LOD flips must place scatter identically.
- Perf envelope: plains fps ≥ baseline − 1, draws +≤ 4 per chunk, chunk-build +≤ 1 ms against `perf_report_12c_world.txt` (Mali-G52, 720p, 476k tris, 399 draws).
- The transparent decal pass draws only within 90 m (`renderer.cpp:1417`); distance readability comes from terrain wear, never from extending the decal distance.
- One logical commit per task; the message says why.
- Headless build (values for the two -D flags: copy from `.github/workflows/assets.yml` headless job):
  `cmake -S tools/headless -B build/headless -DGLES_INCLUDE=<dir> -DGL_LIB_DIR=<dir> && cmake --build build/headless -j"$(nproc)"`

## Review Focus

- Ribbon double-blend at chunk borders: two neighbouring chunks must cover every ground point exactly once, sharing exact boundary vertices (Task 4 clip-coverage test + border shot).
- Trails crossing water or running through a non-endpoint settlement's yards (Task 1 water/yard asserts).
- Vista sites rolling inside settlements, water, or biome blends where the composition cannot read (Task 2 eligibility asserts).
- Scatter popping when a chunk flips LOD/detail: site and trail factors must be position-pure (Task 3 purity assert + Task 5 LOD shot pair).
- Frame-time or chunk-build regression from the new per-chunk queries (Task 5 timing assert + device perf run).

---

### Task 1: Trail graph in WorldGen

**Files:**
- Modify: `app/src/main/cpp/engine/worldgen.h` (types + API), `app/src/main/cpp/engine/worldgen.cpp` (graph, splines, cache, junctions, map strokes)
- Modify: `tools/headless/headless.cpp` (new `ASH_WORLDTEST` mode: before any GL work, `if (std::getenv("ASH_WORLDTEST")) return ash::worldSelftest(seed);`, printing `WORLDTEST PASS` and exiting 0, mirroring the `ASH_SELFTEST` pattern at `headless.cpp:351-352`)
- Test: `ash::worldSelftest(uint32_t seed)` declared in `worldgen.h`, defined in `worldgen.cpp` next to the code it tests

**Interfaces:**
- Consumes: `WorldGen::structuresNear`, `Structure` (worldgen.h:49-60), `ground/waterDepth`
- Produces (later tasks rely on these exact names):
  - `struct TrailEdge { int64_t a, b; StructureKind ka, kb; std::vector<Vec2> poly; float half; std::vector<float> grade; }` — poly sampled at ~1.5 m arc length in world space, rim-to-rim; grade = |dh/dl| per segment; ka/kb are the endpoint node kinds (routing rigging for pathfinding v2)
  - `void WorldGen::trailsNear(float x, float z, float radius, std::vector<TrailEdge>& out) const`
  - `void WorldGen::trailJunctionsNear(float x, float z, float radius, std::vector<Vec2>& out) const`
  - `float WorldGen::trailDistance(float x, float z) const` — distance to nearest centreline, 1e9 if none within 64 m
  - `int worldSelftest(uint32_t seed)`

- [ ] **Step 1: Write the failing test** — add the `ASH_WORLDTEST` mode to `headless.cpp` and implement `worldSelftest` with the trail assertions only (vistas come in Task 2): over a 3×3 grid of 320 m cells around the spawn village, for every edge returned: (a) two `trailsNear` calls return byte-identical polys; (b) `poly.front()` lies within ±0.3 m of node a's flatten rim (`|p − centre| == Structure::radius`) and `poly.back()` likewise for b; (c) no poly point has `waterDepth > 0`; (d) consecutive-poly-point grade ≤ 0.35; (e) no poly point lies within `radius * 1.2` of a structure that is not one of its endpoints; (f) for any two edges whose polys cross, `trailJunctionsNear` returns a point within 0.75 m of the crossing and both polys carry a vertex within 0.75 m of it; (g) `trailDistance` at each poly midpoint < 0.2. Return 0 and print `WORLDTEST PASS` only if all hold.
- [ ] **Step 2: Run test to verify it fails**

Run: `ASH_SEED=798097343 ASH_WORLDTEST=1 build/headless/headless out`
Expected: compile error (`trailsNear` not declared) or assertion failure.
- [ ] **Step 3: Implement the trail graph in `worldgen.cpp`**

Edge rule: each structure of kind VILLAGE/CITY/OUTPOST/SHRINE/RUINS/OASIS links to its nearest two structures within 700 m (mutual dedup, degree ≤ 3); cache edges per 320 m structure cell like `cellStructure` (worldgen.h:100). Spline: control points every ~32 m with seeded fbm lateral offset (wavelength ~40 m, amplitude ~6 m), waypoint deviation around grade > 0.3, water and non-endpoint flatten rings; resample at 1.5 m; trim ends to the endpoint rims. Junctions: planarise crossings into junction points shared by both edges (insert the vertex into both polys). `trailDistance`: min over segments of edges near the point. `mapImage`: stroke each edge polyline in a distinct map colour.
- [ ] **Step 4: Run test to verify it passes**

Run: `ASH_SEED=798097343 ASH_WORLDTEST=1 build/headless/headless out`
Expected: `WORLDTEST PASS`, exit 0. Also `ASH_SELFTEST=1` still passes and the existing shot set still renders (`ASH_ASSETS=app/src/main/assets build/headless/headless out 640 400`).
- [ ] **Step 5: Commit**

```bash
git add app/src/main/cpp/engine/worldgen.h app/src/main/cpp/engine/worldgen.cpp tools/headless/headless.cpp
git commit -m "WorldGen: seeded trail graph between settlements, with junctions and map strokes"
```

### Task 2: Vista sites in WorldGen

**Files:**
- Modify: `app/src/main/cpp/engine/worldgen.h`, `worldgen.cpp`
- Test: extend `worldSelftest` (worldgen.cpp)

**Interfaces:**
- Consumes: Task 1 `trailsNear`/`trailJunctionsNear`, `biomes()`, `ground/waterDepth`, `structuresNear`
- Produces:
  - `struct VistaSite { int64_t id; float x, z, radius; uint32_t recipe, seed; }` — recipe bits 0..2 = group mask (bit0 boulder/fern/mushroom core, bit1 flower/clover drift, bit2 grove-edge framing; rolled from {3,5,6,7}), bits 4..7 = arrangement variant
  - `void WorldGen::vistasNear(float x, float z, float radius, std::vector<VistaSite>& out) const`

- [ ] **Step 1: Write the failing test** — extend `worldSelftest`: (a) two `vistasNear` calls identical; (b) no site within `radius * 1.35` of any structure centre, no site whose 5 footprint samples (centre + 4 at site radius) has `waterDepth > 0` or plains weight < 0.6; (c) cadence: five seeded 400 m walks in open plains near spawn each cross ≥ 4 and ≤ 7 site radii (30 m), i.e. an encounter every ~60–100 m; (d) ≥ 25% of sites in the region sit within 25 m of a trail junction or a crest (crest: centre height − mean of an 8-point 12 m ring > 0.8 m); (e) recipe mask ∈ {3,5,6,7}, radius ∈ [18, 28], and no two sites within 150 m share the same full recipe (mask + variant).
- [ ] **Step 2: Run test to verify it fails**

Run: `ASH_SEED=798097343 ASH_WORLDTEST=1 build/headless/headless out`
Expected: compile error (`vistasNear` not declared).
- [ ] **Step 3: Implement vista sites in `worldgen.cpp`**

~110 m cell grid; per-cell presence roll (start 0.5, tune to the cadence window); position jittered inside the cell by hash; eligibility exactly as asserted in step 1; bonus roll when the cell contains a trail bend (junction or curvature point) or a crest. Cache rolls per cell like Task 1.
- [ ] **Step 4: Run test to verify it passes**

Run: `ASH_SEED=798097343 ASH_WORLDTEST=1 build/headless/headless out`
Expected: `WORLDTEST PASS`.
- [ ] **Step 5: Commit**

```bash
git add app/src/main/cpp/engine/worldgen.h app/src/main/cpp/engine/worldgen.cpp
git commit -m "WorldGen: vista site grid with eligibility, cadence and crest/trail-bend bias"
```

### Task 3: Scatter affinity and guaranteed site cores

**Files:**
- Modify: `app/src/main/cpp/engine/biome.h` (ScatterRule fields), `biome.cpp` (plains rule edits), `world.cpp` (`scatter()` factors, new `placeSiteCores`), `world.h` (declaration)
- Test: extend `worldSelftest` (objective gates) + one harness shot (visual gate)

**Interfaces:**
- Consumes: Task 1 `trailDistance`, Task 2 `vistasNear`, `VistaSite` recipe bits
- Produces: `ScatterRule` gains `int siteGroup = 0; float siteAff = 0; float trailKeep = 0; float trailBand = 0; float trailLo = 0, trailHi = 0;` and `void World::placeSiteCores(BuildContext&, const std::vector<VistaSite>&)`; scatter acceptance becomes `w * dense * siteFactor * trailFactor` where `siteFactor = 1 + siteAff * smoothstep falloff(distance / site.radius)` for the nearest site whose recipe has the rule's group bit, and `trailFactor` rejects `trailDistance < trailKeep` and adds `1 + trailBand` inside `[trailLo, trailHi]`

- [ ] **Step 1: Write the failing gates** — worldSelftest additions: (a) budget neutrality: sum of `density() * kChunk²` over the plains scatter list stays within ±10% of the constant `kPlainsScatterBaseline` (measure the current sum once and pin it as the constant); (b) purity: interleaved repeated `vistasNear`/`trailDistance` calls return identical values. Then render the failing visual gate:

Run: `ASH_ASSETS=app/src/main/assets ASH_SHOTS="site0:<sx>:<sz>:0:0.10" build/headless/headless out 960 540` with `<sx>,<sz>` = a site centre printed by a temporary `ASH_WORLDTEST=coords` line (add: with `ASH_WORLDTEST=coords`, worldSelftest prints the first 20 site centres and first 10 junctions as `name:x:z` and exits).
Expected: shot shows open meadow at the site centre — no composition yet.
- [ ] **Step 2: Implement the affinity fields and factors** — biome.h fields as above; in `world.cpp:scatter()` compute the factors after `clusterDensity` (world.cpp:929) using chunk-cached `vistasNear`/`trailDistance`; both factors depend only on `(x, z)`, never on chunk or lod.
- [ ] **Step 3: Edit the plains scatter list in `biome.cpp`** — append-only for new rules; on existing rules set affinity and thin uniform counts so the neutrality gate holds: starting point `mkrock_` 20→12, `mkfern_` 60→40, `flower3_` 110→80, `flower4_` 60→45, `mkgrass_` 160→120, then tune. Affinity values: rock/fern/mushroom rules `siteGroup 1, siteAff 2.5`; flower/clover `siteGroup 2, siteAff 2.0`; grove-edge tree/bush rules `siteGroup 3, siteAff 1.5`. Trail: trees and big rocks `trailKeep 2.2` / `1.8`; flowers and pebbles `trailBand 1.5, trailLo 1.5, trailHi 4.5`.
- [ ] **Step 4: Implement `placeSiteCores`** — per site, `Rng` seeded from `VistaSite::seed`; for each group bit in the recipe place the guaranteed core with existing `place()` and the same LOD/far-family handling as scatter (world.cpp:948-958): bit0: 2–3 `mkrock_` (scale 1.5–3.0) within 6 m + 5–7 `mkfern_` + 2–3 `mushroom_` at their feet; bit1: 10–14 `flower3_`/`flower4_` in an 8 m drift centred at azimuth 135° ± 30° (seed); bit2: 3–5 grove-family trees (`mk_oak_` or the autumn families per variant) on a flank arc + 4–6 `mkbush_`. Call it from the chunk build after scatter, near chunks only for the full meshes, far chunks via `far_` families.
- [ ] **Step 5: Run gates to verify they pass**

Run: `ASH_SEED=798097343 ASH_WORLDTEST=1 build/headless/headless out` (neutrality + purity PASS), then re-render the `site0` shot.
Expected: the shot shows the recipe's core at the site centre (boulder cluster with ferns, flower drift, or grove edge per mask); meadow between sites unchanged.
- [ ] **Step 6: Commit**

```bash
git add app/src/main/cpp/engine/biome.h app/src/main/cpp/engine/biome.cpp app/src/main/cpp/engine/world.cpp app/src/main/cpp/engine/world.h
git commit -m "Plains: vista-site affinity scatter and guaranteed composition cores"
```

### Task 4: Trail rendering — ribbon, junctions, terrain wear

**Files:**
- Modify: `app/src/main/cpp/engine/world.cpp` (new `World::makeTrails`, terrain wear in `makeTerrain`, free function `clipTrailToRect`), `world.h`
- Test: extend `worldSelftest` + two harness shots

**Interfaces:**
- Consumes: Task 1 `trailsNear`, `trailJunctionsNear`, `trailDistance`; the `decals` batch and street ribbon pattern (`structures.cpp:1470-1497`)
- Produces: `std::vector<std::vector<Vec2>> clipTrailToRect(const std::vector<Vec2>& poly, float x0, float z0, float x1, float z1)` (declared in world.h for the test); `World::makeTrails(BuildContext&)`

- [ ] **Step 1: Write the failing test** — worldSelftest: for 200 seeded random polys and adjacent rect pairs sharing an edge: total clipped arc length equals the poly's; the clipped pieces' boundary vertices at the shared rect edge are bit-identical between the two rects; no segment appears in both rects' output.

Run: `ASH_SEED=798097343 ASH_WORLDTEST=1 build/headless/headless out`
Expected: compile error (`clipTrailToRect` not declared).
- [ ] **Step 2: Implement `clipTrailToRect`** — segment–rect intersection in world space; intersection points computed from the same segment endpoints in both rects so boundary vertices match exactly.
- [ ] **Step 3: Implement `makeTrails`** — per edge intersecting the chunk: clip, then build the 4-column strip exactly like streets (offsets `{-half-0.4, -half*0.55, half*0.55, half+0.4}`, alpha `{0,1,1,0}`, fbm-wobbled outer columns, `y = height + 0.03`, uv `world/2.4`, material `c.L.path`) into `decals`; half-width 1.5 m. At each junction in the chunk: clip ribbons end at the junction-disc radius (2.6 m) and one disc decal (radial fan, alpha 0.95) covers the meeting; place a standing-stone marker mesh (the shrine ring stone from `structures.cpp:628`) at junctions, opaque batch, seeded tilt.
- [ ] **Step 4: Implement terrain wear** — in `makeTerrain` after the per-vertex `w4` weights (world.cpp:808-816): `wear = 1 − smoothstep(bandLo, bandHi, trailDistance(x, z))` with band (1.5, 3.0) m at `lod == 0` and (3.0, 6.0) m otherwise; shift weight from slot 0 toward the slot holding the biome's worn layer (`groundB`; skip if absent from `L4`), renormalise. No shader change.
- [ ] **Step 5: Run tests and shots to verify**

Run: `ASH_SEED=798097343 ASH_WORLDTEST=1 build/headless/headless out`; then
`ASH_ASSETS=app/src/main/assets ASH_SHOTS="border:<bx>:<bz>:0:0.12;farroad:<fx>:<fz>:<yaw>:0.06" build/headless/headless out 960 540` with `<bx>,<bz>` on a chunk border next to a trail (from the coords dump) and `<fx>,<fz>,<yaw>` looking down a trail from ~150 m.
Expected: WORLDTEST PASS; `border` shows no seam line or double-darkened band along the border; `farroad` shows the worn line continuing past 90 m without popping.
- [ ] **Step 6: Commit**

```bash
git add app/src/main/cpp/engine/world.cpp app/src/main/cpp/engine/world.h
git commit -m "Trails: seam-safe decal ribbons, junction discs and markers, terrain wear band"
```

### Task 5: Verification suite, LOD/perf gates, device run

**Files:**
- Create: `tools/vista_shots.sh` (renders the K+M shot set from the coords dump; passes shellcheck)
- Modify: `worldSelftest` (timing gate), `docs/shots/` (new shots), repo root (new perf report)
- Test: the suite itself

**Interfaces:**
- Consumes: Tasks 1–4 APIs; `ASH_WORLDTEST=coords` dump; docs/OPTIMIZING.md device procedure

- [ ] **Step 1: Write the failing timing gate** — worldSelftest: 1000 seeded `trailsNear` + `vistasNear` chunk-scale queries average < 1 ms each on desktop (llvmpipe host), printed as `worldquery ms: <x>`.

Run: `ASH_SEED=798097343 ASH_WORLDTEST=1 build/headless/headless out`
Expected: FAIL or missing line until implemented in this task's step 2 (the queries exist but are uncached paths may blow the budget).
- [ ] **Step 2: Make the gate pass** — cache/short-circuit as needed (cell caches from Tasks 1–2 are the intended fix; verify query radius bounds).
- [ ] **Step 3: Write `tools/vista_shots.sh`** — renders K=12 random plains site-centre shots and M=8 trail-bend shots (camera at the bend, yaw along the trail) at 960×540 into `docs/shots/trails_<n>.png`, plus one LOD pair: the same site view from 55 m and 85 m (`docs/shots/lod_a.png`, `lod_b.png`). Shellcheck clean.
- [ ] **Step 4: Run the suite and check acceptance**

Run: `tools/vista_shots.sh`
Expected: ≥ 70% of site shots show the recipe's guaranteed core plus at least one affinity group; every trail-bend shot shows the road entering frame with a site beyond; `lod_a`/`lod_b` agree on scatter silhouettes (no popped or vanished clumps); border shot from Task 4 still clean.
- [ ] **Step 5: Device perf run** — build the APK (`./gradlew :app:assembleDebug`), run the plains profile from `perf_report_12c_world.txt` (seed 798097343 at 1736, −2375) per docs/OPTIMIZING.md, save as `perf_report_12c_trails.txt`.

Expected: fps ≥ 32 (baseline 33.6 − 1), draws ≤ 403 per frame, chunk-build delta ≤ 1 ms. If no device is reachable, record the command and mark the row pending in the report — do not guess numbers.
- [ ] **Step 6: Commit**

```bash
git add tools/vista_shots.sh docs/shots perf_report_12c_trails.txt app/src/main/cpp/engine/worldgen.cpp
git commit -m "Trails and vistas: verification suite, query budget and device perf report"
```
