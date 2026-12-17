# Mara · medieval rider

Compare with the [red stage outfit](../mara-stage-outfit/README.md), not the older long brown skirt. The brief calls for a fitted wool kirtle over linen, leather travel gear and a divided skirt with room to ride. Mara keeps her copper side pony and the same Onizaki base. This is medieval fantasy, not a reconstruction of a particular surviving garment.

The face uses the same source triangles and UVs. `onizaki/rider_portrait.py` shapes the eye openings and their overlays together, projects the bridge and tip of the nose, and keeps more of the original cheek and nose normals under the game’s lighting. The fitted skull, neck seam, face topology and skeletal weights are not replaced. The result is meant to read as grounded anime, not a photoreal scan. The fabric swatches and hair share Mara’s existing texture layer; her complexion and eyes use the other private layer.

The [first medieval bake](https://github.com/hmphdev/ashfall-house-render/actions/runs/49998688926) exposed linen through the lower bodice and a shelf-like overlap at the hips. In the revised pattern each skirt gore runs from belt to hem: the upper rows follow the hips, the lower rows follow their respective thigh. The packed-waist check compares wool and linen depth in front of the body.

`outfit-before-after.jpg` compares front, three-quarter and rear. `portrait-before-after.jpg` shows the face under daylight and stock plains lighting. `outfit-in-motion.jpg` shows the same arm bend and walking pose on both costumes. The cameras, exposure and pose match within each pair. In the revised front and three-quarter views, the wool covers the linen at the waist. A dark crease is still visible at the hip in the exaggerated mid-step pose; the pose sheet is not a full gameplay animation test.

Verified in [private CI run 50000279042](https://github.com/hmphdev/ashfall-house-render/actions/runs/50000279042). See `budget.json` for packed counts; the Before hashes match the accepted stage preview.
