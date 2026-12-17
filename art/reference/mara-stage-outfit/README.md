# Mara · fitted stage outfit

This is the modern stage preview, not the medieval costume. See [Mara as an Ashfall rider](../mara-medieval-rider/README.md) for the later pass.

Baseline: `878ca11`, the same Onizaki-based Mara in her previous sweater, scarf and long skirt. The [brief](brief.txt) uses the supplied Cissia reference; no reference pixels are stored in the repository.

The bodysuit and shorts use Mara’s fitted body surface, with the material boundaries cut across triangles at the neckline and hems. Her stockings start below the shorts. The cropped bolero, notched facings, detached ivory sleeves, cuffs, short ruffles, garter clips and platform boots are separate modeled pieces. The old clothes aren't underneath. Narrowing the waist and widening the high hips and thighs does not move the joints.

The copper fringe and lateral pony use broad, flat ribbon faces over a continuous back section. A painted band spans the crown; native gloss responds to the camera. This is an approximation, not a new anisotropic hair shader.

## Reading the comparisons

- `outfit-before-after.jpg`: front, three-quarter and back with matching cameras and light.
- `outfit-in-motion.jpg`: stock plains lighting, bent arms and a posed step. The poses exercise clothing clearance; they are not a full gameplay test.
- `hair-before-after.jpg`: front daylight, stock backlight and the rear of the hairstyle.

`tools/assets/wardrobe/stage_review.py` composes the sheets from the private native captures. Private CI rebuilds `mara_stage.npz` in background Blender and checks the packed head, material slots and core rig controls. Mara's genuinely changed hair/fabric swatches share `mara_t8`; her face remains on `mara_t9`.
