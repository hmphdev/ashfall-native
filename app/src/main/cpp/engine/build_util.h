// Small helpers shared by the world builders (world.cpp, structures.cpp).
#pragma once
#include <algorithm>
#include <cmath>

#include "assets.h"
#include "mesh.h"

namespace ash {

inline Material mat(int layer, uint32_t color = 0xffffff, float rough = 1.f, float metal = 0.f, float emissive = 0.f,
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
inline Geo& planarUV(Geo& g, float tile, float rot90 = false) {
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
inline Geo gablePrism(float w, float d, float h) {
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

inline float footprint(const PakMesh& m) { return std::max(m.hi.x - m.lo.x, m.hi.z - m.lo.z) * 0.5f; }


// sRGB hex from a 0..1 colour (for materials tinted with a biome's signature colour).
inline uint32_t hexOf(Vec3 c) {
    auto b = [](float v) { return (uint32_t)std::lround(clampf(v, 0.f, 1.f) * 255.f); };
    return b(c.x) << 16 | b(c.y) << 8 | b(c.z);
}

}  // namespace ash
