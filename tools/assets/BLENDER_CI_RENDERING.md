# Ashfall Blender (`bpy`) + GitHub Actions Rendering Guide for Agents

This guide explains how agents should model 3D structures/assets in Blender (`bpy` / `bmesh`) and render them in **Ashfall's** exact in-engine anime/cel-shaded visual style using **GitHub Actions CI** (never rendering locally).

---

## 1. Hard Rules & Constraints

1. **NEVER run Blender or rendering locally**:
   - Do not run `blender`, Cycles, EEVEE, or ModernGL rendering on the local machine.
   - All `bpy` mesh generation and OpenGL/GLSL rendering must run inside **GitHub Actions CI** (`ubuntu-latest`).
2. **Use the `hmphdev` GitHub account & a PRIVATE repository**:
   - The `HEBEI77` GitHub account has a billing block on Actions jobs.
   - Always verify active auth (`gh auth status` / `gh auth switch -u hmphdev`) and push to a **private** repository under `hmphdev` (e.g., `hmphdev/ashfall-house-render`).
3. **Render with Ashfall's GLSL Pipeline, NOT Cycles/EEVEE**:
   - Raw Cycles/EEVEE PBR renders do not match Ashfall's aesthetic.
   - Build geometry in headless Blender (`blender -b --factory-startup -P blender_house.py`), export to `.blend` + `.npz`, and render with Ashfall's exact GLSL shaders (`app/src/main/cpp/engine/shaders.h`) and procedural textures (`tools/assets/stylized_surfaces.py`, `stylized_sky.py`, `stylized_vegetation.py`, `grass_lush.py`, `props.py`) via headless EGL / `xvfb-run` in CI.

---

## 2. Reference Pipeline Architecture & Custom Asset Kit

You no longer need third-party CC0/free asset packs. Every building, prop, weapon, or environment piece can be built procedurally in Blender (`bpy`/`bmesh`) and exported directly to Ashfall's binary `ASHM` `.pak` format alongside `.blend` and 2× SSAA showcase renders:

1. **`tools/assets/bpy_asset_kit.py` (Reusable `bpy` -> Ashfall Engine SDK)**:
   - Provides `ASHFALL_MATERIALS` presets (`plaster`, `beam`, `beam_dark`, `planks`, `roof`, `stone`, `iron`, `gold`, `win_lit`, etc.) pre-tuned for `stylized_surfaces.py`.
   - Provides geometry builders (`create_mesh_object`, `add_rounded_box`, `add_beam_between`, `add_cylinder`) with automatic triplanar UVs and clean vertical AO (`ash_ao_range`).
   - Provides `export_npz()` (for `render_showcase.py`), `export_ashfall_mesh()` (returns a `common.Mesh` with 32-byte `common.VERTEX` records), and `export_ashm_pak()` (writes a binary `ASHM` `.pak` ready for `MeshPak::load()` or `merge_pak.py`).
2. **`tools/assets/blender_house.py` (runs inside headless Blender 4.0.2 in CI)**:
   - Builds the 3D architecture and props using `bpy` and `bmesh`.
   - Saves `ashfall_house_hero.blend`, `bpy_scene.npz`, and `ashfall_house_hero.pak` (`ASHM` binary mesh pak).
3. **`tools/assets/render_showcase.py` (runs via `xvfb-run -a python3 render_showcase.py` in CI)**:
   - Imports Ashfall's asset generators from `tools/assets/` (`common.py`, `stylized_surfaces.py`, `biome_surfaces.py`, `stylized_vegetation.py`, `stylized_sky.py`, `props.py`, `farkit.py`, `grass_lush.py`).
   - Uploads mipmapped `GL_TEXTURE_2D_ARRAY` surface/normal textures and equirectangular painted skies (`day` and `dusk`).
   - Renders 2048×2048 directional shadow maps, the sky dome, 4-layer splatted terrain, opaque architecture, inverted-hull ink outlines, two-sided foliage/grass blades, and additive window/lantern glow billboards at **2× SSAA** (`3840×2160` downsampled with Lanczos to `1920×1080`).
4. **GitHub Actions Workflows**:
   - `.github/workflows/bpy_assets.yml` in the main repo (and `.github/workflows/render.yml` in `hmphdev/ashfall-house-render`) accepts `workflow_dispatch` inputs (`script` and `asset_name`) so any `blender_*.py` script can be built, rendered, and packed into `.blend` + `.pak` + `.png` artifacts in CI.

---

## 3. Coordinate Systems, Winding & Euler Rotations (Critical!)

Blender and Ashfall use different handedness and up-axes. Getting these wrong causes inside-out faces or inverted roof slopes.

### Coordinate Mapping
- **Blender space** (`blender_house.py`):
  - `X` = width (`+X` right)
  - `Y` = depth (`+Y` front, facing the road/camera)
  - `Z` = height (`+Z` up)
- **Ashfall engine space** (`render_showcase.py` / `shaders.h`):
  - `ash_x = bl_x` (right)
  - `ash_y = bl_z` (up)
  - `ash_z = bl_y` (front)

### Triangle Winding on Export
Swapping `Y` and `Z` flips coordinate handedness (reflection). When exporting `mesh.loop_triangles` from Blender to Ashfall, **you must reverse the triangle loop order `(0, 2, 1)`**:
```python
for tri in mesh.loop_triangles:
    fn_world = (normal_mat @ tri.normal).normalized()
    for li in (tri.loops[0], tri.loops[2], tri.loops[1]):
        loop = loops[li]
        v = verts[loop.vertex_index]
        wp = mat_world @ v.co
        wn = (normal_mat @ v.normal).normalized()
        n_out = wn if tri.use_smooth else fn_world
        pos[vi] = (wp.x, wp.z, wp.y)
        nrm[vi] = (n_out.x, n_out.z, n_out.y)
```

### Right-Hand Rule for Blender Euler Rotations
In Blender (`X` right, `Y` front, `Z` up):
- **Pitching around X (`rot_x`)**: Positive `+rot_x` rotates `+Y` **up** toward `+Z`.
  - To make a front-facing canopy (`+Y`) slope **downward** toward the front (`+Y`), use a **negative** X rotation (`rot_x < 0`, e.g. `-0.32`).
  - For a two-sided roof over `±Y` (e.g. a stone well canopy), use `rot=(-sy * angle, 0.0, 0.0)`.
- **Rolling around Y (`rot_y`)**: Positive `+rot_y` rotates `+Z` toward `+X` (so `+X` goes **down** toward `-Z`).
  - For a gable dormer roof sloping down toward `±X` (`sx = -1` or `+1`), use `rot=(0.0, +abs(angle) * sx, 0.0)`.
- **Orthonormal Basis for Main Roof Slopes**:
  - Instead of guessing Euler angles on main roof slabs, construct a `mathutils.Matrix` directly from `(x_axis, y_axis, z_axis).transposed().to_euler('XYZ')` where `z_axis` is the outward roof normal.

---

## 4. Blender (`bpy` / `bmesh`) Pitfalls to Avoid

1. **NEVER assign a 3-tuple to `bmesh.loops.layers.color` after setting `uv`**:
   - In Blender 4.0, `bm.loops.layers.uv.verify()` and `bm.loops.layers.color.verify()` share internal custom-data layout offsets if not re-verified, or `loop[uv_layer].uv` (a 2D vector) can corrupt `loop[col_layer]` if assigned in the wrong order, producing neon rainbow RGB vertex colors (`R=u, G=v, B=0`).
   - **Solution**: Store vertical AO parameters on the object (`obj["ash_ao_range"] = [lo_z, hi_z, lo_ao, hi_ao, top_z, top_ao]`) and compute the clean grayscale AO vertex color directly in `export_bpy_scene_to_npz` from `v.co.z`.
2. **Use Flat Shading (`shade_smooth=False`) on Beveled Architectural Boxes**:
   - If `shade_smooth=True` is enabled on a beveled wall or roof slab, Blender averages the vertex normals of the large central face with the 45° bevel faces. Across a triangulated quad, the interpolated normal bends diagonally, creating a harsh diagonal cel-shading shadow band across flat walls.
   - **Solution**: Set `shade_smooth=False` on `add_rounded_box` and `add_beam_between` (keep `shade_smooth=True` only on cylinders/cones), and export `fn_world` when `not tri.use_smooth`. This keeps wall/roof planes crisp while beveled edges still catch angled highlights.
3. **Do NOT call `bmesh.ops.recalc_face_normals` on Open Single-Sided Triangles**:
   - On open meshes like gable wall triangles (`Walls_Gables`), `recalc_face_normals` has no closed volume reference and will flip one side inward, causing `glEnable(GL_CULL_FACE)` to cull the gable wall in the shadow and opaque passes.
   - **Solution**: Pass `recalc_normals=False` and wind the vertices explicitly so the cross product points outward (`(v0, v1, v2)` for `+X`, `(v2, v1, v0)` for `-X`).

---

## 5. Matching Ashfall's Material Tints & Lighting

- **Texture Multipliers**: Ashfall's procedural textures (`beam`, `shingles`, `stone_wall`, `plaster`, `planks` in `tools/assets/stylized_surfaces.py`) already contain rich painted value ranges and dark mortar/grain lines.
  - Do **not** multiply them by dark hex colors (e.g. `0x3A2518`), or they will crush to solid black under the cel-shader and `vCol.rgb * vCol.rgb` gamma decode.
  - Use warm, bright sRGB tints matching `app/src/main/cpp/engine/world.cpp`:
    - `plaster`: `0xFFF6EA` / `0xFAECDC`
    - `beam`: `0xBCA894` / `0x9E8A78`
    - `planks`: `0xE2D0BC` / `0xB89878`
    - `shingles`: `0xFFFFFF` / `0xF0E6DC`
    - `stone_wall`: `0xF0EAE2` / `0xD8D0C6`
    - Glowing windows (`emissive > 1.0`): `0xFFC46B` (`outline=0.0`)
- **Triplanar UV Tile Scale**:
  - Use `auto_uv_tile` around `1.3`–`1.55` metres per tile and `rot90_uv=True` on horizontal/vertical beams so wood grain runs along the beam length.
- **Inverted-Hull Ink Outlines**:
  - Set `outline = 1.0` on opaque architecture, timber beams, stone, and tree trunks (`uOutline = 0.00105` in `render_showcase.py`).
  - Set `outline = 0.0` on terrain, cutout foliage cards, lush grass blades, and emissive window panes.

---

## 6. GitHub Actions CI Workflow Template

Place `.github/workflows/render.yml` in the private `hmphdev` repository:

```yaml
name: Render Ashfall 3D Scene (bpy)

on:
  push:
    branches: [ main ]
  workflow_dispatch:

jobs:
  render:
    runs-on: ubuntu-latest
    steps:
      - name: Checkout repository
        uses: actions/checkout@v4

      - name: Install Blender & headless OpenGL dependencies
        run: |
          sudo apt-get update
          sudo apt-get install -y blender libegl1 libgl1-mesa-dri libglx-mesa0 xvfb

      - name: Set up Python 3.12
        uses: actions/setup-python@v5
        with:
          python-version: '3.12'

      - name: Install Python rendering libraries
        run: |
          pip install numpy pillow moderngl

      - name: Build 3D Scene in Blender (bpy)
        run: |
          blender -b --factory-startup -P blender_house.py -- --out bpy_scene.npz --blend ashfall_house.blend

      - name: Render Showcase Views
        run: |
          xvfb-run -a python3 render_showcase.py --scene bpy_scene.npz --outdir renders

      - name: Upload Rendered Images & Blender File
        uses: actions/upload-artifact@v4
        with:
          name: ashfall-house-renders
          path: |
            renders/*.png
            ashfall_house.blend
```

### Standard Agent CI Loop
```bash
# 1. Ensure gh is using hmphdev
gh auth switch -u hmphdev

# 2. Commit and push changes to the private repo
cd /tmp/ashfall-house-render
git add blender_house.py render_showcase.py
git commit -m "Describe geometry or shader update"
git push origin main

# 3. Watch the CI run and download the artifacts
RUN_ID=$(gh run list -R hmphdev/ashfall-house-render --limit 1 --json databaseId -q '.[0].databaseId')
gh run watch -R hmphdev/ashfall-house-render "$RUN_ID" --exit-status
gh run download -R hmphdev/ashfall-house-render "$RUN_ID" -D /tmp/house-out

# 4. Inspect the rendered PNGs with the `read` tool
```
