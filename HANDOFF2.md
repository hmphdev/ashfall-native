# Handoff 2: cloth, weapons, enemy recipes

**Read `HANDOFF.md` first.** This is the next queue: do it only after task 1 (the rig) builds and is committed. If you are mid-rig, finish that first — these extend the same `rig.json`, they do not replace it.

Same rules: asset work only, no engine/Kotlin changes, no edits to existing geometry or names, commit separately, do not push `main` or `open-world`.

---

## A. Cloth chains and one soft part (extends the rig)

The engine already gets rigid parts from `HANDOFF.md`. These add secondary motion without any new format: a chain is just parts parented in a line, and the engine springs each one around its pivot.

### Skirts

For every recipe that has a skirt (`mara`, `odile`, `ysolde`, `lyra`, and any other recipe with a skirt), split the skirt into **6–8 overlapping vertical strips**, each with **2 rigid segments**:

```
hips
  cloth_skirt_0_a  ->  cloth_skirt_0_b
  cloth_skirt_1_a  ->  cloth_skirt_1_b
  ...
```

- `_a` is the upper band, `_b` the lower. `_b`'s parent is `_a`; `_a`'s parent is `hips`.
- Neighbouring strips overlap by ~2 cm at the sides so a gap never opens when they fan out.
- Keep the vertices in character space like every other part, pivots at the band boundary.
- Do not add strips for characters without skirts.

### Scarf / coat tails / ponytail

- Scarf: 3–4 segments along its length, parented to the neck or upper torso: `cloth_scarf_0..3`.
- Coat tails: 2–3 segments each, parented to the hips/torso.
- Long ponytails: 3 segments, parented to the head: `cloth_hair_0..2`.
- Short hair and hoods stay ordinary parts.

### Soft chest (optional)

- A separate `soft_chest` part over the chest, parented to the torso, marked `"soft": true`.
- It can only rotate a little around its pivot; a rigid part cannot deform. Keep the amplitude small and the pivot low so the clothing hides the seam. If it tears, drop it and say so — cloth matters more.

### Manifest

Same `rig.json` schema. Add these optional per-part fields:

```json
{"name": "cloth_skirt_0_a", "parent": 0, "pivot": [0.0, 0.92, 0.0], "swing": 0.9}
```

- `swing` is 0..1: how freely the engine should let it follow the body (skirt 0.7–0.9, scarf 1.0, coat 0.6, hair 0.8). Optional; default 0.7.
- `"soft": true` on the jiggle part.

### Preview

Extend `preview_rig.py`: add a "run" pose (legs apart, torso lean) and a "turn" pose, both from the front and the side, so cloth swing and gaps are visible. Mark pivots on one copy.

### Acceptance

- Zero rotations still renders identically to the current character.
- Running pose: no skirt strip separates from its neighbour or from the waist.
- `rig.json` still passes `tools/verify_rig.py` (it checks parents, pivots and vertex ids).
- Report which recipes got cloth and which didn't.

---

## B. Weapons and enemy recipes

### Weapon meshes

Add to `meshes.pak`, same toon style, named:

```
wpn_sword   wpn_axe   wpn_spear   wpn_club
```

- Origin at the **grip** (where the hand closes), +Y towards the tip, +Z out of the palm, metres.
- Sword ~0.9 m, axe ~0.8 m, spear ~1.9 m, club ~0.7 m.
- One handed; they will be attached to a hand part by the engine.
- Low poly: 300–800 triangles each is plenty.
- Optional: `wpn_bow` with the origin at the grip and the bow in the XY plane.

### Enemy recipes

Using the existing recipe system in `anime.py`, add:

| name | look |
|---|---|
| `bandit_1` … `bandit_4` | ragged leather, hood or mask, scars, dirty, varied builds |
| `soldier_1`, `soldier_2` | two factions: steel/gold tabard, dark red/black tabard, disciplined |
| `cultist_1` | ash-stained robes, ember-red accents, pale |

- Same body, same material layers, same tri budget as the current cast.
- Distinct silhouettes at 20 m: different hoods, coats, colours. Faces matter less than shape.
- Add them to the preview lineup.

### Acceptance

- All weapons and recipes load through `meshes.pak`.
- `preview_characters.py` shows the new lineup; each new character is visibly different from the existing cast at a glance.
- No changes to existing recipes.

---

## C. Sky variety (only if A and B are done)

The clouds repeat: the same puffy silhouette appears several times in every sky. In `stylized_sky.py`, vary the cumulus compositions — different puff counts, wider `squash` range (0.45–0.95), 2–3 satellite puffs per cloud with independent seeds, and more high cirrus. Do not change the palettes or the sun directions. Rebuild the nine skies and include before/after previews.

This is cosmetic; skip it if the budget is tight.

---

## Report

Commit each task separately on `assets/rig2` (or continue `assets/rig` if task 1 is not merged yet). Report: what changed, the preview PNGs, which characters have cloth, which enemies exist, and anything you could not verify.
