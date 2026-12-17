# What costs time at the 720p spawn?

Follow-up: [attempt to reach 14 ms with all effects on](QUALITY_720.md), including the fixed-camera and panning results.

Redmi Note 8, Adreno 610, `a7a8620`, BALANCED, seed `20251029`, clear weather, hour 8, camera `spawn:0:0:0:-0.02:0.4`, native 1280×720, zero MSAA. The [original 20.4 ms](STARTUP_WORK2_RESOLUTION.csv) was the average wall time per render in a 90-frame fixed-camera batch. AI ticks, world generation and streaming were outside that timer; render preparation, including pose and cloth work, was inside. The view submitted 238 draws and 257,161 triangles with no shadow-map refresh or index uploads at the measured frame. The matching 360p view submitted the same draws and triangles.

## Turn one thing off

A temporary profiling build ran all 11 probes in each of three fresh processes, varying their order. A full-render control ran before and after every one or two probes. After each switch, 12 warmup renders and a GPU drain were excluded; the next 90 renders included one final blit and drain. Full-render pixels matched the original screenshot. No production graphics settings changed.

**Time saved** = mean of the adjacent controls minus the probe, then median of the three differences. The 21 full-render controls had a median of **18.88 ms** (range 18.35–19.73); neighboring controls differed by **0.29 ms** at the median. Clocks were not locked. [All samples](SPAWN_720_FEATURES.csv).

| Work removed | Wall ms saved per frame | Range of the 3 differences |
|---|---:|---:|
| Anti-aliasing (FXAA) and sun rays together | **3.67** | 3.36–4.19 |
| Sun rays alone | **2.43** | 2.39–2.58 |
| Terrain draws | **2.15** | 2.02–2.28 |
| FXAA alone | **1.88** | 1.52–2.22 |
| Foliage and grass, including their depth pass | **1.78** | 1.73–1.84 |
| Opaque scenery and clutter (buildings, rocks, trunks, etc.) | **1.67** | 1.64–1.92 |
| Lit fragment shadow lookup | **1.50** | 1.28–1.70 |
| Sky dome draw | **1.39** | 1.37–1.53 |
| Ground/path decals | **1.26** | 0.91–1.83 |
| Character draws | 0.29 | 0.04–0.43 |
| Particle draws | 0.15 | 0.03–0.33 |

The existing `ASH_DEBUG_FLAGS` values used for terrain, foliage, character draws, shadow sampling, sky, particles and decals were `2048`, `512`, `4096`, `256`, `16384`, `1` and `16`, respectively. Opaque scenery and the three screen-effect probes used temporary switches; no quality preset or resolution was changed.

The sun rays were active at full strength in this view. For the combined screen-effects probe, the same fullscreen triangle drew into the same target but only fetched the center color. Turning off the rays alone left FXAA enabled, and vice versa. The shadow probe removed the fragment lookup, not shadow-map rendering or blade vertex lookups. Removing character draws did not remove their CPU pose preparation.

**These are not slices to add together.** Shadow sampling happens inside other draws; skipping a building reveals pixels behind it; the screen effects share a pass. The character-draw and particle-draw deltas are around or below the control variation. The first optimization to test here is a cheaper sun-ray pass, followed by terrain shading, not a change to the simulation. A visual parity check and a new scored A/B would be needed before keeping either change.

## GPU timers with everything visible

A second diagnostic rotated one GPU time query between draw groups on successive sampled frames. It did not hide objects or change shaders. Controls used the same binary with a single whole-frame query, as in the game. Three fresh processes alternated control and rotating-query batches; 30 warmup frames then 180 control or 600 rotating renders per batch. All three screenshots matched the original. The CPU column is actual CPU time on the render thread, not the time it spends blocked in the driver. Timers on a tiled GPU can perturb when the driver executes or stores work; do not interpret group medians from different frames as an additive partition.

Whole-frame controls: **18.56 ms elapsed, 16.69 ms sampled GPU, 2.91 ms render-thread CPU**. CPU and GPU overlap. Rotating-query batches: 18.60 ms elapsed. The driver returned only 1–2 queries per scope per block; use the repeatable numbers as rough costs, not precise frame budgets. One rotating whole-render query reported 325 ms despite normal batch throughput. It is preserved in the data, not used to attribute time to a pass. [Raw scope samples and batch times](SPAWN_720_GPU_RANGES.csv).

| GPU query scope | Median of block medians (ms) | Three block medians (ms) |
|---|---:|---|
| Setup, culling, clear | 0.27 | 0.27, 1.84, 0.23 |
| Opaque scenery and clutter | 3.95 | 3.95, 3.97, 3.95 |
| Characters (opaque) | 0.42 | 0.42, 0.42, 0.41 |
| Terrain and embers | 3.10 | 3.10, 3.07, 3.14 |
| Ink outlines | 0.08 | 0.08, 0.08, 0.08 |
| Blades, foliage, grass/depth | 1.07 | 1.14, 1.07, 1.06 |
| Sky dome | 1.32 | 1.32, 1.32, 1.32 |
| Transparent draws and held-item overlay | 1.34 | 1.34, 1.35, 1.32 |
| Fullscreen post-processing | 4.86 | 5.13, 4.86, 4.82 |
| Whole render (sampled in rotating batches) | 17.58 | 172.69, 17.58, 16.36 |
