# Native performance comparison

Device: Redmi Note 8, Snapdragon 665, Adreno 610 vendor driver, Android 15. The baseline is `2225c6c`: engine and assets from `a50d24e`, with only the benchmark harness added. The measured candidate is `00b0219`. The numbers below predate integration with `main`'s woodland update (`270429a`); they are not a benchmark of the merged build. Both executables used the same arm64 Android toolchain, `-O2`, and the same read-only asset directory. No gameplay assets, quality presets, draw distances or resolution were reduced.

## Final results

Milliseconds, lower is better. Time saved is `1 − median(after) / median(before)`.

| Workload | Before | After | Time saved | Before samples | After samples |
|---|---:|---:|---:|---|---|
| First completed playable frame | 11,858 | 3,451 | **70.9%** | 11858, 11791, 12114 | 3258, 3451, 4028 |
| Fast travel | 917 | 286 | **68.8%** | 953, 905, 917 | 270, 286, 300 |
| Seed setup | 6,634 | 1,205 | **81.8%** | 6631, 6634, 6654 | 1179, 1205, 1535 |
| First map open | 6,980 | 1,644 | **76.4%** | 6970, 7141, 6980 | 1630, 1644, 1869 |
| Map redraw | 1,899 | 280 | **85.3%** | 1895, 1899, 1902 | 230, 280, 399 |
| Spawn render/frame | 24.3 | 25.1 | −3.3% | 23.8, 24.3, 28.5 | 25.1, 23.2, 29.7 |
| Village fire render/frame | 21.2 | 20.1 | 5.2% | 20.9, 21.2, 24.1 | 20.4, 20.0, 20.1 |

Loading met the target; steady rendering did not show a comparable improvement. The spawn median was **0.8 ms slower** with overlapping ranges. Draws fell from 282 to 241 at spawn and 226 to 178 at the fire with the same triangle counts (274k and 200k). Both final 720p screenshots differed from their baselines by less than 0.02 per RGB channel on average on a 0–255 scale. The map digest matched (`b0ed4dfc`) in all measured Android runs. Two additional seeds also matched baseline on first open and redraw: `1234` (`5c4dbcf8`) and `98765` (`ed7c3be9`).

## Method

- Fresh process per workload, warm filesystem and shader caches. Balanced, 1280×720, no surface MSAA, FXAA and sun shafts on, dynamic resolution off. Seed `20251029`, clear weather. Three runs per binary, alternating the build order; compare the **median elapsed time**. Device clocks are not locked. These are native GLES pbuffer measurements, not Android Activity launch or screen-presented FPS. The harness reads unpacked files rather than through the APK's AssetManager.
- **First playable frame** starts before `onSurfaceCreated()`, and includes seed setup, reading packs, GL setup, playable chunk construction/upload, and completion of the first GPU frame. The readiness radius and collision gate are unchanged. **Fast travel** moves across chunk corners to a fixed location and waits for the real readiness flag; the test fails if the player arrives in the wrong place.
- **Map** uses the UI's 192×192 image, 8 metres/pixel at spawn. First open includes cold trail construction; redraw recomputes the same pixels. The map digest and render scene are reported by the harness.
- **Frame time** uses a fully built synchronous world with a fixed camera, not the partially streamed start. The harness drains three warmup frames, times 45 renders plus a final resolve and `glFinish`, and excludes screenshot I/O. It measures renderer throughput, not live input, simulation or compositor latency.

## Iterations

The first host CPU profile pointed to the repeated `sin` calls in procedural noise. Caching the lattice corners reduced the first map from about 1.54 s to 0.81 s on the ARM Linux host. Removing river lookup contention brought that probe to 0.67 s. Those exploratory numbers are **not** phone frame times.

The first complete phone candidate reduced median time to the first playable frame from 11.75 s to 3.34 s and median fast travel from 968 ms to 276 ms. At that stage both fixed-view screenshots matched the baseline byte for byte; steady rendering was essentially unchanged. A second pass reused water samples, parallelized the map paint, merged adjacent draws and moved the slowly varying terrain color waves to vertices. Turning off the foliage prepass was also tried; the two views disagreed, so the default was kept.

## Changes

- Reuse the original double-precision lattice hashes across terrain queries, build the river index once per seed, and sample the independent drainage-grid bands concurrently. Keep the original flood order. Cache only settlement pads that can overlap the current chunk.
- Use the 2 m terrain triangles for navigation instead of resampling procedural heights up to 19,220 times per populated chunk. Walkability now follows the visible slope at borderline cells rather than the continuous noise function. Water geometry uses samples already taken by the terrain pass. Map row bands run independently and preserve the north-neighbour hillshade at band boundaries.
- With material normals disabled, upload only the water-ripple normal mip chain (52.3 MiB less normal texture data at startup). Enabling material normals later loads the complete array without rebuilding the world. Culling avoids empty draw submissions and merges consecutive index ranges without changing their order. The terrain program specializes away transforms and wind work that do not apply to its static grid.

## Reproduce on Android

Build the baseline and the candidate with **the same NDK, compiler and flags**. For example, with the NDK on a supported host:

```sh
git worktree add --detach ../ashfall-perf-base 2225c6c
git worktree add --detach ../ashfall-perf-candidate 00b0219
for tree in ../ashfall-perf-base ../ashfall-perf-candidate; do
  cmake -S "$tree/tools/headless" -B "$tree/build/perf" \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_static \
    -DCMAKE_BUILD_TYPE=Release
  cmake --build "$tree/build/perf" --target headless -j
done
adb shell mkdir -p /data/local/tmp/ashfall-perf
adb push ../ashfall-perf-base/build/perf/headless /data/local/tmp/ashfall-perf/base
adb push ../ashfall-perf-candidate/build/perf/headless /data/local/tmp/ashfall-perf/candidate
adb push ../ashfall-perf-base/app/src/main/assets tools/headless/compare_perf.sh /data/local/tmp/ashfall-perf/
```

In a shell on the device, warm both binaries once with the same workload before collecting the reported samples. Use a fresh output directory each time:

```sh
cd /data/local/tmp/ashfall-perf
chmod +x base candidate
export ASH_EGL_DEFAULT=1 ASH_ASSETS="$PWD/assets"
for exe in ./base ./candidate; do
  mkdir -p warm
  ASH_WEATHER=1 ASH_TIME=8 ASH_SAMPLES=0 ASH_SHOTS='spawn:0:0:0:-0.02:0.4;fire:-2:-20.5:0.9:-0.2:0.4' "$exe" warm 1280 720 1
done
sh compare_perf.sh ./base ./candidate results
```

Then `adb pull /data/local/tmp/ashfall-perf/results` and run `python3 tools/headless/perf_summary.py results` on the host. Use `ASH_SELFTEST=1`, `ASH_WORLDTEST=1`, `ASH_MINDTEST=1`, and `ASH_AUDIOTEST=1` separately for native correctness checks. To test other terrain, set `ASH_SEED` for both builds; shader-cache-cold results and other devices should be reported separately.
