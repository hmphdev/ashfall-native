# Pine sprig cutout

**Trail-clearing study (Pass 4):** `python3 tools/assets/pine_sprig/refit.py app/src/main/assets/tree_meshes.pak app/src/main/assets/pine_boughs.pak` (NumPy, SciPy and Pillow). This mesh-only study reuses the existing `pine_sprig` texture. It recovers the 61 woody bough centerlines, places folded sprays over each outer tip, and keeps a lighter interior skirt. The `study_pine_*` tiers replace only draw foliage in the existing opt-in study radius: no bark, placement, collider, shader or texture changes. Full/mid/far foliage: 1218/566/260 triangles vs 1272/602/260.

Private CI: `.github/workflows/private-pine-tip-study.yml`. Download the `pass3` and `pine` artifacts and compare them with `python3 tools/headless/trail_pine_check.py pass3 pine review`. It verifies the input manifests, draw/triangle workload and unchanged out-of-area image, then writes two matched pairs: the trail view and the view from below a branch.

From the repo root, **in private CI only** (`<outdir>` is a scratch directory):

```sh
blender -b --factory-startup --python-exit-code 1 -P tools/assets/pine_sprig/author.py -- <outdir>
python tools/assets/pine_sprig/pack.py <outdir>
```

Use Ubuntu apt Blender with its NumPy; the second command uses external Python with `numpy`, `Pillow`, `etcpak` and the repo's `tools/assets/common.py`. No reference images, network, display or GPU needed. Growth is seeded; pin tool versions for repeat builds.

- **`pine_sprig.blend`**: two collections, viewed from +Z. Each twig pivots at its attachment and parents its branchlets and needle mesh. In Edit Mode, Select Linked picks one needle; material slots control bark, old growth and tips. To rebake hand edits in CI, load the saved `.blend` in place of `--factory-startup` in the first command, then run the second command as usual.
- **`pine_sprig.png`**: 512×512 straight RGBA, first row = V0. The fork grows toward +U from V=.35 within the .01–.69 card. The .745–.995 band runs crown to hanging tips; only this band wraps across U. It is made of overlapping pendant shoots, with no background surface.
- **`pine_sprig.pak`**: one ASHT `pine_sprig` cutout layer, no authored normal, full mip chain. The packer depth-projects evaluated Blender triangles at 4×4 samples per texel, averages covered colour in linear light, and dilates RGB without growing alpha. It reports cutout coverage at 512, 128 and 64 px, and rejects missing attachment, empty or solid sprays, isolated mip texels, or a filled-in fringe. The temporary geometry handoff is removed on success. Nothing is installed or remapped.
