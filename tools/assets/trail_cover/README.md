# Mixed foliage study

Use the original wooded **trail** reference for the ground, and the later pine sheet for tree shape. The default game does not opt into this clearing.

| Study vegetation | Near | Middle | Last visible tier |
|---|---|---|---|
| Sedge, creeping broadleaf and mixed patches | 59–60 opaque triangles in the local grass ring | 23–24 opaque triangles in the chunk field | Two crossed, textured quads per plant; thereafter just the terrain |
| Forest ferns (three variants) | Original folded fronds | Original low-poly fronds | Two crossed quads from the actual fern |
| Oak (two), pine (one), fir (two) | Full tree | Matched reduced tree | Whole-tree crossed impostor, **instead of** both bark and foliage |

Small plant LODs use the existing 12 m local ring, then an 18 m root-cell switch in the chunk field. Ring density tapers into the sparser chunk field; distant cards obey the existing grass draw/cull quality setting. The two drawings of a given chunk root do not overlap. Trees keep the existing 32/38 m and 70/78 m group thresholds and hysteresis. Their root, seat, collider and LOD-independent silhouette variant still come from the original mesh.

**Asset rule for subsequent passes:** supply and wire a real reduced mesh and a last-visible impostor (or document a more suitable fallback, e.g. mipmapped terrain for subpixel ground cover). Check the actual handoff from a moving player's distances. A `_far` name does not prove something is an impostor. This study is not a project-wide retrofit of unrelated props or biomes.

In private CI, bake with `python3 tools/assets/trail_cover/bake.py app/src/main/assets OUT` and `python3 tools/assets/trail_tree_impostors/bake.py app/src/main/assets OUT`. The four packs share the existing render passes; no new per-pixel lighting effect. `private-mixed-cover.yml` verifies real runtime cells and collision layout. Run `python3 tools/headless/review_mixed_cover.py pass4 mixed review` on both capture artifacts for the near and distant camera pairs.
