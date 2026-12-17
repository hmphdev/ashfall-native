#include "cloth.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ash {

namespace {

// ---- tuning ------------------------------------------------------------------------------------
// The paper's shapes with a game's magnitudes: stretch and shear conditions scaled by the triangle's
// rest area (so their k is a stiffness per unit area), bending not scaled (it is an angle), damping a
// small fraction of stiffness - at 60 Hz that is roughly critical, so a hem settles instead of ringing.
constexpr float kStep = 1.f / 60.f;
constexpr int kIters = 20;             // CG budget per substep (see the note in solve())
                                       // so the solve is truncated hard and still does not stretch.
constexpr float kDensity = 0.28f;      // kg/m^2: a light woven fabric
constexpr float kStretchK = 3.0e4f;
constexpr float kShearK = 9.0e3f;
constexpr float kBendFirm = 110.f;     // swing 0.5 (a coat, a tabard): holds its cut
constexpr float kBendLoose = 14.f;     // swing 1.0 (a scarf): folds into anything
constexpr float kDampFrac = 0.035f;    // k_d as a fraction of k
constexpr float kDrag = 1.2f;          // 1/s of air drag, mass scaled: the cloth pushes air aside
constexpr float kWindAcc = 2.6f;       // m/s^2 at the gust field's peak, times the particle's coupling
constexpr float kStrideAir = 5.5f;      // m/s^2 at a full stride's swing, the hem's own billow
constexpr float kHullMargin = 0.009f;  // m: how far off the body the cloth stands
constexpr float kFloorClear = 0.014f;  // m above the packed feet: the hem may not go through the ground
constexpr float kLegRadius = 0.052f;   // m: the thigh capsule's radius (the shin's is x0.78), the leg
                                       // the stride swings through the hem (substep)
constexpr float kTight = 0.016f;       // m: a region hugging the body this closely does not simulate
constexpr int kCoarseMax = 40;         // particles per garment (Cordier: ~100 for 4000 fine verts)
constexpr int kCoarseUseFine = 40;     // a garment this small is its own proxy
// What the truncated solve can chew on. A condition contributes h^2 k |dC/dx|^2 / m to A's diagonal
// against the mass term's 1; bending on a small triangle is where that ratio blows up (|dC/dx| ~
// 1/altitude, and the tabard's 3 cm panels and a clustered ponytail's slivers reach 10^4), and a
// ratio that big needs hundreds of CG iterations. So each condition's k is capped to keep the ratio
// here: the cloth stays exactly as stiff as the mesh can afford, and never stiffer than the solve.
constexpr float kMaxStiffRatio = 200.f;
// Bending gets a much lower ceiling than stretching. Both live in the same matrix, and a truncated
// Jacobi-PCG converges on the *spread* between them: let a hinge be 50x stiffer than the mass term and
// the preconditioner is dominated by bending while the shape-holding stretch conditions resolve slowly,
// so the cloth stretches by eye. Measured on the shipped garments over a four second walk, a 900
// ceiling left the skirts 21% stretched at their worst and the tabards at 6x their rest length; 12
// brings the skirts to 0.8% mean and 9% worst. Bending is also the visually forgiving one, so this is
// where the stiffness goes when the mesh cannot afford it.
constexpr float kBendStiffRatio = 12.f;
constexpr float kBendClamp = 1.2f;     // rad: past ~70 degrees of fold the hinge saturates instead of
                                       // letting atan2 wrap through +-pi and push the fold the wrong way
constexpr float kMaxDv = 5.f;          // m/s: a clamp on one step's velocity change
constexpr float kMaxSpeed = 9.f;       // m/s: and on the velocity (a snapped pose is not a shove)
constexpr int kMaxSubsteps = 5;        // after a hitch the cloth catches up this far, then gives up
constexpr float kTransferMax = 0.08f;  // m: a vertex further from every proxy is not on one (pinned)

// ---- small maths ---------------------------------------------------------------------------------
// m is a rotation + translation (the character transform): its inverse is the transpose.
Mat4 rigidInverse(const Mat4& m) {
    Mat4 r = Mat4::identity();
    for (int c = 0; c < 3; ++c)
        for (int rr = 0; rr < 3; ++rr) r.m[c * 4 + rr] = m.m[rr * 4 + c];
    const Vec3 t{m.m[12], m.m[13], m.m[14]};
    const Vec3 it = r.dir(t);
    r.m[12] = -it.x, r.m[13] = -it.y, r.m[14] = -it.z;
    return r;
}

// Rodrigues: v rotated by the shortest arc taking unit a onto unit b. The corners' frames use it, so a
// wrinkle stays on the side of the surface it was authored on instead of shearing off it.
Vec3 arcRotate(Vec3 a, Vec3 b, Vec3 v) {
    const float c = clampf(dot(a, b), -1.f, 1.f);
    if (c > 0.99999f) return v;
    if (c < -0.9999f) {  // opposite: any perpendicular axis will do, picked deterministically
        Vec3 axis = std::fabs(a.x) < 0.9f ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
        axis = normalize(axis - a * dot(axis, a));
        return v - axis * (2.f * dot(axis, v));
    }
    const Vec3 axis = cross(a, b);            // |axis| = sin(theta), a and b being unit
    const float s2 = dot(axis, axis);
    return v * c + cross(axis, v) + axis * (dot(axis, v) * (1.f - c) / s2);
}

// The rotation taking the rest normal onto the deformed one, as a matrix (a corner's local frame).
Mat3 rotFromNormals(Vec3 a, Vec3 b) {
    Mat3 r;
    const Vec3 cx = arcRotate(a, b, Vec3{1, 0, 0});
    const Vec3 cy = arcRotate(a, b, Vec3{0, 1, 0});
    const Vec3 cz = arcRotate(a, b, Vec3{0, 0, 1});
    r.m[0] = cx.x, r.m[1] = cx.y, r.m[2] = cx.z;
    r.m[3] = cy.x, r.m[4] = cy.y, r.m[5] = cy.z;
    r.m[6] = cz.x, r.m[7] = cz.y, r.m[8] = cz.z;
    return r;
}

// The largest k this condition may have without out-running the truncated solve (see kMaxStiffRatio).
float capK(float k, float grad, float minMass, float ratio = kMaxStiffRatio) {
    if (!(grad > 0) || !(minMass > 0)) return k;
    const float h2 = kStep * kStep;
    return std::min(k, ratio * minMass / (h2 * grad * grad));
}

float dotN(const float* a, const float* b, int n) {
    float s = 0;
    for (int i = 0; i < n; ++i) s += a[i] * b[i];
    return s;
}

bool clothName(const std::string& n) { return n.compare(0, 6, "cloth_") == 0; }

// The parts the body hull is built from: not the loose ones (a garment must not collide with itself or
// with another garment through the hull) and not the arms (they hang beside the body and move, so a
// static hull there would be worse than none - the tail's rule, plus cloth).
bool hullName(const std::string& n) {
    return !(n.compare(0, 5, "tail_") == 0 || n.compare(0, 4, "ear_") == 0 ||
             n.compare(0, 8, "upperarm") == 0 || n.compare(0, 7, "forearm") == 0 ||
             n.compare(0, 4, "hand") == 0 || clothName(n));
}

// The shader's wind field (shaders.h, the foliage path) sampled on the CPU, so a gust rolls through a
// skirt and the grass around her together instead of each moving on its own.
Vec3 windAt(Vec3 p, float t, float scale) {
    if (scale <= 0) return {};
    const float gust = 0.55f + 0.45f * std::sin(p.x * 0.031f + p.z * 0.012f - t * 0.33f);
    const float wave = std::sin(p.x * 0.16f + p.z * 0.05f - t * 1.1f) +
                       0.55f * std::sin(p.x * 0.07f - p.z * 0.11f - t * 0.7f + 1.7f);
    return normalize(Vec3{0.85f, 0.06f, 0.53f}) * (wave * gust * (kWindAcc * scale));
}

// The closest point on a triangle to p, as barycentric weights (Ericson, Real-Time Collision
// Detection): the fine transfer needs weights that survive a projection landing outside.
void baryClosest(Vec3 a, Vec3 b, Vec3 c, Vec3 p, float w[3]) {
    const Vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) { w[0] = 1, w[1] = 0, w[2] = 0; return; }
    const Vec3 bp = p - b;
    const float d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) { w[0] = 0, w[1] = 1, w[2] = 0; return; }
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) {
        const float t = d1 / std::max(d1 - d3, 1e-9f);
        w[0] = 1 - t, w[1] = t, w[2] = 0;
        return;
    }
    const Vec3 cp = p - c;
    const float d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) { w[0] = 0, w[1] = 0, w[2] = 1; return; }
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) {
        const float t = d2 / std::max(d2 - d6, 1e-9f);
        w[0] = 1 - t, w[1] = 0, w[2] = t;
        return;
    }
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) {
        const float t = (d4 - d3) / std::max((d4 - d3) + (d5 - d6), 1e-9f);
        w[0] = 0, w[1] = 1 - t, w[2] = t;
        return;
    }
    const float denom = va + vb + vc;
    if (std::fabs(denom) < 1e-12f) { w[0] = 1, w[1] = 0, w[2] = 0; return; }
    w[1] = vb / denom, w[2] = vc / denom, w[0] = 1.f - w[1] - w[2];
}

// One garment's proxy, before it is concatenated into the rig.
struct Proxy {
    std::vector<Vec3> rest;
    std::vector<float> pin, mass, breathW, wind, headW;
    std::vector<uint8_t> slot;  // per particle: the walk-rig slot its verts ride (the majority)
    std::vector<std::array<int, 3>> tris;
    bool ok = false;
};

// Vertex clustering (the coarse level). Pinned and free vertices never share a cluster, so a waist ring
// stays a ring of kinematic anchors instead of half a cluster drifting off the hips.
Proxy cluster(const std::vector<Vec3>& pos, const std::vector<float>& pin, const std::vector<float>& mass,
              const std::vector<float>& breathW, const std::vector<float>& headW,
              const std::vector<uint8_t>& slot, const std::vector<uint32_t>& tri, float windW) {
    Proxy out;
    const int n = (int)pos.size();
    if (n < 3) return out;
    if (n <= kCoarseUseFine) {  // small enough to be its own proxy: a scarf, a tabard panel
        out.rest = pos, out.pin = pin, out.mass = mass, out.breathW = breathW;
        out.slot = slot, out.headW = headW;
        out.wind.assign(n, windW);
        for (size_t t = 0; t + 2 < tri.size(); t += 3)
            out.tris.push_back({(int)tri[t], (int)tri[t + 1], (int)tri[t + 2]});
        out.ok = !out.tris.empty();
        return out;
    }
    Vec3 lo = pos[0], hi = pos[0];
    for (const Vec3& p : pos) {
        lo.x = std::min(lo.x, p.x), lo.y = std::min(lo.y, p.y), lo.z = std::min(lo.z, p.z);
        hi.x = std::max(hi.x, p.x), hi.y = std::max(hi.y, p.y), hi.z = std::max(hi.z, p.z);
    }
    const float span = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
    float cell = std::max(span / 5.f, 0.02f);
    std::vector<int> id(n);
    std::vector<std::pair<uint64_t, int>> keys;
    keys.reserve(n);
    int count = 0;
    for (int attempt = 0; attempt < 24; ++attempt) {
        keys.clear();
        for (int i = 0; i < n; ++i) {
            const uint64_t ix = (uint64_t)std::max(0, (int)((pos[i].x - lo.x) / cell));
            const uint64_t iy = (uint64_t)std::max(0, (int)((pos[i].y - lo.y) / cell));
            const uint64_t iz = (uint64_t)std::max(0, (int)((pos[i].z - lo.z) / cell));
            keys.push_back({(((ix * 4093u + iy) * 4093u + iz) * 2u) + (pin[i] > 0.5f ? 1u : 0u), i});
        }
        std::sort(keys.begin(), keys.end());
        count = 0;
        for (size_t k = 0; k < keys.size();) {
            size_t e = k;
            while (e < keys.size() && keys[e].first == keys[k].first) ++e;
            for (size_t j = k; j < e; ++j) id[keys[j].second] = count;
            ++count;
            k = e;
        }
        if (count <= kCoarseMax || cell > span * 2.f) break;
        cell *= 1.3f;
    }
    if (count < 3) return out;
    out.rest.assign(count, {}), out.pin.assign(count, 0), out.mass.assign(count, 0);
    out.breathW.assign(count, 0), out.wind.assign(count, windW), out.headW.assign(count, 0);
    out.slot.assign(count, RIG_HIPS);
    std::vector<int> hits(count, 0);
    std::vector<int> votes((size_t)count * RIG_SLOTS, 0);  // the cluster's majority slot
    for (int i = 0; i < n; ++i) {
        out.rest[id[i]] = out.rest[id[i]] + pos[i];
        out.mass[id[i]] += mass[i];
        out.breathW[id[i]] += breathW[i];
        out.headW[id[i]] += headW[i];
        out.pin[id[i]] = std::max(out.pin[id[i]], pin[i] > 0.5f ? 1.f : 0.f);
        ++votes[(size_t)id[i] * RIG_SLOTS + slot[i]];
        ++hits[id[i]];
    }
    for (int c = 0; c < count; ++c) {
        const float inv = 1.f / std::max(hits[c], 1);
        out.rest[c] = out.rest[c] * inv;
        out.breathW[c] *= inv;
        out.headW[c] *= inv;
        int best = 0;
        for (int s = 1; s < RIG_SLOTS; ++s)
            if (votes[(size_t)c * RIG_SLOTS + s] > votes[(size_t)c * RIG_SLOTS + best]) best = s;
        out.slot[c] = (uint8_t)best;
        if (out.pin[c] > 0.5f) out.mass[c] = 0;
    }
    // coarse triangles: the fine ones through the cluster map, degenerates dropped, duplicates merged
    std::vector<uint64_t> seen;
    seen.reserve(tri.size() / 3);
    const uint64_t B = (uint64_t)count + 1;
    for (size_t t = 0; t + 2 < tri.size(); t += 3) {
        const int a = id[tri[t]], b = id[tri[t + 1]], c = id[tri[t + 2]];
        if (a == b || b == c || a == c) continue;
        const int mn = std::min({a, b, c}), mx = std::max({a, b, c});
        const int md = a + b + c - mn - mx;
        const uint64_t key = ((uint64_t)mn * B + (uint64_t)md) * B + (uint64_t)mx;
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
        seen.push_back(key);
        out.tris.push_back({a, b, c});
    }
    out.ok = out.tris.size() >= 2 && count >= 3;
    return out;
}

// A garment whose chain root is its only attachment (a ponytail: no body vertices at all). Verts on the
// root part within `reach` of the closest of them are pinned; the rest of the chain swings.
struct RootPin {
    int part = -1;
    Vec3 pivot;
    float reach = 0;
};

// the rig's nested shapes, so the sim below reads like the paper instead of like scope resolution
using Particle = ClothRig::Particle;
using Tri = ClothRig::Tri;
using Hinge = ClothRig::Hinge;
using Fine = ClothRig::Fine;

}  // namespace

// ---- the region and its reordering ---------------------------------------------------------------

std::vector<bool> clothParts(const PakRig& rig) {
    std::vector<bool> c(rig.parts.size());
    for (size_t i = 0; i < rig.parts.size(); ++i) c[i] = clothName(rig.parts[i].name);
    return c;
}

uint32_t moveClothLast(std::vector<uint32_t>& idx, uint32_t first, uint32_t count, uint32_t base,
                       const PakRig& rig) {
    const std::vector<bool> cloth = clothParts(rig);
    if (std::find(cloth.begin(), cloth.end(), true) == cloth.end()) return 0;  // nobody wears cloth
    std::vector<uint32_t> body, rest;
    body.reserve(count);
    for (uint32_t i = first; i + 2 < first + count; i += 3) {
        // any vertex on a cloth part takes the whole triangle: a waist band rides on `hips`, and
        // leaving those seam triangles static would crack the skirt away from the body it hangs from
        bool t = false;
        for (int k = 0; k < 3; ++k) t = t || cloth[rig.vertexPart[idx[i + k] - base]];
        auto& to = t ? rest : body;
        to.insert(to.end(), idx.begin() + i, idx.begin() + i + 3);
    }
    std::copy(body.begin(), body.end(), idx.begin() + first);
    std::copy(rest.begin(), rest.end(), idx.begin() + first + body.size());
    return (uint32_t)rest.size();
}

// ---- the rig -------------------------------------------------------------------------------------

namespace {

// One connected component of the region: its fine vertices (pack indices), its triangles and whether
// each vertex is kinematic.
struct Piece {
    std::vector<uint32_t> verts, tri;
    std::vector<int> local;   // pack index -> index in verts (-1 outside)
    std::vector<float> pin;
};

// The connected components of the region of `m` (triangles touching a cloth part).
std::vector<Piece> piecesOf(const PakMesh& m, const PakRig& rig, const std::vector<bool>& cloth) {
    std::vector<Piece> out;
    std::vector<int> vid(m.verts.size(), -1);
    std::vector<uint32_t> rvert, rtri;
    for (size_t i = 0; i + 2 < m.idx.size(); i += 3) {
        const uint32_t a = m.idx[i], b = m.idx[i + 1], c = m.idx[i + 2];
        if (!cloth[rig.vertexPart[a]] && !cloth[rig.vertexPart[b]] && !cloth[rig.vertexPart[c]]) continue;
        for (uint32_t v : {a, b, c})
            if (vid[v] < 0) {
                vid[v] = (int)rvert.size();
                rvert.push_back(v);
            }
        rtri.push_back(a), rtri.push_back(b), rtri.push_back(c);
    }
    if (rtri.empty()) return out;
    std::vector<int> up(rvert.size());
    for (size_t i = 0; i < up.size(); ++i) up[i] = (int)i;
    auto find = [&](int a) {
        while (up[a] != a) up[a] = up[up[a]], a = up[a];
        return a;
    };
    for (size_t t = 0; t + 2 < rtri.size(); t += 3) {
        const int a = find(vid[rtri[t]]);
        for (int k = 1; k < 3; ++k) {
            const int b = find(vid[rtri[t + k]]);
            if (a != b) up[b] = a;
        }
    }
    std::unordered_map<int, int> compOf;
    for (size_t t = 0; t + 2 < rtri.size(); t += 3) {
        const int comp = find(vid[rtri[t]]);
        auto it = compOf.find(comp);
        if (it == compOf.end()) {
            out.emplace_back();
            it = compOf.emplace(comp, (int)out.size() - 1).first;
        }
        Piece& pc = out[it->second];
        if (pc.local.empty()) pc.local.assign(m.verts.size(), -1);
        for (int k = 0; k < 3; ++k) {
            const uint32_t v = rtri[t + k];
            if (pc.local[v] < 0) {
                pc.local[v] = (int)pc.verts.size();
                pc.verts.push_back(v);
                pc.pin.push_back(cloth[rig.vertexPart[v]] ? 0.f : 1.f);  // a body vertex is an anchor
            }
        }
        pc.tri.push_back(rtri[t]), pc.tri.push_back(rtri[t + 1]), pc.tri.push_back(rtri[t + 2]);
    }
    return out;
}

}  // namespace

std::shared_ptr<const ClothRig> ClothRig::build(const PakMesh& full, const PakRig& rig, const PakMesh* lod,
                                                const PakRig* lodRig) {
    const std::vector<bool> cloth = clothParts(rig);
    if (std::find(cloth.begin(), cloth.end(), true) == cloth.end()) return nullptr;
    const std::vector<Piece> pieces = piecesOf(full, rig, cloth);
    if (pieces.empty()) return nullptr;

    auto r = std::make_shared<ClothRig>();
    r->floorY = full.lo.y;

    // ---- the body hull the garment drapes over (the tail.cpp builder, minus the loose parts) ----
    constexpr int kSectors = 24;
    const int hips = rig.find("hips"), head = rig.find("head");
    const int thighL = rig.find("thigh_L"), thighR = rig.find("thigh_R");
    const Vec3 axis = hips >= 0 ? rig.parts[hips].pivot : Vec3{0, 0.9f, 0};
    const float neck = head >= 0 ? rig.parts[head].pivot.y : 1.4f;
    // where the legs begin: below this the hull is thighs, whose walk-cycle swing the sim carries
    // (the stride kicks the hem through the thigh frames, substep)
    r->legY = (thighL >= 0 || thighR >= 0)
                  ? std::min(thighL >= 0 ? rig.parts[thighL].pivot.y : 1e9f,
                             thighR >= 0 ? rig.parts[thighR].pivot.y : 1e9f) - 0.04f
                  : 1e9f;
    if (thighL >= 0) {
        r->legPiv[0] = rig.parts[thighL].pivot;
        r->legPiv[1] = thighR >= 0 ? rig.parts[thighR].pivot : rig.parts[thighL].pivot;
        const int shinL = rig.find("shin_L");
        r->legKneeY = shinL >= 0 ? rig.parts[shinL].pivot.y : r->legPiv[0].y - 0.45f;
        r->legFootY = full.lo.y + 0.05f;
    }
    r->axisX = axis.x, r->axisZ = axis.z;
    r->hullY0 = full.lo.y;
    r->hullRows = std::max(1, (int)std::ceil((neck - full.lo.y) / r->hullDy));
    {
        std::vector<float> h((size_t)r->hullRows * kSectors, 0.f);
        std::vector<bool> keep(rig.parts.size());
        for (size_t i = 0; i < rig.parts.size(); ++i) keep[i] = hullName(rig.parts[i].name);
        for (size_t v = 0; v < full.verts.size(); ++v) {
            const Vertex& x = full.verts[v];
            const int part = rig.vertexPart[v];
            if (!keep[part]) continue;
            if (part == head && x.py > neck) continue;  // the head itself, not the hair hanging below
            const int row = (int)((x.py - r->hullY0) / r->hullDy);
            if (row < 0 || row >= r->hullRows) continue;
            const float dx = x.px - axis.x, dz = x.pz - axis.z;
            const int sec = (int)((std::atan2(dx, dz) + PI) / (2 * PI) * kSectors) % kSectors;
            h[(size_t)row * kSectors + sec] = std::max(h[(size_t)row * kSectors + sec], std::hypot(dx, dz));
        }
        // a sector's neighbours too, so nothing slips through between two samples
        r->hull.assign(h.size(), 0.f);
        for (int row = 0; row < r->hullRows; ++row)
            for (int s = 0; s < kSectors; ++s) {
                float m = 0;
                for (int ds = -1; ds <= 1; ++ds)
                    m = std::max(m, h[(size_t)row * kSectors + (s + ds + kSectors) % kSectors]);
                r->hull[(size_t)row * kSectors + s] = m;
            }
    }

    // ---- which garments simulate, and their proxies ----
    // A chain root is a cloth part whose parent is not cloth; for a garment with no body vertices at all
    // (a ponytail hangs off `head`) that root is the attachment, and only its first ring is pinned.
    std::vector<RootPin> rootPins;
    struct Local {
        int first = 0, count = 0;
        std::vector<Vec3> rest;
        std::vector<std::array<int, 3>> tris;
        std::vector<bool> parts;  // cloth-chain labels belonging to this garment (shared across LODs)
    };
    std::vector<Local> locals(pieces.size());
    for (size_t g = 0; g < pieces.size(); ++g) {
        const Piece& pc = pieces[g];
        const int n = (int)pc.verts.size();
        std::vector<Vec3> pos(n);
        std::vector<float> mass(n, 0.f), breathW(n, 0.f), headW(n, 0.f);
        std::vector<uint8_t> slotIn(n);
        for (int i = 0; i < n; ++i) {
            const Vertex& x = full.verts[pc.verts[i]];
            pos[i] = {x.px, x.py, x.pz};
            breathW[i] = x.a / 255.f;
            headW[i] = x.wind / 255.f;
            slotIn[i] = rigPartSlot(rig.parts[rig.vertexPart[pc.verts[i]]].name);
        }
        // lumped mass from the fine surface: a third of each triangle's area times the fabric's density
        for (size_t t = 0; t + 2 < pc.tri.size(); t += 3) {
            const int ia = pc.local[pc.tri[t]], ib = pc.local[pc.tri[t + 1]], ic = pc.local[pc.tri[t + 2]];
            const float m = kDensity * length(cross(pos[ib] - pos[ia], pos[ic] - pos[ia])) * 0.25f;
            mass[ia] += m, mass[ib] += m, mass[ic] += m;
        }
        bool anyBody = false;
        for (int i = 0; i < n; ++i) anyBody = anyBody || pc.pin[i] > 0.5f;
        std::vector<float> pin = pc.pin;
        if (!anyBody) {
            // the root part's first ring is the attachment; how far it reaches is measured, not guessed
            int rootPart = -1;
            for (uint32_t v : pc.verts) {
                const int p = rig.vertexPart[v];
                const int par = rig.parts[p].parent;
                if (cloth[p] && (par < 0 || par >= (int)rig.parts.size() || !cloth[par])) { rootPart = p; break; }
            }
            if (rootPart < 0) { ++r->garmentsSkipped; continue; }  // nothing to hang it from
            const Vec3 piv = rig.parts[rootPart].pivot;
            float dmin = 1e9f;
            for (int i = 0; i < n; ++i) {
                if (rig.vertexPart[pc.verts[i]] != rootPart) continue;
                dmin = std::min(dmin, length(pos[i] - piv));
            }
            const float reach = dmin + 0.018f;
            for (int i = 0; i < n; ++i)
                if (rig.vertexPart[pc.verts[i]] == rootPart && length(pos[i] - piv) < reach) pin[i] = 1.f;
            RootPin rp;
            rp.part = rootPart, rp.pivot = piv, rp.reach = reach;
            rootPins.push_back(rp);
        }

        // tight or floating (Cordier's classification): how far the garment stands off the body hull.
        // Something hugging the hull has nowhere to go, and its own springs would only explode it.
        float clear = 0;
        int freeVerts = 0;
        for (int i = 0; i < n; ++i) {
            if (pin[i] > 0.5f) continue;
            ++freeVerts;
            clear += std::hypot(pos[i].x - r->axisX, pos[i].z - r->axisZ) - r->hullAt(pos[i]);
        }
        if (freeVerts == 0 || clear / freeVerts < kTight) { ++r->garmentsSkipped; continue; }

        // the chain's looseness (rig.json's `swing`): how freely it follows the body
        float swing = 0, swings = 0;
        for (uint32_t v : pc.verts) {
            const int p = rig.vertexPart[v];
            if (cloth[p] && rig.parts[p].swing >= 0) swing += rig.parts[p].swing, swings += 1;
        }
        swing = swings > 0 ? swing / swings : 0.7f;

        std::vector<uint32_t> ltri(pc.tri.size());
        for (size_t t = 0; t < pc.tri.size(); ++t) ltri[t] = (uint32_t)pc.local[pc.tri[t]];
        const Proxy px = cluster(pos, pin, mass, breathW, headW, slotIn, ltri, 0.45f + swing);
        if (!px.ok) { ++r->garmentsSkipped; continue; }

        Local& L = locals[g];
        L.parts.resize(cloth.size());
        for (uint32_t v : pc.verts) L.parts[rig.vertexPart[v]] = true;
        L.first = (int)r->part.size();
        L.count = (int)px.rest.size();
        L.rest = px.rest;
        L.tris = px.tris;
        for (int i = 0; i < L.count; ++i) {
            Particle p;
            p.rest = px.rest[i];
            p.pin = px.pin[i];
            p.breathW = clampf(px.breathW[i], 0.f, 1.f);
            p.wind = px.wind[i];
            p.slot = px.slot[i];
            p.headW = clampf(px.headW[i], 0.f, 1.f);
            p.invMass = (px.pin[i] > 0.5f || px.mass[i] <= 1e-7f) ? 0.f : 1.f / px.mass[i];
            r->part.push_back(p);
        }
        Garment gm;
        gm.first = (uint32_t)L.first, gm.count = (uint32_t)L.count;
        r->garments.push_back(gm);

        const float bendK = lerpf(kBendFirm, kBendLoose, clampf(swing, 0.f, 1.f));
        const int triBase = (int)r->tris.size();
        for (const auto& t : px.tris) {
            Tri tri;
            tri.p[0] = (uint16_t)(L.first + t[0]);
            tri.p[1] = (uint16_t)(L.first + t[1]);
            tri.p[2] = (uint16_t)(L.first + t[2]);
            const Vec3 X0 = px.rest[t[0]], X1 = px.rest[t[1]], X2 = px.rest[t[2]];
            const Vec3 e1 = X1 - X0, e2 = X2 - X0;
            const Vec3 cr = cross(e1, e2);
            const float area2 = length(cr);
            if (area2 < 1e-9f) continue;  // degenerate: no frame to measure stretch in
            const Vec3 t1 = normalize(e1);
            const Vec3 t2 = normalize(cross(cr, t1));
            // the rest frame's 2x2 inverse, a constant: u1 = (|e1|, 0), u2 = (e2.t1, e2.t2), and
            // B^-1 = [u2y, -u2x; 0, u1x] / det with det = u1x * u2y, so that at rest w_u = t1 and
            // w_v = t2 (unit and orthogonal: every condition reads zero on the authored shape)
            const float u1x = length(e1), u2x = dot(e2, t1), u2y = dot(e2, t2);
            const float det = u1x * u2y;
            if (std::fabs(det) < 1e-12f) continue;
            tri.inv[0] = u2y / det, tri.inv[1] = -u2x / det, tri.inv[2] = 0.f, tri.inv[3] = u1x / det;
            tri.a = area2 * 0.5f;
            // the stretch/shear gradient is ~a/edge, so this cap only bites on slivers
            float mMin = 1e30f;
            for (int k = 0; k < 3; ++k) {
                const float im = r->part[tri.p[k]].invMass;
                if (im > 0) mMin = std::min(mMin, 1.f / im);
            }
            if (mMin > 1e29f) continue;  // an entirely pinned triangle has nothing to solve
            const float gTri = tri.a * std::max({std::fabs(tri.inv[0]), std::fabs(tri.inv[1]),
                                                 std::fabs(tri.inv[2]), std::fabs(tri.inv[3])});
            tri.kStretch = capK(kStretchK, gTri, mMin);
            tri.kShear = capK(kShearK, gTri, mMin);
            tri.kDamp = kDampFrac * tri.kStretch;
            r->tris.push_back(tri);
        }
        // hinges: the proxy's interior edges, each aiming at its authored dihedral angle
        std::unordered_map<uint64_t, int> edge;
        for (int t = triBase; t < (int)r->tris.size(); ++t) {
            const Tri& tri = r->tris[t];
            for (int e = 0; e < 3; ++e) {
                const int i = tri.p[e], j = tri.p[(e + 1) % 3];
                const uint64_t key = (uint64_t)std::min(i, j) * 65536u + (uint64_t)std::max(i, j);
                auto it = edge.find(key);
                if (it == edge.end()) { edge.emplace(key, t); continue; }
                const Tri& other = r->tris[it->second];
                // each triangle's own winding, as indices into the hinge's four particles
                Hinge hg;
                hg.p[0] = (uint16_t)i, hg.p[1] = (uint16_t)j;
                int oppA = -1, oppB = -1;
                for (int k = 0; k < 3; ++k) {
                    if (tri.p[k] != i && tri.p[k] != j) oppA = k;
                    if (other.p[k] != i && other.p[k] != j) oppB = k;
                }
                if (oppA < 0 || oppB < 0) continue;  // not a manifold edge: leave it alone
                hg.p[2] = tri.p[oppA], hg.p[3] = other.p[oppB];
                const int id[4] = {hg.p[0], hg.p[1], hg.p[2], hg.p[3]};
                auto at = [&](int v) {
                    for (int k = 0; k < 4; ++k)
                        if (id[k] == v) return k;
                    return -1;
                };
                bool bad = false;
                for (int k = 0; k < 3; ++k) {
                    const int ia = at(tri.p[k]), ib = at(other.p[k]);
                    if (ia < 0 || ib < 0) bad = true;
                    hg.a[k] = (uint8_t)ia, hg.b[k] = (uint8_t)ib;
                }
                if (bad) continue;
                const Vec3 P0 = r->part[hg.p[0]].rest, P1 = r->part[hg.p[1]].rest;
                const Vec3 A0 = r->part[tri.p[0]].rest, A1 = r->part[tri.p[1]].rest, A2 = r->part[tri.p[2]].rest;
                const Vec3 B0 = r->part[other.p[0]].rest, B1 = r->part[other.p[1]].rest,
                           B2 = r->part[other.p[2]].rest;
                const Vec3 cA = cross(A1 - A0, A2 - A0), cB = cross(B1 - B0, B2 - B0);
                if (length(cA) < 1e-9f || length(cB) < 1e-9f) continue;
                const Vec3 nA = normalize(cA), nB = normalize(cB);
                const Vec3 uh = normalize(P1 - P0);
                hg.rest = std::atan2(dot(cross(nA, nB), uh), dot(nA, nB));
                // the bend gradient is ~1/altitude: this is where a fine or slivery proxy out-runs the
                // truncated solve, so the cap decides how stiff a tabard panel or a clustered ponytail
                // gets to be - as stiff as it can be simulated, never stiffer
                const float Le = length(P1 - P0);
                const float gBend =
                    Le > 1e-9f ? Le * std::max(1.f / length(cA), 1.f / length(cB)) : 0.f;
                float mMin = 1e30f;
                for (int k = 0; k < 4; ++k) {
                    const float im = r->part[hg.p[k]].invMass;
                    if (im > 0) mMin = std::min(mMin, 1.f / im);
                }
                hg.k = mMin > 1e29f ? bendK : capK(bendK, gBend, mMin, kBendStiffRatio);
                hg.kDamp = kDampFrac * hg.k;
                r->hinges.push_back(hg);
            }
        }
    }
    if (r->part.empty() || r->tris.empty()) return nullptr;

    // ---- per particle: rest normal, incident triangles, rest area (the fold signal's denominator) ----
    const int np = (int)r->part.size();
    r->nrmRest.assign(np, {});
    r->restArea.assign(np, 0.f);
    std::vector<std::vector<int>> of(np), nb(np);
    for (int t = 0; t < (int)r->tris.size(); ++t) {
        const Tri& tri = r->tris[t];
        const Vec3 X0 = r->part[tri.p[0]].rest, X1 = r->part[tri.p[1]].rest, X2 = r->part[tri.p[2]].rest;
        const Vec3 cr = cross(X1 - X0, X2 - X0);
        const float len = length(cr);
        if (len < 1e-12f) continue;
        const float area = len * 0.5f;
        const Vec3 n = cr * (1.f / len);
        for (int k = 0; k < 3; ++k) {
            r->nrmRest[tri.p[k]] = r->nrmRest[tri.p[k]] + n * area;
            r->restArea[tri.p[k]] += area / 3.f;
            of[tri.p[k]].push_back(t);
            for (int o = 0; o < 3; ++o)
                if (o != k) nb[tri.p[k]].push_back(tri.p[o]);
        }
    }
    for (int i = 0; i < np; ++i) r->nrmRest[i] = normalize(r->nrmRest[i]);
    r->triStart.assign(np + 1, 0);
    for (int i = 0; i < np; ++i) r->triStart[i + 1] = r->triStart[i] + (int)of[i].size();
    r->triOf.assign((size_t)std::max(r->triStart.back(), 0), 0);
    for (int i = 0; i < np; ++i)
        for (size_t k = 0; k < of[i].size(); ++k) r->triOf[(size_t)r->triStart[i] + k] = of[i][k];

    // Anything the conditions never reach would fall for ever: walk out from the anchors and pin the
    // rest (a clustering that cut a garment in two fails closed instead of dropping a panel).
    {
        std::vector<char> seen(np, 0);
        std::vector<int> stack;
        for (int i = 0; i < np; ++i)
            if (r->part[i].invMass <= 0) seen[i] = 1, stack.push_back(i);
        while (!stack.empty()) {
            const int i = stack.back();
            stack.pop_back();
            for (int j : nb[i])
                if (!seen[j]) seen[j] = 1, stack.push_back(j);
        }
        for (int i = 0; i < np; ++i)
            if (!seen[i]) r->part[i].invMass = 0, r->part[i].pin = 1;
    }

    // What the animator authored is the collision data (Cordier's pruning, minus the training set): a
    // particle whose rest already sits inside the body hull is trim the artist put there, and a hull
    // that pushes it out every step fights the constraints until the garment walks off the body. Only
    // cloth authored clear of the hull - a skirt around the legs, a cloak around the back - collides.
    for (int i = 0; i < np; ++i) {
        const Vec3 q = r->part[i].rest;
        r->part[i].clear = std::hypot(q.x - r->axisX, q.z - r->axisZ) - r->hullAt(q);
    }

    // ---- the block-CSR pattern of A ----
    {
        std::vector<std::pair<int, int>> pairs;
        pairs.reserve(r->tris.size() * 9 + r->hinges.size() * 16 + (size_t)np);
        auto free_ = [&](int i) { return r->part[i].invMass > 0; };
        for (const auto& tri : r->tris)
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b)
                    if (free_(tri.p[a]) && free_(tri.p[b])) pairs.push_back({tri.p[a], tri.p[b]});
        for (const auto& hg : r->hinges)
            for (int a = 0; a < 4; ++a)
                for (int b = 0; b < 4; ++b)
                    if (free_(hg.p[a]) && free_(hg.p[b])) pairs.push_back({hg.p[a], hg.p[b]});
        for (int i = 0; i < np; ++i) pairs.push_back({i, i});  // every row keeps its diagonal
        std::sort(pairs.begin(), pairs.end());
        pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
        r->rowStart.assign(np + 1, 0);
        r->col.reserve(pairs.size());
        for (size_t k = 0; k < pairs.size(); ++k) {
            r->col.push_back(pairs[k].second);
            ++r->rowStart[pairs[k].first + 1];
        }
        for (int i = 0; i < np; ++i) r->rowStart[i + 1] += r->rowStart[i];
        auto slotOf = [&](int i, int j) {
            const auto key = std::make_pair(i, j);
            auto lo = std::lower_bound(pairs.begin(), pairs.end(), key);
            return (lo == pairs.end() || *lo != key) ? -1 : (int)(lo - pairs.begin());
        };
        r->diagSlot.assign(np, -1);
        for (int i = 0; i < np; ++i) r->diagSlot[i] = slotOf(i, i);
        for (auto& tri : r->tris)
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b) tri.slot[a * 3 + b] = slotOf(tri.p[a], tri.p[b]);
        for (auto& hg : r->hinges)
            for (int a = 0; a < 4; ++a)
                for (int b = 0; b < 4; ++b) hg.slot[a * 4 + b] = slotOf(hg.p[a], hg.p[b]);
    }

    // ---- the packed skins and their transfer ----
    auto extract = [&](const PakMesh& m, const PakRig& rg, ClothRig::Skin& out) {
        const std::vector<bool> cl = clothParts(rg);
        std::vector<int> remap(m.verts.size(), -1);
        std::vector<uint8_t> sourcePart;  // LOD vertex order can differ; identity comes from its rig
        for (size_t i = 0; i + 2 < m.idx.size(); i += 3) {
            const uint32_t a = m.idx[i], b = m.idx[i + 1], c = m.idx[i + 2];
            if (!cl[rg.vertexPart[a]] && !cl[rg.vertexPart[b]] && !cl[rg.vertexPart[c]]) continue;
            for (uint32_t v : {a, b, c}) {
                if (remap[v] < 0) {
                    remap[v] = (int)out.verts.size();
                    out.verts.push_back(m.verts[v]);
                    Fine f;
                    const int part = rg.vertexPart[v];
                    sourcePart.push_back(rg.vertexPart[v]);
                    f.slot = rigPartSlot(rg.parts[part].name);
                    // a body vertex is an anchor; so is a chain root's first ring where the root is the
                    // only attachment (the same rule the proxy was built with, applied to this mesh)
                    f.pin = cl[part] ? 0.f : 1.f;
                    if (f.pin < 0.5f)
                        for (const RootPin& rp : rootPins)
                            if (part == rp.part) {
                                const Vertex& x = m.verts[v];
                                if (length(Vec3{x.px, x.py, x.pz} - rp.pivot) < rp.reach) f.pin = 1.f;
                            }
                    out.fine.push_back(f);
                }
                out.idx.push_back((uint32_t)remap[v]);
            }
        }
        // every vertex projects onto the proxy's rest surface: three corners and barycentric weights.
        // A vertex that reaches no proxy within kTransferMax belongs to a garment that does not
        // simulate, and is drawn exactly as the static mesh would.
        for (size_t i = 0; i < out.verts.size(); ++i) {
            Fine& f = out.fine[i];
            if (f.pin > 0.5f) continue;
            const Vertex& x = out.verts[i];
            const Vec3 p{x.px, x.py, x.pz};
            float best = 1e9f, bw[3] = {1, 0, 0};
            uint16_t bc[3] = {};
            int found = -1;
            for (const Local& L : locals) {
                // Close layers are intentional. A fitted scarf with no proxy of its own
                // must stay on the torso, not get pulled off the shirt by the skirt's hem.
                if (!L.count || !L.parts[sourcePart[i]]) continue;
                for (const auto& t : L.tris) {
                    const Vec3 A = L.rest[t[0]], B = L.rest[t[1]], C = L.rest[t[2]];
                    float w[3];
                    baryClosest(A, B, C, p, w);
                    const float d = length(A * w[0] + B * w[1] + C * w[2] - p);
                    if (d >= best) continue;
                    best = d, found = 1;
                    bw[0] = w[0], bw[1] = w[1], bw[2] = w[2];
                    bc[0] = (uint16_t)(L.first + t[0]), bc[1] = (uint16_t)(L.first + t[1]),
                    bc[2] = (uint16_t)(L.first + t[2]);
                }
            }
            if (found < 0 || best > kTransferMax) { f.pin = 1.f; continue; }
            f.c[0] = bc[0], f.c[1] = bc[1], f.c[2] = bc[2];
            f.w[0] = bw[0], f.w[1] = bw[1], f.w[2] = bw[2];
        }
    };
    extract(full, rig, r->skin[0]);
    if (r->skin[0].idx.empty()) return nullptr;
    r->skin[1] = r->skin[0];
    if (lod && lodRig && lodRig->parts.size() == rig.parts.size()) {
        ClothRig::Skin s;
        extract(*lod, *lodRig, s);
        if (!s.idx.empty()) r->skin[1] = std::move(s);
    }
    return r;
}

float ClothRig::hullAt(Vec3 q) const {
    constexpr int kSectors = 24;
    // interpolated between rows and sectors: a stepped hull would snap a particle from cell to cell
    const float fy = (q.y - hullY0) / hullDy - 0.5f;
    if (fy < -0.5f || fy > hullRows - 0.5f) return 0;
    int r0 = (int)std::floor(fy);
    const float ty = fy - r0;
    const int r1 = std::min(r0 + 1, hullRows - 1);
    r0 = std::max(r0, 0);
    const float dx = q.x - axisX, dz = q.z - axisZ;
    const float fs = (std::atan2(dx, dz) + PI) / (2 * PI) * kSectors - 0.5f;
    int s0 = (int)std::floor(fs);
    const float ts = fs - s0;
    s0 = (s0 % kSectors + kSectors) % kSectors;
    const int s1 = (s0 + 1) % kSectors;
    auto at = [&](int rr, int s) { return hull[(size_t)rr * kSectors + s]; };
    return lerpf(lerpf(at(r0, s0), at(r0, s1), ts), lerpf(at(r1, s0), at(r1, s1), ts), ty);
}

// ---- the sim -------------------------------------------------------------------------------------

// The pinned target: where the static mesh draws this particle this frame - the shader's own
// formula (shaders.h FIXED_SKIN 1), slot pose first, then breathing, then the head-weight blend.
// The body-only formula the sim used to use ignored the walk rig entirely, and a straight walk is a
// constant-velocity frame - constant velocity excites nothing, so a skirt hung dead while its owner
// strolled and only turns and stops moved it. With the hips' stride twist (and the legs' swing, via
// the hull) in the anchors, every step pumps the garment.
Vec3 pinnedTarget(const ClothRig& rig, int i, const Mat4& body, const Mat4& head, const Mat4& breath,
                  const Mat4 rigXf[RIG_SLOTS]) {
    const Particle& pp = rig.part[i];
    const Vec3 posed = rigXf[pp.slot].point(pp.rest);
    const Vec3 b = lerp(posed, breath.point(posed), pp.breathW);
    return pp.headW > 0.003f ? lerp(body.point(b), head.point(b), pp.headW) : body.point(b);
}

void ClothSim::step(const ClothRig& rig, const Mat4& body, const Mat4& head, const Mat4& breath,
                    const Mat4 rigXf[RIG_SLOTS], float t, float wind) {
    const int n = (int)rig.part.size();
    if ((int)x.size() != n) {
        x.assign(n, {}), v.assign(n, {});
        rot.assign(n, {}), fold.assign(n, 1.f), fext_.assign(n, {});
        qc_.assign(n, {}), nrm_.assign(n, {}), area_.assign(n, 0.f);
        A_.assign(rig.col.size() * 9, 0.f);
        b_.assign((size_t)n * 3, 0.f), dv_.assign((size_t)n * 3, 0.f);
        r_.assign((size_t)n * 3, 0.f), z_.assign((size_t)n * 3, 0.f);
        p_.assign((size_t)n * 3, 0.f), q_.assign((size_t)n * 3, 0.f);
        live = false, lastT = -1, acc = 0;
    }
    const Mat4 inv = rigidInverse(body);
    if (!live || lastT < 0 || t - lastT > 0.5f || t < lastT) {
        // first sight, or back after a while: hanging as authored, at rest (no warm-up drape to pop in)
        for (int i = 0; i < n; ++i) {
            x[i] = pinnedTarget(rig, i, body, head, breath, rigXf);
            v[i] = {};
        }
        live = true, acc = 0, lastT = t;
        frames(rig, inv, breath, rigXf);
        return;
    }
    // A frame's worth of time arrives as the difference of two large floats, so it can land a few tens
    // of nanoseconds under kStep and cost the garment a whole substep: the anchors would lag the body
    // by a frame and the seam would buzz. Tolerate the rounding; the sliver of debt it leaves in acc
    // is carried and repaid by the next frame, so the cloth does not run fast.
    acc = std::min(acc + (t - lastT), kMaxSubsteps * kStep);
    lastT = t;
    int steps = 0;
    while (acc >= kStep - 1e-4f && steps < kMaxSubsteps) {
        acc -= kStep;
        substep(rig, body, head, breath, rigXf, t, wind);
        ++steps;
    }
    frames(rig, inv, breath, rigXf);
}

void ClothSim::substep(const ClothRig& rig, const Mat4& body, const Mat4& head, const Mat4& breath,
                       const Mat4 rigXf[RIG_SLOTS], float t, float wind) {
    const float h = kStep;
    const int n = (int)rig.part.size();
    const Mat4 inv = rigidInverse(body);
    // the slot poses and their inverses, once per substep: every particle lives in its own slot's
    // unposed frame (the hull and the rest shape are authored there), and the legs swing within it
    Mat4 slotInv[RIG_SLOTS];
    for (int s = 0; s < RIG_SLOTS; ++s) slotInv[s] = rigidInverse(rigXf[s]);
    // the legs in each slot's frame: evalRig composes the thigh with the hips, so the slot's own pose
    // must be taken back out to get the thigh's swing relative to the frame the particle unposes to
    Mat4 legL[RIG_SLOTS], legR[RIG_SLOTS];
    for (int s = 0; s < RIG_SLOTS; ++s) {
        legL[s] = slotInv[s] * rigXf[RIG_THIGH_L];
        legR[s] = slotInv[s] * rigXf[RIG_THIGH_R];
    }
    // no leg swing (idle, or the rig off): the thigh equals the hips and the leg test is the static one
    const bool legs = std::memcmp(rigXf[RIG_THIGH_L].m, rigXf[RIG_HIPS].m, sizeof(Mat4)) != 0 ||
                      std::memcmp(rigXf[RIG_THIGH_R].m, rigXf[RIG_HIPS].m, sizeof(Mat4)) != 0;
    // the anchors first: they are where the body carries their rest position this substep, and they move
    // at the speed that took them there - a walk, a turn or a hop arrives through the conditions
    for (int i = 0; i < n; ++i) {
        const Particle& pp = rig.part[i];
        if (pp.invMass > 0) continue;
        const Vec3 tgt = pinnedTarget(rig, i, body, head, breath, rigXf);
        Vec3 nv = (tgt - x[i]) * (1.f / h);
        const float sp = length(nv);
        if (sp > kMaxSpeed) nv = nv * (kMaxSpeed / sp);
        v[i] = nv;
        x[i] = tgt;
    }
    // external forces: gravity, the shared wind field, and the air the cloth pushes aside.
    // The stride's own air rides along: a leg swinging through shoves the hem ahead of it, and on
    // a stroll that billow at cadence is most of a garment's walk - the authored flare floats the
    // panels off the legs (at a stroll nothing touches), so the shove arrives as air. The thigh
    // itself is the drive: identity when idle or unrigged, so this vanishes on a still character.
    const Vec3 fwd = normalize(Vec3{body.m[8], body.m[9], body.m[10]});
    const float stride = rigXf[RIG_THIGH_L].m[9];  // the swing's sine: zero until a leg swings
    for (int i = 0; i < n; ++i) {
        const Particle& pp = rig.part[i];
        if (pp.invMass <= 0) { fext_[i] = {}; continue; }
        const float m = 1.f / pp.invMass;
        Vec3 a{0, -9.8f, 0};
        a = a + windAt(x[i], t, wind * pp.wind);
        const float depth = clampf((rig.legY - pp.rest.y) / 0.45f, 0.f, 1.f);  // the hem, not the waist
        a = a + fwd * (kStrideAir * stride * depth * pp.wind);
        a = a - v[i] * kDrag;
        fext_[i] = a * m;
    }
    solve(rig, h);
    // collisions as position alteration (BW's y): the hull of the body, then the ground
    for (int i = 0; i < n; ++i) {
        const Particle& pp = rig.part[i];
        if (pp.invMass <= 0) continue;
        Vec3 dv{dv_[3 * i], dv_[3 * i + 1], dv_[3 * i + 2]};
        const float dl = length(dv);
        if (dl > kMaxDv) dv = dv * (kMaxDv / dl);
        v[i] = v[i] + dv;
        const float sp = length(v[i]);
        if (sp > kMaxSpeed) v[i] = v[i] * (kMaxSpeed / sp);
        x[i] = x[i] + v[i] * h;

        Vec3 q = inv.point(x[i]);
        bool hit = false;
        const uint8_t s = pp.slot;
        Vec3 qL = slotInv[s].point(q);  // the particle in its own slot's unposed frame
        const float R = pp.clear > kHullMargin ? rig.hullAt(qL) + kHullMargin : -1.f;
        if (R > 0) {
            const float dx = qL.x - rig.axisX, dz = qL.z - rig.axisZ;
            const float d = std::hypot(dx, dz);
            if (d < R) {
                // most of the way out, so a hem resting on a leg does not buzz
                const float out = d + (R - d) * 0.7f;
                if (d < 1e-4f) {
                    qL.z = rig.axisZ - out;  // dead centre: out the back
                } else {
                    qL.x = rig.axisX + dx / d * out;
                    qL.z = rig.axisZ + dz / d * out;
                }
                hit = true;
            }
        }
        // the stride's thighs, swinging in this slot's frame: a walking leg kicks the hem, the
        // collision that makes a skirt read as cloth on a straight walk and not a latched cone
        if (legs && qL.y < rig.legY) {
            for (int side = 0; side < 2; ++side) {
                const Mat4& leg = side == 0 ? legL[s] : legR[s];
                // the thigh's pose about its own pivot: two capsules (thigh to knee, knee to ankle)
                const Vec3 a = leg.point(rig.legPiv[side]);
                const Vec3 b = leg.point({rig.legPiv[side].x, rig.legKneeY, rig.legPiv[side].z});
                const Vec3 c = leg.point({rig.legPiv[side].x, rig.legFootY, rig.legPiv[side].z});
                const Vec3* seg[2][2] = {{&a, &b}, {&b, &c}};
                for (int segi = 0; segi < 2; ++segi) {
                    const Vec3 A = *seg[segi][0], B = *seg[segi][1];
                    const float kLeg = segi == 0 ? kLegRadius : kLegRadius * 0.78f;
                    Vec3 ab = B - A;
                    const float ll = length(ab);
                    if (ll < 1e-5f) continue;
                    ab = ab * (1.f / ll);
                    const float tt = clampf(dot(qL - A, ab), 0.f, ll);
                    const Vec3 cp = A + ab * tt;
                    const float dd = length(qL - cp);
                    if (dd < kLeg && dd > 1e-6f) {
                        const float out = dd + (kLeg - dd) * 0.7f;
                        qL = qL + (qL - cp) * ((out - dd) / dd);
                        hit = true;
                    }
                }
            }
        }
        if (pp.rest.y > rig.floorY + kFloorClear && qL.y < rig.floorY + kFloorClear)
            qL.y = rig.floorY + kFloorClear, hit = true;
        if (!hit) continue;
        // the contact is not velocity: drop the inward part and rub a little along the surface,
        // all in the same unposed frame the correction was measured in
        Vec3 lv = slotInv[s].dir(inv.dir(v[i]));
        const float ddx = qL.x - rig.axisX, ddz = qL.z - rig.axisZ;
        const float d = std::hypot(ddx, ddz);
        if (d > 1e-5f) {
            const Vec3 radial{ddx / d, 0, ddz / d};
            const float in = dot(lv, radial);
            if (in < 0) lv = lv - radial * in;
        }
        if (qL.y <= rig.floorY + kFloorClear + 1e-5f && lv.y < 0) lv.y = 0;
        lv = lv * 0.86f;  // friction against the legs
        x[i] = body.point(rigXf[s].point(qL));
        v[i] = body.dir(rigXf[s].dir(lv));
    }
}

void ClothSim::solve(const ClothRig& rig, float h) {
    const int n = (int)rig.part.size();
    const int n3 = n * 3;
    std::fill(A_.begin(), A_.end(), 0.f);
    std::fill(b_.begin(), b_.end(), 0.f);
    // the mass matrix and the external forces; a pinned row is the identity with a zero right-hand
    // side, which is the same thing as BW's zero inverse-mass block, and needs no separate filter
    for (int i = 0; i < n; ++i) {
        const Particle& pp = rig.part[i];
        float* D = &A_[(size_t)rig.diagSlot[i] * 9];
        if (pp.invMass <= 0) {
            D[0] = D[4] = D[8] = 1.f;
            continue;
        }
        const float m = 1.f / pp.invMass;
        D[0] = D[4] = D[8] = m;
        b_[3 * i] = h * fext_[i].x;
        b_[3 * i + 1] = h * fext_[i].y;
        b_[3 * i + 2] = h * fext_[i].z;
    }
    // one pass over the conditions fills both A and b: with Cdot = sum_i (dC/dx_i) . v_i,
    //   A_ij += (h^2 k + h k_d) (dC/dx_i)(dC/dx_j)^T
    //   b_i  -= h (k C + (k_d + h k) Cdot) dC/dx_i
    // which is h(f0 + h df/dx v0) with df/dx = -k (dC/dx)(dC/dx)^T and df/dv = -k_d (dC/dx)(dC/dx)^T.
    auto addCond = [&](int np, const uint16_t* pp, const Vec3* g, float C, float k, float kd,
                       const int* slot) {
        float cd = 0;
        for (int a = 0; a < np; ++a) cd += dot(g[a], v[pp[a]]);
        const float coef = h * (k * C + (kd + h * k) * cd);
        const float ha = h * h * k + h * kd;
        for (int a = 0; a < np; ++a) {
            const int i = pp[a];
            if (rig.part[i].invMass > 0) {
                b_[3 * i] -= coef * g[a].x;
                b_[3 * i + 1] -= coef * g[a].y;
                b_[3 * i + 2] -= coef * g[a].z;
            }
            for (int bb = 0; bb < np; ++bb) {
                const int s = slot[a * np + bb];
                if (s < 0) continue;
                float* B = &A_[(size_t)s * 9];
                const Vec3& ga = g[a];
                const Vec3& gb = g[bb];
                B[0] += ha * ga.x * gb.x; B[1] += ha * ga.x * gb.y; B[2] += ha * ga.x * gb.z;
                B[3] += ha * ga.y * gb.x; B[4] += ha * ga.y * gb.y; B[5] += ha * ga.y * gb.z;
                B[6] += ha * ga.z * gb.x; B[7] += ha * ga.z * gb.y; B[8] += ha * ga.z * gb.z;
            }
        }
    };
    // stretch and shear: three conditions on one triangle, in its rest frame
    for (const Tri& t : rig.tris) {
        const Vec3 x0 = x[t.p[0]], x1 = x[t.p[1]], x2 = x[t.p[2]];
        const Vec3 d1 = x1 - x0, d2 = x2 - x0;
        const Vec3 wu = d1 * t.inv[0] + d2 * t.inv[2];
        const Vec3 wv = d1 * t.inv[1] + d2 * t.inv[3];
        const float lu = length(wu), lv = length(wv);
        if (lu < 1e-7f || lv < 1e-7f) continue;  // collapsed: no direction to give a gradient
        const Vec3 uu = wu * (1.f / lu), uv = wv * (1.f / lv);
        Vec3 g[3][3];
        g[0][1] = uu * (t.a * t.inv[0]); g[0][2] = uu * (t.a * t.inv[2]);
        g[0][0] = Vec3{} - g[0][1] - g[0][2];
        g[1][1] = uv * (t.a * t.inv[1]); g[1][2] = uv * (t.a * t.inv[3]);
        g[1][0] = Vec3{} - g[1][1] - g[1][2];
        g[2][1] = (wv * t.inv[0] + wu * t.inv[1]) * t.a;
        g[2][2] = (wv * t.inv[2] + wu * t.inv[3]) * t.a;
        g[2][0] = Vec3{} - g[2][1] - g[2][2];
        const float C[3] = {t.a * (lu - 1.f), t.a * (lv - 1.f), t.a * dot(wu, wv)};
        const float k[3] = {t.kStretch, t.kStretch, t.kShear};
        for (int c = 0; c < 3; ++c) addCond(3, t.p, g[c], C[c], k[c], t.kDamp, t.slot);
    }
    // bending: the dihedral angle about an interior edge, against the authored one
    for (const Hinge& hg : rig.hinges) {
        Vec3 P[4] = {x[hg.p[0]], x[hg.p[1]], x[hg.p[2]], x[hg.p[3]]};
        const Vec3 e1 = P[hg.a[1]] - P[hg.a[0]], e2 = P[hg.a[2]] - P[hg.a[0]];
        const Vec3 cA = cross(e1, e2);
        const float lA = length(cA);
        const Vec3 f1 = P[hg.b[1]] - P[hg.b[0]], f2 = P[hg.b[2]] - P[hg.b[0]];
        const Vec3 cB = cross(f1, f2);
        const float lB = length(cB);
        const Vec3 e = P[1] - P[0];
        const float L = length(e);
        if (lA < 1e-9f || lB < 1e-9f || L < 1e-9f) continue;
        const Vec3 nA = cA * (1.f / lA), nB = cB * (1.f / lB), uh = e * (1.f / L);
        float C = std::atan2(dot(cross(nA, nB), uh), dot(nA, nB)) - hg.rest;
        if (C > PI) C -= 2 * PI;
        else if (C < -PI) C += 2 * PI;
        // saturate instead of letting a fold past ~70 degrees wrap through +-pi and run away
        C = clampf(C, -kBendClamp, kBendClamp);
        // d(theta)/d(nA) = nA x uh and d(theta)/d(nB) = uh x nB, then the chain rule through each
        // triangle's own normal: d(n)/d(r3) = (G x e1)/|c|, d(n)/d(r2) = -(G x e2)/|c|,
        // d(n)/d(r1) = (G x (e2 - e1))/|c|
        Vec3 g[4] = {};
        const Vec3 GA = cross(nA, uh), GB = cross(uh, nB);
        const float iA = 1.f / lA, iB = 1.f / lB;
        g[hg.a[2]] = g[hg.a[2]] + cross(GA, e1) * iA;
        g[hg.a[1]] = g[hg.a[1]] - cross(GA, e2) * iA;
        g[hg.a[0]] = g[hg.a[0]] + cross(GA, e2 - e1) * iA;
        g[hg.b[2]] = g[hg.b[2]] + cross(GB, f1) * iB;
        g[hg.b[1]] = g[hg.b[1]] - cross(GB, f2) * iB;
        g[hg.b[0]] = g[hg.b[0]] + cross(GB, f2 - f1) * iB;
        addCond(4, hg.p, g, C, hg.k, hg.kDamp, hg.slot);
    }

    // modified PCG, preconditioned by the diagonal blocks (BW's P = diag(1/A_ii))
    std::fill(dv_.begin(), dv_.end(), 0.f);
    std::vector<float> dinv((size_t)n * 3, 1.f);
    for (int i = 0; i < n; ++i) {
        const float* D = &A_[(size_t)rig.diagSlot[i] * 9];
        dinv[3 * i] = D[0] > 1e-9f ? 1.f / D[0] : 0.f;
        dinv[3 * i + 1] = D[4] > 1e-9f ? 1.f / D[4] : 0.f;
        dinv[3 * i + 2] = D[8] > 1e-9f ? 1.f / D[8] : 0.f;
    }
    auto matVec = [&](const float* in, float* out) {
        std::fill(out, out + n3, 0.f);
        for (int i = 0; i < n; ++i) {
            float acc[3] = {0, 0, 0};
            for (int k = rig.rowStart[i]; k < rig.rowStart[i + 1]; ++k) {
                const float* B = &A_[(size_t)k * 9];
                const float* xi = &in[3 * rig.col[k]];
                acc[0] += B[0] * xi[0] + B[1] * xi[1] + B[2] * xi[2];
                acc[1] += B[3] * xi[0] + B[4] * xi[1] + B[5] * xi[2];
                acc[2] += B[6] * xi[0] + B[7] * xi[1] + B[8] * xi[2];
            }
            out[3 * i] = acc[0], out[3 * i + 1] = acc[1], out[3 * i + 2] = acc[2];
        }
    };
    r_ = b_;
    for (int i = 0; i < n3; ++i) z_[i] = r_[i] * dinv[i], p_[i] = z_[i];
    float rz = dotN(r_.data(), z_.data(), n3);
    // A settled garment still needs the full solve every step (gravity never stops pushing and the wind
    // field keeps moving), so kIters is a budget rather than a ceiling: measured on the shipped
    // garments, the squared residual is still above 1e-5 of its start after 20 iterations.
    iters = 0;
    for (int it = 0; it < kIters; ++it) {
        ++iters;
        matVec(p_.data(), q_.data());
        const float pq = dotN(p_.data(), q_.data(), n3);
        if (!(pq > 1e-14f)) break;  // no longer definite: stop with what converged (never NaN)
        const float alpha = rz / pq;
        for (int i = 0; i < n3; ++i) dv_[i] += alpha * p_[i], r_[i] -= alpha * q_[i];
        const float rn = dotN(r_.data(), r_.data(), n3);
        if (rn < 1e-16f) break;
        for (int i = 0; i < n3; ++i) z_[i] = r_[i] * dinv[i];
        const float rz2 = dotN(r_.data(), z_.data(), n3);
        if (!(std::fabs(rz2) > 1e-20f)) break;
        const float beta = rz2 / rz;
        rz = rz2;
        for (int i = 0; i < n3; ++i) p_[i] = z_[i] + beta * p_[i];
    }
}

void ClothSim::frames(const ClothRig& rig, const Mat4& inv, const Mat4& breath,
                      const Mat4 rigXf[RIG_SLOTS]) {
    const int n = (int)rig.part.size();
    if (n == 0) return;
    if ((int)qc_.size() != n) qc_.assign(n, {}), nrm_.assign(n, {}), area_.assign(n, 0.f);
    // the proxy in its own slot's unposed frame: the fold signal is a ratio of areas and the rotation
    // goes from the rest normal to the deformed one, so both are the same in either frame - the
    // unposed frame is where the hull, the rest shape and skin()'s static target all live
    for (int i = 0; i < n; ++i) {
        qc_[i] = rigidInverse(rigXf[rig.part[i].slot]).point(inv.point(x[i]));
        nrm_[i] = {}, area_[i] = 0.f;
    }
    for (const Tri& t : rig.tris) {
        const Vec3 A = qc_[t.p[0]], B = qc_[t.p[1]], C = qc_[t.p[2]];
        const Vec3 cr = cross(B - A, C - A);
        const float len = length(cr);
        if (len < 1e-12f) continue;
        const float a = len * 0.5f;
        const Vec3 nn = cr * (1.f / len);
        for (int k = 0; k < 3; ++k) {
            nrm_[t.p[k]] = nrm_[t.p[k]] + nn * a;
            area_[t.p[k]] += a / 3.f;
        }
    }
    float off = 0;
    for (int i = 0; i < n; ++i) {
        const float l = length(nrm_[i]);
        if (rig.part[i].invMass <= 0 || l < 1e-9f) {
            rot[i] = Mat3{};
            fold[i] = 1.f;
            continue;
        }
        rot[i] = rotFromNormals(rig.nrmRest[i], nrm_[i] * (1.f / l));
        fold[i] = rig.restArea[i] > 1e-9f ? clampf(area_[i] / rig.restArea[i], 0.f, 2.f) : 1.f;
        const Particle& pp = rig.part[i];
        off = std::max(off, length(qc_[i] - lerp(pp.rest, breath.point(pp.rest), pp.breathW)));
    }
    maxOff = off;
}

void ClothSim::skin(const ClothRig& rig, const Mat4& body, const Mat4& head, const Mat4& breath,
                    const Mat4 rigXf[RIG_SLOTS], int which, float fade, std::vector<Vertex>& verts,
                    std::vector<uint32_t>& idx) const {
    const ClothRig::Skin& sk = rig.skin[which ? 1 : 0];
    const int n = (int)rig.part.size();
    const uint32_t base = (uint32_t)verts.size();
    for (size_t i = 0; i < sk.verts.size(); ++i) {
        Vertex out = sk.verts[i];
        const Fine& f = sk.fine[i];
        const Vec3 rest{out.px, out.py, out.pz};
        const Vec3 nrm{out.nx / 127.f, out.ny / 127.f, out.nz / 127.f};
        const float headW = out.wind / 255.f;  // the pak's head weight, read before it is zeroed
        const Mat4& S = rigXf[f.slot];
        // the static mesh's own position for this vertex, the shader's formula exactly (shaders.h
        // FIXED_SKIN 1): slot pose, then breathing, then (below) the head-weight blend. It is posed
        // once and unposed again so the sim blend happens in the one frame the transfer lives in.
        const Vec3 posed = S.point(rest);
        const Vec3 stat = rigidInverse(S).point(lerp(posed, breath.point(posed), out.a / 255.f));
        const float w = fade * (1.f - f.pin);
        Vec3 y = stat, nn = nrm;
        float ao = 1.f;
        if (w > 0.f && n > 0) {
            Vec3 ty{}, tn{};
            float ta = 0, tw = 0;
            for (int k = 0; k < 3; ++k) {
                if (f.w[k] <= 0) continue;
                const int c = f.c[k];
                const Vec3 q = qc_[c];
                const Vec3 d = rest - rig.part[c].rest;
                ty = ty + (q + rot[c].apply(d)) * f.w[k];
                tn = tn + rot[c].apply(nrm) * f.w[k];
                ta += fold[c] * f.w[k];
                tw += f.w[k];
            }
            if (tw > 0) {
                const float s = 1.f / tw;
                y = lerp(stat, ty * s, w);
                nn = normalize(lerp(nrm, tn * s, w));
                ao = lerpf(1.f, ta * s, w);
            }
        }
        // the head blend is the static formula's, so it only applies where the vertex is drawn at
        // its static position - pinned, or handed back at the gate. The sim's own position already
        // inherited the head's motion through its pinned ring.
        const float hm = headW * (1.f - w);
        const Vec3 yc = S.point(y);
        const Vec3 p = hm > 0.003f ? lerp(body.point(yc), head.point(yc), hm) : body.point(yc);
        const Vec3 nw = normalize(body.dir(S.dir(nn)));
        out.px = p.x, out.py = p.y, out.pz = p.z;
        out.nx = (int8_t)std::lround(clampf(nw.x, -1, 1) * 127);
        out.ny = (int8_t)std::lround(clampf(nw.y, -1, 1) * 127);
        out.nz = (int8_t)std::lround(clampf(nw.z, -1, 1) * 127);
        // a fold darkens its own albedo and thickens its own ink line: the anime shade offset and
        // outline width, both per vertex (Motomura), computed from the deformation instead of painted
        const float crease = clampf((1.f - ao) * 3.5f, 0.f, 1.f);
        if (crease > 0.001f) {
            const float shade = 1.f - 0.30f * crease;
            auto mul = [&](uint8_t c) {
                const float s = c / 255.f;
                return (uint8_t)std::lround(255.f * clampf(std::sqrt(s * s * shade), 0.f, 1.f));
            };
            out.r = mul(out.r), out.g = mul(out.g), out.b = mul(out.b);
            const int ink = (int)std::lround(out.nw * (0.80f + 0.20f * crease));
            out.nw = (int8_t)clampf(ink, 0, 127);
        }
        out.a = 0;     // no breathing in the shader: it is folded in above
        out.wind = 0;  // no head weight, like the tail and the chest
        verts.push_back(out);
    }
    for (uint32_t i : sk.idx) idx.push_back(base + i);
}

}  // namespace ash
