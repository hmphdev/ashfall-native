# Ashfall

A first-person, anime-styled open world for Android. One endless world is generated from a seed you can choose — `ASH_SEED=1234` — so every run can be a different map.

The world holds plains, forests, redwood groves, jungles, swamps, cherry groves, savanna, badlands, deserts, mountains, snowy peaks, coasts and seas, plus the burnt Ember Wastes. They blend into each other as you walk. Villages, walled cities, mountain outposts, desert oases, ruins and travellers' camps are scattered across it, and the people in them can be talked to through an LLM.

You arrive in Ashfall and explore. Talk to the people you meet, find places, and make your own way. Progress, places found and your position are saved. The map fast-travels to places you have already visited.

- **C++ (OpenGL ES 3.0)** — the world generator, chunk streaming, cel-shaded rendering with ink outlines, movement and swimming, collisions, people and particles. In `app/src/main/cpp/engine`.
- **Python asset pipeline** — builds every texture, mesh, character and sky into compressed packs in `app/src/main/assets`. In `tools/assets`.
- **Kotlin (Jetpack Compose)** — everything you touch: the joystick, the look pad, the HUD (compass, objective, place names), the world map, the save, the story setup, the AI conversations with typewriter text, settings and keyboard/gamepad input. In `app/src/main/java/com/ashfall/game`.

Contents

- [How the world is made](#how-the-world-is-made)
- [Building](#building)
- [Melee](#melee)
- [Content: biomes, characters and the asset pipeline](#content-biomes-characters-and-the-asset-pipeline)
- [Performance budget (Snapdragon 665 / Adreno 610 class)](#performance-budget-snapdragon-665--adreno-610-class)
- [Visual features](#visual-features)
- [Headless renderer (desktop screenshots and smoke test)](#headless-renderer-desktop-screenshots-and-smoke-test)

---

## How the world is made

- `worldgen.*` turns a seed into the world, as pure functions any thread can call.
  - Climate: five low-frequency noises — temperature, moisture, continent, mountains and ash. Biome order is coast first, then ash, then mountains, then the lowlands by nearest (temperature, moisture) centre, with soft weights where biomes meet.
  - Height: one shared landform (sea floor, coast, inland rise, ridged mountains), plus each biome's own relief blended by weight, plus rivers that wind down to sea level. One sea level fills the oceans, lakes and river channels.
  - Structures: rolled per cell of a 320 m grid (villages, cities, outposts, ruins, oases) and a 128 m grid (camps), with the ground flattened under them. The spawn village (Ashfall) and the old stone shrines are found at start-up.
- `world.*` builds one 64 m chunk. A near chunk gets the full ground, water, trees, clutter, grass, structures and people. A far chunk gets coarse ground, water, the cheap `*_far_` trees and landmark buildings. Trees stand in the same places at both distances, so switching detail never moves anything. Ground blends up to four texture layers per chunk.
- `structures.*` lays out structures as lists of pieces in world space — houses, streets, walls, towers, stalls, wells, tents, fires and people. Each chunk builds only the pieces anchored inside it.
- `engine.*` streams a 7 × 7 ring of chunks around you on a worker thread, nearest first. It blends the sky, sun, fog and grading of the biomes around the camera, cross-fades between the painted skies, and gathers the nearest fires, lanterns and people from the loaded chunks.
- `renderer.*` draws chunks near to far. The shadow map follows the camera and is redrawn only after you move. Distance haze hides the edge of the streamed world.

Explore any seed's map without the app. Build the headless renderer once (see [Headless renderer](#headless-renderer-desktop-screenshots-and-smoke-test)), then run:

```bash
ASH_SEED=1234 ASH_SHOTS="@city:0:80:0:0.05;@jungle:0:0:0:0.02" build/headless/headless out/ 1280 600
```

`@<biome id>` or `@<structure kind>` puts the camera at the nearest stretch of that biome or structure. Plain `x:z` coordinates are metres from the spawn point.

## Building

You need JDK 17+, Android SDK platform 35, NDK `27.2.12479018` and CMake `3.22.1` (installable with `sdkmanager`).

```bash
./gradlew :app:testDebugUnitTest :app:assembleRelease
```

The APK is written to `app/build/outputs/apk/release/app-release.apk`. It is debug-signed so it installs directly with `adb install`. Use your own key before distributing it.

The regular APK includes a woodland walk: choose **Visit woodland trail** on the title or pause menu. The clearing keeps its trees, nine modeled plants, rocks and deadwood on the game's original forest ground and dirt path. The discarded forest-floor and packed-trail texture packs are not shipped.

To build just the walk as a separate app, use `./gradlew :app:assembleRelease -Pashfall.woodlandWalk=true`. **Ashfall Woodland** (`com.ashfall.game.woodlandwalk`) opens at the trail and does not use the game's save or signing identity to upgrade it. If an update reports a signature conflict, use the separate app; do not uninstall your game.

## Melee

Find mercenaries at ruins. Only one engages at a time; townsfolk are not targets.

- **Touch:** Draw/Sheath, Blade, hold Guard, Dodge. **Keyboard:** R, J, K, Space. **Gamepad:** Select, X, R1, Y.
- You start with the blade in its scabbard. Draw it before attacking or guarding; you can still dodge with it sheathed.
- Hold Guard for a normal block. Press it just before impact to deflect. When the enemy's posture bar turns red, land a follow-up before they recover, for a deathblow.
- Dodge the red warning. When blades lock, tap Blade faster than the opponent. Attacking and dodging share stamina with sprinting.
- Mercenaries read your habits during the encounter. Cunning fighters bait your guard; gritty fighters lean on heavy swings; panicked fighters may drop their guard and run.

GitHub Actions runs the native combat tests in `Native combat` and builds the Android APK in `android`.

## Content: biomes, characters and the asset pipeline

The engine contains no hand-placed art. Everything comes from three pack files plus biome definitions:

- `textures.pak`: every texture layer, already mip-mapped and compressed (ETC2 RGBA sRGB colour with roughness or coverage in alpha, and EAC RG11 normals). It is uploaded straight into two texture arrays.
- `meshes.pak`: every mesh in the engine's 32-byte vertex layout, with textures referenced by name.
- `sky_<name>.sky`: equirectangular painted skies (ETC2), with the sun direction and the sky colours that drive ambient light and fog.

Biomes live in `engine/biome.cpp`, and each one is data. A biome sets its role and climate centre, its sky, sun, ambient light and grading, and its ground layers and relief. It also lists scatter rules — which pack meshes grow there, how dense and how big, and whether they collide — and particles (fireflies, ash fall, drifting embers).

A new biome is a new entry there. If it needs new art, add entries in `tools/assets` too, including a `<family>far_` version of every new tree for distant chunks. Structures are in `engine/structures.cpp`.

How the art style works, step by step — including how to add characters, props, plants and skies that match, and the traps to avoid — is in [`tools/assets/STYLE_GUIDE.md`](tools/assets/STYLE_GUIDE.md).

Characters are recipes in `tools/assets/anime.py`. Most use the VRM samples; Mara uses the head and body of [David Onizaki's female base](tools/assets/onizaki/ATTRIBUTION.md) (CC BY 4.0), fit to her existing outfit and rig. The recipes control:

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

On the tested Adreno 610 driver, native engine startup to the first playable frame fell from 3.86 s to 1.05 s with an empty app cache. That is a loading improvement, not an FPS gain. Study: [six-run loading and map comparison](tools/headless/STARTUP_WORK2.md).

For a smoother game with the same scenery, try **Graphics → Preset → Smooth** first. It keeps the fire, rays, shadows and draw distances and renders the world at a smaller size; the menus stay sharp. [Timings and visual comparison](tools/headless/SMOOTH.md). Balanced stays the default; 360p remains available as a more aggressive custom option. Earlier studies: [720p GPU study](tools/headless/BALANCED_720.md) · [earlier loading benchmarks](tools/headless/PERFORMANCE.md).

| Technique | Why |
|---|---|
| Render resolution capped by preset (720p short side on BALANCED and HIGH; smaller on SMOOTH and BATTERY) via `SurfaceHolder.setFixedSize` | The display hardware scales it up for free — the biggest win on a mid-range GPU. At 720p on a 720p phone the buffer is native, so the textures stay sharp. |
| Single-sample RGBA8 scene, then FXAA and sun shafts into the output surface | The Android presets request no surface MSAA. The 2× MSAA probe multisamples the output, not the world geometry. At native size there is no upscale pass. |
| Tone mapping (ACES), fog, vignette, grading and dither done in the material shaders | Replaces the web demo's bloom, grade and output passes, which cost 3 full-screen passes there. |
| Fake bloom: additive halos plus ground light pools | Glow on the windows, fire and lantern for a few hundred pixels instead of a blur chain. |
| Static scenery in one batch per kind and chunk (one vertex format, every texture in a 2D array), drawn as runs of visible 16 m cells | About 100 draw calls per frame; cheap on this GPU. Triangles are what cost (see the next row). |
| Three chunk detail levels: full within 40 m, simple houses (plain boxes, half the sides on round parts, no parts under 12 cm) to 80 m, landmarks only beyond | Full houses were ~9,400 triangles each (rounded boxes at 300 triangles apiece, even for 2 cm bevels); a town view reached ~1,100,000 triangles. Now ~4,200 near (small bevels are a single chamfer) and ~1,100 at mid distance; the city view is ~450,000. |
| Characters: full mesh within 6 m, `_lod1` to 18 m, `_lod2` to 60 m; ink outlines within 18 m | Full characters are ~35,000 triangles, `_lod1` ~12,000, `_lod2` ~3,700. The outline pass draws each one again, so it stops where the line would be sub-pixel. |
| Shadow map redrawn only when you have walked ~14 m from its centre or the sun has turned; casters culled per 16 m cell to the map's footprint, characters as `_lod2`; 1 hardware-PCF tap on BATTERY, SMOOTH and BALANCED, 4 on HIGH | A redraw is ~80,000–160,000 triangles in one frame (was ~400,000, and chunk loads and LOD swaps triggered extra ones). |
| Sky drawn last, at the far plane | Only uncovered pixels pay for it. The clouds are painted into the texture. |
| Compressed textures uploaded as-is (ETC2/EAC, pre-built mips) | A quarter of the bandwidth of RGBA8 and nothing to decode at load. |
| Normal maps without stored tangents (screen-space derivative frame), skipped beyond 45 m and on BATTERY | No extra vertex data; distant pixels skip the extra normal-map fetch. |
| Specular only on smooth materials | Matte surfaces (most of the world) skip GGX entirely. |
| Ink outlines as an inverted-hull pass: characters always, buildings and props on HIGH | One extra draw of the opaque batch, mostly rejected by early-Z. |
| Alpha-tested foliage depth prepass, then colour at equal depth; cutout casters also test alpha | Leaves and needles retain their coverage on the single-sample scene target and cast shadows with holes. |
| `mediump` everywhere except positions and shadow coordinates | Adreno runs fp16 at twice the rate. |
| Depth/stencil invalidated at the end of each frame; 32-byte packed vertices; 16-bit indices where possible | Saves memory bandwidth. |
| Automatic one-time drop to the BATTERY preset if BALANCED cannot hold about 40 fps | Weak or hot devices stay playable. |

Turn the fps counter on in the menu, then tap the fps chip in the top-right corner to cycle the presets: **BATTERY → BALANCED → HIGH → SMOOTH**. Changing the surface MSAA probe recreates the surface because its sample count is fixed at creation.

Long-press the fps chip to cycle the perf probes. Each one removes a single cost (particles, halos and pools, point lights, the path decal, flames, specular, shadow taps) or overrides MSAA (off, 2×, 4×) or the render resolution (630p, 540p), so its share of the frame can be read straight off the fps counter on the device.

## Visual features

- Thick roof slabs with eaves, bargeboards and gable infill, plus corner posts, door lintels and window sills.
- Baked ambient occlusion on the ground around houses, trees and rocks, on wall bases and under the eaves, and inside the tree crowns.
- A day/night cycle: the sun sweeps ±54° of azimuth around its fixed noon bearing and dips below the horizon to a low moon, so shadows swing through the day without the cel terminator ever going flat overhead. Night cools and dims the ambient, darkens the painted sky and lets the lanterns, windows and fires carry the read.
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

`ASH_BIOME=<index>` limits the shots to one biome, and `ASH_DEBUG_FLAGS=<bits>` applies the same perf probes as the in-game long-press. `ASH_TIME=<hours 0..24>` pins the world clock to photograph the day/night arc. `ASH_STREAMTEST=1` checks async spawn and fast travel through the normal render loop and prints time to play for each.
