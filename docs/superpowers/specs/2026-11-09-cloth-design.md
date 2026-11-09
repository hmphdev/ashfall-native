# Living cloth: simulated garments + anime fold shading

Date: 2026-11-09. Status: proposed.

## Intent and why

The cast's garments do not move. `tools/assets/anime.py` already cuts every skirt, cloak, tabard,
scarf and long ponytail into `cloth_*` rig chains (HANDOFF2 A) and bakes their vertices onto those
parts, but nothing in the engine reads them: `assets.h` parses `swing`, `tail.cpp` only takes
`tail_<n>`, `soft.cpp` only takes `soft_*`. A skirt is therefore a rigid cone that clips through legs
when someone walks and hangs frozen when they turn. That is the single biggest thing standing between
the current characters and "clothes that look like clothes".

Two papers give the shape of a fix that a Snapdragon 665 can actually run:

- **Baraff & Witkin, "Large Steps in Cloth Simulation" (SIGGRAPH 1998)** — cloth as conditions
  C(x) (stretch/shear per triangle, bend per interior edge) with quadratic energies, integrated
  *backwards* (implicit) so stiffness costs stability, not step size: solve `A Δv = b` with
  `A = M − h ∂f/∂v − h² ∂f/∂x`, `b = h(f₀ + h (∂f/∂x)v₀)`, by modified PCG. Pinned DOF are handled by
  filtering (inverse-mass blocks), constraints hold exactly at iteration 0 so the solve can be
  truncated hard, and solid collision enters as a *position alteration* term `y` (they tried and
  rejected Baumgarte stabilisation as noisy). Self-collision is their worst case (up to 58% of frame
  time) — we skip it, as games do.
- **Cordier & Magnenat-Thalmann, "A Data-driven Approach for Real-Time Clothes Simulation"
  (Pacific Graphics 2004)** — the real paper behind "Data-Driven Simulation of Detailed Character
  Clothing": run physics on a *coarse* mesh (4000 fine verts → 82–110 mass points) and get the fine
  mesh purely geometrically, one affine combination per fine vertex expressed in a local frame;
  classify regions tight/loose/floating from how far the garment sits off the body and only pay
  physics where it matters; collisions against hulls *baked from data*, not searched at runtime.
  Their measured split (coarse 75% of CPU, fine pass nearly free) is the budget we copy.

For the look, there is no paper titled "Real-Time Expressive Rendering of Anime Characters" (the
user confirmed it does not exist); the practice it points at is documented instead by Motomura's
*Guilty Gear Xrd* talks (GDC 2015, CEDEC 2024) and the mobile Unity/Genshin anime-rendering talks:
cel shading whose threshold is offset **per vertex** from painted fold/AO data, detail carried in
**vertex properties rather than textures** so it survives close-ups, and inverted-hull outlines whose
**width is a per-vertex channel**, closed up in valleys and opened on creases. Our 32-byte `Vertex`
already has exactly those channels (`c.rgb` albedo, `n.w` ink width) and the dynamic batch is written
on the CPU every frame, so all three are free to drive from the simulation.

## Goals / non-goals / anti-goals

- Goal: skirts, cloaks, tabards, scarves and long ponytails swing, lag a turn, settle, drape over the
  legs instead of through them, and catch the wind.
- Goal: folds *read* — normals recomputed from the deformed surface, concave compression darkened as
  baked AO, crease ink width from the same signal (Guilty Gear's vertex-colour threshold/width, but
  computed instead of painted).
- Goal: no asset rebuild. Everything is derived at load from the shipped `meshes.pak` + `rig.json`
  (`cloth_*` parts and their `swing`), exactly like `TailRig::build` / `SoftRig::build`.
- Goal: no vertex-format change, no shader change, no new draw call — the region rides the existing
  dynamic character batch (`tailVerts_`/`tailIdx_`) and the existing composed index cut.
- Non-goal: self-collision, cloth–cloth between characters, dressing/undressing, wet-cloth or
  tear/deformation of the mesh itself.
- Non-goal: Cordier's offline training data (70+ pre-simulated frames, PCA post-correction LUT,
  Quickhull/GJK hulls). We have no animation clips to train on; the *authored rest shape* is our data
  — it drives the coarse proxy, the fine transfer frames and the hull-based collision.
- Anti-goal: anything that touches `Vertex`'s 32 bytes, the static packs, the perf budget (the sim
  must stay inside the noise the soft chest left: ~0.2 ms for 6 characters on llvmpipe), or
  characters that have no `cloth_*` parts (they must build exactly as they do today).

## Constraints

- Perf: 451 fine verts / 880 tris is the biggest garment set (mara's skirt + scarf). Full-detail BW on
  that is ~1350 DOF and ~2200 conditions ≈ 2 MFLOP/step — too slow for a town at 60 Hz. So: physics on
  a **coarse proxy** (≤ ~90 particles, Cordier's count), fine mesh by transfer only. Sim at 60 Hz,
  accumulated dt capped (the tail's idiom, `acc = min(acc + dt, 0.25f)`), gate 14 m, levels 0–1 only,
  and a hard cap on garments stepped per frame (nearest first).
- Seam: at rest the simulated garment must sit on the authored one, or crossing the gate pops (the
  soft chest's review focus #1). Two guards: bending conditions target the *rest* dihedral angles, so
  the authored silhouette is the equilibrium; and the offset from rest is faded to zero over the last
  2 m before the gate.
- Index cuts compose from the end of a person's range, so gates must be ordered
  `soft (12 m) ≤ cloth (14 m) ≤ tail (40 m)` and the range must read **body, soft, cloth, tail**.
  `world.cpp` therefore runs `moveTailLast`, then `moveClothLast` over what is left, then
  `moveSoftLast` over what is left after that.
- Pinned verts must reproduce the static path bit-for-bit: `body.point(mix(rest, breath*rest, c.a))`
  with `c.a` the packed breath weight and `wind = 0`, as `SoftSim::skin` already does.
- Chunks build on a worker thread: the rig cache is the existing `static` map + mutex idiom.
- `-fno-exceptions -fno-rtti`, C++17, `engine/math.h` idioms (`Vec3`, `Mat4`, `lerpf`, `clampf`,
  `smoothstep`). Dense header comment explaining the *why*, as in `tail.h` / `soft.h`.

## Approaches

Chosen: **A — two-level cloth, coarse BW implicit proxy + baked fine transfer, CPU-skinned through the
existing dynamic batch** (below).

Rejected: **B — full-detail BW on the garment's own grid.** Most faithful, ~2 MFLOP per garment per
step; 6 nearby characters is several milliseconds on the target CPU. Cordier's own numbers say the
coarse mesh is where the physics belongs and the fine pass is nearly free.

Rejected: **C — animate the existing `cloth_*` chains as rigid bones** (rope springs, the tail's
trick). Cheap, but a chain of rigid strips cannot shear, cannot flare at the hem and cannot collide
per vertex: it reads as segmented armour, which is the failure HANDOFF2 warned about ("a rigid part
cannot deform").

Rejected: **D — GPU/compute cloth.** No compute in this renderer's GLES3 baseline, and the dynamic
batch is already CPU-skinned; a readback would cost more than the solve.

Rejected: **E — bake motion offline in the asset pipeline** (Cordier literally). Needs clip data we
do not have (HANDOFF4: "the engine does not consume `rig.json` yet, so I will define the clip schema
first"), a pack format change and an LFS repack of every mesh.

## Design

### `cloth.h` / `cloth.cpp`

`ClothRig::build(full, rig, lod, lodRig)` (the `TailRig::build` shape, cached per model):

1. **Region**: a triangle joins the garment if *any* of its three verts rides a `cloth_*` part (the
   skirt's waist band is on `hips`; leaving those 80 seam triangles static would crack the hem of the
   waist). Verts on non-cloth parts inside the region are *pinned*. Garments are the connected
   components of that sub-mesh (mara: skirt 451 + scarf 54; bandit_4: four tabard panels).
2. **Attachment**: a `cloth_*` part whose rig parent is not a cloth part is the attachment; its verts
   are pinned too (a ponytail has no body verts at all — `cloth_hair_0` hangs off `head`).
3. **Tight/loose/floating** (Cordier's classification, from the body hull instead of a training
   sequence): a garment whose verts all sit within ~1 cm of the hull is *tight* → dropped, no physics,
   stays in the static batch. Skirts and cloaks are floating; this is what stops a skin-tight panel
   from being exploded by its own springs.
4. **Coarse proxy**: vertex clustering in rest space, cell size bisected to land ≤ ~90 particles
   (garments already ≤ 128 verts are used as-is: scarf, tabard panels). Coarse rest position = the
   cluster's centroid; a cluster is pinned if its fine verts are mostly pinned; mass = the fine verts'
   lumped mass (⅓ of each fine triangle's area × density) summed.
5. **Conditions** (BW §"Forces", but built from each rest triangle's own orthonormal frame rather
   than UVs — the asset UVs are scaled per garment (`UV * [1, 0.5]`, `k/A*3`) and would skew `a`):
   per coarse triangle, stretch `C = a(‖w_u‖ − 1, ‖w_v‖ − 1)` and shear `C = a w_u·w_v`, where
   `(w_u w_v) = (Δx₁ Δx₂)·B⁻¹` and `B` is the *precomputed* rest 2×2 inverse; per interior edge, bend
   `C = θ` with `sinθ = (n₁×n₂)·ê`, `cosθ = n₁·n₂`, rest `θ₀` subtracted so the authored fold is the
   equilibrium. Stiffness per garment from the chain's `swing` (0.6 coat = firm, 1.0 scarf = loose).
6. **Hull**: the `TailRig` hull builder verbatim (per row × sector radius about the vertical axis
   through the hips, loose parts excluded, sector max-filtered), because the skirt has to drape over
   the same legs the tail swings around.
7. **Fine transfer data** per fine vert: its coarse triangle, barycentric λ, and its rest offset from
   each of the three coarse verts *in that vert's rest frame*, plus its rest normal. One affine blend
   per vert at runtime (Cordier's wrinkle pass), C0 by construction.
8. **Skins**: the region's pack verts + indices for the full mesh and `_lod1` (the soft.cpp `extract`
   idiom, `skin[1]` falls back to `skin[0]`).

`ClothSim::step(rig, body, breath, t)`:

- Fixed 60 Hz substeps, `acc` capped; first sight or a > 0.5 s gap reseeds at the authored rest pose
  (no warm-up drape, no pop-in).
- Pinned particles are written to their kinematic target each substep and filtered out of the solve
  (BW's `W_ii = 0` block), so a walk, a turn or a hop arrives through the constraints.
- Forces: conditions + BW damping (`d = −k_d (∂C/∂x)Ċ`, and the non-symmetric part of `∂d/∂x`
  dropped, as the paper does), gravity, air drag, and wind — the *same* travelling gust field the
  vertex shader uses for foliage (shaders.h:104-118) sampled on the CPU, so a gust rolls through the
  skirt and the grass together.
- Solve: modified PCG, diagonal preconditioner, filter applied to `b`, residual, `P⁻¹r`, `A·c` and the
  search direction; 8–16 iterations.
- Collision as position alteration (`Δx = h(v₀+Δv) + y`, `y` = the penetration pushed back out along
  the hull normal), plus a ground plane at the body's feet; released when the constraint force turns
  attractive. No self-collision.
- Per-garment budget: nearest `kClothMaxGarments` per frame, the rest draw static.

`ClothSim::skin(rig, body, breath, which, verts, idx)` appends to the shared dynamic batch:

- Per coarse vert: shape-matched rotation `R` (Kabsch/polar on its 1-ring, rest vs deformed) — the
  local frame Cordier's pass needs.
- Per fine vert: `p = body.point(mix(rest, breath·rest, c.a) + Σ λᵢ Rᵢ oᵢ)` blended with the authored
  rest pose by the gate fade and by the vert's pin weight; normal = `Σ λᵢ Rᵢ n_rest`, renormalised,
  packed to int8 exactly like the static verts.
- **Fold AO**: per coarse vert, the 1-ring area ratio deformed/rest; compression (< 1) means the
  surface is bunching into a fold. Mapped to ~[0.78, 1] and multiplied into `c.rgb` (sRGB bytes →
  linear → back), which is Guilty Gear's painted shade offset, computed.
- **Crease ink**: `n.w` scaled by the same signal (creases get a wider hull line, flat panels keep
  127×0.8), which is the CEDEC 2024 width channel driven from the sim.
- `c.a = 0`, `wind = 0` (breath already applied; the dynamic draw forces identity matrices).

### Wiring

- `world.h Person`: `std::shared_ptr<const ClothRig> cloth; uint32_t clothIdx, lodClothIdx;`
- `world.cpp addCharacter`: `moveClothLast` between the tail's and the soft's reorder; the static rig
  cache idiom; the same fail-closed rule (no cloth rig → no cloth cut).
- `engine.cpp`: `cloths_` map, `kClothSimDistance` gate, `DBG_NO_CLOTH`, `msCloth_`/`clothSimmed_` in
  `frameStats()`, `clothOffset(key)` for the film.
- `renderer.h`: `PersonPose::cloth`, `DBG_NO_CLOTH = 4194304`; `renderer.cpp drawCharacters`: add the
  cloth term to the composed cut.

### Verification

- `ASH_SELFTEST`: cloth rig build (regions, pins, clustering, conditions), `moveClothLast` order,
  PCG convergence on a hanging square (it must not blow up and must settle to a catenary), pinned
  verts reproduce the static skin formula exactly, transfer reproduces rest positions at zero motion.
- `ASH_CLOTH=<mesh>[:frames[:gap[:dist[:side]]]]`: the `ASH_SOFT` film idiom — find someone wearing
  the mesh, choreograph a walk-past and a turn, print the peak hem displacement per shot. Plus a seam
  pair at 13.9 / 14.1 m and a `DBG_NO_CLOTH` A/B.
- Look at the frames (PPM → PNG, read the image): hem clear of the legs, no crack at the waist, folds
  shaded, ink not fuzzy.
- Perf: `ASH_CLOTH_PERF` in a busy town with ≥ 6 wearers inside 14 m, `msUpdate` delta vs
  `perf_report_12c_world.txt`.

## Follow-ups (not this round)

- Fabric sheen: `rough` is a per-vertex byte and cloth ships 255 (matte, specular compiled out);
  a silk/satin split needs a shader-side decision about the gate pop, so it is left alone.
- Cordier's post-correction LUT and wrinkle *modes* (bake a few offline drapes in the asset pipeline
  once animation clips exist).
- LOD2 crowds: a 2-particle proxy per garment, or nothing (18 m+ is sub-pixel).
