# Ashfall style guide: how the characters are made, and how to make anything else match

This guide is written so you can follow it step by step, even with little context. Every step says what to do,
what to run and what to look for. The traps section at the end lists the mistakes that were actually made while
building this. Read it before you change anything.

---

## 1. Why the characters look good (the four rules)

Our first character attempt used a realistic human mesh with photo-style textures. It looked "forced" and uncanny.
The anime characters work because of four rules. Every asset in the game must follow them.

1. **Stylize, don't simulate.** Realism is the hardest style to get right and the easiest to get uncanny. Anime
   shapes are simple, so small errors don't show. A face is a few 2D shapes (eyes, brows, mouth) painted on a smooth
   head, not a sculpted, pore-level model.
2. **Shape and colour do the work, not texture detail.** Flat colour areas, a soft painted gradient, a few
   deliberate details. No photographic grain, no noise. If a texture looks like a photo, it is wrong.
3. **Lighting is cel-shaded.** The engine gives every surface:
   - a hard light/shadow edge (the terminator);
   - cool, slightly violet shadows;
   - a rim light on the sun side.

   So textures must not paint their own strong lighting. Paint the colour of the thing, plus a little soft
   ambient occlusion in creases, and that's all.
4. **Ink outlines separate shapes.** Characters, buildings and props get a dark outline (an "inverted hull", see
   section 5). Thin, flat things (eye decals, grass cards, terrain) never do.

Character setup:

- **Shared rigs, recipe-specific bases.** Use `female(...)` for the [Onizaki head and body](../../art/reference/mara-female-base/README.md) on the Twist skeleton. The [female cast](../../art/reference/onizaki-cast/README.md) shares the rider portrait fit, not Mara’s hair, clothing or palette. Male characters use `dict(base="seed", ...)`. First-person arms still use Twist directly.
- **Female portraits.** `onizaki.portrait_texture` paints the recipe’s iris style, brows and cheek marks into the face strip of `<name>_t9`. The lower strip is body skin. `onizaki/rider_portrait.py` shapes and lights the face; its expression fields move the eyelids, irises and lashes together.

---

## 2. Making a new character (the common task)

Start at `RECIPES` in `tools/assets/anime.py`. The atelier studies (Mara, Hobb and Rook) use [design sheets](../../art/reference/character-atelier/README.md) and fitted components from [`wardrobe/`](wardrobe/README.md). Keep the front/body, three-quarter and portrait references together. Judge the packed result against the old pack under the same native cameras, not against Blender's viewport. See the [native portrait and body comparison](../../art/reference/character-atelier/comparison-native.jpg) and [eight-angle turnarounds](../../art/reference/character-atelier/turnaround-native.jpg).

- `jaw` and `lid_plane` shape the face in bind space, including the eye overlays. Smooth normals against the head proxy, not across disconnected eyelash geometry.
- `waist_lift` raises the waist in metres while fixing feet and shoulders; the same mapping applies to cloth and rig pivots. Use it sparingly (0.022–0.039 in the three studies).
- For Mara's [feathered bangs and side pony](../../art/reference/mara-feathered-pony/README.md), the Blender lofts define the silhouette; `wardrobe/strand_paint.py` adds fine fibres, roughness and shallow normals inside each lock. U runs across the lock; V runs root to tip. Map narrower locks to fewer strokes and reduce their ink width. The original portrait shared the hair swatch and iris on `mara_t8`; retain that layer for the hairstyle. The Onizaki head and body now share `mara_t9`, with a filtering gutter between their UV strips.
- Mara’s [medieval rider wardrobe](../../art/reference/mara-medieval-rider/README.md) uses the same base and rig as her [stage costume study](../../art/reference/mara-stage-outfit/README.md). Her linen underlayer, full hose and outer wool grain share `mara_t8` with the ribbon hairstyle. Seat the bodice and lacing with the same displacement field; leave gores and sleeves off the skin. The face’s orbit, nose and cheek fit belongs in `onizaki/rider_portrait.py`, not in the shared VRM or a runtime shader.
- `wardrobe` names a set of Blender-baked lofts for the matching VRM base. Reuse its hair and white layers. Roughness has its own packed byte; do **not** use the vertex alpha for metallic on actors, since that is a rig weight.
- To test a character-only change without dropping the separately merged world props: `python3 tools/assets/build_assets.py --characters out`. Check with `python3 tools/verify_rig.py --assets out` and `python3 tools/assets/check_character_packs.py app/src/main/assets out` **before** installing `rig.json` and the two packs together. `--names mara hobb rook` is a quicker exact-name subset. The ordinary full-library build uses the same budgeted character path.

### Step 1: copy the closest existing recipe

| You want | Copy |
|---|---|
| an innkeeper with a long skirt | `odile` |
| a cheerful kid or young villager | `pip` |
| a grim fighter, bloodied, cloak | `rook` |
| an exotic traveller, unusual eyes | `sael` |

Give it a new lowercase name, for example `"bram"`. The name becomes the mesh name in the game.

### Step 2: change the fields (all optional unless marked *required*)

| Field | Type | Meaning | Good range / example |
|---|---|---|---|
| `skin` *required* | hex colour | skin tone | `"#f1cdb5"` (fair) … `"#9b6a4e"` (dark) |
| `eyes` *required* | (hex, hex) | iris top colour, iris bottom colour | `("#7b8a5a", "#3d4a2a")`: bottom darker |
| `brow` *required* | hex | eyebrow colour (usually = hair, a bit darker) | |
| `hair` *required* | hex | hair colour | grey `#c9c4bf`, ginger `#e3874f`, black `#232029` |
| `top`, `bottom`, `shoes` *required* | hex | shirt, shorts and shoes colours | muted, not neon |
| `iris` | `"round"`, `"slit"`, `"none"` | pupil style (`slit` = cat or demon, `none` = blank, hollow) | |
| `morph` | dict name → 0..1 | expression cues (translated for Onizaki, not one-to-one blendshapes) | `{"Fcl_ALL_Joy": 0.85}` |
| `face` | dict | `blush` 0..1, `freckles` bool, `scar` bool, `blood` 0..1, `paint` hex (stripes under the eyes), `seed` int | |
| `hair_cut` | metres | hair stops this far below the head pivot; smaller = shorter | 0.10 short, 0.16 shoulder; leave out for very long |
| `hair_back` | bool | `False` hides the long back hair (use with buns, ponytails, short cuts) | |
| `ponytail` | metres | adds a ponytail of this length | 0.3 to 0.5 |
| `tie` | hex | hair-tie colour for the ponytail | |
| `bun` | bool | adds a bun at the back of the head | |
| `skirt` | (hem_y, width, hex) | long skirt from the hips; `hem_y` metres above the ground, width at the hem | `(0.06, 0.30, "#6b5640")` |
| `scarf` | hex | knitted scarf around the neck | |
| `cloak` | (hex, hem_y) | open cloak from the shoulders | `("#3b2f2a", 0.55)` |
| `blood` | 0..1 | blood on the clothes and legs (use `face.blood` for the face) | 1.0 = fresh fight |
| `height` | scale | 0.93 short … 1.04 tall | stay within 0.9 to 1.08 |
| `head` | scale | bigger = younger or cuter, smaller = older or more mature | 0.94 to 1.07 |
| `arm_down`, `elbow`, `lean`, `tilt`, `turn` | degrees | pose tweaks | small numbers (≤15) |

Onizaki expression cues: `Fcl_ALL_Joy`, `Fcl_BRW_` (Angry, Sorrow, Joy), `Fcl_EYE_` (Natural, Angry, Fun, Joy_R for a wink) and `Fcl_MTH_` (Fun, Angry). Use an empty expression for neutral. Mara's copper portrait keeps its authored expression.

### Step 3: make them a *different person*, not a recolour

Change at least **four** of these, or players will read the new character as a palette swap:

- silhouette: hair cut, ponytail, bun, skirt or cloak;
- head size and height;
- eye colour and iris style;
- expression;
- face marks: freckles, scar, paint, blush;
- outfit colours;
- damage.

Strong contrast between neighbours helps. Next to a dark-haired fighter, put a light-haired villager.

### Fitting a garment

Cut an outer layer against the **posed, dressed** character, not an ellipse around a bone. `WornSurface` in `garment_fit.py` samples the drawn skin and base clothes, excluding hair, hands and deleted faces. In `anime.py`, the skirt follows that contour for its waistband, the scarf starts at the collar fold, and each tabard panel continues over the shoulders. Keep a few millimetres of ease at contact points. Below the hips, use the authored flare rather than following individual legs. Put cloth-chain pivots on the finished garment and keep attached edges on the supporting rig part.

Run `python3 tools/assets/test_garment_fit.py` for contact and attachment checks. Compare both a three-quarter view and a profile: a front view alone can hide a waist gap or a tie floating in front of the shirt. See the [before/after fit sheet](../../art/reference/character-fit/before-after.jpg). For a cast-only bake, use `tools/assets/bake_npc_pack.py` to stage and verify the mesh/rig pair without replacing textures, unrelated meshes or authored catfolk tail LODs.

### Step 4: preview, and look at the images

```bash
python3 tools/assets/preview_characters.py /tmp/check.png
```

This writes `/tmp/check.png` (the full lineup), `/tmp/check_back.png` (from behind) and `/tmp/check_faces.png`
(close-ups). **Open all three and look.** Check:

- [ ] the face reads clearly at the close-up size (eyes, brows, mouth);
- [ ] nothing pokes through the clothes (skin through the shirt, hair through the scarf);
- [ ] the ponytail or bun is visible from behind, and is not inside the head;
- [ ] the colours look like one palette (nothing neon, nothing near pure white or pure black on big areas);
- [ ] the character looks different from everyone else in the lineup.

### Step 5: put them in the world

In `app/src/main/cpp/engine/biome.cpp`, inside the biome's layout function (`villageLayout` or `wastesLayout`):

```cpp
w.addCharacter(c, "bram", 2.0f, 7.5f, 1.2f);  // name, x, z, facing (radians, 0 = looking towards +z)
```

Pick a spot that is off the path and away from walls; anything within about 0.35 m of the spot becomes a
collider. Then rebuild:

```bash
python3 tools/assets/build_assets.py
```

and render the headless shots (see the main README) to check the character in context.

---

## 3. Making other things match (props, buildings, plants, skies)

The same four rules, applied to whatever you're making. Work through these in order.

### A. Decide the source

| Situation | Do this |
|---|---|
| a free model exists with the right **shape** (Poly Haven etc.) | import it through `models.py` (it decimates to a triangle budget, keeping UVs), then **restyle its textures** (step B) |
| the shape is simple (crates, walls, fences, planks) | build it from primitives in C++ (`world.cpp` has boxes, cylinders and beams) with a painted surface layer |
| it's a plant | build it from cards and tubes in the vegetation module (a few big clump cards beat many small ones) |
| it's a person | write a character recipe (section 2); never import a different human model |

### B. Restyle textures from photos to painted

Photo textures must go through the stylizer before the game uses them:

1. **Simplify:** an edge-preserving smoothing filter (Kuwahara, `textures.kuwahara`, or the props stylizer).
   This removes grain but keeps big shapes (planks, stones, iron bands).
2. **Reduce the values:** squeeze the brightness into a few soft steps. Big flat areas are the goal.
3. **Clean the palette:** pull colours towards the scene palette (warm dusk for the village, ash, red and orange
   for the wastes), raise mid saturation a little, and remove speckles.
4. **Weaken the normal map** to about 35 to 55 %. Cel lighting exaggerates bumps.
5. **Mostly matte:** roughness (alpha) at 0.75 or more, except real metal or glass.

Then **look** at a before/after sheet. If you can still tell it was a photo, push harder.

### C. Painting a surface from scratch

When nothing suitable exists, paint it in numpy:

1. **Fill the base colour.**
2. **Add 2 to 4 large soft tone patches** (blurred noise at a low frequency, ±8 % brightness).
3. **Add the defining shapes:** rows of shingles, planks, stones with mortar. Give each shape a light top edge
   and a dark bottom edge.
4. **Add a few accents:** cracks, stains, moss, clover dots. A few, not hundreds.
5. **Build a height field from the same shapes** and derive a gentle normal map from it.
6. **Make it tile.** Draw on a wrapping canvas, then view it tiled 3×3 and look for seams.

### D. Engine conventions (breaking these causes the bugs in section 4)

- Texture layers are 512 px. Albedo is sRGB. **Alpha means roughness** on opaque layers and **coverage** on
  cutout layers (foliage).
- Normal maps: +x along U, **+y along V where V goes down the image**. Poly Haven's `nor_gl` needs its green
  channel flipped (`normal_from_map` does this).
- Mesh vertex fields:
  - `color`: sRGB, multiplies the texture.
  - `wind`: 0 at roots and trunks, up to 1 at tips. It also switches on foliage lighting.
  - `outline`: 0..1 ink width.
  - `rough` and `emis` set per mesh part.
- Outlines are drawn by growing the mesh along its normals and drawing only its **back faces**. They need closed,
  consistently wound meshes, so set `outline=0` for open or flat things (cards, decals, glass panes, terrain).
- Cel lighting in the shader already flattens the lit side. Don't brighten textures to compensate, and don't
  darken shadows in the texture.
- Budgets for Adreno 610: a tree about 650 tris, a prop 600 to 2,400, a grass clump 6 to 24 (they are scattered
  thousands of times), a character about 35 k. Textures: share layers whenever colour can come from vertex
  colour instead.

### E. Always verify by looking

After any change, render and **open the images**:

- characters: `preview_characters.py`;
- environment and biomes: the headless renderer (`tools/headless`, see the README). It renders fixed camera shots
  of both biomes.

Compare the new thing next to a character. If it looks like it belongs to a different game, it fails rule 1 or 2.

---

## 4. Traps (all of these actually happened)

| Symptom | Cause | Fix |
|---|---|---|
| Characters look uncanny or "forced" | realistic mesh and photo skin | use the anime base and recipes; never photo textures on people |
| A whole skirt, scarf or cloak renders **black** in the game (but fine in the preview) | its triangles were wound inside-out, so the outline pass (which draws back faces) covered it with ink | wind every triangle to face along its normals (`emit` in `anime.py` does this; copy that code for any generated mesh) |
| Every character's cloth had the **same colour** | a shared texture layer was saved with the first character's colour baked in | shared layers must be neutral (white or grey); colour comes from vertex colour |
| Shared colour applied **twice** (too dark) | a tinted image *and* a vertex colour | tint in exactly one place |
| Shirt tears open at the shoulders when the arms go down | clothes followed different bones than the skin under them | copy each clothing vertex's skin weights from the nearest body vertex (done in `Generator.__init__`) |
| Holes or "goggles" around the eyes | skin was selected by bone weight, and eyelids are weighted to tiny face bones | select regions by **position** (inside the head box), not by weight |
| Hair, ponytail or bun invisible | placed inside the head or hair volume | anchor to the hair surface (`hair_P` extremes) and check the back view |
| Faces washed-out white | cel ramp gave grazing light full intensity, and the character stood next to a lantern | the cel term in the shader keeps roughly the energy of normal lighting; keep characters out of point-light hot spots |
| A skirt cut away the **hands** | hidden-surface culling by height also matched the arms hanging beside it | limit hidden-body culling to inside the hip radius |
| `--only` build overwrote the game's packs with a partial set | partial builds wrote to the app folder | partial builds go to `tools/assets/.cache/preview` |
| Native build failed with "no input files" after deleting a `.cpp` | CMake's file glob is only evaluated at configure time | use `CONFIGURE_DEPENDS` in `file(GLOB ...)` (already done) |
| A mesh was 65 k triangles after "decimation" | scanned meshes split vertices on every UV seam, and those boundaries blocked collapses | weld by position and keep UVs per face corner before decimating (`models._decimate`) |
| World build took 10 s | `reserve()` to the exact size on every append made building quadratic | never call `reserve` with the exact new size in a loop |

---

## 5. Glossary

- **Cel shading / toon shading:** lighting with a hard edge between lit and shadow instead of a smooth falloff.
- **Inverted-hull outline:** draw the mesh again, slightly inflated along its normals, showing only the back
  faces, in a dark colour. You see a dark rim around the silhouette.
- **Blendshape / morph target:** a stored offset of the face vertices (smile, frown). Mixing them gives
  expressions.
- **Recipe:** a short dictionary that describes one character, so generating a new person needs no modelling.
- **Layer:** one 512×512 image in the engine's texture array (colour plus roughness or coverage, and a normal map).
- **Kuwahara filter:** a smoothing filter that keeps edges sharp. It makes photos look painted.
