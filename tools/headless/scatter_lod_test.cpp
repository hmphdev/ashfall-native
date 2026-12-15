// CPU-only integration test of the actual scatter selection and biome rules.
// From the repository root (the empty GL header is enough; these paths make no GL calls):
// mkdir -p /tmp/ashfall-test-include/GLES3 && touch /tmp/ashfall-test-include/GLES3/gl3.h
// g++ -std=c++17 -O2 -ffunction-sections -fdata-sections -I/tmp/ashfall-test-include tools/headless/scatter_lod_test.cpp app/src/main/cpp/engine/{assets,biome}.cpp -Wl,--gc-sections -o /tmp/scatter_lod_test
// /tmp/scatter_lod_test
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Expose only the engine's private test subjects after standard headers have been included.
#define private public
#include "../../app/src/main/cpp/engine/world.cpp"
#undef private

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::cerr << __func__ << ':' << __LINE__ << ": " << #expr << '\n'; \
        std::exit(EXIT_FAILURE); \
    } \
} while (false)

namespace ash {
// Minimal stand-ins for external dependencies: no assets or terrain are loaded. The terrain is a
// gentle linear slope so the sampled footprint deterministically affects the seating height.
Ground WorldGen::ground(float x, float) const {
    Ground g;
    g.h = 10.f + 0.1f * x;
    return g;
}

WorldGen::WorldGen(uint32_t seed) : seed_(seed) {}
BiomeMix WorldGen::biomes(float, float) const {
    BiomeMix mix;
    mix.n = 1;
    mix.id[0] = biomeIndex("plains");
    mix.w[0] = 1.f;
    return mix;
}
float WorldGen::trailDistance(float, float) const { return 1e9f; }
}  // namespace ash

namespace {
using namespace ash;

bool near(float a, float b) { return std::fabs(a - b) < 0.0001f; }

struct MeshDef {
    const char* name;
    unsigned char marker;
    float radius;
};

MeshPak makePak(std::initializer_list<MeshDef> defs) {
    MeshPak pak;
    for (const MeshDef& def : defs) {
        PakMesh m;
        m.name = def.name;
        m.lo = {-def.radius, 0.f, -def.radius};
        m.hi = {def.radius, 5.f, def.radius};
        Vertex v{};
        v.r = def.marker;
        v.layer = def.marker;
        m.verts.push_back(v);
        pak.index.emplace(m.name, static_cast<int>(pak.meshes.size()));
        pak.meshes.push_back(m);
    }
    return pak;
}

struct Result {
    bool placed;
    int marker;
    float y;
    float keepRadius;
    std::vector<CircleCollider> circles;
};

Result run(WorldGen& gen, const TexturePak& tex, const MeshPak& pak, const char* family,
           int detail, uint32_t pick, float farU) {
    World world;
    world.gen = &gen;
    world.detail = detail;
    world.lod = detail == World::CHUNK_FAR ? 1 : 0;
    BuildContext ctx{tex, pak, {}, Rng(123)};
    ScatterRule rule{family, 1, 0.f, 10.f};
    rule.sMin = rule.sMax = 1.f;
    rule.collide = 1.f;
    const ScatterFamily sf = world.scatterFamily(ctx, rule);
    CHECK(!sf.empty());
    Ground ground;
    ground.h = 10.f;
    const bool placed = world.placeScatterItem(ctx, rule, sf, 0.f, 0.f, ground, pick,
                                               0.f, 0.f, 0.f, 0.f, 0.f, farU);
    CHECK(world.opaque.verts.size() == (placed ? 1u : 0u));
    return {placed, placed ? world.opaque.verts[0].r : -1,
            placed ? world.opaque.verts[0].py : 0.f,
            world.scatterKeep_.empty() ? -1.f : world.scatterKeep_[0].r, world.circles};
}

void checkMatchedTrees(WorldGen& gen, const TexturePak& tex) {
    // Both far meshes exist but appear in reverse order: a farU-based pick gives the wrong variant.
    const MeshPak pak = makePak({
        {"af_oak_1", 11, 4.f}, {"af_oak_0", 10, 2.f},
        {"af_oak_mid_0", 20, 0.2f}, {"af_oak_mid_1", 21, 0.2f},
        {"af_oak_far_0", 30, 0.1f}, {"af_oak_far_1", 31, 0.1f},
        {"af_pine_0", 40, 3.f}, {"af_pine_mid_0", 41, 0.2f}, {"af_pine_far_0", 42, 0.1f}
    });
    for (uint32_t pick : {0u, 1u, 2u, 3u, UINT32_MAX}) {
        const bool oakOne = pick % 2 == 0;
        const float radius = oakOne ? 4.f : 2.f;
        const Result full = run(gen, tex, pak, "af_oak_", World::CHUNK_FULL, pick, 0.123f);
        const Result mid = run(gen, tex, pak, "af_oak_", World::CHUNK_MID, pick, 0.123f);
        CHECK(full.placed && mid.placed);
        CHECK(full.marker == (oakOne ? 11 : 10));
        CHECK(mid.marker == (oakOne ? 21 : 20));
        CHECK(near(full.y, 10.f - 0.07f * radius + 0.04f));
        CHECK(near(full.y, mid.y));
        CHECK(near(full.keepRadius, radius * 0.5f));
        CHECK(near(mid.keepRadius, full.keepRadius));
        CHECK(full.circles.size() == 1 && mid.circles.size() == 1);
        CHECK(near(full.circles[0].r, radius) && near(mid.circles[0].r, radius));
        for (float farU : {0.f, 0.001f, 0.123f, 0.999f}) {
            const Result far = run(gen, tex, pak, "af_oak_", World::CHUNK_FAR, pick, farU);
            CHECK(far.placed && far.marker == (oakOne ? 31 : 30));
            CHECK(near(far.y, full.y));
            CHECK(near(far.keepRadius, full.keepRadius));
            CHECK(far.circles.empty());  // existing far-chunk collider behavior
        }
    }
    for (int detail : {World::CHUNK_FULL, World::CHUNK_MID, World::CHUNK_FAR}) {
        const Result pine = run(gen, tex, pak, "af_pine_", detail, 99, 0.731f);
        CHECK(pine.placed);
        CHECK(pine.marker == (detail == World::CHUNK_FULL ? 40 : detail == World::CHUNK_MID ? 41 : 42));
        CHECK(near(pine.y, 10.f - 0.07f * 3.f + 0.04f));
        CHECK(near(pine.keepRadius, 1.5f));
    }
}

void checkFallbacks(WorldGen& gen, const TexturePak& tex) {
    // Variant 1 has no matching LOD, although variant 0 has both. Never cross over to variant 0.
    const MeshPak partial = makePak({{"af_oak_0", 10, 2.f}, {"af_oak_1", 11, 4.f},
                                     {"af_oak_mid_0", 20, 0.2f}, {"af_oak_far_0", 30, 0.1f}});
    for (int detail : {World::CHUNK_MID, World::CHUNK_FAR}) {
        const Result r = run(gen, tex, partial, "af_oak_", detail, 1, 0.f);
        CHECK(r.placed && r.marker == 11);
        CHECK(near(r.y, 10.f - 0.07f * 4.f + 0.04f));
        CHECK(near(r.keepRadius, 2.f));
    }
    // The suffix is copied as a numeric string, not interpreted as a vector index.
    const MeshPak multiDigit = makePak({{"af_oak_10", 12, 2.f}, {"af_oak_mid_10", 22, 0.2f},
                                       {"af_oak_far_10", 32, 0.1f}});
    CHECK(run(gen, tex, multiDigit, "af_oak_", World::CHUNK_MID, 0, 0.f).marker == 22);
    CHECK(run(gen, tex, multiDigit, "af_oak_", World::CHUNK_FAR, 0, 0.f).marker == 32);
    // Entire LOD family missing, including the sf.far.empty() path.
    const MeshPak noLods = makePak({{"af_pine_0", 40, 3.f}});
    for (int detail : {World::CHUNK_MID, World::CHUNK_FAR}) {
        const Result r = run(gen, tex, noLods, "af_pine_", detail, 10, 0.4f);
        CHECK(r.placed && r.marker == 40);
        CHECK(near(r.y, 10.f - 0.07f * 3.f + 0.04f));
        CHECK(near(r.keepRadius, 1.5f));
    }
}

void checkOtherFamilies(WorldGen& gen, const TexturePak& tex) {
    const MeshPak pak = makePak({
        {"fir_0", 10, 4.f}, {"fir_1", 11, 3.f}, {"fir_mid_0", 20, 0.2f},
        {"fir_far_0", 30, 1.f}, {"fir_far_1", 31, 2.f}, {"snowpine_0", 40, 2.f},
        {"af_oak_extra_0", 50, 3.f}, {"af_oak_extra_far_0", 51, 1.f}
    });
    const Result full = run(gen, tex, pak, "fir_", World::CHUNK_FULL, 0, 0.001f);
    const Result mid = run(gen, tex, pak, "fir_", World::CHUNK_MID, 0, 0.001f);
    CHECK(full.placed && full.marker == 10 && mid.placed && mid.marker == 20);
    CHECK(near(full.y, mid.y));
    // farU, not pick, selects fir_far_1; that far mesh still supplies the seating footprint.
    const Result far = run(gen, tex, pak, "fir_", World::CHUNK_FAR, 0, 0.001f);
    CHECK(far.placed && far.marker == 31);
    CHECK(near(far.y, 10.f - 0.07f * 2.f + 0.04f));
    CHECK(near(far.keepRadius, 1.f));
    CHECK(!near(far.y, full.y));
    CHECK(!run(gen, tex, pak, "snowpine_", World::CHUNK_FAR, 0, 0.f).placed);
    // Similar-looking family names must not receive the new fallback behavior.
    const Result extra = run(gen, tex, pak, "af_oak_extra_", World::CHUNK_FAR, 0, 0.f);
    CHECK(extra.placed && extra.marker == 51 && near(extra.keepRadius, 0.5f));
}

void checkGrovePreference(WorldGen& gen, const TexturePak& tex) {
    auto drawGrove = [&](const MeshPak& pak, int detail) {
        World world;
        world.gen = &gen;
        world.detail = detail;
        world.lod = detail == World::CHUNK_FAR ? 1 : 0;
        BuildContext ctx{tex, pak, {}, Rng(123)};
        VistaSite site;
        site.x = site.z = 32.f;
        site.radius = 16.f;
        site.recipe = 4u;  // green grove, no other composition groups
        site.seed = 456u;
        world.placeSiteCores(ctx, {site});
        CHECK(!world.opaque.verts.empty());
        for (const Vertex& vertex : world.opaque.verts)
            CHECK(vertex.layer == world.opaque.verts[0].layer);
        return world.opaque.verts[0].layer;
    };
    const MeshPak primary = makePak({{"af_oak_0", 10, 2.f}, {"af_oak_far_0", 30, 0.1f},
                                     {"oak_0", 60, 2.f}, {"oak_far_0", 61, 0.1f}});
    CHECK(drawGrove(primary, World::CHUNK_FULL) == 10);
    CHECK(drawGrove(primary, World::CHUNK_FAR) == 30);
    const MeshPak fallback = makePak({{"oak_0", 60, 2.f}, {"oak_far_0", 61, 0.1f}});
    CHECK(drawGrove(fallback, World::CHUNK_FULL) == 60);
    CHECK(drawGrove(fallback, World::CHUNK_FAR) == 61);
}

void checkBiomeRules() {
    const auto& all = biomes();
    auto check = [&](const char* id, size_t index, const char* family, int count) -> const ScatterRule& {
        const int i = biomeIndex(id);
        CHECK(i >= 0 && all[i].scatter.size() > index);
        const ScatterRule& r = all[i].scatter[index];
        CHECK(r.family == family && r.count == count);
        return r;
    };
    const ScatterRule& oak = check("plains", 0, "af_oak_", 66);
    check("plains", 1, "bush_", 34);
    const ScatterRule& pine = check("plains", 2, "af_pine_", 14);
    CHECK(oak.siteGroup == 3 && oak.siteAff == 2.f && oak.trailKeep == 3.5f);
    CHECK(pine.siteGroup == 3 && pine.siteAff == 2.f && pine.trailKeep == 3.5f);
    check("mountains", 0, "af_pine_", 70);
    check("mountains", 1, "fir_", 40);
    check("snowy_mountains", 0, "snowpine_", 90);
    check("forest", 0, "af_oak_", 22);
    check("forest", 1, "af_pine_", 70);
    check("forest", 2, "fir_", 30);
    const ScatterRule& forestWind = check("forest", 3, "af_oak_", 7);
    CHECK(forestWind.rMin == 16.f && forestWind.rMax == 56.f && forestWind.sMin == 0.82f &&
          forestWind.sMax == 1.2f && forestWind.collide == 0.58f && forestWind.keepOut == 3.f &&
          forestWind.clusterScale == 0.04f && forestWind.clusterBias == 0.5f);
    check("redwood", 0, "redwood_", 40);
    const ScatterRule& redwoodWind = check("redwood", 1, "af_oak_", 9);
    CHECK(redwoodWind.rMin == 18.f && redwoodWind.rMax == 68.f && redwoodWind.sMin == 0.88f &&
          redwoodWind.sMax == 1.25f && redwoodWind.collide == 0.62f && redwoodWind.keepOut == 3.f &&
          redwoodWind.clusterScale == 0.05f && redwoodWind.clusterBias == 0.5f);
    check("redwood", 2, "fir_", 20);
    check("cherry", 0, "cherry_", 32);
    check("cherry", 1, "af_oak_", 6);
    for (const Biome& biome : all)
        for (const ScatterRule& rule : biome.scatter)
            CHECK(rule.family != "mk_oak_" && rule.family != "pine_" && rule.family != "region_wind_oak_");
}
}  // namespace

int main() {
    ash::WorldGen gen(42);
    ash::TexturePak tex;
    checkMatchedTrees(gen, tex);
    checkFallbacks(gen, tex);
    checkOtherFamilies(gen, tex);
    checkGrovePreference(gen, tex);
    checkBiomeRules();
    std::cout << "scatter LOD and biome tests passed\n";
}
