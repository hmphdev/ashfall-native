# Mara · female base fit

Mara, and no other actor, now uses the head and body from [David Onizaki’s female base](../../../tools/assets/onizaki/ATTRIBUTION.md). Compare against `0b6024f` (same hair and scarf). The selected source figure has 3,824 head and 6,856 body triangles, excluding the Blender outline and studio helpers; the three figures in the listing thumbnail were not imported as three stacked bodies. [Private Blender intake](https://github.com/hmphdev/ashfall-house-render/actions/runs/49983728939).

The source has no armature. Its body is fitted from A-pose to Mara’s bind pose and weighted to the existing bones. Twelve original source points join head and neck with identical positions and weights. The source’s eye-tightening and outer-lid shape keys fit the new eyes beneath the retained fringe. The original face and body artwork share Mara’s old skin layer. The wine irises are repainted beneath the source catchlights so the two sets of highlights do not overlap. Her hair, wardrobe and skeleton remain from the previous pass; the new skin replaces, rather than covers, the old skin. No physics, combat, or shader changes.

- `mara-female-base-portraits.jpg`: direct light, stock plains backlight, and three-quarter. Same camera and atmosphere within each pair.
- `mara-female-base-rig.jpg`: rest, a bent-arm pose using the native rig evaluator, and the opposite facial profile. The bent-arm view tests hands, cuffs and shoulders; it is not a full gameplay animation test.

Use `python tools/assets/onizaki/review.py shots out` on the private `private/mara-female-base` run’s capture bundle to reproduce the sheets. To include the local Cissia / old Mara / new Mara comparison, add `--reference '/sdcard/Download/images (2).jpeg'`. The supplied reference is not redistributed in this folder.

Checks cover the original triangle identities before clothing culling, all ten fingers under independent curls, both wrists and knees in bind and posed space, shirt coverage, and a gap-free neck ring under rotation. The existing soft-body regression also passes. The native gesture is an inspection pose; these tests do not constitute a full device playthrough.

### Native verification

[Matched native captures and pack checks](https://github.com/hmphdev/ashfall-house-render/actions/runs/49986560385). Mara: 28,416 / 10,008 / 2,853 triangles. No added texture layers. Changed layers: mara_t9. All other mesh records, their texture blobs and their rig entries are unchanged.
