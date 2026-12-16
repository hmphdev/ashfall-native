// The world generator: one endless, seeded world, Minecraft style. Everything here is a pure function of
// the seed and a position, so any thread can ask about any place at any time, chunks can be built in any
// order on a worker thread, and the same seed always gives the same world.
//
//   climate   five low-frequency noises: temperature, moisture, continent (sea or land), mountains, ash
//   biomes    picked from the climate, with soft weights where they meet (see BiomeMix)
//   height    a shared landform (sea floor, coast, inland rise, mountain ridges, rivers) plus each biome's
//             own relief, blended by weight; flattened under structures
//   water     one sea level: the sea, lakes in hollows and river channels all fill up to it
//   structures villages, walled cities, outposts, ruins, camps and the old stone shrines, one candidate per
//             cell of a coarse grid; see structures.h for what gets built
//   trails    a seeded graph of dirt trails over the settlements: every village, city, outpost, shrine,
//             ruin and oasis links to its nearest two peers within 700 m (mutual proposals dedup, no
//             node keeps more than three); the centrelines wander on seeded noise, dodge water, steep
//             ground and other places' yards, cross at planarised junctions and read on the world map
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "biome.h"

namespace ash {

constexpr float kChunk = 64.f;    // metres per streamed chunk
constexpr float kSeaLevel = 0.f;  // the sea, lakes and rivers all stand at this height
constexpr float kTrailHalfWidth = 1.5f;  // a dirt trail is 3 m wide
constexpr float kPackedTrailTile = 2.f * (kTrailHalfWidth + 0.4f);  // includes the fading shoulder on each side

struct Climate { float temp, moist, cont, mount, ash; };

// Up to four biomes with weights summing to 1, strongest first.
struct BiomeMix {
    int n = 0;
    int id[4] = {0, 0, 0, 0};
    float w[4] = {0, 0, 0, 0};
    int top() const { return id[0]; }
    float weight(int biome) const {
        for (int i = 0; i < n; ++i)
            if (id[i] == biome) return w[i];
        return 0.f;
    }
};

// Everything the chunk builder wants to know about one spot of ground.
struct Ground {
    float h = 0;      // final height
    float base = 0;   // the landform's base level here (rock and snow thresholds are measured from it)
    float river = 0;  // 0..1: inside a river channel
    // The water surface at this spot: sea level out at sea, and the channel's own elevation for a
    // river. Rivers used to be forced flat to sea level because the world's water was one plane; with
    // a per-spot surface a river can run at its true height, which is what keeps a channel from
    // needing a 25 m trench through a hillside to reach a flat sea. `river` is the mask that decides
    // whether this is the sea or a channel (surfaces blend across the bank).
    float water = 0;
    BiomeMix mix;
};

enum class StructureKind : int { NONE = 0, CAMP, VILLAGE, CITY, OUTPOST, RUINS, OASIS, SHRINE };

struct Structure {
    StructureKind kind = StructureKind::NONE;
    uint32_t seed = 0;
    int64_t id = 0;          // unique per structure (grid + cell)
    float x = 0, z = 0;      // centre
    float radius = 0;        // the ground is flat within this radius (blending out to 1.35x)
    float base = 0;          // ground height of the flat
    int biome = 0;           // biome at the centre
    bool spawn = false;      // the village where the game starts (Ashfall)
    std::string name;
};

const char* structureKindName(StructureKind k);

// The world selftest (headless ASH_WORLDTEST) needs the building blocks below; it ships as the test.
int worldSelftest(uint32_t seed);

// One dirt trail between two structures: the centreline as world-space points (`y` is world z),
// sampled at roughly 1.5 m of arc length from rim to rim, plus what routing and rendering need.
struct TrailEdge {
    int64_t a = 0, b = 0;     // endpoint structure ids (a < b)
    StructureKind ka = StructureKind::NONE, kb = StructureKind::NONE;  // endpoint kinds (routing rigging)
    std::vector<Vec2> poly;   // centreline, ~1.5 m arc-length samples, world space, rim to rim
    float half = 0;           // half width in metres
    std::vector<float> grade; // |dh/dl| per segment (size == poly.size() - 1)
};

// One composed plains moment: an explicit anchor for co-located scatter groups. `recipe` packs the
// group mask in bits 0..2 (bit0 boulder/fern/mushroom core, bit1 flower/clover drift, bit2 grove-edge
// framing; exactly one of 3/5/6/7, and 7 - all three - where the ground crests or a trail bends) and
// the arrangement variant in bits 4..7. `seed` drives the site's own scale, rotation and palette.
// `id` is unique per site (vista grid + cell), so every query and every thread names the same site the
// same way. Sites sit on a triangular lattice, one per eligible cell and never moved off its slot (see
// kVistaCellX in worldgen.cpp), so how often a walker meets one is a property of the grid, not of the
// terrain: an ineligible cell is a hole, and holes are what water, biome blends and yards cause.
struct VistaSite {
    // The largest footprint a site can roll: a chunk has to look this far past its own edges to find
    // every site that reaches into it. Kept in step with kVistaRadiusMax in worldgen.cpp (asserted).
    static constexpr float kMaxRadius = 28.f;
    int64_t id = 0;
    float x = 0, z = 0;            // centre
    float radius = 0;              // footprint radius, 18..28 m
    uint32_t recipe = 0;           // mask | (variant << 4)
    uint32_t seed = 0;             // per-site dressing stream
};

class WorldGen {
public:
    explicit WorldGen(uint32_t seed);
    uint32_t seed() const { return seed_; }

    Climate climate(float x, float z) const;
    BiomeMix biomes(float x, float z) const;
    BiomeMix biomes(const Climate& c) const;
    float height(float x, float z) const { return ground(x, z).h; }
    Ground ground(float x, float z) const;
    // How deep the water is here (<= 0: dry land). Measured against the spot's own surface, not sea
    // level: a lake sits at its spill height and a river at its own elevation, and every caller of
    // this - swimming, spawning, scattering, pathing - means "is there water here", not "is this
    // ground below the sea".
    float waterDepth(float x, float z) const {
        const Ground g = ground(x, z);
        return g.water - g.h;
    }

    // Every structure whose flattened area reaches within `radius` of (x, z).
    void structuresNear(float x, float z, float radius, std::vector<Structure>& out) const;
    // Where the game starts: just outside the spawn village, facing it.
    Vec3 spawn(float* yaw) const;
    const Structure& spawnVillage() const { return spawnVillage_; }
    // The old stone shrines, one per shrine biome (empty slots have kind NONE).
    const std::vector<Structure>& shrines() const { return shrines_; }

    // Top-down colours for the world map: `size` x `size` pixels (ARGB) centred on (cx, cz).
    void mapImage(float cx, float cz, float metresPerPixel, int size, uint32_t* out) const;

    // Every trail edge whose centreline comes within `radius` of (x, z), APPENDED to `out` (the
    // structuresNear convention: callers clear). Pure and order-independent: the same query always
    // returns the same edges with the same bytes, whatever was queried before it or on which thread.
    // `poly` runs from endpoint `a` to endpoint `b`, and `a` is always the lower structure id.
    void trailsNear(float x, float z, float radius, std::vector<TrailEdge>& out) const;
    // Where two trails cross, the crossing is planarised into a junction shared by both edges (both
    // polys carry a vertex there); APPENDS every junction within `radius` of (x, z), deduplicated.
    void trailJunctionsNear(float x, float z, float radius, std::vector<Vec2>& out) const;
    // Distance to the nearest trail centreline; 1e9 when nothing comes within 64 m.
    float trailDistance(float x, float z) const;
    // Every vista site whose composition reaches within `radius` of (x, z), APPENDED to `out` (the
    // structuresNear convention: callers clear). Pure: the same query always returns the same sites in
    // the same order, whatever was queried before it or on which thread.
    void vistasNear(float x, float z, float radius, std::vector<VistaSite>& out) const;

private:
    uint32_t seed_;
    float off_[8][2];                  // per-noise offsets derived from the seed
    std::vector<int> lowland_;         // LOWLAND biomes
    int ocean_ = -1, beach_ = -1, ash_ = -1;
    std::vector<int> mountain_;        // MOUNTAIN biomes
    int64_t spawnCell_ = 0;
    Structure spawnVillage_;
    std::vector<Structure> shrines_;
    std::vector<int64_t> shrineCells_;

    // A shared, lazily-filled memo of a pure function's results, keyed by whatever the function is
    // pure in. One memo per WorldGen (not per thread): the chunk workers all ask about the same
    // region at once, and a trail cell's cost is in building it, not in reading it back. The compute
    // runs with no lock held, so memos may nest (finalTrails -> cappedPartners -> cellStructure) and
    // two threads racing a miss each build the same pure value once; the map keeps the first insert
    // so everyone shares one object. Values are shared_ptrs, so an entry evicted mid-use stays alive
    // until its last reader lets go - no reader can be left holding a dangling reference.
    template <class K, class V, class Map = std::unordered_map<K, std::shared_ptr<const V>>>
    struct Memo {
        Memo() = default;
        explicit Memo(size_t capLimit) : cap(capLimit) {}
        mutable std::mutex mu;
        mutable Map map;
        size_t cap = 1u << 30;
        // Single flight: the compute runs under the lock, so when the four chunk workers ask for the
        // same cold entry at once, one builds it and the rest wait for the result - instead of each
        // building it (which is what the old thread-local caches did, 4x the cold-start work). Safe
        // because the computes nest one way only (finalTrails -> cappedPartners -> pickedPartners,
        // rawVista -> rawTrailFor, trailIndex -> finalTrails): the memo graph is a DAG, so no thread
        // can hold one memo's lock and wait on a memo another thread holds first. cellStructure is
        // NOT one of these - rollCell recurses into cellStructure, and it sits on the per-height-
        // query path - so it keeps the lock-free thread-local cache.
        template <class F>
        std::shared_ptr<const V> get(const K& k, F&& compute) const {
            std::lock_guard<std::mutex> lock(mu);
            auto it = map.find(k);
            if (it != map.end()) return it->second;
            if (map.size() >= cap) map.clear();  // one shared copy, so caps sit at the old per-thread sizes
            std::shared_ptr<const V> v = std::make_shared<const V>(compute());
            return map.emplace(k, std::move(v)).first->second;
        }
    };

    float raw(float x, float z, Ground* g) const;  // height before structures flatten it

    // Scores a possible settlement pad from the ground around it, not from the arbitrary cell slot.
    // The score deliberately includes water access: settlements should have a reason to be here.
    float settlementSiteScore(float x, float z, float footprint) const;
    Structure cellStructure(int grid, int cx, int cz) const;     // grid 0: big (320 m), 1: camps (128 m)
    Structure rollCell(int grid, int cx, int cz) const;          // ...without the cache
    float noise(int i, float x, float z, float freq) const;

    friend int worldSelftest(uint32_t seed);  // the selftest drives the private trail machinery

    // ---- rivers -------------------------------------------------------------------------------
    // A river is a routed polyline from a spring to the sea, not a noise field. The network is built
    // by one deterministic flood over a raster of `land` (see RiverNet), memoized on the seed, and
    // every height query reads it through a per-cell index of its segments - the same shape as the
    // trail index, because it is the same problem: "how far to the nearest line" on the hot path.
    struct RiverSeg { float x0 = 0, y0 = 0, x1 = 0, y1 = 0, h0 = 0, h1 = 0, w0 = 0, w1 = 0, s0 = 0, s1 = 0; };
    struct RiverNet {
        std::vector<RiverSeg> segs;   // every reach, as segments with their bed height and half width
        std::vector<float> lake;      // the water level per raster cell, or kNoLake
        float lakeArea = 0;           // km2, for the diagnostics
        float x0 = 0, z0 = 0;         // the raster's lower corner
        float mpp = 0;                // metres per cell
        int n = 0;                    // cells per side
    };
    // What a spot needs to know about the river passing it.
    struct RiverField {
        float cut = 0;   // 0..1, 1 on the centreline and 0 at the channel's edge
        float bed = 0;   // the bed height at the nearest point of the reach
        float surface = 0;  // the water surface height there
        bool inLake = false;  // a lake covers this spot: no channel carve, the basin is the water
        float lake = 0;       // the lake's water level when inLake
    };
    // The landform alone: `raw` before any river carves it. The router reads this, so a river is in the
    // low ground because the low ground was there first. `base` and `mix` are not river terms.
    float land(float x, float z, float* base, BiomeMix* mix, bool landformOnly = false) const;
    // The carved height, given the landform height at the same spot.
    void carve(float x, float z, float landH, float* h, float* river, float* water) const;
    RiverField riverField(float x, float z) const;
    std::shared_ptr<const RiverNet> riverNet() const;
    mutable Memo<int, RiverNet> riverNetMemo_{8};
    // Per-64 m cell, the reaches whose bank can reach into it - the same index the trail queries use,
    // and for the same reason: `riverField` sits on the per-height-query path, so it may not scan the
    // whole network. Buckets are keyed by the river cell grid id (4), after structures (0/1),
    // trailDistance (2) and the vista grid (3).
    struct RiverBucket { std::vector<int> seg; };
    std::shared_ptr<const RiverBucket> riverBucket(int cx, int cz) const;
    mutable Memo<int64_t, RiverBucket> riverBucketMemo_{4096};

    // Trails, in two cached stages. Stage 1: one raw edge, keyed by its endpoint pair - the rim-to-rim
    // centreline with the ground height at every sample. Stage 2: the edges one structure cell owns
    // (the lower endpoint's cell), with the junction points spliced in where they cross a neighbour's.
    // Both stages are pure functions of the seed, so their memos are shared across the chunk workers:
    // the region around the player is one trail network, not one per thread.
    struct TrailBound { float x0 = 0, x1 = 0, y0 = 0, y1 = 0; };
    struct RawTrail {
        int64_t a = 0, b = 0;           // endpoint ids, a < b
        StructureKind ka = StructureKind::NONE, kb = StructureKind::NONE;
        float half = kTrailHalfWidth;
        std::vector<Vec2> poly;         // rim to rim, ~1.5 m samples (y is world z)
        std::vector<float> h;           // the ground height at each poly point
        std::vector<float> w;           // the water surface at each poly point (sampled with h)
        TrailBound bound;
    };
    struct TrailCell {
        std::vector<TrailEdge> edges;
        std::vector<TrailBound> bounds;  // per-edge bounds, parallel to edges
        std::vector<Vec2> junctions;     // the crossings this cell's edges take part in
    };
    // rawTrailFor's memo value: a trail that failed its water/grade/yard tests is remembered as a
    // miss so it is not rebuilt (the old thread-local cache kept the reason; nothing ever read it).
    struct TrailTry { bool ok = false; RawTrail trail; };
    // One centreline segment of the nearest-trail index (y is world z).
    struct TrailSeg { float x0 = 0, y0 = 0, x1 = 0, y1 = 0; };
    // The shared memos behind the pure functions above and the vista rolls below. Structure rolls
    // keep the old 4096-cell cap, partners 8192, trails 2048, vistas 8192 (one shared copy where the
    // old thread-locals kept up to four).
    mutable Memo<int64_t, std::vector<int64_t>> pickedMemo_{8192}, cappedMemo_{8192};
    mutable Memo<std::pair<int64_t, int64_t>, TrailTry, std::map<std::pair<int64_t, int64_t>, std::shared_ptr<const TrailTry>>> rawTrailMemo_{2048};
    mutable Memo<int64_t, TrailCell> finalMemo_{2048};
    mutable Memo<int64_t, VistaSite> rawVistaMemo_{8192}, cellVistaMemo_{8192};
    mutable Memo<int64_t, std::vector<TrailSeg>> trailIndexMemo_{4096};
    // The places a trail may run between, within `radius` of (x, z).
    void trailNodes(float x, float z, float radius, std::vector<Structure>& out) const;
    // The partners a node may keep a trail to: its nearest two within 700 m, plus whoever counts it
    // among their own nearest two, capped at three and nearest first. Symmetric, so both ends of an
    // edge agree on whether it exists.
    std::shared_ptr<const std::vector<int64_t>> pickedPartners(int64_t nodeId) const;
    std::shared_ptr<const std::vector<int64_t>> cappedPartners(int64_t nodeId) const;
    // The raw edge between two trail nodes, memoized; null when it is not a valid trail (water, too
    // steep, or through another place's yard).
    std::shared_ptr<const RawTrail> rawTrailFor(const Structure& s, const Structure& t) const;
    std::shared_ptr<const TrailCell> finalTrails(const Structure& s) const;
    bool buildRawTrail(const Structure& s, const Structure& t, RawTrail& out,
                       const std::vector<Structure>& all, const char** why = nullptr) const;
    bool resampleTrail(const std::vector<Vec2>& cp, const Structure& s, const Structure& t,
                       RawTrail& out) const;
    float trailHazard(float x, float z, float dx, float dz, const std::vector<Structure>& foreign) const;
    // The points where two edges cross, computed in canonical order (lower endpoint ids first) so both
    // ends derive bit-identical coordinates. Only true crossings count: a shared rim or a mere touch at
    // a vertex is not a junction.
    static void trailCrossings(const RawTrail& e1, const RawTrail& e2, std::vector<Vec2>& junc);
    // Puts `p` - an exact crossing point - into a centreline as a vertex, keeping the samples in order
    // and the heights consistent, so both edges literally pass through the same coordinate.
    static void insertTrailVertex(std::vector<Vec2>& poly, std::vector<float>& h, const Vec2& p);
    // Splices every crossing of `self` with `others` into `e`, collecting the points for the cell.
    static void spliceJunctions(const RawTrail& self, const std::vector<const RawTrail*>& others,
                                TrailEdge& e, std::vector<float>& h, std::vector<Vec2>& junc);

    // Vista sites, also in two cached stages. Stage 1 rolls one cell: its lattice slot, the recipe and
    // radius, then the eligibility test (dry open plains across the whole footprint, clear of every
    // settlement yard) - an ineligible cell carries no site rather than moving off its slot. Stage 2
    // applies the within-sight recipe rule without consulting neighbours: the arrangement variant is a
    // bounded 4x4 periodic function of the cell, and cells sharing a variant are three whole cells
    // apart, so no two sites inside 150 m can share a full recipe. Both stages are pure functions of
    // the seed, so their memos are shared like the trail stages above.
    VistaSite rawVista(int cx, int cz) const;
    VistaSite cellVista(int cx, int cz) const;    // The plan's crest: ground at least 0.8 m above the mean of an 8-point, 12 m ring (unflattened
    // terrain), and the nearest such point within `reach` of a position.
    bool crestAt(float x, float z) const;
    bool crestNear(float x, float z, float reach, Vec2& at) const;
    bool vistaCellBend(int cx, int cz, Vec2& at) const;
};

// The world selftest (headless ASH_WORLDTEST): asserts the trail-graph and vista-site contracts over a
// 3x3 grid of big cells around the spawn village. Returns 0 and prints WORLDTEST PASS when everything
// holds, prints WORLDTEST FAIL <name> with the offending numbers and returns nonzero otherwise.
int worldSelftest(uint32_t seed);

}  // namespace ash
