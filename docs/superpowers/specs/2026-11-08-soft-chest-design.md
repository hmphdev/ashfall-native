# Soft-body chest physics ("Love Handles"-style handle deformation)

Date: 2026-11-08. Status: approved approach (user picked option A), in planning.

## Intent and why

Add soft-body physics (breasts) to the female characters of Ashfall. A full FEM
tetrahedral simulation is not viable on the target hardware (Snapdragon 665 class),
and is unnecessary: the deformation modes that matter (bounce, sway) are captured by
a handful of deformation *handles* whose nearby vertices receive weighted movement,
each handle having compact support (only its local region). This is the reduced model
of arXiv:2608.17930 ("Love Handles", Levin et al.): few handles, compact support,
baked weights. We place the handles geometrically at asset-build time instead of
running the paper's tet-mesh decimation machinery, which exists for ~800k-tet
engineering meshes; our region is ~1k surface verts whose modes we know.

Scope from the user: all female characters (recipes on the default VRM base, not
`base="seed"`), with per-character non-uniform size and softness.

## Goals / non-goals / anti-goals

- Goal: visible, natural lag-and-settle of the chest when a character moves (walk
  bob, turns, leans), plus gravity sag; driven by the body/breath transforms.
- Goal: per-character size (build-time morph) and softness (spring tuning).
- Goal: zero vertex-format or shader changes; reuse the tail pipeline (CPU skinning
  into the dynamic world-space character buffer, ink outline included).
- Non-goal: the paper's offline optimization (vibration modes, decimation). Handles
  are placed geometrically; weights are an analytic compact-support falloff.
- Non-goal: player interaction/collision with hands, clothing layers, LOD2 (18 m+).
- Anti-goal: anything that touches the 32-byte static vertex format, the perf budget
  (no measurable frame cost beyond a few nearby characters), or child-coded
  characters (recipes such as `nell` and `pip` get `bust=0`: no parts, no morph).

## Constraints

- Perf: sim only within ~12 m (close-range effect), full and `_lod1` meshes only;
  ~2 point masses + ~1–2k skinned verts per character is tens of microseconds.
- The dynamic character path draws with identity matrices; CPU skinning must apply
  body *and* per-vertex breath (`aCol.a`) exactly as the shader does, so the seam
  between dynamic and static regions is invisible.
- Index ranges: tail tris are the last `tailIdx` indices of a person's range and are
  cut when simulated. Soft tris must sit *before* tail tris (order:
  body … soft … tail), because soft is gated tighter (12 m) than tail (40 m): the
  composed cut `(tail? tailCut:0) + (soft? softCut:0)` from the end is then always
  correct; soft static while the tail sims (12–40 m) draws the soft region in the
  static mesh, seamlessly (weights are zero at the support boundary).
- Characters with both (catfolk women) must compose; characters with neither are
  untouched.

## Approaches

Chosen: **A — handle springs through the existing tail pipeline** (below).
Rejected: B — GPU skinning via new vertex channels (the 32-byte vertex has no free
channels; every mesh in the game pays; only a couple of characters are ever live).
Rejected: C — the paper's FEM pipeline literally (research machinery to compute what
two hand-placed handles already express).

## Design

### Asset pipeline (`tools/assets/anime.py`, maybe `rig.py`)

- Female base build path (not `base="seed"`): after prims are emitted, find the
  breast region geometrically from the body prim: torso-part vertices, front of the
  chest plane, in a height band under the neck; split L/R by x sign. Compute per
  side: pivot (region centroid pulled toward the chest wall) and support radius.
- Size morph (before emit): scale region verts outward along (vert − pivot) by the
  recipe's `bust` size with the same falloff field, so size varies the shape, not
  just the physics. Preview items get the same morph so `preview_characters.py`
  stays truthful.
- Rig: `add_part("soft_L"/"soft_R", "torso", pivot, soft=softness)`; reassign the
  region's `vertexPart` to these parts. `soft` passes into `rig.json` (the hook
  exists; the engine doesn't parse it yet).
- `bust = (size, softness)` per recipe; default derived from a name hash so unmarked
  recipes still differ; explicit `bust=0` opts out (child-coded recipes).

### Engine

- `assets.{h,cpp}`: parse the `soft` field on rig parts (`float soft = -1`).
- New `soft.{h,cpp}` mirroring `tail.{h,cpp}`:
  - `SoftRig::build(full, rig, lod, lodRig)` → per side: pivot, radius, compact
    support weights `w = smoothstep(1 − d/radius)` over the side's verts, rest
    positions; skins for full + `_lod1`. Cached per model in `world.cpp` like
    `TailRig`.
  - `moveSoftLast(...)` — index surgery twin of `moveTailLast`, run *before* it.
  - `SoftSim::step(rig, body, breath, t)`: two world-space point masses at fixed
    60 Hz substeps; spring+damper toward `body * breath * pivot`; gravity sag and
    inertia from the anchor's acceleration (the tail's `rootVel` idea); displacement
    clamped by size so the mesh can't sink into the ribcage.
  - `SoftSim::skin(...)`: appends world-space verts:
    `wp = body * (mix(rest, breath*rest, aCol.a) + w * Rᵀ(handle − anchor))`;
    normals rotated by the body matrix only (the shader does the same for breath);
    `a = 0` on output (breath already applied), matching `tail.cpp`.
- `world.{h,cpp}`: `Person.softIdx/lodSoftIdx` + `soft` rig pointer; reorder calls
  (soft first, then tail); `PersonPose.soft`.
- `engine.{h,cpp}`: `softs_` map keyed like `tails_`; in the people loop right after
  the tail block: gate `p.soft && level < 2 && d < kSoftSimDistance (≈12 m)`, step,
  skin into the *same* `tailVerts_`/`tailIdx_` dynamic arrays (they become "dynamic
  character verts"; renderer unchanged — one buffer, one draw, outline pass free).
- `renderer.cpp`: the per-person cut becomes
  `(p.tail ? tailCut : 0) + (p.soft ? softCut : 0)`.

### GIF proof (`tools/headless`, `tools/`)

- The headless harness already films physics (`ASH_TAIL=mesh:frames:…` →
  `tail_<n>.ppm`). Add the `ASH_SOFT` twin (frames of a chosen character, close-up,
  while a scripted player approach/turn excites the springs: `teleport`/`face` +
  `simulate` between frames).
- Stitch PPMs to `out/soft.gif` with Pillow. Verify by watching the frames.

### Perf verification

- `simulate()` timing (`msUpdate_`) with several women in range vs. before; headless
  perf report diff. Budget: no meaningful regression (<0.2 ms update on desktop;
  phone check is the user's call later).

## Open calls made by the builder (flagged for review)

- One handle per breast (not two rings): the dominant mode is bounce; a second ring
  is a follow-up if it reads stiff.
- 12 m gate, 60 Hz substeps, spring constants tuned by eye on the GIF; defaults
  conservative (subtle, not comical).
- Normals are not re-rotated by the soft offset (offsets are ≤ ~2 cm; imperceptible).
- Child-coded recipes (`nell`, `pip`) hard-coded to `bust=0`.

## What's left to the builder

Exact region-detection band, falloff curve constants, spring/damping values per
softness, the filming choreography, and whether `moveSoftLast` generalizes
`moveTailLast` or duplicates its 15 lines.
