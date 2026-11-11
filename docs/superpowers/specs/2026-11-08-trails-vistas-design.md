# Trails that lead somewhere, vistas that compose themselves

Date: 2026-11-08
Status: awaiting approval
Scope: C++ engine only (`app/src/main/cpp/engine`: `worldgen.*`, `biome.*`, `world.*`,
`structures.*`, renderer touchpoints) plus the headless harness for shots and perf.
No Kotlin/UI changes beyond what `mapImage` already feeds. No new art pipeline and no new
pack meshes: dressing reuses existing meshes (signpost/bench slots reserved for the
HANDOFF4 D props, wired when those land).

## Intent

The reference is the MegaKit preview render: a composed meadow moment — mossy boulder
cluster with ferns and flowers at its feet, a grove edge framing one flank, a dirt trail
curving through, ground cresting so the horizon closes. Today the plains scatter places
each family through its own independent cluster field (`biome.cpp` plains scatter), so
rocks don't know about groves and flowers don't know about rocks: it reads as scatter,
not as places. And between settlements there are no trails at all — `Piece::STREET`
streets exist only inside villages/cities/outposts (`structures.h`, `world.cpp:1023`).

The user wants a walker to *stumble into* composed views anywhere in the plains, and
wants the dirt trails to be real connective tissue between places — not decorative
paths that fade out and lead nowhere — with routing rigging ready for the day NPCs
travel. Reference, not replica: every vista must vary, or the world feels stamped.

## Goals

1. **Vista sites.** A seeded grid layer of composition sites in the plains (v1 biome;
   others later). At a site, element groups co-locate: boulder cluster + ferns/mushrooms
   at its feet, flower/clover drift on one side, grove edge (autumn or green) framing a
   flank, ground crest or dip closing the horizon. Cadence: a walker in open ground
   meets a site roughly every 60–100 m; sites get a bonus roll where a trail bends or
   the ground crests, so following a road tours them.
2. **Variation.** Each site carries a recipe (which element groups, in which
   arrangement) and its own seed driving scale, rotation and palette. Adjacent sites
   differ by construction (cell hash); the same recipe+transform must not repeat within
   sight.
3. **Trail graph.** A seeded graph over structures (`VILLAGE`, `CITY`, `OUTPOST`,
   `SHRINE`, plus `RUINS`/`OASIS` where they occur): wandering, slope-aware splines
   between them. Every node gets at least one edge unless water isolates it (see
   non-goals). Trails render as worn dirt with grassy fringes; trees and big clutter
   keep out of the road, flowers and pebbles bias to its edges.
4. **Routing rigging.** A `WorldGen` query API returning edges as polylines with width
   and per-segment grade metadata, and nodes with kind/id/position. No consumer this
   pass; the future pathfinding v2 (cross-chunk travel) consumes it without re-deriving.
5. **Trails on the world map** (`mapImage`), so the network reads as geography.
6. **Perf-neutral.** Plains baseline is ~33 fps at 720p on the Mali-G52 test device
   (476k tris, 399 draws, 16 ms CPU submit; `perf_report_12c_world.txt`). Scatter stays
   expected-count-neutral (rearranged, not added); decal ribbon < ~1k verts/chunk;
   chunk-build cost added < ~1 ms.
7. **Seed-pure.** Everything a pure function of seed + position (`worldgen.h`
   contract). Near/mid/far chunks and LOD flips place scatter identically (existing
   invariant: candidates draw the same randoms accepted or not).

## Non-goals

- NPC travelers or any consumer of the routing graph this pass (rigging only).
- 1:1 replica of the preview; hand-placed/authored vistas or trail art.
- New biomes, new art pipeline, new pack meshes, new texture layers (`path_dirt`
  already exists).
- Touching the pending NPC pathfinding v1 spec or its grid/agent design.
- Bridges, fords, ferries: edge candidates that cross a river channel or open water are
  rejected. Fallback when that isolates a node (skip the edge, or a stepping-stone ford
  at the shallowest point) is the builder's call.

## Anti-goals

- Copy-paste vistas: identical recipe + transform repeating within sight.
- Straight ruler roads; trails that dead-end in open field.
- fps regression, chunk-stream hitches, or scatter popping on LOD change.
- Alpha double-blend seams at chunk borders: every ground point must be covered by
  exactly one chunk's ribbon.
- Buying lushness with uniform density increases (the budget is fill-rate).

## Constraints

- Fill-rate-bound low-end GPUs (Mali-G52 / Adreno 610 class); the transparent decal
  pass draws only within 90 m (`renderer.cpp:1417`), so the ribbon alone would pop out
  at distance — the road must also read in far terrain (see How).
- Chunk builds run on worker threads from pure `WorldGen`; grid rolls must cache like
  `cellStructure` (`worldgen.h:100`), not re-roll per candidate.
- Scatter rule lists are append-only: the per-rule RNG stream is keyed by rule index
  (`world.cpp:919`), so inserting rules in the middle shifts old streams.
- `textures.pak` growth: zero.

## Approaches considered

1. **Vista sites + trail splines on existing machinery (chosen).** Explicit seeded site
   layer + trail graph; scatter families gain site/trail affinity so they co-locate by
   sampling shared fields; ribbon reuses the street decal machinery. Compositions are
   guaranteed because sites are explicit; every part reuses an existing system.
2. **Correlated noise only, no sites.** One composition noise field all families sample.
   Least new code, but compositions become accidental: nothing guarantees the element
   groups ever coincide, no cadence guarantee, no way to bias sites to trail bends.
3. **Trail-first: the road generates the vistas.** Sites only along trails. Delivers the
   bend-then-meadow moment exactly, but off-trail wandering goes sparse against "stumble
   into one anywhere"; adding off-trail sites collapses this into approach 1 with extra
   coupling.

## Decided in conversation

- Procedural everywhere; the preview is a reference, not a replica; variation is a
  requirement, not a nicety (identical vistas "feel repetitive").
- Trails are real world features connecting places, or they "feel fake".
- NPC-ready rigging now, but no people on the trails this pass ("just rigging").
- Approach 1.

## How (the decided parts)

- **WorldGen additions.** `trailsNear(x, z, r, out)` and `vistasNear(x, z, r, out)`,
  pure functions of seed + position, grid rolls cached like `cellStructure`.
  Edge rule: each node links to its nearest up-to-two structures within 700 m (mutual
  dedup, degree ≤ 3). Global connectivity is not promised — every edge connects two real
  places, which is what "leads somewhere" means. Trail spline between a structure pair:
  control points with seeded fbm lateral offset (wavelength ~40 m, amplitude ~6 m) plus
  waypoint deviation around steep ground (grade > ~0.3), water and non-endpoint
  structure flatten rings; sampled at ~1.5 m arc length in world space. The polyline
  ends at the endpoint structure's flat rim (the node position stays the structure
  centre; edge metadata records the rim offset). Where two edges cross, the crossing is
  planarised into a junction node: edge ribbons clip to a junction-disc radius and one
  disc decal covers the meeting, so no ground point is ever blended twice.
  Vista sites: ~110 m cell grid, per-cell presence roll tuned to the cadence goal,
  recipe id + site seed from the cell hash, bonus roll in cells containing a trail bend
  or a crest; site radius ~18–28 m depending on recipe. A site is eligible only if the
  plains weight is ≥ 0.6 across its footprint (five sample points) and the footprint
  touches no water and no structure flatten ring. A site is an explicit anchor, not just
  a density field: a deterministic per-site placement pass (seeded by the site) puts its
  guaranteed core — boulder cluster with ferns/mushrooms at its feet, one flower drift
  on the sun side, a grove-edge bias on one flank — while the tag-affinity scatter
  thickens the surroundings. Presence is therefore guaranteed wherever a site rolls,
  which is what makes "composed" real.
- **Scatter affinity.** `ScatterRule` gains a site affinity (tag + radial profile) and a
  trail-band affinity (distance band from the centreline). Site-tagged rules multiply
  acceptance by the site profile (`world.cpp:929-932` is the existing hook shape); their
  uniform base counts drop so expected instances per chunk stay ≈ today's. Flower and
  pebble rules get a trail-edge band (roughly 1.5–4 m) so roads wear fringes of colour;
  tree and big-rock rules keep out of the centreline the way they keep out of streets
  (`streetDistance`, `world.cpp:942`). Rules appended, never inserted.
- **Rendering.** Near field (≤ 90 m): decal ribbon through the street machinery
  (`structures.cpp:1470-1497`): 4-column strip, fbm-wobbled edges, `path_dirt` material,
  polygon-offset as today. The ribbon is sampled at fixed world-space arc length and
  clipped to each chunk's bounds by segment–rect intersection, so neighbouring chunks
  share exact boundary vertices and no ground point is covered twice (no double blend).
  All distances: trail wear is also baked into a terrain vertex channel (pure function
  of position, like the mesh's wind weights) that the ground A/B splat reads. Far chunks
  vertex at 4 m, so the far band is a widened soft falloff (~6 m smoothstep) while near
  chunks carry the exact ~3 m wear plus the decal; the worn layer is the biome's own
  groundB where `path_dirt` is not the choice, so snow caps and rock bands survive the
  road. The LOD handover stays invisible because both bands derive from one distance
  function.
- **Dressing v1** uses existing meshes only: boulders/pebbles at the shoulders, flower
  drifts on the sunny side, a standing-stone marker at junctions. Signpost and bench
  slots are reserved and wired when the HANDOFF4 D props ship.
- **Graph metadata.** Nodes {kind, id, position}; edges {polyline, width, per-segment
  grade}. Query-only this pass.
- **Map.** `mapImage` strokes edges in a map colour so trails read on the world map.

## Calls made at the builder check (mine, not yours)

The reviewer's open questions all settled from your stated intent plus engine reality:

- Edge rule (nearest-two within 700 m, degree ≤ 3, no global connectivity promise),
  rim-ended polylines, and junction planarisation with a disc decal.
- Far-field trail wear as a widened ~6 m soft band (far terrain vertices are 4 m apart),
  worn layer = the biome's own groundB outside the plains.
- Vista sites upgraded from a pure density field to explicit anchors with a guaranteed
  core, so "composed" is a promise, not a hope.
- Site eligibility tested across the footprint, not just the centre.
- The acceptance metric measures composition at site centres and cadence along a walk,
  not point coverage (one site per 110 m cell can never cover 70% of points).

Flag any you would have decided differently while reading.

## Left to the builder

Noise frequencies/amplitudes and grade limits; the recipe table (which element groups,
weights, radii); crest detection method; cache layout for grid rolls; exact fringe band
widths; exact uniform-count thinning (measured, not guessed); ribbon column count,
width and wobble; the water-isolation fallback; junction dressing pick; the verification
coordinate set.

## Verification

- Headless harness renders K=12 random plains coordinates plus M=8 trail-bend
  coordinates at 720p into `docs/shots/`. Acceptance: at N=12 random site centres, ≥ ~70%
  show the recipe's guaranteed core plus at least one affinity group; a random 400 m
  walk in open plains crosses ≥ 3 site radii (the cadence promise) while the ground
  between sites still reads as open meadow; every trail-bend shot shows the
  road entering frame with a site beyond it; no seam line at chunk borders (visual check
  plus a pixel diff across a known border); scatter placement identical across an LOD
  toggle.
- Perf: re-run the device harness at the plains seed/spot of
  `perf_report_12c_world.txt`; fps ≥ baseline − 1, draws +≤ 4 per chunk, chunk-build
  ms +≤ 1.
- Seed purity: same chunk built twice and in different stream order produces identical
  geometry.
