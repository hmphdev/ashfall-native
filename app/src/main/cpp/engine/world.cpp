#include "world.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <functional>
#include <array>
#include <mutex>
#include <unordered_map>

#include "build_util.h"
#include "fractal_tree.h"
#include "trail_study.h"
#include "platform.h"
#include "structures.h"

namespace ash {

namespace {
bool startsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }
bool isBeastMesh(const std::string& n) {
    for (const char* b : {"wolf", "deer", "boar", "rabbit", "crow", "horse"})
        if (n == b) return true;
    return false;
}
uint32_t hash4(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA6Bu;
    h ^= h >> 15;
    h = (h ^ (c * 0xC2B2AE35u)) * 0x27D4EB2Fu;
    h ^= h >> 13;
    h = (h ^ (d * 0x165667B1u)) * 0x9E3779B1u;
    return h ^ (h >> 16);
}
// 0..1 grass density from a rule's cluster noise: 0 in the glades, 1 in the meadows, soft in
// between. The near ring and the chunk scatter both call this, so their patches line up exactly
// and the 12 m handover stops reading as "no grass here, a wall of grass there".
static float clusterDensity(const ScatterRule& r, float x, float z) {
    if (r.clusterScale <= 0) return 1.f;
    const float cl = fbm(x * r.clusterScale + 11.f, z * r.clusterScale - 4.f);
    const float t = clampf((cl - r.clusterBias) / 0.22f, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

// Meadow palette shared by the plains turf and blades: lime by default, warmer around autumn
// groves. The warm field is the trees' own cluster noise, broken into patches by a finer noise.
// Jitter varies individual blades; the terrain passes 0.5 for a continuous colour field.
static Vec3 meadowHue(float x, float z, float jitter) {
    const float cl = fbm(x * 0.03f + 11.f, z * 0.03f - 4.f);
    float warm = clampf((cl - 0.47f) / 0.05f, 0.f, 1.f);
    warm = warm * warm * (3.f - 2.f * warm);
    // inside a grove the warm grass comes in patches with lime between them, not as one sheet
    float patch = clampf((fbm(x * 0.09f + 5.f, z * 0.09f + 77.f) - 0.40f) / 0.05f, 0.f, 1.f);
    warm *= patch * patch * (3.f - 2.f * patch);
    // greens: yellow-lime swathes and a few deeper patches
    const float gv = fbm(x * 0.08f - 9.f, z * 0.08f + 41.f);
    Vec3 green = lerp(Vec3{0.88f, 0.94f, 0.85f}, Vec3{1.14f, 1.0f, 1.1f}, clampf((gv - 0.3f) / 0.4f, 0.f, 1.f));
    if (warm <= 0.f) return green;
    // which autumn colour: gold -> orange -> red across a finer field
    const float k = clampf((fbm(x * 0.07f + 51.f, z * 0.07f + 23.f) - 0.15f) / 0.4f + (jitter - 0.5f) * 0.6f, 0.f, 1.f);
    const Vec3 gold{1.34f, 0.77f, 1.2f}, orange{1.37f, 0.52f, 0.75f}, red{1.22f, 0.27f, 0.7f};
    const Vec3 au = k < 0.5f ? lerp(gold, orange, k * 2.f) : lerp(orange, red, k * 2.f - 1.f);
    // a few green tufts stay mixed into the warm patches
    if (jitter < 0.15f) warm *= 0.3f;
    return lerp(green, au, warm);
}

// Most of a meadow is ankle-to-knee grass; chest-high waves only where the noise peaks. The tall
// swathes are what read as "Tsushima", but if every tuft is chest-high the field is a wall and you
// cannot see anything. Shared by the ring and the scatter so both draw the same swathes.
static float grassHeightScale(float x, float z) {
    const float f = fbm(x * 0.045f + 31.f, z * 0.045f + 17.f);
    const float t = clampf((f - 0.45f) / 0.25f, 0.f, 1.f);
    return 0.62f + 0.38f * (t * t * (3.f - 2.f * t));
}

// Low, spreading growth occupies patches among the taller tufts. Only the selected
// mesh changes: no second density grid, random draw, camera input or runtime shader work.
static bool lowWoodlandCover(float x, float z) {
    return valueNoise(x * .18 + 5.7, z * .18 - 21.3) < .60;
}

// The dirt trail is 3 m wide. Keep its tread open, then let small islands of
// cover come up through the feathered shoulder, even in an otherwise bare glade.
// Cache just the local segments once per scatter rule / ring, not a worldgen
// trailDistance lookup for every one of the thousands of candidate blades.
class WoodlandVerge {
    struct Seg { Vec2 a, delta; float invLength2, x0, x1, z0, z1; };
    std::vector<Seg> segs;
    static constexpr float reach = kTrailHalfWidth + 3.f;
public:
    void gather(const WorldGen& gen, float x, float z, float radius) {
        std::vector<TrailEdge> edges;
        gen.trailsNear(x, z, radius + reach, edges);
        for (const auto& edge : edges) for (size_t i = 1; i < edge.poly.size(); ++i) {
            Vec2 a = edge.poly[i-1], b = edge.poly[i], d{b.x-a.x, b.y-a.y};
            Seg s{a, d, 1.f / std::max(d.x*d.x + d.y*d.y, 1e-8f),
                  std::min(a.x,b.x)-reach, std::max(a.x,b.x)+reach,
                  std::min(a.y,b.y)-reach, std::max(a.y,b.y)+reach};
            if (x+radius >= s.x0 && x-radius <= s.x1 && z+radius >= s.z0 && z-radius <= s.z1) segs.push_back(s);
        }
    }
    float density(float patch, float x, float z) const {
        float best = reach*reach;
        for (const auto& s : segs) {
            if (x < s.x0 || x > s.x1 || z < s.z0 || z > s.z1) continue;
            float dx = x-s.a.x, dz = z-s.a.y;
            float t = clampf((dx*s.delta.x + dz*s.delta.y)*s.invLength2, 0.f, 1.f);
            dx -= t*s.delta.x; dz -= t*s.delta.y;
            best = std::min(best, dx*dx + dz*dz);
        }
        if (best >= reach*reach) return patch;
        const float d = std::sqrt(best);
        const float fringe = .34f * (1.f - smoothstep(kTrailHalfWidth+.8f, reach, d));
        return smoothstep(kTrailHalfWidth, kTrailHalfWidth+.85f, d) * std::max(patch, fringe);
    }
};

// Small colonies return on both sides of the trail without sowing its tread or
// spending the cost of a uniformly dense field. Apply BEFORE the verge mask.
static float coverPatch(float density, float bed, float x, float z) {
    if (bed <= 0.f) return density;
    const float island = float(valueNoise(x*.34+13.,z*.34-6.));
    return std::max(density, bed * lerpf(.19f,.66f,smoothstep(.23f,.72f,island)));
}

// Both grass draws use the same proportions. The forest's broad, low silhouettes
// sit against the litter; in snow it is mostly the dry tips that stand clear.
static float winterCover(const Ground& g) {
    float w = 0.f;
    for (int i = 0; i < g.mix.n; ++i) {
        const Biome& b = biomes()[g.mix.id[i]];
        if (b.snow) w += g.mix.w[i];
        else if (b.cap == "snow") w += g.mix.w[i] * smoothstep(b.capLine-2.f, b.capLine+3.f, g.h);
    }
    return clampf(w, 0.f, 1.f);
}
static Vec3 understoryShape(bool woodlandGrass, bool woodlandFern, float winter, Vec3& tint) {
    tint = tint * lerp(Vec3{1,1,1}, Vec3{1.10f,.76f,.83f}, winter);
    const float spread = woodlandGrass ? 1.28f : woodlandFern ? 1.16f : 1.f;
    const float height = woodlandGrass ? .75f : woodlandFern ? .62f : 1.f;
    return {spread, height * (1.f-.48f*winter), spread};
}

// The rules that make the skyline: placed identically in near and far chunks (far ones use *_far_ meshes).
template <typename T, size_t N>
constexpr size_t countOf(const T (&)[N]) { return N; }
bool isSmall(const std::string& f) {
    for (const char* p : {"grass_", "snowgrass_", "fern_", "tallgrass_", "reed_", "beachgrass_", "monstera_", "giantfern_",
                          "flower", "clover_",   // MegaKit flower/clover patches: grass-batch cutout clumps
                          "card_",               // image-generated card art (build_cards.py): reeds, ferns
                          "mkfern_", "mkplant_", "mushroom_", "mkgrass"})  // MegaKit undergrowth
        if (startsWith(f, p)) return true;
    return false;
}
bool isClutter(const std::string& f) {
    return startsWith(f, "bush_") || startsWith(f, "scrub_") || startsWith(f, "sage_") || startsWith(f, "rock_set_") || startsWith(f, "rock_moss_") ||
           startsWith(f, "pebble_") || startsWith(f, "mkbush") ||
           f == "log" || f == "stump" || f == "branches";
}
}  // namespace

float World::gridHeight(int ix, int iz) const {
    uint32_t h = (uint32_t)ix * 73856093u ^ (uint32_t)iz * 19349663u;
    HC& e = hcache_[(h ^ (h >> 15)) & (hcache_.size() - 1)];
    if (e.ix != ix || e.iz != iz) {
        e.ix = ix;
        e.iz = iz;
        e.h = gen->height(float(ix) * kNearTerrainStep, float(iz) * kNearTerrainStep);
    }
    return e.h;
}

float World::cachedHeight(float x, float z) const {
    return sampleNearTerrain(x, z, [this](int i, int j) { return gridHeight(i, j); });
}

const Biome* World::biomeAt(float x, float z) const { return &biomes()[gen->biomes(x, z).top()]; }

void World::addSegment(float x1, float z1, float x2, float z2, float r) {
    float len = std::hypot(x2 - x1, z2 - z1);
    int n = std::max(1, (int)std::ceil(len / (r * 1.2f)));
    for (int i = 0; i <= n; ++i) {
        float t = (float)i / n;
        addCircle(lerpf(x1, x2, t), lerpf(z1, z2, t), r);
    }
}

float World::shoreDistance(float x, float z, float* level) const {
    if (level) *level = kSeaLevel;
    const float h = height(x, z);
    if (h < kSeaLevel) return -std::min(8.f, (kSeaLevel - h) * 3.f);
    static const float radii[] = {1.5f, 4.f, 8.f, 14.f, 22.f};
    for (float r : radii)
        for (int k = 0; k < 6; ++k) {
            float a = k * (PI / 3) + r;
            if (height(x + std::cos(a) * r, z + std::sin(a) * r) < kSeaLevel) return r - 0.7f;
        }
    return 26.f;
}

float World::streetDistance(float x, float z) const {
    float best = 1e9f;
    for (const auto& s : streets_) {
        const Vec3 &a = s.first, &b = s.second;
        float dx = b.x - a.x, dz = b.z - a.z;
        float t = clampf(((x - a.x) * dx + (z - a.z) * dz) / std::max(dx * dx + dz * dz, 1e-6f), 0.f, 1.f);
        best = std::min(best, std::hypot(x - (a.x + dx * t), z - (a.z + dz * t)) - a.y);  // a.y carries the half width
    }
    return best;
}

void World::addHalo(Vec3 p, Vec3 color, float size, float intensity, int flicker) {
    uint16_t base = (uint16_t)halos.size();
    const float cs[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    for (auto& c : cs) {
        GlowVertex v{};
        v.x = p.x; v.y = p.y; v.z = p.z;
        v.cx = c[0]; v.cy = c[1];
        v.size = size;
        v.r = (uint8_t)(color.x * 255); v.g = (uint8_t)(color.y * 255); v.b = (uint8_t)(color.z * 255);
        v.a = (uint8_t)(clampf(intensity, 0, 1) * 255);
        v.flicker = (uint8_t)flicker;
        halos.push_back(v);
    }
    for (int i : {0, 1, 2, 0, 2, 3}) haloIdx.push_back(base + i);
}

void World::addPool(const Mat4& xf, float sx, float sz, Vec3 color, float intensity, int flicker) {
    const int N = 6;
    uint16_t base = (uint16_t)pools.size();
    for (int j = 0; j <= N; ++j)
        for (int i = 0; i <= N; ++i) {
            float cx = -1 + 2.f * i / N, cz = -1 + 2.f * j / N;
            Vec3 p = xf.point({cx * sx, 0, cz * sz});
            p.y = height(p.x, p.z) + 0.05f;
            GlowVertex v{};
            v.x = p.x; v.y = p.y; v.z = p.z;
            v.cx = cx; v.cy = cz; v.size = 0;
            v.r = (uint8_t)(color.x * 255); v.g = (uint8_t)(color.y * 255); v.b = (uint8_t)(color.z * 255);
            v.a = (uint8_t)(clampf(intensity, 0, 1) * 255);
            v.flicker = (uint8_t)flicker;
            pools.push_back(v);
        }
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            uint16_t a = base + j * (N + 1) + i, b = a + 1, c = a + N + 2, d = a + N + 1;
            for (uint16_t k : {a, b, c, a, c, d}) poolIdx.push_back(k);
        }
}

void World::place(const PakMesh& m, const Mat4& xf, const Layers& L, Vec3 tint, float wind) {
    if (!m.cutout) { appendMesh(*opaqueTarget_, m, xf, tint, wind); return; }
    // split per triangle: bark and rocks stay opaque (culled, early-Z), cards go to the cutout batch;
    // vertices stay shared within each part
    PakMesh o, f;
    std::vector<int> mapO(m.verts.size(), -1), mapF(m.verts.size(), -1);
    for (size_t i = 0; i + 2 < m.idx.size(); i += 3) {
        bool cut = L.cutout[m.verts[m.idx[i]].layer];
        PakMesh& dst = cut ? f : o;
        std::vector<int>& map = cut ? mapF : mapO;
        for (int k = 0; k < 3; ++k) {
            uint32_t vi = m.idx[i + k];
            if (map[vi] < 0) {
                map[vi] = (int)dst.verts.size();
                dst.verts.push_back(m.verts[vi]);
            }
            dst.idx.push_back((uint32_t)map[vi]);
        }
    }
    if (!o.idx.empty()) appendMesh(*opaqueTarget_, o, xf, tint, wind);
    if (!f.idx.empty()) appendMesh(*cutoutTarget_, f, xf, tint, wind);
}

bool World::place(BuildContext& c, const char* name, float x, float z, float rotY, float scale, float collide,
                  float lift) {
    const PakMesh* m = c.meshes.find(name);
    if (!m) { ASH_LOGE("mesh %s missing from pack", name); return false; }
    place(*m, Mat4::translation({x, height(x, z) + lift, z}) * Mat4::rotY(rotY) * Mat4::scale({scale, scale, scale}),
          c.L);
    if (collide > 0) addCircle(x, z, footprint(*m) * scale * collide);
    return true;
}

bool World::blocked(float x, float z, float pad) const {
    for (const auto& b : boxes)
        if (x > b.minX - pad && x < b.maxX + pad && z > b.minZ - pad && z < b.maxZ + pad) return true;
    for (const auto& c : circles)
        if (std::hypot(x - c.x, z - c.z) < c.r + pad) return true;
    return false;
}

// ---------------------------------------------------------------- village pieces

void World::buildHouse(BuildContext& c, float x, float z, float rot, bool lit, bool chimney, float w, float d,
                       float h, float roofH, uint32_t plasterTint, uint32_t roofTint, int style) {
    const char* model = style == 4 ? "region_inn" : style == 5 ? "region_marsh_house" :
                        style == 6 ? "region_reed_house" : nullptr;
    if (model) {
        if (const PakMesh* m = c.meshes.find(model)) {
            const float modelW = style == 4 ? 6.38f : style == 5 ? 4.98f : 5.33f;
            const float modelD = style == 4 ? 6.12f : style == 5 ? 6.78f : 5.30f;
            const float modelH = style == 4 ? 7.40f : style == 5 ? 5.78f : 4.82f;
            const float scale = std::min({w / modelW, d / modelD, std::max(h + roofH, 4.3f) / modelH});
            const Mat4 G = Mat4::translation({x, height(x, z), z}) * Mat4::rotY(rot) * Mat4::scale({scale, scale, scale});
            place(*m, G, c.L);
            const bool swap = std::fabs(std::sin(rot)) > 0.5f;
            addBox(x, z, (swap ? d : w) / 2 + 0.2f, (swap ? w : d) / 2 + 0.2f);
            if (lit) {
                addHalo(G.point({0, 2.1f, style == 5 ? 2.1f : style == 6 ? 2.1f : 2.75f}),
                        {1.0f, 0.65f, 0.32f}, 1.2f, 0.4f, 0);
                addPool(G * Mat4::translation({0, 0, style == 5 ? 2.5f : style == 6 ? 2.25f : 3.0f}),
                        0.9f, 0.9f, {1.0f, 0.62f, 0.3f}, 0.14f, 0);
            }
            return;
        }
    }
    const Layers& L = c.L;
    const Material plaster = mat(L.plaster, plasterTint), beam = mat(L.beam, 0x9c8a78), door = mat(L.planks, 0xd8c8b4),
                   roof = mat(L.shingles, roofTint), stone = mat(L.stone), metal = mat(L.flat, 0x2a2a2a, 0.45f, 0.85f);
    const Material winLit = mat(L.flat, 0xffb466, 0.3f, 0, 1.15f, 0.f), winDark = mat(L.flat, 0x171b1e, 0.18f, 0.25f, 0.f, 0.f);
    Mat4 G = Mat4::translation({x, height(x, z), z}) * Mat4::rotY(rot);
    const float y0 = 0.42f;

    Geo plinth = geoRoundedBox(w + 0.22f, 0.62f, d + 0.22f, 0.04f);
    opaque.add(planarUV(plinth, 1.4f), G * Mat4::translation({0, 0.11f, 0}), stone);

    Geo walls = geoRoundedBox(w, h, d, 0.07f, 3);
    walls.col.resize(walls.p.size());
    for (size_t i = 0; i < walls.p.size(); ++i) {
        float yy = walls.p[i].y + h / 2;
        float ao = lerpf(0.62f, 1.f, smoothstep(0.f, 1.1f, yy)) * lerpf(1.f, 0.78f, smoothstep(h - 0.5f, h, yy));
        walls.col[i] = {ao, ao, ao};
    }
    opaque.add(planarUV(walls, 1.5f), G * Mat4::translation({0, y0 + h / 2, 0}), plaster);

    auto beamAt = [&](Vec3 a, Vec3 b, float t) {
        Vec3 dd = b - a;
        Geo g = geoBox(t, length(dd), t);
        opaque.add(planarUV(g, 1.4f, true), G * Mat4::translation((a + b) * 0.5f) * Mat4::alignY(dd), beam);
    };
    // timber frame on every wall, not just the front
    for (int side = 0; side < 4; ++side) {
        Mat4 S = Mat4::rotY(side * PI / 2);
        float half = (side % 2 == 0) ? d / 2 : w / 2, span = (side % 2 == 0) ? w : d;
        auto P = [&](float a, float y) { return S.point({a, y, half + 0.015f}); };
        int posts = std::max(2, (int)std::round(span / 1.5f));
        for (int i = 1; i < posts; ++i) {
            float a = -span / 2 + span * i / posts;
            if (side == 0 && std::fabs(a) < 0.7f) continue;  // the door
            beamAt(P(a, y0 + 0.08f), P(a, y0 + h - 0.08f), 0.11f);
        }
        for (float by : {y0 + 0.95f, y0 + h - 0.28f}) beamAt(P(-span / 2 + 0.12f, by), P(span / 2 - 0.12f, by), 0.1f);
        beamAt(P(-span / 2 + 0.25f, y0 + 0.5f), P(-span / 2 + 1.1f, y0 + h - 0.55f), 0.09f);
        beamAt(P(span / 2 - 0.25f, y0 + 0.5f), P(span / 2 - 1.1f, y0 + h - 0.55f), 0.09f);
    }
    for (float sx : {-1.f, 1.f})
        for (float sz : {-1.f, 1.f})
            beamAt({sx * (w / 2 + 0.01f), y0, sz * (d / 2 + 0.01f)}, {sx * (w / 2 + 0.01f), y0 + h, sz * (d / 2 + 0.01f)},
                   0.15f);

    Geo gable = gablePrism(w - 0.02f, d - 0.02f, roofH - 0.04f);
    opaque.add(planarUV(gable, 1.5f), G * Mat4::translation({0, y0 + h, 0}), plaster);
    const float over = 0.45f, half = d / 2, slope = roofH / half;
    for (float s : {-1.f, 1.f}) {
        Vec3 eave{0, y0 + h - over * slope, s * (half + over)};
        Vec3 ridge{0, y0 + h + roofH, 0};
        Vec3 dir = ridge - eave;
        float L2 = length(dir) + 0.08f;
        dir = normalize(dir);
        Vec3 nrm = normalize({0, std::fabs(dir.z), s * std::fabs(dir.y)});
        float ang = std::atan2(-dir.y, dir.z);
        Vec3 center = (eave + ridge) * 0.5f + nrm * 0.08f;
        Geo slab = geoRoundedBox(w + 0.7f, 0.16f, L2, 0.04f, 1);
        // shingle rows run along the eave: v across the slope
        for (size_t i = 0; i < slab.p.size(); ++i) slab.uv[i] = {slab.p[i].x / 2.0f, (s > 0 ? -slab.p[i].z : slab.p[i].z) / 2.0f};
        opaque.add(slab, G * Mat4::translation(center) * Mat4::rotX(ang), roof);
        for (float ex : {-1.f, 1.f})
            beamAt(eave + Vec3{ex * (w / 2 + 0.36f), -0.04f, 0}, ridge + Vec3{ex * (w / 2 + 0.36f), -0.04f, 0}, 0.1f);
    }
    {
        Geo cap = geoCylinder(0.11f, 0.11f, w + 0.8f, 8);
        opaque.add(planarUV(cap, 1.4f), G * Mat4::translation({0, y0 + h + roofH + 0.07f, 0}) * Mat4::rotZ(PI / 2), beam);
    }

    Geo doorG = geoRoundedBox(0.98f, 1.92f, 0.1f, 0.02f);
    for (size_t i = 0; i < doorG.p.size(); ++i) doorG.uv[i] = {doorG.p[i].x / 1.0f, -doorG.p[i].y / 2.0f};
    opaque.add(doorG, G * Mat4::translation({0, y0 + 0.96f, d / 2 + 0.06f}), door);
    Geo lintel = geoRoundedBox(1.22f, 0.14f, 0.18f, 0.02f);
    opaque.add(planarUV(lintel, 1.4f), G * Mat4::translation({0, y0 + 1.99f, d / 2 + 0.09f}), beam);
    Geo step = geoRoundedBox(1.5f, 0.3f, 0.7f, 0.04f);
    opaque.add(planarUV(step, 1.4f), G * Mat4::translation({0, 0.05f, d / 2 + 0.42f}), stone);
    opaque.add(geoSphere(0.045f, 8, 6), G * Mat4::translation({-0.33f, y0 + 1.0f, d / 2 + 0.14f}), metal);

    for (int side = 0; side < 2; ++side) {
        Mat4 S = Mat4::rotY(side * PI);
        float faceZ = d / 2;
        for (float wx : {-w / 2 + 1.05f, w / 2 - 1.05f}) {
            if (side == 1 && wx > 0) continue;
            const float wy = y0 + 1.72f;
            auto at = [&](Vec3 p) { return G * S * Mat4::translation(p); };
            // Glass front sits 3 cm proud of the timber front (wall face + 0.06): a brace or post
            // crossing the pane must stay behind it, never coplanar with it (z-fighting).
            opaque.add(geoRoundedBox(0.88f, 0.92f, 0.09f, 0.02f), at({wx, wy, faceZ + 0.045f}), lit ? winLit : winDark);
            const float bars[6][4] = {{wx, wy + 0.5f, 1.04f, 0.09f}, {wx, wy - 0.5f, 1.04f, 0.09f},
                                      {wx - 0.5f, wy, 0.09f, 1.04f}, {wx + 0.5f, wy, 0.09f, 1.04f},
                                      {wx, wy, 0.06f, 0.92f},        {wx, wy, 0.92f, 0.06f}};
            for (auto& b : bars) {
                // vertical bars are 1 cm thinner so overlapping front faces are never coplanar (z-fighting)
                Geo bar = structureWindowBar(b[2], b[3], b[3] > b[2] ? 0.07f : 0.08f);
                opaque.add(planarUV(bar, 1.4f), at({b[0], b[1], faceZ + 0.1f}), beam);
            }
            Geo sill = geoRoundedBox(1.16f, 0.08f, 0.22f, 0.02f);
            opaque.add(planarUV(sill, 1.4f), at({wx, wy - 0.57f, faceZ + 0.1f}), stone);
            // shutters
            for (float sx : {-1.f, 1.f}) {
                Geo sh = geoRoundedBox(0.46f, 0.98f, 0.05f, 0.015f);
                for (size_t i = 0; i < sh.p.size(); ++i) sh.uv[i] = {sh.p[i].x, -sh.p[i].y};
                opaque.add(sh, at({wx + sx * 0.76f, wy, faceZ + 0.06f}) * Mat4::rotY(sx * 0.25f), door);
            }
            if (lit && side == 0) {
                addHalo(G.point({wx, wy, d / 2 + 0.25f}), {1.0f, 0.62f, 0.3f}, 0.95f, 0.38f, 0);
                addPool(G * Mat4::translation({wx, 0, d / 2 + 1.1f}), 0.85f, 0.9f, {1.0f, 0.58f, 0.26f}, 0.16f, 0);
            }
        }
    }

    if (chimney) {
        Vec3 cp{w / 2 - 0.85f, y0 + h + roofH * 0.62f, d / 4};
        Geo ch = geoRoundedBox(0.56f, 1.7f, 0.56f, 0.03f);
        opaque.add(planarUV(ch, 1.4f), G * Mat4::translation(cp), stone);
        Geo top = geoRoundedBox(0.68f, 0.12f, 0.68f, 0.02f);
        opaque.add(planarUV(top, 1.4f), G * Mat4::translation(cp + Vec3{0, 0.88f, 0}), stone);
        smoke.push_back({G.point(cp + Vec3{0, 1.0f, 0}), 0.85f});
    }

    bool swap = std::fabs(std::sin(rot)) > 0.5f;
    float hx = (swap ? d : w) / 2 + 0.18f, hz = (swap ? w : d) / 2 + 0.18f;
    addBox(x, z, hx, hz);
}

void World::buildFence(BuildContext& c, float x1, float z1, float x2, float z2) {
    const Material wood = mat(c.L.beam, 0x8a7a68);
    Vec3 a{x1, 0, z1}, b{x2, 0, z2};
    float len = length(b - a);
    int count = std::max(2, (int)std::lround(len / 1.7f));
    Vec3 dir = normalize(b - a);
    for (int i = 0; i <= count; ++i) {
        Vec3 p = a + dir * (len * i / count);
        Geo post = geoCylinder(0.07f, 0.09f, 1.2f, 6);
        opaque.add(planarUV(post, 1.2f, true), Mat4::translation({p.x, height(p.x, p.z) + 0.55f, p.z}) *
                   Mat4::rotY(c.rand(0, 3)) * Mat4::rotZ(c.rand(-0.04f, 0.04f)), wood);
    }
    for (float y : {0.48f, 0.92f}) {
        Vec3 pa{x1, height(x1, z1) + y, z1}, pb{x2, height(x2, z2) + y, z2};
        Geo rail = geoBox(0.07f, length(pb - pa), 0.09f);
        opaque.add(planarUV(rail, 1.2f, true), Mat4::translation((pa + pb) * 0.5f) * Mat4::alignY(pb - pa), wood);
    }
    addBox((x1 + x2) / 2, (z1 + z2) / 2, std::fabs(x2 - x1) / 2 + 0.12f, std::fabs(z2 - z1) / 2 + 0.12f);
}

void World::makeFire(BuildContext& c, Vec3 pos, float scale) {
    pos.y = height(pos.x, pos.z);
    Mat4 G = Mat4::translation(pos);
    if (const PakMesh* pit = c.meshes.find("fire_pit"))
        place(*pit, G * Mat4::rotY(c.rand(0, 6.28f)) * Mat4::scale({scale, scale, scale}), c.L);
    // scorched bed and logs (the flames themselves are drawn by the renderer at the nearest fires)
    Geo ash = geoDisc(0.62f * scale, 18);
    opaque.add(planarUV(ash, 1.2f), G * Mat4::translation({0, 0.04f, 0}), mat(c.L.path, 0x1d1a17, 1.f, 0.f, 0.f, 0.f));
    Material logM = mat(c.L.barkOak, 0x5a4a3c);
    for (int i = 0; i < 3; ++i) {
        Geo lg = geoCylinder(0.08f, 0.1f, 0.9f, 7);
        opaque.add(planarUV(lg, 0.8f, true), G * Mat4::translation({0, 0.16f, 0}) * Mat4::rotY((i / 3.f) * PI + 0.3f) *
                   Mat4::rotZ(PI / 2 - 0.25f), logM);
    }
    lights.push_back({pos + Vec3{0, 0.9f, 0}, {1.0f, 0.54f, 0.24f}, 7.f, 1.f, 1});
    addHalo(pos + Vec3{0, 0.7f, 0}, {1.0f, 0.55f, 0.22f}, 2.1f, 0.5f, 1);
    addHalo(pos + Vec3{0, 0.45f, 0}, {1.0f, 0.75f, 0.4f}, 0.8f, 0.55f, 1);
    addPool(G, 3.6f, 3.6f, {1.0f, 0.5f, 0.2f}, 0.22f, 1);
    smoke.push_back({pos + Vec3{0, 0.9f, 0}, 0.6f});
    fires.push_back({pos, scale});
    addCircle(pos.x, pos.z, 0.85f * scale);
}

void buildFireFx(int flatLayer, MeshBuilder& ember, MeshBuilder flames[3]) {
    ember.add(geoIcosphere(0.26f, 1), Mat4::identity(), mat(flatLayer, 0xff7a2a, 1, 0, -1));
    const uint32_t flameColors[3] = {0xffcf6b, 0xff8a2a, 0xff5a1a};
    for (int i = 0; i < 3; ++i) {
        float h = 0.65f + i * 0.2f;
        Geo cone = geoCylinder(0.f, 0.26f - i * 0.06f, h, 6, true, 3);
        cone.col.resize(cone.p.size());
        for (size_t k = 0; k < cone.p.size(); ++k) {
            float t = clampf(cone.p[k].y / h + 0.5f, 0.f, 1.f);
            float b = lerpf(1.f, 0.45f, t);
            cone.col[k] = {b, b * lerpf(1.f, 0.8f, t), b * lerpf(1.f, 0.6f, t)};
        }
        flames[i].add(cone, Mat4::identity(), mat(flatLayer, flameColors[i], 1, 0, -1));
    }
}

void World::makeLantern(BuildContext& c, float x, float z) {
    const Material iron = mat(c.L.flat, 0x1c1a18, 0.55f, 0.8f);
    Mat4 G = Mat4::translation({x, height(x, z), z});
    opaque.add(geoCylinder(0.04f, 0.06f, 2.5f, 8), G * Mat4::translation({0, 1.25f, 0}), iron);
    opaque.add(geoCylinder(0.1f, 0.12f, 0.14f, 8), G * Mat4::translation({0, 0.07f, 0}), iron);
    opaque.add(geoCylinder(0.025f, 0.025f, 0.55f, 6), G * Mat4::translation({0.24f, 2.42f, 0}) * Mat4::rotZ(PI / 2), iron);
    opaque.add(geoTorus(0.05f, 0.01f, 5, 12), G * Mat4::translation({0.46f, 2.38f, 0}), iron);
    Mat4 C = G * Mat4::translation({0.46f, 2.32f, 0});
    Vec3 lp = C.point({0, -0.36f, 0});
    if (const PakMesh* lm = c.meshes.find("lantern")) {
        // the model hangs from its top: 0.54 m tall at scale 1
        place(*lm, C * Mat4::translation({0, -0.62f, 0}) * Mat4::scale({1.15f, 1.15f, 1.15f}), c.L);
        lp = C.point({0, -0.36f, 0});
    }
    lights.push_back({lp, {1.0f, 0.7f, 0.42f}, 9.f, 1.f, 2});
    addHalo(lp, {1.0f, 0.7f, 0.38f}, 1.2f, 0.6f, 2);
    addPool(Mat4::translation({x + 0.46f, 0, z}), 2.6f, 2.6f, {1.0f, 0.66f, 0.34f}, 0.16f, 2);
    addCircle(x, z, 0.22f);
}

void World::makeWoodpile(BuildContext& c, float x, float z, float rot) {
    Mat4 G = Mat4::translation({x, height(x, z), z}) * Mat4::rotY(rot);
    const Material bark = mat(c.L.barkPine, 0xd0c4b8), end = mat(c.L.planks, 0xc9a77e);
    for (int layer = 0; layer < 4; ++layer) {
        int n = 5 - layer;
        for (int i = 0; i < n; ++i) {
            float px = (i - (n - 1) * 0.5f) * 0.25f + c.rand(-0.02f, 0.02f);
            float py = 0.12f + layer * 0.21f;
            float r = 0.11f + c.rand(-0.012f, 0.012f);
            float len = 1.1f + c.rand(-0.06f, 0.06f);
            Mat4 T = G * Mat4::translation({px, py, c.rand(-0.05f, 0.05f)}) * Mat4::rotX(PI / 2);
            Geo side = geoCylinder(r, r, len, 9, true);
            opaque.add(planarUV(side, 0.9f, true), T, bark);
            for (float s : {-1.f, 1.f}) {
                Geo cap = geoDisc(r, 9);
                opaque.add(cap, T * Mat4::translation({0, s * len / 2, 0}) * Mat4::rotX(s > 0 ? 0 : PI), end);
            }
        }
    }
    addBox(x, z, 0.7f, 0.65f);
}

void World::makeRuinWall(BuildContext& c, Vec3 a, Vec3 b, float h, float thick, float seed) {
    const Material stone = mat(c.L.ruin, 0xffffff);
    Vec3 d = b - a;
    float len = length(d);
    Vec3 dir = normalize(d);
    float yaw = std::atan2(dir.x, dir.z);
    int blocks = std::max(2, (int)(len / 0.9f));
    for (int i = 0; i < blocks; ++i) {
        float t0 = (float)i / blocks, t1 = (float)(i + 1) / blocks;
        float n = fbm(seed + i * 0.37f, seed * 1.3f);
        float hh = h * clampf(0.15f + 1.2f * n * n + c.rand(-0.1f, 0.1f), 0.1f, 1.f);
        Vec3 p = a + d * ((t0 + t1) / 2);
        Geo g = geoRoundedBox(thick, hh, len / blocks + 0.02f, 0.05f, 1);
        g.col.assign(g.p.size(), Vec3{1, 1, 1});
        for (size_t k = 0; k < g.p.size(); ++k) g.col[k] = Vec3{1, 1, 1} * lerpf(0.6f, 1.f, smoothstep(-hh / 2, 0.6f - hh / 2, g.p[k].y));
        opaque.add(planarUV(g, 1.8f), Mat4::translation({p.x, height(p.x, p.z) + hh / 2 - 0.15f, p.z}) * Mat4::rotY(yaw) *
                   Mat4::rotZ(c.rand(-0.02f, 0.02f)), stone);
    }
    // fallen blocks at the foot of the wall
    for (int i = 0; i < blocks / 2; ++i) {
        Vec3 p = a + d * c.rand(0, 1) + Vec3{c.rand(-1.2f, 1.2f), 0, c.rand(-1.2f, 1.2f)};
        float s = c.rand(0.25f, 0.5f);
        Geo g = geoRoundedBox(s * 1.4f, s, s, 0.06f, 1);
        opaque.add(planarUV(g, 1.8f), Mat4::translation({p.x, height(p.x, p.z) + s * 0.35f, p.z}) *
                   Mat4::rotY(c.rand(0, 3)) * Mat4::rotX(c.rand(-0.3f, 0.3f)), stone);
    }
    Vec3 mid = (a + b) * 0.5f;
    bool alongX = std::fabs(dir.x) > std::fabs(dir.z);
    addBox(mid.x, mid.z, alongX ? len / 2 : thick / 2 + 0.1f, alongX ? thick / 2 + 0.1f : len / 2);
}

void World::addCharacter(BuildContext& c, const char* name, float x, float z, float yaw) {
    if (lod > 0) return;
    const PakMesh* m = c.meshes.find(name);
    if (!m) { ASH_LOGE("character %s missing from pack", name); return; }
    // kept in local space: the renderer places each person with its own idle (breathing, sway, head)
    Person p;
    const PakRig* rig = c.meshes.rig(name);
    const std::string lodName = std::string(name) + "_lod1";
    const PakMesh* lod = c.meshes.find(lodName.c_str());
    const PakRig* lodRig = c.meshes.rig(lodName);
    // The cloth rig is built before anything is reordered: a region moved to the end of the range that
    // nothing simulates would make the composed cut take the wrong triangles, so nothing moves unless
    // something will draw it. One rig per model, shared by every chunk (chunks build on the worker
    // thread), the tail's and the chest's cache idiom.
    std::shared_ptr<const ClothRig> clothRig;
    if (rig) {
        static std::mutex mu;
        static std::unordered_map<std::string, std::shared_ptr<const ClothRig>> cache;
        static const MeshPak* cacheOf = nullptr;
        std::lock_guard<std::mutex> lock(mu);
        if (cacheOf != &c.meshes) cache.clear(), cacheOf = &c.meshes;
        auto it = cache.find(name);
        if (it == cache.end()) it = cache.emplace(name, ClothRig::build(*m, *rig, lod, lodRig)).first;
        clothRig = it->second;
    }
    p.first = (uint32_t)characters.idx.size();
    uint32_t base = (uint32_t)characters.verts.size();
    appendMesh(characters, *m, Mat4::identity(), {1, 1, 1}, 1.f, rig);
    p.count = (uint32_t)characters.idx.size() - p.first;
    if (rig) {
        p.tailIdx = moveTailLast(characters.idx, p.first, p.count, base, *rig);
        // then the garments move to the end of what is left, and the chest to the end of that, so the
        // range reads body, soft, cloth, tail (the renderer cuts all three from the end: each is gated
        // tighter than the one after it, so it must sit inside it)
        p.clothIdx = clothRig ? moveClothLast(characters.idx, p.first, p.count - p.tailIdx, base, *rig) : 0;
        p.softIdx = moveSoftLast(characters.idx, p.first, p.count - p.tailIdx - p.clothIdx, base, *rig);
    }
    p.lodFirst = p.first, p.lodCount = p.count, p.lodTailIdx = p.tailIdx, p.lodSoftIdx = p.softIdx;
    p.lodClothIdx = p.clothIdx;
    if (lod) {
        p.lodFirst = (uint32_t)characters.idx.size();
        base = (uint32_t)characters.verts.size();
        appendMesh(characters, *lod, Mat4::identity(), {1, 1, 1}, 1.f, lodRig);
        p.lodCount = (uint32_t)characters.idx.size() - p.lodFirst;
        p.lodTailIdx = lodRig ? moveTailLast(characters.idx, p.lodFirst, p.lodCount, base, *lodRig) : 0;
        p.lodClothIdx = (lodRig && clothRig)
                            ? moveClothLast(characters.idx, p.lodFirst, p.lodCount - p.lodTailIdx, base, *lodRig)
                            : 0;
        p.lodSoftIdx = lodRig ? moveSoftLast(characters.idx, p.lodFirst,
                                             p.lodCount - p.lodTailIdx - p.lodClothIdx, base, *lodRig)
                              : 0;
    }
    // the lightest version keeps its tail in the mesh: nobody simulates a tail that far out
    p.lod2First = p.lodFirst, p.lod2Count = p.lodCount;
    const std::string lod2Name = std::string(name) + "_lod2";
    if (const PakMesh* lod2 = c.meshes.find(lod2Name.c_str())) {
        p.lod2First = (uint32_t)characters.idx.size();
        appendMesh(characters, *lod2, Mat4::identity(), {1, 1, 1}, 1.f, c.meshes.rig(lod2Name));
        p.lod2Count = (uint32_t)characters.idx.size() - p.lod2First;
    }
    if (rig && p.tailIdx) {
        // one tail rig per model, shared by every chunk (chunks are built on the worker thread)
        static std::mutex mu;
        static std::unordered_map<std::string, std::shared_ptr<const TailRig>> cache;
        static const MeshPak* cacheOf = nullptr;
        std::lock_guard<std::mutex> lock(mu);
        if (cacheOf != &c.meshes) cache.clear(), cacheOf = &c.meshes;
        auto it = cache.find(name);
        if (it == cache.end()) it = cache.emplace(name, TailRig::build(*m, *rig, lod, lodRig)).first;
        p.tail = it->second;
        // no tail rig: the cloth and soft cuts are composed from the end after the tail's, so with the
        // tail static their indices would cut the tail's triangles instead - fail closed, the garments
        // and the chest draw statically too (their blocks below are skipped by p.*Idx == 0)
        if (!p.tail)
            p.tailIdx = p.lodTailIdx = 0, p.clothIdx = p.lodClothIdx = 0, p.softIdx = p.lodSoftIdx = 0;
        // without a simulated lod tail the light version draws its static one
        if (p.tail && !lodRig) p.lodTailIdx = 0;
    }
    if (rig && p.clothIdx) {
        p.cloth = clothRig;  // built above: nothing moved unless it exists
        // without a simulated lod garment the light version draws its static one
        if (p.cloth && !lodRig) p.lodClothIdx = 0;
    }
    if (rig && p.softIdx) {
        // one soft rig per model, the same idiom as the tail cache (chunks are built on the worker thread)
        static std::mutex mu;
        static std::unordered_map<std::string, std::shared_ptr<const SoftRig>> cache;
        static const MeshPak* cacheOf = nullptr;
        std::lock_guard<std::mutex> lock(mu);
        if (cacheOf != &c.meshes) cache.clear(), cacheOf = &c.meshes;
        auto it = cache.find(name);
        if (it == cache.end()) it = cache.emplace(name, SoftRig::build(*m, *rig, lod, lodRig)).first;
        p.soft = it->second;
        if (!p.soft) p.softIdx = p.lodSoftIdx = 0;
        // without a simulated lod soft region the light version draws its static one
        if (p.soft && !lodRig) p.lodSoftIdx = 0;
    }
    p.pos = {x, height(x, z), z};
    p.yaw = yaw;
    p.mesh = name;
    p.phase = std::fmod(std::fabs(x * 12.9898f + z * 78.233f), 6.2831f);
    if (isBeastMesh(name)) {
        p.beast = true;
        p.key = "beast:" + std::to_string(cx) + ":" + std::to_string(cz) + ":" + std::to_string(people.size());
        p.role = "wildlife";
        p.biome = gen->biomes(x, z).top();
    }
    headAndChest(*m, p.headPivotY, p.chestPivotY);
    people.push_back(p);
}

void World::makeCairn(BuildContext& c, float x, float z, float s) {
    const Material stone = mat(c.L.stone, 0xcfc8c0);
    float y = height(x, z) - 0.05f;
    float r = 0.42f * s;
    for (int i = 0; i < 4; ++i) {
        float h = r * 0.62f;
        Geo g = geoRoundedBox(r * 2.f, h, r * 1.7f, h * 0.45f, 1);
        opaque.add(planarUV(g, 1.2f), Mat4::translation({x + c.rand(-0.04f, 0.04f), y + h * 0.5f, z}) *
                   Mat4::rotY(c.rand(0, PI)) * Mat4::rotX(c.rand(-0.08f, 0.08f)), stone);
        y += h * 0.92f;
        r *= 0.74f;
    }
    addCircle(x, z, 0.4f * s);
}

void World::headAndChest(const PakMesh& m, float& head, float& chest) {
    float pivot = 1e9f;
    for (const auto& v : m.verts)
        if (v.wind > 200) pivot = std::min(pivot, v.py);
    head = pivot < 1e8f ? pivot + 0.04f : 1.5f;
    chest = head * 0.78f;
}

// Reorders a batch's triangles cell by cell (10 m squares, by triangle centroid) and records each
// cell's index range and bounds (all of its triangles' vertices, so big triangles stay covered).
void World::sortCells(MeshBuilder& mb, std::vector<Cell>& cells, float kCell) {
    cells.clear();
    if (mb.idx.empty()) return;
    std::vector<std::pair<int64_t, uint32_t>> tri;  // (cell key, first index of the triangle)
    tri.reserve(mb.idx.size() / 3);
    auto cellOf = [kCell](float v) { return (int)std::floor(v / kCell); };
    for (uint32_t i = 0; i + 2 < mb.idx.size(); i += 3) {
        const Vertex &a = mb.verts[mb.idx[i]], &b = mb.verts[mb.idx[i + 1]], &d = mb.verts[mb.idx[i + 2]];
        int cx = cellOf((a.px + b.px + d.px) / 3), cz = cellOf((a.pz + b.pz + d.pz) / 3);
        tri.push_back({((int64_t)cx << 32) | (uint32_t)cz, i});
    }
    std::stable_sort(tri.begin(), tri.end(), [](const auto& l, const auto& r) { return l.first < r.first; });
    std::vector<uint32_t> idx;
    idx.reserve(mb.idx.size());
    for (size_t k = 0; k < tri.size(); ++k) {
        if (k == 0 || tri[k].first != tri[k - 1].first)
            cells.push_back({(uint32_t)idx.size(), 0, {1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}});
        Cell& cell = cells.back();
        for (int j = 0; j < 3; ++j) {
            uint32_t vi = mb.idx[tri[k].second + j];
            const Vertex& v = mb.verts[vi];
            cell.lo = {std::min(cell.lo.x, v.px), std::min(cell.lo.y, v.py), std::min(cell.lo.z, v.pz)};
            cell.hi = {std::max(cell.hi.x, v.px), std::max(cell.hi.y, v.py), std::max(cell.hi.z, v.pz)};
            idx.push_back(vi);
        }
        cell.count += 3;
    }
    mb.idx.swap(idx);
}

// Weld static *depth only* scenery to a coarse lattice. Use the mean of each
// occupied voxel, rather than filling empty space with a bounding box. Cull
// degenerate faces. Trees/kit batches are appended later and cast their own cards.
static void buildCasterLod(const MeshBuilder& src,MeshBuilder& dst,float spacing) {
    if(src.idx.empty())return;
    struct Bucket {Vec3 sum{};unsigned count=0,vertex=0;};
    std::unordered_map<uint64_t,Bucket> buckets;
    std::vector<uint64_t> keys;keys.reserve(src.verts.size());
    auto coord=[spacing](float t){return uint64_t(int64_t(std::floor(double(t)/spacing)))&0x1fffffu;};
    for(const Vertex& v:src.verts){
        uint64_t key=coord(v.px)|(coord(v.py)<<21)|(coord(v.pz)<<42);keys.push_back(key);
        auto& b=buckets[key];b.sum=b.sum+Vec3{v.px,v.py,v.pz};++b.count;
    }
    for(auto& pair:buckets){auto& b=pair.second;Vec3 p=b.sum*(1.f/b.count);Vertex v{};
        v.px=p.x;v.py=p.y;v.pz=p.z;v.ny=127;b.vertex=uint32_t(dst.verts.size());dst.verts.push_back(v);}
    std::vector<uint32_t> remap;remap.reserve(keys.size());for(auto k:keys)remap.push_back(buckets.at(k).vertex);
    for(size_t i=0;i+2<src.idx.size();i+=3){
        auto a=remap[src.idx[i]],b=remap[src.idx[i+1]],c=remap[src.idx[i+2]];
        if(a!=b && a!=c && b!=c)dst.idx.insert(dst.idx.end(),{a,b,c});
    }
}

// Tree LOD is visual, not a reason to rebuild a chunk, re-roll a tree, or change a collider.
// The group's centre is at most 11.4 m from any root. Two bands of hysteresis keep a group
// from flashing between shapes as the camera bobs or walks along a threshold. On top of that,
// a short band dither-discards between the two shapes so the swap is never one frame wide.
void World::selectTreeLods(float x, float z, TreeChoices& choices, bool budgetBands) const {
    selectTreeLods(x, z, choices, (TreeBlend*)nullptr, budgetBands);
}

void World::selectTreeLods(float x, float z, TreeChoices& choices, TreeBlend& blend, bool budgetBands) const {
    selectTreeLods(x, z, choices, &blend, budgetBands);
}

void World::selectTreeLods(float x, float z, TreeChoices& choices, TreeBlend* blend, bool budgetBands) const {
    constexpr float kBand = 3.f;  // metres of dithered handover at each hysteresis edge
    for (int i = 0; i < kTreeGroups; ++i) {
        if (blend) (*blend)[i] = 0.f;
        if (!treeCount[i]) continue;
        const float dx = x0() + ((i % kTreeSide) + .5f) * kCell - x;
        const float dz = z0() + ((i / kTreeSide) + .5f) * kCell - z;
        const float d = std::sqrt(dx * dx + dz * dz);
        const int old = choices[i];
        // Budget trees already have matched whole-tree silhouettes. Use them across the
        // clearing, not full stacks of overlapping needle cards for trees across the trail.
        // Hysteresis and root-group ownership are shared by bark and crown.
        const bool compact = budgetBands && balancedBudget && !keepTreeBands_[i];
        const float nearLimit = old == TREE_FULL ? (compact ? 19.f : 38.f) : (compact ? 16.f : 32.f);
        const float midLimit = old == TREE_FAR || old == TREE_UNSET ? (compact ? 31.f : 70.f) : (compact ? 36.f : 78.f);
        const int finest = finestTreeTier();
        const int tier = d < nearLimit ? TREE_FULL : (d < midLimit ? TREE_MID : TREE_FAR);
        const int picked = std::max(finest, tier);
        choices[i] = (uint8_t)picked;
        if (!blend || picked != old) continue;  // on the switch frame the new tier is already fully in

        // Outward uses the outer hysteresis edge, inward the inner one. The band sits on the
        // edge the camera actually crosses, so coverage is continuous in both directions.
        float w = 0.f, dir = 0.f;
        if (old == TREE_FULL) {
            w = smoothstep(nearLimit - kBand, nearLimit, d);  // FULL -> MID
            dir = 1.f;
        } else if (old == TREE_MID) {
            if (d < nearLimit + kBand) {
                w = 1.f - smoothstep(nearLimit, nearLimit + kBand, d);  // MID -> FULL
                dir = -1.f;
            } else if (d >= midLimit - kBand) {
                w = smoothstep(midLimit - kBand, midLimit, d);  // MID -> FAR
                dir = 1.f;
            }
        } else if (old == TREE_FAR) {
            w = 1.f - smoothstep(midLimit, midLimit + kBand, d);  // FAR -> MID
            dir = -1.f;
        }
        const int incoming = picked + int(dir);
        if (w <= 0.f || incoming < finest || incoming > TREE_FAR) continue;
        (*blend)[i] = w * dir;
    }
}

// Append the tree groups AFTER sorting ordinary scenery: every root and its entire crown live
// in one cell, regardless of branches crossing the cell boundary. Only the available tiers
// are uploaded (3 in full chunks, 2 in mid, 1 in far). All tiers share the original batch/VAO.
void World::finishTreeGroups() {
    for (int group = 0; group < kTreeGroups; ++group) {
        auto& trees = treeBuild_[group];
        if (trees.empty()) continue;
        for (int level = finestTreeTier(); level <= TREE_FAR; ++level) {
            auto appendRange = [&](MeshBuilder& dst, std::vector<Cell>& cells, bool leaves) {
                const size_t start = dst.verts.size();
                Cell cell{(uint32_t)dst.idx.size(), 0, {1e9f,1e9f,1e9f}, {-1e9f,-1e9f,-1e9f}, (int8_t)group, (uint8_t)level};
                for (const auto& tree : trees) {
                    const auto tier = tree.tier[level];
                    if (const auto* mesh = leaves ? tier.leaves : tier.bark)
                        appendMesh(dst, *mesh, tree.xf, tree.tint, tree.wind);
                }
                cell.count = (uint32_t)dst.idx.size() - cell.first;
                if (!cell.count) return;
                for (size_t i = start; i < dst.verts.size(); ++i) {
                    const auto& v = dst.verts[i];
                    cell.lo = {std::min(cell.lo.x, v.px), std::min(cell.lo.y, v.py), std::min(cell.lo.z, v.pz)};
                    cell.hi = {std::max(cell.hi.x, v.px), std::max(cell.hi.y, v.py), std::max(cell.hi.z, v.pz)};
                }
                cells.push_back(cell);
            };
            appendRange(opaque, opaqueCells, false);
            appendRange(foliage, foliageCells, true);
        }
        std::vector<TreeInstance>().swap(trees);
    }
}

// Keep both representations in the existing cutout/blade batches. Group *roots*,
// not triangles: every part of a clump (including a fern's two crossed cards)
// switches at exactly the same distance. No extra VAO, pass or per-fragment LOD.
void World::finishStudyCover() {
    if (studyCoverItems_.empty()) return;
    constexpr float span = kCell;  // same 16 m batches as the rest of the forest
    constexpr int side = int(kChunk/span);
    auto key = [&](const CoverItem& p) {
        const int x = std::clamp(int((p.xf.m[12]-x0())/span),0,side-1);
        const int z = std::clamp(int((p.xf.m[14]-z0())/span),0,side-1);
        return z*side+x;
    };
    std::stable_sort(studyCoverItems_.begin(),studyCoverItems_.end(),[&](const auto& a,const auto& b){return key(a)<key(b);});
    for (size_t i=0,end=0;i<studyCoverItems_.size();i=end) {
        const int group=key(studyCoverItems_[i]);
        for (end=i+1;end<studyCoverItems_.size() && key(studyCoverItems_[end])==group;++end) {}
        for (int tier=0;tier<2;++tier) {
            const size_t b0=blades.verts.size(), g0=grass.verts.size();
            const uint32_t bi=uint32_t(blades.idx.size()),gi=uint32_t(grass.idx.size());
            for (size_t j=i;j<end;++j) {
                const auto& item=studyCoverItems_[j]; const auto& mesh=*(tier?item.card:item.mid);
                auto& dst=mesh.cutout?grass:blades; const auto start=dst.verts.size();
                appendMesh(dst,mesh,item.xf,item.tint,item.wind);
                for (size_t k=start;k<dst.verts.size();++k) dst.verts[k].a=item.fade;
            }
            auto range=[&](MeshBuilder& dst,std::vector<Cell>& cells,size_t v0,uint32_t first) {
                if (dst.idx.size()==first) return;
                Cell cell{first,uint32_t(dst.idx.size()-first),{1e9f,1e9f,1e9f},{-1e9f,-1e9f,-1e9f}};
                cell.coverTier=int8_t(tier);
                cell.coverX=x0()+(group%side+.5f)*span; cell.coverZ=z0()+(group/side+.5f)*span;
                for (size_t k=v0;k<dst.verts.size();++k) {
                    const auto& v=dst.verts[k];
                    cell.lo={std::min(cell.lo.x,v.px),std::min(cell.lo.y,v.py),std::min(cell.lo.z,v.pz)};
                    cell.hi={std::max(cell.hi.x,v.px),std::max(cell.hi.y,v.py),std::max(cell.hi.z,v.pz)};
                }
                cells.push_back(cell);
            };
            range(blades,bladeCells,b0,bi); range(grass,grassCells,g0,gi);
        }
    }
    std::vector<CoverItem>().swap(studyCoverItems_);
}

// Cache the three actual authored representations in the existing material batches. A root's
// group chooses one tier for every piece and for its shadow; no extra programs or VAOs.
void World::finishKit() {
    if (kitBuild_.empty()) return;
    constexpr int side=int(kChunk/8.f);
    auto key=[&](const KitItem& p) {
        const float span=p.low ? 8.f : kCell;
        int gx=std::clamp(int((p.xf.m[12]-x0())/span),0,side-1);
        int gz=std::clamp(int((p.xf.m[14]-z0())/span),0,side-1);
        return ((gz*side+gx)*2+int(p.low))*2+int(p.plant);
    };
    std::stable_sort(kitBuild_.begin(),kitBuild_.end(),[&](const auto& a,const auto& b){return key(a)<key(b);});
    for(size_t i=0,end=0;i<kitBuild_.size();i=end) {
        const auto& first=kitBuild_[i]; int k=key(first),cell=k/4;
        const float span=first.low ? 8.f : kCell;
        for(end=i+1; end<kitBuild_.size() && key(kitBuild_[end])==k; ++end) {}
        for(int tier=0;tier<3;++tier) {
            bool leaf=tier==2 || first.plant;
            auto& batch=first.low?grass:leaf?clutterCut:clutter;
            auto& cells=first.low?grassCells:leaf?clutterCutCells:clutterCells;
            Cell c{uint32_t(batch.idx.size()),0,{1e9f,1e9f,1e9f},{-1e9f,-1e9f,-1e9f}};
            c.coverX=x0()+(cell%side+.5f)*span; c.coverZ=z0()+(cell/side+.5f)*span;
            c.kitTier=int8_t(tier); c.kitLow=first.low;
            for(size_t j=i;j<end;++j) {
                const auto& p=kitBuild_[j]; size_t start=batch.verts.size();
                appendMesh(batch,*p.lods[tier],p.xf,p.tint,p.wind);
                for(size_t n=start;n<batch.verts.size();++n) {
                    auto& v=batch.verts[n]; v.a=p.fade;
                    c.lo={std::min(c.lo.x,v.px),std::min(c.lo.y,v.py),std::min(c.lo.z,v.pz)};
                    c.hi={std::max(c.hi.x,v.px),std::max(c.hi.y,v.py),std::max(c.hi.z,v.pz)};
                }
            }
            c.count=uint32_t(batch.idx.size())-c.first; cells.push_back(c);
        }
    }
    std::vector<KitItem>().swap(kitBuild_);
}

void World::makeShrine(BuildContext& c, float x, float z, float rot) {
    // a little shrine: a stepped plinth, a short column and a stone dish, in a ring of standing stones
    const Material stone = mat(c.L.ruin, 0xe0d8ce), dark = mat(c.L.stone, 0xa09890);
    Rng rng(hash4((uint32_t)std::lround(x * 10), (uint32_t)std::lround(z * 10), 5, 9));
    const float y0 = height(x, z) - 0.05f;
    Mat4 G = Mat4::translation({x, y0, z}) * Mat4::rotY(rot);
    Geo s1 = geoRoundedBox(1.6f, 0.3f, 1.6f, 0.05f, 1);
    opaque.add(planarUV(s1, 1.6f), G * Mat4::translation({0, 0.15f, 0}), dark);
    Geo s2 = geoRoundedBox(1.15f, 0.28f, 1.15f, 0.05f, 1);
    opaque.add(planarUV(s2, 1.6f), G * Mat4::translation({0, 0.43f, 0}), stone);
    Geo col = geoCylinder(0.26f, 0.32f, 0.75f, 10);
    opaque.add(planarUV(col, 1.2f), G * Mat4::translation({0, 0.95f, 0}), stone);
    Geo dish = geoCylinder(0.5f, 0.3f, 0.16f, 12);
    opaque.add(planarUV(dish, 1.2f), G * Mat4::translation({0, 1.4f, 0}), dark);
    for (int k = 0; k < 6; ++k) {
        float ang = k * PI / 3 + 0.3f;
        float sx = x + std::cos(ang) * 2.8f, sz = z + std::sin(ang) * 2.8f;
        float sh = rng.range(0.8f, 1.6f);
        Geo st = geoRoundedBox(0.45f, sh, 0.32f, 0.06f, 1);
        opaque.add(planarUV(st, 1.4f), Mat4::translation({sx, height(sx, sz) + sh / 2 - 0.12f, sz}) * Mat4::rotY(-ang) *
                   Mat4::rotZ(rng.range(-0.08f, 0.08f)), stone);
        addCircle(sx, sz, 0.3f);
    }
    addCircle(x, z, 0.9f);
    hasShrine = true;
    shrinePos = {x, y0 + 2.05f, z};
}

namespace {
std::mutex gCastMutex;
std::string gCastOverride;
}  // namespace

void World::setCastOverride(const std::string& mesh) {
    std::lock_guard<std::mutex> lock(gCastMutex);
    gCastOverride = mesh;
}

static bool personMesh(const std::string& n) {
    // beasts (beast.py) and the viewmodels/weapons also ship _lod1/_lod2, but they are not townsfolk
    if (n.rfind("vm_", 0) == 0 || n.rfind("wpn_", 0) == 0 || n.rfind("prop_", 0) == 0) return false;
    return !isBeastMesh(n);
}

std::string World::pickCharacter(const MeshPak& meshes, const std::string& role, uint32_t seed) {
    {
        std::lock_guard<std::mutex> lock(gCastMutex);
        if (!gCastOverride.empty() && meshes.find(gCastOverride)) return gCastOverride;
    }
    // the cast: every character model that has a distance version (people, not beasts or viewmodels)
    static std::vector<std::string> roster;
    static const MeshPak* rosterOf = nullptr;
    static std::mutex m;
    {
        std::lock_guard<std::mutex> lock(m);
        if (rosterOf != &meshes) {
            roster.clear();
            for (const auto& pm : meshes.meshes) {
                const std::string& n = pm.name;
                if (n.size() <= 5 || n.compare(n.size() - 5, 5, "_lod1") != 0) continue;
                std::string base = n.substr(0, n.size() - 5);
                if (!personMesh(base)) continue;
                // people only: animals have a rig without hands
                const PakRig* rig = meshes.rig(base);
                if (rig && rig->find("hand_R") < 0) continue;
                roster.push_back(base);
            }
            std::sort(roster.begin(), roster.end());
            rosterOf = &meshes;
        }
    }
    if (roster.empty()) return "";
    // models made for a role: their names say it (characterRoles in structures.cpp)
    std::vector<std::string> fit;
    for (const auto& r : roster)
        if (characterSuits(r, role)) fit.push_back(r);
    const auto& from = fit.empty() ? roster : fit;
    return from[seed % from.size()];
}

// ---------------------------------------------------------------------------------------------
// Trail rendering (plan Task 4). The decal ribbon is the street machinery pointed at a trail edge:
// the centreline is clipped to the chunk's own square before the strip is built, so a ribbon never
// reaches past its chunk and two neighbours meet at a shared border cross-section instead of
// alpha-blending on top of each other. Distance readability comes from the terrain wear in
// makeTerrain, never from drawing the decals farther than the renderer's 90 m gate.
// ---------------------------------------------------------------------------------------------
namespace {

// The rim where a road hands over to its junction's disc: the ribbons are cut at this radial
// distance from the crossing, and the disc covers what the stubs leave.
constexpr float kJunctionDisc = 2.6f;

// The same point-to-segment distance worldgen's trailDistance uses, so the wear band is that
// distance field answered locally, not a second, subtly different one.
float segDist(const Vec2& a, const Vec2& b, float x, float z) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    const float ll = dx * dx + dy * dy;
    float t = ll > 1e-12f ? ((x - a.x) * dx + (z - a.y) * dy) / ll : 0.f;
    t = clampf(t, 0.f, 1.f);
    return std::hypot(x - (a.x + dx * t), z - (a.y + dy * t));
}

// One point of a clipped centreline plus the tangent the ribbon's cross-section takes there. The
// tangent is always derived from the ORIGINAL centreline (a central difference at a vertex, the
// segment direction on a clip point), so the two chunks sharing a border vertex build the identical
// cross-section on it. Un-normalized here; the ribbon normalizes.
struct TrailPt {
    Vec2 p, t;
};

TrailPt clipPoint(const TrailPt& a, const TrailPt& b, float t) {
    // computed from the segment's endpoints in the polyline's own order: both chunks that clip this
    // segment do the same arithmetic and get the same bits
    return {{a.p.x + t * (b.p.x - a.p.x), a.p.y + t * (b.p.y - a.p.y)}, {b.p.x - a.p.x, b.p.y - a.p.y}};
}

// Assembles clipped pieces from kept parametric intervals. Intervals are contiguous when the
// previous one ended at its segment's far endpoint and the next starts at its near one (the same
// original vertex); everywhere else the piece is cut - the line left the kept region.
struct TrailPieces {
    std::vector<std::vector<TrailPt>>& out;
    std::vector<TrailPt> cur;
    bool open = false, prevAtVertex = false;
    explicit TrailPieces(std::vector<std::vector<TrailPt>>& o) : out(o) {}
    void cut() {
        if (open && cur.size() >= 2) out.push_back(std::move(cur));
        cur.clear();
        open = prevAtVertex = false;
    }
    void interval(const TrailPt& a, const TrailPt& b, float lo, float hi) {
        if (lo >= hi || !(open && prevAtVertex && lo == 0.f)) cut();
        if (lo >= hi) return;
        if (!open) {
            cur.push_back(lo == 0.f ? a : clipPoint(a, b, lo));
            open = true;
        }
        const TrailPt tail = hi == 1.f ? b : clipPoint(a, b, hi);
        if (tail.p.x != cur.back().p.x || tail.p.y != cur.back().p.y) cur.push_back(tail);
        prevAtVertex = hi == 1.f;
    }
};

// The parametric interval of segment (a, b) inside the half-open square [x0, x1) x [z0, z1): the
// rect a streamed chunk owns, where a border point belongs to the chunk that border opens into. A
// segment lying along the far side of a border plane is the neighbour's alone; points on the near
// planes are included, so a piece ending on the border carries the border vertex itself.
bool clipSegToRect(const Vec2& a, const Vec2& b, float x0, float z0, float x1, float z1, float& lo, float& hi) {
    lo = 0.f;
    hi = 1.f;
    auto axis = [&](float pa, float pb, float p0, float p1) -> bool {
        const float d = pb - pa;
        if (d > 0.f) {
            if (pa >= p1) return false;                     // starts on/far side and moves away
            if (pa < p0) lo = std::max(lo, (p0 - pa) / d);  // enters through the near plane
            if (pb > p1) hi = std::min(hi, (p1 - pa) / d);  // leaves through the far plane
        } else if (d < 0.f) {
            if (pa < p0) return false;                      // starts short and slides further out
            if (pa >= p1) lo = std::max(lo, (p1 - pa) / d); // enters through what was the far plane
            if (pb < p0) hi = std::min(hi, (p0 - pa) / d);  // leaves through what was the near plane
        } else if (pa < p0 || pa >= p1) {
            return false;                                   // runs parallel, outside the slab
        }
        return true;
    };
    return axis(a.x, b.x, x0, x1) && axis(a.y, b.y, z0, z1) && lo < hi;  // a touch covers no ground
}

// Feeds `poly` to the piece builders, each original vertex carrying its central-difference tangent:
// what both chunks use whatever their visibility of the edge is.
std::vector<TrailPt> trailLine(const std::vector<Vec2>& poly) {
    std::vector<TrailPt> line(poly.size());
    for (size_t i = 0; i < poly.size(); ++i) {
        const Vec2& a = poly[i > 0 ? i - 1 : i];
        const Vec2& b = poly[i + 1 < poly.size() ? i + 1 : i];
        line[i] = {poly[i], {b.x - a.x, b.y - a.y}};
    }
    return line;
}

void clipTrailPieces(const std::vector<TrailPt>& line, float x0, float z0, float x1, float z1,
                     std::vector<std::vector<TrailPt>>& out) {
    TrailPieces pieces(out);
    for (size_t i = 0; i + 1 < line.size(); ++i) {
        float lo, hi;
        if (!clipSegToRect(line[i].p, line[i + 1].p, x0, z0, x1, z1, lo, hi)) {
            pieces.cut();
            continue;
        }
        pieces.interval(line[i], line[i + 1], lo, hi);
    }
    pieces.cut();
}

// Cuts the open disc around `m` out of a piece: the meeting of two roads belongs to the junction's
// own disc, so two ribbons never alpha-blend over the same crossing ground.
void cutTrailDisc(const std::vector<TrailPt>& piece, const Vec2& m, float r, std::vector<std::vector<TrailPt>>& out) {
    TrailPieces pieces(out);
    for (size_t i = 0; i + 1 < piece.size(); ++i) {
        const TrailPt &a = piece[i], &b = piece[i + 1];
        const float dx = b.p.x - a.p.x, dz = b.p.y - a.p.y;
        const float ex = a.p.x - m.x, ez = a.p.y - m.y;
        const float A = dx * dx + dz * dz, Bq = 2.f * (ex * dx + ez * dz), C = ex * ex + ez * ez - r * r;
        // the segment's interval inside the disc, then the complement is kept
        bool inside = C < 0.f;
        float tin1 = 0.f, tin2 = 0.f;
        if (A > 1e-12f) {
            const float D = Bq * Bq - 4.f * A * C;
            if (D > 0.f) {
                const float s = std::sqrt(D);
                tin1 = clampf((-Bq - s) / (2.f * A), 0.f, 1.f);
                tin2 = clampf((-Bq + s) / (2.f * A), 0.f, 1.f);
                inside = tin1 < tin2;
            }
        }
        if (!inside) {
            pieces.interval(a, b, 0.f, 1.f);
        } else {
            pieces.cut();  // any dip inside ends the piece: nothing may jump the disc
            if (tin1 > 0.f) pieces.interval(a, b, 0.f, tin1);
            if (tin2 < 1.f) pieces.interval(a, b, tin2, 1.f);
        }
    }
    pieces.cut();
}

// The ribbon itself: the street strip pattern (see buildPiece's STREET case), minus the street's
// single direction - the tangent at each centreline point comes from the original poly. The
// wobble and dirt UVs are world-locked so adjacent chunks meet.
void trailRibbon(World& w, BuildContext& c, const std::vector<TrailPt>& piece, float half) {
    const float offs[4] = {-half - 0.4f, -half * 0.55f, half * 0.55f, half + 0.4f};
    const float alph[4] = {0.f, 1.f, 1.f, 0.f};
    Geo g;
    for (const TrailPt& q0 : piece) {
        const float tl = std::hypot(q0.t.x, q0.t.y);
        const Vec2 t = tl > 1e-6f ? Vec2{q0.t.x / tl, q0.t.y / tl} : Vec2{0.f, 1.f};
        const Vec2 side{-t.y, t.x};
        for (int k = 0; k < 4; ++k) {
            const float wob = (fbm(q0.p.x * 0.6f + k * 3.1f, q0.p.y * 0.6f) - 0.5f) * 0.5f;
            const float off = offs[k] + (k == 0 ? -wob : k == 3 ? wob : 0.f);
            const Vec2 q{q0.p.x + side.x * off, q0.p.y + side.y * off};
            g.addVertex({q.x, w.height(q.x, q.y) + 0.03f, q.y}, {0, 1, 0}, {q.x / 2.4f, q.y / 2.4f});
            g.alpha.push_back(alph[k] * 0.95f);
        }
    }
    for (size_t i = 0; i + 1 < piece.size(); ++i)
        for (int k = 0; k < 3; ++k) {
            const uint32_t ia = (uint32_t)(i * 4 + k), ib = ia + 1, ic = ia + 5, id = ia + 4;
            g.tri(ia, ic, id);
            g.tri(ia, ib, ic);
        }
    w.decals.add(g, Mat4::identity(), mat(c.L.path, 0xffffff, 1.f, 0.f, 0.f, 0.f));
}

// The crossing's own cover: a solid disc out to the rim the ribbons were cut at, then a fringe ring
// that fades like the ribbons' outer columns, so the four stub ends hand into it without a gap or a
// double-blended square. Drawn only by the chunk that owns the junction.
void trailJunctionDisc(World& w, BuildContext& c, const Vec2& j) {
    const int N = 10;
    Geo g;
    g.addVertex({j.x, w.height(j.x, j.y) + 0.03f, j.y}, {0, 1, 0}, {j.x / 2.4f, j.y / 2.4f});
    g.alpha.push_back(0.95f);
    for (int ring = 0; ring < 2; ++ring) {
        const float r = ring == 0 ? kJunctionDisc : kJunctionDisc + 1.05f;  // the ribbon's fringe width
        for (int k = 0; k < N; ++k) {
            const float a = k * (2.f * PI / N);
            const Vec2 q{j.x + std::cos(a) * r, j.y + std::sin(a) * r};
            g.addVertex({q.x, w.height(q.x, q.y) + 0.03f, q.y}, {0, 1, 0}, {q.x / 2.4f, q.y / 2.4f});
            g.alpha.push_back(ring == 0 ? 0.95f : 0.f);
        }
    }
    for (int k = 0; k < N; ++k) {
        const int k2 = (k + 1) % N;
        // Keep the disc facing up like the ribbon.
        g.tri(0, 1 + k2, 1 + k);
        g.tri(1 + k, 1 + k2, 1 + N + k2);
        g.tri(1 + k, 1 + N + k2, 1 + N + k);
    }
    w.decals.add(g, Mat4::identity(), mat(c.L.path, 0xffffff, 1.f, 0.f, 0.f, 0.f));
}

// The shrine's ring stone (makeShrine), planted where roads cross and seeded the same way, so the
// junction is a place even from far chunks (the wear shows the road; the stone marks where it bends).
void trailJunctionStone(World& w, BuildContext& c, const Vec2& j) {
    Rng rng(hash4((uint32_t)std::lround(j.x * 10), (uint32_t)std::lround(j.y * 10), 5, 9));
    const float sh = rng.range(1.0f, 1.8f);
    Geo st = geoRoundedBox(0.45f, sh, 0.32f, 0.06f, 1);
    w.opaque.add(planarUV(st, 1.4f),
                 Mat4::translation({j.x, w.height(j.x, j.y) + sh / 2 - 0.12f, j.y}) *
                     Mat4::rotY(rng.next() * 2.f * PI) * Mat4::rotZ(rng.range(-0.08f, 0.08f)),
                 mat(c.L.ruin, 0xe0d8ce));
    w.addCircle(j.x, j.y, 0.3f);
}

}  // namespace

std::vector<std::vector<Vec2>> clipTrailToRect(const std::vector<Vec2>& poly, float x0, float z0, float x1, float z1) {
    std::vector<std::vector<TrailPt>> pieces;
    clipTrailPieces(trailLine(poly), x0, z0, x1, z1, pieces);
    std::vector<std::vector<Vec2>> out(pieces.size());
    for (size_t i = 0; i < pieces.size(); ++i)
        for (const TrailPt& q : pieces[i]) out[i].push_back(q.p);
    return out;
}

void World::makeTrails(BuildContext& c) {
    // every edge whose centreline reaches into this chunk (half a diagonal plus margin), and every
    // junction that can trim, cover or mark ground in it (the same reach plus the disc)
    std::vector<TrailEdge> edges;
    gen->trailsNear(x0() + kChunk * 0.5f, z0() + kChunk * 0.5f, kChunk * 0.72f, edges);
    std::vector<Vec2> junctions;
    gen->trailJunctionsNear(x0() + kChunk * 0.5f, z0() + kChunk * 0.5f, kChunk * 0.71f + kJunctionDisc + 4.f,
                             junctions);
    for (const TrailEdge& e : edges) {
        std::vector<std::vector<TrailPt>> pieces;
        clipTrailPieces(trailLine(e.poly), x0(), z0(), x0() + kChunk, z0() + kChunk, pieces);
        for (const Vec2& j : junctions) {
            std::vector<std::vector<TrailPt>> next;
            for (const std::vector<TrailPt>& piece : pieces) cutTrailDisc(piece, j, kJunctionDisc, next);
            pieces = std::move(next);
            if (pieces.empty()) break;
        }
        // the decal pass stops at the renderer's 90 m gate: far chunks ride on the terrain wear alone
        if (lod == 0)
            for (const std::vector<TrailPt>& piece : pieces) trailRibbon(*this, c, piece, e.half);
    }
    for (const Vec2& j : junctions) {
        if (!owns(j.x, j.y)) continue;  // discs and stones are rendered by one chunk only
        if (lod == 0) trailJunctionDisc(*this, c, j);
        trailJunctionStone(*this, c, j);
    }
}

size_t World::makeTerrain(BuildContext& c) {
    const auto& all = biomes();
    const int plains = biomeIndex("plains");
    // Is there a trail anywhere this chunk's ground could show? A worn vertex is at most half a
    // diagonal (45.3 m) plus the wear band from the chunk centre, so an edge whose centreline stays
    // beyond that reach cannot wear anything here - and the per-vertex distance queries are skipped
    // entirely. The band is lod-dependent (below), so the reach uses the wider far band.
    const float bandLo = lod == 0 ? 1.5f : 3.f, bandHi = lod == 0 ? 3.f : 6.f;
    std::vector<TrailEdge> trailEdges;
    gen->trailsNear(x0() + kChunk * 0.5f, z0() + kChunk * 0.5f, kChunk * 0.71f + bandHi, trailEdges);
    const bool wear = !trailEdges.empty();    // each biome's worn layer (its groundB): the layer a trail shifts the ground toward
    std::vector<int> gbLayer(all.size(), -1);
    for (size_t b = 0; b < all.size(); ++b) gbLayer[b] = c.tex.find(all[b].groundB);
    const int step = lod == 0 ? kNearTerrainStep : 4;
    const int n = (int)kChunk / step;  // quads per side
    const int G = n + 3;               // heights with a one-sample border (for normals)
    std::vector<float> H(G * G);
    std::vector<Ground> grd((n + 1) * (n + 1));
    for (int j = 0; j < G; ++j)
        for (int i = 0; i < G; ++i) {
            float x = x0() + (i - 1) * step, z = z0() + (j - 1) * step;
            if (i >= 1 && j >= 1 && i <= n + 1 && j <= n + 1) {
                Ground g = gen->ground(x, z);
                grd[(j - 1) * (n + 1) + (i - 1)] = g;
                H[j * G + i] = g.h;
            } else {
                H[j * G + i] = gen->height(x, z);
            }
        }
    auto Hs = [&](int i, int j) { return H[(j + 1) * G + (i + 1)]; };

    // per vertex: a small list of (layer, weight), gathered from every biome present
    struct LW { int layer; float w; };
    const int NV = (n + 1) * (n + 1);
    std::vector<std::array<LW, 6>> vw(NV);
    std::vector<int> vwn(NV, 0);
    std::vector<Vec3> tints(NV);
    std::vector<Vec3> nrms(NV);
    // The wear band's distance, only where it can bite: each segment splats onto the handful of
    // vertices within bandHi of it (`1e9` elsewhere). Inverting the loop this way makes the cost
    // depend on the road's length, not on the chunk's vertex count or a per-vertex cell lookup - a
    // per-vertex trailDistance here measured 7.7 ms a chunk, this is a tenth of that.
    std::vector<float> wearD(NV, 1e9f);
    if (wear) {
        for (const TrailEdge& e : trailEdges)
            for (size_t k = 0; k + 1 < e.poly.size(); ++k) {
                const Vec2 a = e.poly[k], b = e.poly[k + 1];
                const int i0 = std::max(0, (int)std::floor((std::min(a.x, b.x) - bandHi - x0()) / step));
                const int i1 = std::min(n, (int)std::ceil((std::max(a.x, b.x) + bandHi - x0()) / step));
                const int j0 = std::max(0, (int)std::floor((std::min(a.y, b.y) - bandHi - z0()) / step));
                const int j1 = std::min(n, (int)std::ceil((std::max(a.y, b.y) + bandHi - z0()) / step));
                if (i0 > i1 || j0 > j1) continue;
                for (int j = j0; j <= j1; ++j)
                    for (int i = i0; i <= i1; ++i) {
                        const int v = j * (n + 1) + i;
                        wearD[v] = std::min(wearD[v], segDist(a, b, x0() + i * step, z0() + j * step));
                    }
            }
    }
    std::unordered_map<int, float> total, tile;
    int glowLayerId = -1;
    float glowStr = 0;
    Vec3 glowCol{1, 0.4f, 0.12f};
    auto add = [&](int v, int layer, float w, float t) {
        if (layer < 0 || w <= 0.001f) return;
        auto& a = vw[v];
        for (int k = 0; k < vwn[v]; ++k)
            if (a[k].layer == layer) { a[k].w += w; total[layer] += w; return; }
        if (vwn[v] < 6) { a[vwn[v]++] = {layer, w}; total[layer] += w; }
        if (!tile.count(layer)) tile[layer] = t;
    };
    for (int j = 0; j <= n; ++j)
        for (int i = 0; i <= n; ++i) {
            const int v = j * (n + 1) + i;
            const float x = x0() + i * step, z = z0() + j * step;
            const Ground& g = grd[v];
            const float h = Hs(i, j);
            const float sx = (Hs(i + 1, j) - Hs(i - 1, j)) / (2.f * step), sz = (Hs(i, j + 1) - Hs(i, j - 1)) / (2.f * step);
            const float slope = std::hypot(sx, sz);
            nrms[v] = normalize(Vec3{-sx, 1.f, -sz});
            Vec3 tint{0, 0, 0};
            for (int k = 0; k < g.mix.n; ++k) {
                const Biome& b = all[g.mix.id[k]];
                const float w = g.mix.w[k];
                float nb = fbm(x * b.blendScale + 5, z * b.blendScale + 5);
                float s = smoothstep(b.blendBias - 0.2f, b.blendBias + 0.2f, nb);
                s = std::max(s, smoothstep(b.rockLo, b.rockHi, h - g.base));
                if (b.slopeRock > 0) s = std::max(s, smoothstep(b.slopeRock, b.slopeRock + 0.25f, slope));
                if (g.mix.id[k] == plains && wearD[v] < bandHi) {
                    // Count worn dirt before ranking the layers so a grassy chunk can still
                    // show a trail even when it has no other bare patches.
                    s = lerpf(s, 1.f, 1.f - smoothstep(bandLo, bandHi, wearD[v]));
                }
                float cap = 0;
                if (!b.cap.empty()) {
                    float cn = (fbm(x * 0.06 + 17, z * 0.06 - 5) - 0.5f) * 6.f;
                    cap = smoothstep(b.capLine - 1.5f, b.capLine + 2.5f, h + cn) * (1 - smoothstep(0.9f, 1.5f, slope));
                }
                int la = c.tex.find(b.groundA), lb = c.tex.find(b.groundB);
                add(v, la, w * (1 - s) * (1 - cap), b.tileA);
                add(v, lb, w * s * (1 - cap), b.tileB);
                if (cap > 0) add(v, c.tex.find(b.cap), w * cap, 3.2f);
                if (!b.glow.empty() && w > 0.01f) { glowLayerId = la; glowStr = b.glowStrength; glowCol = b.glowColor; glowLayer = std::max(0, c.tex.find(b.glow)); }
                Vec3 turfTint = b.tintA;
                if (g.mix.id[k] == plains && s < 1.f) {
                    // Carry the grass palette past its draw distance without adding any blades
                    // or shader samples. Muted patches keep the bright blade tips readable.
                    turfTint = turfTint * lerp(Vec3{1, 1, 1}, meadowHue(x, z, 0.5f), 0.55f);
                }
                tint = tint + lerp(turfTint, b.tintB, s) * w;
            }
            float big = fbm(x * 0.02 + 40, z * 0.02 - 40);
            tint = tint * lerpf(0.86f, 1.1f, big);
            // A 3 m ground tile repeats every 3 m, which reads as a lattice over a big field.
            // A ~9 m brightness swell per vertex breaks the repeat without adding a fetch.
            float mid = fbm(x * 0.11 + 7, z * 0.11 - 9);
            tint = tint * lerpf(0.90f, 1.10f, mid);
            // wet, darker ground at the water's edge
            tint = tint * lerpf(0.72f, 1.f, smoothstep(-0.3f, 0.7f, h - kSeaLevel));
            tints[v] = tint;
        }
    // the chunk's four strongest layers
    std::vector<std::pair<float, int>> rank;
    for (auto& kv : total) rank.push_back({kv.second, kv.first});
    std::sort(rank.begin(), rank.end(), [](auto& a, auto& b) { return a.first > b.first; });
    int L4[4];
    for (int k = 0; k < 4; ++k) {
        L4[k] = k < (int)rank.size() ? rank[k].second : (rank.empty() ? c.L.flat : rank[0].second);
        terrainLayers[k] = L4[k];
        terrainTile[k] = tile.count(L4[k]) ? tile[L4[k]] : 3.f;
        if (L4[k] == glowLayerId && glowSlot < 0 && k < (int)rank.size()) glowSlot = k;
    }
    glowStrength = glowStr;
    glowColor = glowCol;

    Geo g;
    std::vector<std::array<float, 4>> weights;
    for (int j = 0; j <= n; ++j)
        for (int i = 0; i <= n; ++i) {
            const int v = j * (n + 1) + i;
            const float x = x0() + i * step, z = z0() + j * step;
            g.addVertex({x, Hs(i, j), z}, nrms[v], {x, z});
            g.col.push_back(tints[v]);
            std::array<float, 4> w4{0, 0, 0, 0};
            float sum = 0;
            for (int k = 0; k < vwn[v]; ++k)
                for (int s = 0; s < 4; ++s)
                    if (vw[v][k].layer == L4[s] && (s == 0 || L4[s] != L4[0])) { w4[s] += vw[v][k].w; break; }
            for (float f : w4) sum += f;
            if (sum <= 1e-4f) w4 = {1, 0, 0, 0}, sum = 1;
            for (float& f : w4) f /= sum;
            // Trail wear: the road has to read past the renderer's 90 m decal gate, so the ground
            // itself shifts toward the biome's own worn layer near a centreline - the plains' dirt,
            // not a painted stripe, so snow caps and rock bands survive the road elsewhere. Both lod
            // bands measure the same trailDistance, and the far band is simply wider (4 m terrain
            // vertices cannot carry a 3 m band), so the lod handover stays invisible.
            if (wear) {
                const float d = wearD[v];
                if (d < bandHi) {
                    const float w = 1.f - smoothstep(bandLo, bandHi, d);
                    const Ground& gr = grd[v];
                    if (gr.mix.n > 0 && gr.mix.id[0] != plains) {  // plains wear was baked before ranking
                        const int gb = gbLayer[gr.mix.id[0]];
                        int s = -1;  // groundB absent from L4 (or already the base): nothing to shift
                        if (gb >= 0 && gb != L4[0])
                            for (int k = 1; k < 4 && s < 0; ++k)
                                if (L4[k] == gb) s = k;
                        if (s > 0) {
                            const float move = w * w4[0];
                            w4[0] -= move;
                            w4[s] += move;
                        }
                    }
                }
            }
            weights.push_back(w4);
        }
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            uint32_t a = j * (n + 1) + i, bb = a + 1, cc = a + n + 2, d = a + n + 1;
            g.tri(a, d, cc);
            g.tri(a, cc, bb);
        }
    // skirts hang down from every edge so a coarser neighbour never shows a crack
    auto skirt = [&](int i0, int j0, int di, int dj, bool flip) {
        for (int k = 0; k < n; ++k) {
            int i = i0 + di * k, j = j0 + dj * k;
            uint32_t a = j * (n + 1) + i, b = (j + dj) * (n + 1) + (i + di);
            uint32_t a2 = g.addVertex(g.p[a] - Vec3{0, 2.f, 0}, g.n[a], g.uv[a]);
            g.col.push_back(g.col[a]);
            weights.push_back(weights[a]);
            uint32_t b2 = g.addVertex(g.p[b] - Vec3{0, 2.f, 0}, g.n[b], g.uv[b]);
            g.col.push_back(g.col[b]);
            weights.push_back(weights[b]);
            if (flip) { g.tri(a, a2, b2); g.tri(a, b2, b); }
            else { g.tri(a, b2, a2); g.tri(a, b, b2); }
        }
    };
    skirt(0, 0, 1, 0, false);
    skirt(0, n, 1, 0, true);
    skirt(0, 0, 0, 1, true);
    skirt(n, 0, 0, 1, false);
    size_t first = terrain.verts.size();
    terrain.add(g, Mat4::identity(), mat(L4[0], 0xffffff, 1.f, 0.f, 0.f, 0.f));
    for (size_t k = 0; k < weights.size() && first + k < terrain.verts.size(); ++k) {
        Vertex& vx = terrain.verts[first + k];
        auto byte = [](float f) { return (uint8_t)std::lround(clampf(f, 0.f, 1.f) * 255.f); };
        vx.a = byte(weights[k][0]);
        vx.rough = byte(weights[k][1]);
        vx.emis = byte(weights[k][2]);
        vx.wind = 0;
    }
    makeWater(c, grd, n, step);  // water vertices are exactly every other terrain sample
    return first;
}

void World::makeWater(BuildContext& c, const std::vector<Ground>& ground, int terrainQuads, int terrainStep) {
    // Water stands at each spot's own surface (Ground::water): sea level out at sea, the channel's
    // elevation along a river, which is what lets a river run at its true height instead of being
    // trenched down to a flat plane. One quad per terrain cell whose ground is under its surface (a
    // little beyond the shore: the banks hide the rest).
    const int step = 2 * terrainStep, n = terrainQuads / 2;
    auto sample = [&](int i, int j) -> const Ground& { return ground[2 * j * (terrainQuads + 1) + 2 * i]; };
    Geo g;
    std::vector<int> id((n + 1) * (n + 1), -1);
    auto vert = [&](int i, int j) {
        int k = j * (n + 1) + i;
        if (id[k] >= 0) return (uint32_t)id[k];
        float x = x0() + i * step, z = z0() + j * step;
        const Ground& gr = sample(i, j);
        id[k] = (int)g.addVertex({x, gr.water, z}, {0, 1, 0}, {x, z});
        // col.r = depth, col.g = flowU encoded [0,1] (0.5 when still), col.b = flow
        // magnitude (channel mask). col.a (via Geo::alpha) = flowV encoded (0.5 when
        // still). The shader decodes dir = (2g-1, 2a-1); still water decodes to (0,0)
        // and falls back to the legacy scroll, whose speed comes from col.b.
        g.col.push_back({clampf((gr.water - gr.h + 0.5f) / 3.5f, 0.f, 1.f),
                         gr.flowMag > 0.f ? clampf(gr.flowU * 0.5f + 0.5f, 0.f, 1.f) : 0.5f,
                         clampf(gr.flowMag, 0.f, 1.f)});
        g.alpha.push_back(gr.flowMag > 0.f ? clampf(gr.flowV * 0.5f + 0.5f, 0.f, 1.f) : 0.5f);
        return (uint32_t)id[k];
    };
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            // a cell holds water if any of its corners' ground is under that corner's surface
            float wet = 0.f;
            for (int dj = 0; dj <= 1; ++dj)
                for (int di = 0; di <= 1; ++di) {
                    const Ground& gr = sample(i + di, j + dj);
                    wet = std::max(wet, gr.water - gr.h);
                }
            if (wet < 0.02f) continue;
            uint32_t a = vert(i, j), b = vert(i + 1, j), cc = vert(i + 1, j + 1), d = vert(i, j + 1);
            g.tri(a, d, cc);
            g.tri(a, cc, b);
        }
    if (!g.idx.empty()) water.add(g, Mat4::identity(), mat(std::max(0, c.tex.find("water_ripple")), 0xffffff, 1.f, 0.f, 0.f, 0.f));
}

// Vista-site affinity: the nearest site whose recipe carries this rule's group bit boosts acceptance,
// strongest at its centre and gone at the edge of its footprint. This is how the element families of a
// composition gather: the site guarantees the core (placeSiteCores), the affinity thickens it out into
// the surrounding ground. Purely a function of (x, z) - never of the chunk or its lod.
float World::siteFactor(const ScatterRule& r, float x, float z) const {
    if (r.siteGroup <= 0 || r.siteAff <= 0.f) return 1.f;
    const uint32_t bit = 1u << (r.siteGroup - 1);
    const VistaSite* best = nullptr;
    float bestD = 1e30f;
    for (const VistaSite& s : sites_) {
        if (!(s.recipe & bit)) continue;
        const float d = std::hypot(x - s.x, z - s.z);
        if (d < bestD) { bestD = d; best = &s; }
    }
    if (!best) return 1.f;
    const float u = bestD / std::max(1.f, best->radius);
    if (u >= 1.f) return 1.f;
    return 1.f + r.siteAff * (1.f - smoothstep(0.f, 1.f, u));
}

// Trail affinity: keep trees and boulders off the road, and give its edges the flowers and pebbles that
// wear a path down (the spec's "trails are the frame"). Uses the cached distance field, so this costs a
// camp-cell lookup per candidate.
float World::trailFactor(const ScatterRule& r, float x, float z) const {
    if (r.trailKeep <= 0.f && r.trailBand <= 0.f) return 1.f;
    const float d = gen->trailDistance(x, z);
    if (r.trailKeep > 0.f && d < r.trailKeep) return 0.f;  // rejected: nothing this rule grows on a road
    if (r.trailBand > 0.f && d >= r.trailLo && d <= r.trailHi) return 1.f + r.trailBand;
    return 1.f;
}

// What a scatter rule's family resolves to in the loaded pak, and how it is batched. Computed once per
// rule per chunk; the vista-site cores use the same resolution so a composed group draws (and culls at
// the same distances) exactly like the meadow around it. `empty()` = this pak/lod places nothing.
ScatterFamily World::scatterFamily(const BuildContext& c, const ScatterRule& r) const {
    ScatterFamily sf;
    const std::string& f = r.family;
    sf.small = isSmall(f);
    sf.clutter = !sf.small && isClutter(f);
    // solid thin-blade grass: opaque, two-sided, no cutout (cheap on a fill-bound GPU)
    sf.blade = startsWith(f, "grass_") || startsWith(f, "snowgrass_");
    if (lod > 0 && sf.small) return sf;
    // the 40-80 m band (CHUNK_MID): undergrowth there is mostly past its own cull distance but would
    // still cost vertex work, so only the grass blades (the meadow's colour) are built
    if (detail == CHUNK_MID && sf.small && !sf.blade) return sf;
    sf.full = c.meshes.family(f);
    if (sf.full.empty()) return sf;
    // the chunk scatter is the mid/far field: blades use their wide, fewer-triangle set at any lod,
    // because past a few metres the thin ring blades are sub-pixel and only burn 2x2 quads
    if (lod > 0 || sf.blade) {
        const std::string base = f.back() == '_' ? f : f + "_";
        sf.far = c.meshes.family(base + "far_");
        if (f == "grass_forest_") sf.lowFar = c.meshes.family("grass_forest_low_far_");
    }
    if ((trailStudy::mixedGrass && f == "grass_forest_") || f == "fern_forest_") {
        for (int i=0;i<3;++i) {
            const auto id=std::to_string(i);
            sf.coverMid[i] = f == "grass_forest_" ? c.meshes.find("study_tuft_mid_"+id) : c.meshes.find("fern_forest_"+id);
            sf.coverCard[i] = c.meshes.find((f == "grass_forest_" ? "study_tuft_imp_" : "study_fern_imp_")+id);
        }
    }
    if (c.meshes.find("kit_near_0")) {
        if (f=="rock_moss_forest_" || f=="region_moss_") sf.kitFamily=0;
        else if (f=="fern_forest_") sf.kitFamily=1;
        else if (f=="bush_") sf.kitFamily=2;
        else if (f=="branches" || f=="log") sf.kitFamily=3;
    }
    // clutter joins the skyline once it has a "<family>far_" set; without one it still drops out
    sf.farClutter = lod > 0 && sf.clutter;
    if (sf.farClutter && sf.far.empty()) sf.full.clear();
    return sf;
}

void World::scatter(BuildContext& c, const ScatterRule& r, int biome, int ruleIndex, const std::vector<Structure>& near) {
    // Ground cover goes to the grass batch and thins out with distance (each clump gets its own cull
    // distance between 12 and 30 m). Clutter (bushes, small rocks, logs, stumps, scrub) goes to the
    // clutter batches and is culled at 35-60 m. Trees, boulders and cacti shape the skyline: they're
    // placed the same way in far chunks, which draw their cheap *_far_ versions. Clutter with a far
    // set (bush_far_, rock_set_far_) is placed in far chunks too, into the skyline batches.
    const ScatterFamily sf = scatterFamily(c, r);
    if (sf.empty()) return;
    const bool woodland = r.family == "grass_forest_" || r.family == "fern_forest_";
    WoodlandVerge verge;
    if (woodland) verge.gather(*gen, x0()+kChunk*.5f, z0()+kChunk*.5f, kChunk*.708f);
    Rng rng(hash4(gen->seed(), (uint32_t)cx, (uint32_t)cz, (uint32_t)(biome * 64 + ruleIndex)));
    const float expected = r.density() * kChunk * kChunk;
    const int count = (int)expected + (rng.next() < expected - std::floor(expected) ? 1 : 0);
    for (int i = 0; i < count; ++i) {
        // every candidate draws the same random numbers, accepted or not: near and far chunks agree
        const float x = x0() + rng.next() * kChunk, z = z0() + rng.next() * kChunk;
        const float acc = rng.next();
        const uint32_t pick = rng.nextU();
        const float su = rng.next(), tu = rng.next(), rot = rng.next() * PI * 2, t1 = rng.range(-0.2f, 0.2f),
                    t2 = rng.range(-0.2f, 0.2f), farU = rng.next();
        float patch = clusterDensity(r, x, z);
        if (woodland) {
            if (sf.blade && sf.coverMid[0]) patch = coverPatch(patch, trailStudy::weight(gen->seed(),x,z),x,z);
            patch = verge.density(patch, x, z);
        }
        const float dense = patch * siteFactor(r, x, z) * trailFactor(r, x, z);
        const Ground g = gen->ground(x, z);
        float w = g.mix.weight(biome);
        if (acc >= w * dense) continue;
        if (g.h < kSeaLevel + 0.3f || g.river > 0.05f) continue;
        if (r.nearWater > 0 && shoreDistance(x, z) > r.nearWater) continue;
        bool inside = false;
        for (const auto& s : near) {
            float d = std::hypot(x - s.x, z - s.z);
            // grass may grow in a village's yards; nothing else does
            if (d < s.radius * (sf.small ? (s.kind == StructureKind::CITY ? 1.05f : 0.35f) : 1.15f)) inside = true;
        }
        if (inside) continue;
        if (!r.onPath && streetDistance(x, z) < 1.4f + r.keepOut) continue;
        if (blocked(x, z, r.keepOut)) continue;
        bool nearKeep = false;
        for (const auto& k : scatterKeep_)
            if (std::hypot(x - k.x, z - k.z) < k.r + r.keepOut) { nearKeep = true; break; }
        if (nearKeep) continue;
        placeScatterItem(c, r, sf, x, z, g, pick, su, tu, rot, t1, t2, farU);
    }
}

// Places one scatter item: the mesh pick (full / mid / far), the seating on the ground, the batch
// targets and the per-instance cull distance. False = the ground or the pak turned it down.
bool World::placeScatterItem(BuildContext& c, const ScatterRule& r, const ScatterFamily& sf, float x, float z,
                             const Ground& g, uint32_t pick, float su, float tu, float rot, float t1, float t2,
                             float farU) {
    const std::string& f = r.family;
    const bool small = sf.small, clut = sf.clutter, blade = sf.blade;
    const bool matchedTree = f == "af_oak_" || f == "af_pine_";
    const bool useFar = !sf.far.empty() && (lod > 0 || blade);
    // These trees use the same full variant for placement and footprint at every detail level.
    // Other families retain their independent far pick (and far footprint).
    const auto& far = !sf.lowFar.empty() && lowWoodlandCover(x, z) ? sf.lowFar : sf.far;
    const PakMesh& m = useFar && !matchedTree ? *far[(uint32_t)(farU * 1000) % far.size()]
                                              : *sf.full[pick % sf.full.size()];
    const PakMesh* drawM = &m;
    if (matchedTree && (lod > 0 || detail == CHUNK_MID)) {
        const std::string base = f.back() == '_' ? f : f + "_";
        if (m.name.size() > base.size() && m.name.compare(0, base.size(), base) == 0 &&
            m.name.find_first_not_of("0123456789", base.size()) == std::string::npos)
            if (const PakMesh* mm = c.meshes.find(base + (lod > 0 ? "far_" : "mid_") + m.name.substr(base.size())))
                drawM = mm;
    } else if (detail == CHUNK_MID && !useFar && !small && !clut) {
        // Existing mid-detail selection for all other trees stays unchanged.
        const std::string base = f.back() == '_' ? f : f + "_";
        if (m.name.size() > base.size() && m.name.compare(0, base.size(), base) == 0)
            if (const PakMesh* mm = c.meshes.find(base + "mid_" + m.name.substr(base.size()))) drawM = mm;
    }
    float s = lerpf(r.sMin, r.sMax, su) * (blade ? grassHeightScale(x, z) : 1.f);
    Vec3 tint = lerp(r.tintLo, r.tintHi, tu);
    if (blade && r.family == "grass_l") tint = tint * meadowHue(x, z, farU);
    float y = g.h;
    if (!small) {
        // seat it on the lowest ground under its footprint; too steep: skip it
        const float fr = footprint(m) * s * 0.7f;
        float lo = y, hi = y;
        for (int k = 0; k < 8; ++k) {
            float ang = k * (PI / 4);
            float h = height(x + std::cos(ang) * fr, z + std::sin(ang) * fr);
            lo = std::min(lo, h);
            hi = std::max(hi, h);
        }
        if (hi - lo > std::max(0.6f, fr * 0.9f)) return false;
        y = std::min(y, lo + 0.04f);
    }
    if (!small && !clut && r.collide > 0) scatterKeep_.push_back({x, z, footprint(m) * s * 0.5f});
    // where this item's triangles go: ground cover to the grass batch, clutter to the clutter batches,
    // everything else to foliage/opaque. Far clutter joins the skyline batches, because the clutter
    // batches are gated by kClutterFar and would never be drawn for a far chunk.
    const bool farClut = sf.farClutter;
    cutoutTarget_ = blade ? &blades : small ? &grass : (clut && !farClut) ? &clutterCut : &foliage;
    opaqueTarget_ = blade ? &blades : (small || clut) && !farClut ? &clutter : &opaque;
    struct Restore {
        World& w;
        ~Restore() { w.cutoutTarget_ = &w.foliage; w.opaqueTarget_ = &w.opaque; }
    } restore{*this};
    Mat4 xf = Mat4::translation({x, y - r.sink * s, z}) * Mat4::rotY(rot);
    if (!lod && r.tilt) xf = xf * Mat4::rotX(t1) * Mat4::rotZ(t2);
    Vec3 scale{s,s,s};
    if (blade || startsWith(f, "fern_") || startsWith(f, "mkfern_")) {
        scale = understoryShape(f == "grass_forest_", f == "fern_forest_", winterCover(g), tint) * s;
        if (f == "grass_forest_" || f == "fern_forest_") {
            const float bed = trailStudy::weight(gen->seed(), x, z);
            if (bed > 0.f) {
                tint = tint * trailStudy::plantPigment(blade ? bed : bed*.5f, trailStudy::dryPatch(x,z));
                if (blade) scale = scale * trailStudy::tuftScale(bed);
            }
        }
    }
    xf = xf * Mat4::scale(scale);
    if (sf.kitFamily>=0 && trailStudy::weight(gen->seed(),x,z)>.15f) {
        // Visual choice only. The existing candidate still owns the seating, keep-out
        // and collision radius. Leave some ferns; do not introduce a flower scatter pass.
        int id=-1; bool low=sf.kitFamily==1;
        if (sf.kitFamily==0) id=int(pick%3);
        if (sf.kitFamily==1) { const int v=int(pick%9); id=v<4?3:v==4?4:v==5?8:-1; }
        if (sf.kitFamily==2) id=5;
        if (sf.kitFamily==3) id=(f=="log")?7:6;
        if (id>=0) {
            const auto suffix=std::to_string(id);
            std::array<const PakMesh*,3> levels{c.meshes.find("kit_near_"+suffix),c.meshes.find("kit_mid_"+suffix),c.meshes.find("kit_imp_"+suffix)};
            if (levels[0] && levels[1] && levels[2]) {
#ifdef ASH_KIT_AUDIT
                std::printf("KITROOT %d %d %d %d %.4f %.4f\n",detail,cx,cz,id,x,z);
#endif
                if (low) xf=Mat4::translation({x,y-r.sink*s,z})*Mat4::rotY(rot)*Mat4::scale({s,s,s});
                bool plant=low || id==5;
                if (lod) appendMesh(foliage,*levels[2],xf,tint,r.wind);
                else {
                    float farD=low?lerpf(22.f,45.f,std::sqrt(farU)):lerpf(40.f,65.f,farU)+10.f*std::min(s,1.5f);
                    kitBuild_.push_back({levels,xf,tint,r.wind,uint8_t(std::lround(farD*.5f)),low,plant});
                    if (r.collide>0) addCircle(x,z,footprint(m)*s*r.collide);
                }
                return true;
            }
        }
    }
    if (sf.coverCard[0] && trailStudy::weight(gen->seed(),x,z) > .15f) {
        const int idx = blade ? trailStudy::coverHabit(x,z,pick) : int(pick % 3);
        if (sf.coverMid[idx] && sf.coverCard[idx]) {
            const auto fade = uint8_t(std::lround(lerpf(22.f,44.f,std::sqrt(farU))*.5f));
            if (blade) xf = xf * Mat4::scale(trailStudy::habitScale(idx));
            studyCoverItems_.push_back({sf.coverMid[idx],sf.coverCard[idx],xf,tint,r.wind,fade});
            return true; // small plants only: no collider or keep-out
        }
    }
    // Fractal trees (HIGH): recursive templates replace the pack mesh at every
    // tier. Seating, keep-out and collider above already used the pack mesh's
    // footprint; templates are sized to the same heights. The job snapshot
    // (`fractal`) decides, so a chunk can never mix pack and fractal mid-build.
    if (this->fractal && isFractalFamily(f)) {
        FractalLayers fl{c.L.barkOak, c.L.barkPine, c.L.barkRedwood, c.L.barkPalm, c.L.barkCherry, c.L.barkCharred,
                         c.L.leafClump, c.L.pineClump, c.L.pineSnow, c.L.cherryClump, c.L.tropicFrond};
        ensureFractalTrees(f, fl, &c.tex);
        const int tier = lod > 0 ? 2 : detail == CHUNK_MID ? 1 : 0;
        const int variant = (int)(pick % (uint32_t)std::max(1, fractalVariantCount(f)));
        const FractalPair pr = fractalPair(f, variant, tier);
        if (pr.bark) {
            appendMesh(opaque, *pr.bark, xf, tint, r.wind);
            if (pr.leaves) appendMesh(foliage, *pr.leaves, xf, tint, r.wind);
            if (r.collide > 0) addCircle(x, z, footprint(m) * s * r.collide);
            return true;
        }
        // No template (unreachable today: the trunk always emits): fall
        // through to the pack path rather than returning a placed-nothing.
    }
    // Keep the original seed, acceptance, scale, seating and keep-outs above. Select the fir's
    // *visual* suffix from the full pick, not the independent farU placement footprint.
    if (!c.meshes.treeParts.empty() && (matchedTree || f == "fir_")) {
        const auto& name = sf.full[pick % sf.full.size()]->name;
        const auto suffix = name.substr(f.size());
        const auto& parts = c.meshes.treeParts;
        // The leaf-only alternate changes neither the root nor the source mesh used
        // for seating and collision. Select by tree location, not camera or LOD.
        const char* studyFamily = nullptr;
        const bool useStudyCrown = f == "af_oak_" ? trailStudy::oakStand(gen->seed(),x,z)
                                                  : trailStudy::weight(gen->seed(),x,z) > .15f;
        if (matchedTree && useStudyCrown)
            studyFamily = f == "af_oak_" ? "study_oak_" : "study_pine_";
        // Budget far trees are the matched whole-tree silhouettes over the local landscape,
        // not just the little ground-cover patch. Test the root (chunks can cross the edge).
        // Use the same far representation in static chunks and in streamed group ranges.
        const bool budgetRoot = balancedBudget && trailStudy::budgetArea(gen->seed(), x, z);
        auto tierFor = [&](TreeTier tier) {
            if (tier == TREE_FAR && (useStudyCrown || budgetRoot)) {
                if (const auto* card = c.meshes.find("imp_"+f+suffix))
                    return DrawTreeTier{nullptr,card};  // whole silhouette, including the trunk
            }
            // The lighter pine is still a 3D mesh, not a close billboard. Outside the tip study,
            // use the authored coarse bark AND its matching needles (32 boughs). Study crowns
            // retain all 61 bough tips even at their coarsest, so keep the supporting mid bark.
            const bool lightPine = budgetRoot && tier == TREE_MID && f == "af_pine_";
            constexpr const char* levels[] = {"", "mid_", "far_"};
            const char* wood = levels[lightPine && !studyFamily ? TREE_FAR : tier];
            const char* leaves = levels[lightPine ? TREE_FAR : tier];
            const auto& src = parts.at(f + wood + suffix);
            const auto* crown = studyFamily ? c.meshes.find(std::string(studyFamily) + leaves + suffix) : nullptr;
            return DrawTreeTier{&src.bark, crown ? crown : &src.leaves};
        };
        if (lod) {
            const auto far = tierFor(TREE_FAR);
            if (far.bark) appendMesh(opaque, *far.bark, xf, tint, r.wind);
            appendMesh(foliage, *far.leaves, xf, tint, r.wind);
            ++staticFarTrees;
        } else {
            const int gx = std::clamp((int)std::floor((x - x0()) / kCell), 0, kTreeSide-1);
            const int gz = std::clamp((int)std::floor((z - z0()) / kCell), 0, kTreeSide-1);
            const int group = gz * kTreeSide + gx;
            if (balancedBudget && !budgetRoot) keepTreeBands_[group] = true;
            treeBuild_[group].push_back({{tierFor(TREE_FULL), tierFor(TREE_MID), tierFor(TREE_FAR)}, xf, tint, r.wind});
            ++treeCount[group];
            if (r.collide > 0) addCircle(x, z, footprint(m) * s * r.collide);
        }
        return true;
    }
    if (lod > 0) {
        if (!matchedTree && sf.far.empty()) return false;
        place(*drawM, xf, c.L, tint, r.wind);
        return true;
    }
    const size_t g0 = grass.verts.size(), c0 = clutter.verts.size(), k0 = clutterCut.verts.size(),
                 b0 = blades.verts.size();
    place(*drawM, xf, c.L, tint, r.wind);
    if (blade) {
        // blades reach further than a card clump: their silhouette is thin, so they never bleed
        // much fill; the per-instance cull still thins them with distance.
        float farD = lerpf(22.f, 44.f, std::sqrt(farU));
        uint8_t a = (uint8_t)std::lround(clampf(farD * 0.5f, 1.f, 255.f));
        for (size_t v = b0; v < blades.verts.size(); ++v) blades.verts[v].a = a;
    }
    if (small || clut) {
        // Tall seed-head grass and reeds carry the silhouette farthest; ferns next; short grass last.
        const bool tall = startsWith(f, "tallgrass_") || startsWith(f, "reed_") || startsWith(f, "beachgrass_") ||
                          startsWith(f, "mkgrass");
        const bool fern = startsWith(f, "fern_") || startsWith(f, "monstera_") || startsWith(f, "giantfern_") ||
                          startsWith(f, "mkfern_");
        float farD = small
            ? (tall ? lerpf(30.f, 55.f, std::sqrt(farU))
                    : fern ? lerpf(22.f, 45.f, std::sqrt(farU))
                           : lerpf(16.f, 38.f, std::sqrt(farU)))
            : lerpf(40.f, 65.f, farU) + 10.f * std::min(s, 1.5f);
        uint8_t a = (uint8_t)std::lround(clampf(farD * 0.5f, 1.f, 255.f));
        for (size_t v = g0; v < grass.verts.size(); ++v) grass.verts[v].a = a;
        for (size_t v = c0; v < clutter.verts.size(); ++v) clutter.verts[v].a = a;
        for (size_t v = k0; v < clutterCut.verts.size(); ++v) clutterCut.verts[v].a = a;
    }
    if (r.collide > 0) addCircle(x, z, footprint(m) * s * r.collide);
    return true;
}


// The guaranteed core of a vista site (plan Task 3): the recipe names the composition, so its families
// are placed outright instead of being left to chance - the uniform scatter only has to thicken around
// them (siteFactor). Candidates come from VistaSite::seed alone, never from this chunk's state, so every
// chunk that reaches a site builds the same list and places exactly the items that fall inside it: no
// duplicates across a border and no border-dependent compositions.
void World::placeSiteCores(BuildContext& c, const std::vector<VistaSite>& sites) {
    // One element of a composition: the families it may draw from, in preference order - the MegaKit
    // lush kit first (the spec's reference render), then the shipped equivalent, so a site reads as a
    // composed place with either pak - each with the scale range and collider that suit it. The rocks
    // prefer `boulder` over `rock_moss_` because it is a skyline family: the anchor of a vista stays
    // readable past the clutter cull.
    struct Kind {
        const char* family;
        float sMin, sMax, collide;
    };
    static const Kind kRock[] = {{"mkrock_", 1.5f, 3.0f, 0.6f}, {"boulder", 1.4f, 2.4f, 0.7f},
                                 {"rock_moss_", 0.9f, 1.5f, 0.6f}};
    static const Kind kFern[] = {{"mkfern_", 0.8f, 1.3f, 0.f}, {"fern_", 0.9f, 1.4f, 0.f},
                                 {"giantfern_", 0.5f, 0.8f, 0.f}};
    static const Kind kUnder[] = {{"mushroom_", 0.8f, 1.6f, 0.f}, {"sage_", 0.4f, 0.7f, 0.f}};
    static const Kind kFlowerA[] = {{"flower3_", 1.4f, 2.1f, 0.f}, {"sage_", 0.7f, 1.1f, 0.f}};
    static const Kind kFlowerB[] = {{"flower4_", 1.3f, 1.9f, 0.f}, {"tallgrass_", 0.9f, 1.3f, 0.f}};
    static const Kind kClover[] = {{"clover_", 1.0f, 1.8f, 0.f}, {"grass_", 1.1f, 1.7f, 0.f}};
    static const Kind kBush[] = {{"mkbush_", 0.8f, 1.3f, 0.f}, {"mkbushau_", 0.8f, 1.3f, 0.f},
                                 {"bush_", 1.0f, 1.6f, 0.f}, {"scrub_", 0.7f, 1.1f, 0.f}};
    static const Kind kGroveGreen[] = {{"af_oak_", 1.0f, 1.35f, 0.7f}, {"oak_", 0.85f, 1.15f, 0.7f},
                                       {"acacia_", 0.7f, 0.95f, 0.7f}};
    static const Kind kGroveColour[] = {{"mkred_", 0.95f, 1.2f, 0.7f}, {"mkorange_", 0.95f, 1.2f, 0.7f},
                                        {"mkgold_", 0.95f, 1.2f, 0.7f}, {"cherry_", 0.9f, 1.2f, 0.7f}};

    // A candidate placement. Every field is drawn from the site seed before any chunk state is looked
    // at, so all four chunks that reach a site build the same list and each places exactly the items
    // that fall inside it: nothing is doubled across a border and no composition depends on one.
    struct Cand {
        float x, z, rot, su, tu, t1, t2, farU;
        uint32_t pick;
    };
    for (const VistaSite& s : sites) {
        Rng rng(s.seed);
        const int v = (int)((s.recipe >> 4) & 15u);
        const int biome = gen->biomes(s.x, s.z).top();
        const auto& rules = biomes()[biome].scatter;

        // The rule to place a core family with: the biome's own rule for it when it has one, so the
        // tint, sink, tilt and wind match the meadow the site stands in, under the core's own scale.
        auto ruleFor = [&](const Kind& k) {
            const char* family = k.family;
            if (biomes()[biome].id == "forest") {
                if (std::strcmp(family, "fern_") == 0) family = "fern_forest_";
                else if (std::strcmp(family, "grass_") == 0) family = "grass_forest_";
            }
            ScatterRule r{};
            for (const ScatterRule& b : rules)
                if (b.family == family) { r = b; break; }
            r.family = family;
            r.sMin = k.sMin;
            r.sMax = k.sMax;
            r.collide = k.collide;
            return r;
        };
        // ground worth standing on: inside this chunk, inside the site's footprint, off the trail (a
        // boulder on the road is an obstacle, not a vista) and off anything already claimed
        auto okAt = [&](float x, float z, float pad) {
            if (x < x0() || x > x0() + kChunk || z < z0() || z > z0() + kChunk) return false;
            if (std::hypot(x - s.x, z - s.z) > s.radius + 4.f) return false;
            if (gen->waterDepth(x, z) >= 0.05f || gen->trailDistance(x, z) < 4.f) return false;
            if (blocked(x, z, pad)) return false;
            for (const auto& k : scatterKeep_)
                if (std::hypot(x - k.x, z - k.z) < k.r + 0.5f) return false;
            return true;
        };
        // place up to `want` of the candidates through the first family this pak can draw
        auto put = [&](const Kind* kinds, size_t nKind, const std::vector<Cand>& cs, int want) {
            for (size_t i = 0; i < nKind; ++i) {
                const ScatterRule r = ruleFor(kinds[i]);
                const ScatterFamily sf = scatterFamily(c, r);
                if (sf.empty()) continue;  // no such family in this pak (or none it draws at this lod)
                int placed = 0;
                for (const Cand& cd : cs) {
                    if (placed >= want) return;
                    if (!okAt(cd.x, cd.z, r.collide > 0.f ? 0.35f : 0.05f)) continue;
                    const Ground g = gen->ground(cd.x, cd.z);
                    if (g.h < kSeaLevel + 0.3f || g.river > 0.05f) continue;
                    if (placeScatterItem(c, r, sf, cd.x, cd.z, g, cd.pick, cd.su, cd.tu, cd.rot, cd.t1, cd.t2,
                                         cd.farU))
                        ++placed;
                }
                return;
            }
        };
        // `n` candidates on an arc: centre azimuth a0 +- aSpread, radius r0 +- rSpread
        auto ring = [&](int n, float a0, float aSpread, float r0, float rSpread, std::vector<Cand>& out) {
            out.clear();
            out.reserve((size_t)n);
            for (int i = 0; i < n; ++i) {
                const float a = a0 + rng.range(-aSpread, aSpread);
                const float rad = r0 + rng.range(-rSpread, rSpread);
                out.push_back({s.x + std::cos(a) * rad, s.z + std::sin(a) * rad, rng.range(0.f, 2 * PI),
                               rng.next(), rng.next(), rng.range(-0.2f, 0.2f), rng.range(-0.2f, 0.2f),
                               rng.next(), (uint32_t)(v + i)});
            }
        };
        // ...or `n` candidates around points taken from another element's list (ferns at a rock's feet)
        auto around = [&](int n, const std::vector<Cand>& at, float rMin, float rMax, std::vector<Cand>& out) {
            out.clear();
            out.reserve((size_t)n);
            for (int i = 0; i < n; ++i) {
                const Cand& p = at[(size_t)i % at.size()];
                const float a = rng.range(0.f, 2 * PI), rad = rng.range(rMin, rMax);
                out.push_back({p.x + std::cos(a) * rad, p.z + std::sin(a) * rad, rng.range(0.f, 2 * PI),
                               rng.next(), rng.next(), rng.range(-0.2f, 0.2f), rng.range(-0.2f, 0.2f),
                               rng.next(), (uint32_t)(v + i)});
            }
        };

        std::vector<Cand> rocks, cs;
        if (s.recipe & 1u) {
            // the boulder group: 2-3 hero rocks within 6 m of the centre, ferns and mushrooms at their feet
            const int nRock = 2 + (int)(rng.next() * 1.5f);
            ring(nRock * 4, rng.range(0.f, 2 * PI), PI, 3.f, 3.f, rocks);
            put(kRock, countOf(kRock), rocks, nRock);
            const int nFern = 5 + (int)(rng.next() * 3.f);
            around(nFern * 4, rocks, 0.8f, 3.2f, cs);
            put(kFern, countOf(kFern), cs, nFern);
            const int nUnder = 2 + (int)(rng.next() * 2.f);
            around(nUnder * 4, rocks, 0.6f, 2.4f, cs);
            put(kUnder, countOf(kUnder), cs, nUnder);
        }
        if (s.recipe & 2u) {
            // the drift: 10-14 flowers and 3-5 clover in an 8 m band on the azimuth the seed picked
            const int n = 10 + (int)(rng.next() * 5.f);
            const float az = (135.f + rng.range(-30.f, 30.f)) * PI / 180.f;
            ring(n * 3, az, 0.55f, 8.f, 4.f, cs);
            put(kFlowerA, countOf(kFlowerA), cs, (n * 2) / 3);
            ring(n * 3, az + 0.4f, 0.55f, 9.f, 4.f, cs);
            put(kFlowerB, countOf(kFlowerB), cs, n - (n * 2) / 3);
            const int nClover = 3 + (int)(rng.next() * 3.f);
            ring(nClover * 4, az + PI, 1.2f, 9.f, 5.f, cs);
            put(kClover, countOf(kClover), cs, nClover);
        }
        if (s.recipe & 4u) {
            // the grove edge: 3-5 trees on a flank arc with 4-6 bushes under them. The variant splits
            // the sites between a green grove and a coloured one, so no two sites read the same.
            const bool colour = (v & 1) != 0;
            const int n = 3 + (int)(rng.next() * 3.f);
            const float arc = rng.range(0.f, 2 * PI);
            std::vector<Cand> trees;
            ring(n * 4, arc, 1.0f, s.radius * 0.72f, s.radius * 0.18f, trees);
            if (colour) put(kGroveColour, countOf(kGroveColour), trees, n);
            else put(kGroveGreen, countOf(kGroveGreen), trees, n);
            const int nBush = 4 + (int)(rng.next() * 3.f);
            around(nBush * 4, trees, 1.5f, 5.f, cs);
            put(kBush, countOf(kBush), cs, nBush);
        }
    }
}

void World::buildStructures(BuildContext& c) {
    std::vector<Structure> near;
    gen->structuresNear(x0() + kChunk / 2, z0() + kChunk / 2, kChunk * 0.75f, near);
    std::vector<Piece> pieces;
    for (const Structure& s : near) {
        pieces.clear();
        layoutStructure(s, *gen, pieces);
        for (const Piece& p : pieces)
            if (p.type == Piece::STREET) streets_.push_back({{p.x, p.c > 0 ? p.c : 1.6f, p.z}, {p.a, 0, p.b}});
        uint32_t n = 0;
        for (const Piece& p : pieces) {
            n++;
            if (!owns(p.x, p.z) || (lod > 0 && !p.landmark)) continue;
            c.rng = Rng(hash4(s.seed, n, 3, 7));
            buildPiece(c, p, s);
            if (p.type == Piece::PERSON && !people.empty() && people.back().key.empty()) {
                auto& who = people.back();
                who.key = std::to_string((long long)s.id) + ":" + std::to_string(n);
                who.role = p.role;
                who.place = s.name;
                who.kind = structureKindName(s.kind);
                who.biome = s.biome;
            }
        }
    }
}

void World::build(const WorldGen& g, int chunkX, int chunkZ, int detail, const TexturePak& tex, const MeshPak& meshes,
                  bool balancedBudget, bool fractal) {
    *this = World();
    cutoutTarget_ = &foliage;  // the copy above took the temporary's addresses
    opaqueTarget_ = &opaque;
    gen = &g;
    this->fractal = fractal;
    cx = chunkX;
    cz = chunkZ;
    this->detail = detail;
    this->balancedBudget = balancedBudget;
    lod = detail == CHUNK_FAR ? 1 : 0;
    BuildContext c{tex, meshes, {}, Rng(hash4(g.seed(), (uint32_t)cx, (uint32_t)cz, 1))};
    auto L = [&](const char* n) {
        int i = tex.find(n);
        if (i < 0) ASH_LOGE("texture %s missing", n);
        return std::max(0, i);
    };
    c.L.flat = L("flat"); c.L.soft = L("soft"); c.L.plaster = L("plaster"); c.L.beam = L("beam");
    c.L.planks = L("planks"); c.L.shingles = L("shingles"); c.L.stone = L("stone_wall");
    c.L.path = L("path_dirt"); c.L.sandstone = L("sandstone");
    c.L.barkPine = L("bark_pine"); c.L.barkOak = L("bark_oak"); c.L.ruin = L("ruin_wall");
    c.L.linen = std::max(0, tex.find("linen")); c.L.wool = std::max(0, tex.find("wool"));
    c.L.leather = std::max(0, tex.find("leather"));
    // Fractal slices via the one shared resolver, so chunk builds and the
    // Engine prewarm can never bake different layers.
    {
        FractalLayers fl = resolveFractalLayers(tex);
        c.L.barkOak = fl.barkOak; c.L.barkPine = fl.barkPine;
        c.L.barkRedwood = fl.barkRedwood; c.L.barkPalm = fl.barkPalm;
        c.L.barkCherry = fl.barkCherry; c.L.barkCharred = fl.barkCharred;
        c.L.leafClump = fl.leafClump; c.L.pineClump = fl.pineClump;
        c.L.pineSnow = fl.pineSnow; c.L.cherryClump = fl.cherryClump;
        c.L.tropicFrond = fl.tropicFrond;
    }
    for (const auto& l : tex.layers) c.L.cutout.push_back(l.cutout);

    {
        GeoDetailScope scope(detail == CHUNK_MID ? GEO_SIMPLE : GEO_FULL);
        StructureBudgetScope structureScope(balancedBudget);
        buildStructures(c);  // structures first: they claim space and colliders
    }
    // which biomes reach into this chunk
    std::vector<int> present;
    for (int j = 0; j <= 4; ++j)
        for (int i = 0; i <= 4; ++i) {
            BiomeMix m = g.biomes(x0() + i * kChunk / 4, z0() + j * kChunk / 4);
            for (int k = 0; k < m.n; ++k)
                if (std::find(present.begin(), present.end(), m.id[k]) == present.end()) present.push_back(m.id[k]);
        }
    std::sort(present.begin(), present.end());
    std::vector<Structure> near;
    g.structuresNear(x0() + kChunk / 2, z0() + kChunk / 2, kChunk * 0.75f, near);
    // The vista sites reaching into this chunk: the scatter affinity factors and the guaranteed cores
    // both work from this one list, so every pass in the build sees the same sites.
    sites_.clear();
    g.vistasNear(x0() + kChunk / 2, z0() + kChunk / 2, kChunk * 0.71f + VistaSite::kMaxRadius, sites_);
    // big things first (trees claim space before clutter), in a stable order
    for (int pass = 0; pass < 2; ++pass)
        for (int b : present) {
            const auto& rules = biomes()[b].scatter;
            for (int ri = 0; ri < (int)rules.size(); ++ri) {
                bool big = !isSmall(rules[ri].family) && !isClutter(rules[ri].family);
                if (big == (pass == 0)) scatter(c, rules[ri], b, ri, near);
            }
        }
    placeSiteCores(c, sites_);  // what a site's recipe guarantees, after the scatter claimed its space
    const size_t surfaceStart = makeTerrain(c);
    makeTrails(c);  // the ribbons, junction discs and stones the wear band ties into
    if (lod == 0 && !people.empty()) nav_.build(*this, streets_, terrain.verts.data() + surfaceStart);
    if (lod == 0) {
        // wildlife: deterministic animals per near chunk, off the water and outside settlements
        Rng rng(hash4(g.seed(), (uint32_t)cx, (uint32_t)cz, 7));
        const int want = 1 + (rng.next() < 0.75f ? 1 : 0) + (rng.next() < 0.35f ? 1 : 0);
        bool placedHorse = false;
        for (int i = 0; i < want; ++i) {
            for (int tries = 0; tries < 8; ++tries) {
                float x = x0() + 4.f + rng.range(0, kChunk - 8.f);
                float z = z0() + 4.f + rng.range(0, kChunk - 8.f);
                if (g.waterDepth(x, z) >= 0.15f) continue;
                bool inSettlement = false;
                for (const auto& s : near)
                    if (std::hypot(x - s.x, z - s.z) < s.radius * 1.15f) { inSettlement = true; break; }
                if (inSettlement) continue;
                const std::string& id = biomes()[g.biomes(x, z).top()].id;
                float r = rng.next();
                const char* mesh = "rabbit";
                // at most one horse in a grassy chunk so there is one to ride nearby without crowding wildlife
                if (!placedHorse && (id == "plains" || id == "forest" || id == "cherry" || id == "savanna") &&
                    rng.next() < 0.35f) {
                    if (!c.meshes.find("horse")) continue;
                    addCharacter(c, "horse", x, z, rng.range(0, 2 * PI));
                    placedHorse = true;
                    break;
                }
                if (id == "plains" || id == "forest" || id == "cherry" || id == "savanna")
                    mesh = r < 0.15f ? "wolf" : (r < 0.45f ? "deer" : (r < 0.62f ? "boar" : (r < 0.85f ? "rabbit" : "crow")));
                else if (id == "jungle" || id == "swamp")
                    mesh = r < 0.45f ? "boar" : (r < 0.80f ? "rabbit" : "crow");
                else if (id == "redwood" || id == "mountains" || id == "snowy_mountains" || id == "snowfields")
                    mesh = r < 0.25f ? "wolf" : (r < 0.65f ? "deer" : (r < 0.88f ? "rabbit" : "crow"));
                else if (id == "desert" || id == "badlands" || id == "wastes" || id == "beach")
                    mesh = r < 0.5f ? "crow" : "rabbit";
                if (!c.meshes.find(mesh)) continue;
                addCharacter(c, mesh, x, z, rng.range(0, 2 * PI));
                break;
            }
        }
    }
    const float cell = lod == 0 ? kCell : kChunk;
    if(balancedBudget && lod==0){
        buildCasterLod(opaque,budgetCasters,.85f);buildCasterLod(clutter,budgetCasters,.55f);
        sortCells(budgetCasters,casterCells,kCell);
    }
    sortCells(opaque, opaqueCells, cell);
    sortCells(foliage, foliageCells, cell);
    finishTreeGroups();
    sortCells(terrain, terrainCells, cell);
    sortCells(grass, grassCells, cell);
    sortCells(blades, bladeCells, cell);
    finishStudyCover();
    sortCells(clutter, clutterCells, cell);
    sortCells(clutterCut, clutterCutCells, cell);
    finishKit();
    for (const auto* cells : {&opaqueCells, &foliageCells, &terrainCells, &grassCells, &bladeCells, &clutterCells, &clutterCutCells})
        for (const auto& cl : *cells) {
            lo = {std::min(lo.x, cl.lo.x), std::min(lo.y, cl.lo.y), std::min(lo.z, cl.lo.z)};
            hi = {std::max(hi.x, cl.hi.x), std::max(hi.y, cl.hi.y), std::max(hi.z, cl.hi.z)};
        }
    for (const auto& v : water.verts) {
        lo = {std::min(lo.x, v.px), std::min(lo.y, v.py), std::min(lo.z, v.pz)};
        hi = {std::max(hi.x, v.px), std::max(hi.y, v.py), std::max(hi.z, v.pz)};
    }
}

// Dense carpet around the player: a jittered grid of tufts, built on a worker (the per-chunk scatter
// cannot go this dense without tens of MB per chunk). ~150 blades/m^2 inside the ring, then the normal
// chunk grass and the ground take over at the edge.
void buildGrassRing(const WorldGen& g, const MeshPak& meshes, float x, float z, float radius, uint32_t seed,
                    MeshBuilder& out) {
    const int b = g.biomes(x, z).top();
    const ScatterRule* rule = nullptr;
    for (const auto& r : biomes()[b].scatter)
        if (startsWith(r.family, "grass_") || startsWith(r.family, "snowgrass_")) { rule = &r; break; }
    if (!rule) return;
    const auto fam = meshes.family(rule->family);
    if (fam.empty()) return;
    const bool woodland = rule->family == "grass_forest_";
    const auto low = woodland ? meshes.family("grass_forest_low_") : std::vector<const PakMesh*>{};
    const auto mixed = woodland && trailStudy::mixedGrass ? meshes.family("study_tuft_") : std::vector<const PakMesh*>{};
    const auto thin = woodland ? meshes.family("grass_forest_far_") : std::vector<const PakMesh*>{};
    const auto lowThin = woodland ? meshes.family("grass_forest_low_far_") : std::vector<const PakMesh*>{};
    WoodlandVerge verge;
    if (woodland) verge.gather(g, x, z, radius);
    // villages, cities and outposts own their ground (streets included): the ring stays out of them
    std::vector<Structure> near;
    g.structuresNear(x, z, radius + 80.f, near);
    const float spacing = 0.26f;  // ~15 tufts/m^2; the meshes carry 11-14 blades each
    // a world-space grid, hashed per cell: walking re-centres the ring without reshuffling the grass
    const int n = (int)std::ceil(radius / spacing) + 1;
    const int gx0 = (int)std::floor(x / spacing), gz0 = (int)std::floor(z / spacing);
    for (int iz = gz0 - n; iz <= gz0 + n; ++iz)
        for (int ix = gx0 - n; ix <= gx0 + n; ++ix) {
            Rng rng(hash4(seed, (uint32_t)ix, (uint32_t)iz, 0x6a09e667u));
            const float px = (ix + rng.range(-0.5f, 0.5f)) * spacing;
            const float pz = (iz + rng.range(-0.5f, 0.5f)) * spacing;
            const float d = std::hypot(px - x, pz - z);
            if (d > radius) continue;
            // density falls off with radius: the same tuft count reaches further and hands over to the
            // chunk scatter gradually, instead of stopping at a visible ring
            // A *constant* keep, so a cell that exists stays the same cell as you walk: the rim is
            // faded by scale in the vertex shader instead of by a keep-test whose threshold moves
            // with the player, which used to switch tufts on at full height out of nowhere.
            if (rng.next() > 0.6f) continue;
            // Same patchiness as the chunk scatter (see clusterDensity), so the thick and bare
            // patches line up across the handover. A second, 3 m noise breaks up the near carpet:
            // the meadow-scale field alone is wider than the whole ring, so up close it reads even.
            float density = clusterDensity(*rule, px, pz);
            const float mixBed = mixed.size()==3 ? trailStudy::weight(seed,px,pz) : 0.f;
            if (woodland) density = verge.density(coverPatch(density,mixBed,px,pz), px, pz);
            const float dens = density * (0.55f + 0.45f * fbm(px * 0.33f, pz * 0.33f));
            if (rng.next() >= dens) continue;
            bool inside = false;
            for (const auto& st : near)
                if (std::hypot(px - st.x, pz - st.z) < st.radius) { inside = true; break; }
            if (inside) continue;
            const Ground gr = g.ground(px, pz);
            if (gr.h < kSeaLevel + 0.3f || gr.river > 0.05f) continue;
            const bool lowHabit = !low.empty() && lowWoodlandCover(px, pz);
            const auto& full = lowHabit ? low : fam;
            const auto& coarse = lowHabit ? lowThin : thin;
            // The coarse authored tufts keep the landmark blades, their positions and wind
            // phases. Interleave both meshes over a few metres instead of switching an annulus
            // of tufts together. Placement and colour use exactly the same RNG stream.
            const uint32_t pick = rng.nextU();
            const float transition = 2.f + 4.f * float(pick >> 16) / 65535.f;
            const auto& habit = (d > transition && coarse.size() == full.size()) ? coarse : full;
            const int species = mixBed > .15f ? trailStudy::coverHabit(px,pz,pick) : -1;
            const PakMesh& m = species>=0 ? *mixed[species] : *habit[pick % habit.size()];
            const float s = lerpf(rule->sMin, rule->sMax, rng.next()) * grassHeightScale(px, pz);
            // colour: patches from world-space noise, a per-tuft spread, and the odd dry tuft
            const float patch = fbm(px * 0.12f + 3.f, pz * 0.12f - 7.f);
            Vec3 tint = lerp(rule->tintLo, rule->tintHi, rng.next() * 0.5f + patch * 0.5f);
            tint *= 0.80f + 0.30f * rng.next();
            if (rng.next() < 0.07f) tint = {tint.x * 1.12f, tint.y, tint.z * 0.72f};
            if (rule->family == "grass_l") tint = tint * meadowHue(px, pz, rng.next());
            Vec3 scale = understoryShape(woodland, false, winterCover(gr), tint) * s;
            if (woodland) {
                const float bed = trailStudy::weight(seed, px, pz);
                if (bed > 0.f) {
                    scale = scale * trailStudy::tuftScale(bed);
                    tint = tint * trailStudy::plantPigment(bed, trailStudy::dryPatch(px,pz));
                }
            }
            if (species>=0) scale = scale * trailStudy::habitScale(species);
            const Mat4 xf = Mat4::translation({px, gr.h - rule->sink * s, pz}) * Mat4::rotY(rng.next() * PI * 2) *
                            Mat4::scale(scale);
            const size_t v0 = out.verts.size();
            appendMesh(out, m, xf, tint, rule->wind);
            // blades ignore their UVs: reuse u as the tuft's base height (the vertex shader grows the
            // tuft down to it at the ring rim) and the unused outline width as a "this is a ring tuft"
            // flag, so the fade never touches chunk grass.
            for (size_t i = v0; i < out.verts.size(); ++i) {
                out.verts[i].u = gr.h - rule->sink * s;
                out.verts[i].nw = 127;
            }
        }
    for (auto& v : out.verts) v.a = 120;  // 60 m cull distance (the byte also caps at 510 m)
}

}  // namespace ash

