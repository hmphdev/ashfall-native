# Native 720p, all effects on: 14 ms investigation

Control: `6349ca3` on the Redmi Note 8/Adreno 610, seed `20251029`, hour 8, clear weather, Balanced, 1280×720, no surface MSAA. The unit is elapsed time per render over a batch with a GPU drain; not average FPS from a live Activity. Screen resolution, sun rays, FXAA, meshes, light counts, animation and draw distances are unchanged. Runs were serial at nice 5, idle I/O, without fixing CPU/GPU clocks. The earlier 20.4 ms measurement is not a substitute for the current paired controls.

## Result: fewer draw calls, still above 14 ms

| View | Before → after (ms/frame) | Draw calls before → after | Triangles at last frame |
|---|---:|---:|---:|
| Spawn | 18.51 → **18.43** | 238 → 131 | 257,161 |
| Village fire | 15.80 → **15.75** | 173 → 110 | 165,954 |
| Panning at spawn | 18.12 → **18.10** | 194 → 124 | 173,713 |

The same full-resolution pixel work still dominates. Spawn fell by only **0.08 ms** and needs another **4.43 ms** to reach the target. These data do not show a meaningful gain in whole-frame throughput. They do show 37–45% fewer API draw calls in the fixed views without changing their triangles or pixels. No extra index data were uploaded at the sampled stationary frames; the panning camera uploaded 11,040 bytes at its last sampled frame. Disjoint cell selections are only packed after repeated use, limited to 128 KiB per selection and 256 KiB per frame outside the existing woodland-budget path. This trades some index memory for fewer driver submissions. No shader variant, texture pack, or quality preset was changed in the retained build.

All 24 scored outputs matched their per-camera control byte for byte; both woodland views and the High-preset ocean also matched. [Raw times, draw counts and image hashes](QUALITY_720_RESULTS.csv) (`A` = before, `B` = after).

## What was tried

* **Sun rays and FXAA:** Preserved all six filtered, weighted shaft taps and all edge samples. Tried unrolling/fetch scheduling, moving ray work before the divergent edge test, and computing affine tap coordinates at fullscreen-triangle vertices. The first two were no better than run-to-run variation. Vertex interpolation made spawn slower and changed 57 RGB channel bytes by one count. Removing the redundant upper clamp at full allocation was marginal; no post shader or shipped binary pack change retained.
* **Terrain, buildings and rocks:** Tried skipping identity transforms for static opaque scenery while leaving the animated ember on its original shader; far-chunk shader specialization for guaranteed out-of-range shadow/local lights; and reusing a splat sample when the fourth layer aliases the first. No reliable joint speedup. Moving terrain ahead of buildings caused depth ties to resolve differently and slowed both cameras. Extra depth-only passes (terrain or buildings or both) preserved these reference images but cost more than the shading they saved. No changes made to mesh detail, terrain sampling or shading.
* **Driver work:** Explicit Qualcomm tile boundaries slowed spawn; alternating two full-resolution render targets showed no consistent advantage. The separate Qualcomm binning-hint extension is absent on this driver; those runs were no-op controls, not optimizations. Replacing buffer orphan/subdata with one populated upload did not reliably help. A trial packing visible cells in their existing draw order did reduce calls. The production candidate tests packing only stable, disjoint selections with bounded upload size, plus avoiding unchanged transforms and sampler assignments. Moving embers still use their own live transform.

The final A/B uses four fresh processes per build, alternating A/B/B/A/A/B/B/A. The first three warmup renders are drained, followed by 180 timed renders per camera. A third view sweeps yaw and pitch throughout the timed loop, with the same path in both builds. It tests changing visibility but not walking, physics, or world streaming. To repeat, add `pan:0:0:0:-0.02:0.4` after the usual spawn/fire shots in `ASH_SHOTS`, and set `ASH_PAN_SHOT=pan ASH_FRAMES=180` in both harness builds. Use the same shot order and drain on both sides.
