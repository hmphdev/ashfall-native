# NPC pathfinding and tiered simulation — design

Date: 2026-11-07
Status: awaiting approval
Scope: C++ engine only (`app/src/main/cpp/engine`), plus the headless harness. No Kotlin/UI changes.

## Intent

Today NPCs do not move. `Person.pos` is fixed at spawn and "street walkers" only get a visual
patrol offset in `Engine::frameParams()` (`engine.cpp:1521-1551`). They cannot navigate around a
house, and everyone walks through everything if the offset is removed.

We want real movement: NPCs choose somewhere local to go, walk there, and do not clip through
walls, props, water, or steep ground. This is v1 of a longer-lived NPC simulation, so the design
must scale to future uses (cross-chunk goals, war parties) without rewriting the foundation.

## Decisions already made by the user

- **Foreground NPCs get full navigation.** Loaded, nearby people pathfind and move for real.
- **Background NPCs must not run full A\* or per-frame movement.** They should still "do something"
  cheaply (coarse state), because simulating the whole world at foreground fidelity is too costly.
- v1 behaviour is only **walking without clipping**. Schedules, jobs, combat and wars come later.

## Goals

- Foreground NPCs have authoritative, simulated positions; other systems (`talkTarget`,
  `nearbyPerson`, camera focus, dialogue distance) keep working off `Person.pos`.
- Walking respects existing box/circle colliders, water, and slope, and is budgeted per frame.
- Navigation data is built per chunk on the existing worker thread and costs no per-frame work
  when nobody is moving.
- Background agents (unloaded or far chunks) advance on a slow clock without A\*, and reconcile
  cleanly when the player returns.
- The pathfinding layer can later be extended with cross-chunk routing and shared flow fields
  without replacing the grid, agent state, or movement code.

## Non-goals (v1)

- No schedules, jobs, economy, combat, or war resolution.
- No opening doors, entering buildings, swimming, flying, climbing, or riding for NPCs.
- No cross-chunk pathfinding and no shared flow fields yet (seams are designed in).
- No NPC-vs-NPC rigid-body collision; separation steering only.
- No change to LLM personas, dialogue prompts, or the Kotlin talk flow.

## Anti-goals

- Never run A\* for an unloaded/background NPC.
- Never pathfind every agent every frame; never allocate/clear a full grid per search.
- Do not regress player collision, chunk streaming, LOD behaviour, or frame time.
- Do not add third-party dependencies.

## Constraints from the current engine

- Chunks are 64 m and built on worker threads from a pure `WorldGen` (`world.h`, `engine.h:144-182`).
  People exist in every `lod == 0` chunk — both `CHUNK_FULL` and `CHUNK_MID` (`world.cpp:977`,
  `addCharacter` returns only when `lod > 0`, `world.cpp:461-462`). `CHUNK_MID` is used out to
  `kNearLod` (80 m), so people can exist beyond the 60 m render radius.
- Colliders are per chunk: `World::boxes` and `World::circles`; `World::blocked(x,z,pad)` tests both
  (`world.cpp:195-201`). The player is pushed out with the same data (`engine.cpp:793-815`).
- `Engine::update(dt)` runs on the GL thread (`engine.cpp:647-680`); `updateNpc` currently only
  computes talk targets; `frameParams()` builds render poses for people within 60 m.
- Person keys are stable across chunk rebuilds: `"<structure id>:<n>"` (`world.cpp:957-964`).
  Chunk rebuilds otherwise recreate people at their spawn positions.
- The world clock is available as `clockHours_` (one in-game day = 24 real minutes,
  `engine.h:215-216`).
- Headless harness already supports `simulate()`, `peopleNear()`, teleport and streaming
  (`tools/headless/headless.cpp`).

## Approaches considered

1. **Local steering only** (random headings + collision probes). Cheapest, but cannot route around
   concave layouts and gives no foundation for goals.
2. **Dwarf Fortress-style flat per-chunk grid + A\***, with connected components, generation-tagged
   scratch, repath cooldowns, and a per-frame search budget. DF has proven this scales to hundreds
   of agents on a dynamic grid; its main tricks are O(1) component rejection, never clearing maps,
   and throttling. It does not use a navmesh/hierarchy, and it still hits FPS death in the hundreds.
3. **Hierarchical chunk-portal graph + local A\***. Scales to the infinite world, but is roughly
   twice the work and unnecessary while goals stay local. Our map is static per chunk, so unlike DF
   this hierarchy would be cheap to maintain — it is the natural later extension.

**Chosen: 2 for v1, with 3 and flow fields explicitly deferred.** The per-chunk grid, agent state,
budget and movement are shared, so adding portals later touches only the "where next" layer.

## Design

### Tiering

| Tier | Who | Simulation |
|------|-----|------------|
| Foreground | People in loaded chunks within 60 m of the camera | Full: real position, A\*, steering, collision, animation, dialogue |
| Background | Everyone else (loaded far chunks, or unloaded chunks with a saved agent) | No A\*, no per-frame movement; coarse anchor state advanced at 1 Hz |

60 m matches the radius `frameParams()` already uses for people. Foreground agents outside the
render radius are not useful but harmless; keeping the two radii equal avoids visible popping.

Background v1 behaviour is deliberately small: each agent has a `home` anchor and a nearby `bgSpot`
(within ~12 m, chosen from walkable cells of the same connected component). A 1 Hz tick walks
`NpcAgent.pos` toward the current background anchor at walking speed and flips between home and spot
on a seeded multi-minute timer. This is not full nav; it is enough that returning players see people
in slightly different places, and it establishes the `Activity` state that schedules will later
drive. Background positions are abstract only between ticks: every anchor is a valid walkable cell,
and entering the foreground snaps the agent to the nearest walkable cell if the current position is
not one.

### Per-chunk navigation grid (`engine/nav.h`, `engine/nav.cpp`)

- Cell size 1 m, 64×64 cells per chunk. Storage: `walkable` bit, `cost` byte, `component` id
  (32-bit). ~24 KB per LOD-0 chunk, only for chunks that have people.
- Built once at the end of `World::build`, after `makeTerrain`/`makeWater` and after all structure
  and scatter colliders exist, but before the wildlife spawn block (`world.cpp:992-1053`). This
  makes structures, trees, rocks, fences and props obstacles, and keeps people and animals out of
  the grid. Built for every `lod == 0` chunk (FULL and MID).
  - Rasterise `boxes` and `circles` into occupancy (stamp/disc fill, not per-cell collider scans).
  - Mark non-walkable: water (`waterDepth > 0.15`), slope above the player's existing climb limit
    (gradient sampled at ±0.5 m), and a 1-cell interior margin on chunk borders (v1 goals stay
    inside one chunk, so a border margin removes seam cases).
  - Cost: 1 on cells within a street/path half-width (`streets_`), 2 elsewhere. This is a cheap
    version of DF's traffic weights and makes people prefer roads.
  - Connected components via union-find/BFS over 4- or 8-neighbour walkable cells.
- Exposed read-only through `World::nav()`. No GPU upload, no Kotlin surface.
- The grid is deterministic from the seed, so a chunk rebuild produces the same grid. Dynamic
  obstacles (people, the player) are deliberately not baked in.

### A\* runtime

- One shared scratch buffer on the engine side (max 64×64 nodes) with a generation tag per node, so
  searches never clear arrays — the DF `path_tag` trick. Fixed-size binary heap for the open set.
- 8-way movement, no corner cutting (both orthogonal neighbours must be walkable), diagonal cost
  ×√2, octile heuristic. Node expansion cap (default 2000) so a pathological search cannot stall a
  frame.
- v1 searches are confined to the agent's own chunk. The start and goal must be in the same
  connected component; this is checked in O(1) first, which should reject all impossible goals
  before A\* starts.
- Goals are random walkable cells 2–12 m from `home`, same component, at least 2 m from the current
  position. If rejection sampling fails after N tries, idle instead of searching.
- Path smoothing by grid line-of-sight (Bresenham) to remove redundant waypoints.
- Budget: at most 2 A\* searches per update frame across all agents, round-robin. Any agent without
  budget waits. Success sets a repath cooldown; failure applies exponential backoff (2 s → 30 s).
- All of it runs on the GL thread inside `updateNpc`; the grid is read-only after chunk build.

### Agent state and movement (`engine.h`, `engine.cpp`)

- `std::unordered_map<std::string, NpcAgent> npcAgents_`, keyed by the stable person key, surviving
  chunk unload/rebuild. Capped like `walkers_` (clear the least useful beyond ~512).
- `NpcAgent` holds: `pos`, `home`, `yaw`, `speed`, immediate `goal`, `path`, `pathIndex`,
  `walkPhase`, `repathAt`, `stuckT`, `activity`, and a `tier`.
- `NpcAgent.pos` is the single authority while the agent exists. It is mirrored into `Person.pos`
  every tick for foreground agents, and on every chunk insertion/rebuild (FULL↔MID, unload→reload)
  rather than only on first sight, so `talkTarget`, `nearbyPerson`, camera focus and `frameParams`
  never see a stale spawn position. There is no separate `bgPos`: background drift writes the same
  `pos` and, when the person currently exists in a MID chunk, mirrors it there too.
- On first sight of a person: initialise `home` from the spawn, and if `npcAgents_` already has a
  position, write it into `Person.pos`/`yaw` when it is inside that chunk and walkable; otherwise
  snap to the nearest walkable cell, else the spawn.
- Foreground per-frame behaviour:
  - If the agent is the active talker or dialogue is open with them, stand still (cancel the path,
    resume afterwards).
  - Otherwise, when idle timer expires, pick a goal, path (budget permitting), and follow waypoints
    at 1.1–1.4 m/s. On arrival, idle 2–8 s; repeat.
  - Steering seeks the next waypoint, adds light separation from other foreground agents and the
    player (so they do not walk through people), then resolves against box/circle colliders with a
    0.3 m radius using the same push-out logic as the player. If displacement is far below what was
    asked for, start a stuck timer and repath.
  - Ground height comes from `World::height()`; yaw is smoothed toward heading. `Person.pos` is
    updated each tick so talk targeting, walk-away detection and the camera focus keep working.
- `frameParams()` loses the fake `streetWalker` patrol block. `PersonPose` uses the agent's walk
  phase, speed, body yaw and a small walk lean/roll; breathing, sway, head tracking, tail and
  dialogue behaviour stay as they are.
- `streetWalker()` and `walkers_` are removed.

### Player collision with moving people

- `World::addCharacter` stops adding the static `addCircle(x, z, 0.35)` collider for **non-beast**
  people only. Wildlife and the wild horse keep theirs (they are animated in place, not simulated,
  and `isBeastMesh` covers `horse`); otherwise the player would collide with a ghost at the spawn
  after the NPC walks away.
- `updatePlayer`'s collision pass gains a dynamic pass over foreground agents (or people within
  ~5 m): push the player out to `radius + 0.3`. This preserves the current "you cannot walk through
  a person" feel and costs O(nearby people).

### Chunk lifetime

- When a chunk unloads or drops to a far LOD, its agents switch to the background tier: their
  `NpcAgent` stays in the map, no A\* runs, and the 1 Hz background tick moves `bgPos` abstractly.
- When a chunk reloads, `addCharacter` spawns the person as usual; the engine then applies the saved
  agent position as described above. Keys make this exact.
- Agents for unseen people are never pathfound. The background tick is O(number of saved agents) at
  1 Hz, with a capped map size.

### Future seams (not built in v1)

- **Cross-chunk:** add a portal graph over chunk-border walkable runs and run HPA\* on top of the
  same per-chunk grids, falling back to local A\* inside each chunk. Chunk rebuilds recompute the
  local portals deterministically.
- **Wars / many agents to one destination:** compute one Dijkstra flow field per destination on the
  chunk grid (generation-tagged) and let every agent follow its gradient, instead of N A\* paths.
- **Background:** replace the v1 anchor drift with an abstract activity/region graph; never run
  navigation for unloaded agents.

## Files touched

- New: `app/src/main/cpp/engine/nav.h`, `app/src/main/cpp/engine/nav.cpp` (grid, components, heap,
  A\*, LOS smoothing).
- `world.h` / `world.cpp`: add `NavGrid` to `World`, build it, expose it, drop the person collider
  from `addCharacter`.
- `engine.h` / `engine.cpp`: `NpcAgent` map, `updateNpc` movement/behaviour, background tick,
  budget and backoff, dynamic player collision, remove fake patrol from `frameParams`, remove
  `streetWalker`/`walkers_`, extend `peopleNear`/add a small debug report for tests.
- `tools/headless/headless.cpp`: add an `ASH_NPC` scenario.
- CMake source glob already picks up new engine files; no build config change needed.

## Testing

- **Grid sanity (headless):** for a fixed seed and village chunk, assert streets are walkable,
  house interiors are not, and a house separates its interior component from the street component.
- **`ASH_NPC=<seconds>` headless run:** teleport to a village, simulate N seconds, then assert:
  - at least one person moved more than 1 m and kept a believable yaw;
  - no **foreground** person's final position is inside a box/circle collider, in water, or on an
    unwalkable cell (exposed by the debug report); background agents are reconciled to a walkable
    cell when they enter the foreground, so they are checked then;
  - two runs from the same seed produce the same set of final positions (determinism);
  - frame stats stay within the current budget; record the `npc` phase milliseconds before/after.
- **Interaction regression:** talk target still resolves while a person moves; walking away still
  ends the conversation; dialogue freezes the speaker in place.
- **Streaming regression:** teleport away and back; people reconcile to saved positions without
  spawning inside geometry.
- **Visual check:** headless screenshots of a village at 0 s / 10 s / 30 s to verify walk poses and
  that nobody clips a wall.

## Performance expectations

- Grid build: a few thousand cells plus collider rasterisation per chunk, on the existing worker;
  no measurable frame cost.
- A\*: ≤2 searches/frame, ≤2000 nodes each, one reused buffer; target well under 0.5 ms/frame on
  the Adreno 610 test device.
- Foreground agents: O(dozens) per frame; background: O(hundreds) at 1 Hz, no allocation in the
  steady state.

## Calls I made (not user decisions)

- 1 m cells, 64×64 per chunk; 60 m foreground radius; 2 searches/frame; 2000-node cap.
- Street cost 1 vs 2 elsewhere.
- v1 background uses anchor drift, not a schedule.
- Goals stay inside one chunk; border cells are non-walkable for now.
- Nav grid is built for every `lod == 0` chunk, after scatter and before wildlife; people and
  animals are excluded from the grid.
- `NpcAgent.pos` is the single authority, mirrored into `Person.pos` on every tick/reload.
- Wildlife keeps its static collider; only non-beast people get dynamic collision.
- The headless validity check applies to foreground agents; background agents are validated when
  reconciled into the foreground.

## Open questions

None blocking. The user has approved the foreground/background split; the remaining choices above
are builder-level and can be revised without changing the shape of the work.
