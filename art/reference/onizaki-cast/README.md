# Female cast · shared Onizaki base

The 15 remaining female NPCs use [Mara’s fitted head and body](../mara-female-base/README.md) and [rider portrait](../mara-medieval-rider/README.md). The rider’s clothes, hair and costume-specific waist shaping stay with Mara. All 16 use the same source geometry from [David Onizaki, CC BY 4.0](../../../tools/assets/onizaki/ATTRIBUTION.md). The Twist skeleton still drives the poses and stock clothing. Seed-san characters and first-person arms are outside this bake.

The source has no expression keys. The generator translates the existing expression cues in bind space, including Mika’s wink and Pip’s closed-eye smile. Expressions are approximations, not copies of the old mouth shapes. Each actor’s eyes, complexion and marks share the existing face texture slot with the new body. The hooded scout’s mask now follows the actual nose instead of using the old hair cutoff. The catfolk brush-tail roots follow the new lower back.

Compare the packed actors against the rider build (`92c5544`) at matching native cameras and light:

- [Portraits before and after](cast-face.jpg) and [full bodies before and after](cast-front.jpg).
- [Three-quarter portraits](cast-turn.jpg) and [rear silhouettes](cast-back.jpg).
- [Triangle and pack sizes](budget.json). Hashes in `before-inputs.sha256` and `after-inputs.sha256` identify the packs, not the images.

[Private CI run 50006170318](https://github.com/hmphdev/ashfall-house-render/actions/runs/50006170318) verified all 45 replacement meshes. Only the 15 actor-specific skin layers changed. The new mesh pack is 527,856 bytes smaller; the texture pack is the same size. These are static native views, not a device playthrough. Reproduce with `.github/workflows/private-onizaki-cast.yml` in the private render repository. The review uses the original rider packs as input, not a newly generated world.
