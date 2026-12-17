# What slows the forest down?

On the Redmi Note 8 (Adreno 610), the expensive part of the dense trail view was the overlapping alpha-tested leaf and needle cards, not individual grass blades. On the original renderer, hiding just the cards saved **13.61 ms**; hiding only the solid blades saved **1.16 ms**. Hiding both saved **14.94 ms**. These are differences in elapsed render time, not additive GPU timer scopes. They include the shading of whatever a hidden object reveals. The trail already had the single-pass woodland budget active: its cost was not a redundant depth prepass.

## Fixed-camera A/B at native 1280×720, Balanced

| View | Full frame before → after (ms) | Foliage on minus off, before → after (ms) | Foliage cost saved |
|---|---:|---:|---:|
| Dense woodland trail | 31.17 → 21.96 | 14.80 → 4.31 | 71% |
| Turned toward the canopy | 30.17 → 18.35 | 16.62 → 5.25 | 68% |
| Open forest control | 21.80 → 21.77 | 4.68 → 3.87 | 17% |

[Raw timings](FOLIAGE_720.csv) · [Before and after images](FOLIAGE_720_COMPARE.jpg)

Each result is one four-batch block per view per binary: on/off/off/on, 12 warmup renders after each switch, then 96 timed renders and a GPU drain. Compare the mean of the two on batches against the mean of the two off batches **within the same build**. Candidate then baseline, unlocked clocks. In particular, the candidate trail off batches were 18.94 and 16.36 ms; using only the faster off control gives ~62% saved instead of 71%. Treat percentages as estimates. These are stationary native Android GLES measurements with a cached shadow map, not live Activity FPS or walking/streaming timings. No change to scene resolution, tree placement, collision, FXAA, or sun rays.

The main changes are cheaper per-vertex cel lighting for cards with normal maps off and a separate albedo sampler for those cards. Ground textures keep their anisotropy. The 610 can use a single cutout pass outside the special woodland too. In the Balanced woodland, whole-tree silhouettes replace layered crowns earlier, with separate approach/retreat thresholds. The near grass ring blends the mix of full and coarse authored woodland tufts by distance without moving their roots. These are quality tradeoffs: middle-distance branches look less full, distant grass is coarser, and cutout mips can change more visibly in motion. High keeps its full card material and sampler.

## Reproduce

Build the Android `tools/headless` target with `ASH_TRAIL_LIGHT_STUDY`, `ASH_WOODLAND_KIT`, and `ASH_FOREST_BUDGET` all ON. Use the same baseline (`cf16cb1`) and candidate assets/quality. To time the baseline, copy **only** the benchmark `headless.cpp` into its source tree and compile it against the baseline headers and engine objects. For the additional baseline cause probes, backport just the two skip-draw masks (`8388608` = blades; `16777216` = cards), not the rendering changes.

```sh
export ASH_ASSETS=/path/to/unpacked/assets ASH_EGL_DEFAULT=1 ASH_SEED=12345 ASH_TIME=12 ASH_WEATHER=1
export ASH_SAMPLES=0 ASH_RENDER_SHORT=720 ASH_DYN_FPS=0 ASH_FXAA=1 ASH_ANISO=4 ASH_DEBUG_FLAGS=0
export ASH_FRAMES=96 ASH_FOLIAGE_PROBE=1
export ASH_SHOTS='trail:-7264.537:-5359.968:-1.3122:0.025:0.4;canopy:-7264.537:-5359.968:1.8294:0.22:0.4;@forest:0:0:0.6:0.02:0.4'
mkdir -p shots
./headless shots 1280 720 1
```

For the card-vs-grass test, use only the trail shot and add `ASH_FOLIAGE_MASKS=8388608,16777216 ASH_FRAMES=48`. Check that the affected geometry disappears from the batch stats, and only compare runs with the same resolution and flags.
