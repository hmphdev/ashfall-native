#include "biome.h"

namespace ash {

namespace {

// A scatter rule that only grows within `metres` of a shore (river banks, lake and sea shores).
ScatterRule nearWater(ScatterRule r, float metres) {
    r.nearWater = metres;
    return r;
}

std::vector<Biome> makeBiomes() {
    std::vector<Biome> out;
    const Vec3 W{1, 1, 1};

    // ---- PLAINS: rolling summer meadow under a deep blue sky, copses of oaks
    Biome p;
    p.id = "plains";
    p.title = "PLAINS";
    p.temp = 0.55f; p.moist = 0.38f;
    p.mapColor = {0.55f, 0.74f, 0.36f};
    p.sky = "day";
    p.skySat = 1.7f;                    // the preview's deep cyan-blue sky
    p.sunElevationDeg = 40;
    p.skySunLiftDeg = 4;
    // Warm and lower than it was. At sunColor * 1.0/0.9/0.74 with intensity 3.9 and exposure 1.25 the
    // chain was clipping the meadow: measured in the lit frame, a dirt albedo of (0.27,0.18,0.10) came
    // out at (0.66,0.61,0.25), i.e. green gained 3.4x against red's 2.5x and blue's 2.6x. Brown earth
    // through that ratio is yellow-olive no matter how it is painted, which is why the ground read as
    // sickly rather than as soil. Less intensity, a bluer sun and a gentler grade keep the warm cast
    // without driving all three channels into the same clipped highlight.
    p.sunColor = {1.0f, 0.955f, 0.89f};
    p.sunIntensity = 3.1f;
    p.ambientSky = 1.05f;
    p.ambientGround = 0.46f;
    p.groundBounce = {0.22f, 0.24f, 0.16f};
    p.exposure = 1.12f;
    p.grade = {1.03f, 1.0f, 0.94f};      // warm
    p.groundA = "ground_grass";         // painted turf, with the same patch colours as the blades
    p.groundB = "path_dirt";            // worn trails and occasional exposed soil
    p.tileA = 2.6f;
    p.tileB = 3.0f;
    // Was (0.80,0.93,0.60) - a 1.55:1 green-over-red tilt, and it is applied to every ground layer in
    // the blend, dirt included, not just the grass. That is what dragged brown soil to olive. The blade
    // palette already carries the meadow's green; the shared terrain tint only needs to lean slightly
    // toward the blade roots.
    p.tintA = {0.90f, 0.97f, 0.78f};
    p.tintB = {0.96f, 0.93f, 0.82f};
    p.blendScale = 0.06f;
    p.blendBias = 0.74f;
    p.hillAmp = 9.0f;  // rolling hills that stack up and close the horizon, like the MegaKit preview
    p.bumpAmp = 1.0f;
    p.rockLo = 5.f;
    p.rockHi = 8.f;
    p.rainChance = 0.35f;
    p.fireflies = true;
    p.shrine = true;
    // Counts below are thinned where a vista site now guarantees the family outright (placeSiteCores)
    // and where the site affinity in the table after the list thickens it: the meadow keeps its fill,
    // the instances just move onto the compositions. Together they leave the expected total per chunk
    // where it was (the WORLDTEST scatter-budget gate pins the list sum; the affinity pass below and
    // the cores add back the ~9% taken out here).
    p.scatter = {
        {"af_oak_", 66, 14, 60, 0.9f, 1.25f, 0.06f, 2.5f, 0.04f, 0.45f, {0.92f, 1.0f, 0.68f}, {1.16f, 1.1f, 0.74f}},  // softer glades, warm/cool tints
        {"bush_", 34, 6, 50, 0.7f, 1.2f, 0.4f, 0.8f, 0.07f, 0.5f},
        {"af_pine_", 14, 14, 60, 0.9f, 1.2f, 0.05f, 2.5f, 0.05f, 0.6f},
        {"rock_set_", 16, 10, 50, 0.6f, 1.3f, 0.6f, 1.0f, 0, 0.5f, W, W, 0.15f, 1, false, true},
        {"boulder", 9, 15, 55, 0.7f, 1.5f, 0.6f, 1.5f, 0, 0.5f, {0.85f, 0.85f, 0.82f}, W, 0.2f, 0, false, true},
        {"grass_l", 12000, 2.5f, 44, 0.7f, 1.25f, 0, 0.15f, 0.08f, 0.2f, {0.92f, 0.95f, 0.85f}, {1.08f, 1.06f, 1.0f}},  // wide lime blades (grass_lush.py), knee-high
        nearWater({"bush_", 14, 4, 60, 0.6f, 1.0f, 0.4f, 0.6f}, 5.f),
        nearWater({"fern_", 40, 4, 60, 0.8f, 1.3f, 0, 0.3f}, 3.5f),
        // world-fill step 3 (appended; rule order above is unchanged so old seeds still line up):
        // copse undergrowth shares the oaks' cluster field (clusterScale 0.04) so bushes and ferns
        // gather around the trunks; slightly higher bias keeps them at the copse edge.
        {"bush_", 32, 5, 55, 0.9f, 1.5f, 0.4f, 0.5f, 0.04f, 0.57f},
        {"fern_", 22, 4, 50, 0.8f, 1.3f, 0, 0.25f, 0.04f, 0.60f},
        // MegaKit accents: flower patches, clover and pebbles in the near/middle band
        {"flower3_", 88, 4, 45, 1.4f, 2.1f, 0, 0.10f, 0.085f, 0.46f},
        {"flower4_", 48, 4, 45, 1.3f, 1.9f, 0, 0.10f, 0.085f, 0.49f},
        {"clover_", 42, 3, 40, 1.0f, 1.8f, 0, 0.10f, 0.10f, 0.54f},
        {"pebble_", 44, 3, 45, 0.8f, 1.6f, 0, 0.15f, 0.07f, 0.58f, W, W, 0.02f, 0, false, true},
        // MegaKit lush pass (appended). Autumn groves use their own cluster field (0.03) so they
        // form separate orange / red / gold stands, with matching bushes and grass under them.
        {"mkred_", 10, 14, 60, 0.85f, 1.15f, 0.06f, 2.5f, 0.03f, 0.51f, {0.92f, 0.95f, 0.92f}, {1.08f, 1.04f, 1.0f}},
        {"mkorange_", 12, 14, 60, 0.85f, 1.15f, 0.06f, 2.5f, 0.03f, 0.48f, {0.92f, 0.95f, 0.92f}, {1.08f, 1.04f, 1.0f}},
        {"mkgold_", 10, 14, 60, 0.85f, 1.15f, 0.06f, 2.5f, 0.03f, 0.50f, {0.92f, 0.95f, 0.92f}, {1.08f, 1.04f, 1.0f}},
        {"mkbushau_", 25, 5, 55, 0.8f, 1.3f, 0.4f, 0.5f, 0.03f, 0.49f},
        {"mkgrassau_", 320, 3, 45, 0.8f, 1.4f, 0, 0.1f, 0.03f, 0.44f},
        {"mkgrassgd_", 110, 3, 45, 0.8f, 1.4f, 0, 0.1f, 0.03f, 0.50f},
        // big mossy rocks in small groups, and the green copses' flowering bushes, ferns, mushrooms
        {"mkrock_", 15, 15, 60, 1.0f, 3.0f, 0.6f, 1.5f, 0.05f, 0.52f, {0.9f, 0.92f, 0.88f}, {1.05f, 1.05f, 1.0f}, 0.25f, 0, false, true},
        {"mkbush_", 32, 5, 55, 0.8f, 1.3f, 0.4f, 0.5f, 0.04f, 0.44f},
        {"mkfern_", 44, 4, 50, 0.8f, 1.3f, 0, 0.25f, 0.04f, 0.43f},
        {"mkplant_", 32, 4, 45, 0.8f, 1.3f, 0, 0.2f, 0.06f, 0.48f},
        {"mushroom_", 22, 3, 40, 0.8f, 1.6f, 0, 0.1f, 0.04f, 0.50f},
        {"mkgrass_", 160, 3, 45, 0.8f, 1.4f, 0, 0.1f, 0.06f, 0.36f, {0.9f, 0.95f, 0.85f}, {1.08f, 1.08f, 1.0f}},
        // a few huge mossy rock formations (the preview's big boulders): 342-522 tris each, skyline
        {"mkrock_", 5, 15, 60, 3.5f, 6.0f, 0.6f, 3.0f, 0.05f, 0.6f, {0.92f, 0.95f, 0.88f}, {1.04f, 1.04f, 0.98f}, 0.6f, 0, false, true},
    };
    // Vista-site and trail affinity, applied as a pass so the tuned rules above keep their positional
    // form. `group` is the recipe bit this family belongs to (1 the boulder cluster and what grows at
    // its feet, 2 the flower drift, 3 the grove edge) and `site` the acceptance boost at a site's
    // centre, falling to nothing at the edge of its footprint: that is what makes the element families
    // co-locate into a composition instead of each following its own cluster field. `keep` rejects the
    // family inside that many metres of a trail centreline (nothing big stands on the road), `band`
    // boosts it inside [lo, hi] metres (the flowers and pebbles that wear a path's edges down).
    struct Aff {
        const char* family;
        int group;
        float site, keep, band, lo, hi;
    };
    static const Aff kPlainsAff[] = {
        {"mkrock_", 1, 2.5f, 3.0f, 0.f, 0.f, 0.f},
        {"rock_set_", 1, 2.0f, 2.5f, 0.f, 0.f, 0.f},
        {"boulder", 1, 2.5f, 3.0f, 0.f, 0.f, 0.f},
        {"mkfern_", 1, 2.5f, 0.f, 0.8f, 2.0f, 7.f},
        {"fern_", 1, 2.5f, 0.f, 0.8f, 2.0f, 7.f},
        {"mushroom_", 1, 3.0f, 0.f, 0.f, 0.f, 0.f},
        {"mkplant_", 1, 1.5f, 0.f, 0.f, 0.f, 0.f},
        {"flower3_", 2, 3.0f, 0.f, 1.0f, 1.8f, 6.f},
        {"flower4_", 2, 3.0f, 0.f, 1.0f, 1.8f, 6.f},
        {"clover_", 2, 2.5f, 0.f, 1.0f, 1.8f, 6.f},
        {"af_oak_", 3, 2.0f, 3.5f, 0.f, 0.f, 0.f},
        {"mkred_", 3, 2.0f, 3.5f, 0.f, 0.f, 0.f},
        {"mkorange_", 3, 2.0f, 3.5f, 0.f, 0.f, 0.f},
        {"mkgold_", 3, 2.0f, 3.5f, 0.f, 0.f, 0.f},
        {"af_pine_", 3, 2.0f, 3.5f, 0.f, 0.f, 0.f},
        {"mkbush_", 3, 2.0f, 0.f, 0.6f, 2.0f, 7.f},
        {"mkbushau_", 3, 2.0f, 0.f, 0.6f, 2.0f, 7.f},
        {"bush_", 3, 2.0f, 0.f, 0.6f, 2.0f, 7.f},
        // no site group: the meadow carpet and the path's own dressing just follow the trail
        {"grass_l", 0, 0.f, 0.f, 0.25f, 1.8f, 6.f},
        {"mkgrass_", 0, 0.f, 0.f, 0.6f, 1.8f, 8.f},
        {"mkgrassau_", 0, 0.f, 0.f, 0.6f, 1.8f, 8.f},
        {"mkgrassgd_", 0, 0.f, 0.f, 0.6f, 1.8f, 8.f},
        {"pebble_", 0, 0.f, 0.f, 1.0f, 1.6f, 5.f},
    };
    for (ScatterRule& r : p.scatter)
        for (const Aff& a : kPlainsAff)
            if (r.family == a.family) {
                r.siteGroup = a.group;
                r.siteAff = a.site;
                r.trailKeep = a.keep;
                r.trailBand = a.band;
                r.trailLo = a.lo;
                r.trailHi = a.hi;
            }
    out.push_back(p);

    // ---- DESERT: bleached sky, dunes and layered sandstone, saguaros, dry scrub
    Biome d;
    d.id = "desert";
    d.title = "DESERT";
    d.temp = 0.76f; d.moist = 0.13f;
    d.mapColor = {0.93f, 0.8f, 0.55f};
    d.sky = "arid";
    d.sunElevationDeg = 50;
    d.skySunLiftDeg = 4;
    d.sunColor = {1.0f, 0.92f, 0.78f};
    d.sunIntensity = 3.6f;
    d.ambientSky = 1.1f;
    d.ambientGround = 0.75f;
    d.groundBounce = {0.36f, 0.27f, 0.16f};
    d.exposure = 1.15f;
    d.grade = {1.02f, 1.0f, 0.96f};
    d.groundA = "sand";
    d.groundB = "sandstone";
    d.tileA = 3.0f;
    d.tileB = 4.0f;
    d.blendScale = 0.05f;
    d.blendBias = 0.78f;
    d.rockLo = 4.f;
    d.rockHi = 7.f;
    d.slopeRock = 0.45f;
    d.hillAmp = 7.f;
    d.bumpAmp = 1.2f;
    d.base = 1.f;
    d.waterShallow = {0.25f, 0.66f, 0.58f};
    d.waterDeep = {0.04f, 0.26f, 0.32f};
    d.rivers = false;
    d.shrine = true;
    const Vec3 sandLo{0.85f, 0.62f, 0.45f}, sandHi{1.0f, 0.78f, 0.58f};
    d.scatter = {
        {"cactus_", 45, 8, 65, 0.8f, 1.25f, 0.5f, 1.5f, 0, 0.5f, {0.9f, 0.95f, 0.9f}, W},
        {"scrub_", 50, 5, 60, 0.8f, 1.4f, 0, 0.6f, 0, 0.5f, {0.85f, 0.75f, 0.6f}, {1.0f, 0.9f, 0.75f}, 0, 0.3f},
        {"boulder", 16, 10, 60, 0.8f, 2.4f, 0.6f, 1.5f, 0, 0.5f, sandLo, sandHi, 0.25f, 0, false, true},
        {"rock_set_", 24, 6, 60, 0.6f, 1.6f, 0.6f, 1.0f, 0, 0.5f, sandLo, sandHi, 0.15f, 0, false, true},
        nearWater({"bush_", 16, 1, 60, 0.7f, 1.2f, 0.4f, 0.6f}, 5.f),
    };
    out.push_back(d);

    // ---- MOUNTAINS: alpine meadows between ridged granite peaks with snow caps
    Biome m;
    m.id = "mountains";
    m.title = "MOUNTAINS";
    m.role = BiomeRole::MOUNTAIN;
    m.temp = 0.55f; m.moist = 0.5f;
    m.mapColor = {0.55f, 0.56f, 0.55f};
    m.sky = "day";
    m.sunElevationDeg = 32;
    m.skySunLiftDeg = 4;
    m.sunColor = {1.0f, 0.93f, 0.82f};
    m.sunIntensity = 3.3f;
    m.ambientSky = 1.25f;
    m.ambientGround = 0.5f;
    m.exposure = 1.3f;
    m.grade = {1.0f, 1.0f, 1.0f};
    m.groundA = "ground_grass";
    m.groundB = "rock_cliff";
    m.tileA = 2.6f;
    m.tileB = 4.0f;
    m.tintA = {0.85f, 0.92f, 0.72f};
    m.blendScale = 0.08f;
    m.blendBias = 0.75f;
    m.rockLo = 14.f;
    m.rockHi = 24.f;
    m.slopeRock = 0.55f;
    m.hillAmp = 7.f;
    m.bumpAmp = 0.8f;
    m.cap = "snow";
    m.capLine = 42.f;
    m.waterShallow = {0.26f, 0.60f, 0.66f};
    m.waterDeep = {0.03f, 0.16f, 0.30f};
    m.rainChance = 0.4f;
    m.shrine = true;
    m.scatter = {
        {"af_pine_", 70, 14, 60, 0.8f, 1.2f, 0.05f, 2.2f, 0.05f, 0.45f, {0.9f, 0.9f, 0.9f}, {1.05f, 1.05f, 1.0f}},
        {"fir_", 40, 14, 60, 0.9f, 1.2f, 0.05f, 2.2f, 0.05f, 0.45f},
        {"rock_set_", 40, 8, 60, 0.6f, 1.5f, 0.6f, 1.0f, 0, 0.5f, {0.8f, 0.82f, 0.85f}, W, 0.15f, 0, false, true},
        {"boulder", 22, 10, 60, 0.8f, 2.2f, 0.6f, 1.5f, 0, 0.5f, {0.8f, 0.82f, 0.85f}, W, 0.2f, 0, false, true},
        {"grass_", 8000, 2, 42, 0.9f, 2.0f, 0, 0.15f, 0.1f, 0.4f, {0.82f, 0.9f, 0.7f}, {1.0f, 1.0f, 0.85f}},
        {"fern_", 30, 4, 40, 0.7f, 1.1f, 0, 0.4f, 0.12f, 0.5f},
        nearWater({"bush_", 15, 2, 60, 0.6f, 1.0f, 0.4f, 0.6f}, 6.f),
    };
    out.push_back(m);

    // ---- SNOWY MOUNTAINS: deep snow, snow-laden pines, bare rock on the steep faces, falling snow
    Biome s;
    s.id = "snowy_mountains";
    s.title = "SNOWY PEAKS";
    s.role = BiomeRole::MOUNTAIN;
    s.temp = 0.2f; s.moist = 0.5f;
    s.mapColor = {0.9f, 0.92f, 0.96f};
    s.sky = "cold";
    s.sunElevationDeg = 14;
    s.skySunLiftDeg = 5;
    s.sunColor = {1.0f, 0.86f, 0.74f};
    s.sunIntensity = 2.9f;
    s.ambientSky = 1.35f;
    s.ambientGround = 0.8f;
    s.groundBounce = {0.5f, 0.55f, 0.62f};
    s.exposure = 1.05f;
    s.grade = {0.98f, 1.0f, 1.03f};
    s.groundA = "snow";
    s.groundB = "rock_cliff";
    s.tileA = 3.0f;
    s.tileB = 4.0f;
    s.tintB = {0.85f, 0.88f, 0.95f};
    s.blendScale = 0.07f;
    s.blendBias = 0.85f;
    s.rockLo = 80.f;
    s.rockHi = 100.f;
    s.slopeRock = 0.6f;
    s.hillAmp = 6.f;
    s.bumpAmp = 0.7f;
    s.snow = true;
    s.rainChance = 0.55f;
    s.shrine = true;
    s.scatter = {
        {"snowpine_", 90, 13, 60, 0.8f, 1.2f, 0.05f, 2.2f, 0.05f, 0.42f},
        {"rock_set_", 30, 8, 60, 0.6f, 1.5f, 0.6f, 1.0f, 0, 0.5f, {0.72f, 0.75f, 0.82f}, {0.9f, 0.92f, 1.0f}, 0.15f, 0, false, true},
        {"boulder", 14, 10, 60, 0.8f, 2.0f, 0.6f, 1.5f, 0, 0.5f, {0.72f, 0.75f, 0.82f}, {0.9f, 0.92f, 1.0f}, 0.25f, 0, false, true},
        {"snowgrass_", 3400, 3, 40, 0.68f, 1.3f, 0, 0.2f, 0.12f, 0.61f, {0.96f, 0.92f, 0.92f}, {1.0f, 0.98f, 0.95f}, 0.05f, 0.5f},
    };
    out.push_back(s);

    // ---- SNOWFIELDS: the cold lowlands, same snow and pines without the peaks
    Biome sf = s;
    sf.id = "snowfields";
    sf.title = "SNOWFIELDS";
    sf.role = BiomeRole::LOWLAND;
    sf.temp = 0.04f; sf.moist = 0.5f;
    sf.mapColor = {0.86f, 0.9f, 0.95f};
    sf.hillAmp = 4.f;
    sf.shrine = false;
    sf.rivers = true;
    out.push_back(sf);

    // ---- FOREST: mixed oak and pine wood in golden afternoon light, ferns
    Biome f;
    f.id = "forest";
    f.title = "FOREST";
    f.temp = 0.5f; f.moist = 0.64f;
    f.mapColor = {0.25f, 0.5f, 0.25f};
    f.sky = "golden";
    f.skyScale = 1.05f;
    f.sunElevationDeg = 22;
    f.skySunLiftDeg = 5;
    f.sunColor = {1.0f, 0.82f, 0.58f};
    f.sunIntensity = 3.2f;
    f.ambientSky = 1.35f;
    f.ambientGround = 0.5f;
    f.exposure = 1.4f;
    f.grade = {1.02f, 1.0f, 0.97f};
    f.groundA = "woodland_duff";   // low moss and litter between plants; old terrain slots, no extra pass
    f.groundB = "woodland_needles";
    f.tileA = 3.0f;
    f.tileB = 1.5f;
    f.tintB = {0.95f, 1.0f, 0.9f};
    f.blendScale = 0.06f;
    f.blendBias = 0.6f;
    f.rockLo = 9.f;
    f.rockHi = 13.f;
    f.hillAmp = 4.f;
    f.bumpAmp = 0.6f;
    f.rainChance = 0.45f;
    f.shrine = true;
    f.scatter = {
        {"af_oak_", 22, 9, 55, 0.9f, 1.3f, 0.06f, 2.0f, 0, 0.5f, {0.88f, 0.92f, 0.85f}, {1.05f, 1.05f, 1.0f}},  // unclustered, so count stays low
        {"af_pine_", 70, 12, 60, 0.85f, 1.25f, 0.05f, 2.2f, 0, 0.5f, {0.88f, 0.9f, 0.88f}, {1.05f, 1.05f, 1.0f}},
        {"fir_", 30, 14, 60, 0.9f, 1.2f, 0.05f, 2.2f},
        {"af_oak_", 7, 16, 56, 0.82f, 1.2f, 0.58f, 3.0f, 0.04f, 0.5f},
        {"bush_", 70, 5, 45, 0.7f, 1.3f, 0.4f, 0.8f, 0.09f, 0.45f},
        {"rock_moss_forest_", 30, 8, 45, 0.5f, 1.2f, 0.6f, 1.0f, 0, 0.5f, W, W, 0.15f, 1, false, true},
        {"region_moss_", 12, 10, 48, 0.65f, 1.25f, 0.7f, 1.4f, 0.10f, 0.50f, {0.9f, 0.96f, 0.88f}, {1.05f, 1.05f, 1.0f}, 0.12f, 0, false, true},
        {"log", 10, 8, 45, 0.8f, 1.2f, 0.3f, 1.0f, 0, 0.5f, W, W, 0.05f, 0, false, true},
        {"stump", 8, 8, 45, 0.6f, 0.9f, 0.4f, 0.8f},
        {"branches", 10, 6, 40, 0.8f, 1.1f, 0, 0.5f},
        {"fern_forest_", 220, 3, 40, 0.68f, 1.16f, 0, 0.3f, 0.1f, 0.4f, {0.93f, 0.83f, 0.74f}, {1.04f, 0.96f, 0.85f}},
        // More of the ground supports low growth, but use fewer attempts and less vertical scale.
        {"grass_forest_", 9300, 2.5f, 40, 1.0f, 2.05f, 0, 0.15f, 0.08f, 0.435f, {0.88f, 0.80f, 0.72f}, {1.06f, 0.97f, 0.84f}},
    };
    out.push_back(f);

    // ---- REDWOOD FOREST: giant red trunks, a fern carpet, warm light high in the crowns
    Biome r;
    r.id = "redwood";
    r.title = "REDWOOD FOREST";
    r.temp = 0.36f; r.moist = 0.86f;
    r.mapColor = {0.45f, 0.32f, 0.22f};
    r.sky = "golden";
    r.skyScale = 1.05f;
    r.sunElevationDeg = 26;
    r.skySunLiftDeg = 5;
    r.sunColor = {1.0f, 0.84f, 0.62f};
    r.sunIntensity = 3.0f;
    r.ambientSky = 1.4f;
    r.ambientGround = 0.5f;
    r.groundBounce = {0.26f, 0.18f, 0.12f};
    r.exposure = 1.45f;
    r.grade = {1.02f, 1.0f, 0.97f};
    r.groundA = "ground_forest";
    r.groundB = "path_dirt";
    r.tileA = 2.6f;
    r.tileB = 3.0f;
    r.tintA = {1.0f, 0.86f, 0.76f};
    r.tintB = {0.95f, 0.82f, 0.72f};
    r.blendScale = 0.07f;
    r.blendBias = 0.7f;
    r.hillAmp = 5.f;
    r.bumpAmp = 0.7f;
    r.rockLo = 10.f;
    r.rockHi = 14.f;
    r.rainChance = 0.5f;
    r.shrine = true;
    r.scatter = {
        {"redwood_", 40, 12, 70, 0.85f, 1.25f, 0.25f, 4.0f, 0, 0.5f, {0.92f, 0.9f, 0.88f}, {1.05f, 1.02f, 1.0f}, 0, 0.4f},
        {"af_oak_", 9, 18, 68, 0.88f, 1.25f, 0.62f, 3.0f, 0.05f, 0.5f},
        {"fir_", 20, 10, 50, 0.6f, 0.9f, 0.05f, 1.5f},
        {"bush_", 30, 5, 45, 0.7f, 1.2f, 0.4f, 0.8f, 0.09f, 0.45f},
        {"rock_moss_", 20, 8, 45, 0.5f, 1.2f, 0.6f, 1.0f, 0, 0.5f, W, W, 0.15f, 1, false, true},
        {"log", 12, 8, 45, 0.9f, 1.4f, 0.3f, 1.0f, 0, 0.5f, {0.85f, 0.7f, 0.62f}, W, 0.05f, 0, false, true},
        {"stump", 6, 8, 45, 0.8f, 1.2f, 0.4f, 0.8f},
        {"fern_", 320, 3, 45, 0.8f, 1.5f, 0, 0.3f, 0.08f, 0.35f},
        {"grass_", 8000, 2.5f, 40, 1.0f, 2.1f, 0, 0.15f, 0.1f, 0.5f, {0.85f, 0.88f, 0.75f}, {1.0f, 1.0f, 0.9f}},
    };
    out.push_back(r);

    // ---- EMBER WASTES: the burnt lands, ash falling like snow, glowing cracks, dead trees
    Biome e;
    e.id = "wastes";
    e.title = "EMBER WASTES";
    e.role = BiomeRole::ASH;
    e.mapColor = {0.35f, 0.16f, 0.12f};
    e.sky = "ember";
    e.skyScale = 1.1f;
    e.sunElevationDeg = 14;
    e.sunColor = {1.0f, 0.42f, 0.2f};
    e.sunIntensity = 2.4f;
    e.ambientSky = 1.1f;
    e.ambientGround = 0.4f;
    e.groundBounce = {0.3f, 0.12f, 0.06f};
    e.fogTint = {1.1f, 0.85f, 0.75f};
    e.exposure = 1.6f;
    e.grade = {1.04f, 0.98f, 0.93f};
    e.groundA = "ash_ground";
    e.groundB = "ash_rock";
    e.glow = "glow_cracks";
    e.glowStrength = 1.6f;
    e.tileA = 3.0f;
    e.tileB = 3.5f;
    e.tintA = {0.62f, 0.6f, 0.58f};
    e.tintB = {0.7f, 0.66f, 0.62f};
    e.hillAmp = 5.5f;
    e.bumpAmp = 1.0f;
    e.blendScale = 0.09f;
    e.blendBias = 0.5f;
    e.rivers = false;
    e.ashFall = true;
    e.emberDrift = true;
    e.shrine = true;
    e.scatter = {
        {"deadtree_", 60, 9, 60, 0.8f, 1.4f, 0.05f, 2.0f, 0.05f, 0.4f, {0.75f, 0.72f, 0.7f}, {1.0f, 0.95f, 0.9f}},
        {"region_ledge_", 10, 10, 60, 0.8f, 1.55f, 0.65f, 2.8f, 0.03f, 0.52f, {0.92f, 0.88f, 0.84f}, {1.05f, 1.0f, 0.96f}, 0.10f, 0, false, true},
        {"boulder", 18, 10, 55, 0.8f, 2.2f, 0.6f, 1.5f, 0, 0.5f, {0.6f, 0.55f, 0.52f}, {0.8f, 0.74f, 0.7f}, 0.2f, 0, false, true},
        {"rock_set_", 40, 6, 50, 0.6f, 1.6f, 0.6f, 1.0f, 0, 0.5f, {0.55f, 0.5f, 0.48f}, {0.75f, 0.7f, 0.66f}, 0.15f, 0, false, true},
        {"log", 10, 8, 40, 0.8f, 1.2f, 0.3f, 1.0f, 0, 0.5f, {0.4f, 0.36f, 0.34f}, {0.55f, 0.5f, 0.46f}, 0.05f, 0, false, true},
        {"grass_", 900, 3, 40, 0.7f, 1.25f, 0, 0.2f, 0.12f, 0.55f, {0.45f, 0.38f, 0.3f}, {0.62f, 0.52f, 0.4f}, 0, 0.6f},
    };
    out.push_back(e);

    // ---- OCEAN: open water to the horizon over a sandy and rocky floor
    Biome o;
    o.id = "ocean";
    o.title = "THE SEA";
    o.role = BiomeRole::OCEAN;
    o.mapColor = {0.18f, 0.38f, 0.6f};
    o.sky = "day";
    o.sunElevationDeg = 36;
    o.skySunLiftDeg = 4;
    o.sunColor = {1.0f, 0.94f, 0.86f};
    o.sunIntensity = 3.3f;
    o.ambientSky = 1.3f;
    o.ambientGround = 0.55f;
    o.exposure = 1.3f;
    o.grade = {1.0f, 1.0f, 1.0f};
    o.groundA = "sand";
    o.groundB = "rock_cliff";
    o.tileA = 3.0f;
    o.tileB = 4.0f;
    o.tintA = {0.85f, 0.85f, 0.8f};
    o.hillAmp = 2.f;
    o.bumpAmp = 0.5f;
    o.rockLo = 1e9f;
    o.rockHi = 1e9f;
    o.waterShallow = {0.22f, 0.62f, 0.66f};
    o.waterDeep = {0.02f, 0.14f, 0.3f};
    o.rivers = false;
    o.rainChance = 0.35f;
    out.push_back(o);

    // ---- BEACH: pale sand and dune grass where the land meets the sea
    Biome be = o;
    be.id = "beach";
    be.title = "THE COAST";
    be.role = BiomeRole::BEACH;
    be.mapColor = {0.95f, 0.88f, 0.66f};
    be.tintA = {1.0f, 0.97f, 0.9f};
    be.groundB = "sandstone";
    be.rockLo = 3.f;
    be.rockHi = 6.f;
    be.slopeRock = 0.6f;
    be.groundA = "beach_sand";        // pale ivory; was "sand"
    be.groundB = "shingle";           // was "sandstone": a tide-line pebble band; keep slopeRock for cliffs
    be.tileA = 3.0f; be.tileB = 2.6f;
    be.tintA = {1.0f, 0.98f, 0.94f};
    be.scatter = {
        {"palm_", 16, 8, 55, 0.9f, 1.25f, 0.05f, 4.0f, 0.05f, 0.5f, {0.95f, 1.0f, 0.9f}, {1.05f, 1.05f, 1.0f}},
        {"beachgrass_", 250, 2.5f, 44, 0.8f, 1.3f, 0, 0.2f, 0.12f, 0.45f, {0.62f, 0.78f, 0.55f}, {0.82f, 0.92f, 0.7f}, 0, 0.8f},
        {"bush_", 12, 8, 50, 0.6f, 0.9f, 0.4f, 0.8f, 0.1f, 0.5f, {0.75f, 1.0f, 0.7f}, {0.95f, 1.05f, 0.85f}},
        {"rock_set_", 14, 6, 60, 0.6f, 1.4f, 0.6f, 1.0f, 0, 0.5f, W, W, 0.15f, 0, false, true},
        {"log", 4, 8, 45, 0.7f, 1.1f, 0.3f, 1.0f, 0, 0.5f, {0.8f, 0.75f, 0.7f}, W, 0.05f, 0, false, true},
    };
    be.sky = "tropic";
    be.sunElevationDeg = 48;
    out.push_back(be);

    // ---- SAVANNA: hot, medium-dry. Flat-topped acacias over straw-gold grass and red earth patches
    Biome sv;
    sv.id = "savanna";
    sv.title = "SAVANNA";
    sv.temp = 0.8f; sv.moist = 0.34f;
    sv.mapColor = {0.78f, 0.70f, 0.32f};
    sv.sky = "golden";
    sv.skyScale = 1.05f;
    sv.sunElevationDeg = 34;
    sv.skySunLiftDeg = 5;
    sv.sunColor = {1.0f, 0.86f, 0.62f};
    sv.sunIntensity = 3.4f;
    sv.ambientSky = 1.25f;
    sv.ambientGround = 0.65f;
    sv.groundBounce = {0.34f, 0.26f, 0.14f};
    sv.exposure = 1.3f;
    sv.grade = {1.03f, 1.0f, 0.95f};
    sv.groundA = "ground_savanna";
    sv.groundB = "dry_earth";
    sv.tileA = 2.8f;
    sv.tileB = 3.0f;
    sv.tintB = {1.0f, 0.95f, 0.9f};
    sv.blendScale = 0.05f;
    sv.blendBias = 0.62f;          // plenty of red earth showing through
    sv.hillAmp = 3.f;
    sv.bumpAmp = 0.6f;
    sv.rockLo = 7.f;
    sv.rockHi = 11.f;
    sv.slopeRock = 0.6f;
    sv.waterShallow = {0.28f, 0.52f, 0.46f};
    sv.waterDeep = {0.05f, 0.2f, 0.24f};
    sv.rainChance = 0.15f;
    sv.scatter = {
        {"acacia_", 14, 10, 60, 0.9f, 1.3f, 0.06f, 5.0f, 0.04f, 0.5f, {0.95f, 1.0f, 0.9f}, {1.1f, 1.05f, 1.0f}},
        {"tallgrass_", 900, 2.5f, 44, 0.8f, 1.3f, 0, 0.15f, 0.06f, 0.4f, {0.95f, 0.82f, 0.45f}, {1.05f, 0.95f, 0.6f}},
        {"scrub_", 24, 5, 55, 0.9f, 1.3f, 0, 0.6f, 0, 0.5f, {0.8f, 0.7f, 0.55f}, {1.0f, 0.9f, 0.7f}},
        {"bush_", 14, 6, 50, 0.7f, 1.1f, 0.4f, 0.8f, 0.07f, 0.5f, {0.8f, 0.85f, 0.5f}, {1.0f, 0.95f, 0.65f}},
        {"boulder", 8, 15, 55, 0.7f, 1.6f, 0.6f, 1.5f, 0, 0.5f, {0.9f, 0.7f, 0.55f}, {1.0f, 0.8f, 0.65f}, 0.2f, 0, false, true},
        nearWater({"tallgrass_", 300, 1, 60, 0.8f, 1.2f, 0, 0.1f, 0, 0.5f, {0.7f, 0.9f, 0.5f}, {0.9f, 1.0f, 0.6f}}, 6.f),
    };
    out.push_back(sv);

    // ---- BADLANDS: hot, dry. Striped terracotta flats, banded hoodoo pillars, sage and cactus
    Biome bd;
    bd.id = "badlands";
    bd.title = "BADLANDS";
    bd.temp = 0.62f; bd.moist = 0.04f;
    bd.mapColor = {0.78f, 0.42f, 0.28f};
    bd.sky = "arid";
    bd.sunElevationDeg = 46;
    bd.skySunLiftDeg = 4;
    bd.sunColor = {1.0f, 0.9f, 0.76f};
    bd.sunIntensity = 3.6f;
    bd.ambientSky = 1.1f;
    bd.ambientGround = 0.8f;
    bd.groundBounce = {0.4f, 0.24f, 0.14f};
    bd.exposure = 1.2f;
    bd.grade = {1.03f, 1.0f, 0.95f};
    bd.groundA = "terracotta";
    bd.groundB = "mesa_rock";
    bd.tileA = 9.0f;               // big tile: stripes ~1.8 m wide, no moire
    bd.tileB = 4.0f;
    bd.blendScale = 0.04f;
    bd.blendBias = 0.8f;
    bd.hillAmp = 9.f;              // mesas / ridges want a stronger landform than the plains
    bd.bumpAmp = 1.0f;
    bd.rockLo = 4.f;
    bd.rockHi = 8.f;
    bd.slopeRock = 0.4f;           // steep faces switch to mesa_rock strata
    bd.rivers = false;
    bd.rainChance = 0.f;
    bd.scatter = {
        {"hoodoo_", 16, 9, 70, 0.8f, 1.7f, 0.7f, 3.0f, 0.03f, 0.55f, {0.92f, 0.92f, 0.92f}, {1.08f, 1.05f, 1.02f}, 0.2f},
        {"region_ledge_", 14, 9, 70, 0.8f, 1.6f, 0.68f, 3.2f, 0.035f, 0.55f, {0.95f, 0.93f, 0.9f}, {1.08f, 1.03f, 1.0f}, 0.12f, 0, false, true},
        {"sage_", 45, 5, 55, 0.8f, 1.3f, 0, 0.6f, 0.08f, 0.45f, {0.75f, 0.8f, 0.55f}, {0.95f, 0.95f, 0.7f}},
        {"scrub_", 30, 5, 55, 0.8f, 1.4f, 0, 0.6f, 0, 0.5f, {0.85f, 0.7f, 0.6f}, {1.0f, 0.85f, 0.7f}},
        {"cactus_", 10, 10, 60, 0.7f, 1.1f, 0.5f, 1.5f, 0, 0.5f, {0.9f, 0.95f, 0.85f}, {1.0f, 1.0f, 0.95f}},
        {"boulder", 18, 10, 60, 0.8f, 2.2f, 0.6f, 1.5f, 0, 0.5f, {0.85f, 0.55f, 0.45f}, {1.0f, 0.7f, 0.55f}, 0.25f, 0, false, true},
        {"rock_set_", 24, 6, 60, 0.6f, 1.6f, 0.6f, 1.0f, 0, 0.5f, {0.85f, 0.55f, 0.45f}, {1.0f, 0.7f, 0.55f}, 0.15f, 0, false, true},
        {"region_ledge_", 12, 9, 65, 0.8f, 1.6f, 0.68f, 3.2f, 0.04f, 0.55f, {0.94f, 0.9f, 0.87f}, {1.06f, 1.0f, 0.97f}, 0.12f, 0, false, true},
        {"grass_", 200, 3, 40, 0.7f, 1.25f, 0, 0.2f, 0.1f, 0.5f, {0.7f, 0.55f, 0.3f}, {0.9f, 0.72f, 0.4f}, 0, 0.6f},
    };
    out.push_back(bd);

    // ---- CHERRY GROVE: mild, medium-wet. Spring meadow under blossom trees, petals on the ground
    Biome ch;
    ch.id = "cherry";
    ch.title = "CHERRY GROVE";
    ch.temp = 0.64f; ch.moist = 0.54f;
    ch.mapColor = {0.95f, 0.65f, 0.75f};
    ch.sky = "blossom";
    ch.sunElevationDeg = 30;
    ch.skySunLiftDeg = 4;
    ch.sunColor = {1.0f, 0.9f, 0.8f};
    ch.sunIntensity = 3.1f;
    ch.ambientSky = 1.4f;
    ch.ambientGround = 0.6f;
    ch.groundBounce = {0.28f, 0.2f, 0.2f};
    ch.exposure = 1.35f;
    ch.grade = {1.02f, 1.0f, 1.0f};
    ch.groundA = "ground_petals";
    ch.groundB = "ground_grass";
    ch.tileA = 2.4f;
    ch.tileB = 2.4f;
    ch.tintB = {0.95f, 1.0f, 0.9f};
    ch.blendScale = 0.06f;
    ch.blendBias = 0.7f;
    ch.hillAmp = 3.5f;
    ch.bumpAmp = 0.6f;
    ch.rockLo = 6.f;
    ch.rockHi = 9.f;
    ch.rainChance = 0.3f;
    ch.fireflies = true;           // optional: drifting petals particle would suit it even better
    ch.scatter = {
        {"cherry_", 32, 7, 55, 0.9f, 1.3f, 0.06f, 3.5f, 0.05f, 0.45f, {0.97f, 0.97f, 0.97f}, {1.05f, 1.03f, 1.03f}},
        {"af_oak_", 6, 14, 55, 0.9f, 1.2f, 0.06f, 2.5f, 0.04f, 0.55f, {0.95f, 1.0f, 0.9f}, {1.05f, 1.05f, 1.0f}},
        {"bush_", 24, 5, 45, 0.7f, 1.1f, 0.4f, 0.8f, 0.07f, 0.5f},
        {"grass_", 9000, 2.5f, 40, 1.0f, 2.25f, 0, 0.15f, 0.08f, 0.35f, {0.9f, 1.0f, 0.85f}, {1.05f, 1.1f, 0.95f}},
        {"fern_", 30, 4, 40, 0.7f, 1.1f, 0, 0.4f, 0.12f, 0.5f},
        {"rock_moss_", 10, 8, 45, 0.5f, 1.1f, 0.6f, 1.0f, 0, 0.5f, W, W, 0.15f, 1, false, true},
    };
    out.push_back(ch);

    // ---- SWAMP: warm, very wet. Weeping willows over dark mud, reeds and cattails, lily pads, murky light
    Biome sw;
    sw.id = "swamp";
    sw.title = "SWAMP";
    sw.temp = 0.62f; sw.moist = 0.93f;
    sw.mapColor = {0.28f, 0.36f, 0.2f};
    sw.sky = "murk";
    sw.skySunLiftDeg = 5;
    // The swamp was the darkest biome lit the dimmest. Its ground albedo is the lowest in the game
    // (linear 0.056 vs plains grass 0.089) and it was the only biome with no `tintA` at all, while also
    // sitting below every other biome's exposure - so the dimmest light landed on the darkest surface.
    // Measured on the rendered frames: murk-sky swamp frames come out at mean luma 0.266 against forest
    // 0.395, and a close-up of the ground lands at V p50 0.106 with 82% of pixels under 0.15. That is
    // not moody, that is broken. Raised light and a warmer, higher sun so the rot has something to
    // sculpt; the darkness is now in the colour, which is where it belongs.
    sw.sunElevationDeg = 32;
    sw.sunColor = {1.0f, 0.86f, 0.64f};
    sw.sunIntensity = 3.1f;
    sw.ambientSky = 1.7f;
    // ambientGround 0.6 was the highest in the file applied to the darkest bounce, so shadowed mud got
    // almost no fill from above and the whole biome read as one flat dark value.
    sw.ambientGround = 0.44f;
    sw.groundBounce = {0.20f, 0.24f, 0.15f};
    sw.exposure = 1.62f;
    sw.grade = {1.04f, 1.0f, 0.93f};
    sw.skySat = 1.25f;              // murk's near-grey horizon: a little saturation buys the mood back
    sw.fogTint = {0.74f, 0.82f, 0.84f};  // cool, tinted haze instead of an achromatic white wall
    // Haze closes in early here. At the 190 m default the whole gradient sat inside 0.13 deg of screen,
    // so it graded nothing; at 45 m the midground actually separates from the far treeline and the rot
    // feels like it surrounds you. hazeEnd stays at 235, inside the 256 m stream radius.
    sw.hazeStart = 45.f;
    sw.hazeEnd = 235.f;
    sw.groundA = "ground_mud";
    sw.groundB = "ground_forest";
    sw.tileA = 2.8f;
    sw.tileB = 3.0f;
    // tintA unset meant pure white, i.e. no lift on the darkest layer. tintB was also pushing green
    // (g/r 1.05) which is what turned brown earth olive.
    sw.tintA = {0.98f, 1.02f, 0.86f};
    sw.tintB = {0.85f, 0.86f, 0.66f};
    sw.blendScale = 0.05f;
    sw.blendBias = 0.62f;
    sw.hillAmp = 1.5f;             // flat, with lots of low basins: ask worldgen for many lakes / low base
    sw.bumpAmp = 0.35f;
    sw.base = -0.6f;               // sits low so rivers and lakes spread
    sw.rockLo = 8.f;
    sw.rockHi = 12.f;
    sw.waterShallow = {0.2f, 0.34f, 0.22f};
    sw.waterDeep = {0.04f, 0.12f, 0.10f};
    // 0.6 made the swamp overcast ~60% of the time (overcast = smoothstep(0,0.6,rain)), and wet ground
    // also darkens its diffuse - two multiplicative darkenings on the darkest albedo in the game.
    sw.rainChance = 0.40f;
    sw.fireflies = true;
    sw.scatter = {
        // DENSITY IS STRUCTURE. The old counts made this a meadow with trees, not a swamp: willows at
        // 26 per 110 m map are one per 357 m2, i.e. ~19 m apart, deadtrees one per 1160 m2, and 6000
        // grass tufts at 1.33/m2 carpeting everything. Reed beds at one per 45 m2 are barely there.
        // A swamp reads as a swamp because water and reed walls DOMINATE and the trees stand IN it, so
        // reeds go up ~5x, willows up 3.5x, deadtrees up 5x, and the lawn comes down - the grass was
        // also the thing covering the ground texture the player is supposed to see.
        {"willow_", 90, 8, 55, 0.9f, 1.3f, 0.06f, 4.0f, 0.06f, 0.45f, {0.9f, 0.95f, 0.85f}, {1.05f, 1.05f, 1.0f}},
        // region_moss_ has NO meshes in the pak (`scatterFamily` silently drops a family that resolves
        // to nothing), so this rule has never placed one object. Kept as rock_moss_ which exists.
        {"rock_moss_", 14, 9, 42, 0.6f, 1.2f, 0.68f, 1.4f, 0.12f, 0.5f, {0.88f, 0.95f, 0.82f}, {1.0f, 1.05f, 0.96f}, 0.1f, 0, false, true},
        // Snags are 3D procedural dead trees (stylized_vegetation.deadtree, bark_charred) - the image card
        // was flat baked-lit art and read as a weird billboard, so the swamp takes the wastes' real mesh
        // family (deadtree_0..2 + deadtree_far_ for far chunks) with a murk-grey tint. Like the card rule
        // it keeps keepOut 3.5: a snag on the camera fills the screen; this one frames the view instead.
        {"deadtree_", 40, 8, 55, 0.7f, 1.1f, 0.05f, 3.5f, 0.05f, 0.45f, {0.62f, 0.66f, 0.60f}, {0.82f, 0.86f, 0.78f}},
        // Reed/fern image cards (tools/assets/build_cards.py) stay: thin painted plants read fine as
        // flat cutouts, and the keepOut 2.2 keeps a 1.5 m clump off the camera (a clump in your face
        // fills the screen; framed at distance they make the reed walls).
        {"card_reed", 420, 3, 40, 0.8f, 1.3f, 0, 2.2f, 0.07f, 0.45f, {0.62f, 0.78f, 0.54f}, {0.88f, 0.98f, 0.70f}},
        nearWater({"card_reed", 700, 1, 60, 0.9f, 1.4f, 0, 0.2f, 0, 0.5f, {0.62f, 0.78f, 0.54f}, {0.88f, 0.98f, 0.70f}}, 6.f),
        {"bush_", 60, 5, 45, 0.7f, 1.2f, 0.4f, 0.8f, 0.1f, 0.45f, {0.55f, 0.7f, 0.45f}, {0.8f, 0.9f, 0.6f}},
        {"card_fern", 220, 3, 40, 0.7f, 1.2f, 0, 0.9f, 0.1f, 0.4f, {0.72f, 0.88f, 0.62f}, {0.92f, 1.02f, 0.82f}},
        {"grass_", 2500, 2.5f, 38, 1.0f, 1.85f, 0, 0.15f, 0.1f, 0.4f, {0.55f, 0.65f, 0.4f}, {0.8f, 0.9f, 0.55f}},
        {"log", 8, 8, 45, 0.8f, 1.2f, 0.3f, 1.0f, 0, 0.5f, {0.6f, 0.62f, 0.5f}, W, 0.05f, 0, false, true},
    };
    out.push_back(sw);

    // ---- JUNGLE: hot, very wet. Emergent broadleaf giants on buttress roots, monstera and giant ferns
    Biome jg;
    jg.id = "jungle";
    jg.title = "JUNGLE";
    jg.temp = 0.88f; jg.moist = 0.82f;
    jg.mapColor = {0.12f, 0.45f, 0.18f};
    jg.sky = "tropic";
    jg.sunElevationDeg = 58;
    jg.skySunLiftDeg = 4;
    jg.sunColor = {1.0f, 0.95f, 0.82f};
    jg.sunIntensity = 3.0f;
    jg.ambientSky = 1.6f;
    jg.ambientGround = 0.6f;
    jg.groundBounce = {0.12f, 0.2f, 0.1f};
    jg.exposure = 1.35f;
    jg.grade = {0.99f, 1.01f, 0.98f};
    jg.groundA = "ground_jungle";
    jg.groundB = "ground_forest";
    jg.tileA = 2.6f;
    jg.tileB = 2.6f;
    jg.tintB = {0.6f, 0.85f, 0.55f};
    jg.blendScale = 0.06f;
    jg.blendBias = 0.7f;
    jg.hillAmp = 5.f;
    jg.bumpAmp = 0.7f;
    jg.rockLo = 9.f;
    jg.rockHi = 13.f;
    jg.waterShallow = {0.24f, 0.5f, 0.4f};
    jg.waterDeep = {0.04f, 0.18f, 0.2f};
    jg.rainChance = 0.65f;
    jg.scatter = {
        {"jungle_", 40, 8, 55, 0.9f, 1.25f, 0.06f, 5.0f, 0.03f, 0.4f, {0.9f, 0.95f, 0.9f}, {1.05f, 1.05f, 1.0f}},
        {"region_moss_", 12, 10, 52, 0.65f, 1.25f, 0.68f, 1.4f, 0.13f, 0.5f, {0.88f, 0.95f, 0.82f}, {1.0f, 1.05f, 0.96f}, 0.1f, 0, false, true},
        {"palm_", 6, 10, 55, 0.9f, 1.1f, 0.05f, 3.0f, 0, 0.5f, {0.9f, 1.0f, 0.85f}, {1.0f, 1.05f, 0.95f}},
        {"monstera_", 120, 3, 40, 0.8f, 1.4f, 0, 0.3f, 0.07f, 0.45f, {0.7f, 0.85f, 0.7f}, {0.95f, 1.0f, 0.9f}},
        {"giantfern_", 60, 3, 40, 0.8f, 1.3f, 0, 0.3f, 0.07f, 0.45f, {0.75f, 0.9f, 0.75f}, {0.95f, 1.0f, 0.9f}},
        {"fern_", 140, 3, 40, 0.8f, 1.3f, 0, 0.3f, 0.08f, 0.4f, {0.75f, 0.9f, 0.75f}, {1.0f, 1.0f, 0.9f}},
        {"bush_", 20, 5, 45, 0.7f, 1.2f, 0.4f, 0.8f, 0.09f, 0.45f, {0.6f, 0.8f, 0.6f}, {0.8f, 0.95f, 0.7f}},
        {"rock_moss_", 18, 8, 45, 0.5f, 1.2f, 0.6f, 1.0f, 0, 0.5f, W, W, 0.15f, 1, false, true},
        {"log", 8, 8, 45, 0.8f, 1.2f, 0.3f, 1.0f, 0, 0.5f, {0.7f, 0.75f, 0.6f}, W, 0.05f, 0, false, true},
        {"grass_", 9000, 2.5f, 38, 1.1f, 2.5f, 0, 0.15f, 0.1f, 0.45f, {0.6f, 0.8f, 0.5f}, {0.85f, 1.0f, 0.65f}},
    };
    out.push_back(jg);
    return out;
}

}  // namespace

const std::vector<Biome>& biomes() {
    static const std::vector<Biome> all = makeBiomes();
    return all;
}

int biomeIndex(const std::string& id) {
    const auto& all = biomes();
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i].id == id) return (int)i;
    return -1;
}

}  // namespace ash
