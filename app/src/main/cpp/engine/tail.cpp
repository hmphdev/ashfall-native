#include "tail.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace ash {

namespace {

constexpr float kStep = 1.f / 60.f;
constexpr float kDeg = PI / 180.f;

struct Shape { float base, curl, stiff, puff, wagAmp, wagSpeed; };
// base / curl: the bend of segment i is base + curl * s^2, s = (i + 1) / segments, in degrees above
// straight back (90 = up, -90 = down); stiff: the pull towards it per 60 Hz step; wagSpeed in rad/s
const Shape kShapes[4] = {
    {-55, 85, 0.06f, 1.0f, 5, 1.6f},     // neutral
    {15, 95, 0.09f, 1.0f, 8, 2.2f},      // happy
    {-20, 5, 0.22f, 1.3f, 28, 7.0f},     // angry
    {-80, -15, 0.28f, 1.42f, 1.5f, 24},  // scared
};

// m is a rotation + translation (the character transform): its inverse is the transpose
Mat4 rigidInverse(const Mat4& m) {
    Mat4 r = Mat4::identity();
    for (int c = 0; c < 3; ++c)
        for (int rr = 0; rr < 3; ++rr) r.m[c * 4 + rr] = m.m[rr * 4 + c];
    Vec3 t{m.m[12], m.m[13], m.m[14]};
    Vec3 it = r.dir(t);
    r.m[12] = -it.x; r.m[13] = -it.y; r.m[14] = -it.z;
    return r;
}

// the rotation taking unit vector a onto unit vector b (shortest arc), row-major 3x3
struct Rot { float m[9]; Vec3 operator*(Vec3 v) const {
    return {m[0] * v.x + m[1] * v.y + m[2] * v.z, m[3] * v.x + m[4] * v.y + m[5] * v.z, m[6] * v.x + m[7] * v.y + m[8] * v.z}; } };
Rot arc(Vec3 a, Vec3 b) {
    Vec3 v = cross(a, b);
    float c = dot(a, b);
    Rot r{{1, 0, 0, 0, 1, 0, 0, 0, 1}};
    if (c < -0.9999f) {  // opposite: half a turn about any perpendicular
        Vec3 p = normalize(std::fabs(a.x) < 0.9f ? cross(a, {1, 0, 0}) : cross(a, {0, 1, 0}));
        float m[9] = {2 * p.x * p.x - 1, 2 * p.x * p.y, 2 * p.x * p.z, 2 * p.y * p.x, 2 * p.y * p.y - 1, 2 * p.y * p.z,
                      2 * p.z * p.x, 2 * p.z * p.y, 2 * p.z * p.z - 1};
        std::memcpy(r.m, m, sizeof m);
        return r;
    }
    float k = 1.f / (1.f + c);
    // R = I + [v]x + [v]x^2 / (1 + c)
    float m[9] = {1 - k * (v.y * v.y + v.z * v.z), -v.z + k * v.x * v.y, v.y + k * v.x * v.z,
                  v.z + k * v.x * v.y, 1 - k * (v.x * v.x + v.z * v.z), -v.x + k * v.y * v.z,
                  -v.y + k * v.x * v.z, v.x + k * v.y * v.z, 1 - k * (v.x * v.x + v.y * v.y)};
    std::memcpy(r.m, m, sizeof m);
    return r;
}

int tailIndex(const std::string& name) {
    if (name.compare(0, 5, "tail_") != 0 || name.size() < 6) return -1;
    char* e = nullptr;
    long n = std::strtol(name.c_str() + 5, &e, 10);
    return *e ? -1 : (int)n;
}

bool looseHull(const std::string& n) {
    // parts that are not body hull: the tail itself, ears, and the arms (they hang beside the body)
    return n.compare(0, 5, "tail_") == 0 || n.compare(0, 4, "ear_") == 0 || n.compare(0, 8, "upperarm") == 0 ||
           n.compare(0, 7, "forearm") == 0 || n.compare(0, 4, "hand") == 0;
}

void extract(const PakMesh& m, const PakRig& rig, const std::vector<int>& segOf, TailRig::Skin& out) {
    std::vector<int> remap(m.verts.size(), -1);
    auto seg = [&](uint32_t v) { return segOf[rig.vertexPart[v]]; };
    for (size_t i = 0; i + 2 < m.idx.size(); i += 3) {
        uint32_t a = m.idx[i], b = m.idx[i + 1], c = m.idx[i + 2];
        if (seg(a) < 0 || seg(b) < 0 || seg(c) < 0) continue;
        for (uint32_t v : {a, b, c}) {
            if (remap[v] < 0) {
                remap[v] = (int)out.verts.size();
                out.verts.push_back(m.verts[v]);
                out.seg.push_back((uint8_t)seg(v));
            }
            out.idx.push_back((uint32_t)remap[v]);
        }
    }
}

}  // namespace

std::vector<bool> tailParts(const PakRig& rig) {
    std::vector<bool> t(rig.parts.size());
    for (size_t i = 0; i < rig.parts.size(); ++i) t[i] = tailIndex(rig.parts[i].name) >= 0;
    return t;
}

uint32_t moveTailLast(std::vector<uint32_t>& idx, uint32_t first, uint32_t count, uint32_t base, const PakRig& rig) {
    const std::vector<bool> tail = tailParts(rig);
    std::vector<uint32_t> body, rest;
    body.reserve(count);
    for (uint32_t i = first; i + 2 < first + count; i += 3) {
        bool t = true;
        for (int k = 0; k < 3; ++k) t = t && tail[rig.vertexPart[idx[i + k] - base]];
        auto& to = t ? rest : body;
        to.insert(to.end(), idx.begin() + i, idx.begin() + i + 3);
    }
    std::copy(body.begin(), body.end(), idx.begin() + first);
    std::copy(rest.begin(), rest.end(), idx.begin() + first + body.size());
    return (uint32_t)rest.size();
}

std::shared_ptr<const TailRig> TailRig::build(const PakMesh& full, const PakRig& rig, const PakMesh* lod,
                                              const PakRig* lodRig) {
    // the chain: tail_0 .. tail_n, each the child of the one before
    std::vector<int> segOf(rig.parts.size(), -1), partOf;
    for (size_t i = 0; i < rig.parts.size(); ++i) {
        int n = tailIndex(rig.parts[i].name);
        if (n < 0 || n >= kMaxSeg) continue;
        segOf[i] = n;
        if ((int)partOf.size() <= n) partOf.resize(n + 1, -1);
        partOf[n] = (int)i;
    }
    if (partOf.empty() || std::find(partOf.begin(), partOf.end(), -1) != partOf.end()) return nullptr;
    auto r = std::make_shared<TailRig>();
    r->segs = (int)partOf.size();
    for (int s = 0; s < r->segs; ++s) r->joint[s] = rig.parts[partOf[s]].pivot;
    if (rig.parts[partOf[0]].swing >= 0) r->swing = rig.parts[partOf[0]].swing;
    // the tip: the last segment's vertex farthest from its pivot
    const int last = r->segs - 1;
    float far = 0;
    Vec3 tip = r->joint[last];
    for (size_t v = 0; v < full.verts.size(); ++v) {
        if (segOf[rig.vertexPart[v]] != last) continue;
        Vec3 p{full.verts[v].px, full.verts[v].py, full.verts[v].pz};
        float d = length(p - r->joint[last]);
        if (d > far) far = d, tip = p;
    }
    r->joint[r->segs] = tip;
    for (int s = 0; s < r->segs; ++s) r->len[s] = std::max(length(r->joint[s + 1] - r->joint[s]), 0.01f);

    extract(full, rig, segOf, r->skin[0]);
    if (r->skin[0].idx.empty()) return nullptr;
    r->skin[1] = r->skin[0];
    if (lod && lodRig && lodRig->parts.size() == rig.parts.size()) {
        TailRig::Skin s;
        extract(*lod, *lodRig, segOf, s);
        if (!s.idx.empty()) r->skin[1] = std::move(s);
    }
    // thickness: the mean distance of the tail's vertices from their segment's axis
    double sum = 0;
    for (size_t i = 0; i < r->skin[0].verts.size(); ++i) {
        const Vertex& v = r->skin[0].verts[i];
        int s = r->skin[0].seg[i];
        Vec3 a = r->joint[s], d = normalize(r->joint[s + 1] - a), q = Vec3{v.px, v.py, v.pz} - a;
        sum += length(q - d * dot(q, d));
    }
    r->radius = clampf((float)(sum / r->skin[0].verts.size()) * 1.15f, 0.012f, 0.06f);

    // the hull, around the vertical axis through the hips pivot, up to the neck
    const int hips = rig.find("hips"), head = rig.find("head");
    Vec3 axis = hips >= 0 ? rig.parts[hips].pivot : Vec3{0, 0.9f, 0};
    float neck = head >= 0 ? rig.parts[head].pivot.y : 1.4f;
    r->axisX = axis.x, r->axisZ = axis.z;
    r->hullY0 = full.lo.y;
    r->hullRows = std::max(1, (int)std::ceil((neck - full.lo.y) / r->hullDy));
    std::vector<float> h((size_t)r->hullRows * kSectors, 0.f);
    std::vector<bool> loose(rig.parts.size());
    for (size_t i = 0; i < rig.parts.size(); ++i) loose[i] = looseHull(rig.parts[i].name);
    for (size_t v = 0; v < full.verts.size(); ++v) {
        int part = rig.vertexPart[v];
        if (loose[part]) continue;
        const Vertex& x = full.verts[v];
        if (part == head && x.py > neck) continue;  // the head itself; hair hanging below the neck counts
        int row = (int)((x.py - r->hullY0) / r->hullDy);
        if (row < 0 || row >= r->hullRows) continue;
        float dx = x.px - axis.x, dz = x.pz - axis.z;
        int sec = (int)((std::atan2(dx, dz) + PI) / (2 * PI) * kSectors) % kSectors;
        float& cell = h[(size_t)row * kSectors + sec];
        cell = std::max(cell, std::hypot(dx, dz));
    }
    // a sector's neighbours too, so the rope can't slip through between two samples
    r->hull.assign(h.size(), 0.f);
    for (int row = 0; row < r->hullRows; ++row)
        for (int s = 0; s < kSectors; ++s) {
            float m = 0;
            for (int ds = -1; ds <= 1; ++ds) m = std::max(m, h[(size_t)row * kSectors + (s + ds + kSectors) % kSectors]);
            r->hull[(size_t)row * kSectors + s] = m;
        }
    return r;
}

float TailRig::hullAt(Vec3 q) const {
    int row = (int)std::floor((q.y - hullY0) / hullDy);
    if (row < 0 || row >= hullRows) return 0;
    float dx = q.x - axisX, dz = q.z - axisZ;
    int sec = (int)((std::atan2(dx, dz) + PI) / (2 * PI) * kSectors) % kSectors;
    return hull[(size_t)row * kSectors + sec];
}

void TailSim::step(const TailRig& rig, const Mat4& body, int mood, float t) {
    const int n = rig.segs;
    const Shape& want = kShapes[mood < 0 || mood > 3 ? 0 : mood];
    if (!live || lastT < 0 || t - lastT > 0.5f || t < lastT) {
        // first sight (or back after a while): already in the mood's shape, at rest
        base = want.base, curl = want.curl, stiff = want.stiff, puff = want.puff;
        wagAmp = want.wagAmp, wagSpeed = want.wagSpeed;
        Vec3 target[TailRig::kMaxSeg + 1];
        shape(rig, target);
        for (int i = 0; i <= n; ++i) p[i] = prev[i] = body.point(target[i]);
        live = true;
        acc = 0;
        lastT = t;
    }
    const float dt = t - lastT;
    lastT = t;
    const float e = 1 - std::exp(-3.f * dt);  // the shape changes over about a third of a second
    base = lerpf(base, want.base, e);
    curl = lerpf(curl, want.curl, e);
    stiff = lerpf(stiff, want.stiff, e);
    puff = lerpf(puff, want.puff, 1 - std::exp(-6.f * dt));  // the fur stands up quicker
    wagAmp = lerpf(wagAmp, want.wagAmp, e);
    wagSpeed = lerpf(wagSpeed, want.wagSpeed, e);
    acc = std::min(acc + dt, 0.25f);
    const Mat4 inv = rigidInverse(body);
    while (acc >= kStep) {
        acc -= kStep;
        phase = std::fmod(phase + wagSpeed * kStep, 2 * PI * 64);
        substep(rig, body, inv);
    }
}

void TailSim::shape(const TailRig& rig, Vec3* target) const {
    // the shape to aim for, in character space: segment i bends base + curl * s^2 up from straight back,
    // and the wag swings it sideways, a little later and wider towards the tip (a travelling wave)
    const int n = rig.segs;
    target[0] = rig.joint[0];
    for (int i = 0; i < n; ++i) {
        float s = (float)(i + 1) / n;
        float pitch = base + curl * s * s;
        if (i == 0) pitch = std::max(pitch, -30.f);  // the root leaves the back before it bends down
        float yaw = wagAmp * s * std::sin(phase - 0.8f * i);
        pitch *= kDeg, yaw *= kDeg;
        Vec3 d{std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)};
        target[i + 1] = target[i] + d * rig.len[i];
    }
}

void TailSim::substep(const TailRig& rig, const Mat4& body, const Mat4& inv) {
    const int n = rig.segs;
    Vec3 target[TailRig::kMaxSeg + 1];
    shape(rig, target);
    // looser chains (higher swing) follow the shape more lazily
    const float k = clampf(stiff * (1.4f - 0.75f * rig.swing), 0.01f, 0.6f);
    const Vec3 g{0, -9.8f * kStep * kStep, 0};
    p[0] = prev[0] = body.point(target[0]);
    for (int i = 1; i <= n; ++i) {
        Vec3 v = (p[i] - prev[i]) * 0.965f;
        prev[i] = p[i];
        p[i] = p[i] + v + g;
        p[i] = p[i] + (body.point(target[i]) - p[i]) * k;
    }
    const float r = rig.radius * puff;
    for (int it = 0; it < 4; ++it) {
        for (int i = 0; i < n; ++i) {
            Vec3 d = p[i + 1] - p[i];
            float L = std::max(length(d), 1e-5f);
            Vec3 fix = d * ((L - rig.len[i]) / L);
            if (i == 0) p[1] = p[1] - fix;  // the root is pinned
            else p[i] = p[i] + fix * 0.5f, p[i + 1] = p[i + 1] - fix * 0.5f;
        }
        // out of the body: radially away from the hull's axis
        for (int i = 1; i <= n; ++i) {
            Vec3 q = inv.point(p[i]);
            float R = rig.hullAt(q);
            if (R <= 0) continue;
            R += r;
            float dx = q.x - rig.axisX, dz = q.z - rig.axisZ, d = std::hypot(dx, dz);
            if (d >= R) continue;
            if (d < 1e-4f) dx = 0, dz = -1, d = 1;  // dead centre: out the back
            q.x = rig.axisX + dx / d * R;
            q.z = rig.axisZ + dz / d * R;
            p[i] = body.point(q);
        }
    }
}

void TailSim::skin(const TailRig& rig, const Mat4& body, int which, std::vector<Vertex>& verts,
                   std::vector<uint32_t>& idx) const {
    const int n = rig.segs;
    const Mat4 inv = rigidInverse(body);
    // each segment: its rest axis, where it is now and how it turned (character space)
    Vec3 q[TailRig::kMaxSeg + 1], axis[TailRig::kMaxSeg];
    Rot rot[TailRig::kMaxSeg];
    for (int i = 0; i <= n; ++i) q[i] = inv.point(p[i]);
    for (int i = 0; i < n; ++i) {
        axis[i] = normalize(rig.joint[i + 1] - rig.joint[i]);
        rot[i] = arc(axis[i], normalize(q[i + 1] - q[i]));
    }
    auto place = [&](int s, Vec3 v) {
        Vec3 rel = v - rig.joint[s];
        Vec3 along = axis[s] * dot(rel, axis[s]);
        return q[s] + rot[s] * (along + (rel - along) * puff);  // puffed: thicker about the axis
    };
    const TailRig::Skin& sk = rig.skin[which ? 1 : 0];
    const uint32_t base = (uint32_t)verts.size();
    for (size_t i = 0; i < sk.verts.size(); ++i) {
        Vertex v = sk.verts[i];
        const int s = sk.seg[i];
        Vec3 rest{v.px, v.py, v.pz};
        Vec3 pos = place(s, rest);
        // near a joint, blend halfway with the neighbouring segment so the bend is round, not a kink
        float a = dot(rest - rig.joint[s], axis[s]) / rig.len[s];
        if (s > 0) {
            float w = 0.5f * clampf(1 - a / 0.35f, 0, 1);
            if (w > 0) pos = lerp(pos, place(s - 1, rest), w);
        }
        if (s + 1 < n) {
            float w = 0.5f * clampf(1 - (1 - a) / 0.35f, 0, 1);
            if (w > 0) pos = lerp(pos, place(s + 1, rest), w);
        }
        Vec3 nrm = body.dir(rot[s] * Vec3{v.nx / 127.f, v.ny / 127.f, v.nz / 127.f});
        nrm = normalize(nrm);
        pos = body.point(pos);
        v.px = pos.x, v.py = pos.y, v.pz = pos.z;
        v.nx = (int8_t)std::lround(clampf(nrm.x, -1, 1) * 127);
        v.ny = (int8_t)std::lround(clampf(nrm.y, -1, 1) * 127);
        v.nz = (int8_t)std::lround(clampf(nrm.z, -1, 1) * 127);
        v.a = 0;     // no breathing
        v.wind = 0;  // no head weight
        verts.push_back(v);
    }
    for (uint32_t i : sk.idx) idx.push_back(base + i);
}

}  // namespace ash
