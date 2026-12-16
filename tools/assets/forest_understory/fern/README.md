# Forest trail ferns

From the repo root, **in private Ubuntu CI**:

```sh
tools/assets/forest_understory/fern/bake.sh "$RUNNER_TEMP/ferns"
```

Same dependencies as the pine workflow: apt `blender python3-numpy`; external Python 3 with pip `numpy Pillow etcpak`. `BLENDER` defaults to `/usr/bin/blender`, `PYTHON` to `python3`. Requires the repo's `tools/assets/common.py`, not the installed game packs. No display, GPU, downloads or reference image needed to bake. Use a scratch output directory. Only the five named products are moved there after validation.

| Output | Contents |
| --- | --- |
| `forest_ferns.pak` | ASHM v1. `fern_forest_0` (upright chalice), `_1` (asymmetric bank fan), `_2` (two-tier rosette). One material: `forest_frond`. |
| `forest_frond.pak` | ASHT v1, one 512×512 `forest_frond` cutout; ten ETC2 RGBA8/EAC RG11 levels, no authored normal map. Uses `common.write_texture_pak`. |
| `forest_ferns.blend` | Three editable meshes shown side by side; local origins are soil level. Material Preview uses the embedded atlas and vertex pigment. Select Linked in Edit Mode picks a single frond. Each also has a named vertex group; `Flex` is its wind weight. |
| `forest_frond.png` | Straight RGBA art, not a plant billboard. Left lane: deep green, fifteen pairs. Right lane: warmer, twelve broader pairs. Both run from exposed heel at the **bottom** to a spear at the top. |
| `forest_ferns.checks.json` | Measured vertices, triangles, heights, tip spreads, blade turns and alpha-test coverage/teeth from the **packed** mips. Also printed in the job log. |

## Form and cost

The trail reference informed the contrast: yellow-green edges against darker folded leaflets, with space for the ground to show through. No reference pixels are used. Each crown has two irregular whorls; each frond rises, bows out of the crown, turns along its length and rolls about its own axis. Four paired stations carry one frond drawing. The tapered UV sleeve follows the blade instead of shading a rectangular plant-sized card. The stipe, rachis, alternating offsets of the pinnae, fine oblique veins and scalloped margins are drawn at 4× linear resolution. Filtering integrates only covered colour in linear light, dilates RGB into empty texels, then uses the common coverage-preserving cutout mips.

Measured directly from `app/src/main/assets/meshes.pak` (SHA-256 `cdf7e2c2fb5dbe493af91343f66744c2f4eac6e35b6797243af342472582b928`):

| Mesh | Vertices | Triangles | Y bounds (m) |
| --- | ---: | ---: | --- |
| `fern_0` | 56 | 42 | −0.044 … 0.640 |
| `fern_1` | 56 | 42 | −0.050 … 0.700 |

The new 6 / 7 / 8 fronds cost **48 / 56 / 64 vertices** and **36 / 42 / 48 triangles**. Both means match the old family. Roots sit just below zero. Heights target the same knee-high band; the bake rejects tops outside 0.56–0.78 m before the forest rule's 0.7–1.3× scale (zero sink). This is an **uninstalled** family for `forest`, not a replacement for generic `fern_`. `MeshPak::family` requires a numeric suffix; `fern_` will not accidentally pick `fern_forest_0`.

## What the entrypoint checks

- Reopens the saved `.blend` in a fresh Blender process, compares its packed image to the PNG, and exports the local mesh data, not the display translations. Blender Z → engine Y; both triangle winding and texture V are explicitly flipped.
- Rereads ASHM names, layer references, packed bounds, indices, normals vs. face winding, UV sleeves, planted bases, crown spread, bow, twist and root-to-tip wind. Rejects degenerate faces, bridged fronds or over-budget means.
- Rereads the ASHT directory, flags and exact mip extents through EOF. Decodes EAC alpha from the actual ETC2 albedo blocks. At 512, 128, 64 and 32 px, samples **both** wings inside each lane at the 0.5 cutoff: requires separate teeth and internal gaps, not just a transparent border. Checks midrib continuity, UV clipping, gutters, edge colours, warm/shade separation and the 64 px compressed colour payload against the PNG-derived mip. Compression errors or missing levels fail the job.
- For human review, open the `.blend` in Material Preview and orbit the lineup: the chalice should keep a high heart, the bank fan should lean, and the rosette should show gaps below its upper tier. This is not a runtime screenshot or a biome/scatter change.
