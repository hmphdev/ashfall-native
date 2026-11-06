// Procedural geometry: three.js-style primitives baked into one compact vertex format.
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

#include "math.h"

namespace ash {

// 32-byte interleaved vertex. One format for every lit mesh so static scenery
// collapses into a single draw call (textures live in one 2D array).
struct Vertex {
    float px, py, pz;
    int8_t nx, ny, nz, nw;       // nw = ink outline width (0..127)
    uint8_t r, g, b, a;          // sRGB albedo, a = metalness (or alpha for decals)
    float u, v;
    uint8_t layer, rough, emis, wind;  // texture layer, roughness, emissive (255 = unlit), wind/foliage weight
};
static_assert(sizeof(Vertex) == 32, "vertex layout");

// Vertex::layer indexes the world texture array; slices are named in textures.pak (see assets.h).


struct Material {
    uint32_t color = 0xffffff;
    int layer = 0;  // texture array slice (0 = "flat" white)
    float roughness = 1.f;
    float metalness = 0.f;
    float emissive = 0.f;   // added light = albedo * emissive; < 0 means unlit
    float repU = 1.f, repV = 1.f;
    float wind = 0.f;
    float outline = 0.f;    // ink outline width (0..1), stored in Vertex::nw
};

struct Geo {
    std::vector<Vec3> p, n;
    std::vector<Vec2> uv;
    std::vector<uint32_t> idx;
    std::vector<Vec3> col;    // optional per-vertex sRGB tint (multiplies material color)
    std::vector<float> wind;  // optional per-vertex wind weight (overrides material)
    std::vector<float> alpha; // optional per-vertex alpha (decals)

    uint32_t addVertex(Vec3 pos, Vec3 nrm, Vec2 t) {
        p.push_back(pos); n.push_back(nrm); uv.push_back(t);
        return (uint32_t)p.size() - 1;
    }
    void tri(uint32_t a, uint32_t b, uint32_t c) { idx.push_back(a); idx.push_back(b); idx.push_back(c); }
    void computeNormals();
    void displace(const std::function<Vec3(Vec3)>& fn);
    void transform(const Mat4& m);
};

// How much detail the procedural primitives below generate on the calling thread. Chunk builders
// (worker threads) set it for the structures of a mid-distance chunk: there a 2 cm bevel is under a
// pixel, so rounded boxes become plain boxes, round things get half the sides, and parts smaller than
// kTinyPart are left out. Scoped with GeoDetailScope; the default is full detail.
enum GeoDetail : int { GEO_FULL = 0, GEO_SIMPLE = 1 };
GeoDetail geoDetail();
struct GeoDetailScope {
    explicit GeoDetailScope(GeoDetail d);
    ~GeoDetailScope();
    GeoDetail prev;
};
constexpr float kTinyPart = 0.12f;  // metres: largest extent of a part GEO_SIMPLE drops

Geo geoBox(float w, float h, float d);
Geo geoRoundedBox(float w, float h, float d, float radius, int bandSegs = 2);
Geo geoCylinder(float rTop, float rBot, float h, int radial, bool open = false, int heightSegs = 1);
Geo geoSphere(float r, int wSeg, int hSeg, float phiStart = 0, float phiLen = PI * 2,
              float thetaStart = 0, float thetaLen = PI);
Geo geoCapsule(float r, float len, int capSegs, int radial);
Geo geoIcosphere(float r, int detail);
Geo geoTorus(float R, float tube, int radialSegs, int tubularSegs);
Geo geoLathe(const std::vector<Vec2>& pts, int segs);
Geo geoDisc(float r, int segs);  // horizontal, facing +Y

class MeshBuilder {
public:
    std::vector<Vertex> verts;
    std::vector<uint32_t> idx;

    void add(const Geo& g, const Mat4& xf, const Material& mat);
    void clear() { verts.clear(); idx.clear(); }
};

// Bake helpers used by world building.
void addCapsuleBetween(MeshBuilder& mb, const Mat4& parent, Vec3 a, Vec3 b, float radius,
                       const Material& m, int radial = 8);
void addBeamBetween(MeshBuilder& mb, const Mat4& parent, Vec3 a, Vec3 b, float thickness,
                    const Material& m);

}  // namespace ash
