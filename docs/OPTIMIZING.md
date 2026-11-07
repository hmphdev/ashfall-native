# Optimizing Ashfall for low-end phones

How the Redmi 12C (Helio G85, Mali-G52 MC2, 720p) went from **15–20 fps to ~50 fps** on BALANCED,
mostly without changing a pixel. This is the method, what we found, the numbers, and the traps, so
the next round can be done the same way.

> Short version: **measure what the GPU actually does, not what the fps counter says.** Almost every
> big win came from a shader compiler report (registers, occupancy, early-Z), not from cutting
> features. Most of the cost was waste: work the GPU did that nobody could see.

---

## Contents

1. [The hardware, and why "80 GFLOPS" doesn't mean 80 GFLOPS](#1-the-hardware)
2. [The method](#2-the-method)
3. [The timeline: what was fixed, in order, with numbers](#3-the-timeline)
4. [The techniques, one by one](#4-the-techniques)
5. [Tools and how to run them](#5-tools)
6. [Traps that cost us time](#6-traps)
7. [Checklist for any new shader or feature](#7-checklist)
8. [What's left](#8-whats-left)

---

## 1. The hardware

| | Redmi 12C | Redmi Note 8 |
|---|---|---|
| SoC | MediaTek Helio G85 (MT6769) | Snapdragon 665 |
| GPU | Mali-G52 MC2 (Bifrost, 2 cores) | Adreno 610 |
| Screen | 720 × 1650 | 1080 × 2340 |
| CPU | 2 fast A75 + 6 slow A55 | 4 A73 + 4 A53 |

On paper the Mali-G52 MC2 does ~80 GFLOPS FP32 and ~3.4 Gpixel/s. At 720p, 60 fps that would be
~1,400 FLOPs and ~55 pixel writes per screen pixel per frame, far more than we need. It struggled at 18 fps
anyway, because the paper numbers assume conditions a real game rarely meets:

- **Occupancy (registers).** A Bifrost core hides texture and memory latency by keeping many
  threads in flight and switching between them. A shader using **≤ 32 registers** gets **100%**
  occupancy; **33–64 registers** gets **50%**. At 50%, every texture fetch the core can't hide is a
  stall. Our main lit shader was at 53–60 registers: half the GPU was waiting, all the time.
  Adreno has the same idea in "waves" (out of 16): our shaders ran 6 waves.
- **Varyings go through memory on Mali.** The vertex shader's outputs are written to main memory
  and read back per tile. Every `out` slot is bandwidth, and on a phone sharing ~10 GB/s
  LPDDR4X with the CPU, bandwidth is the scarce thing.
- **Overdraw.** Forward Pixel Kill (FPK) and early depth test throw away hidden pixels *before*
  shading. Anything that disables them means every layer of every surface gets fully shaded.
- **Two cores.** MC2 = 2 shader cores. A G52 in a flagship has 6–8; this one has two. There's no
  headroom to waste.
- **Thermals and DVFS.** The GPU and CPU change clocks every few hundred ms. A phone at 40 °C
  isn't the phone you benchmarked cold.

So the job was not "make the shader do less math". It was "stop the GPU from idling": fewer
registers, no disabled early-Z, fewer bytes per vertex.

---

## 2. The method

1. **Get a real report from the device**, not a guess. The in-game perf report
   (Pause → Perf report) holds the camera still and steps through probes. Each probe removes one
   cost, so its share can be read off.
2. **Decide CPU or GPU first.** If `cpu (submit)` is close to the frame time, the CPU is the limit;
   GPU work is free until that's fixed. If flat shading or 540p jumps the fps, the GPU (pixel side)
   is the limit.
3. **For GPU work, ask the compiler**, not the fps counter. Mali Offline Compiler and Mesa's
   freedreno compiler print registers, occupancy, cycles per pixel and whether early-Z is on, for
   the exact shader the game builds. A change is judged by those numbers first, the device second.
4. **Prove the look didn't change.** The headless renderer (`tools/headless`) renders fixed camera
   shots; a small numpy script diffs old vs new. Every change in this document was kept only if
   ≤ 0.03% of pixels moved (that residue is grass sway timing).
5. **One change at a time, backed up.** Each round lives in `backups/lowend-perf-N.patch`.
6. **Back to the phone** for the real number, then repeat.

---

## 3. The timeline

fps are BALANCED, Redmi 12C, standing still. Frame times in ms are in brackets.

| Round | What changed | Result |
|---|---|---|
| Start | — | **15–20 fps** |
| 1 | CPU: thread priorities, Compose recomposing every frame, grass sorting on the GL thread, leftover MSAA, tile loads | CPU submit time stopped swinging 7–37 ms; frame became GPU-bound |
| 2 | Lit shader specialised per draw mode (compile-time `#define`s instead of uniform branches) | opaque 60→52 registers, 19→14.6 cycles; terrain 21.7→16.7 cycles |
| 3 | `discard` removed from opaque shaders by the preprocessor (it was disabling early-Z and FPK everywhere) | **~30 fps** (49→33 ms) |
| 4 | Vertex shader specialised; varyings packed into fewer vec4 slots: Mali VS 54→30 registers (50→100%), Adreno VS 291→145 instructions | **35.7 fps** (28 ms) |
| 5 | Scalar Fresnel; distance computed after the texture fetches; matte-terrain program; cel lighting baked: main shaders 49–53→**31** registers (100%), terrain 16.4→11.4 cycles | **50.9 fps** (19.6 ms)* |
| 6 | Settings screen, SGSR upscaler, dynamic resolution, GPU timer in the report | (to be measured) |

\* Round 5's report was taken in a different world (plains, 289k triangles, vs redwood, 472k), so
part of that jump is the lighter scene. The shader numbers are scene-independent.

Each step is pixel-identical to the original (max 0.026% of pixels differ, all grass sway).

---

## 4. The techniques

### 4.1 CPU side: stop fighting for the two fast cores

The 12C has two fast cores. The GL thread, four chunk-builder threads, the near-grass thread and
the UI thread were all competing for them, so the frame's CPU time swung from 7 to 37 ms.

- **Background threads at lower priority.** Chunk workers and the grass ring call
  `setpriority(PRIO_PROCESS, gettid(), 10)` (`lowerThreadPriority()` in `engine.cpp`). They still
  finish, just not at the frame's expense.
- **Render thread at display priority.** `Process.setThreadPriority(THREAD_PRIORITY_DISPLAY)` in
  `onSurfaceCreated`; the scheduler then keeps it on a big core.
- **ADPF hint session** (Android 12+). `PerformanceHintManager.createHintSession` with a 16.67 ms
  target, and `reportActualWorkDuration` every frame. MediaTek's governor ramps slowly; this tells it
  in advance.
- **Move work off the GL thread.** The grass ring's `World::sortCells` ran on the GL thread during
  streaming; it now runs in the near-grass worker and the result is moved over.

### 4.2 Compose: don't recompose the whole screen 60 times a second

`GameScreen` stored the player pose as `mutableStateOf(FloatArray)` and assigned a fresh array every
frame. A new object is a new state value, so the whole screen recomposed every frame on the main
thread, the same thread that delivers touch input.

Fixes in `GameScreen.kt` / `Hud.kt`:
- The pose is a plain `remember { FloatArray(3) }`, filled in place.
- Only what the UI shows is state: the yaw (`mutableFloatStateOf`), a 4 m grid cell for the
  compass marks (`mutableIntStateOf`, changes rarely), and a full copy only while the map is open.
- `CompassStrip` takes `yawNow: () -> Float` and reads it **inside the Canvas draw block**, so a
  heading change only redraws the strip (draw phase), not recomposes it.

Rule: per-frame values must never be read during composition. Read them in `drawBehind` / Canvas
lambdas, or keep them out of state entirely.

### 4.3 Tile GPUs: don't load what you'll overwrite

Mali and Adreno render in tiles held on-chip. At the start of a pass, a tile's old contents are
loaded from memory unless the driver knows they're not needed; at the end, everything is written
back unless told otherwise.

- `glInvalidateFramebuffer(COLOR, DEPTH, STENCIL)` before the fullscreen post pass (it overwrites
  every pixel), and `DEPTH/STENCIL` after it (only colour needs to reach memory).
- The scene FBO's depth/stencil invalidated after the scene, before the post pass.
- Full `glClear` of colour+depth+stencil at the start of the scene: a full clear also means "no
  load".
- `glTexStorage2D` (immutable) for render targets: Mali only compresses render targets (AFBC)
  reliably when their size and format can never change.

### 4.4 MSAA: the leftover that cost 40%

FXAA replaced surface MSAA, but a perf probe could leave the EGL surface multisampled in prefs,
and it stayed that way. 4x MSAA with dense grass cost ~40% of the frame on Mali. `MainActivity` now
resets a non-preset sample count on a cold start. Alpha-to-coverage is only used when there really is
an MSAA target and no offscreen scene.

### 4.5 Specialise shaders at compile time (the "uber-shader" problem)

The lit shader handles opaque, cutout, decal, additive, terrain, ink outline, depth prepass, grass
blades and characters. It chose between them with `uniform int uMode` and similar switches.

GPUs size every thread's registers for the **worst path in the program**, whether or not a branch
is taken. A terrain pixel paid the registers of the blade code, the character skinning and the
normal-map code, all dead for it.

`Renderer::buildLit()` now compiles one program per mode, each with defines:

```glsl
#define FIXED_MODE 5        // terrain
#define FIXED_PUSH 0.0      // not a blade draw
#define FIXED_SKIN 0        // no character skinning
#define FIXED_BLADE 0
#define FIXED_DEBUG 0       // probe bits baked in (rebuilt when they change)
#define Q_SHADOW_TAPS 1     // the preset's tap count
#define Q_NORMAL_MAP 0
#define FIXED_TOON 1.0      // every biome is fully cel-lit
```

and the shader turns them back into the old names:

```glsl
#ifdef FIXED_MODE
#define uMode FIXED_MODE
#else
uniform int uMode;
#endif
```

So the source still reads like one shader and the compiler deletes the dead paths. Thirteen
programs is nothing; switching programs between batches is cheap next to shading.

Results (Mali-G52): opaque 60→52 registers, 19→14.6 cycles; terrain 21.7→16.7 cycles. Adreno 610:
the old uber-shader measured ~24 ms of a 40 ms frame.

### 4.6 `discard` anywhere disables early-Z for everyone (round 3, the big one)

`discard` makes a shader "coverage-modifying". Mali then turns off **early depth writes and Forward
Pixel Kill** for that program, even if the `discard` is inside an `if` that can never be true. The
compiler judges by what's in the code, not what runs.

The opaque programs contained the cutout `discard` behind `if (uMode == 2)`. With `uMode` a
constant, the branch was dead, but its presence still turned off FPK. The whole world was shaded
with all of its overdraw.

Fix: remove it with the preprocessor, not an `if`:

```glsl
#if !defined(FIXED_MODE) || FIXED_MODE == 2
    if (uMode == 2 && alpha < 0.5) discard;
#endif
```

malioc shows the difference directly: `Uses late ZS test: true` → `false`.

Foliage keeps a depth prepass: draw cutouts depth-only (the only program with `discard`), then
draw their colour with `depthFunc(EQUAL)` and **no** discard, so the expensive shading gets early-Z.
We briefly turned the prepass off on Mali; that was wrong once the discard fix landed (52 vs
33 fps on the device), so it's on everywhere.

### 4.7 Vertex shaders and varyings (round 4)

Two findings, one from each compiler:

- **Adreno runs the vertex shader twice.** Once in the binning pass (position only, called BVERT
  in Mesa), once for real. Dead code in the VS is paid twice. Specialising the VS like the FS
  (skinning, blade push and ink outlines compiled only into their programs) took the world VS from
  291 to 145 instructions, binning from 265 to 109, and binning occupancy to 16/16 waves.
- **Mali writes varyings to memory.** Seven separate outputs were packed into five vec4 slots:

```glsl
out highp vec4 vA;    // world position xyz, uv.x
out highp vec4 vB;    // shadow-map coordinate xyz, uv.y
out mediump vec4 vC;  // normal xyz, texture layer
out mediump vec4 vCol;
out mediump vec3 vPrm;
#if FIXED_BLADE
out mediump vec3 vBlade;  // only the blade program has it
#endif
```

The fragment stage gets the old names back with `#define vWorld vA.xyz` etc. Mali VS: 54→30
registers (50%→100% occupancy), arithmetic 10→3.8 cycles, load/store 19→15 cycles.

Trap: splitting the texture layer into its own `flat` output looked cleaner but *raised* load/store
from 17 to 19 cycles. A separate slot costs more than a packed component. Pack, don't split.

### 4.8 Registers, one cause at a time (round 5)

With specialisation done, the main shaders still sat at 49–53 registers, just over the 32 line.
Finding why, step by step:

**Knock-out tests.** Compile with one feature removed at a time (the probe bits make this easy:
`FIXED_DEBUG 64` = no specular, `256` = no shadows, ...). Specular alone was 18 registers:
49 → 31.

**Scalar Fresnel.** With cel lighting there are no metals, so the reflectance `f0` is the 0.04
dielectric grey in all three channels. The code computed

```glsl
vec3 f0 = mix(vec3(0.04), albedo, metal);   // metal is 0.0
vec3 F = f0 + (1.0 - f0) * exp2(...);
```

The compiler can't fold `mix(x, albedo, 0.0)` to `x` under IEEE rules (NaN and infinity in `albedo`
would behave differently), so it kept three copies through both point lights. As a scalar it's
the same numbers:

```glsl
#ifdef FIXED_TOON
#define F0T float
#else
#define F0T vec3
#endif
F0T specGGX(vec3 N, vec3 V, vec3 L, float rough, F0T f0) { ... }
```

Opaque: **49 → 31 registers**, and the 4 load/store cycles disappeared (register spills).

**Bisect the shader.** Terrain was still at 47. Insert `oColor = ...; return;` at successive points
and recompile; the count jumps where the expensive value becomes live. It jumped at a single
line: `highp float dist = length(uCam - vWorld)` computed at the top, before the four ground
texture fetches. The compiler kept the camera vector live across all of them: **+11 registers**.
Moving it below the fetches fixed most of it (same maths, later). The normal-map switch, which
needs the distance early, keeps its own `distance()` call, only when normal maps are compiled in.

**Prove an invariant from the data.** Terrain specular only runs where the ground's roughness
(texture alpha) is below 0.75. We decoded the EAC alpha of every layer in `textures.pak`, all
mip levels: only **mud** (swamp) and **shingle** (beach) ever go below 0.75. `Renderer::init`
now does the same check at startup (`layerMinAlpha`, a cheap per-block lower bound with exact
decoding only where needed; the log prints `matte layers: 121 of 152`). A terrain chunk whose four
layers are all matte draws with `FIXED_SPEC 0`. That removes code that could never have run for
it, so the output is identical by construction.

Terrain matte: **47 → 31 registers, 16.4 → 11.4 cycles**. On Adreno: 654 → 463 instructions,
6 → 8 waves.

**Bake what never varies.** Every biome has `toon = 1.0`. It's baked as `FIXED_TOON`; if a
biome ever blends below 0.999, the programs rebuild without it.

### 4.9 Upscaling and dynamic resolution (round 6)

When the pixel shader is as lean as it gets without changing the look, the remaining lever is how
many pixels you shade.

- **Render resolution** is set separately from the screen. The display hardware stretches a
  smaller buffer for free (bilinear, soft), or:
- **SGSR** (after Snapdragon Game Super Resolution v1, BSD-3): the window is drawn at screen size
  (capped at 1080p) and the scene is upscaled with an edge-adaptive Lanczos fit of the luma. Flat
  areas cost one bilinear tap; edges get 12 texels via 4 `textureGather` calls (GLES 3.1; 12
  `texelFetch` calls on 3.0). Mali: 32 registers, ~1 cycle/pixel flat, ~6 on edges. Verified
  against an independent numpy implementation (≤0.09% of pixels differ away from the
  edge threshold, which is fp16 rounding).
- **Dynamic resolution.** The scene buffer is allocated once at full size; each frame draws into
  its bottom-left part, so nothing reallocates. GPU time comes from `GL_EXT_disjoint_timer_query`
  (4 queries in a ring, read a few frames late, skipped when `GPU_DISJOINT` is set). Pixels cost
  roughly with area, so the scale moves by `sqrt(budget / gpuTime)`: down quickly, up slowly, in
  1/40 steps, never under 65%. Without a timer it falls back to the frame interval and probes
  upwards slowly (under vsync the interval can't show headroom).
- FXAA was taught to work on a sub-rectangle: taps clamp to the drawn part's last texel centre,
  which gives exactly `CLAMP_TO_EDGE` when the whole buffer is used, so full resolution is
  unchanged.

### 4.10 Small things that added up

- FXAA in mediump (colour maths) with highp only for coordinates: fp16 runs at twice the rate.
- `el -= uSkyLift * sqrt(1.0 - ry*ry)` instead of `cos(asin(ry))` in the water shader.
- 16-bit index buffers whenever a mesh has ≤ 65535 vertices (half the index bandwidth), with one
  reused scratch vector instead of a fresh allocation per mesh.
- Streamed tail buffers orphaned each frame (`glBufferData(NULL)`) so the driver doesn't stall
  waiting for the GPU to finish reading last frame's copy.
- The per-draw stats tally finds a batch's category by address arithmetic (`offsetof`) instead of
  scanning every chunk on each of a few hundred draws.

---

## 5. Tools

### 5.1 Mali Offline Compiler (malioc)

Part of Arm Performance Studio (free). Compiles a GLSL file for a chosen GPU and prints registers,
occupancy, cycles per unit and properties.

```bash
malioc -c Mali-G52 terrain.frag
```

What to read:

```
Work registers: 31 (... at 100% occupancy)          <- want <= 32 on Bifrost
                                A      LS       V       T    Bound
Longest path cycles:        11.42    0.00    1.75    3.50        A
Uses late ZS test: false                             <- true = early-Z / FPK off
Stack use: false                                     <- true = registers spilled to memory
```

- **A** arithmetic, **LS** load/store (spills, uniform arrays), **V** varying interpolation,
  **T** texture. The largest one is the bound.
- "Longest path" includes every branch; "shortest" is the cheapest pixel.
- Check the version: these numbers came from Performance Studio 2026.4 (driver r51p0 model). The
  phone runs r32p1, so treat them as relative, before against after.

To get the exact shader the game builds, export it the way `buildLit` does: the `#version` line,
then the defines, then `kLitFSHead + kFinalize + kLitFSBody`. A small Python script that pulls
the `R"(...)"` strings out of `shaders.h` is enough.

### 5.2 Adreno: Mesa freedreno with drm-shim

There's no public Adreno offline compiler, but Mesa's freedreno driver compiles for Adreno 6xx and
can run without the hardware:

```bash
# build Mesa with the freedreno gallium driver and its drm-shim (see Mesa's meson options;
# the shim lets the driver start without an Adreno GPU)
export LD_PRELOAD=$MESA/build/src/freedreno/drm-shim/libfreedreno_noop_drm_shim.so
export FD_GPU_ID=610 FD_MESA_DEBUG=shaderdb MESA_DEBUG=shaderdb
export MESA_SHADER_CACHE_DISABLE=true GALLIUM_THREAD=0 EGL_PLATFORM=surfaceless
export LD_LIBRARY_PATH=$MESA/build/src/egl:$MESA/build/src/mesa/glapi/es2api:$MESA/build/src/gallium/targets/dri
./compile shader.vert shader.frag      # links the pair and draws once
```

The stats arrive through `GL_KHR_debug` (create the context with `EGL_CONTEXT_OPENGL_DEBUG`):

```
FRAG shader: ... 463 non-nops, ... 6 full, ... 8 waves ...
BVERT shader: ...                          <- the binning-pass vertex shader
```

Notes:
- Turn off the shader disk cache, or the second run prints nothing.
- Give each sampler its own texture unit or the draw fails and never compiles the variant.
- Mesa doesn't use half registers for mediump the way Qualcomm's driver does (`half=0`), so
  absolute numbers are pessimistic. Compare before against after, not against the proprietary driver.

### 5.3 The headless renderer

`tools/headless` runs the real engine on desktop GLES (llvmpipe) and writes PPM shots:

```bash
build/headless out_dir 960 432 1                  # width height quality-level
ASH_SHOTS="spawn:0:0:0:-0.02;@swamp:0:0:0.4:-0.05" build/headless ...
ASH_RENDER_SHORT=576 ASH_UPSCALER=1 build/headless out 1920 864 1   # SGSR path
ASH_DYN_FPS=60 build/headless ...                 # dynamic resolution
```

Each shot line also prints the scene size, the dynamic scale and GPU ms.

To prove a change is invisible, build the old and the new tree, render the **same** shot list
with the **same** arguments, and diff:

```python
d = np.abs(old.astype(int) - new.astype(int))
print(d.max(), d.mean(), (d.max(axis=2) > 2).mean() * 100, "% pixels > 2")
```

Render both in the same run of the script: stored baselines made with other arguments (seed,
time of day, MSAA) differ everywhere and prove nothing.

### 5.4 The in-game perf report

Pause → Perf report. It writes `perf_report.txt` (app external files) and opens the share sheet.
Each row is one probe. From round 6 on, each row also has **gpu time** from the timer query, which
is the number to trust (see the next section).

---

## 6. Traps

- **Vsync quantises fps.** On a 60 Hz screen, a frame takes 16.7, 33.3 or 50 ms; there's nothing
  between. A probe that saves 3 ms can show 0 fps gained, or 10. Use GPU time.
- **Clocks follow load.** Remove work and the governor lowers the GPU or CPU clock, so a probe that
  removes foliage can come out *slower* than the baseline (round 5's report shows exactly that).
  fps-based probes are only trustworthy for big effects; GPU timer queries for small ones.
- **ADPF changes clocks too.** Expect the first seconds after a change to differ from the rest.
- **Thermals.** Run the baseline first and last (the report does). If they differ, the phone
  heated up mid-run.
- **Same place, same world.** A new story is a new seed and a different scene. Compare reports
  only at the same spot in the same world.
- **The headless harness isn't the phone.** It rendered into a 4x MSAA FBO at first, which took a
  code path (alpha-to-coverage) the phone never uses, and diffs were huge. The baseline was patched
  to the phone's path before diffs meant anything.
- **Dead code isn't free.** For registers (sized for the worst path) and for `discard` (flags
  the whole program), a branch that never runs still costs. Remove it with the preprocessor.
- **The compiler won't fold what IEEE forbids.** `x * 0.0`, `mix(a, b, 0.0)` and `a + 0.0` aren't
  constants to a strict compiler. Fold them yourself.
- **Source order matters on Mali.** Computing a value early can keep it (and its inputs) live
  across texture fetches. If a value is only needed late, compute it late.
- **Packed beats tidy for varyings.** One vec4 holding unrelated things is cheaper than separate
  outputs.

---

## 7. Checklist

For any new shader or feature, before it goes in:

- [ ] Compile every variant with malioc (Mali-G52) and freedreno (FD_GPU_ID=610).
- [ ] Main fragment shaders ≤ 32 registers on Mali, no stack spill.
- [ ] `Uses late ZS test: false` for anything opaque. No `discard` outside the cutout and prepass
      programs, not even dead.
- [ ] New switches are `#define`s set in `buildLit`, not uniforms, unless they change per draw.
- [ ] New vertex outputs packed into an existing vec4's spare component where possible.
- [ ] Per-frame values aren't Compose state, or are read only in draw lambdas.
- [ ] Nothing new runs on the GL thread that a worker could do.
- [ ] Headless diff against the previous build: ≤ 0.03% pixels for a "no visual change" claim.
- [ ] Perf report on the 12C at a fixed spot, compared by GPU time.

---

## 8. What's left

- **Terrain on swamp and beach** (the glossy layers) is still 47 registers. Ideas: split the four
  ground fetches into two passes of two, or reduce live values in the point-light loop.
- **HIGH preset** shaders are 55–61 registers (normal maps + 4-tap shadows). Same approach: bisect,
  then move or specialise.
- **Decal (path) shader** at 45 registers; small screen area, low priority.
- **Grass blades** are the biggest fill cost left: thin, dense, overlapping. The grass distance
  option is the lever for now; a cheaper blade shading model would be the next real gain.
- **SGSR on the Note 8**: measure 720p→1080p SGSR against native 1080p by GPU time. It should be
  the best-looking setting per millisecond on that phone.
- **Dynamic resolution tuning**: the 65% floor, step sizes and the 0.92 budget margin are first
  guesses; tune with real GPU-time traces.
