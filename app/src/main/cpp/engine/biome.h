// Biomes: everything that makes one place look different from another, as data.
//
// A biome names its sky, sets the atmosphere (sun, ambient, fog, exposure), picks terrain layers
// and shape, lists scatter rules (which pack meshes grow where, how dense, how big) and particle
// effects, and can hook a hand-made layout (a village, ruins) on top. New biomes or "dimensions"
// are new entries in biomes() plus, if they need new art, new entries in tools/assets.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "math.h"

namespace ash {

struct World;
struct BuildContext;

struct ScatterRule {
    std::string family;          // pack mesh name prefix, e.g. "pine_" (picks pine_0, pine_1, ...)
    int count;                   // attempts (rejections reduce the final number)
    float rMin, rMax;            // ring around the origin to scatter in
    float sMin = 1, sMax = 1;    // uniform scale range
    float collide = 0;           // collider radius as a fraction of the mesh footprint (0 = walk through)
    float keepOut = 0;           // minimum distance to colliders, the path and other big scatter
    float clusterScale = 0;      // > 0: density follows fbm noise at this frequency (clumps, glades)
    float clusterBias = 0.5f;    // noise threshold for clustered rules
    Vec3 tintLo{1, 1, 1}, tintHi{1, 1, 1};
    float sink = 0.f;            // push into the ground (metres, scaled)
    float wind = 1.f;            // scales the mesh's baked wind weights
    bool onPath = false;         // allowed on the path
    bool tilt = false;           // random tilt (rocks, logs)
    float nearWater = 0;         // > 0: only within this many metres of a shore (oasis, river banks)
};

// Water is generated, not placed: World::build reads the natural terrain and puts water where the
// land asks for it (see World::genWater). Rivers start on high ground and follow the valleys down to
// the map edge; lakes sit in hollows (the lowest rim sets the surface); streams are small tributaries
// that run down off the high ground into a lake first, then into a river. Nothing is generated
// inside the spawn clearing or on the path.
struct WaterGen {
    int seed = 1;            // picks between equally good sites
    int rivers = 0;          // main rivers: high ground -> downhill -> off the map
    int lakes = 0;           // lakes in natural basins
    int lakeStreams = 0;     // streams that run down into the lakes (one per lake)
    int streams = 0;         // total streams; those beyond lakeStreams join a river as tributaries
    float riverWidth = 3.6f, riverDepth = 1.4f, flow = 0.55f;  // half width (m), bed depth (m), current (m/s)
    float riverSrcMin = 62;  // rivers rise at least this far out (the far hills)
    float meander = 0;       // sideways wander of the rivers (m)
    float streamWidth = 1.9f, streamDepth = 0.7f;
    float lakeRadius = 7, lakeDepth = 1.6f;
    float lakeMin = 28, lakeMax = 50;  // ring around the origin searched for basins
    float lakeHigh = 0;      // > 0 prefers high basins (glacial), < 0 the lowest ground (oasis)
};

struct Biome {
    std::string id, title;
    std::string sky;              // sky_<sky>.sky
    float skyScale = 1.f;         // sky texture -> scene radiance
    float sunElevationDeg = 22;   // light direction (the azimuth comes from the sky's own sun)
    float skySunLiftDeg = 6;      // lifts the painted sun above the hills
    Vec3 sunColor{1.0f, 0.62f, 0.34f};
    float sunIntensity = 3.0f;
    float ambientSky = 1.4f, ambientGround = 0.5f;
    Vec3 groundBounce{0.24f, 0.19f, 0.14f};
    float fogDensity = 0.012f;
    Vec3 fogTint{1, 1, 1};
    float exposure = 1.55f;
    Vec3 grade{1.015f, 1.0f, 0.965f};
    float toon = 1.0f;            // cel lighting on the environment (characters are always fully toon)

    // terrain
    std::string groundA, groundB, path;      // texture layers (path may be empty)
    std::string glow;                        // emissive crack layer ("" = none)
    float glowStrength = 0;
    Vec3 glowColor{1, 0.4f, 0.12f};
    float tileA = 2.6f, tileB = 3.2f;        // metres per texture repeat
    Vec3 tintA{1, 1, 1}, tintB{1, 1, 1};
    float flatRadius = 16, hillAmp = 3.0f, bumpAmp = 0.55f;
    float blendScale = 0.08f, blendBias = 0.5f;  // splat noise for groundB
    Vec3 hillTint{0.6f, 0.62f, 0.55f};
    float rockLo = 0.6f, rockHi = 2.2f;  // groundB takes over between these heights...
    float slopeRock = 0;                 // ...and (if > 0) on slopes steeper than this (rise / run)
    float ridgeAmp = 0;                  // mountains: ridged peaks rising away from the clearing
    float farHills = 1.f;                // scales the distant hill rings
    std::string cap;                     // layer that caps high ground (snow), "" = none
    float capLine = 1e9f;                // height (m) where the cap starts

    // water
    WaterGen water;
    Vec3 waterShallow{0.30f, 0.62f, 0.60f}, waterDeep{0.05f, 0.20f, 0.32f};  // linear albedo

    // weather: the share of the time it rains (0 = never on its own), and whether it falls as snow
    float rainChance = 0;
    bool snow = false;

    std::vector<ScatterRule> scatter;
    std::function<void(World&, BuildContext&)> layout;  // hand-placed content (may be empty)

    // particles and life
    bool fireflies = false, ashFall = false, emberDrift = false;
    bool npc = false;
    Vec3 spawn{0, 0, 18};
    float spawnYaw = 0;
};

const std::vector<Biome>& biomes();

}  // namespace ash
