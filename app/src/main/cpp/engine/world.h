// One chunk of the endless world: a 64 m square of ground with everything standing on it, baked into a
// few vertex batches, plus its colliders, lights, fires and people. Chunks are built on a worker thread
// from the WorldGen (pure, seeded) and handed to the GL thread for upload.
//
// LOD 0 (near) has everything: full trees, clutter, grass, structures, people. LOD 1 (far) is the
// skyline: coarse ground, water, the cheap far versions of the trees and the big landmark buildings.
// Tree positions are the same in both, so swapping a chunk's detail never moves anything.
#pragma once
#include <array>
#include <string>
#include <vector>

#include "assets.h"
#include "biome.h"
#include "cloth.h"
#include "mesh.h"
#include "nav.h"
#include "soft.h"
#include "tail.h"
#include "worldgen.h"

namespace ash {

constexpr int kNearTerrainStep = 2;  // metres between near terrain vertices

// Height on makeTerrain's (i,j)--(i+1,j+1) diagonal. x and z are metres from the
// grid origin: world zero for the collision probe, chunk origin for the built mesh.
template <class GridHeight>
inline float sampleNearTerrain(float x, float z, GridHeight gridHeight) {
    const float fx = x / kNearTerrainStep, fz = z / kNearTerrainStep;
    const int i = (int)std::floor(fx), j = (int)std::floor(fz);
    const float u = fx - i, v = fz - j;
    const float h00 = gridHeight(i, j), h11 = gridHeight(i + 1, j + 1);
    if (v >= u) {
        const float h01 = gridHeight(i, j + 1);
        return h00 + u * (h11 - h01) + v * (h01 - h00);
    }
    const float h10 = gridHeight(i + 1, j);
    return h00 + u * (h10 - h00) + v * (h11 - h10);
}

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
        barkPine = 0, barkOak = 0, ruin = 0, sandstone = 0, linen = 0, wool = 0, leather = 0;
    // Fractal-tree slices, resolved by name in World::build via
    // resolveFractalLayers() (missing names fall back to sibling slices).
    int barkRedwood = 0, barkPalm = 0, barkCherry = 0, barkCharred = 0;
    int leafClump = 0, pineClump = 0, pineSnow = 0, cherryClump = 0, tropicFrond = 0;
    std::vector<bool> cutout;  // per slice
};

struct BuildContext {
    const TexturePak& tex;
    const MeshPak& meshes;
    Layers L;
    Rng rng;
    float rand(float lo, float hi) { return rng.range(lo, hi); }
};

// What a scatter rule's family resolves to in the loaded pak, and how its triangles are batched. The
// uniform scatter and the vista-site cores share it, so both place items the same way.
struct ScatterFamily {
    std::vector<const PakMesh*> full, far, lowFar;  // lowFar: alternate habit, not an extra scatter pass
    std::array<const PakMesh*,3> coverMid{}, coverCard{};  // optional trail study, cached per rule
    int8_t kitFamily = -1;  // optional authored scatter library; indices never choose gameplay placement
    bool small = false;    // ground cover: the grass batch, dropped in far chunks
    bool clutter = false;  // bushes, small rocks, logs: the clutter batches, culled at 35-60 m
    bool blade = false;    // solid thin-blade grass: opaque, two-sided, its own batch
    bool farClutter = false;  // clutter in a far chunk, which draws with the skyline batches
    bool empty() const { return full.empty(); }
};

struct Piece;

// Clips a trail centreline (TrailEdge::poly, `y` is world z) to an axis-aligned rect - one streamed
// chunk's square. Only the chunk's own piece is returned, and a point exactly on a border belongs to
// the chunk that border opens into (the rect is half-open on its max side), so a border-running
// segment is emitted by exactly one of two neighbours. A clip point is computed from its segment's
// endpoints in the polyline's own order, so both chunks sharing that border vertex build it bit
// identically: their ribbons meet edge to edge and no ground point is covered twice.
std::vector<std::vector<Vec2>> clipTrailToRect(const std::vector<Vec2>& poly, float x0, float z0, float x1,
                                               float z1);

// Dense solid-blade grass in a small ring around the player: the per-chunk scatter is capped by
// memory, this is what makes the near field read as a carpet. Built on a worker thread.
void buildGrassRing(const WorldGen& g, const MeshPak& meshes, float x, float z, float radius, uint32_t seed,
                    MeshBuilder& out);

// The fire effect meshes (glowing ember, three flame cones), drawn by the renderer at the nearest fires.
void buildFireFx(int flatLayer, MeshBuilder& ember, MeshBuilder flames[3]);

struct World {
    // ---- identity
    int cx = 0, cz = 0, lod = 0;
    // What the engine asked for (CHUNK_*). CHUNK_MID builds like CHUNK_FULL (lod 0) except that its
    // structures are made with GEO_SIMPLE primitives.
    int detail = 0;
    bool balancedBudget = false;  // visual build policy from the chunk request, independent of detail/placement
    bool fractal = false;         // fractal-tree snapshot this chunk was queued with (job-owned, like bakeKey)
    const WorldGen* gen = nullptr;
    float x0() const { return cx * kChunk; }
    float z0() const { return cz * kChunk; }
    bool owns(float x, float z) const { return x >= x0() && x < x0() + kChunk && z >= z0() && z < z0() + kChunk; }

    MeshBuilder opaque;    // houses, props, trunks, rocks: one draw call
    MeshBuilder foliage;   // cutout cards: leaves, needles (no culling, alpha test / A2C)
    MeshBuilder grass;     // small cutout scatter (ferns, card grass)
    MeshBuilder blades;    // solid thin-blade grass: opaque, no alpha test (see renderer)

    // Clutter: scattered rocks, logs, stumps, scrub (opaque) and bushes (cutout). Every clutter and
    // grass instance carries its own cull distance in its vertex colour alpha (metres / 2); the vertex
    // shader collapses it beyond that, so distant clutter costs no pixels (see kLitVS, uFade).
    MeshBuilder clutter, clutterCut;
    MeshBuilder budgetCasters; // coarse depth-only non-tree scenery, never a colour draw
    // Static batches are sorted into 16 m cells (by triangle centroid) with conservative bounds, so the
    // renderer frustum-culls each cell and draws visible neighbours as one contiguous range.
    // Non-tree cells draw normally. A grouped tree range is submitted only for its selected tier.
    struct Cell { uint32_t first = 0, count = 0; Vec3 lo, hi; int8_t treeGroup = -1; uint8_t treeTier = 0; int8_t coverTier = -1; float coverX = 0, coverZ = 0;
        int8_t kitTier = -1; bool kitLow = false;
        bool showsKit(float x,float z) const {
            if (kitTier<0) return true;
            float dx=coverX-x,dz=coverZ-z,d2=dx*dx+dz*dz;
            float a=kitLow?8.f:14.f,b=kitLow?17.f:34.f;
            return kitTier == (d2<a*a ? 0 : d2<b*b ? 1 : 2);
        }
    };
    std::vector<Cell> opaqueCells, foliageCells, terrainCells, grassCells, bladeCells, clutterCells, clutterCutCells;
    std::vector<Cell> casterCells;
    static constexpr float kCell = 16.f;
    // Ground: splat-blended across up to four texture layers per chunk. Vertex weights for the first
    // three ride in colour alpha, roughness and emissive (the fourth is what's left); the layers and their
    // tile sizes are per-chunk uniforms (see the terrain shader).
    MeshBuilder terrain;
    int terrainLayers[4] = {0, 0, 0, 0};
    float terrainTile[4] = {1, 1, 1, 1};   // metres per repeat of each layer
    int glowSlot = -1;                     // which of the four layers has glowing cracks (-1 none)
    int glowLayer = 0;                     // ...and the crack texture slice
    float glowStrength = 0;
    Vec3 glowColor{1, 0.4f, 0.12f};
    MeshBuilder water;     // sea, lakes, rivers: colour r = depth below the surface, g = flow speed (raw bytes)
    MeshBuilder decals;    // streets and paths
    MeshBuilder characters;  // people standing around, each in its own local space (see people)
    std::vector<GlowVertex> halos, pools;
    std::vector<uint16_t> haloIdx, poolIdx;
    Vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};  // bounds of everything drawn

    std::vector<BoxCollider> boxes;
    std::vector<CircleCollider> circles;
    std::vector<SmokeSource> smoke;
    struct Fire { Vec3 pos; float scale; };
    std::vector<Fire> fires;  // flames and embers are drawn at the nearest few
    struct Light { Vec3 pos, color; float radius = 7, power = 1; int kind = 1; };  // kind 1 fire, 2 lantern
    std::vector<Light> lights;

    // one entry per character in `characters`: where its index range is and how it idles
    struct Person {
        uint32_t first = 0, count = 0;        // index range in `characters`
        uint32_t lodFirst = 0, lodCount = 0;  // the light version used at distance (= full if none)
        uint32_t lod2First = 0, lod2Count = 0;  // the lightest, further out (= the light one if none)
        // a living tail (tail.h): its triangles are the last tailIdx / lodTailIdx indices of each range,
        // left out while the engine draws the simulated one
        std::shared_ptr<const TailRig> tail;
        uint32_t tailIdx = 0, lodTailIdx = 0;
        // living clothes (cloth.h): their triangles are the clothIdx / lodClothIdx indices just before
        // the tail's, cut the same way (cloth is gated tighter than the tail, looser than the chest)
        std::shared_ptr<const ClothRig> cloth;
        uint32_t clothIdx = 0, lodClothIdx = 0;
        // a living chest (soft.h): its triangles are the softIdx / lodSoftIdx indices just before the
        // cloth's, cut the same way (soft is gated tighter than the cloth, so it sits inside it)
        std::shared_ptr<const SoftRig> soft;
        uint32_t softIdx = 0, lodSoftIdx = 0;
        Vec3 pos;
        float yaw = 0, headPivotY = 1.5f, chestPivotY = 1.1f, phase = 0;
        std::string mesh;   // pack mesh name (their look)
        std::string key;    // unique, stable id ("<structure id>:<n>"): the app keys personas on it
        std::string role;   // what they do here ("innkeeper", "gate guard"...)
        std::string place;  // the structure's name
        std::string kind;   // the structure's kind ("village", "city"...)
        int biome = 0;
        bool beast = false;  // wildlife: never a talk target, animated as a whole body
    };
    std::vector<Person> people;

    // a stone shrine in this chunk (at most one); what it is, this world, is for the lore to say
    bool hasShrine = false;
    Vec3 shrinePos;

    enum ChunkDetail : int { CHUNK_FULL = 0, CHUNK_FAR = 1, CHUNK_MID = 2 };
    enum TreeTier : uint8_t { TREE_FULL, TREE_MID, TREE_FAR, TREE_UNSET };
    static constexpr int kTreeSide = 4, kTreeGroups = kTreeSide * kTreeSide;
    using TreeChoices = std::array<uint8_t,kTreeGroups>;
    // Signed blend per group: positive = fading from `choices` to the next coarser tier,
    // negative = fading to the next finer one. Zero means no dither pass is needed.
    using TreeBlend = std::array<float,kTreeGroups>;
    std::array<unsigned,kTreeGroups> treeCount{};
    unsigned staticFarTrees = 0;
    int finestTreeTier() const { return detail == CHUNK_FULL ? TREE_FULL : detail == CHUNK_MID ? TREE_MID : TREE_FAR; }
    // Pass the current frame's forest-budget flag; the default keeps the original LOD bands.
    void selectTreeLods(float cameraX, float cameraZ, TreeChoices& choices, bool budgetBands = false) const;
    // Same choices, plus a short dithered crossfade band around each hysteresis edge.
    void selectTreeLods(float cameraX, float cameraZ, TreeChoices& choices, TreeBlend& blend,
                        bool budgetBands = false) const;
    void build(const WorldGen& g, int cx, int cz, int detail, const TexturePak& tex, const MeshPak& meshes,
               bool balancedBudget = false, bool fractal = false);
    // Ground height. A chunk asks the generator; the engine's probe (enableHeightCache) answers from a
    // cache of the 2 m grid the near terrain mesh is built on, interpolated over the same triangles, so
    // the hundreds of per-frame questions (feet, particles, birds, rain) cost a table lookup and agree
    // with the ground you see.
    float height(float x, float z) const { return hcache_.empty() ? gen->height(x, z) : cachedHeight(x, z); }
    void enableHeightCache() { hcache_.assign(1 << 14, HC{}); }
    void resetHeightCache() { if (!hcache_.empty()) enableHeightCache(); }
    // Metres from the nearest shore (negative = in the water), estimated by sampling; and the level.
    float shoreDistance(float x, float z, float* level = nullptr) const;
    // How deep the water is here (<= 0: dry ground).
    float waterDepth(float x, float z) const { return kSeaLevel - height(x, z); }
    const Biome* biomeAt(float x, float z) const;

    // ---- used by the structure builders ----
    void addBox(float x, float z, float hx, float hz) { boxes.push_back({x - hx, x + hx, z - hz, z + hz}); }
    void addCircle(float x, float z, float r) { circles.push_back({x, z, r}); }
    // A wall of any direction as a row of circles.
    void addSegment(float x1, float z1, float x2, float z2, float r);
    void addHalo(Vec3 p, Vec3 color, float size, float intensity, int flicker);
    void addPool(const Mat4& xf, float sx, float sz, Vec3 color, float intensity, int flicker);
    // Places a pack mesh: trunks/rocks go to the opaque batch, cutout cards to the foliage batch.
    void place(const PakMesh& m, const Mat4& xf, const Layers& L, Vec3 tint = {1, 1, 1}, float wind = 1.f);
    bool place(BuildContext& c, const char* name, float x, float z, float rotY, float scale, float collide = 0.f,
               float lift = 0.f);
    bool blocked(float x, float z, float pad) const;

    void buildHouse(BuildContext& c, float x, float z, float rot, bool lit, bool chimney, float w = 4.4f,
                    float d = 4.9f, float h = 2.8f, float roofH = 1.75f, uint32_t plaster = 0xfff4e6,
                    uint32_t roof = 0xe8e0d8, int style = 0);
    void buildFence(BuildContext& c, float x1, float z1, float x2, float z2);
    void makeFire(BuildContext& c, Vec3 pos, float scale = 1.35f);
    void makeLantern(BuildContext& c, float x, float z);
    void makeWoodpile(BuildContext& c, float x, float z, float rot);
    void makeRuinWall(BuildContext& c, Vec3 a, Vec3 b, float height, float thick, float seed);
    void makeCairn(BuildContext& c, float x, float z, float scale);
    void makeShrine(BuildContext& c, float x, float z, float rot);
    void addCharacter(BuildContext& c, const char* mesh, float x, float z, float yaw);
    void buildPiece(BuildContext& c, const Piece& p, const Structure& s);
    // Picks a character model for a role (prefers models made for it), stable for a given seed.
    static std::string pickCharacter(const MeshPak& meshes, const std::string& role, uint32_t seed);
    // Testing (the headless harness): every person picked from then on wears this mesh ("" = the cast).
    static void setCastOverride(const std::string& mesh);
    // Splits a batch's triangles into square cells so the renderer can frustum-cull them.
    static void sortCells(MeshBuilder& mb, std::vector<Cell>& cells, float cell);
    const NavGrid& nav() const { return nav_; }

private:
    struct DrawTreeTier { const PakMesh *bark, *leaves; };
    struct TreeInstance { DrawTreeTier tier[3]; Mat4 xf; Vec3 tint; float wind; };
    std::array<std::vector<TreeInstance>,kTreeGroups> treeBuild_;  // transient on the world worker only
    // A budget chunk may straddle the stand. Any off-site root keeps its group on original bands.
    std::array<bool,kTreeGroups> keepTreeBands_{};
    void finishTreeGroups();
    // Study only: cache a mid mesh and matching far card for each accepted root.
    struct CoverItem { const PakMesh *mid, *card; Mat4 xf; Vec3 tint; float wind; uint8_t fade; };
    std::vector<CoverItem> studyCoverItems_;
    void finishStudyCover();
    struct KitItem { std::array<const PakMesh*,3> lods; Mat4 xf; Vec3 tint; float wind; uint8_t fade; bool low,plant; };
    std::vector<KitItem> kitBuild_;
    void finishKit();
    void selectTreeLods(float cameraX, float cameraZ, TreeChoices& choices, TreeBlend* blend,
                        bool budgetBands) const;
    NavGrid nav_;
    size_t makeTerrain(BuildContext& c);  // index of the first surface vertex in terrain.verts
    // The dirt trails: seam-safe decal ribbons clipped to this chunk, junction discs and their
    // standing stones. Called for every chunk; far chunks draw only the stones (the decal pass
    // stops at 90 m, so distance readability is the terrain wear's job).
    void makeTrails(BuildContext& c);
    void makeWater(BuildContext& c, const std::vector<Ground>& ground, int terrainQuads, int terrainStep);
    void buildStructures(BuildContext& c);
    void scatter(BuildContext& c, const ScatterRule& r, int biome, int ruleIndex, const std::vector<Structure>& near);
    ScatterFamily scatterFamily(const BuildContext& c, const ScatterRule& r) const;
    bool placeScatterItem(BuildContext& c, const ScatterRule& r, const ScatterFamily& sf, float x, float z,
                          const Ground& g, uint32_t pick, float su, float tu, float rot, float t1, float t2,
                          float farU);
    // Places what a vista site's recipe guarantees (the composition's core), after the uniform scatter.
    void placeSiteCores(BuildContext& c, const std::vector<VistaSite>& sites);
    // The two affinity factors on a scatter rule's acceptance, both pure functions of (x, z): the same
    // item lands in the same place whether its chunk is near, mid or far.
    float siteFactor(const ScatterRule& r, float x, float z) const;
    float trailFactor(const ScatterRule& r, float x, float z) const;
    MeshBuilder* cutoutTarget_ = &foliage;  // where place() sends cutout triangles
    MeshBuilder* opaqueTarget_ = &opaque;   // ...and opaque ones
    static void headAndChest(const PakMesh& m, float& head, float& chest);
    std::vector<CircleCollider> scatterKeep_;  // big scatter items, for keepOut
    struct HC { int32_t ix = INT32_MIN, iz = INT32_MIN; float h = 0; };
    mutable std::vector<HC> hcache_;
    float gridHeight(int ix, int iz) const;
    float cachedHeight(float x, float z) const;
    std::vector<std::pair<Vec3, Vec3>> streets_;  // street segments (for keeping scatter off them)
    float streetDistance(float x, float z) const;
    std::vector<VistaSite> sites_;  // the vista sites reaching into this chunk (for siteFactor)
};

}  // namespace ash
