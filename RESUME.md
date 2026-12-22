# RESUME — rendering-features gauntlet

Previous opencode session `ses_d62a03b4cffeLvGR2SzDJx6Amh` ("Advanced rendering
features for trees") is gone: its DB was an unlinked inode held open by an
`opencode serve` that has since exited. The code is intact. This file replaces
the lost conversation as the source of truth.

## Original task (verbatim)
> add: Displacement mapping Fractral trees, Alpha masking, Procedural textures,
> Soft shadows (PCSS) Ambient occusion (GTAO) Planer reflection, Flow Map.
> Your allowed to use subagents.

## Landed (4 of 8) — all HIGH-preset gated
| feature | flag | where |
|---|---|---|
| procedural textures | `Quality::procedural` | `engine/proc_texture.{h,cpp}` (new) |
| displacement mapping | `Quality::displacement` | CPU heightfield bake in `worldgen.cpp:WorldGen::raw`, amp via `gProcBakeAmp` |
| fractal trees | `Quality::fractal` | `engine/fractal_tree.{h,cpp}` (new) |
| alpha masking | `Quality::alphaMasking` | renderer `buildLit`, AA-smoothed alpha-tested cutout edges |

Flags are threaded through `GraphicsSettings.kt`, `GamePrefs.kt`, `NativeEngine.kt`,
`jni_bridge.cpp` and the chunk `requestKey()`/`Job`/`Loaded` structs in `engine.h`/`world.h`.

### Design decisions already made — do not re-litigate
- **Displacement is CPU heightfield, not GPU.** The GPU `Q_DISPLACE` path was
  built, found dead by review (the define went to the FS only, never the VS
  `common` block, so it compiled out in all 24 lit variants), then removed.
  CPU-only is deliberate: terrain mesh, collision, scatter seating, trail decals
  and shadows all read the same surface, so nothing floats or sinks.
- The CPU bake samples **the same height field the GPU samples for detail**
  (`sampleProcHeight`), so relief agrees with the shader by construction.
- Relief is applied **after** the river carve and fades at the waterline, so it
  can never breach a channel or flip a shoreline wet/dry.
- Amplitude is published via an atomic with acquire/release pairing against the
  height snapshot, and captured per-job in `ProcBakeScope` so a chunk worker can
  never mix two amplitudes mid-build.

## Not started (4 of 8)
- Soft shadows — PCSS
- Ambient occlusion — GTAO
- Planar reflection
- Flow map

## Verification gates that caught real bugs before — keep using them
1. `-Wall -Wextra` syntax compile of `engine/*.cpp` (use `tools/headless/proc_texture_stub.cpp`;
   host has no GLES3 headers, so a full GL link is not possible here).
2. `worldSelftest(seed)` — the CPU grain broke seed 2 (`c: wading a lake`) once.
3. **"Does this `#define` actually reach the shader it targets?"** — check the VS
   `common` block vs FS `defs` split in `Renderer::buildLit` before believing a
   shader feature is live. This is the bug class that cost 9 review rounds.

## Known cost pattern
Review->fix->re-review loops are where the time goes, not implementation.
F2 displacement took 1.8h across 9 review rounds against a ~20min implementation,
roughly a third of it spent building then deleting the wrong design.
Cap reviews at 2-3 rounds per feature; fan features out to parallel subagents.
