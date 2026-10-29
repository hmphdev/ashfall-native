// A built biome: static geometry baked into a few vertex batches, colliders, lights and emitters.
#pragma once
#include <string>
#include <vector>

#include "assets.h"
#include "biome.h"
#include "mesh.h"

namespace ash {

struct BoxCollider { float minX, maxX, minZ, maxZ; };
struct CircleCollider { float x, z, r; };

// Additive glow sprite / ground pool vertex (fake bloom that costs almost nothing).
struct GlowVertex {
    float x, y, z;     // billboard centre, or the vertex itself when size == 0
    float cx, cy;      // corner in -1..1 (also the radial UV)
    float size;        // billboard half-size in metres, 0 = world-space quad
    uint8_t r, g, b, a;
    uint8_t flicker, pad0, pad1, pad2;  // 0 steady, 1 fire, 2 lantern
};
static_assert(sizeof(GlowVertex) == 32, "glow layout");

struct SmokeSource { Vec3 pos; float size; };

// Texture slices the procedural builders need, resolved by name from the texture pack.
struct Layers {
    int flat = 0, soft = 0, plaster = 0, beam = 0, planks = 0, shingles = 0, stone = 0, path = 0,
        barkPine = 0, barkOak = 0, ruin = 0;
    std::vector<bool> cutout;  // per slice
};

struct BuildContext {
    const Biome& biome;
    const TexturePak& tex;
    const MeshPak& meshes;
    Layers L;
    Rng rng;
    float rand(float lo, float hi) { return rng.range(lo, hi); }
};

struct World {
    MeshBuilder opaque;    // houses, props, trunks, rocks, hills: one draw call
    MeshBuilder foliage;   // cutout cards: leaves, needles (no culling, alpha test / A2C)
    MeshBuilder grass;     // small cutout scatter (grass, ferns), sorted into cells so far/behind ones skip
    // Clutter: scattered rocks, logs, stumps, scrub (opaque) and bushes (cutout). Every clutter and
    // grass instance carries its own cull distance in its vertex colour alpha (metres / 2); the vertex
    // shader collapses it beyond that, so distant clutter costs no pixels (see kLitVS, uFade).
    MeshBuilder clutter, clutterCut;
    // Static batches are sorted into 10 m cells (by triangle centroid) with conservative bounds, so
    // the renderer frustum-culls each cell and draws visible neighbours as one contiguous range.
    struct Cell { uint32_t first = 0, count = 0; Vec3 lo, hi; };
    std::vector<Cell> opaqueCells, foliageCells, terrainCells, grassCells, clutterCells, clutterCutCells;
    static constexpr float kCell = 10.f;
    MeshBuilder terrain;   // splat-blended ground and the far hills (its own shader mode)
    MeshBuilder water;     // lakes and rivers: colour r = depth below the surface, g = flow speed (raw bytes)
    MeshBuilder decals;    // soft-edged path
    MeshBuilder npc;       // the talking NPC; head weight in the wind byte
    MeshBuilder characters;  // other people standing around, each in its own local space (see people)
    MeshBuilder ember;
    MeshBuilder flames[3];
    std::vector<GlowVertex> halos, pools;
    std::vector<uint16_t> haloIdx, poolIdx;

    std::vector<BoxCollider> boxes;
    std::vector<CircleCollider> circles;
    std::vector<SmokeSource> smoke;
    std::vector<Vec3> fires;  // ember emitters

    // one entry per character in `characters`: where its index range is and how it idles
    struct Person {
        uint32_t first = 0, count = 0;  // index range in `characters`
        uint32_t lodFirst = 0, lodCount = 0;  // the light version used at distance (= full if none)
        Vec3 pos;
        float yaw = 0, headPivotY = 1.5f, chestPivotY = 1.1f, phase = 0;
        std::string name;  // pack mesh name; the app keys personas on "<biome>/<name>"
    };
    std::vector<Person> people;

    bool hasNpc = false, hasFire = false;
    Vec3 npcPos{3.4f, 0.f, 2.6f};
    float npcYaw = 0;
    float npcHeadPivotY = 1.5f, npcChestPivotY = 1.1f;
    Vec3 firePos{-1.4f, 0.f, -1.8f};
    Vec3 lightPos[2] = {{-1.4f, 0.9f, -1.8f}, {5.0f, 2.2f, 4.0f}};
    Vec3 lightColor[2] = {{1.0f, 0.54f, 0.24f}, {1.0f, 0.7f, 0.42f}};
    float lightRadius[2] = {7, 9};
    float lightPower[2] = {1, 1};  // multiplies the per-frame flicker intensity
    int lightKind[2] = {0, 0};     // 0 off, 1 fire flicker, 2 lantern flicker

    const Biome* biome = nullptr;
    int terrainB = 0, glowLayer = 0, capLayer = -1, rippleLayer = 0;

    void build(const Biome& b, const TexturePak& tex, const MeshPak& meshes);
    float height(float x, float z) const;
    // Metres from the nearest shore (negative = in the water) and that water's surface height.
    float shoreDistance(float x, float z, float* level = nullptr) const;
    // How deep the water is here (<= 0: dry ground).
    float waterDepth(float x, float z) const;

    // ---- used by biome layouts ----
    void addBox(float x, float z, float hx, float hz) { boxes.push_back({x - hx, x + hx, z - hz, z + hz}); }
    void addCircle(float x, float z, float r) { circles.push_back({x, z, r}); }
    void addHalo(Vec3 p, Vec3 color, float size, float intensity, int flicker);
    void addPool(const Mat4& xf, float sx, float sz, Vec3 color, float intensity, int flicker);
    // Places a pack mesh: trunks/rocks go to the opaque batch, cutout cards to the foliage batch.
    void place(const PakMesh& m, const Mat4& xf, const Layers& L, Vec3 tint = {1, 1, 1}, float wind = 1.f);
    bool place(BuildContext& c, const char* name, float x, float z, float rotY, float scale, float collide = 0.f,
               float lift = 0.f);
    bool blocked(float x, float z, float pad) const;
    float pathDistance(float x, float z) const;

    void buildHouse(BuildContext& c, float x, float z, float rot, bool lit, bool chimney, float w = 4.4f,
                    float d = 4.9f, float h = 2.8f, float roofH = 1.75f);
    void buildFence(BuildContext& c, float x1, float z1, float x2, float z2);
    void makeFire(BuildContext& c, Vec3 pos, int lightSlot, float scale = 1.35f);
    void makeLantern(BuildContext& c, float x, float z);
    void makeWoodpile(BuildContext& c, float x, float z, float rot);
    void makeRuinWall(BuildContext& c, Vec3 a, Vec3 b, float height, float thick, float seed);
    void addCharacter(BuildContext& c, const char* name, float x, float z, float yaw);
    // A traveller's camp: a small fire, a log to sit on, a pack, and the person standing by it.
    void makeCamp(BuildContext& c, const char* person, float x, float z, float faceYaw);

private:
    void makeTerrain(BuildContext& c);
    void makePath(BuildContext& c);
    void makeHills(BuildContext& c);
    void makeWater(BuildContext& c);
    float naturalHeight(float x, float z) const;  // before lakes and rivers are carved in
    float carve(float x, float z, float h) const;
    float lakeRadius(int i, float x, float z) const;  // the lake's (wobbly) shore radius towards x, z
    struct LakeW { float x, z, r, depth, level; };
    std::vector<LakeW> lakes_;
    // Rivers, creeks and streams: a polyline flowing from the first point to the last, with the water
    // surface (never rising downstream) and half width at every sample.
    struct Channel {
        std::vector<Vec3> pts;       // x, arc length (m), z
        std::vector<float> level, width;
        float depth = 1.4f, flow = 0.55f;
    };
    struct ChannelHit { float d = 1e9f, w = 0, level = 0, along = 0, slope = 0; };  // nearest point on one channel
    static constexpr int kMaxChannels = 8;
    std::vector<Channel> channels_;
    std::vector<std::vector<uint32_t>> chanGrid_;  // 6 m cells: channel << 16 | segment
    void genWater();  // places lakes in basins, rivers and streams along the terrain's descent
    void indexChannels();
    void nearChannels(float x, float z, ChannelHit* hits) const;  // hits[kMaxChannels]
    void scatter(BuildContext& c, const ScatterRule& r);
    void makeNpc(BuildContext& c);
    static void sortCells(MeshBuilder& mb, std::vector<Cell>& cells);
    MeshBuilder* cutoutTarget_ = &foliage;  // where place() sends cutout triangles
    MeshBuilder* opaqueTarget_ = &opaque;   // ...and opaque ones
    static void headAndChest(const PakMesh& m, float& head, float& chest);
    std::vector<Vec3> pathPts_;
    std::vector<CircleCollider> scatterKeep_;  // big scatter items, for keepOut
};

}  // namespace ash
