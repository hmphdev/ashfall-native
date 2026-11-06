# Handoff 4: combat viewmodels, LODs, living-world kit

**Read `HANDOFF.md`, `HANDOFF2.md` and `HANDOFF3.md` first.** Branch from `assets/catfolk` (it has
rig2 + catfolk). Asset work only: `tools/assets/**`, `rig.json`, the packs, previews. No engine/Kotlin
changes, revert nothing.

The packs are Git LFS now (`app/src/main/assets/*.pak` in `.gitattributes`): run `git lfs install`
before committing, or the push is rejected for size. Keep `textures.pak` growth under ~15 MiB this
round — reuse existing layers, new prop textures at 256 px.

Note: `catfolk.py` already has bushier, ruffled tails; that change is in the source but not in the
committed packs yet. The next full `build_assets.py` ships it, so do not revert it.

Priority if quota is tight: **A, then B, then D, then C, then E.**

## A. First-person viewmodels (weapons)

`viewmodel.py` only has `vm_sword` and `vm_axe`. Add:

- `vm_spear`, `vm_club`, `vm_bow`.
- `vm_bow`: drawn string + nocked arrow in the left hand, with the arrow separable enough that the
  engine can hide it on loose.
- `wpn_arrow` and `wpn_quiver` world meshes (arrow straight, fletching readable at 10 m).

Same contract as the existing two: camera at origin looking down -Z, hands at ±0.18 / -0.25 / -0.35,
weapon along `_weapon_frame`. `preview_viewmodel.py` gets the new columns.

## B. Shields and weapon silhouettes

- `wpn_shield_round` (~0.6 m) and `wpn_shield_kite` (~0.9 m tall): boss on the front, grip/straps on
  the back, owner colours from the existing layers. Attaches to the left hand.
- Art pass on `wpn_sword` / `wpn_axe` / `wpn_club` (now thin / flat / shapeless): thicker blade with a
  fuller, axe with cheek and beard, club with knots. They must read at 20 m.
- `preview_weapons.py`: add the shields and a left-hand shield pose.

## C. Character LOD2 (LOD1 already ships)

Every character already has `_lod1` at 29–35% of full tris (the engine draws it beyond 8 m), so do not
redo LOD1. The gap is the far crowd version, for towns where 20+ people are on screen:

- Add `<name>_lod2` <= 12% of full tris. Same part names, parents, pivots and layer names as the full
  mesh; keep the silhouette. LOD2 may collapse cloth chains to 2 bones and drop hidden detail.
- Covers the 30 cast meshes (including catfolk and the bandit/soldier/cultist models). Not the wolf or
  viewmodels.
- `rig.json`: `<name>_lod2` mirrors the full entry's parts.
- `preview_rig.py`: a row of full / lod1 / lod2 at 45 m.
- Any new character must still ship a `_lod1`; the engine roster only spawns models that have one.

## D. Living-world kit (props)

New `tools/assets/props.py`, same toon language, existing layers where possible. One mesh per prop,
<= 1.5k tris, named `prop_*`, no rig entry:

- interiors: table, bench, chair, bed, shelf, chest, barrel, crate, sack, cauldron, candle, lantern,
  forge, anvil
- market/economy: stall, cart, signpost, coin pile, produce basket, well
- outdoors: fence, banner, torch bracket

`preview_props.py`: a labelled lineup, size in metres.

## E. Wildlife (if there is room)

Deer, boar, rabbit, crow: 8–12 rig parts each in `rig.json` (`body`, `head`, legs, `tail`), low tris,
one idle/graze pose in the preview. The wolf is the style reference.

## Not now

- Animation clips: the engine does not consume `rig.json` yet, so I will define the clip schema first.
  Poses in previews are fine.
- No new characters this round. 26 is enough until LODs land.

## Acceptance

- `python3 tools/verify_rig.py` passes on the rebuilt packs; previews render.
- Existing recipes and full meshes unchanged apart from the added `_lod*` entries.
- Report per-mesh tris (full / lod1 / lod2) and total pack growth in the commit message.
