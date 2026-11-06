# Grass that reads as BOTW / Tsushima

## Intent

The current grass reads as bushes: each instance is 3–4 wide crossed cards with 12–22 fat
painted blades (`tools/assets/stylized_vegetation.py:826`), so one big fan covers a lot of
ground and the field looks like clumps sitting on a green surface. The target is thin,
dense, real-looking grass with visible wind waves, the way BOTW and Tsushima read — within
a Snapdragon 665 / Adreno 610 budget (fill-rate bound, ~300k tris/frame, most of the frame
already lighting/terrain).

## Goals

- Thin blades; dense near the player, no obvious thinning ring at a few metres.
- Per biome: plains green/light green, knee-to-chest; forest very dense, chest-high with
  occasional eye-level stands; jungle/savanna similar; desert none; snowy mountains keep
  grass with white tips showing through.
- One coherent wind field through grass, leaves, ferns, reeds — visible waves rolling across
  the field, not per-clump wiggle.
- Grass physically parts around the player (not a fade).
- Backlit/glowing tips when facing the sun, plus cheap fake god rays (no real volumetrics).
- Ground beyond the real blades already reads as grass, so the LOD handover is invisible.

## Non-goals

- Matching BOTW's raw blade count. We fake density and let the ground carry distance.
- Real volumetric light shafts, grass collision, new gameplay systems.

## Constraints

- GPU fill rate is the limiter; CPU and memory still get optimised, just not at the cost of
  pixels.
- Grass must not be alpha-tested when solid geometry can do the job: no A2C, no discard, no
  layered transparency for the near field.
- Existing chunk streaming and LOD pipeline should be reused where possible.

## Approaches considered

1. **Thin alpha cards, denser.** Cheap memory, painted detail, but layered alpha test/A2C is
   exactly what this GPU is bad at. Rejected as the primary near-field representation.
2. **GPU instancing.** Saves CPU/memory only; does not reduce pixels. Rejected for now.
3. **Solid thin-blade geometry, drawn opaque.** No discard, no A2C, HSR-friendly, thin
   silhouette. Costs vertices/memory — acceptable if density is graded and the near ring is
   bounded. **Chosen for the near field.**

Cards/ground remain for the far field; they must match in colour and height.

## Chosen design (first pass)

- New `grass_*` pack meshes: tufts of thin solid blades with a root→tip vertex-colour
  gradient, wind weight rising to the tip, using the existing white `flat` layer (no extra
  texture, no alpha).
- New opaque grass batch in `World`/`Renderer`, drawn two-sided, no alpha test, in the lit
  opaque path so it is not touched by the cutout prepass/A2C.
- Vertex-shader wind field in world space: a few travelling waves plus gust fronts, driving
  every mesh with a wind weight; one field, so everything moves together.
- Player parting from `uCam` (camera is the player): push and bend blades away inside a small
  radius.
- Existing foliage backlight term is driven by the wind weight, so blade tips glow when the
  sun is behind them.
- Per-biome density/height/colour in `biome.cpp`; a snow-tinted grass variant for snowy
  mountains; no grass in the desert.
- Existing crossed-card art is repainted to thin blades for the mid/far field; ground layer
  colours matched to the blade palette.

## Open

- If per-chunk solid density is not enough, add a small near-field grass ring (rebuild around
  the player, bounded memory) — measured before building it.
- Fake god rays: technique to be chosen from the BOTW research, must stay a handful of
  additive quads.

## Budget

Grass ≤ ~100k triangles and ≤ ~6 MB/chunk in the worst near view; re-measure on device.
