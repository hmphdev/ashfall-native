# GPU-resident grass + flowers: port plan

Port of the WebGL three.js system (`/root/refs/small-magic/src/grass.js`, `air.js`, `meadow/world.js`, `quality.js`)
into the Ashfall GLES 3.0 engine. This document is the implementation contract; every section names the
functions, uniforms and line numbers it touches.

Source of truth for all line numbers below:
- source: `refs/small-magic/src/grass.js` (215 lines), `air.js`, `meadow/world.js` (1630), `quality.js`
- target: `app/src/main/cpp/engine/` in this worktree

---

## 1. Inventory of the source GLSL and the Ashfall equivalent

The source system is **instanced**: `createGrass` (grass.js:62) builds a single-blade strip mesh
(`segs` quads, `-1..1` x, `0..1` y) with an `InstancedBufferAttribute seed` (vec4 of LCG-random floats,
`seeds()`, grass.js:54) and `instanceCount` blades. Every blade's world position, height, colour and
lean is computed **in the vertex shader each frame** from `seed`, the camera, and CPU-baked ground
textures. There is no per-blade CPU state at all. That is the core idea to port; everything else is
plumbing.

### 1.1 Snippet-by-snippet

| Snippet (grass.js) | Lines | What it does | Inputs |
|---|---|---|---|
| `PLACE` | 15–24 | wraps each blade's tile-local `seed.xy` to the nearest tile repeat around the camera (`gW`), computes distance to camera, samples ground maps at `gW`, fades blade in/out (`gKeep`) by `uFade` (x: fade-out start, y: end, z: raggedness, w: inner edge), floods under water | `uTile`, `uFade`, `tHeight`, `tKind`, `tState` (via `stateAt`), `uFlood`, `cameraPosition`, `uRide` (16 mats), `uMap` |
| `LEAN` | 26–52 | blade lean vector `gLean`: base lean from seed angle, wind `uWind.xy*uWind.z` + gust noise `aNoise`, flutter sin, 4 push points `uPush[4]` (xy pos, z radius, w strength, can be negative = pull), gust front `uGust`/`uGustDir`/`uGustTail` with tail-springback, blast ring `uShock`, whirl `uTwist`, frost stiffening `gState.g`; clamped to length 1.5 | `uWind`, `uNow`, `uPush[4]`, `uGust`, `uGustDir`, `uGustTail`, `uShock`, `uTwist`, `stateAt` |
| grass vertex (PLACE+LEAN+body) | 69–101 | growth `gGrow` from `gKind.a` and `gState` (burnt shrinks, overgrown grows), height = `uSize.y * (0.5+0.8 sw²+0.25 sz) * gGrow * gKeep * noise`, scorch thinning, width `uSize.x*(0.7+0.6 sz)*(1+dist*uSize.z)`, camera-facing across vector, tip/root colours from `meadow()` + `uG3`+`uAsh`+`uFrost` mixes, glow varying `vGlow` (burning/frost), `vSeal` | `uSize`, `uG3`, `uAsh`, `uFrost`, `uScorch.w`, `uSun`, `uSunCol`, `uNow`, `sealLight`, `lamps`, `lit`, `air`, `meadow`, `aNoise` |
| grass fragment | 102–114 | gradient root→tip albedo, translucent back-light `pow(dot(-V,uSun),2)`, tip gloss, gust sun sparkle, lamp light, burning tip glow `vGlow.x * vT³`, seal light, frost glitter (hash grid re-seeded over time) | varyings + `uSun`, `uSunCol`, `lamps`, `air` |
| `FLOWER` | 148–156 | picks flower kind 0–4 from zone noise + seed, presence `fThere` from `gKind.b` (flower density) & `gKind.a` & `gKeep` & state, stem height `fTall`, top position with lean | `aNoise`, `gKind`, `gState`, `gKeep`, `gLean`, `seed` |
| stem vertex/frag | 163–171, 173 | 5-tri stem strip, lean + billboard around eye; colour `uG4` ramp lit by `outgoingLight.g` | `uG4`, `lit`, `air` |
| head vertex | 177–186 | quad at stem top, expanded **in view space** (`project_vertex` replaced: `mvPosition.xy += position.xy * fSize`, grass.js:207–210) so heads face the camera, petal count per kind in `vKind.x` (4/8/13/5/1), petal colour `uPetal[5]` | `uPetal[5]`, `fSize` |
| `HEAD` fragment (procedural petals) | 120–141 | from `vC` (quad -1..1) and `fN` petals: radial petal SDF with rotationally-repeating angular term `fAng/2π*fN + vKind.y`, hue tone `fTone`, eye disc `fEye`, tuft kind (fN=4?) uses 6 hashed florets; fwidth-AA, discard < 0.03 | `vC`, `vKind`, `vCol`, `uScorch.yz` |
| head fragment body | 187–193 | petal albedo with scorch mixes, fixed eye colours by kind, back-light + lamp light, alpha `fA` | `lit`, `lamps`, `air`, `uScorch` |

Uniforms the snippets assume (defined in `air.js:22–61`, injected by `shadowed()`, air.js:209–218):
`uNow uSun uSunCol uSkyCol uHaze uHazeSun uAirK uScorch uWind uPush[4] uGust uGustDir uGustTail
uShock uTwist uFlood uLamp[4] uLampCol[4] uMap uG1..uG4 uEarth uSand uAsh uFrost tHeight tKind tState`.
Helper functions used: `mapUv` (air.js:124), `stateAt` (air.js:126, ragged-edge offset read of
`tState`), `meadow` (air.js:187–194: tip/root green from 3 noise octaves + uG1..uG4), `aNoise/aHash`
(air.js:117–118), `sealLight`/`wellLight`/`seal` (air.js:128–186, sigils — NOT ported), `lamps`
(air.js:113), `lit` (air.js:115), `air` fog (air.js:110).

### 1.2 Ashfall equivalents: reuse vs new

**Reuse directly (already in `shaders.h` / `renderer.cpp`):**
- **Per-vertex blade lighting.** `kLitVS` `#if FIXED_BLADE` block (shaders.h:154–178) computes full
  cel lighting + shadow tap per vertex into `vBlade`; `kLitFSBody` blade path (shaders.h:420–433)
  adds haze and finalizes. This is exactly the source's `lit(gAlb, gSh*(0.5+0.5*vT), 0.3+0.7*vT)`
  philosophy (a 1–3 px blade needs no per-fragment shading) and we keep it. The grass fragment
  shader's translucent backlight and gust sparkle must move **into the vertex stage** to keep this.
- **Wind field.** `kLitVS` wind block (shaders.h:113–126): one world-space travelling gust + 2 waves
  + per-blade phase hash, shared with the terrain's ground wave (kLitFSBody `grassy` path,
  shaders.h:460–473) and all foliage. Keep this as the `uWind`-equivalent; do **not** port the
  source's separate `aNoise(gW*0.055 - uWind.xy*uNow*0.85)` gust term — the existing field already
  reads as rolling gusts and is shared with the ground, which the source achieves with a different
  trick. Optionally add a `uGustDir * uGustStrength` term (see §3) that rides the existing field.
- **uPush rim / player parting.** `kLitVS` `uPush` blocks (shaders.h:127–140): ring-tuft rim fade +
  part-around-player. The source's `uPush[4]` loop is a superset (4 points, arbitrary strength,
  pull-in). Plan: extend to the uniform array form (§3), keeping the existing player point as
  `uPush[0]`.
- **uFade cull.** `kLitVS` (shaders.h:180–182) throws vertices beyond `aCol.a * 510 * uFade.x`
  beyond the camera — the source's `gKeep` distance fade does this job in the new system via
  `uFade` vec4 semantics instead (per-blade ragged fade). Both survive: `gKeep` scales **height and
  presence** (a soft distance fade), the existing cull stays for the chunk-scatter batches.
- **Program factory.** `Renderer::buildLit` (renderer.cpp:384–443) already compiles per-mode
  specialised programs with baked defines; the new grass program is one more mode (see §5) or a
  standalone program like water (recommended — see below).

**Must be new:**
- **Tile wrap** (`gW` computation, grass.js:16–17): no equivalent. Trivial: 3 lines.
- **Instance seed attribute** + instanced drawing. **The engine has zero instancing today**
  (verified: no `glDrawElementsInstanced`, `glVertexAttribDivisor` or `instanceCount` anywhere in
  `app/src/main/cpp`). Build it — §6.
- **Ground texture sampling in the vertex shader** (`tHeight/tKind/tState`): no equivalent; the
  terrain is a baked vertex-coloured splat mesh per chunk. Needs a CPU-baked "grass ground" texture
  (§2) and **vertex texture fetch**, the main Mali risk (§5).
- **Blade colour ramp** `meadow()`-equivalent: Ashfall already has the CPU twin
  `meadowHue()` (world.cpp:45–63) and per-tuft tints. In the new system colour is computed in the
  shader from the ground texture + seed (source `meadow()` port, ~12 lines) OR baked into the
  texture's channels. Recommendation: bake a compact palette index into the texture and do the mix
  in-shader, so day/night stays free (lighting is already per-vertex).
- **Flower petal procedural fragment shader**: entirely new, self-contained (§4).

**Recommended program strategy:** do **not** add a 14th `kLitModes` entry. The grass/flower vertex
shader shares almost nothing with `kLitVS` (no skin, no rig, no normal attribute use, but needs
seed/instance attributes and texture fetches). Build a **standalone pair of programs**
(`kGrassVS/kGrassFS`, `kFlowerVS/kFlowerFS`) in `shaders.h` following the water program pattern
(`kWaterVS`/`kWaterFSHead`+`kWaterFSBody`, renderer.cpp:388–393 for uniform lookup pattern), sharing
`kFinalize` and the frame's lighting uniforms. Rationale: `buildLit` specialises a 300-line uber-vertex
shader; the grass VS replaces nearly all of it, and mode-count growth there costs compile time on
every quality change. The blade program's `FIXED_BLADE` per-vertex lighting block is copied into the
grass VS as a function.

### 1.3 Geometry per layer

Source config (`meadow/world.js:616–620`, full quality):
- grass ring A: `count 300000, tile 30, segs 4, fade [10,15,6,-100], size [0.016, 0.42, 0.012], seed 11`
- grass ring B: `count 420000, tile 104, segs 2, fade [34,52,14,9], size [0.03, 0.46, 0.022], seed 23`
- flowers: `count 110000, tile 84, fade [32,42,8,-100], seed 37`

Ring A = near detail (4 segments, 9 verts/blade: 2*segs+1 verts, 2*(2*segs-1)+1... indices
`2*segs*3-3+3`... exactly `(segs-1)*6+3+3 = 6*segs` indices); ring B = the far field, 2 segs
(5 verts, 12 indices). Quality scales instance count and blade width (`less(share, wide)` grass.js:86;
`quality.js` `grass`/`grassWide`: high 1/1, medium 0.5/1.35, low 0.3/1.6).

Ashfall budget (mobile, GLES3, no MSAA): start at roughly a **tenth** of the source counts:
- near layer: 40k instances, tile 24 m, segs 3, fade [8, 14, 5, -100], size ≈ [0.02, 0.42, 0.014]
- far layer: 60k instances, tile 96 m, segs 2, fade [24, 46, 12, 8], size ≈ [0.035, 0.5, 0.025]
- flowers: 12k instances, tile 72 m, fade [22, 34, 8, -100]
These are quality-tier variables (§5); `less()` becomes setting `grassInst_` instance-count + a
`uSize.x` multiplier uniform, driven from `Quality`.

---

## 2. Ground texture design (replaces tHeight/tKind/tState)

### 2.1 What the source stores

`meadow/world.js:294–316`, all over the fixed 256×256 m map:
- `tHeight`: RGBA **half-float**, 512×512 (0.5 m/texel). r = height, g = dug delta, b = bare, a = ride
  matrix index. Linear filter, clamp.
- `tKind`: RGBA8 512×512. r = path (bare earth), g = shore, b = flower density, a = grass grows.
- `tState`: RGBA8 **256×256** (1 m/texel). r = burnt, g = frozen, b = burning now, a = overgrown.
  Written by fire/frost spell sim (`fire.js`, `spells.js` melt()), read with a ragged offset
  (`stateAt`).

### 2.2 Ashfall design: one RGBA8 texture, two bands

Our world is endless and streamed; the grass only exists within `grassFar` (48 m default, quality
20–48 m) + tile margin of the camera, and the terrain is procedurally pure (`WorldGen::ground`).
So: **one player-following "grass ground" texture**, CPU-baked on the existing `nearWorker` thread.

- **Resolution / footprint:** 192×192 RGBA8 covering **160×160 m** (0.833 m/texel, ~1 texel/blade at
  our density — matches the source's 1 m state texels). 147 KB upload. Linear filter,
  `GL_CLAMP_TO_EDGE`, no mips. Follows the camera in **whole-texel steps** (snap the covered rect's
  origin to `0.833 m` grid) so walking never swims.
- **Channel layout** (merges tKind + tState + a height band):
  - **r = grass presence** 0..255 (source `gKind.a`): `ScatterRule`-family blade density via
    `clusterDensity` (world.cpp:35) × biome weight from `Ground::mix` (already blended), ×
    settlement/trail keep-out (reuse `buildGrassRing`'s tests: structures `structuresNear`,
    `river > 0.05`, `h < kSeaLevel + 0.3`, `trailFactor`), × the `grassHeightScale` field
    (world.cpp:68) is kept separate (see g). This replaces both the source's `gKind.a` and our
    ring's per-tuft density test.
  - **g = height band:** quantised ground height. Height range within 160 m is bounded by terrain
    relief (~±30 m); store `(h + 32) / 64` in 8 bits = 0.25 m steps — too coarse for blade roots
    (blades would float/sink up to 12 cm, visible at the feet). **Decision: use RGBA16F or split
    into a second texture.** Recommended: **two textures**:
    - `tGrassKind` RGBA8 192² (r presence, g flower density (source `gKind.b`, from
      `flower3_/flower4_/clover_`-rule cluster fields + site group 2 affinity), b burnt/scorch
      state, a frost/snow state — see below),
    - `tGrassHeight` **R16F or RG16F** 192² (r = exact `gen->height(x,z)` in metres; g spare —
      could hold `height + grassHeightScale` blend or the meadow palette index).
    Half-float textures are filterable in GLES3 core (`GL_RGBA16F` is filterable; `texture()`
    allowed in vertex shaders for float formats). Verify `MAX_VERTEX_TEXTURE_IMAGE_UNITS > 0` at
    init (renderer.cpp `init()`, near the extension checks) — see risks §5.
  - **b = scorch/burnt** (source `tState.r` + `uScorch` drift): the ember-wastes biome already
    carries `Biome.ashFall`/glowing cracks; store `mix.weight(ember_wastes)` and any future
    dynamic burnt state. At v1: `ash` climate noise weight (`Climate.ash` from `WorldGen::climate`)
    → drives the `uScorch.w`-style thinning and `uAsh` colour mix **in the shader** from this
    channel. No writer thread needed beyond the bake.
  - **a = frost/snow** (source `tState.g`): `Biome.snow` weight from `Ground::mix` +
    `wx_.wet`-frozen? At v1: snow-biome weight → white-tipped blades + stiff lean (source
    `gLean *= 1-0.7*gState.g`).
  - Palette: `uG1..uG4` equivalents come from the biome blend as **uniforms** set per frame by the
    engine (plains lime vs. autumn grove), matching `meadowHue`'s two palettes; the shader does the
    source `meadow()` noise mix using `aNoise` (port the 8-line hash/value-noise, air.js:117–118 —
    it does not exist in our shaders; note `kWaterFSBody` has an inline 1-D hash only).

### 2.3 Who writes it, when

Reuse the **`nearWorker`** loop (engine.cpp:104–133) — it already owns "bake a player-centred thing
on a low-priority thread, hand it to the GL thread with a generation id". Replace the
`buildGrassRing` call with `bakeGrassGround(*g, x, z, kindOut, heightOut, gen_)` (new function,
suggested home: `world.cpp` next to `buildGrassRing`):
- loop 192×192 texels, call `g->ground(px, pz)` + the keep-out tests. `WorldGen::ground` is pure and
  memoised (river buckets etc.), 36,864 calls per bake ≈ a few ms on a worker — acceptable at the
  same 1.5 m walk cadence the ring used (`engine.cpp:423`), but bake **less often**: height/terrain
  only changes at biome boundaries; only re-bake every **8 m walked** or when the dominant biome id
  changes. Keep a "did anything change" dirty flag for the state channels.
- The GL thread consumes it in `Engine::update` where `setNearGrass` was called (engine.cpp:411–418):
  new `renderer_.setGrassGround(kindPixels, heightPixels, genId, camX, camZ)` that does
  `glTexSubImage2D` (orphaning not needed; the texture is static-sized).
- The baked rect's world origin goes to the shader as `uGrassMap = vec4(x0, z0, 1/size, size)`
  (source `uMap` pattern, air.js:56).

The `tHeight` ride-matrix/`uRide`/cap-slide machinery (world.js:107–254) and `uFlood` are **not
ported** — we have no cut-earth mechanic. Drop `gRide/gRideM` from `PLACE`.

### 2.4 What replaces buildGrassRing/setNearGrass

- `buildGrassRing` (world.cpp:1749–1813) and `World::sortCells` call in `nearWorker` — **deleted**
  (keep the function for one release behind a debug flag if desired; it is the A/B fallback).
- `Renderer::setNearGrass` (renderer.cpp:689–698), `nearGrass_`/`nearCells_` batches
  (renderer.h:169–170), `clearChunks`'s `freeBatch(nearGrass_)` (renderer.cpp:683) — replaced by
  `setGrassGround` + a one-time static **instance buffer** upload.
- The static geometry (blade strip × 2 layers + flower stem/head quads) is built once at
  `Renderer::init` and never touched again; the seeds are one `glVertexAttribDivisor(1)` buffer per
  layer, uploaded once. Quality changes only re-draw with a smaller `instanceCount` — exactly the
  source's `less()` (grass.js:86).

---

## 3. Uniform and state plumbing

Mapping (source → Ashfall), all set in `Renderer::render`/new `drawGrass()` in the same places the
blade path is set today (renderer.cpp:1707–1723):

| Source uniform | Ashfall equivalent | Where set |
|---|---|---|
| `uNow` | `uTime` = `f.time` (engine.cpp:3029 `f.time = time_`) | new grass program, `frameUniforms`-style block in `drawGrass` |
| `cameraPosition` | `uCam` = `f.camPos` | same |
| `uTile` | new `uTile` (vec2, per layer: 24/96/72) | `drawGrass` per layer |
| `uFade` | new `uFade` (vec4, source semantics: [from, to, raggedness, inner]) — **name collision**: our `kLitVS` `uFade` is a vec2 LOD cull. The grass program is standalone, so no conflict; keep the source name. | per layer |
| `uSize` | new `uSize` (vec3: half-width, height, distance-widening) × `grassWide` quality factor | per layer |
| `uWind` (xy dir, z strength) | new `uWind` vec4 — derive from existing wind state. The engine's weather has `wx_.rain`/overcast and audio wind (engine.cpp:2673 `p.wind`), but **no world-space wind vector uniform**. Introduce one: `Vec3 windDir{0.85, 0.53, 0}`-style constant + strength from overcast/altitude; drive rain slant (engine.cpp:2930 `const Vec3 wind{0.9,0,0.35}` is hardcoded — promote it to `wx_.wind` member) | engine.cpp weather update (`updateWeather`, engine.cpp:2582+), passed via `FrameParams` new field `Vec4 wind` |
| `uPush[4]` | new `uPush` vec4 array, GLSL-side loop (grass.js:40). Slot 0 = player (pos `player_.x/z`, radius 1.1, strength `0.5 + 0.25*min(1,speed/4)` — exactly the source `world.update`, world.js:1623; we have `player_.vx/vz`). Slots 1–3 = combat events (future: explosions, gust spells); wire them to `FrameParams` new `Vec4 push[4]` filled in `frameParams()` (engine.cpp:3590+). Replace the existing per-vertex `uPush` scalar blocks in `kLitVS` (shaders.h:127–140) **only for the grass program**; chunk blades keep the scalar path until the ring is retired, then migrate | `frameParams()` + `drawGrass` |
| `uGust/uGustDir/uGustTail` | **skip at v1** (no gust spells). Reserve the uniform slots as zeros. The existing `kLitVS` wind field gives ambient motion. | — |
| `uShock` | skip at v1; zero. (Combat has no ground shock ring today; if added later, one vec4.) | — |
| `uTwist` | skip | — |
| `uFlood` | skip (no shrine water) | — |
| `uScorch` | new `uScorch` vec4: x global ash-pale, y charred, z dried, w grass-gone. Set from biome blend: `FrameParams` new field; engine computes from `hereWeights_`/ember-wastes weight + `Climate.ash` | `frameParams()` |
| `uAsh`, `uFrost` | new vec3 colour constants (`#2a2622`, `#dff2ff` in the source; match ember-wastes/snowfield palettes from `biome.cpp`) | `drawGrass` |
| `uG1..uG4` (meadow greens) | new per-frame vec3 uniforms from the biome blend; reuse `meadowHue`'s lime + warm palettes (world.cpp:53–59) as the two sets, mixed by the autumn-grove weight | `frameParams()` |
| `uPetal[5]` | new; source values `#e8452f #3f6fe6 #fff6e4 #f7cf2a #f09ac8`; tune per biome (cherry grove pinks, plains whites/yellows) | `drawGrass` |
| `tHeight`/`tKind`/`tState` | `tGrassHeight` (R16F) + `tGrassKind` (RGBA8) per §2; bound to two new texture units (3 and 4 — check the free slots after sky=3; use `GL_TEXTURE4/5` and record them) | `setGrassGround` binds; `drawGrass` sets samplers |
| `uSun/uSunCol` | `uSunDir` = `sunDir_`, `uSunCol` = `curSun_` (weather-adjusted; renderer.cpp:1595–1600) — already computed in `render()` | `drawGrass` |
| `uSkyCol` | `curHemiSky_` | `drawGrass` |
| fog `air()` | existing `uHaze.x/y` + `uFogCol/uFogSunCol` — reuse the blade FS haze block verbatim (shaders.h:424–431) | `drawGrass` |
| `lit()` sun/sky factors | the `FIXED_BLADE` per-vertex lighting block (shaders.h:154–178) — reuse; add the source's `gBack` translucent term (`pow(dot(-V,uSun),2) * vT`) and sun-through-the-blade tint there | grass VS |
| `lamps()` (4 lamps) | our 2 point lights `uPLPos/uPLCol` (already in `kLitFSHead`) — evaluate in the grass **vertex** stage (2 lights, cheap) | grass VS |
| shadow tap | `uShadowVP`/`uShadow` — reuse exactly as the blade program does (one `texture(uShadow, shadowCoord)` per vertex, with the same bounds guard) | grass VS |
| `uMap` | `uGrassMap` (baked rect origin) per §2.3 | `drawGrass` |
| `uRide[16]` | dropped | — |

New uniforms total: `uTile, uFade, uSize, uPush[4], uWind, uScorch, uAsh, uFrost, uG1..uG4,
uPetal[5], uGrassMap, uGrassKind, uGrassHeight, uInstFade` (the per-layer instance share) — all in
the standalone grass/flower programs, none touching `LitProgram`.

Weather state that grass reacts to today: `f.wet` darkens blades? (source has no wet-grass term; add
`albedo *= 1 - 0.3*uWeather.x` to match terrain — cheap, consistent). Frost/snow via `tGrassKind.a`
per §2. There is **no burnt/scorched dynamic state** in the engine today (ember-wastes is static
biome) — that's why the scorch plumbing is uniform-level, not a state texture.

---

## 4. Flowers

Two instanced draws sharing the same seed buffer and `PLACE`/`LEAN`/`FLOWER` vertex code (source
`createFlowers`, grass.js:146–215):

1. **Stems:** 5-vertex strip (`[-1,0],[1,0],[-1,.5],[1,.5],[0,1]` ×3 tris), instanced, lean applied
   at 0.42× stem height, billboard around the view axis (`fSq = perp of toEye`), colour = `uG4`
   green ramp, per-vertex lighting (same `FIXED_BLADE` block). Frag = finalize + haze. Trivial once
   the grass program exists.
2. **Heads:** 4-vertex quad, instanced. The vertex stage positions the quad centre at the stem top
   (`fTop`), then **expands in view space**: `mvPosition = uView * vec4(fTop,1); mvPosition.xy +=
   aPos.xy * fSize; gl_Position = uProj * mvPosition;` (port of grass.js:207–210). This is the only
   billboard-style expansion in the engine — keep it in clip/view space so heads stay square to the
   eye. `flat out vec3 vKind` (petal count 4/8/13/5/1, seed.z, fSize), `out vec3 vCol` = petal colour.
3. **Petal fragment shader (`HEAD` + body, grass.js:120–193):** port verbatim — it is pure math on
   `vC` (the quad's -1..1 xy) with `fwidth` AA, an early `discard` at alpha < 0.03, and a blend mode
   of ordinary alpha (`gl_FragColor = vec4(air(fC,vWorld), fA)`). Ashfall specifics:
   - Draw order: heads are **alpha-blended cutouts**. Our foliage uses either A2C (MSAA only — not
     our path), alpha-test mode 2, or the prepass pair 7/8. Petal edges are big soft quads, not
     1-px cards: use **mode-2 style plain alpha test on a fwidth-AA'd alpha** (`if (fA < 0.03)
     discard`) but beware Mali early-Z: the head quad is 4 verts/2 tris at ≤ 12k instances = 24k
     tris, cheap even with late-Z. Alternatively blend with `GL_ONE, GL_ONE_MINUS_SRC_ALPHA` using
     the AA'd alpha after the opaque pass, near the decals draw point (renderer.cpp:1810+).
     Recommendation: draw flowers **after** grass, before decals, premultiplied blend, depth test on
     — simplest, and the prepass machinery is unnecessary at this triangle count.
   - `uScorch.y/z` mixes for dried/charred petals: wire from the same scorch uniform.
   - The tuft kind (fN=4) loops 6 hashed florets — keep; it's 6 iterations of a sin-hash, fine in
     mediump.

Flower density source: `gKind.b` → our `tGrassKind.g` channel, fed from the existing flower scatter
rules' cluster fields (`flower3_`, `flower4_`, `clover_` rules, biome.cpp:69–71, with site group 2
affinity and trail band boosts — `siteFactor`/`trailFactor`, world.cpp). The bake in §2.3 evaluates
the same acceptance functions the scatter pass uses, so flower drifts line up with the actual
scattered flowers in the chunk (both read the same pure functions).

---

## 5. Integration, deletion, risks

### 5.1 Integration order (implementation agent steps)

1. **Instancing infra** (§6, renderer): divisor attributes + `glDrawElementsInstanced` helper on
   `Batch` (new `instanceCount` field; `-1` = non-instanced).
2. **Ground bake** (§2): `bakeGrassGround` in world.cpp + nearWorker repurpose + `setGrassGround`.
3. **Grass program** (§1.2, §3): `kGrassVS/kGrassFS` with `PLACE`/`LEAN` ported (drop ride/flood/
   gust/shock/twist at v1), per-vertex lighting copied from the blade block, fragment = haze +
   finalize. Static geometry + seed buffers at init. Draw in `Renderer::render` **replacing** the
   `nearGrass_` draw (renderer.cpp:1715); keep the chunk `blades`/`grass` draws (they cover the
   mid-field the new system's far layer may not fully replace — tune `grassFar` down as the far
   layer lands).
4. **Flowers** (§4).
5. **Retire**: delete `buildGrassRing`, `setNearGrass`, near-tuft path; reduce chunk `grass_`/`
   grass_l` scatter counts (biome.cpp:60 etc.) by the share the GPU ring now covers; finally reduce
   `Quality::grassFar` (the near ring no longer needs a 12 m carpet handover).

### 5.2 Quality tiers

`Engine::qualityFor` (engine.cpp:135–151) gains per-tier grass instance counts and blade width
(the `less(share, wide)` equivalent):
- HIGH: near 40k / far 60k / flowers 12k, wide 1.0, `grassFar` 48
- BALANCED: 24k / 36k / 7k, wide 1.35, `grassFar` 32 (unchanged)
- LOW: 14k / 20k / 4k, wide 1.6, `grassFar` 20 (unchanged)
Store as `Quality` fields `grassNear, grassFarInst, flowerInst, grassWide` (renderer.h:29–46).
Instance count changes need **no re-upload** — just a smaller draw count. The auto-downgrade path
(dynamic resolution, renderer.cpp:1963) is unaffected.

### 5.3 Risks

- **Mali vertex texture fetch.** `tGrassHeight` must be sampled in the VS. Mali-G52 supports VTF but
  it costs (a dependent fetch stalls the vertex pipe; our blade VS is already ~15 cycles + 1 shadow
  tap). Mitigations: (a) R16F single channel, `texture()` with explicit LOD 0 and `GL_LINEAR` —
  one bilinear fetch; (b) fetch once per vertex, all dependents computed after; (c) if a device
  reports `MAX_VERTEX_TEXTURE_IMAGE_UNITS == 0` (ancient), fall back to baking height into the seed
  attribute at bake time (CPU re-upload every 8 m — the nearWorker already exists). Query the limit
  in `init()` and log it. Also: **half-float linear filtering in the vertex stage is core GLES3**
  but confirm on-device (some old drivers only filter 8-bit in VS) — the R16F-in-seeds fallback
  covers it.
- **Vertex count.** 100k instances × 7 verts = 700k vertices/frame at HIGH on top of the existing
  world. The source draws 720k blades on desktop GL; mobile GLES3 tiling vertex throughput
  (Mali-G52 ~ 100M verts/s class) → 700k ≈ 7 ms of vertex budget at 60 fps **if the VS is cheap**.
  Our VS is much heavier than the source's (shadow tap + full lighting + 2 texture fetches). This
  is the number to profile first; the LOW tier exists precisely to halve it. Consider dropping the
  shadow tap for the far layer (lighting already has a `uShadowTaps=0` idiom, renderer.cpp:1717).
- **Fill rate.** Blades are 1–3 px; flowers add soft quads. At 540–600p render scale this is fine;
  watch the far layer's `uSize.z` widening (source trick: distant blades wider, fewer of them).
- **Instance count caps.** `glDrawElementsInstanced` count is int; 400k is fine. Seed buffer:
  100k × 16 B = 1.6 MB static — fine. 16-bit indices only apply to the 7-vertex strip (indices are
  per-instance, tiny).
- **Tile wrap seams.** `gW` wraps each blade to its own nearest tile; two blades near a tile seam
  can land on the same spot (negligible) or pop when the camera crosses a half-tile boundary — the
  `gKeep` ragged fade (seed.z jitter) is what hides it. Port the fade exactly.
- **The baked ground texture is stale behind you** — irrelevant: it's re-centred on walk, and
  everything it feeds is also camera-relative.
- **No A2C on our path** — flower edges rely on fwidth AA + blend; test on Mali for edge quality.

---

## 6. File-by-file change list

### `app/src/main/cpp/engine/shaders.h`
- Add `kGrassVS` (new, ~120 lines): instance `aSeed` (location 5), `aPos` (the strip); uniforms
  `uViewProj uCam uTime uTile uFade uSize uPush[4] uWind uScorch uGrassMap uSunDir uSunCol
  uHemiSky uHemiGround uShadowVP uShadow uShadowTaps uToon uG1..uG4 uAsh uFrost uWeather uPLPos
  uPLCol`; port `PLACE` (grass.js:15–24, minus ride/flood) and `LEAN` (grass.js:26–52, minus
  gust/shock/twist — keep the `uPush` loop and frost stiffening); port the grass vertex body
  (grass.js:69–101) with lighting from the `FIXED_BLADE` block (shaders.h:154–178) + source
  backlight (grass.js:107) folded in; outputs `vBlade`-style pre-lit colour + `vWorld` + haze
  inputs. Add `aNoise/aHash` helpers (from air.js:117–118).
- Add `kGrassFS` head+body: haze + `finalizeColor` (copy shaders.h:420–433), plus the frost-glitter
  term (grass.js:112) and burning-tip glow if scorch is wired.
- Add `kFlowerVS`/`kFlowerFS`: stem path (5-vertex strip, world-space billboard like grass but
  narrower) and head path (view-space quad expansion, `flat vKind`, petal count); `kFlowerFS` ports
  `HEAD` (grass.js:120–141) + body (grass.js:187–193) with `lit`-equivalent per-vertex lighting
  already applied in the VS, `uPetal[5]`, `uScorch`.
- Do not touch `kLitVS`/`kLitFSHead`/`kLitFSBody` in v1 (chunk blades keep working unchanged).

### `app/src/main/cpp/engine/renderer.h`
- `Batch`: add `int instances = 0;` (0 = non-instanced draw) and a divisor-aware upload path
  (`uploadInstanced`).
- New members: `Batch grassNear_, grassFar_, flowerStems_, flowerHeads_;` `GLuint grassKindTex_,
  grassHeightTex_;` `Vec4 grassMap_;` uniform-location structs `gp_` (grass program) and `fp_`
  (flower program); `int grassKindW_ = 192;` etc.
- `Quality`: add `grassNear = 40000, grassFarInst = 60000, flowerInst = 12000, grassWide = 1.f`.
- New public: `void setGrassGround(const uint8_t* kind, const float* height, float x0, float z0,
  uint32_t gen);` replacing `setNearGrass` (remove it, `nearGrass_`, `nearCells_`).

### `app/src/main/cpp/engine/renderer.cpp`
- `init()` (renderer.cpp:424+): compile/link the grass and flower programs (uniform lookups like
  `wt_`, renderer.cpp:460–468); build the static blade strips (2 segs configs), stem strip, head
  quad, and seed buffers (deterministic LCG — port `rng` from `noise.js`, or use existing
  `Rng`/`hash4` from world.cpp:22); create the two ground textures (`glTexStorage2D` immutable,
  192², `RGBA8` + `R16F`); query `MAX_VERTEX_TEXTURE_IMAGE_UNITS` and log/flag the fallback.
- New `uploadInstanced(mb, seedCount)`: VAO with the 32-byte `Vertex` layout (reuse
  `uploadMesh`'s attribute setup, renderer.cpp:281–315) + location-5 `aSeed` divisor-1 buffer.
- New `drawGrass(const FrameParams& f)`: binds textures 0/1/3/4 (texArray stays 0, shadow 1, sky
  pattern noted), sets all grass uniforms (§3 table), `glDisable(GL_CULL_FACE)` (two-sided
  blades — same as the current blade path, renderer.cpp:1703), draws near layer, far layer
  (shadow taps off beyond `kShadowCull`), stems, heads (premultiplied blend for heads).
- `render()` (renderer.cpp:1707–1723): replace the `nearGrass_` block with `drawGrass(f)`; keep
  chunk `blades` draws; move flower head draw after the cutout section.
- Delete `setNearGrass` (renderer.cpp:689–698) and the `nearGrass_` free in `clearChunks`
  (renderer.cpp:683).

### `app/src/main/cpp/engine/world.cpp` / `world.h`
- New `void bakeGrassGround(const WorldGen& g, float x, float z, uint8_t* kind, float* height,
  int n);` — the §2.2 fill loop (uses `clusterDensity` world.cpp:35, `grassHeightScale` world.cpp:68,
  `meadowHue` palette weights, `structuresNear` + `trailFactor`-style keep-outs; reuse the exact
  tests from `buildGrassRing` world.cpp:1770–1788 so the GPU grass respects settlements/water).
- Delete `buildGrassRing` (world.cpp:1749–1813) and its declaration (world.h:83–86) once the ring
  is retired (stage 5; keep until then for A/B).
- Possibly expose `clusterDensity`/`grassHeightScale` from the anonymous namespace (move to a
  shared header or make `bakeGrassGround` a friend in the same TU — it already is).

### `app/src/main/cpp/engine/engine.cpp` / `engine.h`
- `nearWorker()` (engine.cpp:104–133): replace `buildGrassRing` + `sortCells` with
  `bakeGrassGround` into two fixed-size buffers (`std::vector<uint8_t> kind_ (192²*4)`,
  `std::vector<float> height_ (192²)` — engine.h members next to `nearBuild_`).
- The install site (engine.cpp:411–418): call `renderer_.setGrassGround(kind, height, x0, z0, gid)`.
- The re-request cadence (engine.cpp:423): 1.5 m → 8 m (and on dominant-biome change).
- `frameParams()` (engine.cpp:3590–3626): add `Vec4 push[4]` (slot 0 = player, engine.cpp:1087
  speed), `Vec4 wind`, `Vec4 scorch`, `Vec3 g1..g4, petal[5]`-ish palette fields to `FrameParams`
  (renderer.h:109–152).
- `qualityFor` (engine.cpp:135–151): per-tier instance counts (§5.2).
- Weather: promote the rain wind vector (engine.cpp:2930) to `wx_.wind`; expose strength.

### `app/src/main/cpp/engine/biome.cpp`
- No structural change at v1; later: reduce `grass_l`/`grass_`/`snowgrass_` scatter counts (the
  chunk CPU scatter thins where the GPU ring takes over) and add biome flower palettes
  (`uPetal` sets) — extend `Biome` (biome.h:62) with `Vec3 petal[5]` defaulted to the source's.

### Not touched
`ambient.cpp`, `worldgen.cpp` (its `ground()` is only *read* more often), `soft/cloth/tail/combat`,
the shadow pipeline (grass casts no shadows at v1 — the source's blades *receive* only, and our
shadow casters are static cells).

---

## 7. Post-implementation notes (integration pass)

- **A/B gate**: the CPU ring (`buildGrassRing`/`setNearGrass`) is behind `DBG_GRASS_RING`
  (renderer.h, bit 1<<23). Without the flag the near worker skips the ring build and its mesh
  upload entirely — only the 8 m ground bake rides the wake — so the old system costs nothing
  unless it is being compared. `Renderer::setGrassRing(true)` still forces it.
- **Quality tiers wired in `Engine::qualityFor`**: LOW 14k/20k/4k ×1.6 wide, BALANCED
  24k/36k/7k ×1.35, HIGH 40k/60k/12k ×1.0. Seed buffers are sized for HIGH at upload, so a
  tier change is one integer, no re-upload (the source's `less()`).
- **Texture units**: 0 texArray, 1 shadow, 2 nrmArray, 3 sky, **4 grass kind, 5 grass height**.
- **Answering "more grass?"**: the honest ceiling with per-vertex lighting + a shadow tap is
  ~100–150k blades on a G52; the far layer already taps the shadow off, which is the lever for
  pushing count further (plus shrinking `uTile` for density at the cost of reach).
- Known TODOs carried in comments: `wx_.wind` promotion (engine.cpp frameParams), biome petal
  palettes, push slots 1–3 (combat events), flower-scatter thinning in biome.cpp once the GPU
  ring is proven on device.

## 8. Cheap blades, many of them (the source's philosophy, applied to the far layer)

The port's first cut priced every blade at full lighting and shipped few of them. This pass matches
the source's actual trade: a far blade is a few pixels of colour, so it gets the source's own
fragment-shade math per vertex, and the count goes up by 3x.

- **`gpFar_`**: `kGrassVS` compiled a second time with `#define GRASS_CHEAP 1` injected ahead of
  `kGrassLib` (renderer.cpp `withCheapLib`). The `#ifndef GRASS_CHEAP` branch of `bladeLit` is the
  full path (near layer + stems only); the `#else` is the source's grass fragment: `alb * (hemi mix
  by N.y + sunCol * cel) + translucent back-light` — no shadow tap, no `uPLPos/uPLCol` loop, no
  toon mix. Same signature, same varyings (`vA/vBlade/vAux`), so `kGrassFSHead/Body` is shared
  unchanged; the dropped uniforms simply optimize out (`-1` locations, skipped uploads). Frost and
  scorch still work: `meadowGrass` is albedo and `vAux.x/y` are computed in both branches.
- **Wind**: `grassLean` now ports the source's LEAN exactly — `gGust = aNoise(gW*0.055 -
  uWind.xy*uTime*0.85); gGust *= gGust;` driving `uWind.xy*uWind.z*(0.22 + 0.95*gGust)`, plus their
  flutter around the blade's own axis. The old 3-sine travelling-wave field is gone from the grass
  (kLitVS keeps it for terrain and chunk blades — a shared front by a different trick). The gust
  rides out of `grassLean` as an extra out-param and feeds the source's `vGust` sparkle (`uSunCol *
  0.07 * sun * gust * vT²`), which replaced the old wave-crest term.
- **Layers** (drawGrass): near tile 20 m, segs 3, fade {8,14,5,-100}, size {0.013, 0.42, 0.012};
  far tile 110 m, segs 2, fade {26,56,14,10}, size {0.030, 0.48, 0.030} — thin blades that widen
  hard with distance, the source's ring-B trick for far grass reading at 1 px. Seed buffers sized
  for the new HIGH cap (60k near / 180k far, renderer.cpp `kNearCount/kFarCount`); flowers 12k
  unchanged. Tiers (engine.cpp `qualityFor`, renderer.h defaults): HIGH 60k/180k ×1.0, BALANCED
  36k/100k ×1.3, LOW 20k/50k ×1.55 — all just smaller draw counts over the fixed seed fields.
- **Vertex budget at HIGH**: near 60k × 7 verts × full bladeLit + far 180k × 5 verts × cheap bladeLit
  ≈ 1.32 M vertices, with the far 900k of them at near-source cost (2 texture fetches, ~1 noise +
  2 sines, no lights, no shadow). Same order as the source's ring B (420k × 5 with a 4th/5th of the
  pixels' worth of screen area per blade on mobile). Profile on device; LOW halves it.
