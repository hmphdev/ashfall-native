# Forest trail light study

An opt-in art test on the existing fine-grass trail, not a change to the default forest. Both native targets accept `-DASH_TRAIL_LIGHT_STUDY=ON` (default **OFF**). The study is confined to seed 12345 within 68 m of world X/Z `(-8056.48, -3331.59)`, with a soft outer edge. It doesn't move the camera, set the simulation clock or change quality settings.

- Light: a warmer side light, lower sky fill, less sky saturation and earlier distance haze. This part fades away in rain and outside daylight.
- Approved forest look: Pass 2. The haze builds from 30 to 172 m rather than Pass 1's 13 to 129 m. Light, ground cover, camera and quality are unchanged from the first pass.
- Ground: darker moss around the existing gravel, and wider, taller groups of the same grass blades. Roots, plant counts, meshes, shaders, texture packs and collision stay as they were. Wider tufts can cover more pixels; identical triangle counts are **not** a device frame-time benchmark.

**Review:** `.github/workflows/private-trail-light-study.yml` renders both revisions in the private render repo. The before revision (`71d38f5`) matches the project's uncommitted fine-grass engine and packs at the start of this study, not the earlier Android screenshot. Both captures use the native player camera, Balanced, 1560×720, clear noon, the same fixed-step warm-up and the same seed. Android's Compose HUD is not in native captures. No replacement overlay is composited.

**Oak + ground candidate (not part of the approved Pass 2):** Run `.github/workflows/private-trail-oak-ground.yml` on the private experiment branch. It bakes a leaf-only oak mesh pack and one cutout texture layer for study builds. The root, bark, footprint and collision still use the original oak. Near and distant grass, ferns and the forest floor share a broad dry-to-green color field. Terrain still uses the same two forest materials; neither lighting nor the trail material changes. Compare the `pass2` and `candidate` artifacts with `python3 tools/headless/trail_oak_check.py pass2 candidate review`. This checks the unchanged asset hashes, vegetation placements, off-site pixels and triangle/draw budgets.

For the original lighting comparison, download the `before` and `after` artifacts, then run `python3 tools/headless/trail_light_check.py before after` (Pillow). It checks input manifests, pose, clock, biome, draw/triangle budgets, a visible difference at the trail, and an unaffected control view at spawn.
