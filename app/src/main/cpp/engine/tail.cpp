#include "tail.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace ash {

namespace {

constexpr float kStep = 1.f / 60.f;
constexpr float kDeg = PI / 180.f;
constexpr int kSegs = TailRig::kSegs, kDense = TailRig::kDense, kSamples = TailRig::kSamples;

struct Shape { float keys[TailSim::kKeys], freq, zeta, puff, wagAmp, wagSpeed, sweep, curl, flick, every, grav, hold, wrap, wagTip; };
// keys: the bend of the tail at s = 0, 1/4, 1/2, 3/4, 1 of its length, in degrees above straight back
// (90 = up, -90 = down, past -90 curls forward under); freq: the root spring's natural frequency (rad/s,
// softer towards the tip), zeta its damping ratio (1 = no overshoot);
// wagAmp in degrees at the tip, wagSpeed in rad/s; idle life: sweep (degrees at the tip, a slow side to
// side over ~15 s), curl (degrees the tip curls and uncurls), flick (degrees of a tip twitch) every ~`every` s;
// grav: the tail's weight (rad/s^2 at the root, more towards the tip) - how much it sags below the shape;
// hold: 0 = each segment only keeps its bend from its parent (loose, flowing), 1 = it holds its absolute place
// wrap: degrees the tail curls round to one side towards the tip (round a leg: it cannot go through the skirt)
// wagTip: how much the wag's amplitude is biased to the tip third - 0 sweeps the whole tail in lockstep
// (the metronome that read as dead), 1 leaves the base poised and moves the tip, like a real cat
const Shape kShapes[4] = {
    // neutral: carried out of the back and level, the tip lifting into a soft upcurl (the plush
    // brush tail of the reference - a heavy droop read as stringy and fought the sculpted rest)
    {{2, -4, 0, 10, 26}, 8, 0.4f, 1.0f, 7, 1.5f, 24, 16, 20, 4, 5, 0.08f, 0, 0.75f},
    // happy: carried up, the tip hooked over (a question mark)
    {{30, 72, 98, 124, 150}, 11, 0.55f, 1.05f, 9, 2.2f, 12, 14, 20, 3.5f, 3, 0.12f, 0, 0.55f},
    // angry: puffed, arched up off the back and the tip hooked down, lashing side to side
    {{28, 52, 34, -4, -40}, 14, 0.5f, 1.55f, 24, 6.0f, 0, 4, 28, 1.8f, 2.5f, 0.15f, 0, 0.3f},
    // scared: clamped down and curled forward under, round the legs, trembling
    {{-65, -92, -105, -135, -165}, 16, 0.85f, 1.45f, 2, 24, 0, 0, 0, 99, 5, 0.18f, 70, 0.0f},
};
constexpr float kInertia = 3.f;  // how hard the root's acceleration swings the tail (per m/s^2)
constexpr float kTurnInertia = 1.6f;  // ... and its turn rate (per rad/s): a spin on the spot swings it
constexpr float kMaxAccel = 30.f;  // m/s^2: a teleport or a snapped transform is not a shove
constexpr float kMaxTurn = 8.f;    // rad/s: a snapped yaw is not a spin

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

// rotates v by the shortest arc taking unit vector a onto unit vector b
Vec3 arcRotate(Vec3 a, Vec3 b, Vec3 v) {
    Vec3 axis = cross(a, b);
    float c = dot(a, b);
    if (c > 0.99999f) return v;
    if (c < -0.9999f) {  // opposite: half a turn about a perpendicular
        Vec3 p = normalize(std::fabs(a.x) < 0.9f ? cross(a, {1, 0, 0}) : cross(a, {0, 1, 0}));
        return p * (2 * dot(p, v)) - v;
    }
    // Rodrigues with the unnormalised axis: v + axis x v + axis x (axis x v) / (1 + c)
    Vec3 av = cross(axis, v);
    return v + av + cross(axis, av) * (1.f / (1.f + c));
}

// A Catmull-Rom curve through pts[0..n], ends extrapolated; kSamples samples per segment, n * kSamples + 1.
void curve(const Vec3* pts, int n, Vec3* out) {
    auto P = [&](int i) {
        if (i < 0) return pts[0] * 2.f - pts[1];
        if (i > n) return pts[n] * 2.f - pts[n - 1];
        return pts[i];
    };
    for (int s = 0; s < n; ++s) {
        Vec3 a = P(s - 1), b = P(s), c = P(s + 1), d = P(s + 2);
        for (int k = 0; k < kSamples; ++k) {
            float t = (float)k / kSamples, t2 = t * t, t3 = t2 * t;
            out[s * kSamples + k] = (b * 2.f + (c - a) * t + (a * 2.f - b * 5.f + c * 4.f - d) * t2 +
                                     (b * 3.f - a - c * 3.f + d) * t3) * 0.5f;
        }
    }
    out[n * kSamples] = pts[n];
}

// Tangents and parallel-transported normals along a dense curve; the first normal is n0 (made perpendicular).
void frames(const Vec3* c, int n, Vec3 n0, Vec3* T, Vec3* N) {
    for (int i = 0; i <= n; ++i) T[i] = normalize(c[std::min(i + 1, n)] - c[std::max(i - 1, 0)]);
    N[0] = normalize(n0 - T[0] * dot(n0, T[0]));
    for (int i = 1; i <= n; ++i) {
        Vec3 m = arcRotate(T[i - 1], T[i], N[i - 1]);
        N[i] = normalize(m - T[i] * dot(m, T[i]));
    }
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

// the tail triangles of a mesh, and where each of their vertices rides on the rest curve
void extract(const PakMesh& m, const PakRig& rig, const std::vector<bool>& tail, const Vec3* dense,
             const Vec3* T, const Vec3* N, TailRig::Skin& out) {
    std::vector<int> remap(m.verts.size(), -1);
    for (size_t i = 0; i + 2 < m.idx.size(); i += 3) {
        uint32_t a = m.idx[i], b = m.idx[i + 1], c = m.idx[i + 2];
        if (!tail[rig.vertexPart[a]] || !tail[rig.vertexPart[b]] || !tail[rig.vertexPart[c]]) continue;
        for (uint32_t v : {a, b, c}) {
            if (remap[v] < 0) {
                remap[v] = (int)out.verts.size();
                const Vertex& x = m.verts[v];
                Vec3 p{x.px, x.py, x.pz};
                // the nearest point on the dense polyline
                float best = 1e9f;
                TailRig::Ride r{0, 0, {}, {}};
                for (int k = 0; k < kDense; ++k) {
                    Vec3 d = dense[k + 1] - dense[k];
                    float t = clampf(dot(p - dense[k], d) / std::max(dot(d, d), 1e-12f), 0, 1);
                    float e = length(p - (dense[k] + d * t));
                    if (e < best) best = e, r.at = (uint16_t)k, r.frac = t;
                }
                Vec3 at = lerp(dense[r.at], dense[r.at + 1], r.frac);
                Vec3 t = normalize(lerp(T[r.at], T[r.at + 1], r.frac)), n = N[r.at];
                n = normalize(n - t * dot(n, t));
                Vec3 bn = cross(t, n);
                Vec3 off = p - at, nrm{x.nx / 127.f, x.ny / 127.f, x.nz / 127.f};
                r.off = {dot(off, t), dot(off, n), dot(off, bn)};
                r.nrm = {dot(nrm, t), dot(nrm, n), dot(nrm, bn)};
                out.verts.push_back(x);
                out.ride.push_back(r);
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
    // the chain: tail_0 .. tail_n
    std::vector<int> partOf;
    for (size_t i = 0; i < rig.parts.size(); ++i) {
        int n = tailIndex(rig.parts[i].name);
        if (n < 0 || n > 16) continue;
        if ((int)partOf.size() <= n) partOf.resize(n + 1, -1);
        partOf[n] = (int)i;
    }
    if (partOf.size() < 2 || std::find(partOf.begin(), partOf.end(), -1) != partOf.end()) return nullptr;
    const std::vector<bool> tail = tailParts(rig);
    auto r = std::make_shared<TailRig>();
    if (rig.parts[partOf[0]].swing >= 0) r->swing = rig.parts[partOf[0]].swing;
    // the rig's joints and the tip (the last part's vertex farthest from its pivot) give the centreline
    std::vector<Vec3> joints;
    for (int p : partOf) joints.push_back(rig.parts[p].pivot);
    float far = 0;
    Vec3 tip = joints.back();
    for (size_t v = 0; v < full.verts.size(); ++v) {
        if (rig.vertexPart[v] != partOf.back()) continue;
        Vec3 p{full.verts[v].px, full.verts[v].py, full.verts[v].pz};
        if (length(p - joints.back()) > far) far = length(p - joints.back()), tip = p;
    }
    joints.push_back(tip);
    // resample it into the rope: kSegs equal lengths along a smooth curve through the joints
    const int nj = (int)joints.size() - 1;
    std::vector<Vec3> fine(nj * kSamples + 1);
    curve(joints.data(), nj, fine.data());
    std::vector<float> arc(fine.size(), 0.f);
    for (size_t i = 1; i < fine.size(); ++i) arc[i] = arc[i - 1] + length(fine[i] - fine[i - 1]);
    for (int j = 0; j <= kSegs; ++j) {
        float want = arc.back() * j / kSegs;
        size_t k = std::lower_bound(arc.begin(), arc.end(), want) - arc.begin();
        if (k == 0) { r->rest[j] = fine[0]; continue; }
        k = std::min(k, fine.size() - 1);
        float t = (want - arc[k - 1]) / std::max(arc[k] - arc[k - 1], 1e-9f);
        r->rest[j] = lerp(fine[k - 1], fine[k], clampf(t, 0, 1));
    }
    for (int s = 0; s < kSegs; ++s) r->len[s] = std::max(length(r->rest[s + 1] - r->rest[s]), 0.005f);
    // the rest curve the skin rides on (sampled exactly as the live one will be)
    Vec3 dense[kDense + 1], T[kDense + 1], N[kDense + 1];
    curve(r->rest, kSegs, dense);
    frames(dense, kDense, {1, 0, 0}, T, N);
    r->rootT = T[0], r->rootN = N[0];
    extract(full, rig, tail, dense, T, N, r->skin[0]);
    if (r->skin[0].idx.empty()) return nullptr;
    r->skin[1] = r->skin[0];
    if (lod && lodRig && lodRig->parts.size() == rig.parts.size()) {
        TailRig::Skin s;
        extract(*lod, *lodRig, tail, dense, T, N, s);
        if (!s.idx.empty()) r->skin[1] = std::move(s);
    }
    // thickness: the mean distance of the tail's vertices from the centreline
    double sum = 0;
    for (const auto& ride : r->skin[0].ride) sum += std::hypot(ride.off.y, ride.off.z);
    r->radius = clampf((float)(sum / r->skin[0].ride.size()) * 1.1f, 0.012f, 0.06f);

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
    // interpolated between rows and sectors: a stepped hull would snap the rope from cell to cell
    float fy = (q.y - hullY0) / hullDy - 0.5f;
    if (fy < -0.5f || fy > hullRows - 0.5f) return 0;
    int r0 = (int)std::floor(fy);
    float ty = fy - r0;
    int r1 = std::min(r0 + 1, hullRows - 1);
    r0 = std::max(r0, 0);
    float dx = q.x - axisX, dz = q.z - axisZ;
    float fs = (std::atan2(dx, dz) + PI) / (2 * PI) * kSectors - 0.5f;
    int s0 = (int)std::floor(fs);
    float ts = fs - s0;
    s0 = (s0 % kSectors + kSectors) % kSectors;
    int s1 = (s0 + 1) % kSectors;
    auto at = [&](int r, int s) { return hull[(size_t)r * kSectors + s]; };
    return lerpf(lerpf(at(r0, s0), at(r0, s1), ts), lerpf(at(r1, s0), at(r1, s1), ts), ty);
}

void TailSim::step(const TailRig& rig, const Mat4& body, const Mat4& parent, int mood, float t) {
    const Shape& want = kShapes[mood < 0 || mood > 3 ? 0 : mood];
    if (!live || lastT < 0 || t - lastT > 0.5f || t < lastT) {
        // first sight (or back after a while): already in the mood's shape, at rest
        std::copy(want.keys, want.keys + kKeys, keys);
        freq = want.freq, zeta = want.zeta, puff = want.puff, wagAmp = want.wagAmp, wagSpeed = want.wagSpeed;
        sweep = want.sweep, curl = want.curl, flick = want.flick, every = want.every;
        grav = want.grav, hold = want.hold, wrap = want.wrap, wagTip = want.wagTip;
        rootSteps = 0;
        flickT = -1;
        nextFlick = every * (0.3f + 0.7f * ((seed >> 8) % 1000) / 1000.f);
        Vec3 dir[kSegs], target[kSegs + 1];
        shape(rig, dir, target);
        for (int i = 0; i <= kSegs; ++i) p[i] = body.point(target[i]);
        restTip = p[kSegs];
        restDir = normalize(body.dir(dir[kSegs - 1]));
        for (int i = 0; i < kSegs; ++i) this->dir[i] = normalize(body.dir(dir[i])), spin[i] = {};
        live = true;
        acc = 0;
        lastT = t;
    }
    const float dt = t - lastT;
    lastT = t;
    const float e = 1 - std::exp(-3.f * dt);  // the shape changes over about a third of a second
    for (int k = 0; k < kKeys; ++k) keys[k] = lerpf(keys[k], want.keys[k], e);
    freq = lerpf(freq, want.freq, e);
    zeta = lerpf(zeta, want.zeta, e);
    puff = lerpf(puff, want.puff, 1 - std::exp(-6.f * dt));  // the fur stands up quicker
    wagAmp = lerpf(wagAmp, want.wagAmp, e);
    wagSpeed = lerpf(wagSpeed, want.wagSpeed, e);
    sweep = lerpf(sweep, want.sweep, e);
    curl = lerpf(curl, want.curl, e);
    flick = lerpf(flick, want.flick, e);
    every = lerpf(every, want.every, e);
    grav = lerpf(grav, want.grav, e);
    wrap = lerpf(wrap, want.wrap, e);
    hold = lerpf(hold, want.hold, e);
    wagTip = lerpf(wagTip, want.wagTip, e);
    acc = std::min(acc + dt, 0.25f);
    const Mat4 inv = rigidInverse(body), parentInv = rigidInverse(parent);
    // dt is a difference of two large floats and can land a hair under kStep, which would skip a
    // substep and lag the wag a frame behind the body; the sliver of debt is carried, not forgiven
    while (acc >= kStep - 1e-4f) {
        acc -= kStep;
        clock += kStep;
        phase = std::fmod(phase + wagSpeed * kStep, 2 * PI * 64);
        // a twitch now and then: a quick flick of the tip one way, ringing out
        if (flickT >= 0 && (flickT += kStep) > 0.9f) flickT = -1;
        if ((nextFlick -= kStep) <= 0) {
            seed = seed * 1664525u + 1013904223u;
            if (flick > 1) flickT = 0, flickDir = (seed >> 16) & 1 ? 1.f : -1.f;
            nextFlick = every * (0.5f + ((seed >> 8) % 1000) / 1000.f);
        }
        substep(rig, body, parent, inv, parentInv);
    }
}

void TailSim::shape(const TailRig& rig, Vec3* dir, Vec3* target) const {
    // the shape to aim for, in character space: each segment heads at the profile's bend for its place
    // along the tail, leaning by `side`; the wag swings it sideways, later and wider towards the tip (a
    // travelling wave); idle life sweeps the whole tail slowly, curls the tip and twitches it.
    //
    // The bend profile is splined through the five keys rather than linearly interpolated: a straight
    // lerp between them gives the rest curve four kinks, which the live tail then keeps as flat spots.
    // The wag's envelope is biased to the tip (`wagTip`): a cat keeps the base of its tail poised and
    // moves the tip, and a travelling wave that pauses and surges reads as alive where a full-length
    // metronome reads as a machine. Phase modulation slows the sweep near each turn, so it hesitates.
    const float ph = (seed % 6283) / 1000.f;  // this one's own timing
    const float flickEnv = flickT >= 0 ? std::exp(-flickT * 4.f) * std::sin(flickT * 10.f) : 0.f;
    // phase modulation: the wave lingers at each extreme instead of sweeping through at constant rate
    const float mod = 1.f + 0.35f * std::sin(phase * 0.5f);
    const float wave = std::sin(phase * mod - 2.6f);
    target[0] = rig.rest[0];
    for (int i = 0; i < kSegs; ++i) {
        float s = (i + 0.5f) / kSegs;
        // Catmull-Rom through the keys: kKeys - 1 spans of s, the sample may fall in either half
        float x = s * (kKeys - 1);
        int k = std::min((int)x, kKeys - 2);
        float u = x - k;
        float k0 = keys[std::max(k - 1, 0)], k1 = keys[k], k2 = keys[k + 1], k3 = keys[std::min(k + 2, kKeys - 1)];
        float pitch = k1 + 0.5f * (-k0 + k2) * u + (k0 - 2.5f * k1 + 2.f * k2 - k3) * u * u +
                      (-k0 + 1.5f * k1 - 1.5f * k2 + k3) * u * u * u;
        float tipW = smoothstep(0.5f, 1.f, s);
        // amplitude envelope: 1 at the root when wagTip is 0, concentrated in the tip third at 1
        float env = 1.f - wagTip * smoothstep(0.45f, 1.f, s);
        env *= 1.f - wagTip * 0.35f * smoothstep(0.f, 0.3f, s);  // ... and the very base stays still
        pitch += curl * tipW * std::sin(clock * 0.55f + ph * 1.7f);
        pitch += 0.4f * flick * flickEnv * tipW;
        // the wave itself: wider towards the tip, its envelope keeping the base out of it
        float yaw = side * s + wagAmp * s * env * wave;
        yaw += wrap * s * s * s * (side < 0 ? -1.f : 1.f);  // curled round towards its leaning side
        yaw += sweep * s * std::sin(clock * 0.42f + ph);
        yaw += flickDir * flick * flickEnv * tipW;
        // sideways swings tip the segment towards +-x whichever way it points (a yaw would barely move a
        // tail that hangs straight down)
        pitch *= kDeg, yaw *= kDeg;
        Vec3 d{0, std::sin(pitch), -std::cos(pitch)};
        dir[i] = d * std::cos(yaw) + Vec3{std::sin(yaw), 0, 0};
        target[i + 1] = target[i] + dir[i] * rig.len[i];
    }
}

void TailSim::substep(const TailRig& rig, const Mat4& body, const Mat4& parent, const Mat4& inv,
                         const Mat4& parentInv) {
    Vec3 want[kSegs], target[kSegs + 1];
    shape(rig, want, target);
    // looser chains (higher swing) are softer springs
    const float w0 = freq * (1.3f - 0.5f * rig.swing);
    const Vec3 down{0, -1, 0};
    // The root rides the rig's hips rather than the body alone: the hips rotate in the walk cycle (a
    // yaw twist of up to ~8 degrees, engine.cpp's loc[RIG_HIPS]), so the root's world motion carries the
    // stride, and its acceleration - linear (a start, a stop, a hop) and the swing the hips' rotation
    // adds on top of the body's - swings the tail the other way, trailing and ringing back.
    const Vec3 root = body.point(parent.point(target[0]));
    // (rootSteps: 0 = no last position, 1 = no last velocity yet, 2 = both; a teleport starts over)
    Vec3 accel{};
    if (rootSteps > 0 && length(root - p[0]) > 1.f) rootSteps = 0;
    if (rootSteps > 0) {
        Vec3 vel = (root - p[0]) * (1.f / kStep);
        if (rootSteps > 1) accel = (vel - rootVel) * (1.f / kStep);
        float am = length(accel);
        if (am > kMaxAccel) accel = accel * (kMaxAccel / am);
        rootVel = vel;
    }
    // the hips' rotation this step, as an angular velocity about the root: a yaw change is exactly a
    // turn, and a spin on the spot barely moves the root linearly, so this is the only term that sees
    // it. Measured from a point one unit out along the hips' own +Z (its rest direction), swung round
    // by `parent` against where `body` puts it - both are rotations about the same root.
    Vec3 turn{};
    {
        const Vec3 a = parentInv.dir(parent.dir(Vec3{0, 0, 1}));
        const Vec3 b = inv.dir(body.dir(Vec3{0, 0, 1}));
        const Vec3 w = cross(a, b) * (1.f / std::max(1.f - dot(a, b), 1e-4f));
        const float tm = length(w);
        if (tm > kMaxTurn) turn = w * (kMaxTurn / tm); else turn = w;
    }
    rootSteps = std::min(rootSteps + 1, 2);
    p[0] = root;
    const float r = rig.radius * puff;
    Vec3 prevWant{}, prevSpin{};
    for (int i = 0; i < kSegs; ++i) {
        const float s = (i + 0.5f) / kSegs;
        // softer towards the tip, so motion reaches it late (a whip)
        const float w = w0 * (1.f - 0.5f * s);
        // where this segment should point: its bend from the shape, carried by where its parent really
        // points now (so the tail moves as one piece and bends flow root to tip), plus a little of the
        // absolute shape so it holds the pose
        const Vec3 wantW = normalize(body.dir(want[i]));
        Vec3 goal = wantW;
        if (i > 0) goal = normalize(lerp(arcRotate(prevWant, wantW, dir[i - 1]), wantW, hold));
        prevWant = wantW;
        // damping against the parent's spin (bends ring out, the tail still turns as a whole), plus a
        // little air drag
        const Vec3 rel = i > 0 ? spin[i] - prevSpin : spin[i];
        const Vec3 damp = rel * (2 * zeta * w * 0.75f) + spin[i] * (2 * zeta * w * 0.25f);
        Vec3 torque = cross(dir[i], goal) * (w * w) + cross(dir[i], down) * (grav * (0.5f + s)) +
                      cross(dir[i], accel * -1.f) * (kInertia * (0.4f + 0.6f * s)) -
                      cross(dir[i], turn * -1.f) * (kTurnInertia * (0.4f + 0.6f * s)) - damp;
        spin[i] = spin[i] + torque * kStep;
        spin[i] = spin[i] - dir[i] * dot(spin[i], dir[i]);  // no twist about its own axis
        float a = length(spin[i]) * kStep;
        if (a > 1e-7f) {
            Vec3 ax = spin[i] * (1.f / length(spin[i]));
            Vec3 d = dir[i];
            // Rodrigues about ax (perpendicular to d): d cos a + (ax x d) sin a
            dir[i] = normalize(d * std::cos(a) + cross(ax, d) * std::sin(a));
        }
        p[i + 1] = p[i] + dir[i] * rig.len[i];
        // out of the body: the point radially away from the hull's axis, the segment turned to reach it
        Vec3 q = inv.point(p[i + 1]);
        float R = rig.hullAt(q);
        if (R > 0) {
            R += r;
            float dx = q.x - rig.axisX, dz = q.z - rig.axisZ, d = std::hypot(dx, dz);
            if (d < R) {
                if (d < 1e-4f) dx = 0, dz = -1, d = 1;  // dead centre: out the back
                // soft contact: most of the way out each step, so touching the body never snaps
                const float out = d + (R - d) * 0.6f;
                q.x = rig.axisX + dx / d * out;
                q.z = rig.axisZ + dz / d * out;
                Vec3 nd = normalize(body.point(q) - p[i]);
                // the turn it took is not velocity: drop the part of the spin that pushed it in
                Vec3 push = cross(dir[i], nd);
                if (dot(spin[i], push) < 0) spin[i] = spin[i] - push * (dot(spin[i], push) / std::max(dot(push, push), 1e-9f));
                dir[i] = nd;
                p[i + 1] = p[i] + dir[i] * rig.len[i];
            }
        }
        prevSpin = spin[i];
    }
}

void TailSim::skin(const TailRig& rig, const Mat4& body, int which, std::vector<Vertex>& verts,
                   std::vector<uint32_t>& idx) const {
    const Mat4 inv = rigidInverse(body);
    // the live curve through the rope (character space), its frames carried from the rest frame at the root
    Vec3 q[kSegs + 1], dense[kDense + 1], T[kDense + 1], N[kDense + 1];
    for (int i = 0; i <= kSegs; ++i) q[i] = inv.point(p[i]);
    curve(q, kSegs, dense);
    // Parallel transport along a 3D curve accumulates holonomy: a tail that swings both up and
    // sideways ends up with its fur corkscrewed round the tube. Roll-correct every frame towards the
    // frame gravity would choose, so the strand texture and the shingled locks keep their orientation
    // as it moves.
    Vec3 up{0, 1, 0};
    frames(dense, kDense, arcRotate(rig.rootT, normalize(dense[1] - dense[0]), rig.rootN), T, N);
    for (int i = 0; i <= kDense; ++i) {
        Vec3 t = T[i], n = normalize(N[i] - t * dot(N[i], t));
        // the frame's roll axis is the tangent crossed with up, sign-matched to where the frame is now
        // (so the correction is continuous: it never flips the tail half a turn to agree with itself)
        Vec3 bn = cross(t, up);
        if (dot(bn, n) < 0) bn = bn * -1.f;
        Vec3 fixed = normalize(cross(t, bn));
        // up barely constrains the roll where the tail points along it, so lean on it less there
        float w = 0.35f * (1.f - smoothstep(0.85f, 1.f, std::fabs(dot(t, up))));
        N[i] = normalize(n * (1.f - w) + fixed * w);
        N[i] = normalize(N[i] - t * dot(N[i], t));
    }
    const TailRig::Skin& sk = rig.skin[which ? 1 : 0];
    const uint32_t base = (uint32_t)verts.size();
    for (size_t i = 0; i < sk.verts.size(); ++i) {
        Vertex v = sk.verts[i];
        const TailRig::Ride& r = sk.ride[i];
        Vec3 at = lerp(dense[r.at], dense[r.at + 1], r.frac);
        Vec3 t = normalize(lerp(T[r.at], T[r.at + 1], r.frac)), n = N[r.at];
        n = normalize(n - t * dot(n, t));
        Vec3 bn = cross(t, n);
        // puffed: thicker about the centreline
        Vec3 pos = at + t * r.off.x + (n * r.off.y + bn * r.off.z) * puff;
        Vec3 nrm = normalize(t * r.nrm.x + n * r.nrm.y + bn * r.nrm.z);
        pos = body.point(pos);
        nrm = normalize(body.dir(nrm));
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
