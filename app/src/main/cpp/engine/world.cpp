#include "world.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <functional>
#include <array>
#include <mutex>
#include <unordered_map>

#include "build_util.h"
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

// Meadow grass hue (PLAINS "grass_l" only): lime by default, turning gold / orange / red where the
// autumn groves stand, like the MegaKit preview. The warm field is the autumn trees' own cluster noise
// (clusterScale 0.03, bias ~0.5), broken into patches by a finer noise.
// Returns a multiplier for the blade's vertex colour (lime tip ~ (168,235,41)).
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

// The rules that make the skyline: placed identically in near and far chunks (far ones use *_far_ meshes).
bool isSmall(const std::string& f) {
    for (const char* p : {"grass_", "snowgrass_", "fern_", "tallgrass_", "reed_", "beachgrass_", "monstera_", "giantfern_",
                          "flower", "clover_",   // MegaKit flower/clover patches: grass-batch cutout clumps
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
        e.h = gen->height(ix * 2.f, iz * 2.f);
    }
    return e.h;
}

float World::cachedHeight(float x, float z) const {
    // the same split as the terrain mesh: each 2 m quad is two triangles along its (i, j)-(i+1, j+1) diagonal
    const float fx = x * 0.5f, fz = z * 0.5f;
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
                       float h, float roofH, uint32_t plasterTint, uint32_t roofTint) {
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
            opaque.add(geoRoundedBox(0.88f, 0.92f, 0.06f, 0.02f), at({wx, wy, faceZ + 0.03f}), lit ? winLit : winDark);
            const float bars[6][4] = {{wx, wy + 0.5f, 1.04f, 0.09f}, {wx, wy - 0.5f, 1.04f, 0.09f},
                                      {wx - 0.5f, wy, 0.09f, 1.04f}, {wx + 0.5f, wy, 0.09f, 1.04f},
                                      {wx, wy, 0.06f, 0.92f},        {wx, wy, 0.92f, 0.06f}};
            for (auto& b : bars) {
                // vertical bars are 1 cm thinner so overlapping front faces are never coplanar (z-fighting)
                Geo bar = geoBox(b[2], b[3], b[3] > b[2] ? 0.07f : 0.08f);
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
    appendMesh(characters, *m, Mat4::identity());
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
        appendMesh(characters, *lod, Mat4::identity());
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
    if (const PakMesh* lod2 = c.meshes.find((std::string(name) + "_lod2").c_str())) {
        p.lod2First = (uint32_t)characters.idx.size();
        appendMesh(characters, *lod2, Mat4::identity());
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
    addCircle(x, z, 0.35f);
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

void World::makeShrine(BuildContext& c, float x, float z, float rot, int ember) {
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
    hasEmber = true;
    emberIndex = ember;
    emberPos = {x, y0 + 2.05f, z};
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

void World::makeTerrain(BuildContext& c) {
    const auto& all = biomes();
    const int step = lod == 0 ? 2 : 4;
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
                tint = tint + lerp(b.tintA, b.tintB, s) * w;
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
}

void World::makeWater(BuildContext& c) {
    // the sea level fills everything below it: the sea, lakes in hollows, river channels. One quad per
    // terrain cell that dips under it (a little beyond the shore: the banks hide the rest).
    const int step = lod == 0 ? 4 : 8;
    const int n = (int)kChunk / step;
    std::vector<float> H((n + 1) * (n + 1)), R((n + 1) * (n + 1));
    for (int j = 0; j <= n; ++j)
        for (int i = 0; i <= n; ++i) {
            Ground gr = gen->ground(x0() + i * step, z0() + j * step);
            H[j * (n + 1) + i] = gr.h;
            R[j * (n + 1) + i] = gr.river;
        }
    Geo g;
    std::vector<int> id((n + 1) * (n + 1), -1);
    auto vert = [&](int i, int j) {
        int k = j * (n + 1) + i;
        if (id[k] >= 0) return (uint32_t)id[k];
        float x = x0() + i * step, z = z0() + j * step;
        id[k] = (int)g.addVertex({x, kSeaLevel, z}, {0, 1, 0}, {x, z});
        g.col.push_back({clampf((kSeaLevel - H[k] + 0.5f) / 3.5f, 0.f, 1.f), clampf(R[k] * 0.3f, 0.f, 1.f), 0.f});
        return (uint32_t)id[k];
    };
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            float lo = std::min({H[j * (n + 1) + i], H[j * (n + 1) + i + 1], H[(j + 1) * (n + 1) + i], H[(j + 1) * (n + 1) + i + 1]});
            if (lo > kSeaLevel + 0.1f) continue;
            uint32_t a = vert(i, j), b = vert(i + 1, j), cc = vert(i + 1, j + 1), d = vert(i, j + 1);
            g.tri(a, d, cc);
            g.tri(a, cc, b);
        }
    if (!g.idx.empty()) water.add(g, Mat4::identity(), mat(std::max(0, c.tex.find("water_ripple")), 0xffffff, 1.f, 0.f, 0.f, 0.f));
}

void World::scatter(BuildContext& c, const ScatterRule& r, int biome, int ruleIndex, const std::vector<Structure>& near) {
    // Ground cover goes to the grass batch and thins out with distance (each clump gets its own cull
    // distance between 12 and 30 m). Clutter (bushes, small rocks, logs, stumps, scrub) goes to the
    // clutter batches and is culled at 35-60 m. Trees, boulders and cacti shape the skyline: they're
    // placed the same way in far chunks, which draw their cheap *_far_ versions. Clutter with a far
    // set (bush_far_, rock_set_far_) is placed in far chunks too, into the skyline batches.
    const std::string& f = r.family;
    const bool small = isSmall(f), clut = !small && isClutter(f);
    // solid thin-blade grass: opaque, two-sided, no cutout (cheap on a fill-bound GPU)
    const bool blade = startsWith(f, "grass_") || startsWith(f, "snowgrass_");
    if (lod > 0 && small) return;
    // the 40-80 m band (CHUNK_MID): undergrowth there is mostly past its own cull distance but would
    // still cost vertex work, so only the grass blades (the meadow's colour) are built
    if (detail == CHUNK_MID && small && !blade) return;
    auto fam = c.meshes.family(f);
    if (fam.empty()) return;
    std::vector<const PakMesh*> far;
    // the chunk scatter is the mid/far field: blades use their wide, fewer-triangle set at any lod,
    // because past a few metres the thin ring blades are sub-pixel and only burn 2x2 quads
    if (lod > 0 || blade) {
        std::string base = f.back() == '_' ? f : f + "_";
        far = c.meshes.family(base + "far_");
    }
    // clutter joins the skyline once it has a "<family>far_" set; without one it still drops out
    if (lod > 0 && clut && far.empty()) return;
    // far clutter draws with the skyline batches: the clutter batches are gated by kClutterFar
    // and would never be drawn for a far chunk
    const bool farClut = lod > 0 && clut;
    cutoutTarget_ = blade ? &blades : small ? &grass : (clut && !farClut) ? &clutterCut : &foliage;
    opaqueTarget_ = blade ? &blades : (small || clut) && !farClut ? &clutter : &opaque;
    struct Restore { World& w; ~Restore() { w.cutoutTarget_ = &w.foliage; w.opaqueTarget_ = &w.opaque; } } restore{*this};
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
        const float dense = clusterDensity(r, x, z);
        const Ground g = gen->ground(x, z);
        float w = g.mix.weight(biome);
        if (acc >= w * dense) continue;
        if (g.h < kSeaLevel + 0.3f || g.river > 0.05f) continue;
        if (r.nearWater > 0 && shoreDistance(x, z) > r.nearWater) continue;
        bool inside = false;
        for (const auto& s : near) {
            float d = std::hypot(x - s.x, z - s.z);
            // grass may grow in a village's yards; nothing else does
            if (d < s.radius * (small ? (s.kind == StructureKind::CITY ? 1.05f : 0.35f) : 1.15f)) inside = true;
        }
        if (inside) continue;
        if (!r.onPath && streetDistance(x, z) < 1.4f + r.keepOut) continue;
        if (blocked(x, z, r.keepOut)) continue;
        bool nearKeep = false;
        for (const auto& k : scatterKeep_)
            if (std::hypot(x - k.x, z - k.z) < k.r + r.keepOut) { nearKeep = true; break; }
        if (nearKeep) continue;
        const bool useFar = !far.empty() && (lod > 0 || blade);
        const PakMesh& m = useFar ? *far[(uint32_t)(farU * 1000) % far.size()]
                                  : *fam[pick % fam.size()];
        // in the 40-80 m band a tree draws its "<family>mid_<n>" version when there is one (same
        // shape, a quarter of the leaf cards); placement still uses the full mesh, so a tree stays
        // exactly where it was when its chunk changes detail
        const PakMesh* drawM = &m;
        if (detail == CHUNK_MID && !useFar && !small && !clut) {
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
            if (hi - lo > std::max(0.6f, fr * 0.9f)) continue;
            y = std::min(y, lo + 0.04f);
        }
        if (!small && !clut && r.collide > 0) scatterKeep_.push_back({x, z, footprint(m) * s * 0.5f});
        if (lod > 0) {
            if (far.empty()) continue;
            place(m, Mat4::translation({x, y - r.sink * s, z}) * Mat4::rotY(rot) * Mat4::scale({s, s, s}), c.L, tint, r.wind);
            continue;
        }
        Mat4 xf = Mat4::translation({x, y - r.sink * s, z}) * Mat4::rotY(rot);
        if (r.tilt) xf = xf * Mat4::rotX(t1) * Mat4::rotZ(t2);
        const size_t g0 = grass.verts.size(), c0 = clutter.verts.size(), k0 = clutterCut.verts.size(),
                     b0 = blades.verts.size();
        place(*drawM, xf * Mat4::scale({s, s, s}), c.L, tint, r.wind);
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

void World::build(const WorldGen& g, int chunkX, int chunkZ, int detail, const TexturePak& tex, const MeshPak& meshes) {
    *this = World();
    cutoutTarget_ = &foliage;  // the copy above took the temporary's addresses
    opaqueTarget_ = &opaque;
    gen = &g;
    cx = chunkX;
    cz = chunkZ;
    this->detail = detail;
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
    for (const auto& l : tex.layers) c.L.cutout.push_back(l.cutout);

    {
        GeoDetailScope scope(detail == CHUNK_MID ? GEO_SIMPLE : GEO_FULL);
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
    // big things first (trees claim space before clutter), in a stable order
    for (int pass = 0; pass < 2; ++pass)
        for (int b : present) {
            const auto& rules = biomes()[b].scatter;
            for (int ri = 0; ri < (int)rules.size(); ++ri) {
                bool big = !isSmall(rules[ri].family) && !isClutter(rules[ri].family);
                if (big == (pass == 0)) scatter(c, rules[ri], b, ri, near);
            }
        }
    makeTerrain(c);
    makeWater(c);
    if (lod == 0) {
        // wildlife: a few deterministic animals per near chunk, off the water and outside settlements
        Rng rng(hash4(g.seed(), (uint32_t)cx, (uint32_t)cz, 7));
        const int want = (rng.next() < 0.35f ? 1 : 0) + (rng.next() < 0.08f ? 1 : 0);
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
                // a horse in every grassy chunk so there is always one to ride nearby
                if ((id == "plains" || id == "forest" || id == "cherry" || id == "savanna") && rng.next() < 0.55f) {
                    if (!c.meshes.find("horse")) continue;
                    addCharacter(c, "horse", x, z, rng.range(0, 2 * PI));
                    break;
                }
                if (id == "plains" || id == "forest" || id == "cherry" || id == "savanna")
                    mesh = r < 0.34f ? "deer" : (r < 0.67f ? "rabbit" : "crow");
                else if (id == "jungle" || id == "swamp")
                    mesh = r < 0.5f ? "boar" : "rabbit";
                else if (id == "redwood" || id == "mountains" || id == "snowy_mountains" || id == "snowfields")
                    mesh = r < 0.2f ? "wolf" : (r < 0.65f ? "deer" : "rabbit");
                else if (id == "desert" || id == "badlands" || id == "wastes" || id == "beach")
                    mesh = r < 0.5f ? "crow" : "rabbit";
                if (!c.meshes.find(mesh)) continue;
                addCharacter(c, mesh, x, z, rng.range(0, 2 * PI));
                break;
            }
        }
    }
    const float cell = lod == 0 ? kCell : kChunk;
    sortCells(opaque, opaqueCells, cell);
    sortCells(foliage, foliageCells, cell);
    sortCells(terrain, terrainCells, cell);
    sortCells(grass, grassCells, cell);
    sortCells(blades, bladeCells, cell);
    sortCells(clutter, clutterCells, cell);
    sortCells(clutterCut, clutterCutCells, cell);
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
    auto fam = meshes.family(rule->family);
    if (fam.empty()) return;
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
            const float dens = clusterDensity(*rule, px, pz) * (0.55f + 0.45f * fbm(px * 0.33f, pz * 0.33f));
            if (rng.next() > dens) continue;
            bool inside = false;
            for (const auto& st : near)
                if (std::hypot(px - st.x, pz - st.z) < st.radius) { inside = true; break; }
            if (inside) continue;
            const Ground gr = g.ground(px, pz);
            if (gr.h < kSeaLevel + 0.3f || gr.river > 0.05f) continue;
            const PakMesh& m = *fam[rng.nextU() % fam.size()];
            const float s = lerpf(rule->sMin, rule->sMax, rng.next()) * grassHeightScale(px, pz);
            // colour: patches from world-space noise, a per-tuft spread, and the odd dry tuft
            const float patch = fbm(px * 0.12f + 3.f, pz * 0.12f - 7.f);
            Vec3 tint = lerp(rule->tintLo, rule->tintHi, rng.next() * 0.5f + patch * 0.5f);
            tint *= 0.80f + 0.30f * rng.next();
            if (rng.next() < 0.07f) tint = {tint.x * 1.12f, tint.y, tint.z * 0.72f};
            if (rule->family == "grass_l") tint = tint * meadowHue(px, pz, rng.next());
            const Mat4 xf = Mat4::translation({px, gr.h - rule->sink * s, pz}) * Mat4::rotY(rng.next() * PI * 2) *
                            Mat4::scale({s, s, s});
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

