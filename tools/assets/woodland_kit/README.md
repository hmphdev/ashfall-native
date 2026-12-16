# Woodland scatter library

Nine fixed, editable designs. The visual-refs brief and locked image-model sheet live under `art/reference/woodland-scatter/`. Top row: stepped slate, cleft erratic, granite shoulder. Middle: wood sorrel, bluebells, bilberry. Bottom: forked limb, hollow log, campion.

`woodland-kit.blend` is the editable asset source. In Blender, enable the LOD 0 collection, select a named part, then edit its mesh or paint the `Pigment` point-colour attribute. The collection origins are the scatter pivots; their spacing is for display only. The reduced collection is hidden initially. To keep hand edits, **export the saved file** rather than rerunning `author`:

```
# Private Actions runner only; do not run Blender or project the atlases locally.
blender -b woodland-kit.blend --python-exit-code 7 -P tools/assets/woodland_kit/author.py -- export models
python tools/assets/woodland_kit/pack.py models
```

Stone and wood carry two fixed 512 px detail maps (CC0 ambientCG Rock046S already in the project, and the stock oak bark). They are packed inside the .blend and exported on fixed UVs; edited vertex colours stay visible. Run `python tools/assets/woodland_kit/surfaces.py models` to recreate the PNGs alongside the export, or reuse the included swatches.

The private `private-woodland-kit.yml` job can also reconstruct the original `.blend` from the fixed artist control points. There are no random shape generators or Geometry Nodes. Each near and mid mesh is triangulated from the saved Blender data (not regenerated in the engine). Each final four-triangle impostor uses two separate projections of its own near model; opaque models keep opaque early-Z near, double-sided leaves and cutouts use the existing vegetation passes.

**Runtime:** enable both `ASH_TRAIL_LIGHT_STUDY` and `ASH_WOODLAND_KIT`. This experiment uses Pass 4's grasses rather than the rejected Pass 5 mix; the tree impostors stay active. Existing accepted forest rock, regional boulder, bush, log, branch and some fern positions supply the transforms. Sorrel and flower accents share fern roots with surviving ferns, without adding a new high-density scatter rule. Original placement mesh, collision radius, path keep-outs and per-candidate random draws stay in charge of gameplay. No other biome is replaced.

**Distance:** selected once per group of roots (8 m for low plants, 16 m for stones, wood and shrubs), measured from the group centre in XZ. Low plants: near <8 m, mid <17 m, card thereafter up to the existing grass cull. Other kit pieces: near <14 m, mid <34 m, card thereafter up to the existing clutter cull. Regional far-chunk boulders get the proper static card; families normally absent in far chunks remain absent. Inspect the rendered native specimen sheet against the generated sheet; do not present the generated sheet as game output.
