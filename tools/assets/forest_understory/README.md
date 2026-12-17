# Forest understory preview

The grass and fern packs are current. The `floor/` recipe is an archived look study: its textures are not shipped or loaded. The forest uses `ground_forest` and `ground_grass` from the base game.

## Trailside reference pass

The current look uses the same four baked packs. In the forest, most patches now use low woodrush and herbs; the taller sedges break through in islands. Shorter, wider fern crowns sit over the litter. Both the near ring and the chunk grass use the same world-space verge: leave the 3 m tread open and let the smallest growth return along its shoulders. In snow country, shorten and mute the grass; keep crops and fences, but let the beds beneath them read as spent vines. No additional draw pass or texture sample.

`.github/workflows/private-trailside-preview.yml` compares the existing understory build (`93eec45`) to this pass in private CI. It captures the trail, a fern beside a moss rock, and a snow-country farm from fixed cameras. The CPU origin-marker test in `verges` mode checks the tread, occupied shoulders and stable near-ring overlap; roots in this pass intentionally differ from v1. The review APK is `com.ashfall.game.vergepreview` and starts on the trail, separate from other previews and saves.

## Original understory build (v1)

Private CI compares to the shipped tree-LOD preview (2582424), not the original forest. The two scatter rules keep their numerical parameters and positions in the rule list. Forest-only numeric mesh families replace their draw meshes. A stable 5–6 m field selects either upright tufts or low woodrush/herbs at the **same accepted root**; the grass ring looks up the same field. No extra scatter, collider, draw distance, shader variant, or transparency pass. The full ring is solid vertex-coloured blades; the chunk field uses purpose-made lighter versions. Existing vista fallback families respect the forest rule where applicable. Other biomes still use their old assets.

## Assets

- `fern/` — shaped fern crowns and a frond cutout; no entire plant has been photographed and pasted onto a quad.
- `grass/` — taller grass and creeping, glossy-leaf-shaped herbs in opaque geometry. Full and far variants share a root.
- `floor/` — two existing terrain slots carry the close surface detail between plants. Rob Tuytel's CC0 photogrammetry, [Forest Leaves 02](https://polyhaven.com/a/forest_leaves_02) and [Forest Leaves 04](https://polyhaven.com/a/forest_leaves_04), via the Poly Haven API. Original 1k diffuse, OpenGL normal, and packed AO/roughness/metal maps stored in source/ and SHA-256 checked at bake time. The first layer uses the photographed pigment to separate moss from litter; the second stays pine-needle brown. Physical tiles are 3.0 m and 1.5 m. Roughness is matte; Balanced doesn't require normal mapping. No shipped trail polygons, decals, materials or texture bytes are replaced.

Run the private-understory-preview workflow on experiment/forest-understory-v1. The same bake supplies the native captures and the signed arm64 APK. The CPU placement test substitutes a single origin marker for each mesh and compares the accepted world XYZ of both revisions (including the near ring). Seeds, eye position, heading, clock, weather, resolution, detail, and lighting are matched in the views. Renders and bakes are CI-only; APK is com.ashfall.game.understorypreview.
