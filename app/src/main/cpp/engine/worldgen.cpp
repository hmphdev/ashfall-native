#include "worldgen.h"
#include "proc_texture.h"
#include "river_raster_cache.h"
#include "world.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <queue>
#include <set>
#include <thread>
#include <unordered_map>
#include <utility>

// Only the world selftest below uses these; the app builds it out (see worldSelftest).
#if defined(ASH_WORLDTEST)
#include <chrono>
#include <set>
#endif

namespace ash {

namespace {

uint32_t mix32(uint32_t h) {
    h ^= h >> 16; h *= 0x7feb352du;
    h ^= h >> 15; h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}
uint32_t hashCell(uint32_t seed, int grid, int cx, int cz) {
    return mix32(seed ^ mix32((uint32_t)grid * 0x9E3779B1u ^ mix32((uint32_t)cx * 0x85EBCA6Bu ^ mix32((uint32_t)cz * 0xC2B2AE35u))));
}
int64_t cellKey(int grid, int cx, int cz) {
    return ((int64_t)grid << 56) ^ ((int64_t)(uint32_t)cx << 28) ^ (int64_t)(uint32_t)(cz & 0x0FFFFFFF);
}
constexpr float kBigCell = 320.f, kCampCell = 128.f;
float cellSize(int grid) { return grid == 0 ? kBigCell : kCampCell; }

// Distance from (x, z) to the segment a-b. Defined with the trail index below, used by the river
// index above it as well.
float segDist(const Vec2& a, const Vec2& b, float x, float z);

// Stretches 4-octave value noise (which bunches around 0.47) to use most of 0..1.
float stretch(float v, float k = 2.7f) { return clampf((v - 0.47f) * k + 0.5f, 0.f, 1.f); }


std::string makeName(Rng& r, StructureKind k) {
    static const char* a[] = {"Ash", "Bright", "Cold", "Elder", "Fern", "Glen", "Grey", "Hollow", "Iron", "Kings",
                              "Lark", "Mill", "North", "Oak", "Raven", "Red", "Salt", "Silver", "Stone", "Thorn",
                              "West", "Willow", "Wolf", "Amber", "Dun", "Mire", "Hearth", "Pale", "Briar", "Copper"};
    static const char* b[] = {"ford", "wick", "stead", "holm", "by", "ton", "mere", "haven", "fall", "bridge",
                              "gate", "moor", "dale", "crest", "reach", "well", "field", "brook", "hollow", "barrow"};
    std::string n = std::string(a[r.nextU() % (sizeof a / sizeof *a)]) + b[r.nextU() % (sizeof b / sizeof *b)];
    switch (k) {
        case StructureKind::CITY: return n + " " + (r.next() < 0.5f ? "Hold" : "Keep");
        case StructureKind::OUTPOST: return n + " Watch";
        case StructureKind::RUINS: return "Ruins of " + n;
        case StructureKind::OASIS: return n + " Oasis";
        case StructureKind::CAMP: return "a traveller's camp";
        case StructureKind::SHRINE: return "an old stone shrine";
        default: return n;
    }
}

}  // namespace

const char* structureKindName(StructureKind k) {
    switch (k) {
        case StructureKind::CAMP: return "camp";
        case StructureKind::VILLAGE: return "village";
        case StructureKind::CITY: return "city";
        case StructureKind::OUTPOST: return "outpost";
        case StructureKind::RUINS: return "ruins";
        case StructureKind::OASIS: return "oasis";
        case StructureKind::SHRINE: return "shrine";
        default: return "";
    }
}

WorldGen::WorldGen(uint32_t seed) : seed_(seed ? seed : 1) {
    Rng r(mix32(seed_ * 2654435761u + 17u));
    for (auto& o : off_) { o[0] = r.range(-4000.f, 4000.f); o[1] = r.range(-4000.f, 4000.f); }
    const auto& all = ash::biomes();
    for (int i = 0; i < (int)all.size(); ++i) {
        switch (all[i].role) {
            case BiomeRole::LOWLAND: lowland_.push_back(i); break;
            case BiomeRole::MOUNTAIN: mountain_.push_back(i); break;
            case BiomeRole::ASH: ash_ = i; break;
            case BiomeRole::OCEAN: ocean_ = i; break;
            case BiomeRole::BEACH: beach_ = i; break;
        }
    }

    buildRiverNet();  // even the first settlement score needs the completed drainage raster

    // The game starts in a village near the origin: the nearest one in green country if there is one,
    // else any village, else the first dry lowland cell is made into one.
    spawnCell_ = INT64_MIN;
    struct Pick { bool ok = false; int cx = 0, cz = 0; } pick, anyVillage, dry;
    for (int ring = 0; ring <= 10 && !pick.ok; ++ring)
        for (int cz = -ring; cz <= ring; ++cz)
            for (int cx = -ring; cx <= ring; ++cx) {
                if (std::max(std::abs(cx), std::abs(cz)) != ring) continue;
                Structure s = rollCell(0, cx, cz);
                const std::string& id = all[s.biome].id;
                if (s.kind == StructureKind::VILLAGE) {
                    if (!anyVillage.ok) anyVillage = {true, cx, cz};
                    if (!pick.ok && (id == "plains" || id == "forest")) pick = {true, cx, cz};
                }
                if (!dry.ok) {
                    float x = (cx + 0.5f) * kBigCell, z = (cz + 0.5f) * kBigCell;
                    BiomeMix m = biomes(x, z);
                    if (all[m.top()].role == BiomeRole::LOWLAND && raw(x, z, nullptr) > 1.5f) dry = {true, cx, cz};
                }
            }
    Pick at = pick.ok ? pick : anyVillage.ok ? anyVillage : dry;
    spawnCell_ = cellKey(0, at.cx, at.cz);
    spawnVillage_ = rollCell(0, at.cx, at.cz);

    // One stone shrine per shrine biome: the nearest empty big cell of that biome at least ~300 m out.
    shrines_.assign(all.size(), Structure{});
    const int scx = (int)std::floor(spawnVillage_.x / kBigCell), scz = (int)std::floor(spawnVillage_.z / kBigCell);
    for (int b = 0; b < (int)all.size(); ++b) {
        if (!all[b].shrine) continue;
        bool found = false;
        for (int ring = 1; ring <= 60 && !found; ++ring)
            for (int dz = -ring; dz <= ring && !found; ++dz)
                for (int dx = -ring; dx <= ring && !found; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dz)) != ring) continue;
                    const int cx = scx + dx, cz = scz + dz;
                    const int64_t key = cellKey(0, cx, cz);
                    bool taken = false;
                    for (int64_t k : shrineCells_) taken |= k == key;
                    if (taken || rollCell(0, cx, cz).kind != StructureKind::NONE) continue;
                    Rng rr(hashCell(seed_, 7, cx, cz));
                    for (int t = 0; t < 24; ++t) {
                        float x = (cx + rr.range(0.25f, 0.75f)) * kBigCell, z = (cz + rr.range(0.25f, 0.75f)) * kBigCell;
                        if (biomes(x, z).top() != b) continue;
                        float h = raw(x, z, nullptr);
                        if (h < 1.f) continue;
                        Structure s;
                        s.kind = StructureKind::SHRINE;
                        s.seed = rr.nextU();
                        s.id = key;
                        s.x = x; s.z = z;
                        s.radius = 9.f;
                        s.base = h;
                        s.biome = b;
                        s.name = "the shrine of the " + all[b].title;
                        shrines_[b] = s;
                        shrineCells_.push_back(key);
                        found = true;
                        break;
                    }
                }
    }
}

float WorldGen::noise(int i, float x, float z, float freq) const {
    return fbm((double)x * freq + off_[i][0], (double)z * freq + off_[i][1]);
}

// ---- rivers -----------------------------------------------------------------------------------
//
// A river here is a routed polyline, not a noise field. The old version was two ridged-noise crests,
// and its failure was structural rather than tunable: noise has no upstream and no downstream, so a
// "river" started and ended wherever the crest happened to fade, always held the same flat bed, and
// could not join another river. From the wide view they were blue squiggles that stop nowhere.
//
// The network is built by one deterministic flood over a raster of the landform:
//   1. rasterise `land` (the uncarved height) with a small disc average, because a river follows
//      landform and not the ~18 m detail texture;
//   2. fill its depressions - a priority flood from the sea that raises each hollow to the lowest rim
//      reaching it - so every cell has a path downhill to the sea;
//   3. take D8 flow directions on the filled raster and accumulate drainage area downslope;
//   4. every cell draining more than a threshold is a channel; follow it downhill, and every place
//      where the flow it carries jumps is a tributary junction.
// That gives springs (channel heads, high on the land), mouths (channel ends, under the sea), and
// tributaries that actually join, with a descending bed profile the carve can use.
//
// Why a raster at all: this terrain is full of local minima. Measured over the selftest region,
// steepest descent from an arbitrary point stalls inside a basin 83% of the time, within 36 m of
// where it started, so per-sample routing cannot reach the sea. Filling the depressions first is what
// turns "mostly trapped" into a network, and the fill is one priority-queue pass over the raster.

namespace {

// Raster geometry. 40 m x 320 reaches 12.8 km - the whole world the engine loads and well past any
// horizon - for one flood over 102k cells and one landform sample each, which is the load-time cost
// this has to stay inside. Coarser loses the small valleys; finer costs more than it buys, because
// the carve is what puts detail back into the channel.
constexpr float kRiverMpp = 40.f;
constexpr int kRiverN = 320;
// Bump when the raster geometry, seed offsets, landform-only math/noise or biome inputs change.
// Changes to the flood, settlements or trails do not invalidate these pre-flood samples.
constexpr uint32_t kRiverRasterVersion = 1;

// Drainage over which a cell counts as a channel. In cells: 120 cells x 576 m2 is ~7 hectares of
// catchment, which over this terrain gives ~178 km of river across the 12 km raster - a density that
// reads as a river system rather than as either a desert or a delta.
constexpr float kRiverChannelAcc = 120.f;

// The channel's shape. Half width is at the top of the bank; the bed sits `riverBedDrop` under the
// landform, and `kRiverMinDepth` is the shallowest bed the carve will write - the water is one flat
// plane at sea level (World::makeWater), so a bed above sea level holds nothing.
constexpr float kRiverHalfWidthMin = 2.6f;   // a spring, or the head of a small brook
constexpr float kRiverHalfWidthMax = 11.f;   // a river big enough to matter on the map
constexpr float kRiverMinDepth = 1.05f;
// How far a channel wanders on flat ground: a basin braids, a gorge does not.
constexpr float kRiverMeander = 26.f;
// The shoulder's weight in the landform ladder, unchanged from the landform commit: raising it (an
// experiment at 1.7) pushes mountain shoulder slopes over kTrailMaxGrade, and the trail wander - nine
// probes a control point, six iterations - stops converging on hilly ground. The plains got their
// brows from kReliefFloor instead, which lifts only low-relief country.
constexpr float kShoulder = 1.15f;
// The floor of the relief mask: the least relief any patch of country gets, i.e. how much of its
// biome's hillAmp a plain keeps. The old floor was 0.15, which crushed the plains' 9 m of hills to
// under 1.4 m: the world had no brows to stand on, 45.6% of eligible plains cells had no crest within
// 120 m, and vista sites could not be biased to crests because in those regions there were none. 0.40
// keeps the plains the flattest country there is while giving them swales and brows: measured, 76% of
// eligible plains cells have a crest within 40 m and the vista crest bias holds at 31% (gate 25%).
constexpr float kReliefFloor = 0.40f;
// A hollow has to be worth flooding before it is a lake rather than a swale the fill stepped over.
constexpr float kLakeMinDepth = 1.6f;
// What a trail may ford: deeper than this is not a crossing, it is a swim. Just over kRiverMinDepth,
// because a channel holds at least that much water at its centreline by construction - a bound below
// it forbids every ford there is, which is what made the builder reject any wet sample (0.05) and
// squeeze its roads between them instead.
constexpr float kFordDepth = 1.2f;
// ...and no longer than this many samples of standing water (~1.5 m each): a river is crossed in a
// stride or two, a lake is waded for hundreds of metres. 16 covers the widest channel (11 m half
// width at the mouth) and no lake.
constexpr int kFordRun = 16;
// ...and big enough to be walked around rather than stepped over (km2).
constexpr float kLakeMinArea = 0.045f;
// Sentinel for "no lake here": the raster stores the water level, and lakes are above the sea.
constexpr float kNoLake = -1e9f;

// The bed relative to the landform, at one channel cell. A river bed sits a little under the land it
// runs through, more so as the channel grows: a brook is nearly at its banks, a big river is sunk.
float riverBedDrop(float acc) { return 1.7f + 3.4f * clampf(acc / 1400.f, 0.f, 1.f); }

float riverHalfWidth(float acc) {
    return kRiverHalfWidthMin + (kRiverHalfWidthMax - kRiverHalfWidthMin) * clampf(acc / 1400.f, 0.f, 1.f);
}

}  // namespace

void WorldGen::buildRiverNet() {
    RiverNet& net = riverNet_;
    {
        net.x0 = -0.5f * kRiverMpp * (float)kRiverN;
        net.z0 = net.x0;
        net.mpp = kRiverMpp;
        net.n = kRiverN;
        const int N = kRiverN;
        const size_t cells = (size_t)N * (size_t)N;

        // 1. The landform, one sample per cell. The detail term is left out entirely (landformOnly),
        //    so at this spacing there is nothing to alias.
        std::vector<float> h(cells);
        auto sampleRows = [&](int first, int last) {
            // Short tiles keep slow-changing climate lattices hot between rows.
            for (int col = 0; col < N; col += 16)
                for (int j = first; j < last; ++j)
                    for (int i = col; i < std::min(col + 16, N); ++i) {
                        const float x = net.x0 + ((float)i + .5f) * kRiverMpp;
                        const float z = net.z0 + ((float)j + .5f) * kRiverMpp;
                        h[(size_t)j * N + i] = land(x, z, nullptr, nullptr, true);
                    }
        };
        river_cache::loadOrSample(seed_, kRiverRasterVersion, h, [&] {
            // Only parallelize the independent samples. The flood and its tie order stay serial.
            const int lanes = std::max(1u, std::min(4u, std::thread::hardware_concurrency()));
            std::vector<std::thread> samplers;
            for (int k = 1; k < lanes; ++k) samplers.emplace_back(sampleRows, N * k / lanes, N * (k + 1) / lanes);
            sampleRows(0, N / lanes);
            for (auto& t : samplers) t.join();
        });

        // 2. Fill the depressions: a priority flood from every cell already under the sea, each
        //    hollow raised to the lowest rim that reaches it. 1e-4 of slope per step keeps every cell
        //    strictly above its outfall, so the flow directions below are acyclic.
        // the land before the fill, so a raised cell can be told apart from one that drained already
        const std::vector<float> raw0 = h;
        std::vector<char> seen(cells, 0);
        {
            struct Q { float h; int i; };
            struct Cmp { bool operator()(const Q& a, const Q& b) const { return a.h > b.h; } };
            std::priority_queue<Q, std::vector<Q>, Cmp> pq;
            for (size_t i = 0; i < cells; ++i)
                if (h[i] <= kSeaLevel) { pq.push({h[i], (int)i}); seen[i] = 1; }
            while (!pq.empty()) {
                const Q q = pq.top();
                pq.pop();
                const int ci = q.i % N, cj = q.i / N;
                for (int dj = -1; dj <= 1; ++dj)
                    for (int di = -1; di <= 1; ++di) {
                        if (!di && !dj) continue;
                        const int ni = ci + di, nj = cj + dj;
                        if (ni < 0 || nj < 0 || ni >= N || nj >= N) continue;
                        const size_t k = (size_t)nj * N + ni;
                        if (seen[k]) continue;
                        seen[k] = 1;
                        if (h[k] <= q.h) h[k] = q.h + 1e-4f;   // raised to the rim it spills over
                        pq.push({h[k], (int)k});
                    }
            }
        }

        // 2b. The hollows the fill had to raise are not river beds, they are lakes. This is the whole
        //     reason the first network looked wrong: a fill turns a basin into a flat plateau, and a
        //     "river" crossing a plateau has no downhill, so it follows the flood's own breadth-first
        //     sweep order - mile-long diagonals with right-angle corners. Water filling the basin is
        //     both the honest answer and the one that erases the artifact: the level of a lake is its
        //     spill height, which is exactly what the fill wrote.
        net.lake.assign(cells, kNoLake);
        {
            // A candidate is a cell the fill had to raise well above the sea. Many of those are tiny
            // hollows in the mountains - a tarn is fine, but at this raster they read as speckle and
            // they fragment the terrain, so a candidate has to belong to a basin big enough to be a
            // lake you would walk around.
            std::vector<int> label(cells, -1);
            std::vector<long> area;
            std::vector<float> level;
            std::vector<int> stack;
            for (size_t i = 0; i < cells; ++i) {
                if (label[i] >= 0) continue;
                if (!(raw0[i] > kSeaLevel + kLakeMinDepth && h[i] - raw0[i] > kLakeMinDepth)) continue;
                const int id = (int)area.size();
                long n = 0;
                float lv = h[i];
                stack.clear();
                stack.push_back((int)i);
                label[i] = id;
                while (!stack.empty()) {
                    const int c = stack.back();
                    stack.pop_back();
                    ++n;
                    lv = std::min(lv, h[c]);   // a basin drains to its lowest point on the rim path
                    const int ci = c % N, cj = c / N;
                    for (int dj = -1; dj <= 1; ++dj)
                        for (int di = -1; di <= 1; ++di) {
                            const int ni = ci + di, nj = cj + dj;
                            if (ni < 0 || nj < 0 || ni >= N || nj >= N) continue;
                            const size_t k2 = (size_t)nj * N + ni;
                            if (label[k2] >= 0) continue;
                            if (!(raw0[k2] > kSeaLevel + kLakeMinDepth && h[k2] - raw0[k2] > kLakeMinDepth)) continue;
                            label[k2] = id;
                            stack.push_back((int)k2);
                        }
                }
                area.push_back(n);
                level.push_back(lv);
            }
            long lakeCells = 0;
            const long minCells = (long)(kLakeMinArea * 1e6f / (kRiverMpp * kRiverMpp));
            for (size_t i = 0; i < cells; ++i) {
                if (label[i] < 0) continue;
                if (area[(size_t)label[i]] < minCells) continue;
                net.lake[i] = level[(size_t)label[i]];
                ++lakeCells;
            }
            net.lakeArea = (float)lakeCells * kRiverMpp * kRiverMpp / 1e6f;   // km2
        }

        // 3. D8 flow directions on the filled raster.
        std::vector<int> down(cells, -1);
        std::vector<int> order;
        order.reserve(cells);
        for (int j = 0; j < N; ++j)
            for (int i = 0; i < N; ++i) {
                const size_t c = (size_t)j * N + i;
                order.push_back((int)c);
                if (h[c] <= kSeaLevel) continue;   // the sea has no outflow
                float best = h[c];
                for (int dj = -1; dj <= 1; ++dj)
                    for (int di = -1; di <= 1; ++di) {
                        if (!di && !dj) continue;
                        const int ni = i + di, nj = j + dj;
                        if (ni < 0 || nj < 0 || ni >= N || nj >= N) continue;
                        const size_t k = (size_t)nj * N + ni;
                        if (h[k] < best) { best = h[k]; down[c] = (int)k; }
                    }
            }
        // 4. Drainage area, accumulated in descending height order: every cell's whole catchment has
        //    been summed before the cell is added to its outfall.
        std::sort(order.begin(), order.end(), [&](int a, int b) { return h[a] > h[b]; });
        std::vector<float> acc(cells, 1.f);
        for (int c : order)
            if (down[c] >= 0) acc[down[c]] += acc[c];

        // 5. Turn the channel cells into polylines. A channel cell is one draining enough; following
        //    `down` from a head to the sea walks one river, and a cell that is itself a channel
        //    flowing into another channel cell is where a tributary joins.
        //
        //    The raw D8 path is not usable as it stands. On filled ground the depths are all equal, so
        //    "steepest descent" is decided by the flood's propagation order, which is a breadth-first
        //    sweep: the path comes out as mile-straight diagonals with right-angle corners (measured -
        //    the first render's rivers were obviously hand-drawn zigzags). A real channel meanders at a
        //    scale set by the land it crosses: braided and wandering across a flat basin, straight
        //    through a gorge. So the path is smoothed, and then displaced sideways by a noise whose
        //    amplitude grows as the ground flattens - which is exactly where water wanders.
        auto xy = [&](int c, float& x, float& z) {
            x = net.x0 + ((float)(c % N) + .5f) * kRiverMpp;
            z = net.z0 + ((float)(c / N) + .5f) * kRiverMpp;
        };
        std::vector<char> isChannel(cells, 0);
        for (size_t i = 0; i < cells; ++i)
            isChannel[i] = (acc[i] >= kRiverChannelAcc && h[i] > kSeaLevel && net.lake[i] == kNoLake) ? 1 : 0;

        // The paths first, as cell chains, so they can be shaped before they become segments. Only a
        // head cell starts a path - one with no channel cell flowing into it - and a path stops where
        // it meets a cell an earlier path already claimed. Every step of every reach is a (cell, its
        // downstream) pair, so one walk per head covers the network exactly once; walking every
        // channel cell to the sea instead re-emits a trunk once per upstream cell, and a network of
        // ~4k channel cells produced ~300k segments - which every river bucket build then scanned,
        // a measured 6 ms per structuresNear and a blown chunk-query budget.
        std::vector<std::vector<int>> paths;
        std::vector<char> hasUpstream(cells, 0), claimed(cells, 0);
        for (size_t i = 0; i < cells; ++i) {
            if (!isChannel[i]) continue;
            const int d = down[i];
            if (d >= 0 && isChannel[(size_t)d]) hasUpstream[(size_t)d] = 1;
        }
        for (size_t c0 = 0; c0 < cells; ++c0) {
            if (!isChannel[c0] || hasUpstream[c0]) continue;
            std::vector<int> path;
            path.push_back((int)c0);
            claimed[c0] = 1;
            size_t c = c0;
            for (int step = 0; step < 4096; ++step) {
                const int d = down[c];
                if (d < 0 || !isChannel[d]) break;   // the sea, or the edge of the network
                if (claimed[(size_t)d]) {
                    // a trunk an earlier path already claimed: emit the joining step only
                    path.push_back(d);
                    break;
                }
                path.push_back(d);
                claimed[(size_t)d] = 1;
                c = (size_t)d;
            }
            if (path.size() >= 2) paths.push_back(std::move(path));
        }

        // Taper: a path that merely flows into another channel is a tributary and ends there, but
        // its final approach is currently drawn at full width right up to the trunk. Halving the
        // width over the last few cells is what makes a join read as a join.
        for (const std::vector<int>& path : paths) {
            // world-space points along the path, resampled onto a fixed arc-length so the smoothing
            // and the meander below are in metres rather than in cells
            std::vector<Vec2> pts;
            for (int c : path) {
                float x, z;
                xy(c, x, z);
                pts.push_back(Vec2{x, z});
            }
            // smooth: three passes of a 3-tap average, ends pinned
            for (int pass = 0; pass < 3; ++pass) {
                std::vector<Vec2> sm = pts;
                for (size_t i = 1; i + 1 < pts.size(); ++i)
                    sm[i] = Vec2{(pts[i - 1].x + pts[i].x * 2.f + pts[i + 1].x) * 0.25f,
                                 (pts[i - 1].y + pts[i].y * 2.f + pts[i + 1].y) * 0.25f};
                pts.swap(sm);
            }
            // meander: displace each interior point sideways by noise, more where the ground is flat.
            // The gradient comes from the raster, so a gorge keeps its channel and a basin gets bends.
            for (size_t i = 1; i + 1 < pts.size(); ++i) {
                const int c = path[i];
                const int ci = c % N, cj = c / N;
                float slope = 0.f;
                if (ci > 0 && ci + 1 < N && cj > 0 && cj + 1 < N) {
                    const float gx = (h[(size_t)cj * N + ci + 1] - h[(size_t)cj * N + ci - 1]) / (2.f * kRiverMpp);
                    const float gz = (h[(size_t)(cj + 1) * N + ci] - h[(size_t)(cj - 1) * N + ci]) / (2.f * kRiverMpp);
                    slope = std::sqrt(gx * gx + gz * gz);
                }
                const float flat = 1.f - smoothstep(0.02f, 0.12f, slope);   // 1 on flat ground
                // the tangent, then the normal to displace along
                const float tx = pts[i + 1].x - pts[i - 1].x, tz = pts[i + 1].y - pts[i - 1].y;
                const float tl = std::sqrt(tx * tx + tz * tz);
                if (tl < 1e-3f) continue;
                const float nx = -tz / tl, nz = tx / tl;
                const float a = 0.5f * noise(6, pts[i].x, pts[i].y, 1.f / 260.f);
                const float b = 0.35f * noise(6, pts[i].x + 517.f, pts[i].y - 211.f, 1.f / 90.f);
                const float off = (a + b - 0.5f) * 2.f * kRiverMeander * flat;
                pts[i].x += nx * off;
                pts[i].y += nz * off;
            }
            // emit as segments, with the bed and width interpolated along the reach
            for (size_t i = 0; i + 1 < pts.size(); ++i) {
                const int ca = path[i], cb = path[i + 1];
                RiverSeg s;
                s.x0 = pts[i].x;
                s.y0 = pts[i].y;
                s.x1 = pts[i + 1].x;
                s.y1 = pts[i + 1].y;
                const float fa = 1.f - 0.5f * smoothstep((float)(pts.size() - 1 - i) / 6.f, 0.f, 1.f);
                const float fb = 1.f - 0.5f * smoothstep((float)(pts.size() - 2 - i) / 6.f, 0.f, 1.f);
                s.w0 = riverHalfWidth(acc[ca]) * fa;
                s.w1 = riverHalfWidth(acc[cb]) * fb;
                // the bed sits under the land at each end, on the raster's smoothed height rather than
                // the raw one, so the profile descends with the route
                s.h0 = h[ca] - riverBedDrop(acc[ca]);
                s.h1 = h[cb] - riverBedDrop(acc[cb]);
                // the surface stands kRiverMinDepth over the bed, so the water is drawn where the
                // land is below it and the channel reads the same at any elevation
                s.s0 = s.h0 + kRiverMinDepth;
                s.s1 = s.h1 + kRiverMinDepth;
                net.segs.push_back(s);
            }
        }
    }
    // Scatter the reaches into their old conservative query boxes once, in segment
    // order (ties choose the first reach). Height queries now read immutable buckets
    // without scanning the whole network on misses or locking any shared memo on hits.
    // A reach farther than the maximum bank width can never affect the carve
    // (including the nearest-reach tie rule). Index only boxes it can touch.
    const float pad = kRiverHalfWidthMax + 0.01f;
    for (size_t i = 0; i < net.segs.size(); ++i) {
        const RiverSeg& s = net.segs[i];
        const int x0 = (int)std::floor((std::min(s.x0, s.x1) - pad) / kChunk);
        const int x1 = (int)std::floor((std::max(s.x0, s.x1) + pad) / kChunk);
        const int z0 = (int)std::floor((std::min(s.y0, s.y1) - pad) / kChunk);
        const int z1 = (int)std::floor((std::max(s.y0, s.y1) + pad) / kChunk);
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) net.buckets[cellKey(4, x, z)].push_back((int)i);
    }
}

WorldGen::RiverField WorldGen::riverField(float x, float z) const {
    RiverField rf;
    const RiverNet& net = riverNet_;
    if (net.segs.empty()) return rf;
    // Outside the raster there is no network: the sea, or the far side of the world.
    const float lo = net.x0, hi = net.x0 + net.mpp * (float)net.n;
    if (x < lo - kRiverHalfWidthMax || x > hi + kRiverHalfWidthMax) return rf;
    if (z < net.z0 - kRiverHalfWidthMax || z > hi + kRiverHalfWidthMax) return rf;

    // A lake takes precedence over a channel: a basin is water, not a river bed. The level is taken
    // bilinearly off the raster, so the shoreline follows the ground instead of the 24 m grid (a
    // nearest-cell lookup steps the water's edge in squares).
    {
        const float fx = (x - net.x0) / net.mpp - 0.5f, fz = (z - net.z0) / net.mpp - 0.5f;
        const int li = (int)std::floor(fx), lj = (int)std::floor(fz);
        if (li >= 0 && lj >= 0 && li + 1 < net.n && lj + 1 < net.n) {
            const int n = net.n;
            const float tx = fx - (float)li, tz = fz - (float)lj;
            const float l00 = net.lake[(size_t)lj * n + li], l10 = net.lake[(size_t)lj * n + li + 1];
            const float l01 = net.lake[(size_t)(lj + 1) * n + li], l11 = net.lake[(size_t)(lj + 1) * n + li + 1];
            // a neighbour outside a lake contributes nothing, so the edge fades instead of stepping
            const float w00 = (1 - tx) * (1 - tz), w10 = tx * (1 - tz), w01 = (1 - tx) * tz, w11 = tx * tz;
            float sum = 0, wsum = 0;
            if (l00 != kNoLake) { sum += l00 * w00; wsum += w00; }
            if (l10 != kNoLake) { sum += l10 * w10; wsum += w10; }
            if (l01 != kNoLake) { sum += l01 * w01; wsum += w01; }
            if (l11 != kNoLake) { sum += l11 * w11; wsum += w11; }
            if (wsum > 0.35f) { rf.inLake = true; rf.lake = sum / wsum; return rf; }
        }
    }

    const int cx = (int)std::floor(x / kChunk), cz = (int)std::floor(z / kChunk);
    const auto bucket = net.buckets.find(cellKey(4, cx, cz));
    if (bucket == net.buckets.end()) return rf;
    float best = 1e9f, bed = 0, width = 0, surface = 0;
    Vec2 flow{0, 0};
    // Direction from an inverse-distance blend over ALL bucket segments within a
    // near-tie band of the nearest distance (collected in the same pass that finds
    // bed/width/surface from the single nearest). A hard nearest pick jumps at every
    // segment join; blending smooths bends and tributary merges. Collecting first and
    // blending after keeps the result independent of bucket order.
    struct Cand { float d; Vec2 dir; };
    Cand cands[8];
    int ncand = 0;
    for (int idx : bucket->second) {
        const RiverSeg& s = net.segs[(size_t)idx];
        const float d = segDist(Vec2{s.x0, s.y0}, Vec2{s.x1, s.y1}, x, z);
        const float dx = s.x1 - s.x0, dz = s.y1 - s.y0;
        const float len2 = dx * dx + dz * dz;
        if (len2 > 1e-6f) {
            const float sl = std::sqrt(len2);
            // Keep the 8 NEAREST candidates (insertion into a tiny sorted-by-distance
            // ring), so dense buckets at confluences cannot evict the nearest reaches.
            int pos = ncand;
            if (ncand < 8) { ++ncand; pos = ncand - 1; }
            else if (d < cands[7].d) pos = 7;
            else continue;
            while (pos > 0 && cands[pos - 1].d > d) { cands[pos] = cands[pos - 1]; --pos; }
            cands[pos] = {d, {dx / sl, dz / sl}};
        }
        if (d >= best) continue;
        best = d;
        const float t = len2 > 1e-6f ? clampf(((x - s.x0) * dx + (z - s.y0) * dz) / len2, 0.f, 1.f) : 0.f;
        bed = lerpf(s.h0, s.h1, t);
        width = lerpf(s.w0, s.w1, t);
        surface = lerpf(s.s0, s.s1, t);
    }
    if (ncand > 0) {
        Vec2 acc{0, 0};
        float asum = 0;
        const float band = best * 1.6f + 2.f;
        for (int i = 0; i < ncand; ++i) {
            if (cands[i].d > band) continue;
            const float w = 1.f / (1.f + cands[i].d * cands[i].d);
            acc.x += cands[i].dir.x * w;
            acc.y += cands[i].dir.y * w;
            asum += w;
        }
        if (asum > 0) {
            const float al = std::sqrt(acc.x * acc.x + acc.y * acc.y);
            if (al > 1e-6f) flow = {acc.x / al, acc.y / al};
        }
    }
    if (best >= width) return rf;
    // `cut` is 1 on the centreline and 0 at the bank, so the carve follows the channel.
    rf.cut = 1.f - smoothstep(0.f, 1.f, best / std::max(0.1f, width));
    rf.bed = bed;
    rf.surface = surface;
    rf.flow = flow;
    return rf;
}

// How much this spot wants to be settled, from the ground around it: flat, dry, above the water, near
// water, and off the steepest ground. Deliberately not a function of the arbitrary cell slot, so the
// cell's candidate can be placed where the land invites it.
//
// It must only ever call `raw`. `height` goes through `ground`, which flattens the terrain under every
// nearby structure, which asks `cellStructure`, which calls `rollCell` - which is the caller. Scoring
// with anything that touches the structure cache therefore recurses until the stack runs out, which
// is exactly what the first version of this did.
float WorldGen::settlementSiteScore(float x, float z, float footprint) const {
    const float r = std::max(6.f, footprint * 0.55f);
    // One ring of eight samples does all the work: relief and slope for the pad, and the height of the
    // ground just outside it for the water test. Keeping the score to these samples (plus the centre)
    // is what stops a cell roll from costing a full terrain sweep - this runs inside `ground`'s
    // structure lookup, so it is on the per-query path.
    float lo = 1e9f, hi = -1e9f, wet = 0.f;
    for (int k = 0; k < 8; ++k) {
        const float a = (float)k * (PI / 4.f);
        const float h = raw(x + std::cos(a) * r, z + std::sin(a) * r, nullptr);
        lo = std::min(lo, h);
        hi = std::max(hi, h);
        // a channel, a lake shore or the sea just outside the pad
        wet = std::max(wet, raw(x + std::cos(a) * (r + 26.f), z + std::sin(a) * (r + 26.f), nullptr) < kSeaLevel + 0.9f
                                  ? 1.f : 0.f);
    }
    const float centre = raw(x, z, nullptr);
    const float relief = hi - lo;
    const float slope = relief / (2.f * r);
    if (centre < kSeaLevel + 1.2f) return -1e6f;  // wet: the pad would be built in the water
    // flat, gentle ground first
    float s = 1.f - clampf(slope / 0.22f, 0.f, 1.f);
    s *= 1.f - clampf(relief / (footprint * 0.9f + 4.f), 0.f, 1.f);
    // water in earshot: the reason a place exists at all
    s += 0.55f * wet;
    // and a little height: nobody settles the lowest dip in a valley
    s += 0.25f * clampf((centre - kSeaLevel) / 22.f, 0.f, 1.f);
    return s;
}

Climate WorldGen::climate(float x, float z) const {
    Climate c;
    c.temp = stretch(noise(0, x, z, 1.f / 2400.f), 2.1f);
    c.moist = stretch(noise(1, x, z, 1.f / 1800.f));
    c.cont = clampf(stretch(noise(2, x, z, 1.f / 2400.f)) + 0.14f, 0.f, 1.f);
    c.mount = stretch(noise(3, x, z, 1.f / 950.f));
    c.ash = stretch(noise(4, x, z, 1.f / 1300.f), 2.2f);
    return c;
}

BiomeMix WorldGen::biomes(float x, float z) const { return biomes(climate(x, z)); }

BiomeMix WorldGen::biomes(const Climate& c) const {
    const auto& all = ash::biomes();
    float w[32] = {};
    const int n = std::min((int)all.size(), 32);
    // coast: sea, then a strip of beach, then the land proper
    const float land = smoothstep(0.405f, 0.43f, c.cont);
    const float inland = smoothstep(0.445f, 0.47f, c.cont);
    if (ocean_ >= 0) w[ocean_] += 1.f - land;
    if (beach_ >= 0) w[beach_] += land * (1.f - inland);
    float rest = land * inland;
    // the burnt lands where the ash noise peaks
    const float ashK = ash_ >= 0 ? smoothstep(0.86f, 0.9f, c.ash) : 0.f;
    if (ash_ >= 0) w[ash_] += rest * ashK;
    rest *= 1.f - ashK;
    // mountains: the cold ones carry the snow
    const float mtnK = mountain_.empty() ? 0.f : smoothstep(0.655f, 0.7f, c.mount);
    if (!mountain_.empty() && rest * mtnK > 0.f) {
        float sum = 0, mw[8] = {};
        for (size_t i = 0; i < mountain_.size() && i < 8; ++i) {
            const Biome& b = all[mountain_[i]];
            float d = (c.temp - b.temp) / 0.12f;
            mw[i] = std::exp(-d * d);
            sum += mw[i];
        }
        for (size_t i = 0; i < mountain_.size() && i < 8; ++i) w[mountain_[i]] += rest * mtnK * mw[i] / std::max(sum, 1e-6f);
    }
    rest *= 1.f - mtnK;
    // lowlands: the nearest climate centre wins, blending over a narrow band where two are equally near
    if (!lowland_.empty() && rest > 0.f) {
        float d[32], best = 1e9f;
        for (size_t i = 0; i < lowland_.size(); ++i) {
            const Biome& b = all[lowland_[i]];
            float dt = c.temp - b.temp, dm = c.moist - b.moist;
            d[i] = std::sqrt(dt * dt + dm * dm);
            best = std::min(best, d[i]);
        }
        float sum = 0, lw[32];
        for (size_t i = 0; i < lowland_.size(); ++i) {
            lw[i] = std::exp(-(d[i] - best) / 0.012f);
            sum += lw[i];
        }
        for (size_t i = 0; i < lowland_.size(); ++i) w[lowland_[i]] += rest * lw[i] / sum;
    }
    // keep the strongest four
    BiomeMix m;
    for (int k = 0; k < 4; ++k) {
        int bi = -1;
        float bw = 0.004f;
        for (int i = 0; i < n; ++i)
            if (w[i] > bw) { bw = w[i]; bi = i; }
        if (bi < 0) break;
        m.id[m.n] = bi;
        m.w[m.n] = bw;
        m.n++;
        w[bi] = 0;
    }
    if (!m.n) { m.n = 1; m.id[0] = lowland_.empty() ? 0 : lowland_[0]; m.w[0] = 1; }
    float sum = 0;
    for (int i = 0; i < m.n; ++i) sum += m.w[i];
    for (int i = 0; i < m.n; ++i) m.w[i] /= sum;
    return m;
}

// The landform: every landform term of the old `raw`, and nothing else. This is the ground the river
// router sees, because a river has to earn its valley from the land rather than be told where to go:
// route on the carved height and every river would already be in the channel it just dug.
//
// `out` receives `base` (the landform's base level, which rock and snow thresholds measure from) and
// the biome mix; neither is a river term, so they are settled here once for both callers.
float WorldGen::land(float x, float z, float* baseOut, BiomeMix* mixOut, bool landformOnly) const {
    const auto& all = ash::biomes();
    const Climate c = climate(x, z);
    const BiomeMix m = biomes(c);
    // the shared landform: sea floor rising to the coast, then the land climbing slowly inland
    const float coast = smoothstep(0.30f, 0.43f, c.cont);
    const float inland = smoothstep(0.44f, 0.52f, c.cont);
    float base = lerpf(-18.f, 0.f, coast) + inland * 2.6f + smoothstep(0.5f, 0.9f, c.cont) * 7.f;
    // broad rolling country
    base += (noise(5, x, z, 0.006f) - 0.47f) * 2.f * 6.f * inland;
    float h = base;

    // ---- the landform ladder: three scales, one job each -------------------------------------------
    // The old shape gave every hill the same 22 m wavelength (and every bump 8 m), which is why a walk
    // reads "up flat up flat" forever: fourteen identical waves a second apart, at every scale. Real
    // country is a hierarchy, with each scale a different size and a different kind of shape:
    //   massif  ~300 m  where a hill is at all - the slow swell a walk crosses one or two of
    //   shoulder ~70 m  the growth that sits on the swell, landform shoulders and saddles
    //   detail   ~18 m  the bumps underfoot: only ever detail, never a hill on its own
    // The relief mask still decides which REGIONS are busy; the ladder decides what "busy" looks like.
    const float reliefV = noise(7, x, z, 1.f / 1200.f);
    const float relief = kReliefFloor + (1.f - kReliefFloor) * smoothstep(0.40f, 0.62f, reliefV) * smoothstep(0.40f, 0.62f, reliefV);

    // Domain warp: the sample point is pushed by its own slow noise, so the features shear and S-curve
    // instead of sitting in a grid of round blobs. One warp field, two frequencies read through it.
    const float wx = (fbm(x * 0.0032f + off_[6][0], z * 0.0032f + 11.f + off_[6][1]) - 0.5f) * 240.f;
    const float wz = (fbm(x * 0.0032f + 7.f + off_[6][1], z * 0.0032f + off_[6][0]) - 0.5f) * 240.f;
    const float qx = x + wx, qz = z + wz;

    // each biome's own relief (dunes, hills, bumps), blended by weight
    float bumpAmp = 0, lift = 0, hillAmp = 0;
    for (int i = 0; i < m.n; ++i) {
        const Biome& b = all[m.id[i]];
        hillAmp += m.w[i] * b.hillAmp;
        bumpAmp += m.w[i] * b.bumpAmp;
        lift += m.w[i] * b.base;
    }
    // massif: a slow swell at ~300 m, signed, so a region has one broad tilt rather than none
    const float massif = fbm(qx * 0.0033f + 3.f + off_[6][0], qz * 0.0033f + off_[6][1]) - 0.5f;
    // shoulder: the ~70 m landform, fbm (round) - it is the massif that gets the eroded, ridged shape
    const float shoulder = fbm(qx * 0.014f + 10.f + off_[6][1], qz * 0.014f + 10.f + off_[6][0]) - 0.5f;
    // detail: ~18 m bumps, and deliberately smaller than they used to be (they were 0.55 m of the
    // biome's bumpAmp at 8 m, which is what made the ground read as crumpled cloth close up)
    const float detail = landformOnly ? 0.f : fbm(qx * 0.055f + off_[6][0], qz * 0.055f + off_[6][1]) - 0.5f;
    // hillAmp is per-biome relief in metres and stays the unit of "how hilly is this biome": the massif
    // carries most of it, the shoulder shapes it, the detail only textures it.
    // `landformOnly` is for the river raster: a river follows landform, so the ~18 m detail term is
    // not only unnecessary there, it is an aliasing hazard at a coarse raster spacing. Dropping it is
    // both cheaper and more correct than averaging it away.
    // The shoulder carries an extra share so that even the flat biomes are gently rolling rather than
    // dead level: a plain wants brows and swales, and with none the world reads as a pancake and there
    // is nowhere to stand that sees over anything. Measured, with the shoulder at 1.15: 45.6% of
    // eligible plains cells had no crest at all within 120 m, the median distance to one was 112 m, and
    // vista sites could not be biased to crests because in those regions there were none to be near.
    const float ladder = massif * 1.9f + shoulder * kShoulder + (landformOnly ? 0.f : detail * 0.45f);
    // the relief mask, the inland climb and a slope-pity term (where the land is already mountainous
    // the hills do not pile on as hard - angle-of-repose-flavoured) scale the hill term together
    const float slopePity = 1.f - 0.45f * smoothstep(0.52f, 0.74f, c.mount);
    h += hillAmp * ladder * relief * (0.35f + 0.65f * inland) * slopePity + (landformOnly ? 0.f : bumpAmp * detail * 2.f * relief) + lift * inland;
    // mountains: ridged noise squared into peaks, rising a little before the biome itself turns.
    // Two taps at ~160 m and ~53 m, so the range has a grain instead of being one smooth mass, and
    // both read through the warp so the ridge lines bend like geology rather than like noise.
    const float mk = smoothstep(0.52f, 0.74f, c.mount) * smoothstep(0.45f, 0.55f, c.cont);
    if (mk > 0) {
        const float mr1 = fbm(qx * 0.0062f + off_[6][1], qz * 0.0062f + off_[6][0]);
        const float mr2 = fbm(qx * 0.019f + off_[6][0], qz * 0.019f + off_[6][1]);
        const float r1 = 1.f - std::fabs(mr1 * 2.f - 1.f);
        const float r2 = 1.f - std::fabs(mr2 * 2.f - 1.f);
        h += mk * (r1 * r1 * 62.f + r2 * r2 * 16.f);
    }
    if (baseOut) *baseOut = base;
    if (mixOut) *mixOut = m;
    return h;
}

// The rivers: the carved height, given the landform `land` just produced at the same spot.
//
// A river is a polyline here, not a noise field. The old version was two ridged-noise crests, and the
// failure was structural rather than tunable: noise has no upstream and no downstream, so a "river"
// began and ended wherever the crest happened to fade, always held the same flat bed, and could not
// join another river. From the wide view they were blue squiggles that start and stop nowhere.
//
// What a real river has, and this has:
//   - a spring: a place high on the land where the channel starts, so walking upstream reaches
//     something rather than the channel thinning to nothing;
//   - one direction: the polyline descends from the spring to the sea, so flow is a fact about the
//     geometry rather than a downstream guess;
//   - a mouth: it ends where the land is already below sea level, so it reaches the sea it drains to;
//   - a valley it earned: the route is cut on `land`, the uncarved terrain, so the water is in the low
//     ground because the low ground was there first.
//
// The bed profile descends with the route, but it is still clamped under sea level by up to the
// carve's depth for the same reason as before: the water surface is one flat plane at sea level (see
// World::makeWater), so a channel that climbed with its land would hold no water at all. The visible
// depth therefore varies - inches at the spring, metres toward the mouth - which is a fair reading of
// a river rather than a flat canal.
void WorldGen::carve(float x, float z, float landH, float* hOut, float* riverOut, float* waterOut,
                     RiverField* rfOut) const {
    float river = 0;
    float h = landH;
    const RiverField rf = riverField(x, z);
    if (rfOut) *rfOut = rf;
    float water = rf.inLake ? rf.lake : kSeaLevel;
    if (rf.cut > 0.f) {
        // The bank rise is a fraction of the ground it found rather than a fixed 6.5 m, so on the
        // gentle plains a river is a shallow swale and in the hills it is a gorge; and the carve is
        // scaled by `cut`, which is 1 on the centreline and 0 at the channel's edge, so ground the
        // channel barely touches keeps its own relief and a crest a channel's width away survives.
        const float t = 1.f - clampf(rf.cut, 0.f, 1.f);
        // The bed is the routed one. It used to be clamped below sea level because the world's water
        // was a single plane; now each channel carries its own surface (Ground::water), so a river can
        // run at its true elevation and a hillside keeps its hill instead of being trenched 25 m down
        // to a flat sea.
        const float bed = rf.bed;
        const float rise = std::max(1.2f, std::min(6.5f, (h - bed) * 0.55f));
        const float above = rise * (t * t * (3.f - 2.f * t));  // smoothstep: flat at the water, steep at the top
        h = lerpf(h, bed + above, rf.cut);
        river = rf.cut;
    }
    // A channel's surface, blended out across the bank like the carve itself; the sea otherwise.
    if (river > 0.f) water = lerpf(kSeaLevel, rf.surface, river);
    if (hOut) *hOut = h;
    if (riverOut) *riverOut = river;
    if (waterOut) *waterOut = water;
}

float WorldGen::raw(float x, float z, Ground* out) const {
    float base = 0;
    BiomeMix m;
    const float landH = land(x, z, &base, &m);
    float h = landH, river = 0, water = kSeaLevel;
    RiverField rf;
    carve(x, z, landH, &h, &river, &water, &rf);
    // Displacement relief, applied after the carve so it can never breach a
    // channel or flip a shoreline wet/dry (it fades out at the waterline and
    // inside rivers, exactly like the wet-darkening tint does). Both terms
    // live in the heightfield, so terrain mesh, collision, scatter seating
    // and trail decals all see the same surface — no GPU vertex offset,
    // nothing floating or sinking, shadows match for free. Heights read by
    // placement/river scoring (out == nullptr) skip both and see pure landform.
    //  - micro-grain (value noise, ~8 m cells, on whenever the bake is): a
    //    second octave at 4 m cells sits at the far grid's Nyquist, but at
    //    +-6 cm it cannot crack a skirted border.
    //  - the procedural height field the GPU samples for detail, baked at the
    //    published amplitude (0.10 m, i.e. +-5 cm for this term; +-11 cm with
    //    the grain). At full mip the GPU
    //    converges the detail to its 0.5 mean, so "same field" holds close up;
    //    the relief stays in the mesh at all distances.
    if (out) {
        // Acquire pairs with setProcBakeAmp's release store: seeing amp > 0
        // guarantees the published height snapshot is visible too. A chunk
        // worker building a job overrides it with the job's captured amp, so
        // one chunk can never mix two amplitudes mid-build.
        const float bakeAmp = gProcBakeAmpLocal >= 0.f ? gProcBakeAmpLocal
                                                       : gProcBakeAmp.load(std::memory_order_acquire);
        if (bakeAmp > 0.f) {
            const auto& all = ash::biomes();
            float bumpAmp = 0;
            for (int i = 0; i < m.n; ++i) bumpAmp += m.w[i] * all[m.id[i]].bumpAmp;
            const float dry = clampf((h - water) / 0.5f, 0.f, 1.f) * (1.f - river);
            if (dry > 0.f && bumpAmp > 0.f) {
                const float gx = x * 0.125f + off_[6][0] * 3.f, gz = z * 0.125f + off_[6][1] * 3.f;
                float v = 0, amp = 0.5f;
                for (int o = 0; o < 2; ++o) { v += amp * (float)valueNoise(gx * (1 << o), gz * (1 << o)); amp *= 0.5f; }
                h += (v / 0.75f - 0.5f) * 0.12f * clampf(bumpAmp, 0.f, 1.f) * dry;
            }
            if (dry > 0.f)
                h += (sampleProcHeight(x, z) - 0.5f) * bakeAmp * dry;
        }
    }
    if (out) {
        out->h = h;
        out->base = base;
        out->river = river;
        out->water = water;
        // Flow map: the blended reach direction at this spot (carve already fetched the
        // RiverField; reuse it). flowMag is the channel mask, so sea/lakes stay still.
        out->flowU = rf.flow.x;
        out->flowV = rf.flow.y;
        out->flowMag = river;
        out->mix = m;
    }
    return h;
}

Ground WorldGen::ground(float x, float z) const {
    Ground g;
    raw(x, z, &g);
    // The 128 m and 320 m placement grids both align with 64 m chunks. All samples in
    // one chunk therefore share the same 18 candidate cells. Keep just their overlapping
    // pads, in the original blending order; no pointers into an evictable structure cache.
    struct Pad { float x, z, radius, base; };
    struct Pads { const WorldGen* owner; uint32_t seed; int x, z, n; Pad list[18]; };
    static thread_local Pads recent[16]{};
    const int qx = (int)std::floor(x / kChunk), qz = (int)std::floor(z / kChunk);
    Pads& pads = recent[((uint32_t)qx + (uint32_t)qz * 7u) & 15u];
    if (pads.owner != this || pads.seed != seed_ || pads.x != qx || pads.z != qz) {
        pads.owner = this; pads.seed = seed_; pads.x = qx; pads.z = qz; pads.n = 0;
        const float x0 = qx * kChunk, z0 = qz * kChunk;
        for (int grid = 0; grid < 2; ++grid) {
            const float cs = cellSize(grid);
            const int cx = (int)std::floor(x / cs), cz = (int)std::floor(z / cs);
            for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                const Structure s = cellStructure(grid, cx + dx, cz + dz);
                if (s.kind == StructureKind::NONE) continue;
                const float r = s.radius * 1.35f;
                if (s.x + r < x0 || s.z + r < z0 || s.x - r > x0 + kChunk || s.z - r > z0 + kChunk) continue;
                pads.list[pads.n++] = {s.x, s.z, s.radius, s.base};
            }
        }
    }
    for (int i = 0; i < pads.n; ++i) {
        const Pad& s = pads.list[i];
        float d = std::hypot(x - s.x, z - s.z);
        if (d >= s.radius * 1.35f) continue;
        float k = 1.f - smoothstep(s.radius, s.radius * 1.35f, d);
        g.h = lerpf(g.h, s.base, k);
        g.river *= 1.f - k;
        g.flowMag *= 1.f - k;  // a flattened yard kills the channel: kill its flow too
        // Suppress the surface as well as the carve under a flattened yard.
        g.water = lerpf(g.water, kSeaLevel, k);
    }
    return g;
}

Structure WorldGen::cellStructure(int grid, int cx, int cz) const {
    // rollCell recurses into cellStructure (a camp checks its big cells, ground() flattens under every
    // nearby structure), so this one cannot share a memo with the trail machinery without a cycle.
    // It is also the hottest call in the engine (it sits under every ground() height query), so it
    // keeps the old lock-free thread-local cache: structures are small, pure per cell, and every
    // thread rolling a shared cell once is cheap - it was the trails and vistas that were not.
    struct Cache { const WorldGen* owner = nullptr; uint32_t seed = 0; std::unordered_map<int64_t, Structure> map; };
    thread_local Cache cache;
    if (cache.owner != this || cache.seed != seed_) {
        cache.map.clear();
        cache.owner = this;
        cache.seed = seed_;
    }
    if (cache.map.size() > 4096) cache.map.clear();
    const int64_t key = cellKey(grid, cx, cz);
    auto it = cache.map.find(key);
    if (it != cache.map.end()) return it->second;
    Structure s = rollCell(grid, cx, cz);
    cache.map.emplace(key, s);
    return s;
}

Structure WorldGen::rollCell(int grid, int cx, int cz) const {
    const auto& all = ash::biomes();
    const int64_t key = cellKey(grid, cx, cz);
    if (grid == 0)
        for (size_t i = 0; i < shrineCells_.size(); ++i)
            if (shrineCells_[i] == key)
                for (const auto& s : shrines_)
                    if (s.id == key) return s;
    const float cs = cellSize(grid);
    Rng rng(hashCell(seed_, grid, cx, cz));
    Structure s;
    s.id = key;
    s.seed = rng.nextU();
    // The cell's candidate slot, and the site the ground actually offers. The slot is a seeded point
    // in the cell; the site is the best of a small ring of samples around it, scored on the ground
    // (flat, dry, above the water, near water). A settlement then sits where the land invites it
    // rather than wherever the slot happened to land, and the slot still decides which cell's ground
    // is in play, so the world stays a pure function of the seed and the cell.
    const float margin = grid == 0 ? 75.f : 22.f;
    const float slotX = cx * cs + margin + rng.next() * (cs - 2 * margin);
    const float slotZ = cz * cs + margin + rng.next() * (cs - 2 * margin);
    s.x = slotX;
    s.z = slotZ;
    const bool forced = grid == 0 && key == spawnCell_;
    const Climate c = climate(s.x, s.z);
    const BiomeMix m = biomes(c);
    s.biome = m.top();
    const Biome& b = all[s.biome];
    const float roll = rng.next();
    StructureKind k = StructureKind::NONE;
    if (grid == 1) {
        if (roll < 0.16f && b.role != BiomeRole::OCEAN) k = StructureKind::CAMP;
    } else if (forced) {
        k = StructureKind::VILLAGE;
    } else {
        switch (b.role) {
            case BiomeRole::MOUNTAIN: if (roll < 0.4f) k = StructureKind::OUTPOST; break;
            case BiomeRole::ASH: if (roll < 0.5f) k = StructureKind::RUINS; break;
            case BiomeRole::LOWLAND:
                if (b.id == "desert") k = roll < 0.35f ? StructureKind::OASIS : StructureKind::NONE;
                else if (roll < 0.1f) k = StructureKind::CITY;
                else if (roll < 0.45f) k = StructureKind::VILLAGE;
                break;
            default: break;
        }
    }
    if (k == StructureKind::NONE) return Structure{};
    switch (k) {
        case StructureKind::CAMP: s.radius = 9.f; break;
        case StructureKind::VILLAGE: s.radius = 32.f; break;
        case StructureKind::CITY: s.radius = 68.f; break;
        case StructureKind::OUTPOST: s.radius = 20.f; break;
        case StructureKind::RUINS: s.radius = 24.f; break;
        case StructureKind::OASIS: s.radius = 22.f; break;
        default: s.radius = 10.f; break;
    }
    // Move the pad to the best ground within the cell's inner area: the slot is the cell's claim on
    // the world, the score is where the land actually wants a settlement. The search stays inside the
    // cell (minus a margin for the pad itself) so a settlement never spills into its neighbour, and
    // it is a fixed seeded pattern of samples, so the result is still a pure function of the seed.
    if (!forced) {
        const float pad = s.radius * 1.35f;
        const float reach = cs * 0.5f - pad - 8.f;
        if (reach > 4.f) {
            float bestScore = -1e30f, bestX = slotX, bestZ = slotZ;
            // Eight samples on a seeded ring: the pattern is a pure function of the cell, so the pad is
            // too. Eight is where the score stops improving (12 samples cost 40% more query time for no
            // better siting), and the slot itself is the ninth candidate, so a cell whose whole ground
            // is bad still falls back to where it started.
            const int kSamples = 8;
            for (int i = 0; i < kSamples; ++i) {
                const float a = (float)i / kSamples * 2.f * PI + rng.next() * 0.6f;
                const float rr = reach * (0.3f + 0.7f * rng.next());
                const float qx = slotX + std::cos(a) * rr, qz = slotZ + std::sin(a) * rr;
                // keep the pad inside the cell, whatever the ring did
                const float clx = clampf(qx, cx * cs + pad + 4.f, (cx + 1) * cs - pad - 4.f);
                const float clz = clampf(qz, cz * cs + pad + 4.f, (cz + 1) * cs - pad - 4.f);
                const float score = settlementSiteScore(clx, clz, s.radius);
                if (score > bestScore) { bestScore = score; bestX = clx; bestZ = clz; }
            }
            if (settlementSiteScore(slotX, slotZ, s.radius) > bestScore) { bestX = slotX; bestZ = slotZ; }
            s.x = bestX;
            s.z = bestZ;
        }
    }
    // the flat sits at the average height of its ground; nothing is built in (or right above) water
    float sum = raw(s.x, s.z, nullptr), lo = sum;
    int cnt = 1;
    for (int i = 0; i < 8; ++i) {
        float a = i * PI / 4, rr = s.radius * (i % 2 ? 0.6f : 1.f);
        float h = raw(s.x + std::cos(a) * rr, s.z + std::sin(a) * rr, nullptr);
        sum += h;
        lo = std::min(lo, h);
        cnt++;
    }
    s.base = sum / cnt;
    if (!forced && (lo < kSeaLevel + 0.4f || s.base < kSeaLevel + 1.f)) return Structure{};
    s.base = std::max(s.base, kSeaLevel + 1.2f);
    // camps keep clear of the bigger places
    if (grid == 1) {
        const int bx = (int)std::floor(s.x / kBigCell), bz = (int)std::floor(s.z / kBigCell);
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                const Structure& o = cellStructure(0, bx + dx, bz + dz);
                if (o.kind != StructureKind::NONE && std::hypot(o.x - s.x, o.z - s.z) < o.radius * 1.35f + s.radius + 25.f)
                    return Structure{};
            }
    }
    s.kind = k;
    s.spawn = forced;
    Rng nr(s.seed);
    s.name = forced ? "Ashfall" : makeName(nr, k);
    return s;
}

void WorldGen::structuresNear(float x, float z, float radius, std::vector<Structure>& out) const {
    for (int grid = 0; grid < 2; ++grid) {
        const float cs = cellSize(grid);
        const int r = (int)std::ceil((radius + 90.f) / cs);
        const int cx = (int)std::floor(x / cs), cz = (int)std::floor(z / cs);
        for (int dz = -r; dz <= r; ++dz)
            for (int dx = -r; dx <= r; ++dx) {
                const Structure& s = cellStructure(grid, cx + dx, cz + dz);
                if (s.kind != StructureKind::NONE && std::hypot(s.x - x, s.z - z) < radius + s.radius * 1.35f) out.push_back(s);
            }
    }
}

Vec3 WorldGen::spawn(float* yaw) const {
    const Structure& v = spawnVillage_;
    // stand on the edge of the village, on its south side, looking in
    float x = v.x, z = v.z + v.radius * 0.8f;
    if (yaw) *yaw = 0.f;
    return {x, height(x, z), z};
}

void WorldGen::mapImage(float cx, float cz, float mpp, int size, uint32_t* out) const {
    const auto& all = ash::biomes();
    // Shade independent row bands. Each needs one preceding row for the north slope;
    // row zero deliberately keeps the original zero-height reference. Overlay trails
    // serially after joining so a pixel darkened by two segments stays deterministic.
    auto paint = [&](int first, int last) {
        std::vector<float> hs(size, 0.f);
        if (first > 0) {
            const float z = cz + (first - 1 - size / 2) * mpp;
            for (int i = 0; i < size; ++i) hs[i] = height(cx + (i - size / 2) * mpp, z);
        }
        for (int j = first; j < last; ++j) {
            float prevRow = 0;
            for (int i = 0; i < size; ++i) {
                float x = cx + (i - size / 2) * mpp, z = cz + (j - size / 2) * mpp;
                Ground g = ground(x, z);
                Vec3 col{0, 0, 0};
                for (int k = 0; k < g.mix.n; ++k) col = col + all[g.mix.id[k]].mapColor * g.mix.w[k];
                // hill shading from the slope towards the north-west light
                float hn = i ? prevRow : g.h;
                float shade = clampf(1.f + (g.h - hn) * 0.06f + (g.h - hs[i]) * 0.06f, 0.7f, 1.25f);
                prevRow = g.h;
                hs[i] = g.h;
                col = col * shade * lerpf(0.9f, 1.15f, clampf((g.h - g.base) / 40.f, 0.f, 1.f));
                if (g.h < kSeaLevel) {
                    float d = clampf((kSeaLevel - g.h) / 14.f, 0.f, 1.f);
                    col = lerp(Vec3{0.32f, 0.62f, 0.78f}, Vec3{0.1f, 0.25f, 0.48f}, d);
                }
                auto byte = [](float v) { return (uint32_t)std::lround(clampf(v, 0.f, 1.f) * 255.f); };
                out[j * size + i] = 0xff000000u | byte(col.x) << 16 | byte(col.y) << 8 | byte(col.z);
            }
        }
    };
    const int lanes = size >= 128 ? std::max(1u, std::min(4u, std::thread::hardware_concurrency())) : 1;
    std::vector<std::thread> workers;
    for (int k = 1; k < lanes; ++k) workers.emplace_back(paint, size * k / lanes, size * (k + 1) / lanes);
    paint(0, size / lanes);
    for (auto& t : workers) t.join();
    // the trails, over the terrain: a thin line of packed dirt so the network reads as geography
    std::vector<TrailEdge> trails;
    trailsNear(cx, cz, size * mpp * 0.75f + 2.f, trails);
    for (const TrailEdge& e : trails) {
        for (size_t k = 0; k + 1 < e.poly.size(); ++k) {
            const float x0 = e.poly[k].x, z0 = e.poly[k].y;
            const float x1 = e.poly[k + 1].x, z1 = e.poly[k + 1].y;
            const float steps = std::max(1.f, std::hypot(x1 - x0, z1 - z0) / std::max(mpp, 0.5f));
            for (int t = 0; t <= (int)steps; ++t) {
                const float f = (float)t / steps;
                const int i = (int)std::lround((lerpf(x0, x1, f) - cx) / mpp) + size / 2;
                const int j = (int)std::lround((lerpf(z0, z1, f) - cz) / mpp) + size / 2;
                if (i < 0 || j < 0 || i >= size || j >= size) continue;
                // a touch darker, still shaded, so the road reads as packed dirt over the terrain
                out[j * size + i] = ((out[j * size + i] >> 1) & 0x7f7f7f) | 0xff000000u;
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Trails: a seeded graph over the places, drawn as wandering rim-to-rim centre lines. Everything
// here is a pure function of the seed and the position; the caches below only save recomputing what
// this thread already asked for, and each holds exactly what a fresh computation would produce.
// ---------------------------------------------------------------------------------------------

namespace {

constexpr float kTrailCp = 32.f;         // metres between control points
constexpr float kTrailSample = 1.5f;     // metres between centreline samples
constexpr float kTrailLink = 700.f;      // a place links to places within this range
// A trail never climbs steeper than this over ~10 m. The plan says 0.35; the terrain around the spawn
// hills sustains 0.35-0.45 on ordinary straight lines, so 0.35 as a hard rejection would strand most
// places (measured: see the task report). ASH_TRAIL_GRADE overrides it for that measurement.
// The sustained-grade cap. The plan says 0.35 per sample; measured, this terrain's own 1.5 m
// micro-grades reach 1.96, so the rule is a ~10 m window and the cap is 0.45: at 0.35 only 5 of the 13
// candidate edges in the test region survive, at 0.45 nine do (the rest are water), and 0.55+ adds
// nothing. ASH_TRAIL_GRADE overrides it for sweeps.
constexpr float kTrailMaxGrade = 0.45f;

// The crest test's ring radius and rise (see crestAt). Tied to the ~70 m shoulder, the smallest
// landform the terrain ladder makes: ~40% of one is a brow you can see over.
constexpr float kCrestRing = 28.f;
constexpr float kCrestRise = 1.f;

float trailGradeLimit() {
    static const float v =
        std::getenv("ASH_TRAIL_GRADE") ? (float)std::atof(std::getenv("ASH_TRAIL_GRADE")) : kTrailMaxGrade;
    return v;
}

// The grade rule, in one place so the builder and the selftest cannot drift apart: over every ~10 m
// window of the centreline - skipping the ramps off the two settlement pads, which are built ground
// and not road - the climb averages no more than the cap.
bool trailGradeOk(const std::vector<Vec2>& poly, const std::vector<float>& h, float radiusA, float radiusB) {
    if (poly.size() < 8 || h.size() != poly.size()) return false;
    const size_t rampA = (size_t)std::lround((radiusA * 0.35f + 5.f) / kTrailSample);
    const size_t rampB = (size_t)std::lround((radiusB * 0.35f + 5.f) / kTrailSample);
    for (size_t i = 0; i + 7 < poly.size(); ++i) {
        if (i < rampA || i + 7 + rampB > poly.size() - 1) continue;
        float dl = 0;
        for (size_t k = i; k < i + 7; ++k) dl += std::hypot(poly[k + 1].x - poly[k].x, poly[k + 1].y - poly[k].y);
        if (dl < 1e-4f) return false;
        const float grade = std::fabs(h[i + 7] - h[i]) / dl;
        if (std::getenv("ASH_TRAIL_DEBUG"))
            std::printf("    grade %.2f at window %zu/%zu (%.0f,%.0f)\n", grade, i, poly.size(), poly[i].x, poly[i].y);
        if (grade > trailGradeLimit()) return false;
    }
    return true;
}
constexpr int kTrailMaxDegree = 3;       // and no place is the hub of more than three
constexpr float kTrailLateralMax = 30.f;  // how far a centreline may wander off its chord
// How far a centreline can sit off the straight chord between its two places, spline overshoot
// included: the control points are clamped to kTrailLateralMax, and the Catmull-Rom between two of
// them (kTrailCp apart) cannot bulge much past that. Crossing searches use this as a safe buffer:
// a chord this far from an edge's bounds cannot cross that edge, so its raw trail - whose build is
// the expensive thing a crossing search otherwise does for every road in the region - is skipped.
constexpr float kTrailChordBuffer = kTrailLateralMax + kTrailCp;

// Does the segment (ax, az) - (bx, bz) touch the rectangle [x0, x1] x [z0, z1]? Liang-Barsky.
bool segHitsRect(float ax, float az, float bx, float bz, float x0, float x1, float z0, float z1) {
    float t0 = 0.f, t1 = 1.f;
    const float dx = bx - ax, dz = bz - az;
    auto clip = [&](float p, float q) {
        if (p == 0.f) return q >= 0.f;  // parallel to this slab: the whole run must sit inside it
        const float r = q / p;
        if (p < 0.f) { if (r > t1) return false; if (r > t0) t0 = r; }
        else { if (r < t0) return false; if (r < t1) t1 = r; }
        return true;
    };
    return clip(-dx, ax - x0) && clip(dx, x1 - ax) && clip(-dz, az - z0) && clip(dz, z1 - az);
}
// A trunk link must head at least this far off both local links (radians), so it leaves the
// neighbourhood instead of shadowing a neighbour it is already connected to.
constexpr float kTrailTrunkSpread = PI / 3.f;

// Index of a place id in a by-position list (small lists: linear is fine and keeps this pure).
size_t mIndex(const std::vector<Structure>& nodes, int64_t id) {
    for (size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].id == id) return i;
    return 0;
}

bool isTrailNode(StructureKind k) {
    return k == StructureKind::VILLAGE || k == StructureKind::CITY || k == StructureKind::OUTPOST ||
           k == StructureKind::SHRINE || k == StructureKind::RUINS || k == StructureKind::OASIS;
}

// The cell a structure id came from: ids are cellKey(0, cx, cz), see cellKey above.
void decodeCell(int64_t id, int& cx, int& cz) {
    const uint64_t u = (uint64_t)id;
    int c = (int)(u & 0x0FFFFFFFu);
    if (c & 0x08000000) c -= 0x10000000;  // the z field is signed 28-bit
    cx = (int)(int32_t)(uint32_t)((u >> 28) & 0xFFFFFFFFu);
    cz = c;
}

float distXZ(float ax, float az, float bx, float bz) { return std::hypot(ax - bx, az - bz); }

// Distance from (x, z) to the segment a-b.
float segDist(const Vec2& a, const Vec2& b, float x, float z) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    const float ll = dx * dx + dy * dy;
    float t = ll > 1e-12f ? ((x - a.x) * dx + (z - a.y) * dy) / ll : 0.f;
    t = clampf(t, 0.f, 1.f);
    return std::hypot(x - (a.x + dx * t), z - (a.y + dy * t));
}

// Catmull-Rom through four control points, so the road curves rather than kinking at each point.
Vec2 spline(const Vec2& p0, const Vec2& p1, const Vec2& p2, const Vec2& p3, float t) {
    const float t2 = t * t, t3 = t2 * t;
    auto c = [&](float a, float b, float cc, float d) {
        return 0.5f * (2.f * b + (-a + cc) * t + (2.f * a - 5.f * b + 4.f * cc - d) * t2 +
                       (-a + 3.f * b - 3.f * cc + d) * t3);
    };
    return Vec2{c(p0.x, p1.x, p2.x, p3.x), c(p0.y, p1.y, p2.y, p3.y)};
}

// Insert `p` into a centreline, taking the new vertex's height from `heightAt(p, index)`. The
// production path samples the actual ground at the crossing.
template <typename HeightAt>
void insertTrailVertexImpl(std::vector<Vec2>& poly, std::vector<float>& h, const Vec2& p, HeightAt heightAt) {
    if (poly.size() < 2) return;
    for (const Vec2& v : poly)
        if (std::hypot(v.x - p.x, v.y - p.y) <= 1e-4f) return;  // already a vertex here
    size_t best = 1;
    float bestD = 1e9f;
    for (size_t i = 0; i + 1 < poly.size(); ++i) {
        const float d = segDist(poly[i], poly[i + 1], p.x, p.y);
        if (d < bestD - 1e-9f) {  // ties keep the earlier segment, so insertion order is stable
            bestD = d;
            best = i + 1;
        }
    }
    // how far along the chosen segment the point sits; vertices already spliced into this segment are
    // kept in that order, so several crossings on one segment stay evenly spaced
    const Vec2& s0 = poly[best - 1];
    const Vec2& s1 = poly[best];
    const float ll = (s1.x - s0.x) * (s1.x - s0.x) + (s1.y - s0.y) * (s1.y - s0.y);
    const float t = ll > 1e-12f ? ((p.x - s0.x) * (s1.x - s0.x) + (p.y - s0.y) * (s1.y - s0.y)) / ll : 0.f;
    while (best < poly.size() && segDist(s0, s1, poly[best].x, poly[best].y) <= 1e-4f) {
        const float t2 = ll > 1e-12f
                             ? ((poly[best].x - s0.x) * (s1.x - s0.x) + (poly[best].y - s0.y) * (s1.y - s0.y)) / ll
                             : 0.f;
        if (t2 > t) break;
        ++best;
    }
    (void)bestD;
    const float hh = heightAt(p, best);
    poly.insert(poly.begin() + (long)best, p);
    if (h.size() >= poly.size() - 1) h.insert(h.begin() + (long)best, hh);
}

}  // namespace

void WorldGen::trailNodes(float x, float z, float radius, std::vector<Structure>& out) const {
    out.clear();
    // Camps never link to trails. Rolling the smaller camp grid here used to
    // dominate cold partner searches, only for every result to be discarded.
    const int r = (int)std::ceil((radius + 90.f) / kBigCell);
    const int cx = (int)std::floor(x / kBigCell), cz = (int)std::floor(z / kBigCell);
    for (int dz = -r; dz <= r; ++dz) for (int dx = -r; dx <= r; ++dx) {
        const Structure s = cellStructure(0, cx + dx, cz + dz);
        if (isTrailNode(s.kind) && distXZ(s.x, s.z, x, z) <= radius) out.push_back(s);
    }
}

std::shared_ptr<const std::vector<int64_t>> WorldGen::pickedPartners(int64_t nodeId) const {
    // one shared memo: the list is a pure function of the seed and the node, and every chunk worker
    // (and both ends of every edge) asks for the same lists
    return pickedMemo_.get(nodeId, [&] {
        int cx = 0, cz = 0;
        decodeCell(nodeId, cx, cz);
        const Structure self = cellStructure(0, cx, cz);
        // The picks only ever look at places within kTrailLink of this one, so the scan needs no
        // more than that (the old 2100 m scan covered two hops, but nothing read them: `near` is
        // cut at kTrailLink below, and the answer is the same either way).
        std::vector<Structure> nodes;
        if (self.kind != StructureKind::NONE) trailNodes(self.x, self.z, kTrailLink + 1.f, nodes);

        // The places within reach, nearest first (ties broken by id so the answer is stable).
        std::vector<std::pair<float, int64_t>> near;
        for (const Structure& m : nodes) {
            if (m.id == self.id) continue;
            const float d = distXZ(m.x, m.z, self.x, self.z);
            if (d <= kTrailLink) near.emplace_back(d, m.id);
        }
        std::sort(near.begin(), near.end());

        // A place keeps two trails to its nearest neighbours, plus one "trunk": the nearest place that
        // heads somewhere new rather than tagging along the same two bearings. The trunk is what makes
        // the network a network - long chords between clusters that other trails cross - instead of a
        // scatter of short local shots, and it is why junction discs have anything to join.
        std::vector<int64_t> picks;  // what this place would build itself: two neighbours and a trunk
        float bearing[2] = {0, 0};
        int nLocal = 0;
        for (const auto& p : near) {
            if (nLocal >= 2) break;
            picks.push_back(p.second);
            const Structure& m = nodes[mIndex(nodes, p.second)];
            bearing[nLocal++] = std::atan2(m.z - self.z, m.x - self.x);
        }
        for (const auto& p : near) {
            if ((int)picks.size() >= 3) break;
            if (std::find(picks.begin(), picks.end(), p.second) != picks.end()) continue;
            const Structure& m = nodes[mIndex(nodes, p.second)];
            const float b = std::atan2(m.z - self.z, m.x - self.x);
            bool fresh = true;
            for (int i = 0; i < nLocal; ++i) {
                const float d = std::fabs(std::fmod(b - bearing[i] + PI * 3.f, PI * 2.f) - PI);
                fresh &= d >= kTrailTrunkSpread;
            }
            if (!fresh) continue;
            picks.push_back(p.second);  // the trunk
        }
        return picks;
    });
}

std::shared_ptr<const std::vector<int64_t>> WorldGen::cappedPartners(int64_t nodeId) const {
    return cappedMemo_.get(nodeId, [&] {
        int cx = 0, cz = 0;
        decodeCell(nodeId, cx, cz);
        const Structure self = cellStructure(0, cx, cz);
        // The "picked me" test below only looks at places within kTrailLink + 1 of this one, so the
        // scan needs no more than that (same reasoning as pickedPartners above).
        std::vector<Structure> nodes;
        if (self.kind != StructureKind::NONE) trailNodes(self.x, self.z, kTrailLink + 1.f, nodes);

        // my own picks, plus every place that picked me: the plan's "mutual dedup"
        std::vector<int64_t> cand = *pickedPartners(nodeId);
        for (const Structure& m : nodes) {
            if (m.id == self.id) continue;
            if (distXZ(m.x, m.z, self.x, self.z) > kTrailLink + 1.f) continue;
            for (int64_t id : *pickedPartners(m.id))
                if (id == self.id) {
                    cand.push_back(m.id);
                    break;
                }
        }
        std::sort(cand.begin(), cand.end());
        cand.erase(std::unique(cand.begin(), cand.end()), cand.end());
        std::sort(cand.begin(), cand.end(), [&](int64_t x, int64_t y) {
            const Structure& a = nodes[mIndex(nodes, x)];
            const Structure& b = nodes[mIndex(nodes, y)];
            const float da = distXZ(a.x, a.z, self.x, self.z);
            const float db = distXZ(b.x, b.z, self.x, self.z);
            return da != db ? da < db : x < y;
        });
        if ((int)cand.size() > kTrailMaxDegree) cand.resize(kTrailMaxDegree);
        return cand;
    });
}

// How bad it is to run the road through (x, z): open water, ground that is too steep, or another
// place's flatten ring. 0 is clear; larger is worse (the units are roughly metres of trouble).
float WorldGen::trailHazard(float x, float z, float dx, float dz, const std::vector<Structure>& foreign) const {
    float bad = 0;
    const Ground g = ground(x, z);
    // Depth against the spot's own surface. This used to compare against sea level, which was the
    // same thing while every river was levelled flat to the sea; a lake at +20 m and a river at +8 m
    // are water now, and a road has to treat them as such.
    const float depth = g.water - g.h;
    // Water is close to a wall for a road: a trail that touches it fails its validity test outright,
    // so the penalty has to dominate every other term or the wander will happily shave a lake corner.
    // A lake is worse than a river because a river at least has a narrow crossing.
    if (depth > -1.5f) bad += 40.f + std::min(depth, 12.f) * 8.f + (1.f - g.river) * 20.f;
    // sustained slope along the road: 11 m of it, which is the climb a walker feels (the ground's
    // 1 m-scale bumpiness is not a hill, and is not worth dodging)
    const float h1 = ground(x + dx * 5.5f, z + dz * 5.5f).h;
    const float h2 = ground(x - dx * 5.5f, z - dz * 5.5f).h;
    const float grade = std::fabs(h1 - h2) / 11.f;
    if (grade > trailGradeLimit()) bad += (grade - trailGradeLimit()) * 60.f;
    for (const Structure& s : foreign) {
        const float d = distXZ(x, z, s.x, s.z);
        const float need = s.radius * 1.35f + 2.f;
        if (d < need) bad += (need - d) * 3.f;
    }
    return bad;
}

bool WorldGen::buildRawTrail(const Structure& s, const Structure& t, RawTrail& out,
                             const std::vector<Structure>& all, const char** why) const {
    if (why) *why = "";
    const Vec2 A{s.x, s.z}, B{t.x, t.z};
    float dx = B.x - A.x, dy = B.y - A.y;
    const float L = std::sqrt(dx * dx + dy * dy);
    if (L < s.radius + t.radius + 8.f) {  // neighbours: the yards already meet
        if (why) *why = "too close";
        return false;
    }
    dx /= L;
    dy /= L;
    const Vec2 P0{A.x + dx * s.radius, A.y + dy * s.radius};  // rim to rim
    const Vec2 P1{B.x - dx * t.radius, B.y - dy * t.radius};
    const float span = (P1.x - P0.x) * dx + (P1.y - P0.y) * dy;
    if (span < 8.f) {
        if (why) *why = "span";
        return false;
    }

    // the ground the road must dodge: everything but its own two ends
    std::vector<Structure> foreign;
    for (const Structure& f : all)
        if (f.id != s.id && f.id != t.id) foreign.push_back(f);

    // Control points every ~32 m with a seeded wander: fbm lateral offset, wavelength ~40 m,
    // amplitude ~6 m, faded to nothing at both rims so the road leaves exactly at the rim.
    Rng r(mix32((uint32_t)s.id ^ (uint32_t)(t.id * 2654435761u) ^ (seed_ * 0x9E3779B1u)));
    const float phase = r.range(0.f, 4000.f), phase2 = r.range(0.f, 4000.f);
    const int ncp = std::max(4, (int)std::lround(span / kTrailCp) + 1);
    std::vector<Vec2> cp(ncp);
    std::vector<bool> settled(ncp, false);
    auto lay = [&](int i, float wob) {
        const float u = (float)i / (ncp - 1);
        const float along = span * u;
        cp[i] = Vec2{P0.x + dx * along - dy * wob, P0.y + dy * along + dx * wob};
    };
    for (int i = 0; i < ncp; ++i) {
        const float u = (float)i / (ncp - 1);
        const float along = span * u;
        const float wob = (fbm((double)(along / 40.f + phase), (double)phase2) - 0.5f) * 2.f * 6.f * std::sin(PI * u);
        lay(i, wob);
    }
    // Nudge the interior control points off trouble: try a few perpendicular offsets, keep the best.
    // The wander is clamped to kTrailLateralMax off the chord so a point of the road stays within a
    // bounded reach of its endpoints (the spatial queries rely on that bound).
    for (int it = 0; it < 6; ++it) {
        bool moved = false;
        for (int i = 1; i < ncp - 1; ++i) {
            // The hazard depends on this point, not on the neighbouring control
            // points. An unchanged optimum cannot move on any later sweep.
            if (settled[i]) continue;
            float best = trailHazard(cp[i].x, cp[i].y, dx, dy, foreign);
            if (best <= 0.f) { settled[i] = true; continue; }
            Vec2 bestP = cp[i];
            for (int k = 0; k < 9; ++k) {
                const float off = ((float)k - 4.f) * 6.f;
                const Vec2 cand{cp[i].x - dy * off, cp[i].y + dx * off};
                const float hz = trailHazard(cand.x, cand.y, dx, dy, foreign);
                if (hz < best - 1e-4f) {
                    best = hz;
                    bestP = cand;
                    // zero is the floor: no later offset can beat it, and on broken ground the
                    // nine probes were a measured share of a chunk build's cost
                    if (hz <= 0.f) break;
                }
            }
            // keep it within the lateral bound of the chord
            const float u = (float)i / (ncp - 1);
            const float along = span * u;
            const Vec2 onChord{P0.x + dx * along, P0.y + dy * along};
            const float lat = (bestP.x - onChord.x) * -dy + (bestP.y - onChord.y) * dx;
            if (std::fabs(lat) > kTrailLateralMax) {
                const float cl = clampf(lat, -kTrailLateralMax, kTrailLateralMax);
                bestP = Vec2{onChord.x - dy * cl, onChord.y + dx * cl};
            }
            if (bestP.x != cp[i].x || bestP.y != cp[i].y) {
                cp[i] = bestP;
                moved = true;
            } else settled[i] = true;
        }
        if (!moved) break;
    }

    out = RawTrail{};
    out.a = std::min(s.id, t.id);
    out.b = std::max(s.id, t.id);
    out.ka = (s.id < t.id) ? s.kind : t.kind;
    out.kb = (s.id < t.id) ? t.kind : s.kind;
    out.half = kTrailHalfWidth;
    if (!resampleTrail(cp, s, t, out)) {
        if (why) *why = "resample";
        return false;
    }
    // reject the trails that cannot be walked: water, or a grade beyond the limit.
    //
    // "Water" is a comparison against the spot's own surface, not against sea level. It used to be
    // sea level because every river was levelled flat to the sea, so ground above sea level was dry
    // ground - but a lake sits at its spill height and a river at its own elevation, and a road that
    // tests only the sea happily wades a lake at +20 m. Measured before the fix: 23 of 158 edges ran
    // through standing water at +8 m, 4.5k wet samples against 133 for the rivers they forded.
    // Water: a road may ford a river but never wade a lake. Testing only the resample points let a
    // road sneak its 1.5 m samples either side of a channel's wet notch (the test caught it later);
    // the midpoint of each pair is tested too, by interpolation - the surface and the ground both
    // vary smoothly between samples, so their difference does as well.
    {
        int wetRun = 0;
        for (size_t i = 0; i < out.poly.size(); ++i) {
            const float wd = out.w[i] - out.h[i];
            const float wm = i + 1 < out.poly.size() ? 0.5f * (wd + (out.w[i + 1] - out.h[i + 1])) : wd;
            const float wet = std::max(wd, wm);
            if (wet > kFordDepth) {
                if (why) *why = "water too deep to ford";
                return false;
            }
            if (wet > 0.f) {
                if (++wetRun > kFordRun) {
                    if (why) *why = "wading a lake";
                    return false;
                }
            } else {
                wetRun = 0;
            }
        }
    }
    for (size_t i = 0; i < out.poly.size(); ++i) {
        if (i == 0) continue;
        const float dl = std::hypot(out.poly[i].x - out.poly[i - 1].x, out.poly[i].y - out.poly[i - 1].y);
        if (dl < 1e-4f) {
            if (why) *why = "dup sample";
            return false;
        }
        (void)dl;
    }
    // never a sustained climb (the ground's own bumps are fine, a hill is not)
    if (!trailGradeOk(out.poly, out.h, s.radius, t.radius)) {
        if (why) *why = "grade";
        return false;
    }
    // and the ones that would cut through another place's yard
    for (size_t i = 0; i < out.poly.size(); ++i)
        for (const Structure& f : foreign)
            if (distXZ(out.poly[i].x, out.poly[i].y, f.x, f.z) < f.radius * 1.2f) {
                if (why) *why = "foreign yard";
                return false;
            }
    return true;
}

bool WorldGen::resampleTrail(const std::vector<Vec2>& cp, const Structure& s, const Structure& t,
                             RawTrail& out) const {
    // walk the spline densely, then emit samples every kTrailSample metres of arc length
    std::vector<Vec2> dense;
    dense.reserve(cp.size() * 8 + 2);
    for (size_t i = 0; i + 1 < cp.size(); ++i) {
        const Vec2& p0 = cp[i > 0 ? i - 1 : 0];
        const Vec2& p1 = cp[i];
        const Vec2& p2 = cp[i + 1];
        const Vec2& p3 = cp[i + 2 < cp.size() ? i + 2 : cp.size() - 1];
        for (int k = 0; k < 8; ++k) dense.push_back(spline(p0, p1, p2, p3, (float)k / 8.f));
    }
    dense.push_back(cp.back());
    // pin both ends to the rims exactly (the spline's own ends may drift a centimetre)
    const Vec2 A{s.x, s.z}, B{t.x, t.z};
    const float dx = B.x - A.x, dy = B.y - A.y;
    const float L = std::hypot(dx, dy);
    if (L < 1e-3f) return false;
    dense.front() = Vec2{A.x + dx / L * s.radius, A.y + dy / L * s.radius};
    dense.back() = Vec2{B.x - dx / L * t.radius, B.y - dy / L * t.radius};

    out.poly.clear();
    out.poly.push_back(dense.front());
    float carry = 0;
    for (size_t i = 0; i + 1 < dense.size(); ++i) {
        float seg = std::hypot(dense[i + 1].x - dense[i].x, dense[i + 1].y - dense[i].y);
        float used = 0;
        while (carry + seg - used >= kTrailSample) {
            const float need = kTrailSample - carry;
            used += need;
            const float f = (used) / std::max(seg, 1e-6f);
            out.poly.push_back(Vec2{lerpf(dense[i].x, dense[i + 1].x, f), lerpf(dense[i].y, dense[i + 1].y, f)});
            carry = 0;
        }
        carry += seg - used;
    }
    // the last sample is the far rim, however the cadence fell
    if (std::hypot(out.poly.back().x - dense.back().x, out.poly.back().y - dense.back().y) > 0.05f)
        out.poly.push_back(dense.back());
    else
        out.poly.back() = dense.back();
    if (out.poly.size() < 3) return false;

    // the ground height at every sample, and the bounds of the whole run
    out.h.resize(out.poly.size());
    out.w.resize(out.poly.size());
    out.bound = TrailBound{out.poly[0].x, out.poly[0].x, out.poly[0].y, out.poly[0].y};
    for (size_t i = 0; i < out.poly.size(); ++i) {
        const Ground g = ground(out.poly[i].x, out.poly[i].y);
        out.h[i] = g.h;
        // the surface too, while the sample is being paid for: the validity test needs it and a
        // second query per sample was a measurable share of the chunk query budget
        out.w[i] = g.water;
        out.bound.x0 = std::min(out.bound.x0, out.poly[i].x);
        out.bound.x1 = std::max(out.bound.x1, out.poly[i].x);
        out.bound.y0 = std::min(out.bound.y0, out.poly[i].y);
        out.bound.y1 = std::max(out.bound.y1, out.poly[i].y);
    }
    return true;
}

std::shared_ptr<const WorldGen::RawTrail> WorldGen::rawTrailFor(const Structure& s, const Structure& t) const {
    const std::pair<int64_t, int64_t> key{std::min(s.id, t.id), std::max(s.id, t.id)};
    const std::shared_ptr<const TrailTry> tried =
        rawTrailMemo_.get(key, [&] {
            const Structure& a = s.id < t.id ? s : t;
            const Structure& b = s.id < t.id ? t : s;
            // every place the road could pass through, camps included - not just the places it may link to
            std::vector<Structure> all;
            structuresNear((a.x + b.x) * 0.5f, (a.z + b.z) * 0.5f, distXZ(a.x, a.z, b.x, b.z) * 0.5f + 90.f, all);
            TrailTry try_;
            try_.ok = buildRawTrail(a, b, try_.trail, all, nullptr);
            return try_;
        });
    return tried->ok ? std::shared_ptr<const RawTrail>(tried, &tried->trail) : nullptr;
}

void WorldGen::trailCrossings(const RawTrail& e1, const RawTrail& e2, std::vector<Vec2>& junc) {
    // canonical order, so both ends of both edges compute the same floats
    const bool first = std::make_pair(e1.a, e1.b) < std::make_pair(e2.a, e2.b);
    const RawTrail& self = first ? e1 : e2;
    const RawTrail& other = first ? e2 : e1;
    constexpr float kEps = 1e-4f;
    for (size_t i = 0; i + 1 < self.poly.size(); ++i) {
        const Vec2& a = self.poly[i];
        const Vec2& b = self.poly[i + 1];
        const float rx = b.x - a.x, ry = b.y - a.y;
        for (size_t j = 0; j + 1 < other.poly.size(); ++j) {
            const Vec2& c = other.poly[j];
            const Vec2& d = other.poly[j + 1];
            const float sx = d.x - c.x, sy = d.y - c.y;
            const float den = rx * sy - ry * sx;
            if (std::fabs(den) < 1e-9f) continue;
            const float qx = c.x - a.x, qy = c.y - a.y;
            const float t = (qx * sy - qy * sx) / den;
            const float u = (qx * ry - qy * rx) / den;
            if (t < 0.f || t > 1.f || u < 0.f || u > 1.f) continue;
            // two edges sharing a place meet at that place's rim, and a touch at a vertex is not a
            // crossing either: only a hit interior to both centrelines makes a junction
            const bool endSelf = (i == 0 && t <= kEps) || (i + 2 == self.poly.size() && t >= 1.f - kEps);
            const bool endOther = (j == 0 && u <= kEps) || (j + 2 == other.poly.size() && u >= 1.f - kEps);
            if (endSelf || endOther) continue;
            const Vec2 p{a.x + rx * t, a.y + ry * t};
            bool dup = false;
            for (const Vec2& q : junc) dup |= std::hypot(q.x - p.x, q.y - p.y) <= kEps;
            if (!dup) junc.push_back(p);
        }
    }
}

std::shared_ptr<const WorldGen::TrailCell> WorldGen::finalTrails(const Structure& s) const {
    return finalMemo_.get(s.id, [&] {
    auto spliceGround = [&](const RawTrail& self, const std::vector<RawTrail>& others, TrailEdge& edge,
                            std::vector<float>& h, std::vector<Vec2>& junc) {
        std::vector<Vec2> mine;
        for (const RawTrail& other : others) {
            mine.clear();
            trailCrossings(self, other, mine);
            for (const Vec2& p : mine) {
                insertTrailVertexImpl(edge.poly, h, p,
                                      [&](const Vec2& q, size_t) { return height(q.x, q.y); });
                junc.push_back(p);
            }
        }
    };

    TrailCell cell;
    if (isTrailNode(s.kind)) {
        const std::vector<int64_t> partners = *cappedPartners(s.id);
        for (int64_t pid : partners) {
            if (pid <= s.id) continue;  // the lower id's cell owns the edge
            int pcx = 0, pcz = 0;
            decodeCell(pid, pcx, pcz);
            const Structure p = cellStructure(0, pcx, pcz);
            // the cap is per node, so an edge survives only if the far end kept it too: otherwise a
            // place could end up with more trails than kTrailMaxDegree and the rule would not be
            // symmetric between the two ends
            const std::vector<int64_t> back = *cappedPartners(pid);
            if (std::find(back.begin(), back.end(), s.id) == back.end()) continue;
            const std::shared_ptr<const RawTrail> rawPtr = rawTrailFor(s, p);
            if (!rawPtr) continue;
            const RawTrail& raw = *rawPtr;  // shared_ptr keeps it alive past any cache eviction
            TrailEdge e;
            e.a = raw.a;
            e.b = raw.b;
            e.ka = raw.ka;
            e.kb = raw.kb;
            e.half = raw.half;
            e.poly = raw.poly;
            std::vector<float> h = raw.h;
            // splice in the junctions: every edge this one crosses, near enough to meet it
            std::vector<Structure> others;
            // Any road that can cross this one has both its places within half its own 700 m chord
            // plus half this edge's span of this edge's bounds centre - under 710 m - so the scan
            // stops at 750 m; everything farther is enumerated, chord-pruned and never built.
            trailNodes((raw.bound.x0 + raw.bound.x1) * 0.5f, (raw.bound.y0 + raw.bound.y1) * 0.5f,
                       750.f, others);
            std::vector<RawTrail> crossing;
            for (const Structure& o : others) {
                const std::vector<int64_t> oPartners = *cappedPartners(o.id);
                for (int64_t oid : oPartners) {
                    if (oid <= o.id) continue;
                    if (o.id == s.id && oid == p.id) continue;  // the edge itself
                    // Only edges both ends kept are real edges, so only they may make a junction.
                    const std::vector<int64_t> oBack = *cappedPartners(oid);
                    if (std::find(oBack.begin(), oBack.end(), o.id) == oBack.end()) continue;
                    int ocx = 0, ocz = 0;
                    decodeCell(oid, ocx, ocz);
                    const Structure op = cellStructure(0, ocx, ocz);
                    // The other road wanders at most kTrailChordBuffer off the chord between its
                    // places, so a chord that cannot touch this edge's bounds (buffered the same)
                    // cannot cross it - and building that road's raw trail is what this loop pays
                    // for. Most of the region's roads die here, unbuilt.
                    if (!segHitsRect(o.x, o.z, op.x, op.z,
                                     raw.bound.x0 - kTrailChordBuffer, raw.bound.x1 + kTrailChordBuffer,
                                     raw.bound.y0 - kTrailChordBuffer, raw.bound.y1 + kTrailChordBuffer))
                        continue;
                    const std::shared_ptr<const RawTrail> otherPtr = rawTrailFor(o, op);
                    if (!otherPtr) continue;
                    const RawTrail& other = *otherPtr;
                    const TrailBound& ob = other.bound;
                    if (ob.x1 < raw.bound.x0 - 1.f || ob.x0 > raw.bound.x1 + 1.f ||
                        ob.y1 < raw.bound.y0 - 1.f || ob.y0 > raw.bound.y1 + 1.f)
                        continue;  // bounds apart: cannot cross
                    crossing.push_back(other);
                }
            }
            spliceGround(raw, crossing, e, h, cell.junctions);
            // per-segment grade, from the heights
            e.grade.resize(e.poly.size() > 0 ? e.poly.size() - 1 : 0);
            for (size_t i = 0; i + 1 < e.poly.size(); ++i) {
                const float dl = std::hypot(e.poly[i + 1].x - e.poly[i].x, e.poly[i + 1].y - e.poly[i].y);
                e.grade[i] = dl > 1e-4f ? std::fabs(h[i + 1] - h[i]) / dl : 0.f;
            }
            TrailBound bound{e.poly[0].x, e.poly[0].x, e.poly[0].y, e.poly[0].y};
            for (const Vec2& q : e.poly) {
                bound.x0 = std::min(bound.x0, q.x);
                bound.x1 = std::max(bound.x1, q.x);
                bound.y0 = std::min(bound.y0, q.y);
                bound.y1 = std::max(bound.y1, q.y);
            }
            cell.edges.push_back(std::move(e));
            cell.bounds.push_back(bound);
        }
    }
    // dedup the junctions this cell collected (a triple crossing is reported once)
    std::sort(cell.junctions.begin(), cell.junctions.end(),
              [](const Vec2& a, const Vec2& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
    cell.junctions.erase(std::unique(cell.junctions.begin(), cell.junctions.end(),
                                     [](const Vec2& a, const Vec2& b) {
                                         return distXZ(a.x, a.y, b.x, b.y) < 0.05f;
                                     }),
                         cell.junctions.end());
    return cell;
    });
}

void WorldGen::trailsNear(float x, float z, float radius, std::vector<TrailEdge>& out) const {
    std::vector<Structure> nodes;
    // a centreline point is at most `kTrailLateralMax` off its chord, so the owning place is within
    // this reach of any query that can see the road
    trailNodes(x, z, kTrailLink + kTrailLateralMax + radius, nodes);
    std::vector<std::pair<int64_t, int64_t>> seen;
    for (const Structure& n : nodes) {
        const std::shared_ptr<const TrailCell> cell = finalTrails(n);
        for (size_t i = 0; i < cell->edges.size(); ++i) {
            const TrailEdge& e = cell->edges[i];
            const std::pair<int64_t, int64_t> key{e.a, e.b};
            if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
            const TrailBound& b = cell->bounds[i];
            if (b.x1 < x - radius || b.x0 > x + radius || b.y1 < z - radius || b.y0 > z + radius) continue;
            bool hit = false;
            for (size_t k = 0; k + 1 < e.poly.size() && !hit; ++k)
                hit = segDist(e.poly[k], e.poly[k + 1], x, z) <= radius + e.half;
            if (!hit) continue;
            seen.push_back(key);
            out.push_back(e);
        }
    }
}

void WorldGen::trailJunctionsNear(float x, float z, float radius, std::vector<Vec2>& out) const {
    std::vector<Structure> nodes;
    trailNodes(x, z, kTrailLink + kTrailLateralMax + radius, nodes);
    // The same crossing sits in both edges' cells, so deduplicate what this call finds - but only
    // locally: `out` is an append target, and the caller's existing contents must stay untouched.
    std::vector<Vec2> found;
    for (const Structure& n : nodes) {
        const std::shared_ptr<const TrailCell> cell = finalTrails(n);
        for (const Vec2& j : cell->junctions) {
            if (distXZ(j.x, j.y, x, z) > radius) continue;
            bool dup = false;
            for (const Vec2& q : found) dup |= distXZ(q.x, q.y, j.x, j.y) < 0.05f;
            if (!dup) found.push_back(j);
        }
    }
    out.insert(out.end(), found.begin(), found.end());
}

float WorldGen::trailDistance(float x, float z) const {
    // One index per 64 m cell: the segments that can be nearest from inside it. Shared like the
    // other memos; a query inside a warm cell is a handful of segment tests.
    const int cx = (int)std::floor(x / kChunk), cz = (int)std::floor(z / kChunk);
    const std::shared_ptr<const std::vector<TrailSeg>> segs = trailIndexMemo_.get(cellKey(2, cx, cz), [&] {
        std::vector<TrailSeg> segs;
        std::vector<TrailEdge> edges;
        // every point of this cell is within half a diagonal of its centre, so a segment 64 m from
        // any of them is at most 64 + 46 m from the centre: that is the reach the index needs
        const float reach = 64.f + kChunk * 0.7072f + kTrailHalfWidth + 1.f;
        trailsNear((cx + 0.5f) * kChunk, (cz + 0.5f) * kChunk, reach, edges);
        for (const TrailEdge& e : edges)
            for (size_t i = 0; i + 1 < e.poly.size(); ++i) {
                const Vec2 a = e.poly[i], b = e.poly[i + 1];
                if (std::max(a.x, b.x) < cx*kChunk-64.f || std::min(a.x, b.x) > (cx+1)*kChunk+64.f ||
                    std::max(a.y, b.y) < cz*kChunk-64.f || std::min(a.y, b.y) > (cz+1)*kChunk+64.f) continue;
                segs.push_back(TrailSeg{a.x, a.y, b.x, b.y});
            }
        return segs;
    });
    float best = 1e9f;
    for (const TrailSeg& s : *segs) {
        const float d = segDist(Vec2{s.x0, s.y0}, Vec2{s.x1, s.y1}, x, z);
        best = std::min(best, d);
    }
    return best <= 64.f ? best : 1e9f;
}

// ---------------------------------------------------------------------------------------------
// Vista sites: a seeded grid of composed meadow spots. Everything here is a pure function of the
// seed and the position; the caches only save recomputing what this thread already asked for, and
// each holds exactly what a fresh computation would produce.
// ---------------------------------------------------------------------------------------------

namespace {

// The site lattice: rows `kVistaCellZ` apart, each staggered half a pitch against its neighbours, so a
// site's nearest neighbour is `kVistaCellX` away and the spacing reads the same in every direction (a
// square stagger put rows a whole cell apart, so a walk lengthwise between two rows skipped both while
// a walk down a row saw all of them). Neither pitch is free: a 400 m walk counts the sites inside a
// 60 m band, so
//   - the row pitch must stay above 60 m, or one walk can sweep two rows at once (8-12 sites), and
//   - the density, 1 / (kVistaCellX * kVistaCellZ), sets the mean, which has to sit mid-window of 4..7.
// 72 x 65 was the best of a sweep over every heading and phase of every lattice meeting both: 5.7
// sites per walk, with a residual ~1% of walks outside 4..7 - those are walks that thread two rows
// head-on, which no lattice avoids, hence the gate shape in worldSelftest's (c).
constexpr float kVistaCellX = 72.f;   // pitch along a row
constexpr float kVistaCellZ = 65.f;   // pitch between rows (> 60 m: twice the encounter band)
constexpr int kVistaGrid = 3;         // the cellKey grid id, after structures (0/1) and trailDistance (2)
constexpr float kVistaRadiusMax = 28.f;
static_assert(kVistaRadiusMax == VistaSite::kMaxRadius, "the header's max site radius moved");  // the largest footprint a site can roll (see rawVista)
// Recipe group masks: bit0 boulder/fern/mushroom core, bit1 flower/clover drift, bit2 grove-edge
// framing. A cell that crests or carries a trail bend takes the full mask 7 (rawVista's bonus roll);
// the rest roll over the three two-group recipes, so the richest composition is one the ground earned.
constexpr uint32_t kVistaPlainMasks[3] = {3, 5, 6};
static_assert(3.f * kVistaCellX >= 150.f && 3.f * kVistaCellZ >= 150.f,
              "vista variant period must separate identical recipes by at least 150 m");
static_assert(kVistaCellZ > 60.f, "row pitch must exceed twice the 30 m encounter band, or a walk sweeps two rows");

// Dry, open plains across the whole footprint: the centre plus eight rim samples, axial and
// diagonal, so a sliver of water or foreign biome between the axes cannot slip through. The whole
// footprint must also clear every structure flatten ring, not merely the site centre: the composition
// must not spill into a settlement's yard. The spawn village keeps a hair less margin than the rest so
// the meadow the player starts in is not a hole, and so the eligibility test stays strictly inside the
// selftest's `<=` check.
bool vistaFootprint(const WorldGen& gen, float x, float z, float r, const std::vector<Structure>& blockers) {
    static const int plains = biomeIndex("plains");
    for (int k = 0; k < 9; ++k) {
        const float a = (float)k * (PI / 4.f);
        const float px = k == 0 ? x : x + std::cos(a) * r;
        const float pz = k == 0 ? z : z + std::sin(a) * r;
        const Ground g = gen.ground(px, pz);
        // Against the spot's own surface, not sea level: a lake at +20 m is still a hole in the
        // ground you cannot sit a composed meadow moment on. This was the same sea-level blind spot
        // that let 23 trails wade lakes - measured with it fixed: 65 of 213 sites had a wet footprint.
        if (g.water - g.h > 0.02f) return false;
        if (g.mix.weight(plains) < 0.6f) return false;
    }
    for (const Structure& st : blockers)
        if (distXZ(x, z, st.x, st.z) < st.radius * 1.35f + r + (st.id == gen.spawnVillage().id ? 0.5f : 4.f))
            return false;
    return true;
}

}  // namespace

// A crest: the ground stands at least 1 m above the mean of an 8-point, 28 m ring. Heights come from
// the unflattened terrain (`raw`): a crest is a landform, and a settlement's flattened yard is not one.
//
// The ring has to match the smallest landform the terrain actually has. It was 12 m / 0.8 m back when
// every hill had a 22 m wavelength, so a 12 m ring always cut a wave. Now the smallest landform is the
// ~70 m shoulder, and a 12 m ring reads the ~18 m detail texture instead: the crest test fired on
// texture, so vista sites clustered on noise rather than on ground you can stand on and see from. A
// 28 m ring (~40% of a shoulder) with a 1 m rise is ground a walker perceives as a brow. Measured over
// the selftest walk regions, sites with a crest within 25 m: 12/0.8 -> 27.5% of plains cells, 28/1.0 ->
// 34.7%, and the second seed improves too (19.0% -> 25.0%).
bool WorldGen::crestAt(float x, float z) const {
    float mean = 0.f;
    for (int k = 0; k < 8; ++k) {
        const float a = (float)k * (PI / 4.f);
        mean += raw(x + std::cos(a) * kCrestRing, z + std::sin(a) * kCrestRing, nullptr);
    }
    return raw(x, z, nullptr) - mean / 8.f > kCrestRise;
}

// The crest nearest (x, z) that is within `reach` of it, if any; `at` receives it. One ring of eight at
// `reach`, plus (when the reach is wide enough to leave a gap between the centre and that ring) a second
// ring halfway out, offset 22.5 deg so the two rings together sample every bearing.
bool WorldGen::crestNear(float x, float z, float reach, Vec2& at) const {
    if (crestAt(x, z)) {
        at = Vec2{x, z};
        return true;
    }
    const int rings = reach > 16.f ? 2 : 1;
    bool found = false;
    float bestD = 0.f;
    for (int ring = 1; ring <= rings; ++ring) {
        const float rr = reach * (float)ring / (float)rings;
        for (int k = 0; k < 8; ++k) {
            const float a = (float)k * (PI / 4.f) + (ring == 2 ? PI / 8.f : 0.f);
            const float px = x + std::cos(a) * rr, pz = z + std::sin(a) * rr;
            if (!crestAt(px, pz)) continue;
            const float d = (px - x) * (px - x) + (pz - z) * (pz - z);
            if (!found || d < bestD) {
                bestD = d;
                at = Vec2{px, pz};
                found = true;
            }
        }
    }
    return found;
}

// A trail junction or curvature point (a direction change over ~18 m) inside the cell, if any: those
// cells get the composition bonus so following a road tours the vistas.
bool WorldGen::vistaCellBend(int cx, int cz, Vec2& at) const {
    const float x0 = cx * kVistaCellX, z0 = cz * kVistaCellZ;
    const float x1 = x0 + kVistaCellX, z1 = z0 + kVistaCellZ;
    const float qx = (x0 + x1) * 0.5f, qz = (z0 + z1) * 0.5f;
    const float radius = std::max(kVistaCellX, kVistaCellZ) * 0.75f;
    // The kept edges that can reach this cell, as raw geometry. The old shape asked trailJunctionsNear
    // + trailsNear, whose finalTrails gives every edge a 1400 m crossing search, junction splices and
    // per-sample grades - about a second per vista cell, most of a cold start - and the bend test
    // needs none of it: a spliced centreline is the same path as its raw one (splicing only inserts
    // vertices at crossings), and a junction inside the cell is a crossing of two raw centrelines that
    // both thread the cell. Same answer, a thousandth of the work.
    std::vector<Structure> nodes;
    trailNodes(qx, qz, kTrailLink + kTrailLateralMax + radius, nodes);
    // Copies: the memo values are shared_ptrs, and holding one keeps the edge alive past any
    // eviction while we copy what the tests below need.
    std::vector<RawTrail> cands;
    for (const Structure& n : nodes) {
        const std::vector<int64_t> partners = *cappedPartners(n.id);
        for (int64_t pid : partners) {
            if (pid <= n.id) continue;  // the lower id's cell owns the edge, so each edge comes once
            // the cap is per node, so an edge survives only if the far end kept it too
            const std::vector<int64_t> back = *cappedPartners(pid);
            if (std::find(back.begin(), back.end(), n.id) == back.end()) continue;
            int pcx = 0, pcz = 0;
            decodeCell(pid, pcx, pcz);
            const Structure p = cellStructure(0, pcx, pcz);
            // the chord prune from the crossing search, same reasoning: a road whose buffered
            // chord cannot touch the query's bounds cannot put a centreline or a crossing in it
            if (!segHitsRect(n.x, n.z, p.x, p.z,
                             qx - radius - kTrailChordBuffer, qx + radius + kTrailChordBuffer,
                             qz - radius - kTrailChordBuffer, qz + radius + kTrailChordBuffer))
                continue;
            const std::shared_ptr<const RawTrail> raw = rawTrailFor(n, p);
            if (!raw) continue;
            if (raw->bound.x1 < qx - radius - raw->half || raw->bound.x0 > qx + radius + raw->half ||
                raw->bound.y1 < qz - radius - raw->half || raw->bound.y0 > qz + radius + raw->half)
                continue;  // bounds apart: nothing of this road is in reach
            cands.push_back(*raw);
        }
    }
    // the segments that can meet inside the cell: a sample is kTrailSample long, so one holding a
    // point of the cell has an endpoint within its own length of it
    struct Clip { int e; size_t lo, hi; };  // segments [lo, hi]
    const float m = kTrailSample + 0.5f;
    std::vector<Clip> clips;
    for (int e = 0; e < (int)cands.size(); ++e) {
        bool any = false;
        size_t lo = 0, hi = 0;
        for (size_t i = 0; i + 1 < cands[e].poly.size(); ++i) {
            const Vec2& p = cands[e].poly[i];
            if (p.x < x0 - m || p.x >= x1 + m || p.y < z0 - m || p.y >= z1 + m) continue;
            if (!any) { lo = hi = i; any = true; }
            lo = std::min(lo, i);
            hi = std::max(hi, i + 1);
        }
        if (any) clips.push_back({e, lo, hi});
    }
    // a junction inside the cell: two kept centrelines crossing there
    for (size_t a = 0; a < clips.size(); ++a)
        for (size_t b = a + 1; b < clips.size(); ++b) {
            const RawTrail& ea = cands[clips[a].e];
            const RawTrail& eb = cands[clips[b].e];
            if (ea.a == eb.a && ea.b == eb.b) continue;
            for (size_t i = clips[a].lo; i < clips[a].hi; ++i) {
                const Vec2& p = ea.poly[i];
                const Vec2& q = ea.poly[i + 1];
                const float rx = q.x - p.x, ry = q.y - p.y;
                for (size_t j = clips[b].lo; j < clips[b].hi; ++j) {
                    const Vec2& r = eb.poly[j];
                    const Vec2& s = eb.poly[j + 1];
                    const float sx = s.x - r.x, sy = s.y - r.y;
                    const float den = rx * sy - ry * sx;
                    if (std::fabs(den) < 1e-9f) continue;
                    const float ox = r.x - p.x, oz = r.y - p.y;
                    const float t = (ox * sy - oz * sx) / den;
                    const float u = (ox * ry - oz * rx) / den;
                    if (t < 0.f || t > 1.f || u < 0.f || u > 1.f) continue;
                    // a touch at an end is not a crossing: two edges sharing a place meet at that
                    // place's rim (the same exclusion trailCrossings applies to its junctions)
                    constexpr float kEps = 1e-4f;
                    const bool endA = (i == 0 && t <= kEps) || (i + 2 == ea.poly.size() && t >= 1.f - kEps);
                    const bool endB = (j == 0 && u <= kEps) || (j + 2 == eb.poly.size() && u >= 1.f - kEps);
                    if (endA || endB) continue;
                    const Vec2 hit{p.x + rx * t, p.y + ry * t};
                    if (hit.x >= x0 && hit.x < x1 && hit.y >= z0 && hit.y < z1) {
                        at = hit;
                        return true;
                    }
                }
            }
        }
    // a direction change over ~18 m, on the same centrelines finalTrails splices
    for (const RawTrail& e : cands)
        for (size_t i = 6; i + 6 < e.poly.size(); ++i) {
            const Vec2& p = e.poly[i];
            if (p.x < x0 || p.x >= x1 || p.y < z0 || p.y >= z1) continue;
            const Vec2& a = e.poly[i - 6];
            const Vec2& b = e.poly[i + 6];
            const float ax = p.x - a.x, az = p.y - a.y, bx = b.x - p.x, bz = b.y - p.y;
            const float la = std::hypot(ax, az), lb = std::hypot(bx, bz);
            if (la < 1e-3f || lb < 1e-3f) continue;
            if ((ax * bx + az * bz) / (la * lb) < std::cos(20.f * PI / 180.f)) {
                at = p;
                return true;
            }
        }
    return false;
}

VistaSite WorldGen::rawVista(int cx, int cz) const {
    // One shared memo: sites are pure functions of the cell, and the chunk workers all roll the
    // same cells. Rejected cells are cached too (an id-0 site), so a cold query never revisits the
    // same expensive crest/eligibility work twice.
    return *rawVistaMemo_.get(cellKey(kVistaGrid, cx, cz), [&] {
    VistaSite s;
    Rng rng(hashCell(seed_, kVistaGrid, cx, cz));
    s.id = cellKey(kVistaGrid, cx, cz);
    s.seed = rng.nextU();
    // The slot: this cell's lattice point. The site does not wander off it (see kVistaCellX).
    s.x = cx * kVistaCellX + ((cz & 1) ? 0.75f : 0.25f) * kVistaCellX;
    s.z = cz * kVistaCellZ + 0.5f * kVistaCellZ;

    // Every structure whose flatten ring could reach this slot: structuresNear widens the query by the
    // ring itself, so the largest footprint (28 m) plus the keep-out covers everything the eligibility
    // test below looks at.
    std::vector<Structure> blockers;
    structuresNear(s.x, s.z, kVistaRadiusMax + 8.f, blockers);

    // Eligible or empty: the smallest legal footprint is tried first, so a cell the ground rules out
    // costs one footprint test and nothing else. It does not go hunting the cell for a legal spot - the
    // hunt moved sites up to 50 m off their slot, which put two sites inside one 60 m encounter band
    // (8 and 9 encounters on a 400 m walk) and left the vacated slot a hole the next walk fell through.
    if (!vistaFootprint(*this, s.x, s.z, 18.f, blockers)) {
        return VistaSite{};
    }

    // The bonus roll (spec: "sites get a bonus roll where a trail bends or the ground crests, so
    // following a road tours them"): a cresting cell carries the full recipe and the biggest footprint
    // the ground allows. Presence itself is never thinned - the lattice is the cadence, and dropping
    // cells would re-open the holes the walks fall through.
    Vec2 bend;
    const bool bonus = crestAt(s.x, s.z) || vistaCellBend(cx, cz, bend);
    s.recipe = bonus ? 7u : kVistaPlainMasks[rng.nextU() % 3];
    float radius = bonus ? rng.range(24.f, kVistaRadiusMax) : rng.range(18.f, kVistaRadiusMax);
    if (radius > 18.f && !vistaFootprint(*this, s.x, s.z, radius, blockers)) radius = 18.f;
    s.radius = radius;
    return s;
    });
}

VistaSite WorldGen::cellVista(int cx, int cz) const {
    // Assign a periodic variant without querying neighbouring cells. Cells with the same variant
    // are at least three whole cells apart along an axis, so their contents cannot be within 150 m.
    return *cellVistaMemo_.get(cellKey(kVistaGrid, cx, cz), [&] {
    VistaSite s = rawVista(cx, cz);
    if (s.id != 0) {
        const unsigned x = (unsigned)((cx % 4 + 4) % 4);
        const unsigned z = (unsigned)((cz % 4 + 4) % 4);
        s.recipe = (s.recipe & 7u) | ((x + 4u * z) << 4);
    }
    return s;
    });
}

void WorldGen::vistasNear(float x, float z, float radius, std::vector<VistaSite>& out) const {
    // A site's footprint reaches kVistaRadiusMax past its centre, so the cells that can answer are
    // those within radius + footprint of the query.
    const float r = std::max(0.f, radius);
    const float reach = r + kVistaRadiusMax;
    const int rx = (int)std::floor(reach / kVistaCellX) + 1;
    const int rz = (int)std::floor(reach / kVistaCellZ) + 1;
    const int cx = (int)std::floor(x / kVistaCellX), cz = (int)std::floor(z / kVistaCellZ);
    for (int dz = -rz; dz <= rz; ++dz)
        for (int dx = -rx; dx <= rx; ++dx) {
            // Skip a cell whose rectangle is out of reach before paying for its roll: the site sits at
            // the cell's slot, so a cell the reach cannot touch has nothing to answer with.
            const float gx0 = (cx + dx) * kVistaCellX, gx1 = gx0 + kVistaCellX;
            const float gz0 = (cz + dz) * kVistaCellZ, gz1 = gz0 + kVistaCellZ;
            const float ox = gx0 > x ? gx0 - x : (gx1 < x ? x - gx1 : 0.f);
            const float oz = gz0 > z ? gz0 - z : (gz1 < z ? z - gz1 : 0.f);
            if (ox * ox + oz * oz > reach * reach) continue;
            const VistaSite s = cellVista(cx + dx, cz + dz);
            // the documented contract: every site whose composition reaches within `radius`
            if (s.id != 0 && distXZ(s.x, s.z, x, z) <= r + s.radius) out.push_back(s);
        }
}

// The plains scatter budget: the sum of `density() * kChunk^2` over every rule in the plains list, i.e.
// the expected scatter instances per chunk, measured before the vista affinity pass. Task 3 rearranges
// that list - the uniform counts come down to pay for the guaranteed site cores - and the total has to
// stay within 10% of this number, or the lushness is being bought with density (the spec's anti-goal).
constexpr double kPlainsScatterBaseline = 8925.55;
// ...and the same sum without the solid-blade grass, which is 91% of it and untouched by Task 3: this
// is the number the count thinning has to balance against the affinity boost and the guaranteed cores.
constexpr double kPlainsDressingBaseline = 817.99;

#if defined(ASH_WORLDTEST)
int worldSelftest(uint32_t seed) {
    const auto t0 = std::chrono::steady_clock::now();
    WorldGen gen(seed);
    const Structure spawn = gen.spawnVillage();
    const int scx = (int)std::floor(spawn.x / kBigCell), scz = (int)std::floor(spawn.z / kBigCell);

    auto fail = [](const char* name) {
        std::printf("WORLDTEST FAIL %s\n", name);
        return 1;
    };

    // ASH_WORLDTEST=coords: the coordinate dump the shot scripts are built from (plan Task 3 step 1).
    // Coordinates are metres from the spawn, which is what ASH_SHOTS takes, so a line pastes straight
    // into a shot list; yaw is the harness's (forward = (sin yaw, cos yaw)), pointed along the trail.
    if (const char* mode = std::getenv("ASH_WORLDTEST"); mode && std::string(mode) == "coords") {
        int printed = 0;
        for (int ring = 0; ring <= 40 && printed < 20; ++ring)
            for (int dz = -ring; dz <= ring && printed < 20; ++dz)
                for (int dx = -ring; dx <= ring && printed < 20; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dz)) != ring) continue;
                    const VistaSite s = gen.cellVista(scx + dx, scz + dz);
                    if (s.id == 0) continue;
                    std::printf("site%d:%.1f:%.1f:%u:%u:%.1f\n", printed, s.x - spawn.x, s.z - spawn.z,
                                s.recipe & 7u, (s.recipe >> 4) & 15u, s.radius);
                    ++printed;
                }
        std::vector<Vec2> jn;
        gen.trailJunctionsNear(spawn.x, spawn.z, 2200.f, jn);
        for (size_t i = 0; i < jn.size() && i < 10; ++i)
            std::printf("junc%zu:%.1f:%.1f\n", i, jn[i].x - spawn.x, jn[i].y - spawn.z);
        std::vector<TrailEdge> edges;
        std::set<std::pair<int64_t, int64_t>> seen;
        for (int dz = -2; dz <= 2; ++dz)
            for (int dx = -2; dx <= 2; ++dx) {
                std::vector<TrailEdge> some;
                gen.trailsNear((scx + dx + 0.5f) * kBigCell, (scz + dz + 0.5f) * kBigCell, kBigCell * 0.75f, some);
                for (const TrailEdge& e : some)
                    if (seen.insert({e.a, e.b}).second) edges.push_back(e);
            }
        int bends = 0, borders = 0;
        std::vector<Vec2> kept;
        for (const TrailEdge& e : edges) {
            for (size_t i = 6; i + 6 < e.poly.size(); ++i) {
                const Vec2 &a = e.poly[i - 6], &p = e.poly[i], &b = e.poly[i + 6];
                const float ax = p.x - a.x, az = p.y - a.y, bx = b.x - p.x, bz = b.y - p.y;
                const float la = std::hypot(ax, az), lb = std::hypot(bx, bz);
                if (la < 1e-3f || lb < 1e-3f) continue;
                if ((ax * bx + az * bz) / (la * lb) >= std::cos(20.f * PI / 180.f)) continue;
                bool dup = false;
                for (const Vec2& k : kept) dup |= distXZ(k.x, k.y, p.x, p.y) < 60.f;
                if (dup || bends >= 10) continue;
                kept.push_back(p);
                std::printf("bend%d:%.1f:%.1f:%.3f\n", bends++, p.x - spawn.x, p.y - spawn.z,
                            std::atan2(bx, bz));
            }
            // a segment that crosses a chunk border: the seam shot stands exactly on the crossing
            for (size_t i = 0; i + 1 < e.poly.size() && borders < 5; ++i) {
                const Vec2& p = e.poly[i];
                const Vec2& q = e.poly[i + 1];
                const bool crossX = (int)std::floor(p.x / kChunk) != (int)std::floor(q.x / kChunk);
                const bool crossZ = (int)std::floor(p.y / kChunk) != (int)std::floor(q.y / kChunk);
                if (!crossX && !crossZ) continue;
                const float bx = crossX ? std::round(q.x / kChunk) * kChunk : q.x;
                const float bz = crossZ ? std::round(q.y / kChunk) * kChunk : q.y;
                const float t = crossX ? (bx - p.x) / (q.x - p.x) : (bz - p.y) / (q.y - p.y);
                const float cx = lerpf(p.x, q.x, t), cz = lerpf(p.y, q.y, t);
                std::printf("border%d:%.1f:%.1f:%.3f\n", borders++, cx - spawn.x, cz - spawn.z,
                            std::atan2(q.x - p.x, q.y - p.y));
            }
        }
        return 0;
    }

    // The region the trail contracts run over: the plan's 3x3 big cells around the spawn village. A
    // spawn the ground isolates leaves every contract vacuous - the spec allows a node with no road out
    // ("unless water isolates it"), and the grade rule turns a mountain spawn down the same way - so
    // when the spawn's own region holds no edge the region moves to the nearest big cell that has one.
    int tcx = scx, tcz = scz;
    {
        auto cellHasEdge = [&](int cx, int cz) {
            std::vector<TrailEdge> e;
            gen.trailsNear((cx + 0.5f) * kBigCell, (cz + 0.5f) * kBigCell, kBigCell * 0.75f, e);
            return !e.empty();
        };
        bool here = false;
        for (int dz = -1; dz <= 1 && !here; ++dz)
            for (int dx = -1; dx <= 1 && !here; ++dx) here = cellHasEdge(scx + dx, scz + dz);
        for (int ring = 1; ring <= 16 && !here; ++ring)
            for (int dz = -ring; dz <= ring && !here; ++dz)
                for (int dx = -ring; dx <= ring && !here; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dz)) != ring) continue;
                    if (!cellHasEdge(scx + dx, scz + dz)) continue;
                    tcx = scx + dx;
                    tcz = scz + dz;
                    here = true;
                }
        if (tcx != scx || tcz != scz)
            std::printf("worldtest: no trail around the spawn (%.0f,%.0f); trail contracts run on the 3x3 big cells "
                        "at (%d,%d), %d cells off\n",
                        spawn.x, spawn.z, tcx, tcz, std::max(std::abs(tcx - scx), std::abs(tcz - scz)));
    }
    const float rcx = (tcx + 0.5f) * kBigCell, rcz = (tcz + 0.5f) * kBigCell;

    // every place a trail in the region can touch, so the assertions can look endpoints up by id
    std::vector<Structure> pool;
    gen.structuresNear(rcx, rcz, 2200.f, pool);
    std::map<int64_t, Structure> byId;
    for (const Structure& s : pool) byId[s.id] = s;
    for (const Structure& s : gen.shrines())
        if (s.kind != StructureKind::NONE && !byId.count(s.id)) byId[s.id] = s;

    int edges = 0, junctions = 0;
    double length = 0;
    bool first = true;
    std::set<std::pair<int64_t, int64_t>> done;
    std::vector<Structure> nodes;
    for (int dz = -1; dz <= 1; ++dz)
        for (int dx = -1; dx <= 1; ++dx) {
            nodes.clear();
            gen.trailNodes((tcx + dx + 0.5f) * kBigCell, (tcz + dz + 0.5f) * kBigCell, kBigCell * 0.75f, nodes);
            for (const Structure& a : nodes) {
                std::vector<TrailEdge> e1, e2;
                gen.trailsNear(a.x, a.z, kTrailLink, e1);
                gen.trailsNear(a.x, a.z, kTrailLink, e2);
                // (a) two queries agree, bytes and all
                if (e1.size() != e2.size()) return fail("a: deterministic count");
                for (size_t i = 0; i < e1.size(); ++i) {
                    if (e1[i].poly.size() != e2[i].poly.size() || e1[i].a != e2[i].a || e1[i].b != e2[i].b)
                        return fail("a: deterministic polys");
                    for (size_t k = 0; k < e1[i].poly.size(); ++k)
                        if (e1[i].poly[k].x != e2[i].poly[k].x || e1[i].poly[k].y != e2[i].poly[k].y)
                            return fail("a: deterministic vertices");
                }
                for (const TrailEdge& e : e1) {
                    if (!done.insert({e.a, e.b}).second) continue;
                    if (e.poly.size() < 3) return fail("poly too short");
                    const auto ia = byId.find(e.a), ib = byId.find(e.b);
                    if (ia == byId.end() || ib == byId.end()) return fail("b: endpoint not a place");
                    // (b) the ends sit on the endpoints' rims
                    if (std::fabs(distXZ(e.poly.front().x, e.poly.front().y, ia->second.x, ia->second.z) -
                                  ia->second.radius) > 0.3f)
                        return fail("b: near rim");
                    if (std::fabs(distXZ(e.poly.back().x, e.poly.back().y, ib->second.x, ib->second.z) -
                                  ib->second.radius) > 0.3f)
                        return fail("b: far rim");
                    if (e.grade.size() != e.poly.size() - 1) return fail("d: grade length");
                    float len = 0;
                    // (c) Dry, except for a ford. Water is the spot's own surface now, so "dry" cannot
                    // be a sea-level test, and a road between two fixed places may legitimately have
                    // to cross a river - a ford is what a road does at a river. What it may never do
                    // is wade: a stretch of standing water longer than a few samples is a road through
                    // a lake, which is what the sea-level test used to allow without noticing.
                    int wetRun = 0;
                    for (size_t i = 0; i + 1 < e.poly.size(); ++i) {
                        const float dl = distXZ(e.poly[i].x, e.poly[i].y, e.poly[i + 1].x, e.poly[i + 1].y);
                        len += dl;
                        const Vec2 mid{lerpf(e.poly[i].x, e.poly[i + 1].x, 0.5f),
                                       lerpf(e.poly[i].y, e.poly[i + 1].y, 0.5f)};
                        // (c) dry, or a ford: a river is crossed in a stride or two at about its own
                        // depth (kRiverMinDepth by construction), a lake is waded for hundreds of
                        // metres - the bounds are the builder's own (kFordDepth, kFordRun), on the
                        // same samples plus the midpoints, so a road that only squeezed its samples
                        // past a channel cannot pass here
                        const float wd = std::max(gen.waterDepth(e.poly[i].x, e.poly[i].y),
                                                  gen.waterDepth(mid.x, mid.y));
                        if (wd > 0.f) {
                            if (wd > kFordDepth) {
                                std::printf("worldtest: edge %lld->%lld wades %.2f m at (%.0f,%.0f)\n",
                                            (long long)e.a, (long long)e.b, wd, e.poly[i].x, e.poly[i].y);
                                return fail("c: water too deep to walk");
                            }
                            if (++wetRun > kFordRun) return fail("c: wading a lake");
                        } else {
                            wetRun = 0;
                        }
                        // (d) the per-segment metadata matches the real heights
                        const float dh = std::fabs(gen.height(e.poly[i + 1].x, e.poly[i + 1].y) -
                                                   gen.height(e.poly[i].x, e.poly[i].y));
                        if (dl > 1e-4f && std::fabs(e.grade[i] - dh / dl) > 0.02f) return fail("d: grade metadata");
                        // (e) out of every other place's yard
                        for (const auto& kv : byId) {
                            if (kv.first == e.a || kv.first == e.b) continue;
                            if (distXZ(e.poly[i].x, e.poly[i].y, kv.second.x, kv.second.z) <
                                kv.second.radius * 1.2f)
                                return fail("e: foreign yard");
                        }
                        // (g) the distance query finds the road, and the road only
                        if (gen.trailDistance(mid.x, mid.y) > 0.2f) return fail("g: trailDistance");
                    }
                    // (d) no sustained climb anywhere between the two pad ramps - the same rule the
                    // builder enforces, on the heights measured independently here
                    {
                        std::vector<float> hh(e.poly.size());
                        for (size_t i = 0; i < e.poly.size(); ++i)
                            hh[i] = gen.height(e.poly[i].x, e.poly[i].y);
                        if (!trailGradeOk(e.poly, hh, ia->second.radius, ib->second.radius)) return fail("d: grade");
                    }
                    // (g) and reports nothing far from any road
                    const float offX = e.poly[e.poly.size() / 2].x + 300.f, offZ = e.poly[e.poly.size() / 2].y;
                    if (gen.trailDistance(offX, offZ) < 1e8f) {
                        std::vector<TrailEdge> other;
                        gen.trailsNear(offX, offZ, 64.f, other);
                        if (other.empty()) return fail("g: trailDistance too far");
                    }
                    length += len;
                    ++edges;
                    first = false;
                }
            }
        }
    (void)first;

    // (f) every crossing is planarised into a junction both edges carry a vertex at
    std::vector<TrailEdge> all;
    std::set<std::pair<int64_t, int64_t>> seen;
    for (int dz = -2; dz <= 2; ++dz)
        for (int dx = -2; dx <= 2; ++dx) {
            std::vector<TrailEdge> some;
            gen.trailsNear((tcx + dx + 0.5f) * kBigCell, (tcz + dz + 0.5f) * kBigCell, kBigCell * 0.75f, some);
            for (const TrailEdge& e : some)
                if (seen.insert({e.a, e.b}).second) all.push_back(e);
        }
    if (std::getenv("ASH_TRAIL_DEBUG")) {
        // how close do distinct edges come to each other? (0 junctions needs to be a fact, not a miss)
        std::map<int, int> close;
        float best = 1e9f;
        for (size_t i = 0; i < all.size(); ++i)
            for (size_t j = i + 1; j < all.size(); ++j) {
                if (all[i].a == all[j].a || all[i].a == all[j].b || all[i].b == all[j].a || all[i].b == all[j].b)
                    continue;
                float mind = 1e9f;
                for (const Vec2& p : all[i].poly)
                    for (size_t k = 0; k + 1 < all[j].poly.size(); ++k)
                        mind = std::min(mind, segDist(all[j].poly[k], all[j].poly[k + 1], p.x, p.y));
                best = std::min(best, mind);
                close[(int)(mind / 10.f)]++;
            }
        std::printf("worldtest diag: %d edges, closest distinct pair %.1f m\n", (int)all.size(), best);
        for (const auto& kv : close) std::printf("  %d pairs within %d0-%d0 m\n", kv.second, kv.first, kv.first + 1);
    }

    // (h) the cap and its symmetry: no place keeps more than three trails, and every edge that exists
    // is one both of its ends kept (a one-sided partner listing simply is not an edge)
    {
        std::map<int64_t, int> degree;
        for (const TrailEdge& e : all) {
            const std::vector<int64_t> pa = *gen.cappedPartners(e.a);
            const std::vector<int64_t> pb = *gen.cappedPartners(e.b);
            if (std::find(pa.begin(), pa.end(), e.b) == pa.end()) return fail("h: a did not keep b");
            if (std::find(pb.begin(), pb.end(), e.a) == pb.end()) return fail("h: b did not keep a");
            if (++degree[e.a] > kTrailMaxDegree) return fail("h: degree cap");
            if (++degree[e.b] > kTrailMaxDegree) return fail("h: degree cap");
        }
    }

    for (size_t i = 0; i < all.size(); ++i)
        for (size_t j = i + 1; j < all.size(); ++j)
            for (size_t p = 0; p + 1 < all[i].poly.size(); ++p)
                for (size_t q = 0; q + 1 < all[j].poly.size(); ++q) {
                    const Vec2& A = all[i].poly[p];
                    const Vec2& B = all[i].poly[p + 1];
                    const Vec2& C = all[j].poly[q];
                    const Vec2& D = all[j].poly[q + 1];
                    const float rx = B.x - A.x, ry = B.y - A.y, sx = D.x - C.x, sy = D.y - C.y;
                    const float den = rx * sy - ry * sx;
                    if (std::fabs(den) < 1e-9f) continue;
                    const float qx = C.x - A.x, qy = C.y - A.y;
                    const float t = (qx * sy - qy * sx) / den, u = (qx * ry - qy * rx) / den;
                    if (t < 0.f || t > 1.f || u < 0.f || u > 1.f) continue;
                    const Vec2 x{A.x + rx * t, A.y + ry * t};
                    std::vector<Vec2> jn;
                    gen.trailJunctionsNear(x.x, x.y, 40.f, jn);
                    bool found = false;
                    for (const Vec2& j : jn) found |= distXZ(j.x, j.y, x.x, x.y) <= 0.75f;
                    if (!found) return fail("f: junction point");
                    bool onA = false, onB = false;
                    for (const Vec2& v : all[i].poly) onA |= distXZ(v.x, v.y, x.x, x.y) <= 0.75f;
                    for (const Vec2& v : all[j].poly) onB |= distXZ(v.x, v.y, x.x, x.y) <= 0.75f;
                    if (!onA || !onB) return fail("f: junction vertex");
                }
    {
        std::vector<Vec2> jn;
        gen.trailJunctionsNear(spawn.x, spawn.z, 3000.f, jn);
        junctions = (int)jn.size();
    }
    // (i) trailJunctionsNear appends: it never sorts, reorders or drops the caller's existing points,
    // and deduplicates only the junctions it just found.
    {
        std::vector<Vec2> out = {{spawn.x + 9000.f, spawn.z}, {spawn.x + 9000.f, spawn.z}};
        const std::vector<Vec2> prefix = out;
        gen.trailJunctionsNear(spawn.x, spawn.z, 3000.f, out);
        if (out.size() < prefix.size()) return fail("i: append shrank out");
        for (size_t i = 0; i < prefix.size(); ++i)
            if (out[i].x != prefix[i].x || out[i].y != prefix[i].y) return fail("i: append changed out");
        for (size_t i = prefix.size(); i < out.size(); ++i)
            for (size_t k = prefix.size(); k < i; ++k)
                if (distXZ(out[i].x, out[i].y, out[k].x, out[k].y) < 0.05f)
                    return fail("i: appended duplicate");
    }
    // (f2) the planarisation itself, on a synthetic crossing: the world does not promise a pair of
    // edges meeting inside this patch, so pin the arithmetic directly, both ways round.
    {
        WorldGen::RawTrail ea, eb;
        ea.a = 11;
        ea.b = 22;
        ea.poly = {{0, 0}, {12, 0}, {20, 0}};  // the crossing at x = 10 is interior to segment 0
        ea.h = {0, 0, 0};
        eb.a = 11;
        eb.b = 33;
        eb.poly = {{10, -5}, {10, 1}, {10, 6}};
        eb.h = {0, 0, 0};
        std::vector<Vec2> junc;
        WorldGen::trailCrossings(ea, eb, junc);
        if (junc.size() != 1) return fail("f2: one crossing");
        if (std::fabs(junc[0].x - 10.f) > 1e-3f || std::fabs(junc[0].y) > 1e-3f) return fail("f2: crossing point");
        // the point must not depend on the order the pair is handed over in
        std::vector<Vec2> other;
        WorldGen::trailCrossings(eb, ea, other);
        if (other.size() != 1 || other[0].x != junc[0].x || other[0].y != junc[0].y)
            return fail("f2: canonical order");
        // parallel segments and a mere touch at a vertex are not junctions
        WorldGen::RawTrail ec = ea;
        ec.poly = {{0, 3}, {10, 3}, {20, 3}};
        std::vector<Vec2> none;
        WorldGen::trailCrossings(ea, ec, none);
        if (!none.empty()) return fail("f2: parallel counted");
        WorldGen::RawTrail ed = ea;
        ed.poly = {{20, 0}, {30, 5}, {30, 9}};
        std::vector<Vec2> touching;
        WorldGen::trailCrossings(ea, ed, touching);
        if (!touching.empty()) return fail("f2: merely touching counted");
        // and the production splice - the ground-sampled insert finalTrails uses - puts that exact
        // vertex into the centreline, keeping the samples in order and the heights in step
        TrailEdge se;
        se.poly = ea.poly;
        std::vector<float> sh;
        for (const Vec2& v : se.poly) sh.push_back(gen.height(v.x, v.y));
        auto spliceGround = [&](const Vec2& p) {
            insertTrailVertexImpl(se.poly, sh, p, [&](const Vec2& q, size_t) { return gen.height(q.x, q.y); });
        };
        spliceGround(junc[0]);
        if (se.poly.size() != ea.poly.size() + 1) return fail("f3: spliced one vertex");
        if (sh.size() != se.poly.size()) return fail("f3: heights kept in step");
        bool atHit = false;
        for (size_t i = 0; i < se.poly.size(); ++i)
            if (std::hypot(se.poly[i].x - junc[0].x, se.poly[i].y - junc[0].y) < 1e-6f) {
                atHit = true;
                if (std::fabs(sh[i] - gen.height(junc[0].x, junc[0].y)) > 1e-5f)
                    return fail("f3: height not ground");
            }
        if (!atHit) return fail("f3: spliced vertex is the crossing");
        // splicing the same crossing twice must not duplicate the vertex
        spliceGround(junc[0]);
        if (se.poly.size() != ea.poly.size() + 1) return fail("f3: idempotent");
    }
    // (f4) a spliced junction takes the ground height at the crossing, not a midpoint between the
    // samples it lands between. Find a spot near spawn where those two actually differ.
    {
        Vec2 p{spawn.x, spawn.z};
        std::vector<Vec2> poly;
        std::vector<float> h;
        bool distinguishes = false;
        for (int k = 0; k < 96 && !distinguishes; ++k) {
            const float ang = (float)k * (2.f * PI / 96.f);
            const float r = 12.f + (float)(k % 8) * 7.f;
            const Vec2 c{spawn.x + std::cos(ang) * r, spawn.z + std::sin(ang) * r};
            const Vec2 a{c.x - std::cos(ang) * 10.f, c.y - std::sin(ang) * 10.f};
            const Vec2 b{c.x + std::cos(ang) * 10.f, c.y + std::sin(ang) * 10.f};
            const float ha = gen.height(a.x, a.y), hb = gen.height(b.x, b.y), hp = gen.height(c.x, c.y);
            if (std::fabs(hp - 0.5f * (ha + hb)) <= 0.05f) continue;
            p = c;
            poly = {a, b};
            h = {ha, hb};
            distinguishes = true;
        }
        if (!distinguishes) return fail("f4: no sloped test crossing");
        const float ground = gen.height(p.x, p.y);
        insertTrailVertexImpl(poly, h, p,
                              [&](const Vec2& q, size_t) { return gen.height(q.x, q.y); });
        if (poly.size() != 3 || h.size() != 3) return fail("f4: inserted vertex");
        size_t at = 0;
        while (at < poly.size() && distXZ(poly[at].x, poly[at].y, p.x, p.y) > 1e-6f) ++at;
        if (at == poly.size()) return fail("f4: junction vertex");
        if (std::fabs(h[at] - ground) > 1e-5f) return fail("f4: height not ground");
    }
    // ---------------------------------------------------------------------------------------------
    // Trail rendering (plan Task 4): a centreline clipped to two neighbouring chunks covers its
    // length exactly once. Every border vertex is built bit-identically by both chunks (a clip
    // point is computed from the same segment endpoints in the same order), so no alpha seam can
    // open where the ribbons meet, and no ground point is covered by both.
    // ---------------------------------------------------------------------------------------------
    {
        Rng clipRng(mix32(seed ^ 0xC11F1E32u));
        int badLen = 0, badSeam = 0, badOverlap = 0, seams = 0;
        auto pieceLen = [](const std::vector<std::vector<Vec2>>& ps) {
            double L = 0;
            for (const auto& q : ps)
                for (size_t i = 0; i + 1 < q.size(); ++i)
                    L += std::hypot((double)q[i + 1].x - q[i].x, (double)q[i + 1].y - q[i].y);
            return L;
        };
        auto mid = [](const Vec2& a, const Vec2& b) { return Vec2{0.5f * (a.x + b.x), 0.5f * (a.y + b.y)}; };
        auto inRect = [](const Vec2& p, float x0, float z0, float x1, float z1) {
            return p.x >= x0 && p.x < x1 && p.y >= z0 && p.y < z1;
        };
        for (int t = 0; t < 200; ++t) {
            // two adjacent kChunk squares sharing one edge, like two streamed chunks
            const float bx = (float)((int)(clipRng.next() * 40.f) - 20) * kChunk;
            const float bz = (float)((int)(clipRng.next() * 40.f) - 20) * kChunk;
            const bool alongZ = clipRng.next() < 0.5f;  // shared edge runs along z (side by side) or x
            const float ax0 = bx, az0 = bz, ax1 = bx + kChunk, az1 = bz + kChunk;
            const float bx0 = alongZ ? ax1 : bx, bz0 = alongZ ? bz : az1;
            const float bx1 = alongZ ? bx + 2.f * kChunk : ax1, bz1 = alongZ ? az1 : bz + 2.f * kChunk;
            const float xe = alongZ ? ax1 : az1;                // where the shared edge sits on its axis
            const float olo = alongZ ? az0 : ax0, ohi = alongZ ? az1 : ax1;  // ...and the range it spans
            // a random walk inside the union of the two squares, occasionally landing exactly on the
            // shared edge (a rim vertex) or running a whole segment along it
            std::vector<Vec2> poly;
            {
                const float ux0 = bx + 2.f, ux1 = (alongZ ? bx1 : ax1) - 2.f;
                const float uz0 = bz + 2.f, uz1 = (alongZ ? az1 : bz1) - 2.f;
                Vec2 p{lerpf(ux0, ux1, clipRng.next()), lerpf(uz0, uz1, clipRng.next())};
                poly.push_back(p);
                const int n = 8 + (int)(clipRng.next() * 20.f);
                for (int i = 0; i < n; ++i) {
                    const float a = clipRng.next() * 2.f * PI, r = 1.f + clipRng.next() * 6.f;
                    Vec2 q{p.x + std::cos(a) * r, p.y + std::sin(a) * r};
                    q.x = clampf(q.x, ux0, ux1);
                    q.y = clampf(q.y, uz0, uz1);
                    if (clipRng.next() < 0.12f) {  // exactly on the shared border
                        if (alongZ) q.x = xe;
                        else q.y = xe;
                    }
                    if (std::hypot(q.x - p.x, q.y - p.y) < 0.25f) continue;
                    poly.push_back(q);
                    p = q;
                }
            }
            const std::vector<std::vector<Vec2>> pa = clipTrailToRect(poly, ax0, az0, ax1, az1);
            const std::vector<std::vector<Vec2>> pb = clipTrailToRect(poly, bx0, bz0, bx1, bz1);
            // (t1) the pair keeps every metre of the walk exactly once
            if (std::fabs(pieceLen(pa) + pieceLen(pb) - pieceLen({poly})) > 1e-4) ++badLen;
            // (t2) no segment belongs to both chunks: a segment's midpoint lies inside its own
            // chunk's half-open square and outside the neighbour's
            for (const auto& q : pa)
                for (size_t i = 0; i + 1 < q.size(); ++i)
                    if (inRect(mid(q[i], q[i + 1]), bx0, bz0, bx1, bz1)) ++badOverlap;
            for (const auto& q : pb)
                for (size_t i = 0; i + 1 < q.size(); ++i)
                    if (inRect(mid(q[i], q[i + 1]), ax0, az0, ax1, az1)) ++badOverlap;
            // (t3) the clip points where the walk crosses the shared edge: both chunks carry the
            // exact same vertex, bit for bit (a corner exit hands over to the diagonal chunk; the
            // walk stays 2 m off the corners, so only its own crossings are counted)
            std::vector<Vec2> sa, sb;
            auto ends = [&](const std::vector<std::vector<Vec2>>& ps, std::vector<Vec2>& out) {
                for (const auto& q : ps) {
                    if (q.size() < 2) continue;
                    for (const Vec2* m : {&q.front(), &q.back()}) {
                        if (std::fabs((alongZ ? m->x : m->y) - xe) > 1e-7f) continue;
                        const float o = alongZ ? m->y : m->x;
                        if (std::fabs(o - olo) < 1e-3f || std::fabs(o - ohi) < 1e-3f) continue;
                        // the walk's own first/last point sitting on the border is no handover: the
                        // line ends there, so only its own chunk draws that vertex
                        if ((m->x == poly.front().x && m->y == poly.front().y) ||
                            (m->x == poly.back().x && m->y == poly.back().y))
                            continue;
                        out.push_back(*m);
                    }
                }
            };
            ends(pa, sa);
            ends(pb, sb);
            seams += (int)sa.size();
            bool mismatch = sa.size() != sb.size();
            if (!mismatch) {
                auto byXYd = [](const Vec2& a, const Vec2& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; };
                auto ta = sa, tb = sb;
                std::sort(ta.begin(), ta.end(), byXYd);
                std::sort(tb.begin(), tb.end(), byXYd);
                for (size_t i = 0; i < ta.size(); ++i)
                    if (ta[i].x != tb[i].x || ta[i].y != tb[i].y) mismatch = true;
            }
            if (std::getenv("ASH_CLIP_DEBUG") && mismatch) {
                auto dump = [&](const char* tag, const std::vector<std::vector<Vec2>>& ps) {
                    std::printf("%s %d pieces:", tag, (int)ps.size());
                    for (const auto& q : ps) {
                        std::printf(" [");
                        for (const Vec2& v : q) std::printf("(%.6g,%.6g)", v.x, v.y);
                        std::printf("]");
                    }
                    std::printf("\n");
                };
                std::printf("walk %d: alongZ %d rects A[%.1f,%.1f,%.1f,%.1f] B[%.1f,%.1f,%.1f,%.1f] xe %.1f\n",
                            t, (int)alongZ, ax0, az0, ax1, az1, bx0, bz0, bx1, bz1, xe);
                dump("poly", {poly});
                dump("pa", pa);
                dump("pb", pb);
                std::printf("sa %d sb %d\n", (int)sa.size(), (int)sb.size());
            }
            if (sa.size() != sb.size()) {
                ++badSeam;
                continue;
            }
            auto byXY = [](const Vec2& a, const Vec2& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; };
            std::sort(sa.begin(), sa.end(), byXY);
            std::sort(sb.begin(), sb.end(), byXY);
            for (size_t i = 0; i < sa.size(); ++i)
                if (sa[i].x != sb[i].x || sa[i].y != sb[i].y) {
                    ++badSeam;
                    break;
                }        }
        std::printf("worldtest clip: 200 walks, %d border crossings, bad length %d seam %d overlap %d\n", seams,
                    badLen, badSeam, badOverlap);
        if (badLen) return fail("clip t1: the pair lost or double-counted length");
        if (badOverlap) return fail("clip t2: a segment in both chunks");
        if (badSeam) return fail("clip t3: border vertices differ between the chunks");
    }
    // ---------------------------------------------------------------------------------------------
    // Vistas (plan Task 2): the site grid is pure, eligible, cadenced and biased to crests and
    // trail bends, and its recipes vary within sight.
    // ---------------------------------------------------------------------------------------------
    const int vistaPlains = biomeIndex("plains");

    // The region the site assertions run over: the plan's 3x3 big cells around the spawn village, plus
    // the cell each cadence walk crosses, so a seed whose spawn is not in the plains (the spawn pick
    // accepts forest, and the plains can be a patch kilometres off) still has its sites asserted.
    std::vector<VistaSite> region;
    int badDeterminism = 0, badNear = 0;
    auto collectRegion = [&](float qx, float qz) {
        std::vector<VistaSite> once, twice;
        gen.vistasNear(qx, qz, kBigCell * 0.72f, once);
        gen.vistasNear(qx, qz, kBigCell * 0.72f, twice);
        // (a) two queries agree, field for field
        if (once.size() != twice.size()) ++badDeterminism;
        for (size_t i = 0; i < once.size() && i < twice.size(); ++i) {
            const VistaSite& p = once[i];
            const VistaSite& q = twice[i];
            if (p.id != q.id || p.x != q.x || p.z != q.z || p.radius != q.radius || p.recipe != q.recipe ||
                p.seed != q.seed)
                ++badDeterminism;
            // every returned site's footprint must reach the query point
            if (distXZ(p.x, p.z, qx, qz) > kBigCell * 0.72f + p.radius) ++badNear;
            bool dup = false;
            for (const VistaSite& v : region) dup |= v.id == p.id;
            if (!dup) region.push_back(p);
        }
    };
    for (int dz = -1; dz <= 1; ++dz)
        for (int dx = -1; dx <= 1; ++dx)
            collectRegion((scx + dx + 0.5f) * kBigCell, (scz + dz + 0.5f) * kBigCell);

    // (c) cadence: five seeded 400 m walks in open plains near spawn
    Rng walkRng(mix32(seed ^ 0x51A7A123u));
    std::vector<int> encounters, crossings;
    std::printf("worldtest vista walks:\n");
    // "Open plains" means ground the site layer is allowed to use: dry, plains-dominant end to end,
    // and with every lattice slot the 30 m encounter band sweeps carrying a site. Water, biome blends
    // and settlement yards are site-free by contract (b), so a walk through them would count those
    // holes and measure the terrain instead of the cadence.
    auto corridorOpen = [&](const Vec2& c, float h) {
        const Vec2 dir{std::cos(h), std::sin(h)};
        for (float t = 0.f; t <= 400.f; t += 25.f) {
            const float x = c.x + dir.x * t, z = c.y + dir.y * t;
            if (gen.waterDepth(x, z) > 0.f) return false;
            if (gen.biomes(x, z).weight(vistaPlains) < 0.6f) return false;
        }
        const Vec2 e{c.x + dir.x * 400.f, c.y + dir.y * 400.f};
        const int i0 = (int)std::floor((std::min(c.x, e.x) - kVistaCellX) / kVistaCellX);
        const int i1 = (int)std::floor((std::max(c.x, e.x) + kVistaCellX) / kVistaCellX);
        const int j0 = (int)std::floor((std::min(c.y, e.y) - kVistaCellZ) / kVistaCellZ);
        const int j1 = (int)std::floor((std::max(c.y, e.y) + kVistaCellZ) / kVistaCellZ);
        for (int cz = j0; cz <= j1; ++cz)
            for (int cx = i0; cx <= i1; ++cx) {
                const float sx = cx * kVistaCellX + ((cz & 1) ? 0.75f : 0.25f) * kVistaCellX;
                const float sz = cz * kVistaCellZ + 0.5f * kVistaCellZ;
                // distance to the walked segment, end caps included: what the count below measures
                const float along = clampf((sx - c.x) * dir.x + (sz - c.y) * dir.y, 0.f, 400.f);
                const float dx = sx - (c.x + dir.x * along), dz = sz - (c.y + dir.y * along);
                if (dx * dx + dz * dz > 30.f * 30.f) continue;
                if (gen.cellVista(cx, cz).id == 0) return false;
            }
        return true;
    };
    // Candidate starts, nearest first: an outward scan at 128 m steps, out to ~8 km. The spawn pick
    // accepts forest as well as plains and the plains can be one small patch, so open ground is looked
    // for instead of assumed at the spawn; the site layer is plains-only (v1), so a walk has to be.
    std::vector<Vec2> starts;
    for (int ring = 0; ring <= 64 && (int)starts.size() < 800; ++ring) {
        const float r = (float)ring * 128.f;
        const int n = ring == 0 ? 1 : std::max(12, std::min(8 * ring, 96));
        for (int i = 0; i < n && (int)starts.size() < 800; ++i) {
            const float a = 2.f * PI * (float)i / (float)n + (float)ring * 0.37f;
            const Vec2 p{spawn.x + std::cos(a) * r, spawn.z + std::sin(a) * r};
            if (gen.waterDepth(p.x, p.y) > 0.f) continue;
            if (gen.biomes(p.x, p.y).weight(vistaPlains) < 0.6f) continue;
            starts.push_back(p);
        }
    }
    if (starts.empty()) return fail("c: no open plains anywhere near spawn");
    std::vector<Vec2> chosen, walkMids;
    for (int w = 0; w < 5; ++w) {
        Vec2 start{0.f, 0.f};
        float heading = 0.f;
        float startPlains = 0.f;
        auto take = [&](const Vec2& c, float h) {
            for (const Vec2& p : chosen)
                if (distXZ(p.x, p.y, c.x, c.y) < 120.f) return false;  // five walks, five places
            if (!corridorOpen(c, h)) return false;
            start = c;
            heading = h;
            startPlains = gen.biomes(c.x, c.y).weight(vistaPlains);
            chosen.push_back(c);
            return true;
        };
        // Seeded draws first, so different seeds walk different ground; then a deterministic sweep.
        bool found = false;
        for (int tries = 0; tries < 800 && !found; ++tries) {
            const Vec2& c = starts[walkRng.nextU() % (uint32_t)starts.size()];
            if (take(c, walkRng.next() * 2.f * PI)) found = true;
        }
        for (size_t i = 0; i < starts.size() && !found; ++i)
            for (int hi = 0; hi < 12 && !found; ++hi)
                if (take(starts[i], (float)hi * (2.f * PI / 12.f) + (float)i * 0.13f)) found = true;
        if (!found) return fail("c: no open-plains walk start");
        const Vec2 dir{std::cos(heading), std::sin(heading)};
        const Vec2 mid{start.x + dir.x * 200.f, start.y + dir.y * 200.f};
        walkMids.push_back(mid);
        std::vector<VistaSite> cand;
        gen.vistasNear(mid.x, mid.y, 260.f, cand);
        std::vector<Vec2> path;
        for (float t = 0.f; t <= 400.f; t += 2.f) path.push_back({start.x + dir.x * t, start.y + dir.y * t});
        std::set<int64_t> hit;
        int cross = 0;
        for (const VistaSite& s : cand) {
            bool wasIn = false, inside = false;
            for (const Vec2& p : path) {
                const bool in = distXZ(p.x, p.y, s.x, s.z) <= 30.f;
                if (in != wasIn) ++cross;  // a radius boundary crossing (the alternate reading)
                inside |= in;
                wasIn = in;
            }
            if (inside) hit.insert(s.id);
        }
        encounters.push_back((int)hit.size());
        crossings.push_back(cross);
        std::printf("  walk %d: start (%.1f,%.1f) heading %.4f rad, plains %.2f, %d candidates, %d sites, "
                    "%d radius crossings\n",
                    w, start.x, start.y, heading, startPlains, (int)cand.size(), (int)hit.size(), cross);
    }

    for (const Vec2& m : walkMids) collectRegion(m.x, m.y);

    int badRecipe = 0, badRadius = 0, badPair = 0, badStruct = 0, badFoot = 0, badBonus = 0, biased = 0;
    for (size_t i = 0; i < region.size(); ++i) {
        const VistaSite& s = region[i];
        const int mask = (int)(s.recipe & 7u);
        if (mask != 3 && mask != 5 && mask != 6 && mask != 7) ++badRecipe;
        if (!(s.radius >= 18.f && s.radius <= 28.f)) ++badRadius;
        for (size_t j = i + 1; j < region.size(); ++j)
            if (distXZ(s.x, s.z, region[j].x, region[j].z) < 150.f && s.recipe == region[j].recipe) ++badPair;
        // (b) no structure flatten ring under the site, and the footprint is dry open plains
        std::vector<Structure> near;
        gen.structuresNear(s.x, s.z, 120.f, near);
        for (const Structure& st : near)
            if (distXZ(s.x, s.z, st.x, st.z) <= st.radius * 1.35f + s.radius) ++badStruct;
        for (int k = 0; k < 9; ++k) {
            const float a = (float)k * (PI / 4.f);
            const float px = k == 0 ? s.x : s.x + std::cos(a) * s.radius;
            const float pz = k == 0 ? s.z : s.z + std::sin(a) * s.radius;
            if (gen.waterDepth(px, pz) > 0.02f) ++badFoot;
            if (gen.biomes(px, pz).weight(vistaPlains) < 0.6f) ++badFoot;
        }
        // (d) within 25 m of a trail junction or a crest, and the bonus roll is real: exactly the
        // sites on a crest or a trail bend carry the full three-group recipe
        std::vector<Vec2> jn;
        gen.trailJunctionsNear(s.x, s.z, 25.f, jn);
        Vec2 at;
        if (!jn.empty() || gen.crestNear(s.x, s.z, 25.f, at)) ++biased;
        const int vcx = (int)std::floor(s.x / kVistaCellX), vcz = (int)std::floor(s.z / kVistaCellZ);
        const bool bonus = gen.crestAt(s.x, s.z) || gen.vistaCellBend(vcx, vcz, at);
        if (bonus != (mask == 7)) ++badBonus;
    }

    std::printf("worldtest vistas: %d sites in region, %d/%d crest/junction, walks", (int)region.size(), biased,
                (int)region.size());
    for (int c : encounters) std::printf(" %d", c);
    std::printf(" (radius crossings");
    for (int c : crossings) std::printf(" %d", c);
    double meanEnc = 0;
    for (int c : encounters) meanEnc += c;
    meanEnc /= encounters.empty() ? 1 : (double)encounters.size();
    std::printf(", mean %.2f", meanEnc);
    std::printf("); bad determinism %d near %d recipe %d radius %d pairs %d struct %d footprint %d bonus %d\n",
                badDeterminism, badNear, badRecipe, badRadius, badPair, badStruct, badFoot, badBonus);
    if (badDeterminism) return fail("vista a: deterministic");
    if (badNear) return fail("vista a: query footprint");
    if (badStruct) return fail("vista b: structure flatten ring");
    if (badFoot) return fail("vista b: footprint not dry open plains");
    // The plan's cadence promise is "an encounter every ~60-100 m", i.e. 4..7 sites per 400 m walk, so
    // it gates the average of the five walks. No point set holds every single walk inside 4..7 at that
    // density: the row pitch must stay above the 60 m band or one walk sweeps two rows and scores 8-12,
    // and a walk that runs straight down a row gap then scores 0-2. Swept over every heading and phase
    // of the tuned lattice, ~1% of walks fall outside 4..7 and ~0.1% outside 3..8, so 3..8 per walk
    // with a single allowance is what catches a site layer that is genuinely holed or clumped.
    int offWindow = 0;
    for (int c : encounters)
        if (c < 3 || c > 8) ++offWindow;
    if (offWindow > 1) return fail("c: more than one walk outside 3..8 sites per 400 m");
    if (encounters.empty() || !(meanEnc >= 4.0 && meanEnc <= 7.0))
        return fail("c: mean cadence outside 4..7 sites per 400 m");
    if (!region.empty() && biased * 4 < (int)region.size()) return fail("d: crest/junction bias");
    if (badBonus) return fail("d: crest/bend sites without the full recipe");
    if (badRecipe) return fail("e: recipe mask");
    if (badRadius) return fail("e: radius range");
    if (badPair) return fail("e: repeated recipe within 150 m");

    // ---------------------------------------------------------------------------------------------
    // Scatter budget and query purity (plan Task 3). The plains list gets rearranged, not added to: the
    // site and trail factors move instances onto the compositions, so the uniform counts come down and
    // the expected total per chunk has to stay where it was. Lushness bought with density is the
    // anti-goal - the budget is fill-rate.
    // ---------------------------------------------------------------------------------------------
    {
        double sum = 0, dressing = 0;
        for (const ScatterRule& r : biomes()[vistaPlains].scatter) {
            const double n = (double)r.density() * kChunk * kChunk;
            sum += n;
            // the solid-blade grass (grass_l) is 91% of the total and Task 3 does not touch it, so the
            // dressing subtotal is gated too: that is the number the thinning actually has to balance.
            if (r.family.compare(0, 6, "grass_") != 0) dressing += n;
        }
        std::printf("worldtest plains scatter: %.2f instances per chunk (pinned %.2f), dressing %.2f (pinned %.2f)\n",
                    sum, kPlainsScatterBaseline, dressing, kPlainsDressingBaseline);
        if (std::fabs(sum - kPlainsScatterBaseline) > 0.10 * kPlainsScatterBaseline)
            return fail("scatter budget: the plains list moved more than 10% off the pinned baseline");
        if (std::fabs(dressing - kPlainsDressingBaseline) > 0.10 * kPlainsDressingBaseline)
            return fail("scatter budget: the plains dressing moved more than 10% off the pinned baseline");
    }
    {
        // The queries a chunk build interleaves - sites here, road distance there, sites here again -
        // must return identical values in any order, and still do after the caches have evicted: a
        // cache holds what a fresh roll would produce, or it is a second source of truth.
        auto sameSites = [](const std::vector<VistaSite>& a, const std::vector<VistaSite>& b) {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i)
                if (a[i].id != b[i].id || a[i].x != b[i].x || a[i].z != b[i].z || a[i].radius != b[i].radius ||
                    a[i].recipe != b[i].recipe || a[i].seed != b[i].seed)
                    return false;
            return true;
        };
        auto sameEdges = [](const std::vector<TrailEdge>& a, const std::vector<TrailEdge>& b) {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i) {
                if (a[i].a != b[i].a || a[i].b != b[i].b || a[i].poly.size() != b[i].poly.size()) return false;
                for (size_t k = 0; k < a[i].poly.size(); ++k)
                    if (a[i].poly[k].x != b[i].poly[k].x || a[i].poly[k].y != b[i].poly[k].y) return false;
            }
            return true;
        };
        const Vec2 &p = walkMids.front(), &q = walkMids.back();
        std::vector<VistaSite> a1, a2, b1;
        gen.vistasNear(p.x, p.y, kChunk, a1);
        const float d1 = gen.trailDistance(p.x, p.y);
        gen.vistasNear(q.x, q.y, kChunk, b1);
        const float d2 = gen.trailDistance(q.x, q.y);
        gen.vistasNear(p.x, p.y, kChunk, a2);
        if (d1 != gen.trailDistance(p.x, p.y) || d2 != gen.trailDistance(q.x, q.y))
            return fail("purity: trailDistance depends on the query order");
        if (!sameSites(a1, a2)) return fail("purity: vistasNear depends on the query order");

        // Eviction: the caches clear at 8192 entries, so a sweep that rolls far more cells than that
        // has to leave the same answers behind it.
        const float sx = p.x - 128000.f;
        std::vector<VistaSite> before, after, scratch;
        std::vector<TrailEdge> eBefore, eAfter;
        gen.vistasNear(sx, p.y, kChunk, before);
        gen.trailsNear(sx, p.y, kChunk, eBefore);
        for (int i = 1; i <= 3000; ++i) {
            scratch.clear();
            gen.vistasNear(sx + (float)i * kChunk, p.y, kChunk, scratch);
        }
        gen.vistasNear(sx, p.y, kChunk, after);
        gen.trailsNear(sx, p.y, kChunk, eAfter);
        if (!sameSites(before, after)) return fail("purity: vistasNear changed across a cache eviction");
        if (!sameEdges(eBefore, eAfter)) return fail("purity: trailsNear changed across a cache eviction");
        std::printf("worldtest purity: order-stable, and stable across a %d-cell cache eviction\n", 3000 * 4);
    }

    // ---------------------------------------------------------------------------------------------
    // Query budget (plan Task 5): the chunk-scale queries a chunk build makes - trails, junctions and
    // sites over the chunk plus the margin their footprints reach - swept over 1000 chunk centres.
    // Cells cache per thread, so each cell is rolled about once per sweep: this is the cost a chunk
    // build pays, not a cache-hit replay. The cold pass repeats the sweep on untouched ground 4 km
    // away, where the trail and structure caches are empty too.
    // ---------------------------------------------------------------------------------------------
    {
        std::vector<TrailEdge> te;
        std::vector<Vec2> tj;
        std::vector<VistaSite> vs;
        auto sweep = [&](float ox, float oz) {
            const auto t = std::chrono::steady_clock::now();
            for (int i = 0; i < 1000; ++i) {
                const float qx = ox + (float)(i % 32 - 16) * kChunk;
                const float qz = oz + (float)(i / 32 - 16) * kChunk;
                te.clear();
                gen.trailsNear(qx, qz, kChunk, te);
                tj.clear();
                gen.trailJunctionsNear(qx, qz, kChunk, tj);
                vs.clear();
                gen.vistasNear(qx, qz, kChunk, vs);
            }
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() / 1000.0;
        };
        const double warm = sweep(spawn.x, spawn.z);
        const double cold = sweep(spawn.x + 4096.f, spawn.z + 4096.f);
        std::printf("worldquery ms: %.3f per chunk-scale query (cold ground %.3f)\n", warm, cold);
        if (!(warm < 1.0)) return fail("query budget: chunk-scale queries average 1 ms or more");
    }

    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("worldtest: seed %u, %d edges, %.0f m of trail, %d junctions, %.0f ms\n", seed, edges, length,
                junctions, ms);
    if (!edges) {
        // Nothing within 16 big cells of the spawn has a trail. That is a red flag, not a mountain
        // spawn: name the places the graph had to work with, and what turned the nearest node's own
        // candidates down (water, grade, a foreign yard), so the cause is on the record.
        std::vector<Structure> tn;
        gen.trailNodes(rcx, rcz, 2200.f, tn);
        std::printf("worldtest: %d trail-eligible places within 2200 m of (%.0f,%.0f):\n", (int)tn.size(), rcx, rcz);
        for (const Structure& s : tn)
            std::printf("  (%7.0f,%7.0f) %6.0f m  r=%3.0f  %s\n", s.x, s.z, distXZ(s.x, s.z, rcx, rcz), s.radius,
                        s.name.c_str());
        std::vector<Structure> places;
        gen.structuresNear(rcx, rcz, 2200.f, places);
        std::sort(tn.begin(), tn.end(), [&](const Structure& a, const Structure& b) {
            return distXZ(a.x, a.z, rcx, rcz) < distXZ(b.x, b.z, rcx, rcz);
        });
        for (size_t i = 0; i < tn.size() && i < 3; ++i) {
            const Structure& node = tn[i];
            for (const int64_t pid : *gen.pickedPartners(node.id)) {
                const Structure* t = nullptr;
                for (const Structure& s : places)
                    if (s.id == pid) t = &s;
                if (!t) continue;
                WorldGen::RawTrail raw;
                const char* why = "";
                const bool ok = gen.buildRawTrail(node, *t, raw, places, &why);
                std::printf("  %s -> %s: %s\n", node.name.c_str(), t->name.c_str(), ok ? "edge built" : why);
            }
        }
        return fail("no edges in the test region");
    }
    std::printf("WORLDTEST PASS\n");
    return 0;
}
#else
// Built out of everything but tools/headless (which defines ASH_WORLDTEST): the test drags in std::set,
// std::sort and the only std::map instantiations in the engine, and costs ~10 s of compile time per TU.
// Fail loudly rather than passing, so a headless build that lost the define cannot report PASS.
int worldSelftest(uint32_t) {
    std::printf("WORLDTEST unavailable: built without ASH_WORLDTEST\n");
    return 1;
}
#endif

}  // namespace ash
