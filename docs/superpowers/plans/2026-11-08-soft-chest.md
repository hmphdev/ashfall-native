# Soft-Body Chest Physics Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add soft-body breast physics to all adult female characters via two compact-support deformation handles per character, CPU-skinned through the existing tail pipeline, with per-character size/softness set in the asset recipes.

**Architecture:** Asset pipeline tags a procedurally-detected breast region with `soft_L`/`soft_R` rig parts (pivot + `soft` field in rig.json) and applies a size morph. The engine extracts the region into a `SoftRig` at load (compact-support weights from the pivot), simulates two world-space spring point-masses per nearby character at 60 Hz, and CPU-skins the region into the existing dynamic character vertex buffer (`tailVerts_`/`tailIdx_`), so renderer/shaders are untouched except a composed index cut.

**Tech Stack:** C++17 engine (OpenGL ES 3.0, headless GLES harness for tests), Python 3 asset pipeline (numpy/scipy/Pillow), CMake.

**Spec:** `docs/superpowers/specs/2026-11-08-soft-chest-design.md`

## Global Constraints

- Do NOT change the 32-byte `Vertex` layout or any shader (`app/src/main/cpp/engine/mesh.h`, `shaders.h`).
- `app/src/main/assets/textures.pak` and `sky_*.sky` must stay byte-identical; only `meshes.pak` and `rig.json` are rebuilt.
- Follow the existing comment style in `tail.h`/`tail.cpp` (dense header comment explaining the why), and the engine's math idioms (`Vec3`, `Mat4`, `lerpf`, `clampf`, `smoothstep` from `engine/math.h`).
- Sim gate: `kSoftSimDistance = 12.f` metres, character levels 0–1 only (never `_lod2`).
- Recipes `nell` and `pip` get `bust=0` (child-coded; no parts, no morph).
- git: do not commit; leave the working tree dirty for the user.

## Review Focus

1. **Static/dynamic seam pop at the 12 m gate** — a person crossing the gate swaps the chest between static mesh and dynamic skin; at rest they must match. → Task 4 captures a frame pair straddling the gate and diffs the chest region pixels.
2. **Character with both tail and soft regions** — wrong cut composition draws holes or doubles. → Task 2 unit-checks the cut arithmetic; Task 1 orders the reorders exactly as specified.
3. **Child-coded recipes must stay untouched** — → Task 3 asserts `rig.json` has no `soft_` parts for `nell`/`pip`.
4. **Breath double-application** (once on CPU, once in shader) would inflate the chest. → Task 2 self-test asserts the skin formula reproduces `body * mix(rest, breath*rest, aCol.a)` at zero offset, and output verts have `a == 0`.
5. **Worker-thread rig-cache race** (chunks build off-thread; `world.cpp:494-506` is the idiom). → Task 1 uses the identical static-cache + mutex idiom; reviewer checks.

---

### Task 1: Engine — soft rig data (parse, build, reorder)

**Files:**
- Modify: `app/src/main/cpp/engine/assets.h` (`PakRig::Part`, near line 76 `swing`)
- Modify: `app/src/main/cpp/engine/assets.cpp` (rig.json parser, near line 276)
- Create: `app/src/main/cpp/engine/soft.h`, `app/src/main/cpp/engine/soft.cpp`
- Modify: `app/src/main/cpp/engine/world.h` (`Person`, near lines 114-118)
- Modify: `app/src/main/cpp/engine/world.cpp` (`World::addCharacter`, lines 464-521)
- Modify: `app/src/main/cpp/CMakeLists.txt` and `tools/headless/CMakeLists.txt` (add `soft.cpp`; match how `tail.cpp` is listed)

**Interfaces:**
- Consumes: nothing from other tasks.
- Produces (Task 2 relies on these exactly):

```cpp
// engine/assets.h — inside PakRig::Part, next to `float swing = -1;`
float soft = -1;   // >= 0: soft-body handle (softness 0 stiff .. 1 loose); pivot = attachment

// engine/soft.h
constexpr float kSoftSimDistance = 12.f;
struct SoftRig {
    struct Side { Vec3 pivot; float radius = 0; float soft = 0.5f; };
    Side side[2];                       // 0: x >= 0 (character's left), 1: x < 0
    struct Skin {
        std::vector<Vertex> verts;      // as in the pack (rest pose, character space)
        std::vector<float> w;           // per-vert compact-support weight, 0 at boundary
        std::vector<uint8_t> side;      // per-vert 0/1
        std::vector<uint32_t> idx;
    } skin[2];                          // 0 full mesh, 1 _lod1 (falls back to skin[0])
    static std::shared_ptr<const SoftRig> build(const PakMesh& full, const PakRig& rig,
                                                const PakMesh* lod, const PakRig* lodRig);
};
uint32_t moveSoftLast(std::vector<uint32_t>& idx, uint32_t first, uint32_t count,
                      uint32_t base, const PakRig& rig);

// engine/world.h — inside Person, next to tailIdx/lodTailIdx
uint32_t softIdx = 0, lodSoftIdx = 0;
std::shared_ptr<const SoftRig> soft;
```

- [ ] **Step 1: Parse the field.** In `assets.cpp`, next to the existing `swing` parse (`else if (f == "swing") ...`), add `soft` identically. In `assets.h` add the member above.
- [ ] **Step 2: `moveSoftLast` in `soft.cpp`.** Twin of `moveTailLast` (`tail.cpp:148-161`): a part is soft when `rig.parts[i].soft >= 0`; move triangles whose three verts are all on soft parts to the end of `[first, first+count)`; return the moved-index count.
- [ ] **Step 3: `SoftRig::build`.** Mirror `TailRig::build` (`tail.cpp:163-239`) but simpler: find parts with `soft >= 0` named `soft_L`/`soft_R` (accept any `soft_` prefix; side by pivot x sign); per side, pivot = part pivot, `soft` = field value, radius = max distance from pivot over the side's full-mesh verts × 1.15; per vert of those parts (same remap/extract loop as `tail.cpp:105-138`, minus the curve): weight `w = smoothstep(1 − d/radius)` where `d` = |vert − pivot| (use `smoothstep` from math.h; note w is exactly 0 at d ≥ radius). Build `skin[1]` from `lod`/`lodRig` only when `lodRig->parts.size() == rig.parts.size()`, else copy `skin[0]` (the `tail.cpp:210-215` pattern). Return nullptr when no soft parts or no verts.
- [ ] **Step 4: `world.cpp` wiring.** In `addCharacter` after `p.count` is set (line 474/475 area): call `moveTailLast` first (unchanged), then `p.softIdx = moveSoftLast(characters.idx, p.first, p.count - p.tailIdx, base, *rig)` so the range becomes `[body, soft, tail]`; same for the lod range (`p.lodSoftIdx`, using `p.lodCount - p.lodTailIdx`). Rig cache: duplicate the `tail.cpp` static-cache idiom at lines 494-506 for `SoftRig` (same mutex, separate map), setting `p.soft`; on failure zero both soft counts. Leave `_lod2` untouched (keeps everything static).
- [ ] **Step 5: CMake.** Add `engine/soft.cpp` to both lists, next to `tail.cpp`.
- [ ] **Step 6: Self-test hook.** In `tools/headless/headless.cpp` add `ASH_SELFTEST=1` support (early in main, before rendering): build a synthetic `PakRig` with two `soft_` parts and a small `PakMesh` (a few triangles tagged to them), then assert: (a) `moveSoftLast` moves exactly those triangles' indices to the end and returns their count; (b) `SoftRig::build` weights are in `[0,1]`, zero for a vert at radius, positive inside; (c) build returns nullptr when no soft parts. Print `SELFTEST PASS`/`FAIL <name>` and exit nonzero on failure. (No soft rigs exist in packs yet — this synthetic path is the test.)
- [ ] **Step 7: Verify.** `cmake --build build/headless 2>&1 | tail -5 && ASH_ASSETS=app/src/main/assets ASH_SELFTEST=1 build/headless/headless /tmp/opencode/selftest` → `SELFTEST PASS`. Then the smoke shot: `ASH_ASSETS=app/src/main/assets build/headless/headless /tmp/opencode/smoke1 640 360` completes and the ppm files are byte-identical in count vs before (no visual change expected yet — diff one against its git-stashed or pre-run copy if available, else note it).
- [ ] **Step 8: Report.** Files changed, self-test output, any deviations.

### Task 2: Engine — soft sim (step, skin, wiring)

**Files:**
- Modify: `app/src/main/cpp/engine/soft.h`, `app/src/main/cpp/engine/soft.cpp` (add `SoftSim`)
- Modify: `app/src/main/cpp/engine/engine.h` (`softs_` map near line 266, `FrameParams::PersonPose` gains nothing here — it's in renderer.h)
- Modify: `app/src/main/cpp/engine/renderer.h` (`PersonPose` line 112-113: add `bool soft = false;`)
- Modify: `app/src/main/cpp/engine/engine.cpp` (people loop, after the tail block at lines 1660-1678; clear softs_ near line 1684)
- Modify: `app/src/main/cpp/engine/renderer.cpp` (cut composition at lines 701-703)

**Interfaces:**
- Consumes: Task 1's `SoftRig`, `moveSoftLast`, `Person.softIdx/lodSoftIdx/soft`, `kSoftSimDistance`; existing `FrameParams::PersonPose` fields `body`, `breath`, `dist`, `level`; `tailVerts_`/`tailIdx_` (`engine.h:266-267`).
- Produces:

```cpp
// engine/soft.h
struct SoftSim {
    Vec3 pos[2], vel[2];      // handle point masses, world space
    Vec3 lastAnchor[2];       // for anchor velocity (inertia), world space
    bool live = false;
    float acc = 0, lastT = -1;
    // Advances to time t (seconds) at fixed 60 Hz substeps; body/breath are this frame's pose.
    void step(const SoftRig& rig, const Mat4& body, const Mat4& breath, float t);
    // Appends the skinned region (world space) of skin `which` (0 full, 1 lod) to verts/idx.
    void skin(const SoftRig& rig, const Mat4& body, const Mat4& breath, int which,
              std::vector<Vertex>& verts, std::vector<uint32_t>& idx) const;
};
```

- [ ] **Step 1: `SoftSim::step`.** Per side `h`: `anchor = body * (breath * rig.side[h].pivot)`. Fixed substeps: `acc += t - lastT; while (acc >= 1/60.f) substep(1/60.f)` (first call: place both handles at their anchors, zero velocities). Substep per handle: spring-damper toward the anchor plus gravity and inertia —
  `a = -k*(pos-anchor) - c*vel + Vec3{0,-9.8f,0}*sag + kIn*(anchorVel - lastAnchorVel)/dt`
  with `s = side.soft`, `freq = lerpf(6.f, 2.5f, s)`, `k = (2π·freq)²`, `c = 2·lerpf(0.6f, 0.25f, s)·sqrt(k)`, `sag = s·0.35f`, `kIn = 1.5f` (anchor velocity = per-substep `(anchor - lastAnchor)/dt`, smoothed 50%). Clamp `|pos - anchor| ≤ side.radius * 0.6`. Follow `tail.cpp`'s substep structure (line ~355-425) for the time-stepping idiom; gravity is world −Y.
- [ ] **Step 2: `SoftSim::skin`.** For each vert of `skin[which]`: `off = rotPart(body)ᵀ * (pos[h] - anchor)` (h = its side; use the upper 3×3 of `body`, transposed — `breath` is a near-uniform scale, ignore it for the rotation); `base = mix(rest, breath*rest, a/255)` where `a` is the pack vert's alpha byte; `p = base + w * off`; world position `= body * p`; normal = body's normal matrix applied to the pack normal (see how `tail.cpp:425-458` writes world verts and sets `v.a = 0` — do the same; leave the wind byte as packed). Index remap: verts appended in order, idx offset by the pre-append `verts.size()`.
- [ ] **Step 3: Engine wiring.** In `engine.cpp`'s people loop immediately after the tail block (line 1678), mirror its gate:
  `if (p.soft && o.level < 2 && d < kSoftSimDistance && (far ? p.lodSoftIdx : p.softIdx)) { SoftSim& ss = softs_[p.key]; ss.step(*p.soft, o.body, o.breath, t); ss.skin(*p.soft, o.body, o.breath, far ? 1 : 0, tailVerts_, tailIdx_); o.soft = true; }`
  Add `std::unordered_map<std::string, SoftSim> softs_;` to `engine.h` and the `if (softs_.size() > 256) softs_.clear();` sweep next to line 1684. Add a one-line comment at `tailVerts_` noting it now also carries soft regions.
- [ ] **Step 4: Renderer cut.** `renderer.cpp:702`: `uint32_t cut = (p.tail ? (far ? wp.lodTailIdx : wp.tailIdx) : 0) + (p.soft ? (far ? wp.lodSoftIdx : wp.softIdx) : 0);` (order `[body, soft, tail]` makes this exact for the only reachable combos: none / soft+tail / tail-only).
- [ ] **Step 5: Self-test.** Extend `ASH_SELFTEST`: on the synthetic rig from Task 1, (a) with the handle at its anchor, `skin` output positions equal `body * mix(rest, breath*rest, aCol.a)` to 1e-5 (the static-mesh formula — pins the seam and the single-application of breath), and output `a == 0`; (b) after displacing one handle 1 cm and stepping 3 s, offsets decay toward 0 (peak after t+0.5 s < peak at t+0.1 s); (c) a 10 cm forced anchor jump never exceeds the clamp `radius*0.6`; (d) cut arithmetic: for a person with `tailIdx=30, softIdx=18`, simulate `p.tail/p.soft` combos and assert the drawn counts `count`, `count-30`, `count-48` — just the formula, no GL.
- [ ] **Step 6: Verify.** Rebuild headless; `ASH_SELFTEST=1` → PASS; smoke shot as in Task 1 Step 7 (still no visual change: no soft rigs in packs yet).
- [ ] **Step 7: Report.**

### Task 3: Pipeline — region, morph, rig parts, recipes

**Files:**
- Modify: `tools/assets/anime.py` (female base `build`, line 667+; `_Out.emit` wrapper line 712; recipe table line 1173+)
- Create: `tools/assets/test_soft_chest.py`
- Rebuild: `app/src/main/assets/meshes.pak`, `app/src/main/assets/rig.json`

**Interfaces:**
- Consumes: nothing from engine tasks (contract: rig parts named `soft_L`/`soft_R`, parent = the torso part, field `soft=<float>`).
- Produces: rig.json entries `{"name":"soft_L","parent":<torso>,"pivot":[x,y,z],"soft":<0..1>}` (and `_R`) for every default-base recipe except `bust=0`; those characters' chest-region `vertexPart` re-pointed at the soft parts; geometry morphed by size.

- [ ] **Step 1: Region detection.** In the female `build` (after `G = v.pose(ops)`, using posed positions): chest band from the rig pivots — `chest_y = pivots[torso].y`, region = body-prim verts with `part == torso`, `y ∈ [chest_y + 0.06·H, chest_y + 0.30·H]` (H = character height scale), `z >` front plane at the torso pivot's z, `|x| < 0.16·H`. Split by x sign; per side pivot = centroid pulled 35% toward the chest wall plane; radius = max vert distance. Assert the region has ≥ 30 verts per side on the base body; if not, loosen the band once and record it.
- [ ] **Step 2: The emit wrapper hook.** In `build`'s local `emit` (line 712): after computing posed `P`, apply `soft_chest(P, part)` — for each vert, per side: `d = |P − pivot_side|`; if `d < radius`: morph `P += (P − pivot)·(size−1)·w(d)`, and set the vert's part to the side's soft part index. `w(d) = smoothstep(1 − d/radius)`. Applies to every prim incl. garments (they pass through this wrapper). Register parts once per character via `out.add_part("soft_L", "torso", pivot_L, soft=softness)` and `_R` (`anime.py:400-405`; pivots in generator space — compute before `finish()` scales).
- [ ] **Step 3: Recipe field.** `bust = r.get("bust")`; `None` → derive from a stable name hash: `size ∈ [0.9, 1.2]`, `softness ∈ [0.35, 0.65]`; `0` → skip detection/morph/parts entirely. Explicit: `mara (1.0, 0.5)`, `odile (1.25, 0.6)`, `ysolde (1.0, 0.45)`, `ines (0.95, 0.4)`, `lyra (1.05, 0.55)`, `tamsin (0.9, 0.35)`, `brigid (1.1, 0.5)`, `sael (1.0, 0.5)`, `nell 0`, `pip 0`. Others on the default base take the hash default.
- [ ] **Step 4: Test.** `tools/assets/test_soft_chest.py`: builds `mara`, `odile`, `kai`, `nell` in-process (import the module, call the builder the way `build_assets.py` does) and asserts: mara/odile rigs contain `soft_L`/`soft_R` with `soft` fields and pivots on the chest front; odile's region verts are farther from her pivots than mara's pre-morph counterparts scaled by her size (morph applied); kai (seed base) and nell (bust=0) have no soft parts and unmorphed chests; every soft vert's `vertexPart` points at a soft part. Run: `cd tools/assets && python3 test_soft_chest.py`.
- [ ] **Step 5: Rebuild packs.** Rebuild every default-base character and regenerate `meshes.pak` + `rig.json` in `app/src/main/assets/` (use `build_assets.py`'s mechanisms; if `--only` writes to a preview dir, do a full character build instead). **Hard requirement:** `textures.pak` and `sky_*.sky` byte-identical afterwards (hash before/after); if the VRM download fails, stop and report — do not improvise a substitute body.
- [ ] **Step 6: Preview.** `python3 tools/assets/preview_characters.py out/soft_preview.png` (or its per-character mode) for mara and odile; confirm the chest silhouette differs between them and no clothing tears (read the png).
- [ ] **Step 7: Report** with the region stats (verts per side, radius, per-recipe size/softness table).

### Task 4: Filming, GIF, perf

**Files:**
- Modify: `tools/headless/headless.cpp` (add `ASH_SOFT`, mirroring the `ASH_TAIL` block)
- Create: `tools/soft_gif.py`
- Output: `out/soft.gif`, updated `perf_report` notes

**Interfaces:**
- Consumes: Tasks 1–3 (engine honours soft rigs; packs contain them); existing `ASH_TAIL` filming idiom, `Engine::teleport/face/simulate/renderNow`.
- Produces: `ASH_SOFT=<mesh>[:frames[:seconds apart[:distance]]]` → `out/soft_<n>.ppm`; `tools/soft_gif.py <dir> <out.gif>` (Pillow: PPM → GIF, frame duration = the filmed interval).

- [ ] **Step 1: `ASH_SOFT`.** Find a person wearing the mesh near spawn (the `ASH_TAIL` search), place the camera in front and 30° to the side at `distance` (default 2.5 m, chest height). Choreography for excitation: hold 0.5 s (settle), then `teleport` the player in a 0.8 m side-step over 0.3 s (her body-yaw spring turns her → chest angular acceleration), hold 1.2 s (watch the settle). Render each frame at `seconds apart` (default 40 frames × 0.075 s). Also print per-frame max handle offset (from a `SoftSim` accessor or a debug counter) to stdout.
- [ ] **Step 2: Verify motion numerically first.** Max offset series across frames: nonzero after the side-step, decaying after; not pegged at the clamp. If flat-zero, stop and debug (rig loaded? gate distance? `o.soft` set?) — do not ship a static GIF.
- [ ] **Step 3: Seam check.** One frame pair at 11.9 m and 12.1 m at rest; crop the chest 100×100 px region; per-pixel max delta < 8/255.
- [ ] **Step 4: GIF.** `python3 tools/soft_gif.py out out/soft.gif`; read the GIF back (frame count, size) and view a middle frame to confirm framing.
- [ ] **Step 5: Perf.** Headless perf report with 6+ women placed within 12 m of the camera (a city shot): `msUpdate` delta vs the pre-change report in `perf_report_12c_world.txt` < 0.2 ms. Record both numbers.
- [ ] **Step 6: Report** — gif path, offset series summary, seam delta, perf numbers.

## Self-Review Notes

- Spec coverage: region/morph/rig (T3), parse/build/reorder (T1), sim/skin/wiring (T2), GIF/perf/seam (T4); non-goals untouched; constraints pinned in Global Constraints and task steps.
- No `_lod2` sim anywhere; `_lod2` keeps the region in-mesh, so far characters are static and seamless.
- Worker-thread safety is a review point (T1 follows the existing static-cache idiom).
