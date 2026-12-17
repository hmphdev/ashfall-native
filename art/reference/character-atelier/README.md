# Character atelier · design lock

These sheets and budgets record the first cast-wide pass, through `ba59adc`. For Mara’s subsequent face-only revision against the supplied portrait, see the [matched native face study](../mara-portrait/README.md).

`mara-hobb.png` and `rook.png` are original **concept sheets**, not game screenshots. Read each row left to right: front, three-quarter, portrait. Use the front for width and length; use the portrait for overlapping locks and eye values. The two supplied Cissia thumbnails informed the long/short silhouette rhythm, not the costumes. The source thumbnails are not redistributed. The prompts are next to the sheets; the first generation cut off Rook's row, so only the two complete rows were retained and Rook has a dedicated sheet.

| Actor | Silhouette to keep at distance | Detail to judge up close |
|---|---|---|
| Mara, herbalist | Pale swept bun, scarf knot, floor-length umber skirt | Moss eyes below the fringe; warm cheeks; scarf casts a distinct lip over the blouse |
| Hobb, farmhand | Broken ginger crop above a broad sage field coat | An open lapel over linen, diagonal strap and small aged buckle |
| Rook, mercenary | Long backswept dark locks against a short, one-sided mantle | Oxblood eyes, firm upper lash line, mantle binding distinct from leather |

### How to review the change

Start with `comparison-native.jpg`. Within each actor's pair, **Before is left, After is right**. The rows are front, reverse three-quarter and portrait. `turnaround-native.jpg` has the full 360° inspection: eight angles in 45° steps, with Before and After on adjacent rows. `comparison-preview.jpg` uses the same layout as the portrait sheet with the recipe-preview renderer instead. Neither sheet uses concept art in the Before or After columns. `baseline-native.jpg` and `baseline-preview.jpg` retain the old looks on their own.

The reference-to-mesh pass exposed two issues in the first native capture that the outfit description didn't: the hair backing hid most of Hobb's individual locks, and Rook's short mantle exposed the base model's bare shins. The revised fringe clears the backing; Rook now wears trouser legs fitted inside her leather boot cuffs. Judge the dark materials in the native light, not the brighter authoring preview.

For another review, use a private `hmphdev/ashfall-house-render` Actions snapshot. The `ci/zzz-character-before` branch takes the original app packs and recipes; apply the preview harness **without** changing those inputs. The `private/character-pack-bake` branch verifies the headless Blender lofts and rebuilds all actors against the pinned original world. On `ci/zzz-character-after`, put the returned pack release tag and Before draft-release tag on separate lines in `review-inputs.txt`. The workflow loads the compressed packs into the native prop stage, loads the separate recipe preview from pinned VRMs, checks the captures, and assembles the sheets. Raw 1600×1000 captures and the native loader log are available in the private review bundle. `before-inputs.sha256` and `after-inputs.sha256` identify the rendered packs and source VRMs. `pack-budget.json` lists every character and LOD.

Keep the feet and rig anchors in metres. The eye, not a reflecting metal ornament, should be the brightest detail in a portrait. The authored lofts are baked in private CI with Blender. `preview_characters.py` is the fast art check; **the packed native capture is the acceptance image**. Compare front, reverse three-quarter and face from the same cameras in both revisions.

### Verified pack results

[Before capture](https://github.com/hmphdev/ashfall-house-render/actions/runs/49969023986) · [Blender and pack checks](https://github.com/hmphdev/ashfall-house-render/actions/runs/49971940270) · [Native After and turnarounds](https://github.com/hmphdev/ashfall-house-render/actions/runs/49972705656).

| Character | LOD0 | LOD1 | LOD2 |
|---|---:|---:|---:|
| Mara | 23,730 | 8,116 | 2,504 |
| Hobb | 27,800 | 9,541 | 2,911 |
| Rook | 24,298 | 8,498 | 2,526 |
| Maximum across all 30 | 34,936 | 11,579 | 3,548 |

Pack bytes (original → installed): `textures.pak` 109,764,742 → 109,764,742, `meshes.pak` 59,222,741 → 53,402,301. Packed vertex layout remains 32 bytes. No new texture-array layers; all 189 non-character meshes and their texture blobs are unchanged. These are packed-buffer measurements, not a device FPS or driver-allocation benchmark.
