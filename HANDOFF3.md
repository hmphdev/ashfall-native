# Handoff 3: catfolk

**Read `HANDOFF.md` and `HANDOFF2.md` first.** Do this after A (cloth) and B (weapons/enemies) are pushed — those are not in our repo yet, only the first rig batch is. Keep the same rules: asset work only, no engine/Kotlin changes, revert nothing.

Four new recipes in `anime.py`, plus a small procedural ear/tail builder. `iris="slit"` already exists (see `sael`) — use it. Everything else is the normal recipe system; they should look like the existing cast, not a new species.

## Recipes

| name | look |
|---|---|
| `mika` | catgirl, cream/orange tabby ears + tail, amber slit eyes, warm, playful |
| `ren` | catboy, charcoal ears + tail, teal slit eyes, quiet |
| `yuki` | catgirl, white/silver, pale blue slit eyes, cold-weather clothes |
| `sora` | catboy, brown/tabby, green slit eyes, traveller |

Two is enough to ship; the other two are for variety. Give each a distinct silhouette at 20 m (hair shape, coat, colours), like the existing cast.

## Ears

- Two procedural ears seated on the skull, about 9–12 cm tall: a rounded triangle, slightly cupped, with a darker inner-ear face.
- Outer face uses the hair/fur layer with the recipe's fur colour; inner ear a warmer/darker tone. Add a `fur` colour field to the recipe (default: the hair colour).
- Angle them outward 20–35° and slightly forward. Sample the head surface so the base sits flush; no floating, no gap.
- Make them separate rig parts, `ear_L` and `ear_R`, parented to `head`, with pivots at the base. That leaves room for a future twitch without re-rigging.
- If the hairstyle covers the ear roots, part the hair around them; do not let hair clip through the ears.

## Tail

- 3–4 segments from the lower back, curving up and back; tapered `tube()` (already in `anime.py`), with a tuft at the tip.
- Rig parts: `tail_0` (parent `hips`) → `tail_1` → `tail_2` → `tail_3`, pivots at the joints, `"swing": 0.8` in `rig.json`. Same chain contract as the cloth in `HANDOFF2.md`.
- Rest pose gently curved, clear of the skirt/cloak so the first swing doesn't start inside geometry.
- Fur colour from the recipe; darker tip.

## Face

- `iris="slit"` on all four.
- No fangs or muzzle geometry — the mouth is painted and the existing blendshapes don't support it. Keep the human face, cat eyes/ears/tail only.
- Normal blush/freckles/recipe face options are fine.

## Rig and preview

- Extend `rig.json` with `ear_L`, `ear_R` and the tail chain; assign every new vertex a part id in the same pak order.
- `preview_rig.py`: add a pose that swings the tail and turns the head, so ear seating and tail tearing are visible.
- `preview_characters.py`: add the four to the lineup.

## Acceptance

- `python3 tools/verify_rig.py` passes on the rebuilt assets.
- Ears sit flush at rest and in the head-turn pose; no hair clipping through the outer face.
- Tail swings without tearing at the base and doesn't start inside the skirt/cloak.
- The packs rebuild; no changes to existing recipes.

Do not wire them into towns — I'll add them to the cast/spawns on the engine side.
