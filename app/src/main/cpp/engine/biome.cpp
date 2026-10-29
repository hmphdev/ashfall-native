#include "biome.h"

#include "world.h"

namespace ash {

namespace {

void villageLayout(World& w, BuildContext& c) {
    w.buildHouse(c, 7.2f, 0, -PI / 2, true, true);
    w.buildHouse(c, -7.2f, 0, PI / 2, true, true);
    w.buildHouse(c, -6.5f, 9, PI / 2, false, false);
    w.buildHouse(c, 6.5f, 9, -PI / 2, true, true);
    w.buildHouse(c, 0, -13, 0, true, true, 5.2f, 5.2f, 3.0f, 1.9f);
    w.buildFence(c, -3.15f, 15.5f, -3.15f, 10.5f);
    w.buildFence(c, 3.15f, 14.0f, 3.15f, 9.5f);

    w.makeFire(c, {-1.4f, 0, -1.8f}, 0);
    w.makeLantern(c, 4.6f, 4.0f);

    // yard props around the houses
    w.place(c, "barrel", 5.6f, 1.2f, 0.3f, 1.0f, 0.9f);
    w.place(c, "barrel", 6.1f, 1.95f, 1.7f, 0.9f, 0.9f);
    w.place(c, "barrel", -5.6f, 1.3f, 2.2f, 1.0f, 0.9f);
    w.place(c, "bucket", 5.05f, 0.55f, 0.6f, 1.0f, 0.8f);
    w.place(c, "basket", -4.9f, 2.1f, 1.1f, 1.1f, 0.6f);
    w.place(c, "crate", -5.6f, -1.6f, 0.3f, 1.0f, 0.8f);
    w.place(c, "crate", -5.5f, -1.55f, 0.95f, 0.8f, 0.f, 0.5f);
    w.place(c, "bench", -2.9f, -0.2f, 0.25f + PI, 1.15f, 0.8f);
    w.place(c, "bench", 0.8f, -3.9f, -0.6f, 1.15f, 0.8f);
    w.makeWoodpile(c, -9.9f, -2.4f, 0.f);
    w.place(c, "stump", -8.6f, -0.6f, 0.4f, 0.55f, 0.6f);
    if (const PakMesh* axe = c.meshes.find("axe"))
        w.place(*axe, Mat4::translation({-8.6f, w.height(-8.6f, -0.6f) + 0.42f, -0.6f}) * Mat4::rotY(1.1f) *
                Mat4::rotX(0.35f), c.L);
    w.place(c, "log", 11.5f, 6.0f, 0.4f, 1.0f, 0.4f);
    w.place(c, "branches", -11.0f, 5.5f, 1.2f, 0.9f);
    w.place(c, "boulder", 12.0f, -4.0f, 0.7f, 1.3f, 0.6f);
    w.place(c, "boulder", -13.5f, 1.0f, 2.1f, 1.0f, 0.6f);
    w.npcPos = {3.4f, 0.f, 2.6f};
    w.addCharacter(c, "pip", -2.4f, 6.4f, 2.4f);
    w.addCharacter(c, "sael", 5.3f, 6.0f, -2.2f);
    w.addCharacter(c, "kai", -3.2f, 1.0f, 0.6f);
}

void wastesLayout(World& w, BuildContext& c) {
    // a burnt-out chapel around a brazier, with a second fire further up the road
    w.makeRuinWall(c, {-6, 0, -4}, {-6, 0, 6}, 3.6f, 0.7f, 1.0f);
    w.makeRuinWall(c, {6, 0, -4}, {6, 0, 4}, 3.2f, 0.7f, 2.0f);
    w.makeRuinWall(c, {-6, 0, -5}, {-1.6f, 0, -5}, 4.2f, 0.7f, 3.0f);
    w.makeRuinWall(c, {1.6f, 0, -5}, {6, 0, -5}, 2.8f, 0.7f, 4.0f);
    w.makeRuinWall(c, {-14, 0, -12}, {-9, 0, -16}, 2.4f, 0.6f, 5.0f);
    w.makeRuinWall(c, {10, 0, 10}, {15, 0, 7}, 2.0f, 0.6f, 6.0f);
    w.makeRuinWall(c, {-12, 0, 12}, {-8, 0, 15}, 1.6f, 0.6f, 7.0f);
    w.makeFire(c, {0.0f, 0, -1.0f}, 0, 1.5f);
    w.makeFire(c, {1.5f, 0, -16.0f}, 1, 1.2f);
    w.lightColor[1] = {1.0f, 0.42f, 0.16f};
    w.lightRadius[1] = 8;
    w.place(c, "log", 3.5f, 4.5f, 1.2f, 1.0f, 0.4f);
    w.place(c, "log", -9.0f, 8.0f, 2.6f, 1.1f, 0.4f);
    w.place(c, "stump", 9.0f, -8.0f, 0.4f, 0.7f, 0.6f);
    w.addCharacter(c, "rook", 1.8f, 2.4f, 2.8f);
}

// Wild biomes: one traveller camped near where you arrive (the spawn is at 0, 18 facing -z), so every
// place has someone to talk to.
std::function<void(World&, BuildContext&)> camp(const char* person) {
    // facing the spawn point
    return [person](World& w, BuildContext& c) { w.makeCamp(c, person, 6.5f, 7.0f, -0.53f); };
}

// A scatter rule that only grows within `metres` of a shore (oasis palms' stand-ins, river banks).
ScatterRule nearWater(ScatterRule r, float metres) {
    r.nearWater = metres;
    return r;
}

std::vector<Biome> makeBiomes() {
    std::vector<Biome> out;
    const Vec3 W{1, 1, 1};

    // ---- PLAINS: rolling summer meadow under a deep blue sky, copses of oaks, a river and a pond
    Biome p;
    p.id = "plains";
    p.title = "PLAINS";
    p.sky = "day";
    p.skyScale = 1.0f;
    p.sunElevationDeg = 40;
    p.skySunLiftDeg = 4;
    p.sunColor = {1.0f, 0.94f, 0.84f};
    p.sunIntensity = 3.3f;
    p.ambientSky = 1.25f;
    p.ambientGround = 0.55f;
    p.groundBounce = {0.22f, 0.24f, 0.14f};
    p.fogDensity = 0.f;
    p.exposure = 1.3f;
    p.grade = {1.0f, 1.0f, 1.0f};
    p.groundA = "ground_grass";
    p.groundB = "ground_forest";
    p.path = "path_dirt";
    p.tileA = 2.4f;
    p.tileB = 3.0f;
    p.tintA = {0.95f, 1.0f, 0.86f};
    p.blendScale = 0.06f;
    p.blendBias = 0.72f;
    p.flatRadius = 22;
    p.hillAmp = 3.5f;
    p.bumpAmp = 0.6f;
    p.rockLo = 3.f;
    p.rockHi = 6.f;
    p.hillTint = {0.62f, 0.72f, 0.5f};
    p.water.seed = 1;
    p.water.rivers = 1;       // a meandering river, one tributary, a pond in a dip
    p.water.streams = 1;
    p.water.lakes = 1;
    p.water.riverWidth = 3.6f;
    p.water.meander = 4.f;
    p.water.lakeRadius = 7;
    p.water.lakeMin = 30; p.water.lakeMax = 52;
    p.rainChance = 0.35f;
    p.scatter = {
        {"oak_", 22, 14, 60, 0.9f, 1.25f, 0.06f, 2.5f, 0.04f, 0.55f, {0.9f, 0.95f, 0.85f}, {1.05f, 1.05f, 1.0f}},
        {"bush_", 40, 6, 50, 0.7f, 1.2f, 0.4f, 0.8f, 0.07f, 0.5f},
        {"pine_far_", 60, 70, 95, 1.0f, 1.5f, 0, 1.5f, 0, 0.5f, {0.7f, 0.75f, 0.7f}, {0.85f, 0.9f, 0.85f}},
        {"rock_set_", 12, 10, 50, 0.6f, 1.3f, 0.6f, 1.0f, 0, 0.5f, W, W, 0.15f, 1, false, true},
        {"boulder", 6, 15, 55, 0.7f, 1.5f, 0.6f, 1.5f, 0, 0.5f, {0.85f, 0.85f, 0.82f}, W, 0.2f, 0, false, true},
        {"grass_", 3000, 2.5f, 44, 0.75f, 1.3f, 0, 0.15f, 0.08f, 0.32f, {0.88f, 0.95f, 0.8f}, {1.05f, 1.1f, 0.95f}},
        nearWater({"bush_", 14, 4, 60, 0.6f, 1.0f, 0.4f, 0.6f}, 5.f),
        nearWater({"fern_", 40, 4, 60, 0.8f, 1.3f, 0, 0.3f}, 3.5f),
    };
    p.layout = camp("pip");
    out.push_back(p);

    // ---- DESERT: bleached sky, dunes and layered sandstone, saguaros, dry scrub, one oasis
    Biome d;
    d.id = "desert";
    d.title = "DESERT";
    d.sky = "arid";
    d.skyScale = 1.0f;
    d.sunElevationDeg = 50;
    d.skySunLiftDeg = 4;
    d.sunColor = {1.0f, 0.92f, 0.78f};
    d.sunIntensity = 3.6f;
    d.ambientSky = 1.1f;
    d.ambientGround = 0.75f;
    d.groundBounce = {0.36f, 0.27f, 0.16f};
    d.fogDensity = 0.f;
    d.exposure = 1.15f;
    d.grade = {1.02f, 1.0f, 0.96f};
    d.groundA = "sand";
    d.groundB = "sandstone";
    d.path = "";
    d.tileA = 3.0f;
    d.tileB = 4.0f;
    d.blendScale = 0.05f;
    d.blendBias = 0.78f;
    d.rockLo = 3.f;
    d.rockHi = 6.f;
    d.slopeRock = 0.45f;
    d.flatRadius = 18;
    d.hillAmp = 7.f;
    d.bumpAmp = 1.2f;
    d.hillTint = {0.95f, 0.82f, 0.62f};
    d.farHills = 1.4f;
    d.water.seed = 2;         // one oasis pond in the lowest ground near the clearing
    d.water.lakes = 1;
    d.water.lakeRadius = 6.5f;
    d.water.lakeMin = 20; d.water.lakeMax = 42;
    d.water.lakeHigh = -1;
    d.waterShallow = {0.25f, 0.66f, 0.58f};
    d.waterDeep = {0.04f, 0.26f, 0.32f};
    d.rainChance = 0.f;
    const Vec3 sandLo{0.85f, 0.62f, 0.45f}, sandHi{1.0f, 0.78f, 0.58f};
    d.scatter = {
        {"cactus_", 45, 8, 65, 0.8f, 1.25f, 0.5f, 1.5f, 0, 0.5f, {0.9f, 0.95f, 0.9f}, W},
        {"scrub_", 50, 5, 60, 0.8f, 1.4f, 0, 0.6f, 0, 0.5f, {0.85f, 0.75f, 0.6f}, {1.0f, 0.9f, 0.75f}, 0, 0.3f},
        {"boulder", 16, 10, 60, 0.8f, 2.4f, 0.6f, 1.5f, 0, 0.5f, sandLo, sandHi, 0.25f, 0, false, true},
        {"rock_set_", 24, 6, 60, 0.6f, 1.6f, 0.6f, 1.0f, 0, 0.5f, sandLo, sandHi, 0.15f, 0, false, true},
        {"grass_", 500, 3, 44, 0.5f, 0.9f, 0, 0.2f, 0.1f, 0.5f, {0.75f, 0.6f, 0.32f}, {0.95f, 0.78f, 0.42f}, 0, 0.6f},
        nearWater({"bush_", 16, 1, 60, 0.7f, 1.2f, 0.4f, 0.6f}, 5.f),
        nearWater({"grass_", 300, 1, 60, 0.7f, 1.2f, 0, 0.1f}, 6.f),
        nearWater({"fern_", 24, 1, 60, 0.8f, 1.3f, 0, 0.2f}, 3.f),
    };
    d.layout = camp("sael");
    out.push_back(d);

    // ---- MOUNTAINS: alpine meadow in a ring of ridged granite peaks with snow caps, a glacial lake
    Biome m;
    m.id = "mountains";
    m.title = "MOUNTAINS";
    m.sky = "day";
    m.skyScale = 1.0f;
    m.sunElevationDeg = 32;
    m.skySunLiftDeg = 4;
    m.sunColor = {1.0f, 0.93f, 0.82f};
    m.sunIntensity = 3.3f;
    m.ambientSky = 1.25f;
    m.ambientGround = 0.5f;
    m.fogDensity = 0.f;
    m.exposure = 1.3f;
    m.grade = {1.0f, 1.0f, 1.0f};
    m.groundA = "ground_grass";
    m.groundB = "rock_cliff";
    m.path = "";
    m.tileA = 2.6f;
    m.tileB = 4.0f;
    m.tintA = {0.85f, 0.92f, 0.72f};
    m.blendScale = 0.08f;
    m.blendBias = 0.75f;
    m.rockLo = 10.f;
    m.rockHi = 18.f;
    m.slopeRock = 0.55f;
    m.flatRadius = 14;
    m.hillAmp = 7.f;
    m.bumpAmp = 0.8f;
    m.ridgeAmp = 34.f;
    m.farHills = 3.2f;
    m.cap = "snow";
    m.capLine = 26.f;
    m.hillTint = {1.0f, 1.0f, 1.0f};
    m.water.seed = 3;         // a glacial lake in a high basin, fed by a stream off the peaks
    m.water.lakes = 1;
    m.water.lakeStreams = 1;
    m.water.streams = 1;
    m.water.lakeRadius = 10; m.water.lakeDepth = 2.2f;
    m.water.lakeMin = 24; m.water.lakeMax = 50;
    m.water.lakeHigh = 1;
    m.waterShallow = {0.26f, 0.60f, 0.66f};
    m.waterDeep = {0.03f, 0.16f, 0.30f};
    m.rainChance = 0.4f;
    m.scatter = {
        {"pine_", 70, 14, 60, 0.8f, 1.2f, 0.05f, 2.2f, 0.05f, 0.45f, {0.9f, 0.9f, 0.9f}, {1.05f, 1.05f, 1.0f}},
        {"fir_", 40, 14, 60, 0.9f, 1.2f, 0.05f, 2.2f, 0.05f, 0.45f},
        {"pine_far_", 130, 55, 95, 1.0f, 1.5f, 0, 1.5f, 0, 0.5f, {0.7f, 0.72f, 0.7f}, {0.9f, 0.92f, 0.88f}},
        {"rock_set_", 40, 8, 60, 0.6f, 1.5f, 0.6f, 1.0f, 0, 0.5f, {0.8f, 0.82f, 0.85f}, W, 0.15f, 0, false, true},
        {"boulder", 22, 10, 60, 0.8f, 2.2f, 0.6f, 1.5f, 0, 0.5f, {0.8f, 0.82f, 0.85f}, W, 0.2f, 0, false, true},
        {"grass_", 2000, 2, 42, 0.6f, 1.1f, 0, 0.15f, 0.1f, 0.4f, {0.82f, 0.9f, 0.7f}, {1.0f, 1.0f, 0.85f}},
        {"fern_", 30, 4, 40, 0.7f, 1.1f, 0, 0.4f, 0.12f, 0.5f},
        nearWater({"bush_", 15, 2, 60, 0.6f, 1.0f, 0.4f, 0.6f}, 6.f),
    };
    m.layout = camp("rook");
    out.push_back(m);

    // ---- SNOWY MOUNTAINS: deep snow, snow-laden pines, bare rock on the steep faces, falling snow
    Biome s;
    s.id = "snowy_mountains";
    s.title = "SNOWY MOUNTAINS";
    s.sky = "cold";
    s.skyScale = 1.0f;
    s.sunElevationDeg = 14;
    s.skySunLiftDeg = 5;
    s.sunColor = {1.0f, 0.86f, 0.74f};
    s.sunIntensity = 2.9f;
    s.ambientSky = 1.35f;
    s.ambientGround = 0.8f;
    s.groundBounce = {0.5f, 0.55f, 0.62f};
    s.fogDensity = 0.f;
    s.exposure = 1.05f;
    s.grade = {0.98f, 1.0f, 1.03f};
    s.groundA = "snow";
    s.groundB = "rock_cliff";
    s.path = "";
    s.tileA = 3.0f;
    s.tileB = 4.0f;
    s.tintB = {0.85f, 0.88f, 0.95f};
    s.blendScale = 0.07f;
    s.blendBias = 0.85f;
    s.rockLo = 60.f;
    s.rockHi = 80.f;
    s.slopeRock = 0.6f;
    s.flatRadius = 14;
    s.hillAmp = 6.f;
    s.bumpAmp = 0.7f;
    s.ridgeAmp = 30.f;
    s.farHills = 3.4f;
    s.cap = "snow";
    s.capLine = 6.f;
    s.hillTint = {1.0f, 1.0f, 1.0f};
    s.snow = true;
    s.rainChance = 0.55f;
    s.scatter = {
        {"snowpine_", 90, 13, 60, 0.8f, 1.2f, 0.05f, 2.2f, 0.05f, 0.42f},
        {"snowpine_far_", 140, 55, 95, 1.0f, 1.5f, 0, 1.5f, 0, 0.5f, {0.85f, 0.87f, 0.9f}, W},
        {"rock_set_", 30, 8, 60, 0.6f, 1.5f, 0.6f, 1.0f, 0, 0.5f, {0.72f, 0.75f, 0.82f}, {0.9f, 0.92f, 1.0f}, 0.15f, 0, false, true},
        {"boulder", 14, 10, 60, 0.8f, 2.0f, 0.6f, 1.5f, 0, 0.5f, {0.72f, 0.75f, 0.82f}, {0.9f, 0.92f, 1.0f}, 0.25f, 0, false, true},
        {"grass_", 250, 3, 40, 0.5f, 0.8f, 0, 0.2f, 0.12f, 0.6f, {0.7f, 0.66f, 0.52f}, {0.86f, 0.8f, 0.62f}, 0.05f, 0.7f},
    };
    s.layout = camp("kai");
    out.push_back(s);

    // ---- FOREST: mixed oak and pine wood in golden afternoon light, ferns, a still lake
    Biome f;
    f.id = "forest";
    f.title = "FOREST";
    f.sky = "golden";
    f.skyScale = 1.05f;
    f.sunElevationDeg = 22;
    f.skySunLiftDeg = 5;
    f.sunColor = {1.0f, 0.82f, 0.58f};
    f.sunIntensity = 3.2f;
    f.ambientSky = 1.35f;
    f.ambientGround = 0.5f;
    f.fogDensity = 0.f;
    f.exposure = 1.4f;
    f.grade = {1.02f, 1.0f, 0.97f};
    f.groundA = "ground_forest";
    f.groundB = "ground_grass";
    f.path = "path_dirt";
    f.tileA = 2.6f;
    f.tileB = 2.6f;
    f.tintB = {0.95f, 1.0f, 0.9f};
    f.blendScale = 0.06f;
    f.blendBias = 0.6f;
    f.rockLo = 5.f;
    f.rockHi = 9.f;
    f.flatRadius = 12;
    f.hillAmp = 4.f;
    f.bumpAmp = 0.6f;
    f.hillTint = {0.45f, 0.55f, 0.38f};
    f.water.seed = 4;         // a lake in a hollow with a stream running into it
    f.water.lakes = 1;
    f.water.lakeStreams = 1;
    f.water.streams = 1;
    f.water.lakeRadius = 8; f.water.lakeDepth = 1.8f;
    f.water.lakeMin = 22; f.water.lakeMax = 48;
    f.rainChance = 0.45f;
    f.scatter = {
        {"oak_", 40, 9, 55, 0.9f, 1.3f, 0.06f, 2.0f, 0, 0.5f, {0.88f, 0.92f, 0.85f}, {1.05f, 1.05f, 1.0f}},
        {"pine_", 70, 12, 60, 0.85f, 1.25f, 0.05f, 2.2f, 0, 0.5f, {0.88f, 0.9f, 0.88f}, {1.05f, 1.05f, 1.0f}},
        {"fir_", 30, 14, 60, 0.9f, 1.2f, 0.05f, 2.2f},
        {"pine_far_", 170, 55, 92, 1.0f, 1.6f, 0, 1.5f, 0, 0.5f, {0.7f, 0.72f, 0.7f}, {0.9f, 0.92f, 0.88f}},
        {"bush_", 70, 5, 45, 0.7f, 1.3f, 0.4f, 0.8f, 0.09f, 0.45f},
        {"rock_moss_", 30, 8, 45, 0.5f, 1.2f, 0.6f, 1.0f, 0, 0.5f, W, W, 0.15f, 1, false, true},
        {"log", 10, 8, 45, 0.8f, 1.2f, 0.3f, 1.0f, 0, 0.5f, W, W, 0.05f, 0, false, true},
        {"stump", 8, 8, 45, 0.6f, 0.9f, 0.4f, 0.8f},
        {"branches", 10, 6, 40, 0.8f, 1.1f, 0, 0.5f},
        {"fern_", 220, 3, 40, 0.7f, 1.3f, 0, 0.3f, 0.1f, 0.4f},
        {"grass_", 1400, 2.5f, 40, 0.7f, 1.2f, 0, 0.15f, 0.08f, 0.5f, {0.85f, 0.9f, 0.8f}, {1.05f, 1.1f, 0.95f}},
    };
    f.layout = camp("sael");
    out.push_back(f);

    // ---- REDWOOD FOREST: giant red trunks, a fern carpet, a creek, warm light high in the crowns
    Biome r;
    r.id = "redwood";
    r.title = "REDWOOD FOREST";
    r.sky = "golden";
    r.skyScale = 1.05f;
    r.sunElevationDeg = 26;
    r.skySunLiftDeg = 5;
    r.sunColor = {1.0f, 0.84f, 0.62f};
    r.sunIntensity = 3.0f;
    r.ambientSky = 1.4f;
    r.ambientGround = 0.5f;
    r.groundBounce = {0.26f, 0.18f, 0.12f};
    r.fogDensity = 0.f;
    r.exposure = 1.45f;
    r.grade = {1.02f, 1.0f, 0.97f};
    r.groundA = "ground_forest";
    r.groundB = "path_dirt";
    r.path = "";
    r.tileA = 2.6f;
    r.tileB = 3.0f;
    r.tintA = {1.0f, 0.86f, 0.76f};
    r.tintB = {0.95f, 0.82f, 0.72f};
    r.blendScale = 0.07f;
    r.blendBias = 0.7f;
    r.flatRadius = 12;
    r.hillAmp = 5.f;
    r.bumpAmp = 0.7f;
    r.rockLo = 6.f;
    r.rockHi = 10.f;
    r.hillTint = {0.42f, 0.5f, 0.36f};
    r.water.seed = 5;         // a creek down the valley, with a side stream joining it
    r.water.rivers = 1;
    r.water.streams = 1;
    r.water.riverWidth = 2.6f;
    r.water.riverDepth = 1.1f;
    r.water.flow = 0.8f;
    r.water.meander = 2.5f;
    r.rainChance = 0.5f;
    r.scatter = {
        {"redwood_", 40, 12, 70, 0.85f, 1.25f, 0.25f, 4.0f, 0, 0.5f, {0.92f, 0.9f, 0.88f}, {1.05f, 1.02f, 1.0f}, 0, 0.4f},
        {"redwood_far_", 70, 60, 95, 1.0f, 1.3f, 0, 3.0f, 0, 0.5f, {0.75f, 0.75f, 0.72f}, {0.9f, 0.9f, 0.88f}, 0, 0.4f},
        {"fir_", 20, 10, 50, 0.6f, 0.9f, 0.05f, 1.5f},
        {"bush_", 30, 5, 45, 0.7f, 1.2f, 0.4f, 0.8f, 0.09f, 0.45f},
        {"rock_moss_", 20, 8, 45, 0.5f, 1.2f, 0.6f, 1.0f, 0, 0.5f, W, W, 0.15f, 1, false, true},
        {"log", 12, 8, 45, 0.9f, 1.4f, 0.3f, 1.0f, 0, 0.5f, {0.85f, 0.7f, 0.62f}, W, 0.05f, 0, false, true},
        {"stump", 6, 8, 45, 0.8f, 1.2f, 0.4f, 0.8f},
        {"fern_", 320, 3, 45, 0.8f, 1.5f, 0, 0.3f, 0.08f, 0.35f},
        {"grass_", 600, 2.5f, 40, 0.7f, 1.1f, 0, 0.15f, 0.1f, 0.5f, {0.85f, 0.88f, 0.75f}, {1.0f, 1.0f, 0.9f}},
    };
    r.layout = camp("kai");
    out.push_back(r);

    // ---- the original two
    Biome v;
    v.id = "village";
    v.title = "ASHFALL VILLAGE";
    v.sky = "dusk";
    v.skyScale = 1.25f;
    v.sunElevationDeg = 20;
    v.sunColor = {1.0f, 0.6f, 0.32f};
    v.sunIntensity = 3.2f;
    v.ambientSky = 1.5f;
    v.ambientGround = 0.55f;
    v.fogDensity = 0.f;  // no fog (particles read this too)
    v.exposure = 1.5f;
    v.groundA = "ground_grass";
    v.groundB = "ground_forest";
    v.path = "path_dirt";
    v.tileA = 2.4f;
    v.tileB = 3.0f;
    v.tintA = {0.92f, 0.95f, 0.85f};
    v.blendScale = 0.07f;
    v.blendBias = 0.62f;
    v.hillTint = {0.55f, 0.6f, 0.5f};
    v.layout = villageLayout;
    v.npc = true;
    v.fireflies = true;
    v.rainChance = 0.3f;
    v.scatter = {
        // near trees around the village, then a dense pine belt, then far low-detail pines
        {"pine_", 26, 13, 30, 0.8f, 1.15f, 0.05f, 2.5f, 0, 0.5f, {0.9f, 0.9f, 0.9f}, {1.05f, 1.05f, 1.0f}},
        {"oak_", 10, 11, 26, 0.85f, 1.15f, 0.06f, 2.5f, 0, 0.5f, {0.9f, 0.92f, 0.88f}, {1.05f, 1.05f, 1.0f}},
        {"fir_", 14, 20, 36, 0.9f, 1.2f, 0.05f, 2.2f},
        {"pine_", 150, 32, 62, 0.9f, 1.4f, 0.05f, 1.8f, 0, 0.5f, {0.8f, 0.82f, 0.8f}, {1.0f, 1.0f, 0.95f}},
        {"pine_far_", 170, 60, 92, 1.0f, 1.6f, 0, 1.5f, 0, 0.5f, {0.7f, 0.72f, 0.7f}, {0.9f, 0.92f, 0.88f}},
        {"bush_", 40, 6, 30, 0.7f, 1.2f, 0.4f, 0.8f, 0.09f, 0.45f},
        {"rock_moss_", 26, 8, 40, 0.5f, 1.1f, 0.6f, 1.0f, 0, 0.5f, {1, 1, 1}, {1, 1, 1}, 0.15f, 1, false, true},
        {"rock_set_", 14, 12, 45, 0.6f, 1.3f, 0.6f, 1.0f, 0, 0.5f, {1, 1, 1}, {1, 1, 1}, 0.15f, 1, false, true},
        {"fern_", 70, 8, 40, 0.7f, 1.2f, 0, 0.4f, 0.12f, 0.5f},
        {"grass_", 2600, 2.5f, 42, 0.75f, 1.25f, 0, 0.15f, 0.1f, 0.38f, {0.85f, 0.9f, 0.8f}, {1.1f, 1.1f, 1.0f}},
    };
    out.push_back(v);

    Biome e;
    e.id = "wastes";
    e.title = "EMBER WASTES";
    e.sky = "ember";
    e.skyScale = 1.1f;
    e.sunElevationDeg = 14;
    e.sunColor = {1.0f, 0.42f, 0.2f};
    e.sunIntensity = 2.4f;
    e.ambientSky = 1.1f;
    e.ambientGround = 0.4f;
    e.groundBounce = {0.3f, 0.12f, 0.06f};
    e.fogDensity = 0.f;
    e.fogTint = {1.1f, 0.85f, 0.75f};
    e.exposure = 1.6f;
    e.grade = {1.04f, 0.98f, 0.93f};
    e.groundA = "ash_ground";
    e.groundB = "ash_rock";
    e.path = "";
    e.glow = "glow_cracks";
    e.glowStrength = 1.6f;
    e.tileA = 3.0f;
    e.tileB = 3.5f;
    e.tintA = {0.62f, 0.6f, 0.58f};
    e.tintB = {0.7f, 0.66f, 0.62f};
    e.flatRadius = 10;
    e.hillAmp = 5.5f;
    e.bumpAmp = 1.0f;
    e.blendScale = 0.09f;
    e.blendBias = 0.5f;
    e.hillTint = {0.42f, 0.36f, 0.33f};
    e.layout = wastesLayout;
    e.ashFall = true;
    e.emberDrift = true;
    e.scatter = {
        {"deadtree_", 60, 9, 60, 0.8f, 1.4f, 0.05f, 2.0f, 0.05f, 0.4f, {0.75f, 0.72f, 0.7f}, {1.0f, 0.95f, 0.9f}},
        {"boulder", 18, 10, 55, 0.8f, 2.2f, 0.6f, 1.5f, 0, 0.5f, {0.6f, 0.55f, 0.52f}, {0.8f, 0.74f, 0.7f}, 0.2f, 0, false, true},
        {"rock_set_", 40, 6, 50, 0.6f, 1.6f, 0.6f, 1.0f, 0, 0.5f, {0.55f, 0.5f, 0.48f}, {0.75f, 0.7f, 0.66f}, 0.15f, 0, false, true},
        {"log", 10, 8, 40, 0.8f, 1.2f, 0.3f, 1.0f, 0, 0.5f, {0.4f, 0.36f, 0.34f}, {0.55f, 0.5f, 0.46f}, 0.05f, 0, false, true},
        {"grass_", 900, 3, 40, 0.5f, 0.9f, 0, 0.2f, 0.12f, 0.55f, {0.45f, 0.38f, 0.3f}, {0.62f, 0.52f, 0.4f}, 0, 0.6f},
    };
    out.push_back(e);
    return out;
}

}  // namespace

const std::vector<Biome>& biomes() {
    static const std::vector<Biome> all = makeBiomes();
    return all;
}

}  // namespace ash
