#include "soft.h"

#include <algorithm>
#include <cmath>

namespace ash {

namespace {

constexpr float kStep = 1.f / 60.f;  // fixed substeps, like the tail
constexpr float kIn = 1.5f;         // the body's acceleration, times this, drives the flesh
constexpr float kMaxInertia = 6.f;     // m/s^2: the most body acceleration may shove the flesh
constexpr float kSeamFade = 0.25f;     // of the support radius: the ease-down to a seam vert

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
//
// The weight is two falloffs multiplied. The radial one is the compact support of the paper: 1 at
// the handle, 0 at the support radius (the farthest vert * 1.15, so every vert of the region sits
// inside it). But the drawn region's boundary is not the far side of that ball - it is wherever
// all-soft triangles end, and the pipeline's claim follows vertex labels, not the ball: the cut
// runs along triangle connectivity (a neckline, a side seam), through verts well inside the
// support. A vert that also appears in a mixed triangle is drawn twice - displaced by w here, at
// rest in the static batch - so unless its weight is exactly 0 the two copies tear apart by
// w * the handle's excursion (a 13 cm convulsion at w 0.67 was a 9 cm slit through the shirt).
// The seam fade takes every such vert to 0 and eases its neighbours down over a quarter of the
// radius, so the hand-back is continuous wherever the cut actually falls.
void extract(const PakMesh& m, const PakRig& rig, const std::vector<bool>& soft, const uint8_t* sideOfPart,
             const SoftRig& r, SoftRig::Skin& out) {
    // the seam verts: soft verts that also appear in a mixed triangle (one with a static vert)
    std::vector<uint8_t> inSkin(m.verts.size(), 0), inMixed(m.verts.size(), 0);
    for (size_t i = 0; i + 2 < m.idx.size(); i += 3) {
        const bool s[3] = {soft[rig.vertexPart[m.idx[i]]], soft[rig.vertexPart[m.idx[i + 1]]],
                           soft[rig.vertexPart[m.idx[i + 2]]]};
        const int n = (int)s[0] + (int)s[1] + (int)s[2];
        if (n == 3)
            inSkin[m.idx[i]] = inSkin[m.idx[i + 1]] = inSkin[m.idx[i + 2]] = 1;
        else if (n > 0)
            for (int k = 0; k < 3; ++k)
                if (s[k]) inMixed[m.idx[i + k]] = 1;
    }
    std::vector<Vec3> seam;
    for (size_t v = 0; v < m.verts.size(); ++v)
        if (inSkin[v] && inMixed[v])
            seam.push_back({m.verts[v].px, m.verts[v].py, m.verts[v].pz});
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
                Vec3 rest{x.px, x.py, x.pz};
                // the compact support: 1 at the handle, exactly 0 at and beyond the radius
                float d = length(rest - side.pivot);
                float w = side.radius > 0 ? smoothstep(0.f, 1.f, 1.f - d / side.radius) : 0.f;
                // ...times the ease-down to the nearest seam vert (0 there, 1 past a quarter radius)
                if (!seam.empty()) {
                    float best = 1e9f;
                    for (const Vec3& p : seam) best = std::min(best, length(rest - p));
                    w *= smoothstep(0.f, 1.f, best / (side.radius * kSeamFade));
                }
                out.verts.push_back(x);
                out.w.push_back(w);
                out.side.push_back((uint8_t)s);
            }
            out.idx.push_back((uint32_t)remap[v]);
        }
    }
}

// Where a side's free lower edge hangs, relative to its pivot: below the pole by a third of the
// support radius. The edge is a separate mass, so the bottom of the region lags the top.
Vec3 edgeAnchor(const SoftRig::Side& s) { return s.pivot - Vec3{0, s.radius * 0.33f, 0}; }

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

void SoftSim::step(const SoftRig& rig, const Mat4& body, const Mat4& torso, const Mat4& breath,
                   float t) {
    Vec3 anchor[2][2];
    for (int h = 0; h < 2; ++h) {
        // the pivot the way the static mesh draws it: the torso's walk pose, then breathing
        anchor[h][0] = body.point(breath.point(torso.point(rig.side[h].pivot)));
        anchor[h][1] = body.point(breath.point(torso.point(edgeAnchor(rig.side[h]))));
    }
    if (!live || lastT < 0 || t - lastT > 0.5f || t < lastT) {
        // first sight (or back after a while): hanging quietly at its anchors
        for (int h = 0; h < 2; ++h)
            for (int e = 0; e < 2; ++e) {
                pos[h][e] = anchor[h][e], vel[h][e] = {};
                lastAnchor[h][e] = anchor[h][e], lastAnchorVel[h][e] = {}, lastInertia[h][e] = {};
            }
        live = true;
        acc = 0;
        lastT = t;
    }
    // The handles simulate in the body's co-moving frame: whatever the walk pose does to the
    // anchors - a patrol's motion, its bob, the lurch of its onset - is applied to them
    // kinematically (pos rides the anchor's per-frame travel), and the spring only ever feels the
    // flesh's own displacement from rest. A spring that had to *track* common-mode motion was
    // forced by the walk's own ~2 Hz bob, right on the free edge's natural frequency, and pumped a
    // 2 cm input into an 8 cm flap; a walk's onset (a velocity step no second-order system can
    // follow) threw the whole region 8 cm off the body before it caught up. What the flesh should
    // feel of the walk is its acceleration, and only that: measured once per frame (not per
    // substep - a frame that runs two substeps sees the same anchor in both, and the per-substep
    // read sawtoothed the velocity and pumped a plain walk into a 13 cm convulsion), smoothed 50%
    // (a walk blending in ramps over a couple of frames; a snapped pose over one) and capped
    // (the tail's kMaxAccel idiom, tail.cpp): the bob reads as a small jiggle, a teleport is not
    // a shove.
    const float dt = std::max(t - lastT, 1e-4f);
    Vec3 inertia[2][2];
    for (int h = 0; h < 2; ++h)
        for (int e = 0; e < 2; ++e) {
            // ride the anchor: the handles' positions follow the body, rigidly
            const Vec3 d = anchor[h][e] - lastAnchor[h][e];
            pos[h][e] += d;
            // the flesh's own driving signal: the anchors' acceleration, kIn times it, capped and
            // then smoothed - in that order. Capping the raw force and smoothing what passed keeps
            // the cap a bound on the shove while a ramping blend-in (the walk's onset spreads its
            // acceleration over a few frames) reads as one small kick; smoothing first let the cap
            // flatten the ramp into a plateau and deliver five times the impulse.
            const Vec3 raw = d * (1.f / dt);
            Vec3 f = (raw - lastAnchorVel[h][e]) * (kIn / dt);
            const float fm = length(f);
            if (fm > kMaxInertia) f = f * (kMaxInertia / fm);
            inertia[h][e] = lerp(lastInertia[h][e], f, 0.5f);
            lastInertia[h][e] = inertia[h][e];
            lastAnchorVel[h][e] = raw;
            lastAnchor[h][e] = anchor[h][e];
        }
    acc += dt;
    lastT = t;
    // a frame's worth of time is a difference of two large floats, so it can land a hair under kStep
    // and cost the chest a whole substep (it would lag the body by a frame); the sliver of debt this
    // leaves in acc is carried and repaid next frame, so the spring does not run fast
    while (acc >= kStep - 1e-4f) {
        acc -= kStep;
        substep(rig, anchor, inertia);
    }
}

void SoftSim::substep(const SoftRig& rig, const Vec3 anchor[2][2], const Vec3 inertia[2][2]) {
    for (int h = 0; h < 2; ++h) {
        const SoftRig::Side& s = rig.side[h];
        // looser handles (higher `soft`) are slower, less damped springs that sag more; tuned on the
        // ASH_SOFT film: a turn-to-face-you must read at 2.5 m without looking comical. The edge is
        // the looser of the two masses on the side: it is the part that hangs free.
        for (int e = 0; e < 2; ++e) {
            const float edge = e == 1 ? 0.62f : 0.f;  // the free edge's share of the looseness
            const float soft = clampf(s.soft + edge * (1.f - s.soft), 0.f, 1.f);
            const float freq = lerpf(4.2f, 1.9f, soft);
            const float k = (2.f * PI * freq) * (2.f * PI * freq);
            const float c = 2 * lerpf(0.42f, 0.18f, soft) * std::sqrt(k);
            // gravity sag is kept sub-pixel at the 12 m gate (<0.5 mm at rest): the whole region hands
            // back to the static mesh when you walk away, and a bigger resting droop would pop there.
            // The edge sags the most, which is what gives the region a hanging lower contour.
            const float sag = s.soft * 0.02f * (e == 1 ? 2.6f : 1.f);
            // The edge aims at the pole's *displaced* position, not its own anchor: that coupling is
            // what makes the bottom of the region swing further than the top and go out of phase
            // with the other side, instead of both halves sliding as one rigid patch.
            Vec3 aim = anchor[h][e];
            if (e == 1) aim += (pos[h][0] - anchor[h][0]) * 0.55f;
            // the anchors' acceleration, per step()'s co-moving ride-along, is all of the walk the
            // flesh feels: measured once per frame there, smoothed and capped (a snap is not a shove)
            const Vec3 a = (pos[h][e] - aim) * (-k) - vel[h][e] * c + Vec3{0, -9.8f, 0} * sag +
                           inertia[h][e];
            vel[h][e] += a * kStep;
            pos[h][e] += vel[h][e] * kStep;
            // the handle stays within its support radius: the mesh can neither sink into the ribcage
            // nor fly off. The tether is inelastic - the outward velocity dies with the clamp - or a
            // hard shove leaves the handle flying at the limit and it bounces there for seconds.
            const Vec3 off = pos[h][e] - anchor[h][e];
            const float m = length(off), lim = s.radius * 0.6f;
            if (m > lim) {
                pos[h][e] = anchor[h][e] + off * (lim / m);
                const Vec3 n = off * (1.f / m);
                const float vn = dot(vel[h][e], n);
                if (vn > 0) vel[h][e] = vel[h][e] - n * vn;
            }
        }
    }
}

float SoftSim::maxOffset() const {
    if (!live) return 0;
    float m = 0;
    for (int h = 0; h < 2; ++h)
        for (int e = 0; e < 2; ++e) m = std::max(m, length(pos[h][e] - lastAnchor[h][e]));
    return m;
}

void SoftSim::skin(const SoftRig& rig, const Mat4& body, const Mat4& torso, const Mat4& breath,
                   int which, float fade, std::vector<Vertex>& verts, std::vector<uint32_t>& idx) const {
    const SoftRig::Skin& sk = rig.skin[which ? 1 : 0];
    Vec3 off[2][2];  // each handle's offset from its anchor, in the body's frame
    for (int h = 0; h < 2; ++h) {
        off[h][0] = toBody(body, pos[h][0] - body.point(breath.point(torso.point(rig.side[h].pivot))));
        off[h][1] = toBody(body, pos[h][1] - body.point(breath.point(torso.point(edgeAnchor(rig.side[h])))));
    }
    // The region's rest extent, for the crease signal: how far each side reaches from its pivot, so
    // a displacement can be measured against the size of the thing being deformed rather than in
    // absolute metres (a 1 cm drop on a small chest is a bigger fold than on a large one).
    const uint32_t first = (uint32_t)verts.size();
    std::vector<Vec3> pos(sk.verts.size()), disp(sk.verts.size());
    // Per-vertex displacement. The blend of the pole's and the edge's offsets is chosen by where the
    // vertex sits on its side: the packed weight says how much of the region it is (1 at the pivot),
    // and its height below the pivot says how much of it is the hanging lower part. Both are
    // smoothsteps, so the seam where the region hands back to the static mesh is C1 and never shows.
    for (size_t i = 0; i < sk.verts.size(); ++i) {
        const int h = sk.side[i];
        const SoftRig::Side& s = rig.side[h];
        const float w = sk.w[i];
        Vec3 rest{sk.verts[i].px, sk.verts[i].py, sk.verts[i].pz};
        // how far down the side this vertex is, 0 at the pivot, 1 at the bottom of the support
        const float drop = clampf((s.pivot.y - rest.y) / std::max(s.radius, 1e-4f), 0.f, 1.f);
        const float low = drop * drop * (3.f - 2.f * drop);  // smoothstep: the bottom half is the edge
        const Vec3 d = off[h][0] * (1.f - low * 0.7f) + off[h][1] * (low * 0.7f);
        // The squash. A displacement carried as a rigid translation slides the region over the body;
        // deforming it instead is what makes a drop read as tissue. The vertex's rest offset from the
        // pivot is split along the direction it is being dragged and across it: along that axis the
        // region extends, across it the skin narrows (a volume-preserving squash-and-stretch). The
        // strain is measured against the side's own support radius and clamped, so a hard jolt
        // flattens the region instead of turning it inside out.
        const float m = length(d);
        const float strain = clampf(m / std::max(s.radius, 1e-4f), 0.f, 0.25f);
        Vec3 shaped{0, 0, 0};
        if (strain > 1e-5f) {
            const Vec3 ax = d * (1.f / m);
            const Vec3 r = rest - s.pivot;
            const float par = dot(r, ax);
            const Vec3 rPerp = r - ax * par;
            shaped = (ax * (par * (0.6f * strain)) + rPerp * (-0.3f * strain));
        }
        // breathing folded in with the pack's own weight (a), exactly as the static mesh's shader
        // would (torso pose, then breath), so the seam never shows; then the shaped offset, carried
        // by the baked weight
        disp[i] = (shaped + d) * w * fade;
        pos[i] = body.point(lerp(torso.point(rest), breath.point(torso.point(rest)),
                                 sk.verts[i].a / 255.f) + disp[i]);
    }

    // Normals from the displaced neighbourhood, like the tail's frames: a moving region that keeps
    // its packed normals shades as a rigid patch sliding over the body. One pass over the region's
    // own triangles, area-weighted, is enough at this vertex count (~450) and costs no allocation.
    std::vector<Vec3> nrm(sk.verts.size(), Vec3{0, 0, 0});
    for (size_t i = 0; i + 2 < sk.idx.size(); i += 3) {
        uint32_t a = sk.idx[i], b = sk.idx[i + 1], c = sk.idx[i + 2];
        Vec3 n = cross(pos[b] - pos[a], pos[c] - pos[a]);
        float l = length(n);
        if (l < 1e-9f) continue;
        n = n * (1.f / l);
        nrm[a] = nrm[a] + n, nrm[b] = nrm[b] + n, nrm[c] = nrm[c] + n;
    }
    // The packed normals are body-space, as the positions were: rotate each by the body and blend
    // towards the rebuilt one by the vertex's weight, so the boundary keeps its authored shading
    // exactly and only the interior reads as deformed. The blend is gated on how far the vertex has
    // actually been pushed: at rest the rebuilt normal is the region's own flat geometric normal,
    // which is *not* the authored smooth-shaded one, so blending on weight alone would relight the
    // region while it stands still - and pop at the gate, where fade goes to zero anyway.
    for (size_t i = 0; i < sk.verts.size(); ++i) {
        const Vertex& x = sk.verts[i];
        Vertex v = x;
        v.px = pos[i].x, v.py = pos[i].y, v.pz = pos[i].z;
        const SoftRig::Side& s = rig.side[sk.side[i]];
        // the vertex's own travel from its rest pose, against the side's size: a few millimetres on
        // an 11 cm chest is already a visible fold, so the gate is a small fraction of the radius
        const float moved = length(disp[i]);
        const float foldGate = smoothstep(0.f, s.radius * 0.03f, moved);
        Vec3 n = normalize(body.dir(torso.dir({x.nx / 127.f, x.ny / 127.f, x.nz / 127.f})));
        const float l = length(nrm[i]);
        if (l > 1e-6f) n = normalize(lerp(n, nrm[i] * (1.f / l), sk.w[i] * 0.85f * foldGate));
        v.nx = (int8_t)std::lround(clampf(n.x, -1, 1) * 127);
        v.ny = (int8_t)std::lround(clampf(n.y, -1, 1) * 127);
        v.nz = (int8_t)std::lround(clampf(n.z, -1, 1) * 127);
        v.a = 0;     // no breathing: already applied above
        v.wind = 0;  // no head weight, like the tail (the dynamic draw forces identity, but don't rely on it)
        verts.push_back(v);
    }
    for (uint32_t i : sk.idx) idx.push_back(first + i);
}

}  // namespace ash
