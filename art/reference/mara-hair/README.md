# Mara · individual strand study

This is the `0cd933f` comparison. The [next pass](../mara-feathered-pony/README.md) replaces the short curtain with feathered locks and a longer side pony.

Starting point: `38eb758`, the previous copper portrait. The supplied Cissia photo reads as continuous sweeps broken into smaller, tapering strands. The target here is that strand grouping in the fringe, crown and side pony, not a different face or pose.

**Geometry at the edge, paint inside.** Seven tapered, head-rigged accents break up the silhouette: a hooked crown strand, two temple flyaways, two pony tips and two fringe ends. They have no separate ink hull. They add 1,288 LOD0 triangles; existing Blender lofts are unchanged. [Headless Blender bake](https://github.com/hmphdev/ashfall-house-render/actions/runs/49977008482).

The surface pattern runs root-to-tip in the loft UVs: broad curved channels, finer strokes with staggered starts and ends, and broken warm highlights. Stroke density changes with the width of each lock. It uses an otherwise empty strip of Mara’s existing iris atlas, with space for filtering between the two regions. No added texture layer, transparent hair cards, simulation, or shader changes.

`hair-strands-before-after.jpg` compares the packed native output: front daylight, original plains backlight, rear three-quarter and full silhouette. Before and After use identical cameras, exposure, pose and lighting per column. To reproduce the sheet from the private `private/mara-strand-study` CI bundle: `python3 tools/assets/portrait_sheet.py shots out --hair`. Add `--reference '/sdcard/Download/images (2).jpeg'` for the three-panel local comparison. The supplied reference is not redistributed here.

### Native verification

[Matched native CI captures and pack checks](https://github.com/hmphdev/ashfall-house-render/actions/runs/49977355277). Mara: 29,030 / 10,006 / 2,990 triangles (LOD0/1/2). No new texture layer. All other mesh entries and their referenced texture blobs are unchanged.
