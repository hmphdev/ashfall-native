// Biomes: everything that makes one kind of land look different from another, as data.
//
// The world is one endless, seeded map (see worldgen.h). Climate noise decides which biome covers each
// spot and how strongly; where two biomes meet their ground, plants, light and sky blend. A biome names
// its sky, sets the atmosphere (sun, ambient, exposure, grade), picks ground layers and terrain relief,
// lists scatter rules (which pack meshes grow, how dense, how big) and particle effects. New biomes are
// new entries in biomes() plus, if they need new art, new entries in tools/assets.
#pragma once
#include <string>
#include <vector>

#include "math.h"

namespace ash {

struct ScatterRule {
    std::string family;          // pack mesh name prefix, e.g. "pine_" (picks pine_0, pine_1, ...)
    int count;                   // attempts per old 110 m map (rescaled by area: see density())
    float rMin, rMax;            // the ring it was tuned on; only the area matters now
    float sMin = 1, sMax = 1;    // uniform scale range
    float collide = 0;           // collider radius as a fraction of the mesh footprint (0 = walk through)
    float keepOut = 0;           // minimum distance to colliders, roads and other big scatter
    float clusterScale = 0;      // > 0: density follows fbm noise at this frequency (clumps, glades)
    float clusterBias = 0.5f;    // noise threshold for clustered rules
    Vec3 tintLo{1, 1, 1}, tintHi{1, 1, 1};
    float sink = 0.f;            // push into the ground (metres, scaled)
    float wind = 1.f;            // scales the mesh's baked wind weights
    bool onPath = false;         // allowed on roads and streets
    bool tilt = false;           // random tilt (rocks, logs)
    float nearWater = 0;         // > 0: only within this many metres of a shore
    // Vista-site affinity: when a nearby site's recipe carries this rule's `siteGroup` bit, acceptance
    // is multiplied by 1 + siteAff * falloff(distance / site radius). This is how the element groups of
    // a composition co-locate: the site guarantees the core, the affinity thickens the surroundings.
    // Appended last so the positional rule lists in biome.cpp keep their meaning.
    int siteGroup = 0;           // recipe bit: 1 boulder/fern/mushroom, 2 flower/clover, 3 grove edge
    float siteAff = 0;           // boost at the site centre (0 = this rule ignores sites)
    // Trail affinity, from the distance to the nearest centreline (WorldGen::trailDistance):
    float trailKeep = 0;         // > 0: reject inside this many metres of the road (trees, boulders)
    float trailBand = 0;         // boost inside the fringe band (flowers and pebbles wear its edges)
    float trailLo = 0, trailHi = 0;  // the fringe band, metres from the centreline
    // instances per square metre
    float density() const { return count / (PI * std::max(1.f, rMax * rMax - rMin * rMin)); }
};

// Where a biome sits in the climate (all axes 0..1, see WorldGen::climate()).
enum class BiomeRole : int {
    LOWLAND,   // chosen by temperature and moisture (nearest `temp`, `moist` wins)
    MOUNTAIN,  // where the mountain noise is high; cold ones (temp < 0.3) carry snow
    ASH,       // where the ash noise is high: the burnt lands
    OCEAN,     // below the coast line of the continent noise
    BEACH,     // the strip along the coast
};

struct Biome {
    std::string id, title;
    BiomeRole role = BiomeRole::LOWLAND;
    float temp = 0.5f, moist = 0.5f;   // climate centre (LOWLAND and MOUNTAIN roles)
    Vec3 mapColor{0.4f, 0.6f, 0.3f};   // on the world map

    std::string sky;              // sky_<sky>.sky
    float skyScale = 1.f;         // sky texture -> scene radiance
    float skySat = 1.f;           // sky (and horizon haze) saturation: > 1 for a deeper, bluer sky
    float sunElevationDeg = 22;   // light direction (the azimuth comes from the sky's own sun)
    float skySunLiftDeg = 6;      // lifts the painted sun above the hills
    Vec3 sunColor{1.0f, 0.62f, 0.34f};
    float sunIntensity = 3.0f;
    float ambientSky = 1.4f, ambientGround = 0.5f;
    Vec3 groundBounce{0.24f, 0.19f, 0.14f};
    Vec3 fogTint{1, 1, 1};
    // Distance haze, per biome: fog is mood, not a constant. A swamp wants it early (the rot closes in),
    // a plain wants it late (you came for the vista). These used to be two globals in Atmosphere set to
    // 190/245, which at eye height 1.68 m puts the whole fog gradient inside 0.13 deg of screen - so it
    // never graded anything at all, it only hid the edge of the streamed world.
    // hazeEnd must stay inside the 256 m stream radius (9 x 9 chunks of 16 m) or you see the ground stop.
    float hazeStart = 190.f, hazeEnd = 245.f;
    float exposure = 1.55f;
    Vec3 grade{1.015f, 1.0f, 0.965f};
    float toon = 1.0f;            // cel lighting on the environment (characters are always fully toon)

    // terrain
    std::string groundA, groundB;            // texture layers: A on the flats, B on slopes / heights / patches
    std::string glow;                        // emissive crack layer in groundA ("" = none)
    float glowStrength = 0;
    Vec3 glowColor{1, 0.4f, 0.12f};
    float tileA = 2.6f, tileB = 3.2f;        // metres per texture repeat
    Vec3 tintA{1, 1, 1}, tintB{1, 1, 1};
    float hillAmp = 3.0f, bumpAmp = 0.55f;   // relief on top of the shared landform
    float base = 0.f;                        // lifts (or sinks) the whole biome, metres
    float blendScale = 0.08f, blendBias = 0.5f;  // splat noise for groundB
    float rockLo = 0.6f, rockHi = 2.2f;  // groundB takes over between these heights above the biome's base...
    float slopeRock = 0;                 // ...and (if > 0) on slopes steeper than this (rise / run)
    std::string cap;                     // layer that caps high ground (snow), "" = none
    float capLine = 1e9f;                // height (m) where the cap starts
    Vec3 waterShallow{0.30f, 0.62f, 0.60f}, waterDeep{0.05f, 0.20f, 0.32f};  // linear albedo
    bool rivers = true;                  // rivers run through it (dry lands: no)

    // weather: the share of the time it rains (0 = never on its own), and whether it falls as snow
    float rainChance = 0;
    bool snow = false;

    std::vector<ScatterRule> scatter;

    // particles and life
    bool fireflies = false, ashFall = false, emberDrift = false;
    bool shrine = false;  // one of the old stone shrines stands somewhere in this biome
};

const std::vector<Biome>& biomes();
int biomeIndex(const std::string& id);  // -1 if unknown

}  // namespace ash
