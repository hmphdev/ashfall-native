# Handoff: character rig, first-person viewmodel, one quadruped

**For:** Opus 5.5 (you built the current models and know the pipeline).
**Repo:** `/root/roleplay-cli/native` (branch `open-world`).
**Goal:** unblock full action combat in Ashfall. The engine can already walk, stream the world and talk to people, but characters are static meshes with only head-turn and breathing. Combat needs limbs. Do the asset work only — the engine side is being built separately and will consume the contract below.

Read this whole file before touching anything. If a contract detail conflicts with the code, say so before guessing.

---

## 1. Rigid-part character rig (do this first)

Split each baked character mesh into rigid parts so the engine can pose them like a puppet. No skeletal animation in the engine; parts rotate around pivots.

### Parts

12–15 parts, grouped by dominant VRM bone:

```
hips
  torso            (spine, chest, upperChest)
    head           (neck, head, hair, eyes, hats)
    upperarm_L
      forearm_L
        hand_L
    upperarm_R
      forearm_R
        hand_R
  thigh_L
    shin_L
      foot_L
  thigh_R
    shin_R
    foot_R
```

Hair, garments, capes and props follow the dominant bone of the body under them (the generator already copies skin weights from the nearest body vertex — reuse that).

### Geometry

- Keep every vertex exactly where it is today. No re-posing, no re-centering, no new scale.
- Do **not** change UVs, normals, vertex colours, texture layers, the head-weight byte (`wind`) or the breath weight (`metal`). The current renderer must look identical when every part rotation is zero.
- Add overlapping geometry (a small cap or an extra ring of the parent's skin) where a joint will visibly tear: shoulders, elbows, hips, knees. Judge it in the preview. Clothing that already covers the joint probably needs none.
- The existing whole-character mesh stays as-is (used for distant LOD). Do not delete or rename it.

### Rig manifest

Write `app/src/main/assets/rig.json` from `build_assets.py` (add it to the writer; it is not a pak):

```json
{
  "mara": {
    "parts": [
      {"name": "hips", "parent": -1, "pivot": [0.0, 0.95, 0.0]},
      {"name": "torso", "parent": 0, "pivot": [0.0, 1.06, 0.0]}
    ],
    "vertexPart": [0, 0, 1, 1, 2, 1]
  }
}
```

- `parts[i].parent` is an index into `parts`, root is `-1`.
- `pivot` is in **final character space**: metres, after the height scale and foot re-centering in `_Out.finish()`, with the character standing at the origin, +Y up, facing −Z.
- `vertexPart` has one byte per vertex, in **exactly the order `Mesh.merged()` produces** for the mesh named `mara` in `meshes.pak` (i.e. concatenate the `mesh.parts` arrays in insertion order). Compute it after all geometry, including joint caps, is final.
- Compute pivots from the posed skeleton joint positions, scaled exactly like the vertices. If a joint is ambiguous, use the centroid of the boundary ring between the two parts.
- Only the full mesh needs `vertexPart`; the `_lod1` mesh is drawn static and does not need one.

### Preview (required)

Add `tools/assets/preview_rig.py` that loads a recipe + the rig, rotates the parts by hand into three poses — idle, walk, attack swing — and renders a PNG with three copies of the character. Draw joint pivots as small markers in one copy. This is how we judge tears and pivots. Use the same toon setup as `preview_characters.py`.

Test at least: `mara`, `tobin`, `rook` (one with a skirt/scarf, one guard, one cloaked).

### Acceptance

- `python3 tools/assets/build_assets.py --only mara` still succeeds and writes the preview packs.
- `preview_rig.py out.png` shows no visible gap at any joint in any pose (or the gap is hidden by clothing and you say so).
- With all rotations at zero, the preview is pixel-identical to `preview_characters.py` for the same character.
- `rig.json` exists and covers every character recipe.

---

## 2. First-person viewmodel (needed for combat visuals)

Two meshes in the normal pak, in the same toon style, named `vm_sword` and `vm_axe`.

- Covers both forearms, hands, and the weapon in a neutral two-handed or right-handed grip. One mesh per weapon is fine; duplicate the arms.
- Authored in **camera space**: origin at the eye, +X right, +Y up, −Z forward, metres. Put the hands roughly at `(±0.18, −0.25, −0.35)`; the weapon points forward and slightly up.
- Neutral/rest pose only. The engine swings the whole mesh and adds bob/sway.
- No outline? Use the same `outline=1` as characters; the engine draws the ink pass for it.
- Add a preview in `preview_rig.py` (or a new `preview_viewmodel.py`) from the camera's point of view.

**Acceptance:** both meshes load through `meshes.pak`, the preview looks like the character style, and the grip sits where the hands are.

---

## 3. One quadruped (only after 1 and 2)

A wolf/hound, same rig approach as the characters, named `wolf`, with these parts:

```
body (root)
  head
  tail
  legFL -> shinFL -> footFL     (and the same for FR, BL, BR)
```

Same manifest rules (`rig.json` gets a `wolf` entry). Keep it low-poly, same toon palette. Humans can reuse the existing character recipes with new outfits; a beast cannot.

**Acceptance:** same as task 1, with a run pose in the preview.

---

## Environment

**Do the builds on your VPS, not here.** This box is an aarch64 machine with numpy/scipy/Pillow/trimesh only; `etcpak`, `pymeshlab` and `moderngl` are missing, there is no Android SDK, and a full build here is slow. Clone the repo on your VPS, build there, and commit the packs back.

If you do want to run something small here:

```bash
cd /root/roleplay-cli/native
uv venv /tmp/ash-venv --system-site-packages
uv pip install --python /tmp/ash-venv/bin/python etcpak pymeshlab moderngl
```

`pymeshlab` is needed for `lod_mesh()` (character LODs) and Poly Haven decimation.

Run the pipeline with that interpreter (on whichever machine you build):

```bash
/tmp/ash-venv/bin/python tools/assets/build_assets.py --only mara
/tmp/ash-venv/bin/python tools/assets/build_assets.py            # full packs into app/src/main/assets
/tmp/ash-venv/bin/python tools/assets/preview_characters.py /tmp/chars.png
/tmp/ash-venv/bin/python tools/assets/preview_rig.py /tmp/rig.png
```

The full build downloads Poly Haven props — `tools/assets/.cache` currently holds only the VRM, so it needs network. `--only` writes to `tools/assets/.cache/preview` and never touches the app.

Headless engine check (optional; run it on the VPS after a full build, or here after copying the packs back):

```bash
cmake -S tools/headless -B /tmp/ashfall-build -DGLES_INCLUDE=/usr/include -DGL_LIB_DIR=/usr/lib/aarch64-linux-gnu
cmake --build /tmp/ashfall-build -j$(nproc)
ASH_ASSETS=app/src/main/assets ASH_SEED=1234 ASH_SHOTS="@village:0:80:0:0.05" \
  /tmp/ashfall-build/headless /tmp/shots 640 400
```

It writes `.ppm`. If the village still renders and `rig.json` is present, the packs are intact.

## Rules

- **Do not touch the engine** (`app/src/main/cpp`), Kotlin (`app/src/main/java`), or the existing art recipes' output. Additive changes only.
- Do not rename or delete existing meshes. `rig.json` is a new file.
- Do not "improve" the character meshes while you are in there. The current look is approved.
- Commit to a new branch `assets/rig`, one commit per task, messages saying what changed and why. Do not push or touch `main` / `open-world` — we will handle the remote.
- Report back with: what you changed, the preview PNGs, which joint caps you added, and anything you could not verify.

If you still have budget after tasks 1–3, the next queue is in `HANDOFF2.md` (cloth chains, weapons, enemy recipes).
