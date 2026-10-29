#include "world.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <queue>

#include "platform.h"

namespace ash {

namespace {

Material mat(int layer, uint32_t color = 0xffffff, float rough = 1.f, float metal = 0.f, float emissive = 0.f,
             float outline = 1.f) {
    Material m;
    m.outline = outline;
    m.layer = layer;
    m.color = color;
    m.roughness = rough;
    m.metalness = metal;
    m.emissive = emissive;
    return m;
}

// Box-projected UVs in metres / tile, from object-space position and normal: texel density stays
// constant whatever the size of the box (the primitives' own UVs run 0..1 per face).
Geo& planarUV(Geo& g, float tile, float rot90 = false) {
    for (size_t i = 0; i < g.p.size(); ++i) {
        Vec3 p = g.p[i], n = g.n[i];
        float ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
        Vec2 uv;
        if (ay >= ax && ay >= az) uv = {p.x, p.z};
        else if (ax >= az) uv = {p.z, -p.y};
        else uv = {p.x, -p.y};
        if (rot90) uv = {uv.y, uv.x};
        g.uv[i] = {uv.x / tile, uv.y / tile};
    }
    return g;
}

// Gable infill: triangle (z,y) = (-d/2,0) (d/2,0) (0,h) extruded along x.
Geo gablePrism(float w, float d, float h) {
    Geo g;
    for (float s : {-1.f, 1.f}) {
        Vec3 n{s, 0, 0};
        uint32_t a = g.addVertex({s * w / 2, 0, -d / 2}, n, {0, 0});
        uint32_t b = g.addVertex({s * w / 2, 0, d / 2}, n, {0, 0});
        uint32_t c = g.addVertex({s * w / 2, h, 0}, n, {0, 0});
        Vec3 fn = cross(g.p[b] - g.p[a], g.p[c] - g.p[a]);
        if (dot(fn, n) < 0) g.tri(a, c, b); else g.tri(a, b, c);
    }
    return g;
}

float footprint(const PakMesh& m) { return std::max(m.hi.x - m.lo.x, m.hi.z - m.lo.z) * 0.5f; }

}  // namespace

float World::naturalHeight(float x, float z) const {
    const Biome& b = *biome;
    float d = std::hypot(x, z);
    float flat = smoothstep(b.flatRadius, b.flatRadius + 18.f, d);
    float h = (fbm(x * 0.045 + 10, z * 0.045 + 10) - 0.5f) * b.hillAmp + (fbm(x * 0.12, z * 0.12) - 0.5f) * b.bumpAmp;
    if (b.ridgeAmp > 0) {
        // ridged noise: sharp crests where the noise crosses its middle, squared into peaks
        float r = 1.f - std::fabs(fbm(x * 0.017 + 31, z * 0.017 - 13) * 2.f - 1.f);
        h += r * r * b.ridgeAmp * smoothstep(b.flatRadius + 4.f, 75.f, d);
    }
    // a little relief even inside the clearing so the ground isn't a table top
    return h * flat + (fbm(x * 0.21 + 3, z * 0.21 - 7) - 0.5f) * 0.18f * (1 - flat);
}


float World::lakeRadius(int i, float x, float z) const {
    const LakeW& l = lakes_[i];
    float a = std::atan2(z - l.z, x - l.x);
    return l.r * (1.f + (fbm(std::cos(a) * 1.3 + l.x * 0.1, std::sin(a) * 1.3 + l.z * 0.1) - 0.5f) * 0.5f);
}

namespace {
constexpr float kGridMin = -128.f, kGridCell = 6.f;
constexpr int kGridN = 43;
constexpr float kValleyReach = 20.f;   // metres beyond the bank that are shaped into a valley
constexpr float kValleySlope = 0.10f;  // rise per metre of the valley sides
float smin(float a, float b, float k) {
    float h = std::max(k - std::fabs(a - b), 0.f) / k;
    return std::min(a, b) - h * h * k * 0.25f;
}
}  // namespace

void World::indexChannels() {
    chanGrid_.assign(kGridN * kGridN, {});
    const float margin = kValleyReach + 8.f;
    for (size_t ci = 0; ci < channels_.size(); ++ci) {
        const auto& ch = channels_[ci];
        for (size_t i = 0; i + 1 < ch.pts.size(); ++i) {
            const Vec3 &a = ch.pts[i], &b = ch.pts[i + 1];
            int x0 = (int)std::floor((std::min(a.x, b.x) - margin - kGridMin) / kGridCell);
            int x1 = (int)std::floor((std::max(a.x, b.x) + margin - kGridMin) / kGridCell);
            int z0 = (int)std::floor((std::min(a.z, b.z) - margin - kGridMin) / kGridCell);
            int z1 = (int)std::floor((std::max(a.z, b.z) + margin - kGridMin) / kGridCell);
            for (int cz = std::max(z0, 0); cz <= std::min(z1, kGridN - 1); ++cz)
                for (int cx = std::max(x0, 0); cx <= std::min(x1, kGridN - 1); ++cx)
                    chanGrid_[cz * kGridN + cx].push_back((uint32_t)(ci << 16) | (uint32_t)i);
        }
    }
}

void World::nearChannels(float x, float z, ChannelHit* hits) const {
    if (chanGrid_.empty()) return;
    int cx = (int)std::floor((x - kGridMin) / kGridCell), cz = (int)std::floor((z - kGridMin) / kGridCell);
    if (cx < 0 || cz < 0 || cx >= kGridN || cz >= kGridN) return;
    for (uint32_t e : chanGrid_[cz * kGridN + cx]) {
        const Channel& ch = channels_[e >> 16];
        const size_t i = e & 0xffff;
        const Vec3 &a = ch.pts[i], &b = ch.pts[i + 1];
        float dx = b.x - a.x, dz = b.z - a.z;
        float t = clampf(((x - a.x) * dx + (z - a.z) * dz) / std::max(dx * dx + dz * dz, 1e-6f), 0.f, 1.f);
        float d = std::hypot(x - (a.x + dx * t), z - (a.z + dz * t));
        ChannelHit& h = hits[e >> 16];
        if (d < h.d) {
            h.d = d;
            h.w = lerpf(ch.width[i], ch.width[i + 1], t);
            h.level = lerpf(ch.level[i], ch.level[i + 1], t);
            h.along = lerpf(a.y, b.y, t);
            h.slope = std::max(0.f, (ch.level[i] - ch.level[i + 1]) / std::max(b.y - a.y, 1e-3f));
        }
    }
}

float World::carve(float x, float z, float h) const {
    // Every body of water (lakes, rivers, streams) contributes three things, combined so that
    // bodies that meet join cleanly instead of walling each other off:
    //  1. a valley (channels only): the land around the water is lowered towards it, so it can be
    //     seen from nearby ground; it emerges gradually from a stream's source;
    //  2. banks: land just outside the shore is lifted above the surface so the water never spills;
    //     the lift fades out smoothly with distance and is switched off inside any other water;
    //  3. the bed: a rounded basin under the surface; beds combine with min (never raise each other).
    struct Body { float q, bankQ, level, depth; };
    Body bodies[kMaxChannels + 4];
    int n = 0;
    for (size_t i = 0; i < lakes_.size() && n < kMaxChannels + 4; ++i) {
        const LakeW& l = lakes_[i];
        float d = std::hypot(x - l.x, z - l.z);
        if (d > l.r * 1.6f + 8.f) continue;
        float r = lakeRadius((int)i, x, z);
        bodies[n++] = {d / r, 7.f / r, l.level, l.depth};
    }
    if (!channels_.empty()) {
        ChannelHit hits[kMaxChannels];
        nearChannels(x, z, hits);
        for (size_t i = 0; i < channels_.size() && n < kMaxChannels + 4; ++i) {
            const ChannelHit& c = hits[i];
            if (c.d >= c.w + kValleyReach + 12.f) continue;
            float w = c.w * (1.f + (fbm(x * 0.05 + 3, z * 0.05 - 2) - 0.5f) * 0.5f);
            float edge = c.d - w;
            if (edge < kValleyReach) {
                float t = 1.f - smoothstep(kValleyReach * 0.5f, kValleyReach, edge);
                t *= smoothstep(biome->flatRadius, biome->flatRadius + 10.f, std::hypot(x, z));
                t *= smoothstep(0.f, 18.f, c.along);  // a stream's valley grows out of the hillside
                float floor = c.level + 0.25f + std::max(kValleySlope, 1.6f * c.slope) * std::max(edge - 1.f, 0.f);
                h = lerpf(h, smin(h, floor, 0.8f), t);
            }
            bodies[n++] = {c.d / w, 10.f / w, c.level, channels_[i].depth};
        }
    }
    if (!n) return h;
    // banks
    float lift = 0;
    for (int i = 0; i < n; ++i) {
        const Body& b = bodies[i];
        if (b.q >= 1.f + b.bankQ) continue;
        float dry = 1.f;  // 0 inside (or right at) another body's water: no wall across a junction
        for (int j = 0; j < n; ++j)
            if (j != i) dry *= smoothstep(0.95f, 1.35f, bodies[j].q);
        float wb = 1.f - smoothstep(1.f, 1.f + b.bankQ, b.q);
        lift = std::max(lift, std::max(0.f, b.level + 0.25f - h) * wb * dry);
    }
    const float hb = h + lift;
    // beds
    float out = hb;
    for (int i = 0; i < n; ++i) {
        const Body& b = bodies[i];
        if (b.q >= 1.2f) continue;
        float inner = b.level - b.depth * (1.f - b.q * b.q);
        out = std::min(out, lerpf(inner, hb, smoothstep(0.82f, 1.2f, b.q)));
    }
    return out;
}

float World::height(float x, float z) const { return carve(x, z, naturalHeight(x, z)); }

float World::shoreDistance(float x, float z, float* level) const {
    float best = 1e9f, lv = 0;
    for (size_t i = 0; i < lakes_.size(); ++i) {
        float d = std::hypot(x - lakes_[i].x, z - lakes_[i].z);
        if (d > lakes_[i].r * 1.6f + 40.f) continue;
        float s = d - lakeRadius((int)i, x, z);
        if (s < best) { best = s; lv = lakes_[i].level; }
    }
    if (!channels_.empty()) {
        ChannelHit hits[kMaxChannels];
        nearChannels(x, z, hits);
        for (size_t i = 0; i < channels_.size(); ++i) {
            float s = hits[i].d - hits[i].w;
            if (s < best) { best = s; lv = hits[i].level; }
        }
    }
    if (level) *level = lv;
    return best;
}

float World::waterDepth(float x, float z) const {
    float level = 0;
    if (shoreDistance(x, z, &level) > 2.f) return 0.f;
    return level - height(x, z);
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

float World::pathDistance(float x, float z) const {
    float best = 1e9f;
    for (size_t i = 0; i + 1 < pathPts_.size(); ++i) {
        Vec3 a = pathPts_[i], b = pathPts_[i + 1];
        Vec3 ab = b - a, ap = Vec3{x, 0, z} - a;
        ab.y = ap.y = 0;
        float t = clampf(dot(ap, ab) / std::max(dot(ab, ab), 1e-6f), 0.f, 1.f);
        Vec3 q = a + ab * t;
        best = std::min(best, std::hypot(x - q.x, z - q.z));
    }
    return best;
}

// ---------------------------------------------------------------- village pieces

void World::buildHouse(BuildContext& c, float x, float z, float rot, bool lit, bool chimney, float w, float d,
                       float h, float roofH) {
    const Layers& L = c.L;
    const Material plaster = mat(L.plaster, 0xfff4e6), beam = mat(L.beam, 0x9c8a78), door = mat(L.planks, 0xd8c8b4),
                   roof = mat(L.shingles, 0xe8e0d8), stone = mat(L.stone), metal = mat(L.flat, 0x2a2a2a, 0.45f, 0.85f);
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

void World::makeFire(BuildContext& c, Vec3 pos, int slot, float scale) {
    pos.y = height(pos.x, pos.z);
    Mat4 G = Mat4::translation(pos);
    if (const PakMesh* pit = c.meshes.find("fire_pit"))
        place(*pit, G * Mat4::rotY(c.rand(0, 6.28f)) * Mat4::scale({scale, scale, scale}), c.L);
    // scorched bed and logs
    Geo ash = geoDisc(0.62f * scale, 18);
    opaque.add(planarUV(ash, 1.2f), G * Mat4::translation({0, 0.04f, 0}), mat(c.L.path, 0x1d1a17, 1.f, 0.f, 0.f, 0.f));
    Material logM = mat(c.L.barkOak, 0x5a4a3c);
    for (int i = 0; i < 3; ++i) {
        Geo lg = geoCylinder(0.08f, 0.1f, 0.9f, 7);
        opaque.add(planarUV(lg, 0.8f, true), G * Mat4::translation({0, 0.16f, 0}) * Mat4::rotY((i / 3.f) * PI + 0.3f) *
                   Mat4::rotZ(PI / 2 - 0.25f), logM);
    }
    if (slot == 0) {
        ember.add(geoIcosphere(0.26f, 1), Mat4::identity(), mat(c.L.flat, 0xff7a2a, 1, 0, -1));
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
            flames[i].add(cone, Mat4::identity(), mat(c.L.flat, flameColors[i], 1, 0, -1));
        }
        firePos = pos;
        hasFire = true;
    }
    lightPos[slot] = pos + Vec3{0, 0.9f, 0};
    lightKind[slot] = 1;
    addHalo(pos + Vec3{0, 0.7f, 0}, {1.0f, 0.55f, 0.22f}, 2.1f, 0.5f, 1);
    addHalo(pos + Vec3{0, 0.45f, 0}, {1.0f, 0.75f, 0.4f}, 0.8f, 0.55f, 1);
    addPool(G, 3.6f, 3.6f, {1.0f, 0.5f, 0.2f}, 0.22f, 1);
    smoke.push_back({pos + Vec3{0, 0.9f, 0}, 0.6f});
    fires.push_back(pos + Vec3{0, 0.45f, 0});
    addCircle(pos.x, pos.z, 0.85f * scale);
}

void World::makeLantern(BuildContext& c, float x, float z) {
    const Material iron = mat(c.L.flat, 0x1c1a18, 0.55f, 0.8f);
    Mat4 G = Mat4::translation({x, height(x, z), z});
    opaque.add(geoCylinder(0.04f, 0.06f, 2.5f, 8), G * Mat4::translation({0, 1.25f, 0}), iron);
    opaque.add(geoCylinder(0.1f, 0.12f, 0.14f, 8), G * Mat4::translation({0, 0.07f, 0}), iron);
    opaque.add(geoCylinder(0.025f, 0.025f, 0.55f, 6), G * Mat4::translation({0.24f, 2.42f, 0}) * Mat4::rotZ(PI / 2), iron);
    opaque.add(geoTorus(0.05f, 0.01f, 5, 12), G * Mat4::translation({0.46f, 2.38f, 0}), iron);
    Mat4 C = G * Mat4::translation({0.46f, 2.32f, 0});
    if (const PakMesh* lm = c.meshes.find("lantern")) {
        // the model hangs from its top: 0.54 m tall at scale 1
        place(*lm, C * Mat4::translation({0, -0.62f, 0}) * Mat4::scale({1.15f, 1.15f, 1.15f}), c.L);
        lightPos[1] = C.point({0, -0.36f, 0});
        lightKind[1] = 2;
    }
    addHalo(lightPos[1], {1.0f, 0.7f, 0.38f}, 1.2f, 0.6f, 2);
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
    const PakMesh* m = c.meshes.find(name);
    if (!m) { ASH_LOGE("character %s missing from pack", name); return; }
    // kept in local space: the renderer places each person with its own idle (breathing, sway, head)
    Person p;
    p.first = (uint32_t)characters.idx.size();
    appendMesh(characters, *m, Mat4::identity());
    p.count = (uint32_t)characters.idx.size() - p.first;
    p.lodFirst = p.first, p.lodCount = p.count;
    if (const PakMesh* lod = c.meshes.find((std::string(name) + "_lod1").c_str())) {
        p.lodFirst = (uint32_t)characters.idx.size();
        appendMesh(characters, *lod, Mat4::identity());
        p.lodCount = (uint32_t)characters.idx.size() - p.lodFirst;
    }
    p.pos = {x, height(x, z), z};
    p.yaw = yaw;
    p.name = name;
    p.phase = std::fmod(std::fabs(x * 12.9898f + z * 78.233f), 6.2831f);
    headAndChest(*m, p.headPivotY, p.chestPivotY);
    people.push_back(p);
    addCircle(x, z, 0.35f);
}

void World::makeCamp(BuildContext& c, const char* person, float x, float z, float faceYaw) {
    makeFire(c, {x, 0, z}, 0, 1.0f);
    // the seat and the gear sit on the far side of the fire from the person
    float sx = x - std::sin(faceYaw) * 2.0f, sz = z - std::cos(faceYaw) * 2.0f;
    place(c, "log", sx, sz, faceYaw + PI / 2, 0.75f, 0.4f, 0.05f);
    float gx = x - std::cos(faceYaw) * 2.0f, gz = z + std::sin(faceYaw) * 2.0f;
    place(c, "basket", gx, gz, faceYaw, 1.0f, 0.6f);
    place(c, "bucket", gx + 0.5f, gz + 0.3f, 0.4f, 0.9f, 0.6f);
    // standing beside the fire, turned towards where you arrive from
    float px = x + std::sin(faceYaw) * 1.7f + std::cos(faceYaw) * 1.1f;
    float pz = z + std::cos(faceYaw) * 1.7f - std::sin(faceYaw) * 1.1f;
    addCharacter(c, person, px, pz, faceYaw);
}

// ---------------------------------------------------------------- terrain, path, hills

void World::makePath(BuildContext& c) {
    const Vec3 cp[7] = {{0, 0, 22}, {0, 0, 14}, {0.25f, 0, 8}, {0, 0, 2}, {-0.5f, 0, -5}, {-0.9f, 0, -12}, {-1.3f, 0, -18}};
    auto sample = [&](float t) {
        float f = t * 6;
        int i = std::min(5, (int)f);
        float u = f - i;
        Vec3 p0 = cp[std::max(0, i - 1)], p1 = cp[i], p2 = cp[i + 1], p3 = cp[std::min(6, i + 2)];
        float u2 = u * u, u3 = u2 * u;
        return (p1 * 2 + (p2 - p0) * u + (p0 * 2 - p1 * 5 + p2 * 4 - p3) * u2 + (p1 * 3 - p0 - p2 * 3 + p3) * u3) * 0.5f;
    };
    const int N = 120;
    for (int i = 0; i <= N; i += 4) pathPts_.push_back(sample((float)i / N));
    if (c.biome.path.empty()) return;
    const float offs[4] = {-1.9f, -1.0f, 1.0f, 1.9f};
    const float alph[4] = {0.f, 1.f, 1.f, 0.f};
    Geo g;
    for (int i = 0; i <= N; ++i) {
        float t = (float)i / N;
        Vec3 p = sample(t);
        Vec3 tan = normalize(sample(std::min(1.f, t + 0.005f)) - sample(std::max(0.f, t - 0.005f)));
        Vec3 side = normalize({-tan.z, 0, tan.x});
        for (int k = 0; k < 4; ++k) {
            float wob = (fbm(p.z * 0.6 + k * 3.1, 7.0) - 0.5f) * 0.7f;
            Vec3 q = p + side * (offs[k] + (k == 0 ? -wob : k == 3 ? wob : 0));
            q.y = height(q.x, q.z) + 0.03f;
            g.addVertex(q, {0, 1, 0}, {q.x / 2.4f, q.z / 2.4f});
            g.alpha.push_back(alph[k] * (i == 0 || i == N ? 0.f : 1.f) * 0.95f);
        }
    }
    for (int i = 0; i < N; ++i)
        for (int k = 0; k < 3; ++k) {
            uint32_t a = i * 4 + k, b = a + 1, cc = a + 5, d = a + 4;
            g.tri(a, cc, d);
            g.tri(a, b, cc);
        }
    decals.add(g, Mat4::identity(), mat(c.tex.find(c.biome.path), 0xffffff, 1.f, 0.f, 0.f, 0.f));
}

namespace {
// Snow on high ground: from the cap line up (with a ragged noisy edge), sliding off steep slopes.
float capWeight(const Biome& b, float x, float z, float h, float slope) {
    if (b.cap.empty()) return 0.f;
    float n = (fbm(x * 0.06 + 17, z * 0.06 - 5) - 0.5f) * 6.f;
    return smoothstep(b.capLine - 1.5f, b.capLine + 2.5f, h + n) * (1 - smoothstep(0.9f, 1.5f, slope));
}

// The cap weight rides in the emissive byte of terrain vertices (terrain is never emissive).
void setCaps(MeshBuilder& mb, size_t first, const std::vector<float>& caps) {
    for (size_t i = 0; i < caps.size() && first + i < mb.verts.size(); ++i)
        mb.verts[first + i].emis = (uint8_t)std::lround(clampf(caps[i], 0.f, 1.f) * 255.f);
}
}  // namespace

void World::makeTerrain(BuildContext& c) {
    const Biome& b = c.biome;
    const float size = 200.f;
    const int segs = 160;
    Geo g;
    std::vector<float> caps;
    for (int j = 0; j <= segs; ++j)
        for (int i = 0; i <= segs; ++i) {
            float x = -size / 2 + size * i / segs, z = -size / 2 + size * j / segs;
            float h = height(x, z);
            g.addVertex({x, h, z}, {0, 1, 0}, {x / b.tileA, z / b.tileA});
            // splat weight for groundB: noise, more on slopes/hills, around the path and buildings
            float n = fbm(x * b.blendScale + 5, z * b.blendScale + 5);
            float w = smoothstep(b.blendBias - 0.2f, b.blendBias + 0.2f, n);
            w = std::max(w, smoothstep(b.rockLo, b.rockHi, h));
            float slope = 0;
            if (b.slopeRock > 0 || !b.cap.empty()) {
                const float e = 1.2f;
                slope = std::hypot(height(x + e, z) - height(x - e, z), height(x, z + e) - height(x, z - e)) / (2 * e);
                if (b.slopeRock > 0) w = std::max(w, smoothstep(b.slopeRock, b.slopeRock + 0.25f, slope));
            }
            // shores: wet, darker ground right at the water's edge, groundB under the water
            float shore = shoreDistance(x, z);
            w = std::max(w, 1 - smoothstep(-0.5f, 1.2f, shore));
            if (!b.path.empty()) w = std::max(w, (1 - smoothstep(1.6f, 3.4f, pathDistance(x, z))) * 0.9f);
            float ao = 1.f;
            for (auto& bx : boxes) {
                float dx = std::max({bx.minX - x, 0.f, x - bx.maxX});
                float dz = std::max({bx.minZ - z, 0.f, z - bx.maxZ});
                float dd = std::hypot(dx, dz);
                ao = std::min(ao, lerpf(0.6f, 1.f, smoothstep(0.f, 1.6f, dd)));
                w = std::max(w, 1 - smoothstep(0.2f, 1.4f, dd));
            }
            for (auto& cc : circles) {
                float dd = std::hypot(x - cc.x, z - cc.z) - cc.r;
                ao = std::min(ao, lerpf(0.62f, 1.f, smoothstep(-0.2f, 1.2f, dd)));
            }
            float big = fbm(x * 0.02 + 40, z * 0.02 + 40);
            float damp = lerpf(0.72f, 1.f, smoothstep(-0.3f, 1.5f, shore));
            Vec3 tint = lerp(b.tintA, b.tintB, w) * lerpf(0.86f, 1.1f, big) * ao * damp;
            g.col.push_back(tint);
            g.alpha.push_back(clampf(w, 0.f, 1.f));
            caps.push_back(capWeight(b, x, z, h, slope));
        }
    for (int j = 0; j < segs; ++j)
        for (int i = 0; i < segs; ++i) {
            uint32_t a = j * (segs + 1) + i, bb = a + 1, cc = a + segs + 2, d = a + segs + 1;
            g.tri(a, d, cc);
            g.tri(a, cc, bb);
        }
    g.computeNormals();
    size_t first = terrain.verts.size();
    terrain.add(g, Mat4::identity(), mat(c.tex.find(b.groundA), 0xffffff, 1.f, 0.f, 0.f, 0.f));
    setCaps(terrain, first, caps);
}

void World::makeHills(BuildContext& c) {
    // Rings of distant hills beyond the terrain square. They join the splat terrain batch, so slopes
    // turn to groundB (rock) and high ground takes the biome's cap (snow on mountain peaks).
    const Biome& b = c.biome;
    const int radial = 96;
    const float radii[5] = {96, 108, 120, 136, 160};
    Geo g;
    std::vector<float> h0(radial + 1), caps;
    for (int r = 0; r < 5; ++r)
        for (int i = 0; i <= radial; ++i) {
            float a = (float)i / radial * PI * 2;
            float x = std::cos(a) * radii[r], z = std::sin(a) * radii[r];
            float n = fbm(std::cos(a) * 2.2 + 3, std::sin(a) * 2.2 + 3 + r * 0.3);
            float ridge = b.ridgeAmp > 0 ? 1.f - std::fabs(fbm(std::cos(a) * 3.1 + 9, std::sin(a) * 3.1 + r * 0.7) * 2 - 1) : 0.f;
            float hgt;
            switch (r) {
                case 0: hgt = h0[i] = height(x * 0.97f, z * 0.97f) - 0.5f; break;
                case 1: hgt = h0[i] * 0.8f + (1.f + n * 5.f) * b.farHills; break;
                case 2: hgt = h0[i] * 0.6f + (4.f + n * 10.f + ridge * ridge * 10.f) * b.farHills; break;
                case 3: hgt = h0[i] * 0.4f + (8.f + n * 18.f + ridge * ridge * 22.f) * b.farHills; break;
                default: hgt = h0[i] * 0.2f + (5.f + n * 12.f + ridge * ridge * 12.f) * b.farHills; break;
            }
            g.addVertex({x, hgt, z}, {0, 1, 0}, {x / (b.tileA * 2.5f), z / (b.tileA * 2.5f)});
            float shade = lerpf(1.f, 0.7f, r / 4.f);
            g.col.push_back(b.hillTint * shade);
        }
    for (int r = 0; r < 4; ++r)
        for (int i = 0; i < radial; ++i) {
            uint32_t a = r * (radial + 1) + i, bb = a + 1, cc = a + radial + 2, d = a + radial + 1;
            g.tri(a, bb, cc);
            g.tri(a, cc, d);
        }
    g.computeNormals();
    for (auto& n : g.n)
        if (n.y < 0) n = -n;
    for (size_t i = 0; i < g.p.size(); ++i) {
        float slope = std::sqrt(std::max(0.f, 1 - g.n[i].y * g.n[i].y)) / std::max(g.n[i].y, 0.05f);
        float w = smoothstep(b.rockLo, b.rockHi, g.p[i].y);
        if (b.slopeRock > 0) w = std::max(w, smoothstep(b.slopeRock, b.slopeRock + 0.25f, slope));
        if (i <= (size_t)radial) w = std::max(w, 0.f);  // the inner ring meets the terrain's own weights
        g.alpha.push_back(w);
        caps.push_back(capWeight(b, g.p[i].x, g.p[i].z, g.p[i].y, slope));
    }
    size_t first = terrain.verts.size();
    terrain.add(g, Mat4::identity(), mat(c.tex.find(b.groundA), 0xffffff, 1.f, 0.f, 0.f, 0.f));
    setCaps(terrain, first, caps);
}

// Water surfaces: a ribbon along the river and a disc per lake, a little wider than the shore (the
// banks hide the rest). Raw vertex colour: r = depth below the surface ((d + 0.5) / 3.5), g = flow
// speed (river ribbons: uv.y runs downstream in metres, uv.x across).
void World::makeWater(BuildContext& c) {
    (void)c;
    auto depthByte = [&](float level, float x, float z) { return clampf((level - height(x, z) + 0.5f) / 3.5f, 0.f, 1.f); };
    Material m = mat(rippleLayer, 0xffffff, 1.f, 0.f, 0.f, 0.f);
    for (size_t li = 0; li < lakes_.size(); ++li) {
        const LakeW& l = lakes_[li];
        Geo g;
        const int seg = 56, rings = 10;
        uint32_t centre = g.addVertex({l.x, l.level, l.z}, {0, 1, 0}, {l.x, l.z});
        g.col.push_back({depthByte(l.level, l.x, l.z), 0.f, 0.f});
        for (int r = 1; r <= rings; ++r)
            for (int i = 0; i < seg; ++i) {
                float a = (float)i / seg * PI * 2;
                float ex = l.x + std::cos(a), ez = l.z + std::sin(a);
                float R = lakeRadius((int)li, ex, ez) * 1.3f * r / rings;
                float x = l.x + std::cos(a) * R, z = l.z + std::sin(a) * R;
                g.addVertex({x, l.level, z}, {0, 1, 0}, {x, z});
                g.col.push_back({depthByte(l.level, x, z), 0.f, 0.f});
            }
        for (int i = 0; i < seg; ++i) g.tri(centre, 1 + (i + 1) % seg, 1 + i);
        for (int r = 1; r < rings; ++r)
            for (int i = 0; i < seg; ++i) {
                uint32_t a = 1 + (r - 1) * seg + i, bb = 1 + (r - 1) * seg + (i + 1) % seg;
                uint32_t cc = bb + seg, d = a + seg;
                g.tri(a, bb, cc);
                g.tri(a, cc, d);
            }
        water.add(g, Mat4::identity(), m);
    }
    for (const Channel& ch : channels_) {
        if (ch.pts.size() < 2) continue;
        Geo g;
        const int across = 8;
        const size_t n = ch.pts.size();
        for (size_t i = 0; i < n; ++i) {
            Vec3 p = ch.pts[i];
            const float lv = ch.level[i];
            const float half = ch.width[i] * (ch.width[i] < 2.2f ? 1.3f : 1.75f);
            Vec3 t = normalize(Vec3{ch.pts[std::min(i + 1, n - 1)].x - ch.pts[i ? i - 1 : 0].x, 0,
                                    ch.pts[std::min(i + 1, n - 1)].z - ch.pts[i ? i - 1 : 0].z});
            Vec3 side{-t.z, 0, t.x};
            for (int k = 0; k <= across; ++k) {
                float o = ((float)k / across * 2 - 1) * half;
                float x = p.x + side.x * o, z = p.z + side.z * o;
                g.addVertex({x, lv, z}, {0, 1, 0}, {o, p.y});
                // the current is fastest in the middle of the channel
                g.col.push_back({depthByte(lv, x, z), ch.flow * (1 - 0.6f * std::fabs(o) / half) / 2.f, 0.f});
            }
        }
        for (size_t i = 0; i + 1 < n; ++i)
            for (int k = 0; k < across; ++k) {
                uint32_t a = (uint32_t)(i * (across + 1) + k), bb = a + 1, cc = a + across + 2, d = a + across + 1;
                g.tri(a, d, cc);
                g.tri(a, cc, bb);
            }
        water.add(g, Mat4::identity(), m);
    }
}

namespace {
bool startsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }
}  // namespace

void World::scatter(BuildContext& c, const ScatterRule& r) {
    // Ground cover goes to the grass batch and thins out with distance (each clump gets its own cull
    // distance between 12 and 30 m, so density falls off gradually instead of at a hard edge).
    // Clutter (bushes, small rocks, logs, stumps, scrub) goes to the clutter batches and is culled at
    // 35-60 m. Trees, boulders and cacti shape the skyline and stay in the static batches.
    const std::string& f = r.family;
    const bool small = startsWith(f, "grass_") || startsWith(f, "fern_");
    const bool clut = !small && (startsWith(f, "bush_") || startsWith(f, "scrub_") || startsWith(f, "rock_set_") ||
                                 startsWith(f, "rock_moss_") || f == "log" || f == "stump" || f == "branches");
    cutoutTarget_ = small ? &grass : clut ? &clutterCut : &foliage;
    opaqueTarget_ = (small || clut) ? &clutter : &opaque;
    struct Restore { World& w; ~Restore() { w.cutoutTarget_ = &w.foliage; w.opaqueTarget_ = &w.opaque; } } restore{*this};
    auto fam = c.meshes.family(r.family);
    if (fam.empty()) { ASH_LOGE("scatter: no meshes for %s", r.family.c_str()); return; }
    int placed = 0;
    for (int i = 0; i < r.count; ++i) {
        float a = c.rand(0, PI * 2);
        float rr = std::sqrt(c.rand(r.rMin * r.rMin, r.rMax * r.rMax));
        float x = std::cos(a) * rr, z = std::sin(a) * rr;
        if (r.clusterScale > 0 && fbm(x * r.clusterScale + 11, z * r.clusterScale - 4) < r.clusterBias) continue;
        if (!r.onPath && pathDistance(x, z) < 2.2f + r.keepOut) continue;
        if (blocked(x, z, r.keepOut)) continue;
        float shore = shoreDistance(x, z);
        if (shore < (r.nearWater > 0 ? 0.6f : 1.2f)) continue;  // nothing grows in the water or right at its edge
        if (r.nearWater > 0 && shore > r.nearWater) continue;
        bool near = false;
        for (const auto& k : scatterKeep_)
            if (std::hypot(x - k.x, z - k.z) < k.r + r.keepOut) { near = true; break; }
        if (near) continue;
        const PakMesh& m = *fam[c.rng.nextU() % fam.size()];
        float s = c.rand(r.sMin, r.sMax);
        Vec3 tint = lerp(r.tintLo, r.tintHi, c.rand(0, 1));
        // Seat anything wider than a grass clump on the lowest ground under its footprint, so the
        // downhill side doesn't hover on a slope (river banks, lake shores). Too steep: skip it.
        float y = height(x, z);
        if (!small) {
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
        Mat4 xf = Mat4::translation({x, y - r.sink * s, z}) * Mat4::rotY(c.rand(0, PI * 2));
        if (r.tilt) xf = xf * Mat4::rotX(c.rand(-0.2f, 0.2f)) * Mat4::rotZ(c.rand(-0.2f, 0.2f));
        const size_t g0 = grass.verts.size(), c0 = clutter.verts.size(), k0 = clutterCut.verts.size();
        place(m, xf * Mat4::scale({s, s, s}), c.L, tint, r.wind);
        if (small || clut) {
            float far = small ? lerpf(12.f, 30.f, std::sqrt(c.rand(0, 1))) : c.rand(35.f, 50.f) + 10.f * std::min(s, 1.5f);
            uint8_t a = (uint8_t)std::lround(clampf(far * 0.5f, 1.f, 255.f));
            for (size_t v = g0; v < grass.verts.size(); ++v) grass.verts[v].a = a;
            for (size_t v = c0; v < clutter.verts.size(); ++v) clutter.verts[v].a = a;
            for (size_t v = k0; v < clutterCut.verts.size(); ++v) clutterCut.verts[v].a = a;
        }
        if (r.collide > 0) addCircle(x, z, footprint(m) * s * r.collide);
        if (r.collide > 0) scatterKeep_.push_back({x, z, footprint(m) * s * 0.5f});  // big items only
        placed++;
    }
    ASH_LOGI("  scatter %-10s %4d placed", r.family.c_str(), placed);
}

// Head pivot: just below the lowest head-weighted vertex (the neck); chest: a third of the way down
// from there to the feet's height above the ground (the base bodies are ~1.5 m tall).
void World::headAndChest(const PakMesh& m, float& head, float& chest) {
    float pivot = 1e9f;
    for (const auto& v : m.verts)
        if (v.wind > 200) pivot = std::min(pivot, v.py);
    head = pivot < 1e8f ? pivot + 0.04f : 1.5f;
    chest = head * 0.78f;
}

// Reorders a batch's triangles cell by cell (10 m squares, by triangle centroid) and records each
// cell's index range and bounds (all of its triangles' vertices, so big triangles stay covered).
void World::sortCells(MeshBuilder& mb, std::vector<Cell>& cells) {
    cells.clear();
    if (mb.idx.empty()) return;
    std::vector<std::pair<int64_t, uint32_t>> tri;  // (cell key, first index of the triangle)
    tri.reserve(mb.idx.size() / 3);
    auto cellOf = [](float v) { return (int)std::floor(v / kCell); };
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

void World::makeNpc(BuildContext& c) {
    const PakMesh* m = c.meshes.find("mara");
    if (!m) return;
    npcPos.y = height(npcPos.x, npcPos.z);
    appendMesh(npc, *m, Mat4::identity());
    headAndChest(*m, npcHeadPivotY, npcChestPivotY);
    hasNpc = true;
    addCircle(npcPos.x, npcPos.z, 0.38f);
}

// ---------------------------------------------------------------- build

// ---- water generation -------------------------------------------------------------------------
// Everything below reads only naturalHeight(), so it runs before any carving exists. It works like
// a little hydrology model on a 2 m grid of the (smoothed) terrain:
//  * lakes: scan for hollows (every sample of a ring around the spot is higher than its middle);
//    the surface is the lowest rim. They become pits in the grid.
//  * priority-flood the grid from its border inwards: every cell gets a downstream neighbour, pits
//    fill up to their spill point, so any path from any cell reaches the map edge or a lake.
//  * rivers: pick high ground, follow the drainage down to the edge; the best candidate wins.
//  * streams: pick high ground whose drainage ends in a lake (or joins a river) within ~100 m.
// The courses are smoothed (and meander a little); surfaces are monotone: each sample is at most
// the one upstream, a small slope lower, and below the land beside it.
void World::genWater() {
    const WaterGen& g = biome->water;
    if (g.rivers + g.lakes + g.streams <= 0) return;
    struct P { float x, z; };
    Rng rng(0x9E3779B1u * (uint32_t)(g.seed + 3) + 1013u);
    const float flatR = biome->flatRadius;

    auto nat = [&](float x, float z) { return naturalHeight(x, z); };
    auto smoothH = [&](float x, float z) {
        const float e = 4.f;
        return nat(x, z) * 0.4f + 0.15f * (nat(x + e, z) + nat(x - e, z) + nat(x, z + e) + nat(x, z - e));
    };
    // distance to the keep-clear zone (spawn clearing + the path); negative inside
    auto clearDist = [&](float x, float z) {
        float d0 = std::hypot(x, z) - (flatR + 8.f);
        float d1 = std::hypot(x, z - clampf(z, -20.f, 24.f)) - 10.f;
        return std::min(d0, d1);
    };
    auto norm = [](P v) { float l = std::hypot(v.x, v.z); return l > 1e-6f ? P{v.x / l, v.z / l} : P{0, 1}; };

    // ---- drainage grid (only needed for rivers) ----
    const int GN = 109;
    const float GC = 2.f, G0 = -108.f;
    auto cx = [&](int i) { return G0 + GC * (float)(i % GN); };
    auto cz = [&](int i) { return G0 + GC * (float)(i / GN); };
    // The land is taken to slope gently away from highlands on one side of the map (a regional tilt,
    // only for routing), so the rivers run across it instead of wandering out the nearest edge.
    const float tiltA = (rng.next() < 0.5f ? 0.f : PI) + rng.range(-0.5f, 0.5f);
    const float tiltX = std::cos(tiltA), tiltZ = std::sin(tiltA);
    std::vector<float> H(GN * GN), F(GN * GN);
    std::vector<int> par(GN * GN, -2);
    // fills the grid's pits and gives every cell a downstream neighbour
    auto flood = [&]() {
        for (int i = 0; i < GN * GN; ++i) {
            float x = cx(i), z = cz(i);
            float h = smoothH(x, z) - 0.02f * (x * tiltX + z * tiltZ);
            h += 12.f * clampf((10.f - clearDist(x, z)) / 12.f, 0.f, 1.f);  // water goes round the clearing
            H[i] = h;
            par[i] = -2;
        }
        using QE = std::pair<float, int>;
        std::priority_queue<QE, std::vector<QE>, std::greater<QE>> pq;
        for (int i = 0; i < GN * GN; ++i) {
            int x = i % GN, z = i / GN;
            if (x == 0 || z == 0 || x == GN - 1 || z == GN - 1) { F[i] = H[i]; par[i] = -1; pq.push({F[i], i}); }
        }
        while (!pq.empty()) {
            auto [f, c] = pq.top();
            pq.pop();
            int x = c % GN, z = c / GN;
            for (int dz = -1; dz <= 1; ++dz)
                for (int dx = -1; dx <= 1; ++dx) {
                    int nx = x + dx, nz = z + dz;
                    if ((!dx && !dz) || nx < 0 || nz < 0 || nx >= GN || nz >= GN) continue;
                    int n = nz * GN + nx;
                    if (par[n] != -2) continue;
                    F[n] = std::max(H[n], f + (dx && dz ? 0.0028f : 0.002f));
                    par[n] = c;
                    pq.push({F[n], n});
                }
        }
    };
    if (g.rivers > 0) flood();  // (streams that feed lakes climb the terrain instead, see below)
    auto cellAt = [&](float x, float z) {
        int i = (int)std::lround((x - G0) / GC), j = (int)std::lround((z - G0) / GC);
        return std::max(0, std::min(GN - 1, j)) * GN + std::max(0, std::min(GN - 1, i));
    };
    // follows the drainage from a cell; `stop` ends the walk early (returns true when it did)
    auto flowFrom = [&](int c, const std::function<bool(int)>& stop, std::vector<P>& out, int* endCell) {
        out.clear();
        for (int guard = 0; guard < GN * 3; ++guard) {
            out.push_back({cx(c), cz(c)});
            if (stop && stop(c)) { if (endCell) *endCell = c; return true; }
            if (par[c] < 0) break;
            c = par[c];
        }
        if (endCell) *endCell = c;
        return false;
    };

    // Smooth, wander sideways (zero at both ends) and resample every 2 m.
    auto finish = [&](std::vector<P> pts, float meander, float phase) {
        for (int pass = 0; pass < 4; ++pass) {
            std::vector<P> q = pts;
            const int n = (int)pts.size();
            for (int i = 1; i + 1 < n; ++i) {
                float sx = 0, sz = 0, sw = 0;
                for (int k = -2; k <= 2; ++k) {
                    int j = std::max(0, std::min(n - 1, i + k));
                    float w = 3.f - std::abs(k);
                    sx += pts[j].x * w; sz += pts[j].z * w; sw += w;
                }
                q[i] = {sx / sw, sz / sw};
            }
            pts = q;
        }
        std::vector<P> res{pts[0]};
        float carry = 0;
        for (size_t i = 0; i + 1 < pts.size(); ++i) {
            float seg = std::hypot(pts[i + 1].x - pts[i].x, pts[i + 1].z - pts[i].z);
            float at = 2.f - carry;
            while (at <= seg) {
                float t = at / seg;
                res.push_back({lerpf(pts[i].x, pts[i + 1].x, t), lerpf(pts[i].z, pts[i + 1].z, t)});
                at += 2.f;
            }
            carry = seg - (at - 2.f);
        }
        res.push_back(pts.back());
        if (meander > 0 && res.size() > 6) {
            std::vector<P> m = res;
            const float total = 2.f * (float)(res.size() - 1);
            for (size_t i = 1; i + 1 < res.size(); ++i) {
                P t = norm({res[i + 1].x - res[i - 1].x, res[i + 1].z - res[i - 1].z});
                float s = 2.f * (float)i;
                float env = std::min({1.f, s / 25.f, (total - s) / 25.f});
                float o = meander * env * (std::sin(s / 52.f * 2.f * PI + phase) * 0.8f + std::sin(s / 23.f * 2.f * PI + phase * 2.3f) * 0.3f);
                m[i] = {res[i].x - t.z * o, res[i].z + t.x * o};
            }
            res = m;
        }
        return res;
    };

    auto makeChannel = [&](const std::vector<P>& pts, float halfWidth, float depth, float flow, float slope,
                           float endFloor, float taper) {
        Channel ch;
        ch.depth = depth;
        ch.flow = flow;
        float along = 0;
        for (size_t i = 0; i < pts.size(); ++i) {
            if (i) along += std::hypot(pts[i].x - pts[i - 1].x, pts[i].z - pts[i - 1].z);
            ch.pts.push_back({pts[i].x, along, pts[i].z});
            ch.width.push_back(halfWidth * (0.15f + 0.85f * smoothstep(0.f, taper, along)));
        }
        const size_t n = pts.size();
        std::vector<float> raw(n), lev(n);
        for (size_t i = 0; i < n; ++i) {
            P t = norm({pts[std::min(i + 1, n - 1)].x - pts[i ? i - 1 : 0].x, pts[std::min(i + 1, n - 1)].z - pts[i ? i - 1 : 0].z});
            float o = ch.width[i] + 2.f, lo = nat(pts[i].x, pts[i].z);
            lo = std::min(lo, nat(pts[i].x - t.z * o, pts[i].z + t.x * o));
            lo = std::min(lo, nat(pts[i].x + t.z * o, pts[i].z - t.x * o));
            raw[i] = lo - 0.5f;
        }
        for (size_t i = 0; i < n; ++i) {
            float sum = 0;
            int cnt = 0;
            for (int k = -6; k <= 6; ++k) {
                long j = (long)i + k;
                if (j >= 0 && j < (long)n) { sum += raw[j]; cnt++; }
            }
            lev[i] = sum / cnt;
        }
        for (size_t i = 1; i < n; ++i) lev[i] = std::min(lev[i], lev[i - 1] - slope * (ch.pts[i].y - ch.pts[i - 1].y));
        if (endFloor > -1e8f) {
            const float L = ch.pts.back().y;
            for (size_t i = 0; i < n; ++i) lev[i] = std::max(lev[i], endFloor + 0.004f * (L - ch.pts[i].y));
        }
        ch.level = lev;
        return ch;
    };
    auto pathClear = [&](const std::vector<P>& path) {
        float worst = 1e9f;
        for (const auto& p : path) worst = std::min(worst, clearDist(p.x, p.z));
        return worst;
    };
    auto nearLake = [&](const std::vector<P>& path, float margin) {
        for (const auto& l : lakes_)
            for (const auto& p : path)
                if (std::hypot(p.x - l.x, p.z - l.z) < l.r * 1.3f + margin) return true;
        return false;
    };

    // ---- rivers ----
    std::vector<int> riverCell(GN * GN, 0);
    for (int ri = 0; ri < g.rivers && (int)channels_.size() < kMaxChannels; ++ri) {
        struct Cand { float h; int c; };
        std::vector<Cand> cands;
        for (int i = 0; i < 1500; ++i) {
            float a = rng.range(0, PI * 2), r = std::sqrt(rng.range(g.riverSrcMin * g.riverSrcMin, 96.f * 96.f));
            float x = std::cos(a) * r, z = std::sin(a) * r;
            if (clearDist(x, z) < 8.f) continue;
            int c = cellAt(x, z);
            if (riverCell[c]) continue;
            cands.push_back({H[c], c});
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.h > b.h; });
        cands.resize(std::min<size_t>(cands.size(), 150));
        float bestScore = -1e9f;
        std::vector<P> best;
        std::vector<P> path;
        for (const auto& c : cands) {
            int end = 0;
            flowFrom(c.c, nullptr, path, &end);
            float len = 2.f * (float)path.size();
            if (len < 100.f || nearLake(path, 6.f)) continue;
            float cmin = 1e9f, cminZ = 0, cminX = 0;
            for (const auto& p : path) {
                float d = std::hypot(p.x, p.z);
                if (d < cmin) { cmin = d; cminX = p.x; cminZ = p.z; }
            }
                        float srcR = std::hypot(path[0].x, path[0].z);
            float score = -0.8f * std::max({0.f, flatR + 12.f - cmin, cmin - 56.f}) + (c.h - H[end]) * 1.f + std::min(len, 300.f) * 0.04f + srcR * 0.12f;
            if (pathClear(path) < 4.f) score -= 20.f;
            if (cminZ < -std::fabs(cminX) * 0.6f) score += 15.f;  // passes where the player looks from the path's end
            score += rng.range(0.f, 3.f);
            if (score > bestScore) { bestScore = score; best = path; }
        }
        if (best.empty()) { ASH_LOGE("water: no river %d", ri); continue; }
        for (const auto& p : best) riverCell[cellAt(p.x, p.z)] = ri + 1;
        auto pts = finish(best, g.meander, rng.range(0.f, 6.f));
        channels_.push_back(makeChannel(pts, g.riverWidth, g.riverDepth, g.flow, 0.005f, -1e9f, 60.f));
    }

    // ---- lakes: hollows in the natural terrain ----
    for (int li = 0; li < g.lakes; ++li) {
        const float R = g.lakeRadius, ring = R * 1.1f;
        float bestScore = -1e9f;
        P bestP{0, 0};
        for (float z = -g.lakeMax; z <= g.lakeMax; z += 2.5f)
            for (float x = -g.lakeMax; x <= g.lakeMax; x += 2.5f) {
                float d = std::hypot(x, z);
                if (d < g.lakeMin || d > g.lakeMax) continue;
                if (clearDist(x, z) < R * 1.3f + 4.f) continue;
                bool bad = false;
                for (const auto& l : lakes_) if (std::hypot(x - l.x, z - l.z) < R + l.r + 12.f) bad = true;
                for (const auto& ch : channels_)
                    for (size_t k = 0; k < ch.pts.size() && !bad; k += 2)
                        if (std::hypot(x - ch.pts[k].x, z - ch.pts[k].z) < ch.width[k] + R * 1.3f + 8.f) bad = true;
                if (bad) continue;
                float c = nat(x, z);
                for (int k = 0; k < 4; ++k) c = std::min(c, nat(x + std::cos(k * 1.57f) * R * 0.4f, z + std::sin(k * 1.57f) * R * 0.4f));
                float rmin = 1e9f, rmax = -1e9f, rsum = 0;
                for (int k = 0; k < 16; ++k) {
                    float h = nat(x + std::cos(k * PI / 8) * ring, z + std::sin(k * PI / 8) * ring);
                    rmin = std::min(rmin, h);
                    rmax = std::max(rmax, h);
                    rsum += h;
                }
                // hollow-ness: how far the lowest rim sample and the average rim sit above the middle
                // (capped: a lake wants a bowl, not a pit between cliffs)
                float score = std::min(rmin - c, 1.5f) + 0.6f * std::min(rsum / 16.f - c, 2.5f) - 1.0f * std::max(0.f, rmax - c - 2.5f - biome->ridgeAmp * 0.06f) +
                              g.lakeHigh * 0.06f * c - 0.03f * d;
                // can it be seen from the end of the path (eye height, looking across the natural terrain)?
                {
                    float eye = nat(0.f, -18.f) + 1.6f, lvl = rmin - 0.15f;
                    float ex = x - 0.f, ez = z + 18.f, el = std::hypot(ex, ez);
                    bool seen = el > R + 2.f;
                    for (int k = 1; k <= 24 && seen; ++k) {
                        float t = (float)k / 24.f * (1.f - R * 0.9f / std::max(el, 1.f));
                        if (nat(ex * t, -18.f + ez * t) > lerpf(eye, lvl, t) + 0.1f) seen = false;
                    }
                    if (z < -std::fabs(x) * 0.5f) score += seen ? 5.0f : 0.5f;  // in front of the player, and not hidden
                }
                if (score > bestScore) { bestScore = score; bestP = {x, z}; }
            }
        if (bestScore < -1e8f) { ASH_LOGE("water: no basin for lake %d", li); continue; }
        float lo = nat(bestP.x, bestP.z);
        for (int i = 0; i < 24; ++i) lo = std::min(lo, nat(bestP.x + std::cos(i * PI / 12) * R, bestP.z + std::sin(i * PI / 12) * R));
        lakes_.push_back({bestP.x, bestP.z, R, g.lakeDepth, lo - 0.15f});
    }

    // ---- streams: first one into each lake, then tributaries of the rivers ----
    const size_t riverCount = channels_.size();
    for (int si = 0; si < g.streams && (int)channels_.size() < kMaxChannels; ++si) {
        bool toLake = si < g.lakeStreams && si < (int)lakes_.size();
        if (!toLake && riverCount == 0) break;
        const int lakeIdx = si;
        auto stop = [&](int c) {
            if (toLake) return std::hypot(cx(c) - lakes_[lakeIdx].x, cz(c) - lakes_[lakeIdx].z) < lakes_[lakeIdx].r * 0.85f;
            return riverCell[c] != 0;
        };
        float bestScore = -1e9f;
        std::vector<P> best, path;
        int bestEnd = 0;
        if (toLake) {
            // lakes sit in hollows of the natural terrain, so climbing from the shore leads up onto the
            // surrounding high ground; the stream is that line run backwards (always downhill)
            const LakeW& l = lakes_[lakeIdx];
            for (int tryI = 0; tryI < 72 && !(tryI >= 24 && !best.empty()) && !(tryI >= 48 && !best.empty()); ++tryI) {
                const float needStraight = tryI < 24 ? 0.7f : tryI < 48 ? 0.5f : 0.35f;  // loosen if nothing fits
                float a = (tryI % 24 + rng.range(0.f, 1.f)) / 24.f * PI * 2;
                float rr = lakeRadius(lakeIdx, l.x + std::cos(a), l.z + std::sin(a)) * 0.97f;
                P p{l.x + std::cos(a) * rr, l.z + std::sin(a) * rr}, dir{std::cos(a), std::sin(a)};
                path.assign(1, p);
                for (int k = 0; k < 55; ++k) {
                    const float e = 3.f;
                    float gx = smoothH(p.x + e, p.z) - smoothH(p.x - e, p.z), gz = smoothH(p.x, p.z + e) - smoothH(p.x, p.z - e);
                    float gl = std::hypot(gx, gz);
                    P want = gl > 0.02f ? P{gx / gl, gz / gl} : dir;
                    float cd = clearDist(p.x, p.z);
                    if (cd < 14.f) {
                        P away = norm({clearDist(p.x + 1, p.z) - clearDist(p.x - 1, p.z), clearDist(p.x, p.z + 1) - clearDist(p.x, p.z - 1)});
                        float kk = 2.5f * (1.f - std::max(cd, 0.f) / 14.f) + (cd < 0 ? 2.f : 0.f);
                        want = {want.x + away.x * kk, want.z + away.z * kk};
                    }
                    want = norm(want);
                    dir = norm({dir.x * 0.7f + want.x * 0.3f, dir.z * 0.7f + want.z * 0.3f});
                    p = {p.x + dir.x * 2.f, p.z + dir.z * 2.f};
                    if (std::fabs(p.x) > 98.f || std::fabs(p.z) > 98.f) break;
                    path.push_back(p);
                }
                size_t top = 0;  // stop at the highest point
                float topH = -1e9f;
                for (size_t k = 0; k < path.size(); ++k) {
                    float h = smoothH(path[k].x, path[k].z);
                    if (h > topH - 0.08f) { topH = std::max(topH, h); top = k; }
                }
                path.resize(top + 1);
                float len = 2.f * (float)path.size();
                if (len < 30.f || pathClear(path) < 2.f) continue;
                float straight = std::hypot(path.back().x - path[0].x, path.back().z - path[0].z) / len;
                if (straight < needStraight) continue;  // no loops
                float gain = topH - smoothH(path[0].x, path[0].z);
                float score = gain * 2.f + std::min(len, 80.f) * 0.05f + rng.range(0.f, 0.5f);
                if (score > bestScore) { bestScore = score; best = path; }
            }
            std::reverse(best.begin(), best.end());  // now it flows downhill, ending on the shore
        } else {
        // everything upstream of the target: BFS over the drainage tree from the lake / river cells
        std::vector<int> dist(GN * GN, -1), queue;
        for (int c = 0; c < GN * GN; ++c)
            if (stop(c)) { dist[c] = 0; queue.push_back(c); }
        std::vector<std::vector<int>> kids(GN * GN);
        for (int c = 0; c < GN * GN; ++c)
            if (par[c] >= 0) kids[par[c]].push_back(c);
        for (size_t qi = 0; qi < queue.size(); ++qi)
            for (int k : kids[queue[qi]])
                if (dist[k] < 0) { dist[k] = dist[queue[qi]] + 1; queue.push_back(k); }
        struct SC { float gain; int c; };
        std::vector<SC> sc;
        for (int c = 0; c < GN * GN; ++c) {
            if (dist[c] <= 0 || clearDist(cx(c), cz(c)) < 4.f) continue;
            float len = 2.2f * (float)dist[c];
            if (len < (toLake ? 30.f : 18.f) || len > 120.f) continue;
            sc.push_back({H[c], c});
        }
        std::sort(sc.begin(), sc.end(), [](const SC& a, const SC& b) { return a.gain > b.gain; });
                int tested = 0;
        for (const auto& cand : sc) {
            if (tested >= 80) break;
            int c = cand.c, end = 0;
            flowFrom(c, stop, path, &end);
            float len = 2.2f * (float)path.size();
            if (pathClear(path) < 3.f) continue;
            bool overlap = false;
            for (const auto& ch : channels_)
                for (size_t k = 0; k < ch.pts.size() && !overlap; k += 3)
                    for (size_t m = 0; m + 4 < path.size(); m += 2)
                        if (std::hypot(ch.pts[k].x - path[m].x, ch.pts[k].z - path[m].z) < 7.f) { overlap = true; break; }
            if (overlap) continue;
            if (!toLake && nearLake(path, 4.f)) continue;
            tested++;
            float score = (H[c] - H[end]) * 1.5f + std::min(len, 90.f) * 0.05f - 0.08f * std::hypot(cx(end), cz(end)) + rng.range(0.f, 1.f);
            if (score > bestScore) { bestScore = score; best = path; bestEnd = end; }
        }
        }
        if (best.empty()) { ASH_LOGE("water: no stream %d", si); continue; }
        float endFloor;
        if (toLake) {
            endFloor = lakes_[lakeIdx].level + 0.03f;
        } else {
            endFloor = 0;  // set below, once the river's final course is known
        }
        auto pts = finish(best, 1.2f, rng.range(0.f, 6.f));
        if (!toLake) {
            // end on the bank of the river's final course, at its surface
            const Channel& rv = channels_[riverCell[bestEnd] - 1];
            size_t jn = 0;
            float bd = 1e9f;
            for (size_t k = 0; k < rv.pts.size(); ++k) {
                float d = std::hypot(rv.pts[k].x - pts.back().x, rv.pts[k].z - pts.back().z);
                if (d < bd) { bd = d; jn = k; }
            }
            // the drainage led to the river's course before it was smoothed and meandered: cut the
            // stream where it first reaches the final course, then end it inside the river
            for (size_t m = 0; m < pts.size(); ++m) {
                float md = 1e9f;
                size_t mk = 0;
                for (size_t k = 0; k < rv.pts.size(); ++k) {
                    float d = std::hypot(rv.pts[k].x - pts[m].x, rv.pts[k].z - pts[m].z);
                    if (d < md) { md = d; mk = k; }
                }
                if (md < rv.width[mk] + 3.f && m > 4) { pts.resize(m + 1); jn = mk; break; }
            }
            const P& from = pts[pts.size() > 3 ? pts.size() - 4 : 0];
            P dir = norm({from.x - rv.pts[jn].x, from.z - rv.pts[jn].z});
            pts.back() = {rv.pts[jn].x + dir.x * rv.width[jn] * 0.5f, rv.pts[jn].z + dir.z * rv.width[jn] * 0.5f};
            endFloor = rv.level[jn] + 0.02f;
        }
        channels_.push_back(makeChannel(pts, g.streamWidth, g.streamDepth, g.flow * 1.3f, 0.012f, endFloor, 22.f));
    }
    indexChannels();
    for (size_t i = 0; i < channels_.size(); ++i)
        ASH_LOGI("  water: channel %zu: %zu pts, %.0f m, level %.2f -> %.2f", i, channels_[i].pts.size(), channels_[i].pts.back().y,
                 channels_[i].level.front(), channels_[i].level.back());
    for (const auto& l : lakes_) ASH_LOGI("  water: lake at %.1f, %.1f r %.1f level %.2f", l.x, l.z, l.r, l.level);
}

void World::build(const Biome& b, const TexturePak& tex, const MeshPak& meshes) {
    *this = World();
    cutoutTarget_ = &foliage;  // the copy above took the temporary's addresses
    opaqueTarget_ = &opaque;
    biome = &b;
    BuildContext c{b, tex, meshes, {}, Rng(20251029)};
    auto L = [&](const char* n) {
        int i = tex.find(n);
        if (i < 0) ASH_LOGE("texture %s missing", n);
        return std::max(0, i);
    };
    c.L.flat = L("flat"); c.L.soft = L("soft"); c.L.plaster = L("plaster"); c.L.beam = L("beam");
    c.L.planks = L("planks"); c.L.shingles = L("shingles"); c.L.stone = L("stone_wall");
    c.L.path = b.path.empty() ? L("path_dirt") : L(b.path.c_str());
    c.L.barkPine = L("bark_pine"); c.L.barkOak = L("bark_oak"); c.L.ruin = L("ruin_wall");
    for (const auto& l : tex.layers) c.L.cutout.push_back(l.cutout);
    terrainB = L(b.groundB.c_str());
    glowLayer = b.glow.empty() ? 0 : L(b.glow.c_str());
    capLayer = b.cap.empty() ? -1 : L(b.cap.c_str());
    rippleLayer = L("water_ripple");

    // water first: every height() from here on (layout, scatter, terrain) sees the carved ground
    {
        auto w0 = std::chrono::steady_clock::now();
        genWater();
        ASH_LOGI("  water gen %5.0f ms", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - w0).count());
    }

    auto t0 = std::chrono::steady_clock::now();
    auto lap = [&](const char* what) {
        auto now = std::chrono::steady_clock::now();
        ASH_LOGI("  %-8s %5.0f ms", what, std::chrono::duration<double, std::milli>(now - t0).count());
        t0 = now;
    };
    makePath(c);
    if (b.layout) b.layout(*this, c);  // hand-placed content first: it claims space and colliders
    if (b.npc) makeNpc(c);
    lap("layout");
    for (const auto& r : b.scatter) scatter(c, r);
    lap("scatter");
    makeTerrain(c);
    lap("terrain");
    makeHills(c);
    makeWater(c);
    lap("hills+water");
    sortCells(opaque, opaqueCells);
    sortCells(foliage, foliageCells);
    sortCells(terrain, terrainCells);
    sortCells(grass, grassCells);
    sortCells(clutter, clutterCells);
    sortCells(clutterCut, clutterCutCells);
    ASH_LOGI("cells: opaque %zu, foliage %zu, terrain %zu, grass %zu (%zu verts), clutter %zu + %zu (%zu + %zu verts)",
             opaqueCells.size(), foliageCells.size(), terrainCells.size(), grassCells.size(), grass.verts.size(),
             clutterCells.size(), clutterCutCells.size(), clutter.verts.size(), clutterCut.verts.size());
    ASH_LOGI("world %s: %zu opaque, %zu foliage, %zu terrain, %zu water, %zu npc verts", b.id.c_str(), opaque.verts.size(),
             foliage.verts.size(), terrain.verts.size(), water.verts.size(), npc.verts.size());
}

}  // namespace ash
