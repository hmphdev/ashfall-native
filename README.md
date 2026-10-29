# Ashfall: native Android app

A first-person walk through anime-styled worlds: the village of Ashfall at dusk, where you can talk to Mara by the fire, and the Ember Wastes, a burnt ash dimension. Tap the biome name under the title to travel between them.

- **C++ (OpenGL ES 3.0)**: world building from biome definitions, cel-shaded rendering with ink outlines, movement, collisions, NPC behaviour and particles. Source is in `app/src/main/cpp/engine`.
- **Python asset pipeline**: builds every texture, mesh, character and sky into compressed packs in `app/src/main/assets`. Source is in `tools/assets`.
- **Kotlin (Jetpack Compose)**: everything you touch. That covers the floating joystick, the look pad, the HUD and the Talk button, plus the dialogue panel with its typewriter text, the loading screen, settings and keyboard/gamepad input. Source is in `app/src/main/java/com/ashfall/game`.

## Building

You need JDK 17+, Android SDK platform 35, NDK `27.2.12479018` and CMake `3.22.1` (installable with `sdkmanager`).

```bash
./gradlew :app:testDebugUnitTest :app:assembleRelease
```

The APK is written to `app/build/outputs/apk/release/app-release.apk`. It is debug-signed so it installs directly with `adb install`. Use your own key before distributing it.

## Content: biomes, characters and the asset pipeline

The engine contains no hand-placed art. Everything comes from three pack files plus biome definitions:

- `textures.pak`: every texture layer, already mip-mapped and compressed (ETC2 RGBA sRGB colour with roughness or coverage in alpha, and EAC RG11 normals). It is uploaded straight into two texture arrays.
- `meshes.pak`: every mesh in the engine's 32-byte vertex layout, with textures referenced by name.
- `sky_<name>.sky`: equirectangular painted skies (ETC2), with the sun direction and the sky colours that drive ambient light and fog.

**Biomes** live in `engine/biome.cpp`. Each one is data: sky, sun, ambient light, fog, grading, terrain layers and shape, emissive ground cracks, scatter rules (which pack meshes grow where, how dense, how big, whether they collide), particles (fireflies, ash fall, drifting embers), whether there is an NPC, and an optional layout function for hand-placed content such as the village or the ruins. A new biome or "dimension" is a new entry there. If it needs new art, add entries to `tools/assets/build_assets.py` too. Keep the order in sync with the `Biome` enum in `GamePrefs.kt`.

How the art style works, step by step (including how to add characters, props, plants and skies that match, and the traps to avoid): [`tools/assets/STYLE_GUIDE.md`](tools/assets/STYLE_GUIDE.md).

**Characters** are recipes in `tools/assets/anime.py`. One anime base body (pixiv's VRM sample, VRM Public License 1.0) gives many distinct people:

- proportions, pose and expression (the base's own blendshapes);
- skin, eye, hair and outfit colours;
- procedural face details (iris style, blush, freckles, scars, face paint);
- hair cuts, ponytails and buns;
- extra garments (skirts, scarves, cloaks);
- blood and damage.

Shared base textures keep the cost per extra character to about two texture layers (face and iris). Preview recipes without building the app:

```bash
python3 tools/assets/preview_characters.py out.png
```

Rebuild the packs after changing anything in `tools/assets`. Downloads are cached in `tools/assets/.cache`. `--only <names>` writes a partial build to the cache's preview folder for quick checks:

```bash
python3 tools/assets/build_assets.py
```

Python 3 needs numpy, scipy, Pillow, trimesh, pymeshlab, etcpak and (for previews) moderngl. Third-party sources: Poly Haven (CC0 textures, HDRIs and props) and the VRM sample body above.

## Performance budget (Snapdragon 665 / Adreno 610 class)

| Technique | Why |
|---|---|
| Render resolution capped by preset (540p / 720p / 1080p short side) via `SurfaceHolder.setFixedSize` | The display hardware scales it up for free. This is the biggest win on a mid-range GPU. |
| One forward pass straight into the window surface; 4x MSAA on HIGH only | MSAA resolves on-tile on Adreno but isn't free: on a Snapdragon 665 at the fire view (BALANCED) 4x MSAA ran ~15 fps against ~45 fps without it, while removing every effect only recovered ~3 fps. Below HIGH, grass falls back to alpha test. There's no HDR render target and no post-processing chain. |
| Tone mapping (ACES), fog, vignette, grading and dither done in the material shaders | Replaces the web demo's bloom, grade and output passes, which cost 3 full-screen passes there. |
| Fake bloom: additive halos plus ground light pools | Glow on the windows, fire and lantern for a few hundred pixels instead of a blur chain. |
| All static scenery in **one draw call** (one vertex format, every texture in a 2D array) | About 10 draw calls per frame in total. |
| Shadow map rendered **once** per biome (the sun is static); 1 hardware-PCF tap on BATTERY and BALANCED, 4 on HIGH | Zero per-frame shadow render cost; cheap lookups. |
| Sky drawn last, at the far plane | Only uncovered pixels pay for it. The clouds are painted into the texture. |
| Compressed textures uploaded as-is (ETC2/EAC, pre-built mips) | A quarter of the bandwidth of RGBA8 and nothing to decode at load. |
| Normal maps without stored tangents (screen-space derivative frame), skipped beyond 45 m and on BATTERY | No extra vertex data; distant pixels skip the extra normal-map fetch. |
| Specular only on smooth materials | Matte surfaces (most of the world) skip GGX entirely. |
| Ink outlines as an inverted-hull pass: characters always, buildings and props on BALANCED and HIGH | One extra draw of the opaque batch, mostly rejected by early-Z. |
| Foliage cards use alpha-to-coverage with MSAA (HIGH) and alpha test otherwise; cutout casters are alpha-tested in the shadow map | Leaves and needles cast holey shadows. |
| `mediump` everywhere except positions and shadow coordinates | Adreno runs fp16 at twice the rate. |
| Depth/stencil invalidated at the end of each frame; 32-byte packed vertices; 16-bit indices where possible | Saves memory bandwidth. |
| Automatic one-time drop to the BATTERY preset if BALANCED can't hold about 40 fps | Weak or hot devices stay playable. |

Tap the fps chip in the top-right corner to cycle the presets: **BATTERY → BALANCED → HIGH**. Switching to or from HIGH restarts the activity, because the MSAA sample count is fixed when the GL surface is created.

Long-press the fps chip to cycle the perf probes. Each one removes a single cost (particles, halos and pools, point lights, the path decal, flames, specular, shadow taps) or overrides MSAA (off, 2x, 4x) or the render resolution (630p, 540p), so its share of the frame can be read straight off the fps counter on the device.

## Visual features

- Thick roof slabs with eaves, bargeboards and gable infill, plus corner posts, door lintels and window sills.
- Baked ambient occlusion on the ground around houses, trees and rocks, on wall bases and under the eaves, and inside the tree crowns.
- Wind sway on the grass, flowers and leaves, and light glowing through the foliage when you look towards the sun.
- Dusk fog that warms towards the sun and thins with height, so the new ring of distant hills and pines reads as a silhouette.
- A soft-edged dirt path decal, irregular puddles, a scorched fire bed and rounded fire-ring stones.
- Rising embers, fireflies, smoke that grows and fades, and a woodpile and crates.
- A floating joystick, eased acceleration, a slight strafe roll, Mara nodding while she talks, typewriter dialogue with number-key choices, haptics, and back/Esc to leave the conversation.

## Headless renderer (desktop screenshots and smoke test)

`tools/headless` builds the same engine for Linux and renders a set of camera shots through any GLES 3 EGL. Mesa llvmpipe works without a GPU or a display:

```bash
cmake -S tools/headless -B build/headless -DGLES_INCLUDE=<dir containing GLES3/ EGL/ KHR/> -DGL_LIB_DIR=<dir containing libEGL.so libGLESv2.so>
cmake --build build/headless
ASH_ASSETS=app/src/main/assets build/headless/headless out/ 1280 600
```

`ASH_BIOME=<index>` limits the shots to one biome, and `ASH_DEBUG_FLAGS=<bits>` applies the same perf probes as the in-game long-press.
