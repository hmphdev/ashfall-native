#include "soft.h"

#include <algorithm>
#include <cmath>

namespace ash {

namespace {

constexpr float kStep = 1.f / 60.f;  // fixed substeps, like the tail
constexpr float kIn = 6.f;           // the anchor's acceleration, times this, drags the handle

// body's upper 3x3, transposed: a world offset back into the body's frame (body is rigid, so this
// is its rotation's inverse; breath is a near-uniform scale and is ignored for rotations)
Vec3 toBody(const Mat4& m, Vec3 v) {
    return {m.m[0] * v.x + m.m[1] * v.y + m.m[2] * v.z,
            m.m[4] * v.x + m.m[5] * v.y + m.m[6] * v.z,
            m.m[8] * v.x + m.m[9] * v.y + m.m[10] * v.z};
}

// Soft parts of a rig (a `soft` field), by part index; the name is irrelevant (any soft_ prefix).
std::vector<bool> softParts(const PakRig& rig) {
    std::vector<bool> s(rig.parts.size());
    for (size_t i = 0; i < rig.parts.size(); ++i) s[i] = rig.parts[i].soft >= 0;
    return s;
}

// The soft triangles of a mesh (the tail.cpp extract loop, minus the curve): the region's vertices in
// pack order with each one's weight from its side's handle and the side it belongs to.
void extract(const PakMesh& m, const PakRig& rig, const std::vector<bool>& soft, const uint8_t* sideOfPart,
             const SoftRig& r, SoftRig::Skin& out) {
    std::vector<int> remap(m.verts.size(), -1);
    for (size_t i = 0; i + 2 < m.idx.size(); i += 3) {
        uint32_t a = m.idx[i], b = m.idx[i + 1], c = m.idx[i + 2];
        if (!soft[rig.vertexPart[a]] || !soft[rig.vertexPart[b]] || !soft[rig.vertexPart[c]]) continue;
        for (uint32_t v : {a, b, c}) {
            if (remap[v] < 0) {
                remap[v] = (int)out.verts.size();
                const Vertex& x = m.verts[v];
                int s = sideOfPart[rig.vertexPart[v]];
                const SoftRig::Side& side = r.side[s];
                // the compact support: 1 at the handle, exactly 0 at and beyond the radius
                float d = length(Vec3{x.px, x.py, x.pz} - side.pivot);
                float w = side.radius > 0 ? smoothstep(0.f, 1.f, 1.f - d / side.radius) : 0.f;
                out.verts.push_back(x);
                out.w.push_back(w);
                out.side.push_back((uint8_t)s);
            }
            out.idx.push_back((uint32_t)remap[v]);
        }
    }
}

}  // namespace

uint32_t moveSoftLast(std::vector<uint32_t>& idx, uint32_t first, uint32_t count, uint32_t base,
                      const PakRig& rig) {
    const std::vector<bool> soft = softParts(rig);
    if (std::find(soft.begin(), soft.end(), true) == soft.end()) return 0;  // nobody is soft
    std::vector<uint32_t> body, rest;
    body.reserve(count);
    for (uint32_t i = first; i + 2 < first + count; i += 3) {
        bool t = true;
        for (int k = 0; k < 3; ++k) t = t && soft[rig.vertexPart[idx[i + k] - base]];
        auto& to = t ? rest : body;
        to.insert(to.end(), idx.begin() + i, idx.begin() + i + 3);
    }
    std::copy(body.begin(), body.end(), idx.begin() + first);
    std::copy(rest.begin(), rest.end(), idx.begin() + first + body.size());
    return (uint32_t)rest.size();
}

std::shared_ptr<const SoftRig> SoftRig::build(const PakMesh& full, const PakRig& rig, const PakMesh* lod,
                                              const PakRig* lodRig) {
    // the handles: every part with a `soft` field, sided by its pivot's x (0: the character's left)
    const std::vector<bool> soft = softParts(rig);
    std::vector<uint8_t> sideOfPart(rig.parts.size(), 2);  // 2: not a soft part
    int firstOf[2] = {-1, -1};
    for (size_t i = 0; i < rig.parts.size(); ++i) {
        if (!soft[i]) continue;
        int s = rig.parts[i].pivot.x < 0 ? 1 : 0;
        sideOfPart[i] = (uint8_t)s;
        if (firstOf[s] < 0) firstOf[s] = (int)i;
    }
    if (firstOf[0] < 0 && firstOf[1] < 0) return nullptr;
    auto r = std::make_shared<SoftRig>();
    for (int s = 0; s < 2; ++s)
        if (firstOf[s] >= 0) {
            r->side[s].pivot = rig.parts[firstOf[s]].pivot;
            r->side[s].soft = rig.parts[firstOf[s]].soft;
        }
    // the support radius: the farthest of each side's verts from its handle, plus 15% so the weight's
    // zero (the seam to the static mesh) is past every vertex
    for (size_t v = 0; v < full.verts.size(); ++v) {
        int s = sideOfPart[rig.vertexPart[v]];
        if (s >= 2) continue;
        Vec3 p{full.verts[v].px, full.verts[v].py, full.verts[v].pz};
        r->side[s].radius = std::max(r->side[s].radius, length(p - r->side[s].pivot));
    }
    for (int s = 0; s < 2; ++s) r->side[s].radius *= 1.15f;
    extract(full, rig, soft, sideOfPart.data(), *r, r->skin[0]);
    if (r->skin[0].idx.empty()) return nullptr;
    // the lod skin: only when the lod rig's parts line up (part indices are how the two agree);
    // otherwise the light version draws its static soft region
    r->skin[1] = r->skin[0];
    if (lod && lodRig && lodRig->parts.size() == rig.parts.size()) {
        SoftRig::Skin s;
        extract(*lod, *lodRig, soft, sideOfPart.data(), *r, s);
        if (!s.idx.empty()) r->skin[1] = std::move(s);
    }
    return r;
}

void SoftSim::step(const SoftRig& rig, const Mat4& body, const Mat4& breath, float t) {
    Vec3 anchor[2];
    for (int h = 0; h < 2; ++h) anchor[h] = body.point(breath.point(rig.side[h].pivot));
    if (!live || lastT < 0 || t - lastT > 0.5f || t < lastT) {
        // first sight (or back after a while): hanging quietly at its anchor
        for (int h = 0; h < 2; ++h) {
            pos[h] = anchor[h], vel[h] = {};
            lastAnchor[h] = anchor[h], lastAnchorVel[h] = {};
        }
        live = true;
        acc = 0;
        lastT = t;
    }
    acc += t - lastT;
    lastT = t;
    // a frame's worth of time is a difference of two large floats, so it can land a hair under kStep
    // and cost the chest a whole substep (it would lag the body by a frame); the sliver of debt this
    // leaves in acc is carried and repaid next frame, so the spring does not run fast
    while (acc >= kStep - 1e-4f) {
        acc -= kStep;
        substep(rig, anchor);
    }
}

void SoftSim::substep(const SoftRig& rig, const Vec3 anchor[2]) {
    for (int h = 0; h < 2; ++h) {
        const SoftRig::Side& s = rig.side[h];
        // looser handles (higher `soft`) are slower, less damped springs that sag more; tuned on the
        // ASH_SOFT film: a turn-to-face-you must read at 2.5 m without looking comical
        const float freq = lerpf(4.2f, 1.9f, s.soft);
        const float k = (2.f * PI * freq) * (2.f * PI * freq);
        const float c = 2 * lerpf(0.42f, 0.18f, s.soft) * std::sqrt(k);
        // gravity sag is kept sub-pixel at the 12 m gate (<0.5 mm at rest): the whole region hands
        // back to the static mesh when you walk away, and a bigger resting droop would pop there
        const float sag = s.soft * 0.02f;
        // the anchor's velocity this substep, smoothed 50% (a snap is not a shove); its change is
        // the anchor's acceleration, which drags the handle along - inertia
        const Vec3 av = (anchor[h] - lastAnchor[h]) * (1.f / kStep);
        const Vec3 avSm = lerp(lastAnchorVel[h], av, 0.5f);
        const Vec3 a = (pos[h] - anchor[h]) * (-k) - vel[h] * c + Vec3{0, -9.8f, 0} * sag +
                       (avSm - lastAnchorVel[h]) * (kIn / kStep);
        lastAnchorVel[h] = avSm;
        lastAnchor[h] = anchor[h];
        vel[h] += a * kStep;
        pos[h] += vel[h] * kStep;
        // the handle stays within its support radius: the mesh can neither sink into the ribcage
        // nor fly off
        const Vec3 off = pos[h] - anchor[h];
        const float m = length(off), lim = s.radius * 0.6f;
        if (m > lim) pos[h] = anchor[h] + off * (lim / m);
    }
}

void SoftSim::skin(const SoftRig& rig, const Mat4& body, const Mat4& breath, int which,
                   std::vector<Vertex>& verts, std::vector<uint32_t>& idx) const {
    const SoftRig::Skin& sk = rig.skin[which ? 1 : 0];
    Vec3 off[2];  // each handle's offset from its anchor, in the body's frame
    for (int h = 0; h < 2; ++h) {
        Vec3 anchor = body.point(breath.point(rig.side[h].pivot));
        off[h] = toBody(body, pos[h] - anchor);
    }
    const uint32_t base = (uint32_t)verts.size();
    for (size_t i = 0; i < sk.verts.size(); ++i) {
        const Vertex& x = sk.verts[i];
        Vertex v = x;
        // breathing folded in with the pack's own weight (a), exactly as the static mesh's shader
        // would, so the seam never shows; then the handle's offset, carried by the baked weight
        const Vec3 rest{x.px, x.py, x.pz};
        const Vec3 p = body.point(lerp(rest, breath.point(rest), x.a / 255.f) + off[sk.side[i]] * sk.w[i]);
        const Vec3 n = normalize(body.dir({x.nx / 127.f, x.ny / 127.f, x.nz / 127.f}));
        v.px = p.x, v.py = p.y, v.pz = p.z;
        v.nx = (int8_t)std::lround(clampf(n.x, -1, 1) * 127);
        v.ny = (int8_t)std::lround(clampf(n.y, -1, 1) * 127);
        v.nz = (int8_t)std::lround(clampf(n.z, -1, 1) * 127);
        v.a = 0;     // no breathing: already applied above
        v.wind = 0;  // no head weight, like the tail (the dynamic draw forces identity, but don't rely on it)
        verts.push_back(v);
    }
    for (uint32_t i : sk.idx) idx.push_back(base + i);
}

}  // namespace ash
