# Loading and frame time from `2a8a287`

Device: Redmi Note 8, Android 15, Adreno 610. Build: Android arm64, `-O2`, all three shipping woodland flags enabled. Seed `20251029`, BALANCED, clear weather, native 1280×720, no MSAA or dynamic resolution. The headless app uses unpacked assets and the Android GLES driver. This is not APK launch time, displayed FPS or touch latency.

## Baseline taken before edits

Fresh process per workload; one warmup then three scored runs. Milliseconds, lower is better. The frame tests drain three warmup frames, render 60 frames at a fixed camera, then drain the GPU. The first-playable timer includes seed setup, asset loading, GL init, real chunk readiness and completion of the first GPU frame. Fast travel checks the destination and readiness; the 192×192 map benchmark uses a separate process.

| Workload | Baseline samples (ms) | Median (ms) |
|---|---|---:|
| First completed playable frame | 3376, 3251, 3263 | 3263 |
| Fast travel | 299, 265, 286 | 286 |
| Seed setup | 1176.5, 1170.4, 1189.5 | 1176.5 |
| First map | 1635.5, 1658.8, 1635.1 | 1635.5 |
| Map redraw | 240.3, 306.8, 250.5 | 250.5 |
| Spawn frame | 20.0, 21.0, 20.8 | 20.8 |
| Village fire frame | 16.2, 16.1, 16.5 | 16.2 |

## Iterations (diagnostics, not final scores)

- Android `simpleperf` attributed 65.3% of CPU samples during seed/map work to `__kernel_rem_pio2`, the general-purpose range reduction inside `sin`. Reducing ordinary lattice angles before calling the small-angle sin/cos path brought seed setup to 321 ms, first map to 453 ms, redraw to 74 ms and fast travel to 83 ms in an exploratory run. Map hash `b0ed4dfc` and both fixed-view RGB images matched the reference. First playable in that run was **4272 ms**, worse than baseline; the CPU improvements alone did not fix launch.
- Stop querying camps for trail links, prune irrelevant river/trail segments and stop rescoring settled trail control points. Batch compressed mip uploads, remove identity transforms in static shader variants, and skip a duplicate sample when both painted skies are identical. A driver-call trace showed **1720 → 47 texture upload calls** and **357 → 117 ms** inside those calls. Fixed-view spawn/fire images were still byte-identical. A separate same-session pair took 3922 → 3247 ms to first playable; do not interpret individual runs as a median.
- Source compilation/linking of 26 programs accounted for 1.46 s in a baseline trace. The next build cached validated program binaries and the exact pre-flood height raster, and moved initial seed construction off the UI thread without changing chunk readiness. Its first on-device A/B cut repeat launch **3694 → 865 ms** (three-run median) but empty-cache launch only reached **2960 ms**. The Qualcomm driver reported all 26 local binary hits on repeat launches. At that point spawn was 20.5 → 19.2 ms/frame and village fire was 16.2 → 16.2 ms/frame.
- Two more experiments used 180 timed frames/view. Explicit LOD-zero FXAA taps matched the images, but controls were already within 0.3 ms at the fire and spawn ranges overlapped. Sampling the GPU timer every fourth fixed-resolution frame also didn't help (spawn 26.2/26.7 ms versus controls 25.3/25.0 ms). Neither change was retained. The renderer does skip creating buffers for empty resident batches.
- For first use, ship the game's own 26 linked BALANCED programs in a driver-specific pack (**133,349 bytes in the measured `work-2` build**). Other drivers and changed shader sources use the usual GLSL path. A bad, unsupported or rejected binary falls back to source; no shader features are removed. Only shader binaries are bundled, never the benchmark seed. See [`pack_gles_programs.py`](../assets/pack_gles_programs.py) for how to refresh it.

## Final native 720p result

Two alternating A/B blocks, three fresh processes per build and workload in each: six samples per median. Both builds ran at nice 5 with idle I/O and unlocked clocks. The second block rebuilt both executables from their respective trees after temporary files were cleared; both used Clang 19.1.7, the NDK r27c Android 26 sysroot and the original `-O2` flags. These are medians of all six samples, **not** the best runs or the means of two block medians. Time saved = `1 − candidate / baseline`. [All samples (CSV)](STARTUP_WORK2.csv).

| Workload | Baseline | Optimized | Time saved |
|---|---:|---:|---:|
| First playable frame, empty app cache | 3858 ms | 1047 ms | **72.9%** |
| First playable frame, returning world | 3734 ms | 1427 ms | **61.8%** |
| Fast travel | 284 ms | 62.5 ms | **78.0%** |
| Seed setup, returning world | 1280 ms | 163 ms | **87.2%** |
| First map open | 1738 ms | 329 ms | **81.1%** |
| Map redraw | 300 ms | 88 ms | **70.6%** |
| Spawn render | 19.85 ms/frame | 20.95 ms/frame | **−5.5%** |
| Village fire render | 16.45 ms/frame | 16.20 ms/frame | **1.5%** |

Loading met the 50% target on this phone; steady rendering at the same quality did not. Spawn's two blocks disagreed: **22.2 → 20.2** vs **19.3 → 21.5 ms/frame**. The pooled spawn median is slower, not an FPS win. Pack reads also varied considerably. Empty-cache and returning-world loads are independent process samples; their ordering here does not imply that clearing the cache makes a game load faster. Empty-cache gain depends on the matching Adreno driver; other drivers compile locally the first time.

The driver accepted all 26 shipped binaries with the matching preset. Spawn and fire images were byte-identical across both builds and both blocks; the map digest was `b0ed4dfc`. Two additional woodland views (seed `12345`, BALANCED) and the High-preset ocean view also matched their references byte for byte. The async restore check reached the saved seed, position, yaw and clock and correctly cleared readiness on reseed. Native world, rig, navigation, cloth, mind and audio checks passed. The shipping-config arm64 JNI shared library linked with the expected JNI exports. The headless `ASH_RESTORETEST=1 ASH_SEED=12345` regression passed on the phone. No APK was installed, and no Android Activity-launch or display-presented FPS measurement is included.

## Optional resolution tradeoff

The default BALANCED preset remains 720p. For an optional faster setting, select **Graphics → Render resolution → 360p**, with bilinear upscaling. Touch controls and Compose text still use the display resolution. This is **less detailed world rendering**, not a same-quality speedup.

Separate candidate-only comparisons used 90 timed frames per view, three fresh processes per resolution, alternating with 720p controls. The 854×480 buffer cut spawn/fire from 19.9/15.9 to 11.3/8.9 ms (**43–44% less time**). The 640×360 buffer cut them from **20.4/16.1 to 8.0/6.4 ms** (**60–61% less time**). Other effects and distances were unchanged in the two measured village views. The engine rendered each buffer directly; these times do not include the Android compositor or imply a particular displayed FPS. [All resolution samples](STARTUP_WORK2_RESOLUTION.csv). See [what costs time in the 720p spawn render](SPAWN_720_COSTS.md) for individual feature measurements.

## Low-impact verification while gaming

These are **not** the unrestricted phone times above. Both binaries ran CPU-only on the same single LITTLE core (2), `SCHED_IDLE`, `ionice -c 3`, with disk caches disabled and a foreground game running. The order was baseline/candidate/candidate/baseline/baseline/candidate. Medians of fresh processes, ms:

| Workload | Baseline samples | Candidate samples | Median before → after | Time saved |
|---|---|---|---|---:|
| Uncached seed setup | 5478.3, 5419.5, 5602.8 | 1278.6, 1301.9, 1276.1 | 5478.3 → 1278.6 | 76.7% |
| First map | 4571.9, 4496.0, 4572.0 | 1026.6, 1014.4, 996.8 | 4571.9 → 1014.4 | 77.8% |
| Map redraw | 1644.9, 1626.8, 1655.0 | 466.1, 466.4, 452.0 | 1644.9 → 466.1 | 71.7% |

A separate cache miss/hit pair took 1253.9 → 345.2 ms for seed setup. All 16 first-map/redraw hashes across these eight processes matched (`b0ed4dfc`). The CPU time savings do not imply the same savings for overall startup or FPS.

The Android arm64 headless build and JNI syntax check passed. The standalone raster-cache test passed (including a damaged file and atomic replacement). The CPU-only program-cache test passed with a stand-in driver, including a rejected binary; it does not verify the Qualcomm driver. The Android arm64 sine regression measured a maximum absolute error of `1.11e-16` against platform `sin` over 30k lattice angles and boundary samples. No APK install or GPU workload was run during the gaming session.

## Repeat the tests

Build at `2a8a287` and in this tree using the headless Android NDK recipe in [PERFORMANCE.md](PERFORMANCE.md); add `-DASH_TRAIL_LIGHT_STUDY=ON -DASH_WOODLAND_KIT=ON -DASH_FOREST_BUDGET=ON` to both builds. Use the same compiler, assets and driver. For a first-use test, `ASH_CACHE_DIR` must point to a **new empty** private test directory each time. For return launches, populate the directory once, then preserve it across fresh processes. The old executable does not use either cache. Empty app cache does not mean cold OS page cache or a reset driver: neither the phone's caches nor player data were cleared.

While the device is in use, the Linux chroot can test **CPU only** with identical scheduling for both binaries. This runs no EGL, audio or assets. Choose an allowed LITTLE core. These times are a separate comparison, not comparable to the unrestricted table above.

```sh
QUIET_CPU=2 sh tools/headless/quiet_map_compare.sh /path/to/base /path/to/candidate new-quiet-results
```

Only with the GPU free, warm both builds, then use `ASH_CHECK_IMAGES=1 ASH_TEST_FIRST_USE=1 ASH_FRAMES=60 ASH_EGL_DEFAULT=1 ASH_CACHE_DIR=/path/to/primed-cache ASH_ASSETS=/path/to/assets sh tools/headless/compare_perf.sh /path/to/base /path/to/candidate new-results`. Use the candidate's asset directory for both: the original binary ignores the new shader pack. Run both builds at the same CPU and I/O priority. Summarize with `python3 tools/headless/perf_summary.py new-results`; pass additional matching result directories to pool their samples. `ASH_CHECK_IMAGES=1` checks spawn and fire against the first baseline image. Do not use the Android game/saves directory for benchmarks.

For the small host regressions, use the existing headless CMake configuration (`GLES_INCLUDE` points at the GLES3 headers) and build targets `program_cache_test`, `river_raster_cache_test`, and `lattice_sin_test`. Run those executables directly; they need neither assets nor a GL context. Run `python3 tools/assets/test_pack_gles_programs.py` for the packer. The reduced-angle sine code is exercised on arm64, not x86.
