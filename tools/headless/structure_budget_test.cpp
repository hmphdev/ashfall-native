// CPU only. From the repository root (bash, C++17; no GL context or GL libraries):
// b=build/structure_budget; e=app/src/main/cpp/engine; mkdir -p "$b/include/GLES3"; touch "$b/include/GLES3/gl3.h"
// c++ -O2 -std=c++17 -pthread -ffunction-sections -fdata-sections -I"$b/include" -iquote "$e" tools/headless/structure_budget_test.cpp "$e"/{world,worldgen,structures,biome,assets,mesh,nav,tail,cloth,soft}.cpp -Wl,--gc-sections -o "$b/test"
// "$b/test"
#include "structures.h"
#include "world.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace {
using namespace ash;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "%d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

template<class T> bool same(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() && (a.empty() || !std::memcmp(a.data(), b.data(), a.size() * sizeof(T)));
}
bool sameMesh(const MeshBuilder& a, const MeshBuilder& b) { return same(a.verts, b.verts) && same(a.idx, b.idx); }

void scopeContract() {
    GeoDetailScope mid(GEO_SIMPLE);
    auto bar = [] { return structureWindowBar(.92f, .06f, .08f); };
    CHECK(bar().idx.size() == 36);
    {
        StructureBudgetScope budget(true);
        auto g = bar();
        CHECK(g.idx.size() == 6 && g.p.size() == 4);
        for (const auto& p : g.p) CHECK(p.z == .04f);
        for (size_t k = 0; k < g.idx.size(); k += 3) {
            auto a = g.p[g.idx[k]], b = g.p[g.idx[k+1]], c = g.p[g.idx[k+2]];
            CHECK(cross(b-a, c-a).z > 0);
        }
        { StructureBudgetScope no(false); CHECK(bar().idx.size() == 36); }
        CHECK(bar().idx.size() == 6);
        std::thread worker([&] { GeoDetailScope otherMid(GEO_SIMPLE); CHECK(bar().idx.size() == 36); });
        worker.join();
    }
    CHECK(bar().idx.size() == 36);
}

// Match the normal piece-build primitive scope. No forest, rendering or alternate placement path.
void emit(World& w, const WorldGen& gen, BuildContext& c, const Structure& s, const Piece& p, int detail) {
    w.gen = &gen;
    w.cx = int(std::floor(p.x / kChunk)); w.cz = int(std::floor(p.z / kChunk));
    w.detail = detail; w.lod = detail == World::CHUNK_FAR;
    GeoDetailScope prim(detail == World::CHUNK_MID ? GEO_SIMPLE : GEO_FULL);
    w.buildPiece(c, p, s);
}

struct Count {
    int n = 0, tris = 0, stone = 0, beam = 0;
    void add(const World& w, const Layers& l) {
        ++n; tris += int(w.opaque.idx.size()/3);
        for (size_t k = 0; k < w.opaque.idx.size(); k += 3) {
            int layer = w.opaque.verts.at(w.opaque.idx[k]).layer;
            stone += layer == l.stone; beam += layer == l.beam;
        }
    }
};
using Pair = std::array<Count, 2>;
void report(const char* what, const Pair& p) {
    std::printf("%-24s %3d pieces: opaque %d -> %d; stone_wall %d -> %d; beam %d -> %d\n",
                what, p[0].n, p[0].tris, p[1].tris, p[0].stone, p[1].stone, p[0].beam, p[1].beam);
}

// Select the indexed corners on the shingle slice, not just the roof material or its vertex count.
std::vector<Vertex> roof(const MeshBuilder& m, int layer) {
    std::vector<Vertex> out;
    for (auto i : m.idx) if (m.verts.at(i).layer == layer) out.push_back(m.verts[i]);
    return out;
}

// Same published piece and same RNG on both sides; no shader/driver dependent measurements.
void compare(const WorldGen& gen, BuildContext& c, const Structure& s, const Piece& p, int detail,
             Pair& out, bool unchanged) {
    World old, now;
    auto ca = c, cb = c;
    emit(old, gen, ca, s, p, detail);
    { StructureBudgetScope budget(true); emit(now, gen, cb, s, p, detail); }
    CHECK(ca.rng.s == cb.rng.s && same(old.circles, now.circles) && same(old.boxes, now.boxes));
    CHECK(same(old.lights, now.lights) && same(old.halos, now.halos) && same(old.haloIdx, now.haloIdx));
    CHECK(same(old.pools, now.pools) && same(old.poolIdx, now.poolIdx) && same(old.smoke, now.smoke));
    CHECK(sameMesh(old.decals, now.decals) && sameMesh(old.characters, now.characters));
    CHECK(old.people.size() == now.people.size());
    if (p.type == Piece::PERSON) {
        CHECK(old.people.size() == 1 && !old.characters.idx.empty());
        const auto &a = old.people.front(), &b = now.people.front();
        CHECK(a.mesh == b.mesh && a.pos.x == b.pos.x && a.pos.y == b.pos.y && a.pos.z == b.pos.z && a.yaw == b.yaw);
    }
    if (unchanged) CHECK(sameMesh(old.opaque, now.opaque));
    CHECK(same(roof(old.opaque, c.L.shingles), roof(now.opaque, c.L.shingles)));
    out[0].add(old, c.L); out[1].add(now, c.L);
}

// Cold chunk bands; the live engine also has hysteresis and frustum culling. These are piece budgets,
// NOT the triangles submitted in a frame. A piece follows its owning chunk, not its anchor distance.
int coldDetail(const Piece& p, float x, float z) {
    const float x0 = std::floor(p.x / kChunk) * kChunk, z0 = std::floor(p.z / kChunk) * kChunk;
    const float dx = std::max({x0-x, 0.f, x-(x0+kChunk)}), dz = std::max({z0-z, 0.f, z-(z0+kChunk)});
    const float d = std::hypot(dx, dz);
    return d < 40.f ? World::CHUNK_FULL : d < 80.f ? World::CHUNK_MID : World::CHUNK_FAR;
}
}  // namespace

int main() {
    using namespace ash;
    scopeContract();
    AssetSource::setDirectory("app/src/main/assets"); TexturePak tex; MeshPak meshes;
    CHECK(tex.load("textures.pak") && tex.append("trail_textures.pak"));
    CHECK(meshes.load("meshes.pak", tex, true) && meshes.load("regions.pak", tex, true));
    BuildContext c{tex, meshes, {}, Rng(123)};
    auto layer = [&](const char* n) { int i = tex.find(n); CHECK(i >= 0); return i; };
    c.L.flat = layer("flat"); c.L.plaster = layer("plaster"); c.L.beam = layer("beam"); c.L.planks = layer("planks");
    c.L.stone = layer("stone_wall"); c.L.shingles = layer("shingles"); c.L.linen = layer("linen");
    c.L.ruin = layer("ruin_wall"); c.L.trail = layer("trail_packed");
    for (auto& l : tex.layers) c.L.cutout.push_back(l.cutout);

    WorldGen gen(12345);
    std::vector<Structure> sites; gen.structuresNear(-8106.f, -3412.f, 2.f, sites);
    auto city = std::find_if(sites.begin(), sites.end(), [](const Structure& s) { return s.kind == StructureKind::CITY; });
    CHECK(city != sites.end()); std::printf("%s at %.2f, %.2f\n", city->name.c_str(), city->x, city->z);
    std::vector<Piece> pieces; layoutStructure(*city, gen, pieces);
    Pair castle{}, walls{}, keep{}, midHouses{}, tallHouse{}, control{};
    bool street = false, prop = false, person = false;
    for (const auto& p : pieces) {
        // All this city's landmarks land in FAR chunks at the distance camera.
        if (p.landmark && (p.type == Piece::WALL || p.type == Piece::KEEP || p.type == Piece::GATE || p.type == Piece::TOWER)) {
            const int detail = coldDetail(p, -8056.48f, -3245.59f);
            CHECK(detail == World::CHUNK_FAR);
            compare(gen, c, *city, p, detail, castle, false);
            if (p.type == Piece::WALL) compare(gen, c, *city, p, detail, walls, false);
            if (p.type == Piece::KEEP) {
                compare(gen, c, *city, p, detail, keep, false);
                compare(gen, c, *city, p, World::CHUNK_FULL, control, true);
            }
        }
        if (p.type == Piece::HOUSE && p.style == 0 && coldDetail(p, -8056.48f, -3331.59f) == World::CHUNK_MID) {
            compare(gen, c, *city, p, World::CHUNK_MID, midHouses, false);
            if (p.c > 4.2f && !tallHouse[0].n) {
                compare(gen, c, *city, p, World::CHUNK_MID, tallHouse, false);
                compare(gen, c, *city, p, World::CHUNK_FULL, control, true);
            }
        }
        if ((p.type == Piece::STREET && !street) || (p.type == Piece::PERSON && !person) || (p.type == Piece::PROP && !prop)) {
            compare(gen, c, *city, p, World::CHUNK_MID, control, true);
            street |= p.type == Piece::STREET; prop |= p.type == Piece::PROP; person |= p.type == Piece::PERSON;
        }
    }
    report("FAR landmarks", castle); report("FAR wall runs (subset)", walls); report("FAR keep (subset)", keep);
    report("MID timber houses", midHouses); report("MID two-storey (subset)", tallHouse);
    CHECK(walls[0].n && walls[1].stone * 9 == walls[0].stone);
    CHECK(keep[0].n == 1 && keep[1].tris < keep[0].tris / 4 && keep[1].stone > 0);
    CHECK(castle[1].stone > 0 && castle[1].stone < castle[0].stone / 3);
    // At least four upper windows x six bars x ten saved triangles. Using the same helper for
    // buildHouse's ground-floor windows saves another three windows per house.
    CHECK(tallHouse[0].n == 1 && tallHouse[0].beam - tallHouse[1].beam >= 240);
    CHECK(midHouses[1].beam < midHouses[0].beam && prop && street && person);
    std::puts("PASS: triangle budgets, roofs, colliders, light/smoke emitters, control meshes and scope isolation");
}
