# Medium firs

`build.py` reads the actual `fir_0`, `fir_1`, `fir_far_0` and `fir_far_1` records from `app/src/main/assets/meshes.pak` (SHA-256 `cdf7e2c2fb5dbe493af91343f66744c2f4eac6e35b6797243af342472582b928`). It writes only `app/src/main/assets/fir_lod.pak`, an ASHM v1 supplement containing `fir_mid_0` and `fir_mid_1`. No new textures, seeds or transforms.

Each mid comes from its same-suffix near. Keep the six-sided bark flare, all eight ten-sided skirt hems and all 37 bent bough cards. Remove redundant trunk rings and thin the inner skirt rings, keeping extra spokes at the sharpest bends. Close the crown with a fan at the original tip instead of copying the near's ten zero-area tip triangles. Retained vertex bytes (positions, normals, colour, UVs and material/wind data) change only at the pack-local layer ID: `bark_pine` is opaque; `anime_pine_clump` is cutout.

| Variant | Near → mid → far tris | Mid bark + skirt + bough tris | Tip Y (m) | Near/mid → far lowest foliage Y (m) |
| --- | --- | --- | ---: | ---: |
| 0 | 712 → 419 → 90 | 36 + 235 + 148 | 8.5 | 0.711 → −0.677 |
| 1 | 712 → 419 → 90 | 36 + 235 + 148 | 11.0 | 0.913 → −0.798 |

Both mids save 293 triangles (41.2%) and retain the exact near bounding boxes. **Far correspondence:** the same-suffix packed tips match in XYZ; there is no evidence of a swap. The fars have four tiers instead of eight, wider vertical spacing and foliage below ground. Expect a lower-skirt change at the far handoff. Each far's 90 submitted triangles include six zero-area tip faces; neither far was changed.

From the repo root (Python 3.10+):

```sh
python3 -B tools/assets/fir_lod/build.py   # standard library only
python3 -B tools/assets/fir_lod/verify.py  # repo pak readers, NumPy and Pillow; read-only
```

Checks parse the shipped files, compare source vertices, cards and hem edges, and check bounds, winding, area, UV seams, material flags, indices and a byte-identical rebuild. No Blender, rendering or CI is involved.
