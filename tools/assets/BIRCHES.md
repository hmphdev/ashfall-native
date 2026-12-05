# Stylized birches

The set has a tall **spire**, a broad **fork**, and a young three-stem **clump**. Each model has a ground-level pivot, ivory bark with horizontal charcoal scars, and a crown made from overlapping sprays of folded leaves. No texture files are required.

## Build and download

Run **Blender (bpy) Custom 3D Asset & Showcase Pipeline** in GitHub Actions with `script=blender_birches.py` and `asset_name=ashfall_birches`. Download the `ashfall-bpy-assets` artifact:

- `ashfall_birches.blend` — editable lineup, with each tree in its own collection.
- `ashfall_birches_{spire,fork,clump}.glb` — three standalone models for import into Blender and other tools.
- `ashfall_birches.pak` — all three meshes, named the same as the GLB files without the extension. Uses Ashfall's existing `flat` material layer. The pack is standalone; it does not change world spawning.
- `renders/birch_grove.png`, `birch_grove_dusk.png`, `birch_bark_detail.png`, and `birch_leaf_detail.png` — Ashfall GLSL previews.

See [the Blender CI guide](BLENDER_CI_RENDERING.md) for the render setup. Do not run Blender or render locally.
