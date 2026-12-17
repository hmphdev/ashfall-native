# Redmi Note 8 – native 720p BALANCED GPU study

Reference: `f6ce4dea23957fffddcf59989c97edba9a2e01fb` (`main`). The on-device renderer is Qualcomm Adreno (TM) 610, ES 3.2 V@0502.0 (09/25/20), on Android 15 (ginkgo, SM6125). All reported scores are native GLES FBO workloads, not desktop GL, emulation, presented FPS or an APK Activity measurement.

## Conditions

The existing stream, map and fixed-view workloads were invoked separately with the same Android arm64 `-O2` executable, unpacked packs, seed 20251029, clear weather, starting hour 8, BALANCED level 1. `compare_perf.sh` itself sets `ASH_SAMPLES=0`; we used its underlying commands with `ASH_SAMPLES=2` instead. A separate attachment audit verified 2 actual samples for both 1280×720 output renderbuffers, not just a request. **On current main, the world geometry is drawn into a 1280×720 single-sampled texture**; FXAA/sun shafts draw into the 2× output. Stock Android BALANCED requests zero *surface* samples. This study doesn't reinterpret that output option as geometry MSAA. No scaling, live governor/thermal policy unchanged. Shader/filesystem warm-up excluded. Each scored run used fresh stream/map/frame processes; three identical scored runs per build, fixed shot order. `spawn` is a built-in offset, not a valid `@` lookup; both the village street and the nearest non-spawn `@village` are included in addition to the village fire, `@city` and `@jungle`.

45 fixed-view renders after 3 drained warmup frames. **Elapsed ms/frame** is the harness average including one final blit and drain. **GPU ms** is the harness's last smoothed `EXT_disjoint_timer_query` value (not the arithmetic mean of 45 individual GPU timestamps). `actual_calls/actual_tris` are submissions including extras such as post, not the rounded scene-triangle counter. Median across runs. Disabling features happens only in diagnostic workloads. Differencing features is an estimate, not an additive partition of GPU time.

## Baseline

| View | GPU samples (ms) | Elapsed samples (ms) | Actual draws | Actual triangles |
|---|---|---|---:|---:|
| Spawn | 22.33, 22.23, 22.45 | 22.5, 24.5, 22.1 | 238 | 265827 |
| Fire | 19.34, 18.81, 18.00 | 17.7, 17.8, 17.7 | 173 | 174442 |

`baseline.csv` has all six cameras. Each RGB reference was identical across all three scored processes. Shadow refresh submissions were zero at the sampled steady views, not an omitted shadow pass.

## Diagnostic crossover on main

Three blocks, each with two unmodified controls. Values = median of **within-block** `mean(controls) − reduced-work probe`; all GPU and elapsed deltas and raw runs are included. No clock locking; signs smaller than the control variation are not actionable. Costs overlap. Negative numbers do not imply that a feature has negative intrinsic cost.

| Work removed in probe (mask) | GPU Δ spawn/fire (ms) | Elapsed Δ spawn/fire (ms) |
|---|---:|---:|
| One BALANCED fragment shadow lookup (256) | +1.97 / +2.17 | +0.05 / +1.30 |
| Foliage, blades and cutouts (512) | +1.77 / +1.77 | +1.75 / +1.00 |
| Specular (64) | +0.54 / +0.10 | +0.35 / +0.30 |
| 2× output target (2 vs 0 samples, mask 0) | +0.12 / +1.21 | +0.65 / +0.70 |
| Point lights (8) | +0.09 / +1.37 | −0.60 / +0.90 |
| Particles incl. ambient creatures (1) | −1.41 / −1.64 | −0.40 / +0.25 |
| Terrain (2048, additional) | +0.85 / +2.48 | +1.95 / +3.20 |
| Foliage depth prepass alone (65536, additional) | −0.26 / −0.57 | +0.25 / −0.45 |
| Characters (4096, additional) | −0.62 / +0.73 | +0.25 / +0.80 |

`128` cannot reduce BALANCED's tap count, which is already one. `256` does not disable map updates or blade vertex shadow fetches. We didn't reduce render distance, tap count, MSAA, features or shadow update frequency.

Additional three-block screen-pass probes found a **+4.72 / +4.92 ms GPU** delta at spawn/fire for replacing FXAA+shafts with a center sample; **+4.80 / +1.80 ms** elapsed. The native `NO_POST` blit cannot draw into a 2× target, so only in this diagnostic an external GLES wrapper substituted a pass-through fragment shader. The FBO traffic, triangle and 2× output remained. No scored build loaded the substitute. Decals: −1.42 / +2.15 ms GPU. No production feature was bypassed.

## Four rounds

Three-run medians in ms. Scored GPU is the engine EMA, elapsed is throughput. All six scenes were visually inspected; pixel checks used the full 1280×720 RGB files.

| Version | Spawn GPU | Fire GPU | Spawn elapsed | Fire elapsed | Image checks |
|---|---:|---:|---:|---:|---|
| Main | 22.33 | 18.81 | 22.5 | 17.7 | reference |
| 1 – cutout depth before terrain | 22.48 | 18.84 | 23.0 | 18.1 | 18/18 exact |
| 2 – native FXAA taps, shared shafts | 20.97 | 17.64 | 21.3 | 17.5 | 0/18 exact |
| 3 – original taps, shared shafts | 20.22 | 18.04 | 23.9 | 17.6 | 18/18 exact |
| 4 – defer near-ground noise on top of 3 | 23.66 | 20.56 | 21.8 | 19.4 | 6/18 exact |

**Retained: round 3.** The FXAA edge test now rejoins before the six sun-shaft samples. It adds no draws, allocations, geometry changes or cached frames. The early foliage pass (1) did not help. Integer-offset FXAA sampling (2) was faster but changed isolated edge pixels by up to 33/255. Deferring terrain noise (4) slowed the fire view. Only round 3 is in the retained renderer.

The target of 12–14 ms and 40–50% savings at both views was not reached. These medians are not a hardware lower bound: timer queries measure a particular submitted workload, not the fastest possible renderer. The short run's **spawn elapsed median got worse** despite the lower GPU median. See the longer confirmation below before interpreting the GPU result as a change in frame pacing.

### Baseline vs retained build — raw scored runs

| Version/view | GPU samples (ms) | Elapsed samples (ms) | Actual calls | Actual triangles |
|---|---|---|---|---|
| Main spawn | 22.33, 22.23, 22.45 | 22.5, 24.5, 22.1 | 238, 238, 238 | 265827, 265827, 265827 |
| Main fire | 19.34, 18.81, 18.0 | 17.7, 17.8, 17.7 | 173, 173, 173 | 174442, 174442, 174442 |
| Main village | 21.23, 18.43, 19.06 | 21.2, 21.3, 21.1 | 191, 191, 191 | 183638, 183638, 183638 |
| Main @village-near | 18.97, 20.71, 18.83 | 19.3, 17.8, 18.5 | 208, 208, 208 | 130979, 130979, 130979 |
| Main @city | 22.62, 22.13, 22.63 | 29.1, 29.3, 29.1 | 246, 246, 246 | 612079, 612079, 612079 |
| Main @jungle | 25.46, 26.76, 26.74 | 25.7, 25.3, 25.1 | 332, 332, 332 | 119805, 119805, 119805 |
| Retained spawn | 19.19, 20.22, 22.49 | 29.9, 23.9, 20.7 | 238, 238, 238 | 265827, 265827, 265827 |
| Retained fire | 18.04, 18.02, 19.06 | 17.5, 17.6, 17.6 | 173, 173, 173 | 174442, 174442, 174442 |
| Retained village | 17.9, 18.76, 20.48 | 21.6, 20.7, 20.1 | 191, 191, 191 | 183638, 183638, 183638 |
| Retained @village-near | 19.12, 20.25, 20.55 | 18.2, 17.1, 18.2 | 208, 208, 208 | 130979, 130979, 130979 |
| Retained @city | 21.88, 21.3, 22.24 | 27.8, 27.8, 28.1 | 246, 246, 246 | 612079, 612079, 612079 |
| Retained @jungle | 23.44, 23.88, 24.83 | 25.2, 25.4, 24.7 | 332, 332, 332 | 119805, 119805, 119805 |

### Longer confirmation and frame pacing

After reverting round 4, rebuilding produced a binary byte-identical to the scored round 3 binary. A separate 180-frame test ran main / retained / retained / main / main / retained. The wrapper recorded the engine's existing GPU queries without adding a per-frame wait. All six timed runs had non-disjoint samples (25 at spawn and 12 at fire in each run). Medians of the three run statistics, in ms:

| View | Main → retained GPU query median | Main → retained sampled GPU p95 | Main → retained elapsed/frame |
|---|---:|---:|---:|
| Spawn | 18.133 → 17.134 | 18.380 → 17.851 | 22.0 → 21.1 |
| Fire | 15.501 → 15.335 | 15.681 → 15.814 | 17.4 → 17.1 |

The longer test confirms a modest spawn improvement, not a halving. The fire gain is small; its sampled p95 did not improve. Headless tests cannot establish gameplay or compositor pacing. Stream and map workloads passed in all scored runs (map digest `b0ed4dfc`); native self, rig, cloth, navigation, mind and audio checks also passed.

### Reproduction and evidence

`tools/headless/balanced_720.sh` runs the scored conditions with an Android headless binary and unpacked packs: `ASH_ASSETS=/data/local/tmp/assets sh balanced_720.sh ./headless new-dir`. See `tools/headless/PERFORMANCE.md` for Android compilation. For probes, use the same fixed `spawn;fire` prefix and controls as the archive’s `run` / `probes` scripts. `build/adreno610-f6ce4de/` holds the original logs/PPMs in this checkout. The export has lossless PNG references, pixel hashes, per-run metrics and raw logs. See `long-summary.txt` for separate, longer alternating A/B timings. These timings and their sampled GPU p95s are not a presentation-latency trace.
