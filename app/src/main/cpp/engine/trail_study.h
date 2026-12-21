#pragma once
#include "math.h"
#ifdef ASH_WORLDTEST
#include <cstdlib>
#endif

namespace ash::trailStudy {
// Opt-in look development, not a biome preset. The camera and mesh builders use
// the same feathered clearing in the fine-grass review world (metres, seed 12345).
inline float weight(uint32_t seed, float x, float z) {
#ifdef ASH_TRAIL_LIGHT_STUDY
    if (seed != 12345u) return 0.f;
    const float dx = x + 8056.48f, dz = z + 3331.59f;
    return 1.f - smoothstep(24.f * 24.f, 68.f * 68.f, dx * dx + dz * dz);
#else
    (void)seed; (void)x; (void)z;
    return 0.f;
#endif
}

// A small ground patch can feather away; a crown cannot change art style at that edge.
// Cover the visible oak stand even from the reverse view 86 m north of the trail.
// The margin is the forest haze distance plus the last crown's extent. Root-only
// selection keeps the same tree art as the player moves or the chunk changes tier.
inline bool oakStand(uint32_t seed, float x, float z) {
#ifdef ASH_TRAIL_LIGHT_STUDY
    if (seed != 12345u) return false;
    const float dx=x+8056.48f, dz=z+3331.59f;
    constexpr float reach=86.f+245.f+16.f;
    return dx*dx+dz*dz <= reach*reach;
#else
    (void)seed; (void)x; (void)z; return false;
#endif
}

// Balanced-preset forest budget: matched whole-tree far silhouettes, compact LOD bands,
// single-pass cutouts and cheap shadow casters. Applies to ordinary forests in every seed,
// not just the study clearing. Requires BOTH macros (CMake enforces FOREST_BUDGET implies
// TRAIL_LIGHT_STUDY): without them this returns false and full 3D crowns are used, since the
// impostor packs are only loaded under ASH_TRAIL_LIGHT_STUDY. High preset never sets
// forestBudgetPreset_, so it keeps the full 3D crowns everywhere.
inline bool budgetArea(uint32_t seed,float x,float z,float margin=0.f) {
#if defined(ASH_FOREST_BUDGET) && defined(ASH_TRAIL_LIGHT_STUDY)
#ifdef ASH_WORLDTEST
    static const bool enabled=std::getenv("ASH_BUDGET_BASELINE")==nullptr;
    if(!enabled)return false;
#endif
    (void)seed;(void)x;(void)z;(void)margin;return true;
#else
    (void)seed;(void)x;(void)z;(void)margin;return false;
#endif
}

// The authored-kit experiment starts from the Pass 4 verge, not the rejected Pass 5 mix.
#ifdef ASH_WOODLAND_KIT
inline constexpr bool mixedGrass = false;
#else
inline constexpr bool mixedGrass = true;
#endif

// A broad variation in plant colour; the terrain keeps the original biome material.
// Sampled on the world worker, never in a shader; continuous across chunk/ring edges.
inline float dryPatch(float x, float z) {
    return smoothstep(.25f, .72f, float(valueNoise(x*.075 + 5., z*.075 + 5.)));
}
// A few metres of contiguous habitat, with overlap rather than one species per tile.
inline int coverHabit(float x, float z, uint32_t pick) {
    const float colony = float(valueNoise(x*.29 + 16.1, z*.29 - 7.2));
    const float mosaic = .42f*colony + .30f*(1.f-dryPatch(x,z)) + .28f*((pick >> 8)*(1.f/16777216.f));
    return mosaic < .565f ? 0 : mosaic > .70f ? 1 : 2;  // grass matrix; herbs in pockets
}
inline Vec3 habitScale(int habit) {
    return habit == 0 ? Vec3{1.02f,.94f,1.02f} : Vec3{.76f,.72f,.76f};
}
inline Vec3 plantPigment(float w, float dry) {
    return lerp({1,1,1}, lerp({.90f,.99f,.93f}, {1.18f,.99f,.91f}, dry), w);
}

// Widen and lift the existing ribbon tufts rather than adding roots, blades or
// alpha cards. Applies equally to the near ring and chunk meshes as you walk.
inline Vec3 tuftScale(float w) { return {1.f + .57f*w, 1.f + .65f*w, 1.f + .57f*w}; }
}  // namespace ash::trailStudy
