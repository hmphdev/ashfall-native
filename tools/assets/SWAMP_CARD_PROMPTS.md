# Swamp card art — Nano Banana prompts

Why these are image-gen and not procedural: a card sprite is drawn **once** and never repeats, so its
job is art. The tiling ground layers (`ground_mud`, `ground_forest`) must wrap seamlessly every 2.8 m
and stay procedural — an image-gen texture would show its edge as a chessboard, which is the exact bug
we just spent a session removing.

**Output spec for every prompt below:** 1024×1024, **transparent PNG** (Nano Banana does alpha
natively — ask for it). One clump per image, centred, filling ~85% of the frame height, flat cut base.

If the model refuses transparency, fall back to a **flat solid mid-magenta #FF00FF** background; the
proven key is `alpha = 1 - clip(min(R,B) - G, 0, 1)`.

---

## Shared style block (paste into every prompt)

> hand-painted 2D game sprite, anime cel-shaded, Studio Ghibli background-painting register
> (Mushoku Tensei / Princess Mononoke wetlands), flat graphic shapes with clean ink linework,
> two-tone cel shading only — one lit tone, one shadow tone, no gradients, no soft airbrush,
> no photographic texture, no 3D render, no drop shadow, no cast shadow on the ground,
> even neutral light from upper-left, cool teal-green shadow, warm ochre only as a small accent,
> dark teal-grey outlines of varying weight, opaque silhouette with no interior holes to the
> background, flat straight cut base at the bottom edge of the clump

Avoid the two failure modes we measured in the current procedural art:

- **mud-coloured** — the swamp art reads olive-brown because everything sits around hue 44°. Keep
  foliage in the green-teal range (hue 110–160°, not 60–90°) and let only *dead* material be amber.
- **dot lattice** — do not scatter many small identical highlights; they mip into a visible grid.

---

## 1. Reed clump with cattails  → replaces `anime_reed`

> [style block]
> A single clump of wetland **reeds**, about 1.6 m tall. Long narrow blade-leaves rising and
> fanning outward from a tight base, painted in 3–4 distinct greens ranging from a dark blue-green
> at the root to a pale yellow-green at the tips. Among the blades, **3–5 brown cattail seed heads**
> on straight stalks — cylindrical, slightly fuzzy, warm rust-brown, each with a small pale
> highlight down one side. Leaves overlap with clean dark ink edges where one crosses another.
> Nothing else in the frame. Transparent background.

---

## 2. Cattail spike (short) — optional variant

> [style block]
> A short clump of **cattails only**, 0.9 m tall: 4 slim vertical stalks with dense rust-brown
> sausage-shaped seed heads, plus 6–8 thin arching narrow leaves at the base. Ink-lined, two-tone.
> Transparent background.

---

## 3. Wet fern  → replaces `anime_fern`

> [style block]
> A single **fern** clump, 0.7 m tall, viewed from slightly above. Fronds radiate out from a central
> crown and arch down at the tips, each frond a row of paired leaflets that get smaller toward the
> tip. Deep blue-green in the shaded interior, brighter yellow-green on the upper-lit fronds.
> A few fronds curled and browning at the edges — this is a wet, decaying place. Clean ink outline.
> Transparent background.

---

## 4. Willow frond curtain  → replaces `anime_willow` foliage

> [style block]
> A hanging **curtain of weeping-willow foliage**, wider than tall, meant to hang from a branch.
> Many long thin pendant strands falling downward, each strand a line of small narrow pale-green
> leaves, thinning and lightening toward the tips. Denser and darker blue-green at the top edge
> where it attaches, airy and pale at the bottom. Ink-lined, two-tone.
> The **top edge** is a solid mass; the **bottom edge** is ragged and open.
> Transparent background.

---

## 5. Mossy dead-tree snag  → replaces `deadtree_*`

> [style block]
> A single **dead standing tree**, bare and broken, 4 m tall. Grey-brown bark split into long
> vertical plates, a snapped trunk with a jagged top, 3–4 bare branches at irregular angles.
> **Thick moss** growing up the shaded side in soft blue-green patches, and a few small bracket
> fungi in dull amber. Trunk near-black in the shadow side, mid grey-brown in the light.
> Solid trunk silhouette, no leaves. Transparent background.

---

## 6. Lily pad cluster  → replaces `lily_*`

> [style block]
> A **lily pad cluster** seen from directly **above**, flat on the water. 5–7 round pale-green pads
> of slightly different sizes, each with the classic V-shaped notch cut to the centre, overlapping.
> Two or three pads carry a single small white star-shaped flower. Faint darker green veining.
> Slight blue-green rim where each pad meets the water. Transparent background, no water drawn.

---

## 7. Bush / undergrowth blob  → replaces `bush_*`

> [style block]
> A low **swamp undergrowth bush**, 0.8 m tall and about as wide. A rounded but irregular mass of
> broad leaves in clumps, not a single solid ball — you can see gaps and depth between leaf clusters.
> Dark teal-green interior, brighter yellow-green on top. A few leaves yellowed.
> Flat cut base. Transparent background.

---

## Notes for the pipeline

- One clump per PNG is deliberate. The world texture array is a fixed 512 px per layer, so a single
  clump gets a whole slice (4× the texels of packing four into a 2×2 sheet). `grass_painted.py`
  already does exactly this for the grass and can be copied per family.
- v0 = tips, v1 = base — matches `anime_grass`, so the existing card mesh code works unchanged.
- Keep the **flat cut base**: `SINK = 0.14` buries the bottom 14 cm so the straight edge reads as
  root, not as a cut.
