// Headless test harness: runs the real engine on desktop through any GLES3-capable EGL
// (Mesa llvmpipe via the surfaceless platform works without a display or GPU).
//
//   headless <out_dir> [width height [quality [shot-filter]]]
//
// ASH_ASSETS=<dir> points at the built packs (default app/src/main/assets), ASH_SEED=<n> picks the world
// (default 20251029), ASH_DEBUG_FLAGS=<bits> sets DebugFlags, ASH_WEATHER=1/2 forces clear / rain (or snow).
// ASH_CACHE_DIR=<existing directory> opts into on-disk caches; unset or empty keeps cold CPU runs cold.
// ASH_FOLIAGE_PROBE=1: after each normal shot, compare original flags (A) with original|512 (B)
// in A/B/B/A order at the captured pose. ASH_FOLIAGE_MASKS=1024,1536 adds an A/B/B/A comparison
// per extra decimal OR mask. Each batch warms 12 frames, then times ASH_FRAMES frames (default 10).
//
// ASH_SHOTS="name:x:z:yaw:pitch[:seconds];..." renders custom views; x, z are metres from the spawn point.
// A name starting with "@<biome id>" puts the camera in the nearest stretch of that biome instead (x, z
// then offset from there), "@<kind>" (village, city, outpost, ruins, oasis, camp, shrine) by the nearest
// structure of that kind.
//
// ASH_TIME=<hours 0..24> sets the world clock before the shots, to photograph the day/night arc at a
// fixed hour (the sun sweeps +-54 deg of azimuth around solar noon and dips below the horizon to a moon).
//
// ASH_TAIL=<mesh>[:frames[:seconds apart[:distance[:side angle[:pitch]]]]]: finds a person wearing that mesh in the
// villages and cities near the spawn (everyone picked from the cast wears it) and films them from behind and to the side, `frames` shots
// (tail_<n>.ppm) `seconds apart` (default 6 x 0.25 s, 2.2 m, 0.9 rad); ASH_MOOD=<0..3> sets everyone's mood.
//
// ASH_SOFT=<mesh>[:frames[:seconds apart[:distance[:side angle]]]]: the chest's twin - films a person from in front,
// aimed at the chest (default 40 shots 0.075 s apart, 2.5 m, ~30 degrees to one side): 1.5 s of rest, a 0.8 m camera
// side-step over 0.3 s (her turn-towards-you spring swings the chest) and a hold to watch it settle. soft_<n>.ppm, and
// each shot's max handle offset on stdout. ASH_SOFT_SEAM=1 films the seam pair instead: the same person at rest at
// 11.9 m (sim live: seam_near.ppm), 11.9 m with DBG_NO_SOFT (seam_off.ppm) and 12.1 m, just past the gate (seam_far.ppm).
//
// ASH_SOFT_PERF=<mesh>[:frames]: dresses the nearest busy town in that mesh, stands the camera among >= 6 of them and
// prints the engine's own frame costs (compare with and without ASH_DEBUG_FLAGS set to DBG_NO_SOFT, 1048576).
//
// ASH_SOFT_LAB=<mesh>: the debug anatomy lab - the same person search, but DBG_SOFT_ONLY draws the chest region
// alone on a flat background from 0.7 m in front and 30 degrees to the side. Settles 60 frames, then films 60
// shots 5 sim frames apart (83 ms) with pokes at 0.5 / 1.7 / 2.9 s (down, up, lateral); out/lab/soft_<n>.ppm.
//
// Renders a fixed set of camera shots to <out_dir>/<name>.ppm and prints frame timings.
//
// ASH_SELFTEST=1: runs the soft rig + sim selftest (soft.h) on a synthetic rig and mesh and exits,
// before any GL or world work.
//
// ASH_WORLDTEST=1: runs the world-generation selftest (worldgen.h worldSelftest) - the trail graph's
// contracts over the cells around the spawn village - and exits before any GL work. Reads ASH_SEED
// itself (default 20251029), prints WORLDTEST PASS or WORLDTEST FAIL <name>.
//
// ASH_MINDTEST=1: runs the mind system selftest (mind/mind.h mindSelftest) - birth determinism,
// the IQ distribution centring on 100/SD15, drift caps, the dumb-king contract, adaptation and
// the save/load round-trip - and exits before any GL or world work. Prints MINDTEST PASS or
// MINDTEST FAIL <name>.
//
// ASH_AUDIOTEST=1: the procedural audio selftest (audio.h) - renders each voice in isolation and
// checks it produces energy and silence outside its window, then exits. Prints AUDIOTEST PASS or
// AUDIOTEST FAIL <name>.
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <cmath>
#include <thread>

#if defined(__ANDROID__)
// Android 15's bionic rejects executables whose TLS segment is aligned under 64 bytes.
namespace {
thread_local char tlsAlignPad __attribute__((used, aligned(64)));
}
#endif

#include "../../app/src/main/cpp/engine/cache_dir.h"
#include "../../app/src/main/cpp/engine/cloth.h"
#include "../../app/src/main/cpp/engine/engine.h"
#include "../../app/src/main/cpp/engine/mind/mind.h"
#include "../../app/src/main/cpp/engine/soft.h"

#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif

namespace {

bool writePpm(const std::string& path, int w, int h) {
    std::vector<unsigned char> px((size_t)w * h * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = h - 1; y >= 0; --y)
        for (int x = 0; x < w; ++x) std::fwrite(&px[((size_t)y * w + x) * 4], 1, 3, f);
    std::fclose(f);
    return true;
}

bool writeWav(const std::string& path, const std::vector<float>& pcm, int rate) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const uint32_t bytes = (uint32_t)(pcm.size() * 2);
    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f);
    w32(36 + bytes);
    std::fwrite("WAVEfmt ", 1, 8, f);
    w32(16); w16(1); w16(2); w32((uint32_t)rate); w32((uint32_t)rate * 4); w16(4); w16(16);
    std::fwrite("data", 1, 4, f);
    w32(bytes);
    for (float s : pcm) {
        float c = s < -1.f ? -1.f : s > 1.f ? 1.f : s;
        int16_t v = (int16_t)std::lround(c * 32767.f);
        std::fwrite(&v, 2, 1, f);
    }
    std::fclose(f);
    return true;
}

void GL_APIENTRY onGlDebug(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* msg, const void*) {
    static int count = 0;
    if (count++ < 12) std::fprintf(stderr, "GL debug [type 0x%x sev 0x%x]: %s\n", type, severity, msg);
}

struct Shot {
    std::string name;
    float x, z, yaw, pitch, seconds;
};

// ASH_SELFTEST=1: the soft rig and sim on a synthetic rig and mesh - no pack carries soft parts yet,
// so this is the only exercise of the build/reorder/sim path until the asset pipeline lands (soft.h).
//
// The rig's edge anchor is a private helper of soft.cpp, so the test writes its own copy: the pole's
// pivot for mass 0, a third of the support radius below it for the free lower edge (mass 1).
static ash::Vec3 edgeAnchorOf(const ash::SoftRig& rig, int side, int mass = 1) {
    if (mass == 0) return rig.side[side].pivot;
    return rig.side[side].pivot - ash::Vec3{0, rig.side[side].radius * 0.33f, 0};
}

int softSelftest() {
    using namespace ash;  // the engine names below are unqualified, like the tail tests would be
    int fails = 0;
    auto expect = [&](bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++fails; }
    };
    auto part = [](const char* name, Vec3 pivot, float soft) {
        RigPart p;
        p.name = name, p.pivot = pivot, p.soft = soft;
        return p;
    };
    auto vert = [](Vec3 p) {
        Vertex v{};
        v.px = p.x, v.py = p.y, v.pz = p.z;
        return v;
    };

    // a torso and two soft handles: soft_L on +x, soft_R on -x
    PakRig rig;
    rig.parts.push_back(part("torso", {0, 1, 0}, -1));
    rig.parts.push_back(part("soft_L", {0.08f, 1.15f, 0.04f}, 0.6f));
    rig.parts.push_back(part("soft_R", {-0.08f, 1.15f, 0.04f}, 0.3f));
    PakMesh m;
    m.name = "selftest";
    auto addVert = [&](Vec3 p, int part) {
        m.verts.push_back(vert(p));
        rig.vertexPart.push_back((uint8_t)part);
    };
    addVert({0, 1.3f, 0}, 0);                 // 0-2: a torso triangle
    addVert({0.1f, 1.2f, 0}, 0);
    addVert({-0.1f, 1.2f, 0}, 0);
    addVert({0.08f, 1.15f, 0.04f}, 1);        // 3: at soft_L's pivot, w = 1
    addVert({0.13f, 1.15f, 0.04f}, 1);        // 4: 5 cm out
    addVert({0.08f, 1.05f, 0.04f}, 1);        // 5: 10 cm out, the farthest: sets the radius
    addVert({-0.08f, 1.15f, 0.04f}, 2);       // 6: at soft_R's pivot, but in a mixed triangle too:
                                              // a seam vert, w = 0 (the hand-back never tears)
    addVert({-0.16f, 1.15f, 0.04f}, 2);       // 7: 8 cm out
    addVert({-0.08f, 1.23f, 0.04f}, 2);       // 8: 8 cm out, the farthest
    m.idx = {0, 1, 2, 3, 4, 5, 1, 2, 6, 6, 7, 8};
    // breath weights (the static mesh's aCol.a) on the soft verts, for the sim's skin test below
    const uint8_t breathA[6] = {255, 128, 200, 255, 0, 77};
    for (int i = 0; i < 6; ++i) m.verts[3 + i].a = breathA[i];

    // (a) moveSoftLast: only triangles whose three verts are soft move, to the end, order kept.
    // (t2 mixes a torso pair with a soft_R vert: it must stay with the body.)
    std::vector<uint32_t> idx = {0, 1, 2, 3, 4, 5, 1, 2, 6, 6, 7, 8};
    std::vector<uint32_t> idx2 = {90, 91, 92};  // someone else's range, then the same mesh at base 18
    for (uint32_t i : idx) idx2.push_back(i + 18);
    uint32_t moved = moveSoftLast(idx, 0, (uint32_t)idx.size(), 0, rig);
    expect(moved == 6, "moveSoftLast count");
    expect((idx == std::vector<uint32_t>{0, 1, 2, 1, 2, 6, 3, 4, 5, 6, 7, 8}), "moveSoftLast order");
    moved = moveSoftLast(idx2, 3, 12, 18, rig);
    expect(moved == 6, "moveSoftLast count (base)");
    expect((idx2 == std::vector<uint32_t>{90, 91, 92, 18, 19, 20, 19, 20, 24, 21, 22, 23, 24, 25, 26}),
           "moveSoftLast order (base)");

    // (b) SoftRig::build: sides, radius, weights; the lod skin from its own mesh
    PakRig lodRig = rig;  // the same parts; its vertexPart is the lod mesh's own below
    lodRig.vertexPart.clear();
    PakMesh lm;
    lm.name = "selftest_lod";
    auto addLod = [&](Vec3 p, int part) {
        lm.verts.push_back(vert(p));
        lodRig.vertexPart.push_back((uint8_t)part);
    };
    addLod({0.08f, 1.15f, 0.04f}, 1);   // at soft_L's pivot, w = 1
    addLod({0.21f, 1.15f, 0.04f}, 1);   // 13 cm out: past soft_L's radius (0.115), w = 0
    addLod({-0.08f, 1.15f, 0.04f}, 2);  // at soft_R's pivot, w = 1
    lm.idx = {0, 1, 2};
    std::shared_ptr<const SoftRig> r = SoftRig::build(m, rig, &lm, &lodRig);
    expect(r != nullptr, "build");
    if (r) {
        expect(r->side[0].soft == 0.6f && r->side[1].soft == 0.3f, "side softness");
        expect(std::fabs(r->side[0].radius - 0.115f) < 1e-5f, "side 0 radius");
        expect(std::fabs(r->side[1].radius - 0.092f) < 1e-5f, "side 1 radius");
        const SoftRig::Skin& s0 = r->skin[0];
        expect(s0.verts.size() == 6 && s0.idx.size() == 6, "skin 0 size");
        bool range = true, inner = true, sides = true, mono = true;
        for (size_t i = 0; i < s0.w.size(); ++i) {
            range = range && s0.w[i] >= 0.f && s0.w[i] <= 1.f;
            // vert 6 (skin index 3) is the seam vert: it also sits in a mixed triangle, so it rests
            inner = inner && (i == 3 || s0.w[i] > 0.f);
            sides = sides && s0.side[i] == (i < 3 ? 0 : 1);
        }
        mono = s0.w[0] > s0.w[1] && s0.w[1] > s0.w[2] && s0.w[4] >= s0.w[5] && s0.w[4] > s0.w[3];
        expect(range, "weights in [0,1]");
        expect(s0.w[0] == 1.f && s0.w[3] == 0.f, "weight 1 at the free pivot, 0 at the seam one");
        bool below = true;
        for (size_t i = 0; i < s0.w.size(); ++i) below = below && (i == 0 || s0.w[i] < 1.f);
        expect(below, "weight 1 only at the free pivot");
        expect(inner, "weights positive inside (the seam vert rests)");
        expect(sides, "per-vert side");
        expect(mono, "weights fall off with distance; the seam rests");
        const SoftRig::Skin& s1 = r->skin[1];
        expect(s1.verts.size() == 3 && s1.idx.size() == 3, "skin 1 size");
        expect(s1.w[0] == 1.f && s1.w[2] == 1.f, "lod weights at the pivots");
        expect(s1.w[1] == 0.f, "weight 0 at the radius");  // 0.13 >= 0.115
        expect(s1.side[2] == 1, "lod per-vert side");
    }
    // a lod rig whose parts don't line up: the lod skin falls back to the full one
    PakRig lodRig2;
    lodRig2.parts.push_back(part("torso", {0, 1, 0}, -1));
    std::shared_ptr<const SoftRig> r2 = SoftRig::build(m, rig, &lm, &lodRig2);
    expect(r2 && r2->skin[1].verts.size() == r2->skin[0].verts.size(), "lod fallback");

    // (c) nothing soft to build: no soft parts, and soft parts with no triangles
    PakRig plain;
    plain.parts.push_back(part("torso", {0, 1, 0}, -1));
    plain.vertexPart.assign(m.verts.size(), 0);
    expect(SoftRig::build(m, plain, nullptr, nullptr) == nullptr, "build without soft parts");
    PakRig untagged;
    untagged.parts.push_back(part("torso", {0, 1, 0}, -1));
    untagged.parts.push_back(part("soft_L", {0.08f, 1.15f, 0.04f}, 0.6f));
    untagged.vertexPart.assign(m.verts.size(), 0);
    expect(SoftRig::build(m, untagged, nullptr, nullptr) == nullptr, "build without soft triangles");

    // the sim: the same body/breath pair for every check below
    const Mat4 body = Mat4::translation({2.f, 0.5f, -3.f}) * Mat4::rotY(0.7f) * Mat4::rotZ(0.1f);
    const Mat4 br = Mat4::translation({0, 1.156f, 0}) * Mat4::scale({1.008f, 1.f, 1.025f}) *
                    Mat4::translation({0, -1.15f, 0});

    // (d) skin with the handles at their anchors (where the first step leaves them): exactly the
    // static mesh's formula - breath applied once, by the pack's own alpha weight, or the seam
    // between the dynamic region and the static mesh would show; a = 0 on output
    if (r) {
        SoftSim atRest;
        atRest.step(*r, body, Mat4::identity(), br, 0.f);
        for (int which = 0; which < 2; ++which) {
            const SoftRig::Skin& sk = r->skin[which];
            std::vector<Vertex> verts;
            std::vector<uint32_t> idx;
            verts.push_back(Vertex{});  // someone else's region is already in the buffer
            atRest.skin(*r, body, Mat4::identity(), br, which, 1.f, verts, idx);
            expect(verts.size() == sk.verts.size() + 1 && idx.size() == sk.idx.size(), "skin size");
            bool seam = true, noBreath = true, remap = true, nrmOk = true;
            for (size_t i = 0; i < sk.verts.size(); ++i) {
                const Vertex& x = sk.verts[i];
                Vec3 rest{x.px, x.py, x.pz};
                Vec3 want = body.point(lerp(rest, br.point(rest), x.a / 255.f));
                const Vertex& got = verts[i + 1];  // + 1: past the junk vertex
                seam = seam && length(Vec3{got.px, got.py, got.pz} - want) < 1e-5f;
                noBreath = noBreath && got.a == 0;
                remap = remap && idx[i] == 1 + sk.idx[i];
                // at rest the normals are the packed ones through the body's rotation, unchanged:
                // a rest frame that rebuilt them would not match the static mesh's shading
                Vec3 n = normalize(body.dir({x.nx / 127.f, x.ny / 127.f, x.nz / 127.f}));
                nrmOk = nrmOk && std::fabs(got.nx - std::lround(clampf(n.x, -1, 1) * 127)) <= 1 &&
                        std::fabs(got.ny - std::lround(clampf(n.y, -1, 1) * 127)) <= 1 &&
                        std::fabs(got.nz - std::lround(clampf(n.z, -1, 1) * 127)) <= 1;
            }
            expect(seam, "skin at rest is the static mesh's formula");
            expect(noBreath, "skin output a == 0");
            expect(remap, "skin idx offset by the pre-append size");
            expect(nrmOk, "skin at rest keeps the packed normals");
        }

        // (e) a 1 cm displacement rings out: the offset decays (peak past 0.5 s under the peak in
        // the first 0.1 s; it settles onto the sag, not exactly 0)
        SoftSim decay;
        decay.step(*r, body, Mat4::identity(), br, 0.f);
        decay.pos[0][0] += Vec3{0.01f, 0, 0};
        const Vec3 anchor0 = body.point(br.point(r->side[0].pivot));
        float early = 0, late = 0;
        for (int n = 1; n <= 180; ++n) {  // 3 s at 60 Hz
            decay.step(*r, body, Mat4::identity(), br, n / 60.f);
            float off = length(decay.pos[0][0] - anchor0);
            if (n <= 6) early = std::max(early, off);  // the first 0.1 s
            if (n >= 30) late = std::max(late, off);   // past 0.5 s
        }
        expect(late < early, "a displacement decays");

        // (e2) the free edge lags the pole: the same shove moves the lower mass further and later,
        // which is what makes the bottom of the region swing instead of the whole patch sliding
        {
            SoftSim lag;
            lag.step(*r, body, Mat4::identity(), br, 0.f);
            const Vec3 pole0 = lag.pos[0][0], edge0 = lag.pos[0][1];
            lag.pos[0][0] = pole0 + Vec3{0.01f, 0, 0};
            lag.pos[0][1] = edge0 + Vec3{0.01f, 0, 0};
            float polePeak = 0, edgePeak = 0;
            for (int n = 1; n <= 90; ++n) {  // 1.5 s: enough for the edge's slower spring to answer
                lag.step(*r, body, Mat4::identity(), br, n / 60.f);
                const Vec3 pa = body.point(br.point(r->side[0].pivot));
                polePeak = std::max(polePeak, length(lag.pos[0][0] - pa));
                edgePeak = std::max(edgePeak, length(lag.pos[0][1] - pa));
            }
            expect(edgePeak > polePeak * 1.05f, "the free edge swings wider than the pole");
        }

        // (e3) the deformation is not a rigid translation: a shove changes the region's shape.
        // A vert sitting along the shove axis is dragged with it (par = 0.05 m), while one across
        // that axis is only pinched by the squash (par = 0), so the two travel different distances
        // even though both carry the same weight - a rigid slide would move them identically.
        {
            SoftSim deform;
            deform.step(*r, body, Mat4::identity(), br, 0.f);
            const Vec3 anchorL = body.point(br.point(r->side[0].pivot));
            const Vec3 shove{0.02f, 0, 0};
            deform.pos[0][0] = anchorL + shove;
            deform.pos[0][1] = body.point(br.point(edgeAnchorOf(*r, 0))) + shove;
            std::vector<Vertex> verts;
            std::vector<uint32_t> idx;
            deform.skin(*r, body, Mat4::identity(), br, 0, 1.f, verts, idx);
            int iAlong = -1, iAcross = -1;
            for (size_t i = 0; i < r->skin[0].verts.size(); ++i) {
                if (r->skin[0].side[i] != 0) continue;
                if (std::fabs(r->skin[0].verts[i].px - 0.13f) < 1e-4f) iAlong = (int)i;  // 5 cm along +x
                if (std::fabs(r->skin[0].verts[i].py - 1.05f) < 1e-4f) iAcross = (int)i;  // 10 cm along -y
            }
            expect(iAlong >= 0 && iAcross >= 0, "deformation: a vert along and across the shove");
            if (iAlong >= 0 && iAcross >= 0) {
                auto moved = [&](int i) {
                    const Vertex& x = r->skin[0].verts[i];
                    Vec3 want = body.point(lerp(Vec3{x.px, x.py, x.pz}, br.point(Vec3{x.px, x.py, x.pz}),
                                                x.a / 255.f));
                    return length(Vec3{verts[i].px, verts[i].py, verts[i].pz} - want);
                };
                const float along = moved(iAlong), across = moved(iAcross);
                expect(along > 0.005f, "deformation: the vert along the shove travels with it");
                expect(across > 1e-4f, "deformation: the vert across it is pinched too");
                expect(along > across * 3.f, "deformation: the shape changes, not a rigid slide");
            }
        }

        // (e4) the fade: half way out the deformation is half strength, and at 0 it is the rest pose
        {
            SoftSim f;
            f.step(*r, body, Mat4::identity(), br, 0.f);
            const Vec3 aL = body.point(br.point(r->side[0].pivot));
            f.pos[0][0] = aL + Vec3{0.02f, 0, 0};
            f.pos[0][1] = body.point(br.point(edgeAnchorOf(*r, 0))) + Vec3{0.02f, 0, 0};
            float full = 0, half = 0, none = 0;
            auto measure = [&](float fade) {
                std::vector<Vertex> verts;
                std::vector<uint32_t> idx;
                f.skin(*r, body, Mat4::identity(), br, 0, fade, verts, idx);
                float m = 0;
                for (size_t i = 0; i < r->skin[0].verts.size(); ++i) {
                    const Vertex& x = r->skin[0].verts[i];
                    Vec3 want = body.point(lerp(Vec3{x.px, x.py, x.pz},
                                                 br.point(Vec3{x.px, x.py, x.pz}), x.a / 255.f));
                    m = std::max(m, length(Vec3{verts[i].px, verts[i].py, verts[i].pz} - want));
                }
                return m;
            };
            full = measure(1.f), half = measure(0.5f), none = measure(0.f);
            expect(none < 1e-6f, "fade 0 is the rest pose");
            expect(half > 0.3f * full && half < 0.7f * full, "fade scales the deformation");
        }

        // (f) a 10 cm anchor jump (a teleport) after those 3 s: every handle stays within
        // radius * 0.6 of its own anchor - the clamp, not the springs, does the work
        const Mat4 jumped = Mat4::translation({0.1f, 0, 0}) * body;
        float worst[2] = {0, 0};
        for (int n = 1; n <= 120; ++n) {
            decay.step(*r, jumped, Mat4::identity(), br, 3.f + n / 60.f);
            for (int h = 0; h < 2; ++h) {
                for (int e = 0; e < 2; ++e)
                    worst[h] = std::max(worst[h],
                                        length(decay.pos[h][e] - jumped.point(br.point(edgeAnchorOf(*r, h, e)))));
            }
        }
        expect(worst[0] <= r->side[0].radius * 0.6f + 1e-6f && worst[1] <= r->side[1].radius * 0.6f + 1e-6f,
               "an anchor jump stays within radius * 0.6");
    }

    // (g) the renderer's cut (renderer.cpp): the index order is [body, soft, tail], so the cut
    // composes from the end - the reachable combos are none, tail only (the tail's gate is wider),
    // and both; the counts are just this arithmetic, no GL
    {
        const uint32_t count = 100, tailIdx = 30, softIdx = 18;
        auto drawn = [&](bool tail, bool soft) { return count - ((tail ? tailIdx : 0) + (soft ? softIdx : 0)); };
        expect(drawn(false, false) == count, "cut: neither");
        expect(drawn(true, false) == count - 30, "cut: tail only");
        expect(drawn(true, true) == count - 48, "cut: tail and soft");
    }

    // (h) the handle offset is world-space and must come back through the body's inverse rotation:
    // a rotated body with a known offset pins the toBody transpose (and the per-vert weight/side).
    // The expected position is written out here, not by calling the sim's own helpers.
    if (r) {
        SoftSim one;
        one.step(*r, body, Mat4::identity(), br, 0.f);
        const Vec3 anchor0 = body.point(br.point(r->side[0].pivot));
        const Vec3 offset{0.01f, 0, 0};  // world: 1 cm along +x
        one.pos[0][0] = anchor0 + offset;
        std::vector<Vertex> verts;
        std::vector<uint32_t> idx;
        one.skin(*r, body, Mat4::identity(), br, 0, 1.f, verts, idx);
        // body = translation * rotY(0.7) * rotZ(0.1), so R-transpose = rotZ(-0.1) * rotY(-0.7)
        const Mat4 rT = Mat4::rotZ(-0.1f) * Mat4::rotY(-0.7f);
        auto want = [&](const Vertex& x, float w) {
            const Vec3 rest{x.px, x.py, x.pz};
            return body.point(lerp(rest, br.point(rest), x.a / 255.f) + rT.dir(offset) * w);
        };
        int atPivot = -1, partial = -1;
        for (size_t i = 0; i < r->skin[0].verts.size(); ++i) {
            if (r->skin[0].side[i] != 0) continue;
            if (r->skin[0].w[i] == 1.f) atPivot = (int)i;
            else if (partial < 0 && r->skin[0].w[i] > 0.f) partial = (int)i;
        }
        expect(atPivot >= 0 && partial >= 0, "skin offset: a soft_L vert at and inside the pivot");
        if (atPivot >= 0) {
            const Vertex& x = r->skin[0].verts[atPivot];
            const Vec3 got = {verts[atPivot].px, verts[atPivot].py, verts[atPivot].pz};
            expect(length(got - want(x, r->skin[0].w[atPivot])) < 1e-5f,
                   "skin offset: weight 1 uses R-transpose on a rotated body");
        }
        if (partial >= 0) {
            const Vertex& x = r->skin[0].verts[partial];
            const Vec3 got = {verts[partial].px, verts[partial].py, verts[partial].pz};
            const Vec3 rest = body.point(lerp(Vec3{x.px, x.py, x.pz},
                                              br.point(Vec3{x.px, x.py, x.pz}), x.a / 255.f));
            // the vertex also carries the squash, so its travel is not the translation alone: what
            // pins the transpose is the component along the shove's body-space direction, which must
            // come out at the vertex's weight (within the few percent the squash adds along that
            // axis). A wrong transpose - a body rotation applied twice, or none - would rotate this
            // component to a different length or sign.
            const float w = r->skin[0].w[partial];
            const Vec3 dir = normalize(rT.dir(offset));
            const float along = dot(got - rest, dir);
            expect(std::fabs(along - length(rT.dir(offset)) * w) < 0.05f * length(rT.dir(offset)) * w,
                   "skin offset: partial weight carries the offset's body-space direction");
            expect(length(got - rest) > std::fabs(along),
                   "skin offset: a partial vert is deformed as well as carried");
        }
    }

    if (fails) return 1;
    std::printf("SELFTEST PASS\n");
    return 0;
}

// ASH_SELFTEST=1: the cloth rig, solver and skin on a synthetic skirt (cloth.h) - a closed tube of six
// columns and six rows, its waist ring on `hips` (an anchor) and the rest on two `cloth_skirt` chains,
// plus one body-only triangle that must not move. No pack carries cloth parts this harness can rely on,
// so this is the exercise of the build/solve/skin path that runs in CI.
int clothSelftest() {
    using namespace ash;
    int fails = 0;
    auto expect = [&](bool ok, const char* what) {
        if (!ok) { std::printf("FAIL cloth: %s\n", what); ++fails; }
    };
    constexpr int kCols = 6, kRows = 6;

    PakRig rig;
    auto part = [](const char* name, int parent, Vec3 pivot, float swing) {
        RigPart p;
        p.name = name, p.parent = parent, p.pivot = pivot, p.swing = swing;
        return p;
    };
    rig.parts.push_back(part("hips", -1, {0, 1.0f, 0}, -1));
    rig.parts.push_back(part("cloth_skirt_0_a", 0, {0, 0.9f, 0.13f}, 0.8f));
    rig.parts.push_back(part("cloth_skirt_0_b", 1, {0, 0.7f, 0.19f}, 0.8f));
    // the legs, vertless: the stride's capsules hang off their pivots (substep), and the seam and
    // anchor tests swing them through the walk cycle the way engine.cpp's pose does
    rig.parts.push_back(part("thigh_L", 0, {0.04f, 0.85f, 0}, -1));
    rig.parts.push_back(part("thigh_R", 0, {-0.04f, 0.85f, 0}, -1));
    rig.parts.push_back(part("shin_L", 3, {0.04f, 0.55f, 0}, -1));
    rig.parts.push_back(part("shin_R", 4, {-0.04f, 0.55f, 0}, -1));
    PakMesh m;
    m.name = "cloth_selftest";
    auto vid = [](int j, int i) { return (uint32_t)(j * kCols + i); };
    for (int j = 0; j < kRows; ++j) {
        const float y = 1.0f - 0.1f * j, rad = 0.10f + 0.03f * j;
        for (int i = 0; i < kCols; ++i) {
            const float a = 2 * PI * i / kCols;
            Vertex v{};
            v.px = std::sin(a) * rad, v.py = y, v.pz = std::cos(a) * rad;
            v.nz = 127;                       // straight out: the rest normals all agree
            v.r = v.g = v.b = 200;            // a known albedo, for the fold-shade test
            v.nw = 127;                       // and a known ink width
            v.a = j == 0 ? 255 : 0;           // the waist rides the breath, the rest does not
            m.verts.push_back(v);
            rig.vertexPart.push_back((uint8_t)(j == 0 ? 0 : (j < 3 ? 1 : 2)));
        }
    }
    for (int j = 0; j + 1 < kRows; ++j)
        for (int i = 0; i < kCols; ++i) {
            const int i2 = (i + 1) % kCols;
            m.idx.insert(m.idx.end(), {vid(j, i), vid(j, i2), vid(j + 1, i)});
            m.idx.insert(m.idx.end(), {vid(j, i2), vid(j + 1, i2), vid(j + 1, i)});
        }
    // a body-only triangle (the legs inside the skirt): it must stay in the static part of the range
    for (int i = 0; i < 3; ++i) {
        Vertex v{};
        v.px = 0.03f * (i - 1), v.py = 0.9f - 0.2f * i, v.pz = 0;
        v.nz = 127;
        m.verts.push_back(v);
        rig.vertexPart.push_back(0);
    }
    const uint32_t bodyTri = (uint32_t)m.verts.size() - 3;
    m.idx.insert(m.idx.end(), {bodyTri, bodyTri + 1, bodyTri + 2});
    m.lo = {-0.3f, 0.f, -0.3f}, m.hi = {0.3f, 1.f, 0.3f};
    const size_t nTri = m.idx.size() / 3;

    // (a) moveClothLast: any vertex on a cloth part takes its triangle, so the waist band's mixed
    // triangles move with the skirt; the body-only triangle does not, and lands first.
    std::vector<uint32_t> idx = m.idx;
    const uint32_t moved = moveClothLast(idx, 0, (uint32_t)idx.size(), 0, rig);
    expect(moved == (uint32_t)(nTri - 1) * 3, "moveClothLast count");
    expect(idx[0] == bodyTri && idx[1] == bodyTri + 1 && idx[2] == bodyTri + 2,
           "moveClothLast leaves the body triangle in front");
    std::vector<uint32_t> sorted = m.idx;
    std::sort(sorted.begin(), sorted.end());
    std::vector<uint32_t> got = idx;
    std::sort(got.begin(), got.end());
    expect(sorted == got, "moveClothLast only reorders");
    // someone else's range, then the same mesh at base 1000: the base offset must be honoured
    std::vector<uint32_t> idx2 = {900, 901, 902};
    for (uint32_t i : m.idx) idx2.push_back(i + 1000);
    const uint32_t moved2 = moveClothLast(idx2, 3, (uint32_t)m.idx.size(), 1000, rig);
    expect(moved2 == moved && idx2[3] == 1000 + bodyTri, "moveClothLast count and order (base)");

    // (b) the rig: one floating garment, its own proxy (36 verts is under the clustering threshold),
    // the waist pinned, conditions on every triangle and hinge on every interior edge
    std::shared_ptr<const ClothRig> cr = ClothRig::build(m, rig, nullptr, nullptr);
    expect(cr != nullptr, "ClothRig::build");
    if (!cr) { if (fails) return 1; return 1; }
    expect(cr->garments.size() == 1, "one garment");
    expect(cr->particles() == kCols * kRows, "the proxy is the fine mesh at this size");
    int pinned = 0;
    for (const auto& p : cr->part) pinned += p.invMass <= 0 ? 1 : 0;
    expect(pinned == kCols, "the waist ring is pinned");
    expect(cr->tris.size() == (size_t)(kRows - 1) * kCols * 2, "a stretch/shear condition set per triangle");
    expect(cr->hinges.size() > 0, "bending hinges on the interior edges");
    expect(cr->garmentsSkipped == 0, "nothing classified tight");
    expect(cr->skin[0].verts.size() == (size_t)kCols * kRows && cr->skin[0].idx.size() == (nTri - 1) * 3,
           "the region's skin");
    expect(cr->skin[1].verts.size() == cr->skin[0].verts.size(), "no lod: skin[1] falls back");
    bool waistPinned = true, hemFree = true;
    for (size_t i = 0; i < cr->skin[0].verts.size(); ++i) {
        const bool row0 = cr->skin[0].verts[i].py > 0.95f;
        waistPinned = waistPinned && (!row0 || cr->skin[0].fine[i].pin > 0.5f);
        hemFree = hemFree && (row0 || cr->skin[0].fine[i].pin < 0.5f);
    }
    expect(waistPinned, "the waist's fine vertices are anchors");
    expect(hemFree, "the rest simulate");

    // A short trim piece right on the skirt but with no free proxy (all of its little root
    // triangle is pinned). Proximity to the skirt must not send its LOD vertices onto that sim.
    {
        PakMesh layered = m;
        PakRig layers = rig;
        const Vertex ref = m.verts[vid(3, 0)];
        const Vec3 root{ref.px, ref.py, ref.pz};
        const uint8_t scarf = (uint8_t)layers.parts.size();
        layers.parts.push_back(part("cloth_scarf_0", 0, root, 0.8f));
        const uint32_t base = (uint32_t)layered.verts.size();
        for (int i = 0; i < 3; ++i) {
            Vertex x = ref;
            x.px += 0.01f * (i - 1), x.py += (i == 1 ? 0.005f : 0);
            layered.verts.push_back(x);
            layers.vertexPart.push_back(scarf);
        }
        layered.idx.insert(layered.idx.end(), {base, base + 1, base + 2});
        PakMesh lod = layered;
        // Decimation can put a root vertex beyond the full mesh's tiny pin radius. It must
        // still draw statically, instead of transferring to an unrelated proxy within 8 cm.
        lod.verts.back().py -= 0.03f;
        auto layeredRig = ClothRig::build(layered, layers, &lod, &layers);
        expect(layeredRig && layeredRig->garments.size() == 1 &&
               layeredRig->skin[1].fine.back().pin > .5f, "fitted trim cannot ride a nearby skirt");
    }

    const Mat4 body = Mat4::translation({2.f, 0.5f, -3.f}) * Mat4::rotY(0.7f) * Mat4::rotZ(0.1f);
    const Mat4 br = Mat4::identity();
    // the rig at rest, and a walk pose like engine.cpp's: the hips' stride twist, the torso's lean
    // and the thighs scissoring about their pivots, all character space
    Mat4 idRig[RIG_SLOTS], walkRig[RIG_SLOTS];
    for (int s = 0; s < RIG_SLOTS; ++s) idRig[s] = Mat4::identity();
    std::copy(idRig, idRig + RIG_SLOTS, walkRig);
    auto about = [](Vec3 piv, float ax) {
        return Mat4::translation(piv) * Mat4::rotX(ax) * Mat4::translation(piv * -1.f);
    };

    // (c) skinning the reseeded sim is the static mesh's formula, vertex for vertex - at rest and
    // mid-stride (the pose is the shader's own: slot pose, then breath, then the body): the seam at
    // the waist and at the gate is invisible either way. Albedo/ink untouched (nothing is folded).
    for (int posed = 0; posed < 2; ++posed) {
        if (posed) {
            walkRig[RIG_HIPS] = Mat4::translation({0, 1.0f, 0}) * Mat4::rotY(0.09f) *
                                 Mat4::translation({0, -1.0f, 0});
            walkRig[RIG_THIGH_L] = about({0.04f, 0.85f, 0}, 0.42f);
            walkRig[RIG_THIGH_R] = about({-0.04f, 0.85f, 0}, -0.42f);
        }
        const Mat4* rigXf = posed ? walkRig : idRig;
        ClothSim cs;
        cs.step(*cr, body, body, br, rigXf, 0.f, 1.f);
        std::vector<Vertex> verts;
        std::vector<uint32_t> idxv;
        verts.push_back(Vertex{});  // someone else's region is already in the buffer
        cs.skin(*cr, body, body, br, rigXf, 0, 1.f, verts, idxv);
        expect(verts.size() == cr->skin[0].verts.size() + 1 && idxv.size() == cr->skin[0].idx.size(),
               "skin size");
        bool seam = true, clean = true, noBreath = true, remap = true;
        for (size_t i = 0; i < cr->skin[0].verts.size(); ++i) {
            const Vertex& x = cr->skin[0].verts[i];
            const Vec3 rest{x.px, x.py, x.pz};
            const Vec3 posed0 = rigXf[cr->skin[0].fine[i].slot].point(rest);
            const Vec3 want = body.point(lerp(posed0, br.point(posed0), x.a / 255.f));
            const Vertex& g = verts[i + 1];
            seam = seam && length(Vec3{g.px, g.py, g.pz} - want) < 1e-4f;
            clean = clean && g.r == x.r && g.g == x.g && g.b == x.b && g.nw == x.nw;
            noBreath = noBreath && g.a == 0 && g.wind == 0;
            remap = remap && idxv[i] == 1 + cr->skin[0].idx[i];
        }
        expect(seam, posed ? "skin mid-stride is the static mesh's posed formula"
                           : "skin at rest is the static mesh's formula");
        expect(clean, "no fold shade and no ink change at rest");
        expect(noBreath, "skin output carries no breath or head weight");
        expect(remap, "skin idx offset by the pre-append size");
    }

    // (d) 3 s under gravity with the body turning: nothing explodes, the anchors stay exactly where
    // the body carries them, the cloth barely stretches, and the hem has moved from its authored rest
    {
        ClothSim cs;
        cs.step(*cr, body, body, br, idRig, 0.f, 1.f);
        bool finite = true, anchors = true, stretch = true;
        float peak = 0;
        for (int n = 1; n <= 180; ++n) {
            const float t = n / 60.f;
            const Mat4 b = Mat4::translation({2.f + 0.4f * std::sin(t * 1.3f), 0.5f, -3.f}) * Mat4::rotY(0.7f + 0.6f * std::sin(t * 0.9f));
            cs.step(*cr, b, b, br, idRig, t, 1.f);
            peak = std::max(peak, cs.maxOff);
            for (size_t i = 0; i < cr->part.size(); ++i) {
                const auto& p = cr->part[i];
                if (!std::isfinite(cs.x[i].x + cs.x[i].y + cs.x[i].z)) finite = false;
                if (p.invMass > 0) continue;
                const Vec3 want = b.point(lerp(p.rest, br.point(p.rest), p.breathW));
                if (length(cs.x[i] - want) > 1e-5f) anchors = false;
            }
        }
        expect(finite, "no NaN in 3 s of sim");
        expect(anchors, "the anchors stay exactly on the body");
        expect(peak > 0.004f, "the cloth moved");
        expect(peak < 0.30f, "and did not fly off");
        for (const auto& t : cr->tris) {
            const auto& a = cr->part[t.p[0]].rest;
            const auto& b = cr->part[t.p[1]].rest;
            const float want = length(Vec3{b.x - a.x, b.y - a.y, b.z - a.z});
            const Vec3 pa = cs.x[t.p[0]], pb = cs.x[t.p[1]];
            const float got = length(pb - pa);
            if (std::fabs(got - want) > 0.15f * want) stretch = false;
        }
        expect(stretch, "edges stay within 15% of their rest length");

        // a shove rings out: displace every free particle and watch the offset decay, not grow
        for (size_t i = 0; i < cs.x.size(); ++i)
            if (cr->part[i].invMass > 0) cs.x[i] = cs.x[i] + Vec3{0.05f, 0, 0};
        float early = 0, late = 1e9f;
        for (int n = 1; n <= 240; ++n) {
            cs.step(*cr, body, body, br, idRig, 3.f + n / 60.f, 1.f);
            if (n <= 6) early = std::max(early, cs.maxOff);
            if (n > 180) late = std::min(late, cs.maxOff);
        }
        expect(std::isfinite(early) && late < early, "a shove settles");
    }

    // (f) a straight walk, the case the pose was wired in for: the body glides at a constant speed
    // with only the stride's bob and roll, and the garment must move. The anchors riding the walk
    // pose (hips twist, legs scissoring - the capsules of substep) pump it every step; the body-only
    // frame of the old sim excites almost nothing (a constant velocity), which read as clothes
    // frozen on a walking character. The signal is the hem's peak-to-peak lateral swing through
    // the walk (droop and other steady offsets cancel); the posed run must swing further than the
    // same walk with the rig off. The anchors must also sit exactly on the posed body, seam-exact.
    // A narrower hem than (b)'s cone, so the stride's capsules actually reach it (a real skirt
    // brushes the legs it drapes over; the wide cone cleared them by 10 cm).
    {
        PakMesh mm = m;
        for (int j = 0; j < kRows; ++j) {
            const float rad = 0.10f + 0.015f * j;  // hem 0.175: inside the swung leg's reach
            for (int i = 0; i < kCols; ++i) {
                Vertex& v = mm.verts[vid(j, i)];
                const float a = 2 * PI * i / kCols;
                v.px = std::sin(a) * rad, v.pz = std::cos(a) * rad;
            }
        }
        std::shared_ptr<const ClothRig> cr2 = ClothRig::build(mm, rig, nullptr, nullptr);
        expect(cr2 != nullptr, "the narrow skirt builds");
        if (cr2) {
            // the same walk twice, reseeded at the walk's own first frame (a reseed elsewhere is a
            // teleport that buries the signal under a settling spike): once posed (hips twist +
            // thighs scissoring), once with the rig off. maxOff settles to the same droop either
            // way, so the measured signal is the hem's lateral travel in the body's frame.
            const float cadence = 2.f * PI * 1.55f;
            auto walk = [&](bool posed) {
                const Mat4 b0 = Mat4::translation({0.f, 0.512f, -3.f}) * Mat4::rotY(0.7f);
                Mat4 xf0[RIG_SLOTS];
                std::copy(idRig, idRig + RIG_SLOTS, xf0);
                ClothSim cs;
                cs.step(*cr2, b0, b0, br, xf0, 0.f, 1.f);  // reseed at the walk's first frame
                std::vector<float> lo(cr2->part.size(), 1e9f), hi(cr2->part.size(), -1e9f);
                bool anchors = true;
                for (int n = 1; n <= 300; ++n) {  // five seconds, a stroll's cadence
                    const float t = n / 60.f;
                    const float s = std::sin(t * cadence), c = std::cos(t * cadence);
                    // constant velocity: the frame the garment rides, a bob at step frequency
                    const Mat4 b = Mat4::translation({1.3f * t, 0.5f + 0.012f * std::fabs(s), -3.f}) *
                                   Mat4::rotY(0.7f) * Mat4::rotZ(0.01f * s);
                    Mat4 xf[RIG_SLOTS];
                    std::copy(idRig, idRig + RIG_SLOTS, xf);
                    if (posed) {
                        xf[RIG_HIPS] = Mat4::translation({0, 1.0f, 0}) * Mat4::rotY(s * 0.09f) *
                                       Mat4::translation({0, -1.0f, 0});
                        xf[RIG_TORSO] = Mat4::translation({0, 1.05f, 0}) * Mat4::rotY(-s * 0.13f) *
                                        Mat4::translation({0, -1.05f, 0});
                        xf[RIG_THIGH_L] = about({0.04f, 0.85f, 0}, -s * 0.42f);
                        xf[RIG_THIGH_R] = about({-0.04f, 0.85f, 0}, s * 0.42f);
                    }
                    // wind off: it sways the hem on its own (kWindAcc ~ half of gravity at the
                    // gust peak), and the measurement here is the stride's own contribution
                    cs.step(*cr2, b, b, br, xf, t, 0.f);
                    const bool settled = n > 180;  // let the drag's backward settle finish first
                    const Mat4 inv = Mat4::rotZ(-0.01f * s) * Mat4::rotY(-0.7f) *
                                    Mat4::translation({-1.3f * t, -(0.5f + 0.012f * std::fabs(s)), 3.f});
                    for (size_t i = 0; i < cr2->part.size(); ++i) {
                        const auto& p = cr2->part[i];
                        if (p.invMass > 0) {
                            if (settled && p.rest.y < 0.55f) {  // the hem's ring
                                const Vec3 q = inv.point(cs.x[i]);
                                lo[i] = std::min(lo[i], q.z), hi[i] = std::max(hi[i], q.z);
                            }
                            continue;
                        }
                        const Vec3 want = b.point(xf[p.slot].point(lerp(p.rest, br.point(p.rest), p.breathW)));
                        if (length(cs.x[i] - want) > 1e-5f) anchors = false;
                    }
                }
                float swing = 0;  // the most any hem particle travels through the walk, in Z
                for (size_t i = 0; i < cr2->part.size(); ++i)
                    if (cr2->part[i].invMass > 0 && cr2->part[i].rest.y < 0.55f)
                        swing = std::max(swing, hi[i] - lo[i]);
                return std::make_pair(swing, anchors);
            };
            const auto [flat, flatOk] = walk(false);
            const auto [posed, posedOk] = walk(true);
            std::printf("walk probe: flat %.4f posed %.4f\n", flat, posed);
            expect(flatOk && posedOk, "a straight walk: the anchors ride the posed body exactly");
            expect(std::isfinite(flat) && std::isfinite(posed), "a straight walk: no NaN");
            expect(posed > 0.02f, "a straight walk: the posed hem swings");
            expect(posed > flat * 2.f,
                   "a straight walk: the stride swings it further than the body alone");
        }
    }
    // (e) the gates nest, so the renderer's single cut composed from the end is always right: the
    // range reads body, soft, cloth, tail and each region is gated tighter than the one after it
    expect(kSoftSimDistance < kClothSimDistance && kClothSimDistance < kTailSimDistance, "gates nest");
    {
        const uint32_t count = 200, tailIdx = 30, clothIdx = 48, softIdx = 18;
        auto drawn = [&](bool tail, bool cloth, bool soft) {
            return count - ((tail ? tailIdx : 0) + (cloth ? clothIdx : 0) + (soft ? softIdx : 0));
        };
        expect(drawn(false, false, false) == count, "cut: none");
        expect(drawn(true, false, false) == count - 30, "cut: tail only");
        expect(drawn(true, true, false) == count - 78, "cut: tail and cloth");
        expect(drawn(true, true, true) == count - 96, "cut: all three");
    }

    if (fails) return 1;
    std::printf("CLOTH SELFTEST PASS\n");
    return 0;
}

int navSelftest() {
    using namespace ash;
    int fails = 0;
    auto expect = [&](bool ok, const char* what) {
        if (!ok) { std::printf("FAIL nav: %s\n", what); ++fails; }
    };

    WorldGen gen(20251029u);
    const auto& v = gen.spawnVillage();
    World w;
    w.gen = &gen;
    w.cx = (int)std::floor(v.x / kChunk);
    w.cz = (int)std::floor(v.z / kChunk);
    const float ox = w.x0(), oz = w.z0();
    // Place a house-sized box collider in the middle and a street running around it.
    w.addBox(ox + 32.f, oz + 32.f, 3.0f, 3.0f);
    std::vector<std::pair<Vec3, Vec3>> streets = {
        {{ox + 10.f, 2.0f, oz + 20.f}, {ox + 54.f, 0.f, oz + 20.f}},
        {{ox + 54.f, 2.0f, oz + 20.f}, {ox + 54.f, 0.f, oz + 44.f}},
    };
    NavGrid nav;
    nav.build(w, streets);

    expect(!nav.walkable(0, 10) && !nav.walkable(63, 10), "border margin non-walkable");
    expect(!nav.walkable(32, 32), "house box interior non-walkable");
    expect(nav.walkable(20, 20) && nav.cellCost(20, 20) == 1, "street cell cost is 1");
    expect(nav.walkable(20, 10) && nav.cellCost(20, 10) == 2, "open ground cost is 2");
    expect(nav.component(20, 20) > 0 && nav.component(20, 20) == nav.component(45, 45),
           "exterior cells share a connected component");

    // A hollow walled enclosure separates its interior component from the outside.
    w.addBox(ox + 16.f, oz + 44.f, 4.0f, 0.5f);
    w.addBox(ox + 16.f, oz + 52.f, 4.0f, 0.5f);
    w.addBox(ox + 12.f, oz + 48.f, 0.5f, 4.0f);
    w.addBox(ox + 20.f, oz + 48.f, 0.5f, 4.0f);
    nav.build(w, streets);
    expect(nav.walkable(16, 48), "walled enclosure centre is walkable");
    expect(nav.component(16, 48) != nav.component(20, 20),
           "walled enclosure has a distinct connected component");

    NavPathfinder pf;
    std::vector<Vec2> path;
    expect(!pf.findPath(nav, nav.cellToWorld(20, 20), nav.cellToWorld(16, 48), path),
           "cross-component goal rejected");
    expect(pf.findPath(nav, nav.cellToWorld(25, 32), nav.cellToWorld(39, 32), path) && !path.empty(),
           "path routes around the house box");
    for (const Vec2& wp : path) {
        int ix = 0, iz = 0;
        expect(nav.worldToCell(wp.x, wp.y, ix, iz) && nav.walkable(ix, iz) && !w.blocked(wp.x, wp.y, 0.25f),
               "waypoint is walkable and outside colliders");
    }

    // Built-chunk path: a 2 m mesh at a nonzero origin, with no generator to fall back on.
    {
        World mesh;
        mesh.cx = -3;
        mesh.cz = 7;
        constexpr int side = 33;
        auto& verts = mesh.terrain.verts;
        verts.resize(side * side);
        for (int j = 0; j < side; ++j)
            for (int i = 0; i < side; ++i) {
                Vertex& v = verts[j * side + i];
                v.px = mesh.x0() + 2 * i;
                v.pz = mesh.z0() + 2 * j;
                v.py = kSeaLevel - 0.15f;
            }
        // Heights relative to sea level, in row order (00, 10, 01, 11).
        auto quad = [&](int i, int j, float a, float b, float d, float c) {
            const int k = j * side + i;
            verts[k].py = kSeaLevel + a;
            verts[k + 1].py = kSeaLevel + b;
            verts[k + side].py = kSeaLevel + d;
            verts[k + side + 1].py = kSeaLevel + c;
        };
        quad(4, 9, -0.25f, 0.75f, -0.25f, -0.25f); // only the +x corner is above water
        quad(10, 4, 0.f, 2.7f, 0.f, 2.7f);          // x slope exactly 1.35
        quad(12, 4, 0.f, 4.f, 0.f, 0.f);            // flat on one half; centred slope (1,-1) on diagonal
        verts.back().py -= 0.004f;                  // last interior centre: 0.151 m deep
        nav.build(mesh, {}, verts.data());

        expect(nav.walkable(9, 18) && !nav.walkable(8, 19), "x/z orientation on the two triangle halves");
        expect(!nav.walkable(8, 18) && !nav.walkable(9, 19), "00--11 diagonal stays submerged (not bilinear)");
        expect(nav.walkable(20, 8), "slope exactly 1.35 accepted");
        expect(!nav.walkable(24, 8) && nav.walkable(24, 9), "centred slope across diagonal exceeds 1.35; flat half open");
        expect(nav.walkable(1, 1) && nav.walkable(61, 62) && !nav.walkable(62, 62),
               "0.15 m depth accepted; last mesh corner takes adjacent cell over threshold");
        expect(!nav.walkable(0, 1) && !nav.walkable(63, 1) && !nav.walkable(1, 0) && !nav.walkable(1, 63),
               "one blocked border cell on every mesh edge");
    }

    if (fails) return 1;
    std::printf("NAV SELFTEST PASS\n");
    return 0;
}

int rigSelftest() {
    using namespace ash;
    int fails = 0;
    auto expect = [&](bool ok, const char* what) {
        if (!ok) { std::printf("FAIL rig: %s\n", what); ++fails; }
    };

    // Humanoid and beast part names map into the 16-slot palette without collisions between limbs.
    expect(rigPartSlot("hips") == RIG_HIPS && rigPartSlot("body") == RIG_HIPS, "hips/body slot");
    expect(rigPartSlot("torso") == RIG_TORSO && rigPartSlot("soft_L") == RIG_TORSO, "torso/soft slot");
    expect(rigPartSlot("head") == RIG_HEAD && rigPartSlot("ear_L") == RIG_HEAD &&
               rigPartSlot("beak") == RIG_HEAD,
           "head/ear/beak slot");
    expect(rigPartSlot("upperarm_L") == RIG_UPPERARM_L && rigPartSlot("legFL") == RIG_UPPERARM_L &&
               rigPartSlot("wingL") == RIG_UPPERARM_L,
           "left upper limb slot");
    expect(rigPartSlot("forearm_L") == RIG_FOREARM_L && rigPartSlot("shinFL") == RIG_FOREARM_L, "left forearm/shinFL slot");
    expect(rigPartSlot("hand_L") == RIG_HAND_L && rigPartSlot("footFL") == RIG_HAND_L, "left hand/footFL slot");
    expect(rigPartSlot("thigh_R") == RIG_THIGH_R && rigPartSlot("legBR") == RIG_THIGH_R &&
               rigPartSlot("legR") == RIG_THIGH_R,
           "right hind/thigh slot");
    expect(rigPartSlot("shin_R") == RIG_SHIN_R && rigPartSlot("shinBR") == RIG_SHIN_R, "right shin slot");
    expect(rigPartSlot("foot_R") == RIG_FOOT_R && rigPartSlot("footBR") == RIG_FOOT_R, "right foot slot");
    expect(rigPartSlot("tail") == RIG_EXTRA && rigPartSlot("tail_0") == RIG_EXTRA, "extra slot");

    // Crow-like PakRig (body, head{parent body}, beak{parent head}, tail{parent body}) with distinct pivots:
    // verify that a 30 deg local rotation on RIG_EXTRA and on RIG_HEAD moves a tail vertex around the tail
    // pivot (not the beak pivot) and a beak vertex follows the head pivot.
    {
        PakRig crow;
        crow.parts = {
            {"body", -1, {0.f, 0.200f, 0.f}, -1, -1},
            {"head", 0, {0.f, 0.250f, 0.095f}, -1, -1},
            {"beak", 1, {0.f, 0.276f, 0.160f}, -1, -1},
            {"tail", 0, {0.f, 0.196f, -0.120f}, -1, -1},
        };
        Mat4 loc[RIG_SLOTS];
        for (int s = 0; s < RIG_SLOTS; ++s) loc[s] = Mat4::identity();
        const float deg30 = 30.f * PI / 180.f;
        loc[RIG_HEAD] = Mat4::rotX(deg30);
        loc[RIG_EXTRA] = Mat4::rotX(-deg30);
        Mat4 out[RIG_SLOTS];
        evalRig(crow, loc, out);

        const Vec3 tailRest{0.f, 0.189f, -0.187f};
        const Vec3 tailGot = out[rigPartSlot("tail")].point(tailRest);
        const Vec3 tailWant = (Mat4::translation(crow.parts[3].pivot) * Mat4::rotX(-deg30) *
                               Mat4::translation(-crow.parts[3].pivot))
                                  .point(tailRest);
        const Vec3 tailWrongBeak = (Mat4::translation(crow.parts[2].pivot) * Mat4::rotX(-deg30) *
                                    Mat4::translation(-crow.parts[2].pivot))
                                       .point(tailRest);
        expect( std::fabs(tailGot.x - tailWant.x) < 1e-3f &&
                   std::fabs(tailGot.y - tailWant.y) < 1e-3f &&
                   std::fabs(tailGot.z - tailWant.z) < 1e-3f,
               "crow tail vertex rotates around tail pivot");
        expect(length(tailGot - tailWrongBeak) > 0.14f,
               "crow tail vertex does not rotate around beak pivot (~0.15 m offset)");

        const Vec3 beakRest{0.f, 0.270f, 0.185f};
        const Vec3 beakGot = out[rigPartSlot("beak")].point(beakRest);
        const Vec3 beakWant = (Mat4::translation(crow.parts[1].pivot) * Mat4::rotX(deg30) *
                               Mat4::translation(-crow.parts[1].pivot))
                                  .point(beakRest);
        expect(std::fabs(beakGot.x - beakWant.x) < 1e-3f &&
                   std::fabs(beakGot.y - beakWant.y) < 1e-3f &&
                   std::fabs(beakGot.z - beakWant.z) < 1e-3f,
               "crow beak vertex follows head pivot");
    }

    // appendMesh with a PakRig writes each vertex's palette slot into Vertex::emis.
    PakMesh pm;
    pm.name = "rig_test";
    for (int i = 0; i < 4; ++i) {
        Vertex v{};
        v.px = (float)i;
        v.nz = 127;
        pm.verts.push_back(v);
    }
    pm.idx = {0, 1, 2, 1, 2, 3};
    PakRig rig;
    rig.parts = {
        {"hips", -1, {0, 0.9f, 0}, -1, -1},
        {"thigh_L", 0, {0.1f, 0.85f, 0}, -1, -1},
        {"shin_L", 1, {0.1f, 0.45f, 0}, -1, -1},
        {"foot_L", 2, {0.1f, 0.08f, 0}, -1, -1},
    };
    rig.vertexPart = {0, 1, 2, 3};
    MeshBuilder mb;
    appendMesh(mb, pm, Mat4::identity(), {1, 1, 1}, 1.f, &rig);
    expect(mb.verts.size() == 4, "appendMesh vertex count");
    expect(mb.verts[0].emis == RIG_HIPS && mb.verts[1].emis == RIG_THIGH_L &&
               mb.verts[2].emis == RIG_SHIN_L && mb.verts[3].emis == RIG_FOOT_L,
           "appendMesh encodes rig slot in Vertex::emis");

    if (fails) return 1;
    std::printf("RIG SELFTEST PASS\n");
    return 0;
}

}  // namespace

// The procedural audio selftest: each voice is rendered on its own into a scratch buffer, and we
// check it (a) makes a sound at all and (b) goes quiet again when its level drops to zero. That
// catches a voice whose envelope never fires, one that is stuck on, and one that is silent.
int audioSelftest() {
    using namespace ash;
    int fails = 0;
    auto expect = [&](bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++fails; }
    };
    const int rate = 48000;
    const int frames = rate * 24;  // the longest probe is the night bed's 20 s, plus headroom
    std::vector<float> pcm((size_t)frames * 2);
    auto rms = [&](int from, int to) {
        double s = 0;
        int n = 0;
        for (int i = from; i < to; ++i)
            for (int c = 0; c < 2; ++c) { s += (double)pcm[(size_t)i * 2 + c] * pcm[(size_t)i * 2 + c]; ++n; }
        return n ? std::sqrt(s / n) : 0.0;
    };
    // Renders `seconds` of audio with every level at zero except the ones `set` turns on.
    auto probe = [&](float secs, auto&& set) {
        Audio a;
        set(a.params);
        const int n = (int)(secs * rate);
        a.render(pcm.data(), n, rate);
        return n;
    };
    // A continuous bed must sound while its level is up, and be silent when the level is down.
    // Each bed is named by the Params field it drives.
    using BedSet = void (*)(Audio::Params&, float);
    auto bed = [&](const char* name, float secs, BedSet set) {
        const int n = probe(secs, [&](Audio::Params& p) { set(p, 1.f); });
        const double on = rms((int)(0.05f * rate), n - (int)(0.15f * rate));
        char buf[128];
        std::snprintf(buf, sizeof buf, "%s sounds (rms %.4f)", name, on);
        expect(on > 1e-4, buf);
        const int m = probe(secs, [&](Audio::Params& p) { set(p, 0.f); });
        const double off = rms(0, m);
        std::snprintf(buf, sizeof buf, "%s is silent when switched off (rms %.6f)", name, off);
        expect(off < 1e-5, buf);
    };
    // A one-shot must sound after it is triggered and decay to silence before the probe ends.
    auto oneShot = [&](const char* name, float secs, void (*set)(Audio::Params&)) {
        const int n = probe(secs, set);
        const double on = rms((int)(0.01f * rate), n - (int)(0.05f * rate));
        char buf[128];
        std::snprintf(buf, sizeof buf, "%s sounds (rms %.4f)", name, on);
        expect(on > 1e-4, buf);
        const double off = rms(n - rate / 10, n);
        std::snprintf(buf, sizeof buf, "%s decays to silence (tail rms %.5f)", name, off);
        expect(off < on * 0.35 + 1e-4, buf);
    };

    // ---- the ambient beds: each must make sound and stop when its level drops
    struct Bed { const char* name; float secs; BedSet set; };
    // The stochastic beds (birdsong, the owl's hoot, the frog chorus) only sound when their timer
    // comes round, so they get a longer probe than the beds that sound continuously.
    const Bed beds[] = {
        {"wind", 0.9f, [](Audio::Params& p, float v) { p.master.store(1.f); p.wind.store(v); }},
        {"rain", 0.9f, [](Audio::Params& p, float v) { p.master.store(1.f); p.rain.store(v); }},
        {"water", 0.9f, [](Audio::Params& p, float v) { p.master.store(1.f); p.water.store(v); }},
        {"fire", 0.9f, [](Audio::Params& p, float v) { p.master.store(1.f); p.fire.store(v); }},
        {"birds", 12.f, [](Audio::Params& p, float v) { p.master.store(1.f); p.birds.store(v); }},
        {"crickets", 0.9f, [](Audio::Params& p, float v) { p.master.store(1.f); p.crickets.store(v); }},
        {"drone", 0.9f, [](Audio::Params& p, float v) { p.master.store(1.f); p.drone.store(v); }},
        {"leaves", 0.9f, [](Audio::Params& p, float v) { p.master.store(1.f); p.leaves.store(v); }},
        {"ocean", 0.9f, [](Audio::Params& p, float v) { p.master.store(1.f); p.ocean.store(v); }},
        {"crowd", 0.9f, [](Audio::Params& p, float v) { p.master.store(1.f); p.crowd.store(v); }},
        {"night", 20.f, [](Audio::Params& p, float v) { p.master.store(1.f); p.night.store(v); }},
        {"frogs", 6.f, [](Audio::Params& p, float v) { p.master.store(1.f); p.frogs.store(v); }},
        {"under", 0.9f, [](Audio::Params& p, float v) { p.master.store(1.f); p.under.store(v); }},
    };
    for (const auto& b : beds) bed(b.name, b.secs, b.set);

    // A long rustle interval used to produce a negative envelope, amplifying one channel.
    {
        const int n = probe(8.f, [](Audio::Params& p) {
            p.master.store(1.f);
            p.space.store(0.f);
            p.leaves.store(0.55f);
        });
        double energy[2] = {}, peak = 0;
        bool finite = true;
        for (int i = 0; i < n; ++i) {
            for (int c = 0; c < 2; ++c) {
                const float sample = pcm[(size_t)i * 2 + c];
                finite = finite && std::isfinite(sample);
                energy[c] += (double)sample * sample;
                peak = std::max(peak, (double)std::fabs(sample));
            }
        }
        expect(finite, "leaves remain finite");
        expect(peak < 0.2, "leaves gusts stay bounded");
        expect(energy[0] < 9 * energy[1] && energy[1] < 9 * energy[0], "leaves are not dominated by one channel");
    }

    // ---- the one-shots: trigger one, then check it sounded and stopped
    struct Shot { const char* name; float secs; void (*set)(Audio::Params&); };
    const Shot shots[] = {
        {"step:grass", 0.6f, [](Audio::Params& p) { p.master.store(1.f); p.steps.fetch_add(1); }},
        {"step:wood", 0.6f, [](Audio::Params& p) { p.master.store(1.f); p.stepSurface.store((int)Surface::Wood); p.steps.fetch_add(1); }},
        {"step:stone", 0.6f, [](Audio::Params& p) { p.master.store(1.f); p.stepSurface.store((int)Surface::Stone); p.steps.fetch_add(1); }},
        {"step:leaves", 0.6f, [](Audio::Params& p) { p.master.store(1.f); p.stepSurface.store((int)Surface::Leaves); p.steps.fetch_add(1); }},
        {"hoof", 0.6f, [](Audio::Params& p) { p.master.store(1.f); p.hooves.fetch_add(1); }},
        {"stroke", 1.2f, [](Audio::Params& p) { p.master.store(1.f); p.strokes.fetch_add(1); }},
        {"flutter", 2.5f, [](Audio::Params& p) { p.master.store(1.f); p.flutters.fetch_add(1); }},
        {"thunder", 9.f, [](Audio::Params& p) { p.master.store(1.f); p.thunders.fetch_add(1); }},
        {"plop", 1.2f, [](Audio::Params& p) { p.master.store(1.f); p.plops.fetch_add(1); }},
        {"chime", 5.f, [](Audio::Params& p) { p.master.store(1.f); p.chimes.fetch_add(1); }},
        {"cry:hawk", 2.5f, [](Audio::Params& p) { p.master.store(1.f); p.cryKind.store(0); p.cries.fetch_add(1); }},
        {"cry:crow", 2.5f, [](Audio::Params& p) { p.master.store(1.f); p.cryKind.store(1); p.cries.fetch_add(1); }},
        {"cry:wolf", 2.5f, [](Audio::Params& p) { p.master.store(1.f); p.cryKind.store(2); p.cries.fetch_add(1); }},
        {"cry:boar", 2.5f, [](Audio::Params& p) { p.master.store(1.f); p.cryKind.store(3); p.cries.fetch_add(1); }},
        {"cry:deer", 2.5f, [](Audio::Params& p) { p.master.store(1.f); p.cryKind.store(4); p.cries.fetch_add(1); }},
        {"cry:rabbit", 2.5f, [](Audio::Params& p) { p.master.store(1.f); p.cryKind.store(5); p.cries.fetch_add(1); }},
        {"cry:horse", 2.5f, [](Audio::Params& p) { p.master.store(1.f); p.cryKind.store(6); p.cries.fetch_add(1); }},
        {"cry:owl", 2.5f, [](Audio::Params& p) { p.master.store(1.f); p.cryKind.store(7); p.cries.fetch_add(1); }},
        {"cry:frog", 2.5f, [](Audio::Params& p) { p.master.store(1.f); p.cryKind.store(8); p.cries.fetch_add(1); }},
        {"cry:bat", 2.5f, [](Audio::Params& p) { p.master.store(1.f); p.cryKind.store(9); p.cries.fetch_add(1); }},
        {"cry:howl", 4.5f, [](Audio::Params& p) { p.master.store(1.f); p.cryKind.store(10); p.cries.fetch_add(1); }},
    };
    for (const auto& s : shots) oneShot(s.name, s.secs, s.set);

    // ---- master off must mean silence (the Sound setting)
    {
        const int n = probe(0.5f, [](Audio::Params& p) {
            p.master.store(0.f);
            p.wind.store(1.f);
            p.rain.store(1.f);
            p.water.store(1.f);
        });
        expect(rms(0, n) < 1e-5, "master 0 is silent");
    }

    if (!fails) std::printf("AUDIOTEST PASS\n");
    else std::printf("AUDIOTEST FAIL %d\n", fails);
    return fails ? 1 : 0;
}

int main(int argc, char** argv) {
#if defined(__ANDROID__)
    (void)tlsAlignPad;
#endif
    if (const char* dir = std::getenv("ASH_CACHE_DIR")) ash::setCacheDirectory(dir);
    std::string out = argc > 1 ? argv[1] : ".";
    int W = argc > 3 ? std::atoi(argv[2]) : 1280;
    int H = argc > 3 ? std::atoi(argv[3]) : 600;

    // The same centre, pixel count and default zoom as opening the in-game map at spawn.
    // Fresh process per sample: the first map includes cold trail construction; the second
    // isolates redraw cost. Hash every pixel so speeding up by changing the world is visible.
    if (std::getenv("ASH_MAPBENCH")) {
        using Clock = std::chrono::steady_clock;
        const uint32_t seed = std::getenv("ASH_SEED") ? (uint32_t)std::atoll(std::getenv("ASH_SEED")) : 20251029u;
        auto t = Clock::now();
        ash::WorldGen g(seed);
        auto ms = [&] { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); };
        std::printf("seed %u: setup %.1f ms\n", seed, ms());
        auto spawn = g.spawn(nullptr);
        std::vector<uint32_t> pixels(192 * 192);
        for (int i = 0; i < 2; ++i) {
            t = Clock::now();
            g.mapImage(spawn.x, spawn.z, 8.f, 192, pixels.data());
            const double elapsed = ms();
            uint32_t digest = 2166136261u;
            for (uint32_t px : pixels) digest = (digest ^ px) * 16777619u;
            std::printf("map %s %.1f ms, hash %08x\n", i ? "redraw" : "first", elapsed, digest);
        }
        return 0;
    }

    // ASH_SELFTEST=1: the soft, cloth, nav and rig systems on synthetic data, before any GL
    if (std::getenv("ASH_SELFTEST")) {
        const int a = softSelftest();
        const int b = clothSelftest();
        const int c = navSelftest();
        const int d = rigSelftest();
        return a || b || c || d ? 1 : 0;
    }

    // ASH_WORLDTEST=1: the world generation contracts, before any GL (ASH_SEED is parsed far below,
    // after the context exists, so this reads it itself)
    if (std::getenv("ASH_WORLDTEST")) {
        const uint32_t ws = std::getenv("ASH_SEED") ? (uint32_t)std::atoll(std::getenv("ASH_SEED")) : 20251029u;
        return ash::worldSelftest(ws);
    }

    // ASH_MINDTEST=1: the mind contracts (mind/mind.h), before any GL or world work
    if (std::getenv("ASH_MINDTEST")) {
        const uint32_t ms = std::getenv("ASH_SEED") ? (uint32_t)std::atoll(std::getenv("ASH_SEED")) : 20251029u;
        const char* fail = ash::mind::mindSelftest(ms);
        if (fail) { std::printf("MINDTEST FAIL %s\n", fail); return 1; }
        std::printf("MINDTEST PASS\n");
        return 0;
    }

    // ASH_AUDIOTEST=1: the procedural audio voices, before any GL or world work
    if (std::getenv("ASH_AUDIOTEST")) return audioSelftest();

    auto getPlatformDisplay = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    // Android's vendor driver has no surfaceless platform; ASH_EGL_DEFAULT=1 uses the default display
    const bool eglDefault = std::getenv("ASH_EGL_DEFAULT") != nullptr;
    EGLDisplay dpy = (!eglDefault && getPlatformDisplay)
                         ? getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr)
                         : eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(dpy, nullptr, nullptr)) { std::fprintf(stderr, "eglInitialize failed\n"); return 1; }

    const EGLint cfgAttr[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                              EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig cfg;
    EGLint n = 0;
    eglChooseConfig(dpy, cfgAttr, &cfg, 1, &n);
    if (n == 0) { std::fprintf(stderr, "no EGL config\n"); return 1; }
    const EGLint pbAttr[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pbAttr);
    const EGLint ctxAttr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxAttr);
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) { std::fprintf(stderr, "eglMakeCurrent failed\n"); return 1; }

    typedef void(GL_APIENTRY * DebugCb)(GLenum, GLenum, GLuint, GLenum, GLsizei, const GLchar*, const void*);
    typedef void(GL_APIENTRY * PFNDebugCallback)(DebugCb, const void*);
    if (auto cb = (PFNDebugCallback)eglGetProcAddress("glDebugMessageCallbackKHR")) {
        glEnable(0x92E0 /* GL_DEBUG_OUTPUT_KHR */);
        glEnable(0x8242 /* GL_DEBUG_OUTPUT_SYNCHRONOUS_KHR */);
        cb(onGlDebug, nullptr);
    }

    ash::Engine engine;
    engine.setQuality(argc > 4 ? std::atoi(argv[4]) : ash::QUALITY_BALANCED);
    // ASH_RENDER_SHORT=<px> draws the scene smaller and upscales it (ASH_UPSCALER: 0 bilinear, 1 SGSR);
    // ASH_DYN_FPS=<fps> turns dynamic resolution on (ASH_DYN_MIN: its floor, percent); ASH_ANISO=<n>
    // overrides the preset's anisotropic filtering (1: llvmpipe's aniso filter samples mip 0 as black for
    // meshes whose UVs are a single texel, i.e. every vertex-coloured prop, weapon and animal)
    if (std::getenv("ASH_RENDER_SHORT") || std::getenv("ASH_DYN_FPS") || std::getenv("ASH_FXAA") ||
        std::getenv("ASH_ANISO")) {
        ash::Quality q = ash::Engine::qualityFor(argc > 4 ? std::atoi(argv[4]) : ash::QUALITY_BALANCED);
        auto env = [](const char* n, int d) { const char* v = std::getenv(n); return v ? std::atoi(v) : d; };
        q.renderShort = env("ASH_RENDER_SHORT", 0);
        q.upscaler = env("ASH_UPSCALER", 1);
        q.dynFps = env("ASH_DYN_FPS", 0);
        q.dynMin = env("ASH_DYN_MIN", 65) / 100.f;
        q.fxaa = env("ASH_FXAA", 1) != 0;
        q.anisotropy = (float)env("ASH_ANISO", (int)q.anisotropy);
        engine.setGraphics(q);
    }
    const char* dbgFlags = std::getenv("ASH_DEBUG_FLAGS");
    const int originalFlags = dbgFlags ? std::atoi(dbgFlags) : 0;
    engine.setDebugFlags(originalFlags);
    if (const char* wx = std::getenv("ASH_WEATHER")) engine.setWeather(std::atoi(wx));  // 1 clear, 2 rain/snow
    if (const char* mood = std::getenv("ASH_MOOD")) engine.setMood("*", std::atoi(mood));  // tails: 0..3, see tail.h
    ash::AssetSource::setDirectory(std::getenv("ASH_ASSETS") ? std::getenv("ASH_ASSETS") : "app/src/main/assets");
    auto t0 = std::chrono::steady_clock::now();
    if (!engine.onSurfaceCreated()) { std::fprintf(stderr, "engine init failed\n"); return 1; }
    // Default to the screenshot target; use ASH_SAMPLES=0 for the app's FXAA-only preset.
    const int samples = std::getenv("ASH_SAMPLES") ? std::atoi(std::getenv("ASH_SAMPLES")) : 4;
    GLuint msaaFbo, resolveFbo, rb[3];
    glGenRenderbuffers(3, rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, W, H);
    glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, W, H);
    glBindRenderbuffer(GL_RENDERBUFFER, rb[2]);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
    glGenFramebuffers(1, &msaaFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, msaaFbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[0]);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
    glGenFramebuffers(1, &resolveFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, resolveFbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[2]);
    engine.setRenderTarget(msaaFbo);
    std::printf("init %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    engine.onSurfaceChanged(W, H);

    const uint32_t seed = std::getenv("ASH_SEED") ? (uint32_t)std::atoll(std::getenv("ASH_SEED")) : 20251029u;
    const bool restoreTest = std::getenv("ASH_RESTORETEST") != nullptr;
    const bool streamTest = restoreTest || std::getenv("ASH_STREAMTEST") != nullptr;
    engine.setSynchronous(!streamTest);
    if (streamTest) engine.startSeed(seed);  // same entry point and readiness gate as Activity startup
    else engine.setSeed(seed);
    if (streamTest) {
        using Clock = std::chrono::steady_clock;
        const int timeout = std::getenv("ASH_STREAM_TIMEOUT") ? std::max(1, std::atoi(std::getenv("ASH_STREAM_TIMEOUT"))) : 25;
        auto waitForGround = [&](const char* stage) {
            auto begin = Clock::now();
            while (!(engine.stateFlags() & ash::STATE_READY)) {
                if (Clock::now() - begin > std::chrono::seconds(timeout)) {
                    std::fprintf(stderr, "%s: timed out waiting on ground\n", stage);
                    return false;
                }
                engine.onDrawFrame();
                if (!(engine.stateFlags() & ash::STATE_READY)) std::this_thread::sleep_for(std::chrono::milliseconds(4));
            }
            std::printf("%s: playable after %.0f ms\n%s\n", stage,
                        std::chrono::duration<double, std::milli>(Clock::now() - begin).count(), engine.info().c_str());
            return true;
        };
        if (restoreTest) {
            // A restored Activity supplies its clock and position after requesting the seed,
            // but before the async builder necessarily publishes the world. Recreating it may
            // request that same seed a second time. Neither request may overwrite the save.
            constexpr float x = -8056.481f, z = -3331.590f, yaw = -1.3122f, hour = 17.5f;
            engine.setWorldTime(hour);
            engine.restorePose(x, z, yaw);
            engine.startSeed(seed);
            if (!waitForGround("restored world")) return 1;
            glFinish();
            float p[3]; engine.pose(p);
            if (engine.seed() != seed || std::hypot(p[0]-x, p[1]-z) > .05f ||
                std::fabs(p[2]-yaw) > .01f || std::fabs(engine.worldTime()-hour) > .01f) {
                std::fprintf(stderr, "restore failed: seed %u at %.3f %.3f yaw %.3f clock %.4f\n", engine.seed(), p[0], p[1], p[2], engine.worldTime());
                return 1;
            }
            const uint32_t nextSeed = seed == 98765u ? 1234u : 98765u;
            engine.setSeed(nextSeed);
            if (engine.seed() != nextSeed || (engine.stateFlags() & ash::STATE_READY) || engine.worldTime() != 8.f) return 1;
            std::puts("ASH_RESTORETEST passed");
            return 0;
        }
        if (!waitForGround("spawn")) return 1;
        glFinish();
        std::printf("surface to first completed playable frame: %.0f ms\n",
                    std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        float spawnPose[3], arrived[3];
        engine.pose(spawnPose);
        // Travel across chunk corners while the original ring is still streaming. Hold input
        // to exercise the same loading/movement gates as the in-game render loop.
        const float x = (std::floor(spawnPose[0] / ash::kChunk) + 12.f) * ash::kChunk - 0.25f;
        const float z = (std::floor(spawnPose[1] / ash::kChunk) - 12.f) * ash::kChunk + 0.25f;
        engine.setMove(0, 1);
        engine.restorePose(x, z, 0.f);
        if (engine.stateFlags() & ash::STATE_READY) {
            std::fprintf(stderr, "travel didn't clear readiness\n");
            return 1;
        }
        if (!waitForGround("fast travel")) return 1;
        engine.pose(arrived);
        if (!(std::hypot(arrived[0] - x, arrived[1] - z) < 4.f)) {
            std::fprintf(stderr, "ready at the wrong travel destination\n");
            return 1;
        }
        std::puts("ASH_STREAMTEST passed");
        return 0;
    }
    ash::WorldGen gen(seed);  // the same world, for finding places to point the camera at
    float yaw0 = 0;
    const ash::Vec3 spawn = gen.spawn(&yaw0);
    std::printf("seed %u: spawn at %.0f, %.0f (%s)\n", seed, spawn.x, spawn.z, gen.spawnVillage().name.c_str());

    // the packs load on a worker thread; pump frames until the renderer is live and the ground exists
    for (int i = 0; i < 400 && !(engine.stateFlags() & ash::STATE_READY); ++i) {
        engine.onDrawFrame();
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    // ASH_TIME=<hours 0..24>: set the world clock so the day/night arc can be shot at a fixed hour
    if (const char* t = std::getenv("ASH_TIME")) engine.setWorldTime((float)std::atof(t));

    std::vector<Shot> shots = {
        {"spawn", 0, 0, 0, -0.02f, 0.4f},
        {"village", 0, -16, 0.3f, -0.05f, 0.4f},
        {"fire", -2.f, -20.5f, 0.9f, -0.2f, 0.4f},
        {"@plains", 0, 0, 0, 0.02f, 0.4f},
        {"@forest", 0, 0, 0.6f, 0.02f, 0.4f},
        {"@desert", 0, 0, 1.2f, 0.02f, 0.4f},
        {"@mountains", 0, 0, 2.f, 0.1f, 0.4f},
        {"@snowy_mountains", 0, 0, 0.4f, 0.1f, 0.4f},
        {"@redwood", 0, 0, 0.4f, 0.1f, 0.4f},
        {"@wastes", 0, 0, 0.4f, 0.02f, 0.4f},
        {"@beach", 0, 0, 0.4f, 0.0f, 0.4f},
        {"@city", 0, 75, 0, 0.05f, 0.4f},
        {"@outpost", 0, 30, 0, 0.1f, 0.4f},
    };
    if (const char* list = std::getenv("ASH_SHOTS")) {
        shots.clear();
        std::string all = list;
        size_t start = 0;
        while (start < all.size()) {
            size_t end = all.find(';', start);
            std::string item = all.substr(start, end == std::string::npos ? std::string::npos : end - start);
            start = end == std::string::npos ? all.size() : end + 1;
            char name[64];
            float x, z, yaw, pitch, sec = 0.4f;
            if (std::sscanf(item.c_str(), "%63[^:]:%f:%f:%f:%f:%f", name, &x, &z, &yaw, &pitch, &sec) >= 5)
                shots.push_back({name, x, z, yaw, pitch, sec});
        }
    }
    const char* only = argc > 5 ? argv[5] : nullptr;
    auto findPlace = [&](const std::string& what, float& ox, float& oz) {
        // a structure kind?
        for (int k = 1; k <= 7; ++k)
            if (what == ash::structureKindName((ash::StructureKind)k)) {
                for (float r = 200; r < 6000; r += 400) {
                    std::vector<ash::Structure> list;
                    gen.structuresNear(spawn.x, spawn.z, r, list);
                    float best = 1e18f;
                    for (const auto& s : list)
                        if ((int)s.kind == k && !s.spawn) {
                            float d = std::hypot(s.x - spawn.x, s.z - spawn.z);
                            if (d < best) { best = d; ox = s.x; oz = s.z; }
                        }
                    if (best < 1e17f) return true;
                }
                return false;
            }
        // a biome: the nearest spot well inside it, on dry land
        int b = ash::biomeIndex(what);
        if (b < 0) return false;
        for (float r = 0; r < 8000; r += 48)
            for (int i = 0; i < 24; ++i) {
                float a = i * 0.2618f + r * 0.01f;
                float x = spawn.x + std::cos(a) * r, z = spawn.z + std::sin(a) * r;
                ash::Ground g = gen.ground(x, z);
                if (g.mix.top() == b && g.mix.w[0] > 0.9f && g.h > (b == ash::biomeIndex("beach") ? 0.3f : 1.5f)) {
                    ox = x;
                    oz = z;
                    return true;
                }
            }
        return false;
    };
    // ASH_WALK=<seconds>: stream asynchronously (like the phone) while sprinting north from the spawn,
    // checking the worker thread, LOD swaps and unloading; prints chunk stats as it goes
    if (const char* walk = std::getenv("ASH_WALK")) {
        engine.setSynchronous(false);
        const float secs = (float)std::atof(walk);
        engine.teleport(spawn.x, spawn.z + 40);
        engine.face(0, 0);
        engine.setMove(0, 1);
        engine.setSprint(true);
        auto w0 = std::chrono::steady_clock::now();
        int frames = 0, notReady = 0;
        for (float t = 0; t < secs; t += 1.f / 30.f, ++frames) {
            engine.simulate(1, 1.f / 30.f);
            if (!(engine.stateFlags() & ash::STATE_READY)) notReady++;
            if (frames % 150 == 0) {
                float p[3];
                engine.pose(p);
                engine.renderNow();
                glFinish();
                std::printf("t=%5.1fs at %7.0f %7.0f  %-30s %s\n", t, p[0], p[1], engine.placeInfo().c_str(),
                            engine.frameStats().c_str());
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        engine.renderNow();
        glFinish();
        float p[3];
        engine.pose(p);
        std::printf("walked %d frames in %.1f s wall, %d frames waiting on ground; ended at %.0f %.0f\n%s\n", frames,
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - w0).count(), notReady, p[0], p[1],
                    engine.info().c_str());
        eglTerminate(dpy);
        return 0;
    }
    if (const char* npcEnv = std::getenv("ASH_NPC")) {
        const float secs = std::max(1.f, (float)std::atof(npcEnv));
        const int totalFrames = (int)std::lround(secs * 60.f);
        // Use the standard village street viewpoint so the screenshots look down the main road.
        const float camX = spawn.x, camZ = spawn.z - 16.f;
        const float camYaw = 0.3f, camPitch = -0.05f;
        int fails = 0;
        auto expect = [&](bool ok, const char* what) {
            if (!ok) { std::printf("NPC FAIL: %s\n", what); ++fails; }
        };

        auto snap = [&](const std::string& tag) {
            engine.renderNow();
            glBindFramebuffer(GL_READ_FRAMEBUFFER, msaaFbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolveFbo);
            glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, resolveFbo);
            glFinish();
            writePpm(out + "/" + tag + ".ppm", W, H);
        };

        engine.setSeed(seed + 1);
        engine.setSeed(seed);
        engine.teleport(camX, camZ);
        engine.face(camYaw, camPitch);
        engine.simulate(1, 1.f / 60.f);
        snap("npc_0s");

        for (int f = 1; f < totalFrames; ++f) {
            engine.simulate(1, 1.f / 60.f);
            if (f == 600) snap("npc_10s");
        }
        snap("npc_end");
        const std::string rep1 = engine.npcReport();
        std::printf("NPC report (%0.f s): %s\n%s\n", secs, rep1.c_str(), engine.frameStats().c_str());

        // Parse report: "<key>|<tier>|<x>|<z>|<yaw>|<speed>|<moved>|<valid>|<comp>"
        int fgCount = 0, movedCount = 0, invalidFg = 0;
        float talkNpcX = spawn.x, talkNpcZ = spawn.z;
        std::string talkKey;
        size_t at = 0;
        while (at < rep1.size()) {
            size_t end = rep1.find(';', at);
            std::string item = rep1.substr(at, end == std::string::npos ? std::string::npos : end - at);
            at = end == std::string::npos ? rep1.size() : end + 1;
            char key[96], tier[16];
            float x = 0, z = 0, yaw = 0, spd = 0, moved = 0;
            int valid = 0, comp = 0;
            if (std::sscanf(item.c_str(), "%95[^|]|%15[^|]|%f|%f|%f|%f|%f|%d|%d",
                            key, tier, &x, &z, &yaw, &spd, &moved, &valid, &comp) != 9)
                continue;
            if (std::string(tier) == "fg") {
                if (talkKey.empty()) {
                    talkKey = key;
                    talkNpcX = x;
                    talkNpcZ = z;
                }
                ++fgCount;
                if (moved > 1.0f) ++movedCount;
                if (!valid || !std::isfinite(yaw)) ++invalidFg;
            }
        }
        expect(fgCount > 0, "at least one foreground NPC in the village");
        expect(movedCount > 0, "at least one foreground NPC moved > 1 m");
        expect(invalidFg == 0, "no foreground NPC in a collider, water, or unwalkable cell");

        // Streaming reconciliation: teleport 500 m away (unloads village chunks, ticks in background),
        // then teleport back and verify everyone reconciles to a valid walkable position.
        engine.teleport(camX + 500.f, camZ + 500.f);
        for (int f = 0; f < 180; ++f) engine.simulate(1, 1.f / 60.f);
        engine.teleport(camX, camZ);
        engine.simulate(2, 1.f / 60.f);
        const std::string repStream = engine.npcReport();
        int invalidAfterStream = 0;
        at = 0;
        while (at < repStream.size()) {
            size_t end = repStream.find(';', at);
            std::string item = repStream.substr(at, end == std::string::npos ? std::string::npos : end - at);
            at = end == std::string::npos ? repStream.size() : end + 1;
            char key[96], tier[16];
            float x = 0, z = 0, yaw = 0, spd = 0, moved = 0;
            int valid = 0, comp = 0;
            if (std::sscanf(item.c_str(), "%95[^|]|%15[^|]|%f|%f|%f|%f|%f|%d|%d",
                            key, tier, &x, &z, &yaw, &spd, &moved, &valid, &comp) == 9 &&
                std::string(tier) == "fg") {
                if (talkKey == key) {
                    talkNpcX = x;
                    talkNpcZ = z;
                }
                if (!valid) ++invalidAfterStream;
            }
        }
        expect(invalidAfterStream == 0, "streaming unload/reload reconciles all foreground NPCs cleanly");

        // Dialogue interaction regression: stand beside a villager, open dialogue, verify
        // they freeze in place while talking and talkTarget resolves.
        engine.teleport(talkNpcX + 1.2f, talkNpcZ + 1.2f);
        engine.simulate(2, 1.f / 60.f);
        expect(!engine.talkTarget().empty(), "talkTarget resolves when standing near a villager");
        engine.setDialogueOpen(true);
        engine.simulate(2, 1.f / 60.f);
        auto posOf = [&](const std::string& wantKey) -> std::string {
            const std::string all = engine.peopleNear(8.f);
            const size_t p = all.find(wantKey + "|");
            if (p == std::string::npos) return "";
            const size_t e = all.find(';', p);
            return all.substr(p, e == std::string::npos ? std::string::npos : e - p);
        };
        const std::string activeTalker = engine.talkTarget().substr(0, engine.talkTarget().find('|'));
        const std::string beforeTalk = posOf(activeTalker);
        for (int f = 0; f < 60; ++f) engine.simulate(1, 1.f / 60.f);
        const std::string duringTalk = posOf(activeTalker);
        engine.setDialogueOpen(false);
        expect(!beforeTalk.empty() && beforeTalk == duringTalk, "active speaker freezes while dialogue is open");

        // Determinism check: reset the seed and run the exact same simulation from scratch.
        engine.setSeed(seed + 1);
        engine.setSeed(seed);
        engine.teleport(camX, camZ);
        engine.face(camYaw, camPitch);
        for (int f = 0; f < totalFrames; ++f) engine.simulate(1, 1.f / 60.f);
        const std::string rep2 = engine.npcReport();
        expect(rep1 == rep2, "two runs from the same seed produce identical final NPC states");

        eglTerminate(dpy);
        if (fails) return 1;
        std::printf("NPC PASS (%d foreground, %d moved > 1 m)\n", fgCount, movedCount);
        return 0;
    }
    if (const char* beastEnv = std::getenv("ASH_BEAST")) {
        const float secs = std::max(5.f, (float)std::atof(beastEnv));
        const int totalFrames = (int)std::lround(secs * 60.f);
        int fails = 0;
        auto expect = [&](bool ok, const char* what) {
            if (!ok) { std::printf("BEAST FAIL: %s\n", what); ++fails; }
        };

        // Find a wilderness spot outside the spawn village with predators and prey nearby.
        float wildX = spawn.x + 120.f, wildZ = spawn.z + 120.f;
        int bestBeasts = 0;
        for (int i = 0; i < 16; ++i) {
            float a = i * (2.f * 3.14159265f / 16.f);
            float tx = spawn.x + std::cos(a) * 160.f, tz = spawn.z + std::sin(a) * 160.f;
            if (gen.waterDepth(tx, tz) > 0.1f) continue;
            engine.teleport(tx, tz);
            engine.simulate(2, 1.f / 60.f);
            std::string rep = engine.beastReport();
            int cnt = rep.empty() ? 0 : 1;
            for (char ch : rep) if (ch == ';') ++cnt;
            bool hasPred = rep.find("|wolf|") != std::string::npos || rep.find("|boar|") != std::string::npos;
            if (hasPred && cnt > bestBeasts) {
                bestBeasts = cnt;
                wildX = tx;
                wildZ = tz;
            }
        }

        engine.setSeed(seed + 1);
        engine.setSeed(seed);
        engine.teleport(wildX, wildZ);
        engine.simulate(1, 1.f / 60.f);
        std::string rep0 = engine.beastReport();
        std::printf("BEAST initial at (%.0f, %.0f): %s\n", wildX, wildZ, rep0.c_str());

        bool sawHunt = false, sawFlee = false, sawAlertOrThreat = false, sawFeedOrDead = false;
        float herbX = 0, herbZ = 0, wolfX = 0, wolfZ = 0;
        std::string herbKey, wolfKey;

        auto scanReport = [&](const std::string& rep) {
            size_t at = 0;
            while (at < rep.size()) {
                size_t end = rep.find(';', at);
                std::string item = rep.substr(at, end == std::string::npos ? std::string::npos : end - at);
                at = end == std::string::npos ? rep.size() : end + 1;
                char key[96], mesh[32], st[32];
                float x = 0, z = 0, yaw = 0, spd = 0, hng = 0, stm = 0;
                if (std::sscanf(item.c_str(), "%95[^|]|%31[^|]|%31[^|]|%f|%f|%f|%f|%f|%f",
                                key, mesh, st, &x, &z, &yaw, &spd, &hng, &stm) != 9)
                    continue;
                std::string s(st), m(mesh);
                if (s == "stalk" || s == "chase") sawHunt = true;
                if (s == "flee") sawFlee = true;
                if (s == "alert" || s == "threaten") sawAlertOrThreat = true;
                if (s == "feed" || s == "dead") sawFeedOrDead = true;
                if ((m == "deer" || m == "rabbit") && herbKey.empty()) {
                    herbKey = key; herbX = x; herbZ = z;
                }
                if ((m == "wolf" || m == "boar") && wolfKey.empty()) {
                    wolfKey = key; wolfX = x; wolfZ = z;
                }
            }
        };

        for (int f = 0; f < totalFrames; ++f) {
            engine.simulate(1, 1.f / 60.f);
            if (f % 15 == 0) scanReport(engine.beastReport());
        }
        std::string repSim = engine.beastReport();
        scanReport(repSim);

        // Test player herbivore fear (approaching a deer/rabbit triggers alert/flee)
        if (!herbKey.empty()) {
            engine.teleport(herbX + 5.f, herbZ);
            engine.setMove(0, 1);
            engine.setSprint(true);
            for (int f = 0; f < 60; ++f) {
                engine.simulate(1, 1.f / 60.f);
                scanReport(engine.beastReport());
            }
            engine.setMove(0, 0);
            engine.setSprint(false);
        }

        // Test carnivore/omnivore defense (standing within 6 m of a wolf/boar triggers threaten)
        if (!wolfKey.empty()) {
            engine.teleport(wolfX + 5.5f, wolfZ);
            for (int f = 0; f < 60; ++f) {
                engine.simulate(1, 1.f / 60.f);
                scanReport(engine.beastReport());
            }
        }

        expect(!repSim.empty(), "wildlife agents populated in wilderness chunks");
        expect(sawHunt, "predators stalk or chase prey");
        expect(sawFeedOrDead, "predators catch prey and feed on carcass");
        expect(sawFlee, "herbivores flee from predators or player");
        expect(sawAlertOrThreat, "beasts enter alert or carnivore threaten state");

        // Determinism check: reset the seed and run the exact same wilderness simulation from scratch.
        engine.setSeed(seed + 1);
        engine.setSeed(seed);
        engine.teleport(wildX, wildZ);
        engine.simulate(1, 1.f / 60.f);
        for (int f = 0; f < totalFrames; ++f) engine.simulate(1, 1.f / 60.f);
        const std::string repDet = engine.beastReport();
        expect(repSim == repDet, "two runs from the same seed produce identical beast food-chain states");

        std::printf("BEAST PASS (hunt=%d flee=%d alert/threat=%d feed/dead=%d)\n%s\n",
                    sawHunt, sawFlee, sawAlertOrThreat, sawFeedOrDead, repSim.c_str());
        eglTerminate(dpy);
        return fails ? 1 : 0;
    }
    if (const char* tail = std::getenv("ASH_TAIL")) {
        char mesh[64] = {};
        int frames = 6;
        float gap = 0.25f, dist = 2.2f, side = 0.9f, pitch = -0.22f;
        std::sscanf(tail, "%63[^:]:%d:%f:%f:%f:%f", mesh, &frames, &gap, &dist, &side, &pitch);
        // the catfolk aren't in the towns' cast: dress the townsfolk in this mesh (chunks rebuilt below)
        ash::World::setCastOverride(mesh);
        engine.setSeed(seed + 1);
        engine.setSeed(seed);
        // villages and cities near the spawn, nearest first
        std::vector<ash::Structure> list;
        gen.structuresNear(spawn.x, spawn.z, 2500, list);
        std::vector<std::pair<float, ash::Vec3>> towns = {{0.f, {spawn.x, 0, spawn.z}}};
        for (const auto& s : list)
            if (s.kind == ash::StructureKind::VILLAGE || s.kind == ash::StructureKind::CITY)
                towns.push_back({std::hypot(s.x - spawn.x, s.z - spawn.z), {s.x, 0, s.z}});
        std::sort(towns.begin(), towns.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        bool found = false;
        std::string seen;
        for (const auto& t : towns) {
            engine.teleport(t.second.x, t.second.z);
            engine.simulate(2, 1.f / 60.f);
            std::string all = engine.peopleNear(120);
            seen += all + ";";
            size_t at = 0;
            while (at < all.size() && !found) {
                size_t end = all.find(';', at);
                std::string item = all.substr(at, end == std::string::npos ? std::string::npos : end - at);
                at = end == std::string::npos ? all.size() : end + 1;
                char key[96], m[64];
                float px, pz, pyaw;
                if (std::sscanf(item.c_str(), "%95[^|]|%63[^|]|%f|%f|%f", key, m, &px, &pz, &pyaw) != 5 || std::string(m) != mesh) continue;
                found = true;
                // behind them and off to one side (they face +z turned by yaw)
                float a = pyaw + ash::PI + side;
                float cx = px + std::sin(a) * dist, cz = pz + std::cos(a) * dist;
                float dx = px - cx, dz = pz - cz;
                std::printf("%s (%s) at %.1f %.1f, filming from %.1f %.1f\n", key, m, px, pz, cx, cz);
                engine.teleport(cx, cz);
                engine.face(std::atan2(-dx, -dz), pitch);
                // a frame drawn for every simulated one, as on the phone (the tails step when drawn)
                auto run = [&](int n) { for (int k = 0; k < n; ++k) engine.simulate(1, 1.f / 60.f), engine.renderNow(); };
                run(90);  // settle
                float tipMin = 1e9f, tipMax = -1e9f, swMin = 1e9f, swMax = -1e9f;
                for (int i = 0; i < frames; ++i) {
                    run(std::max(1, (int)std::lround(gap * 60)));
                    // the tip's distance from its rest pose, and its excursion sideways of the rest
                    // curve: the second is the wag and the sweep, without the droop the first is
                    // mostly made of (a dead tail reads ~0 swing at every shot)
                    const float tip = engine.tailOffset(key);
                    const float sw = engine.tailSwing(key);
                    if (tip >= 0.f) tipMin = std::min(tipMin, tip), tipMax = std::max(tipMax, tip);
                    if (sw >= 0.f) swMin = std::min(swMin, sw), swMax = std::max(swMax, sw);
                    std::printf("tail %2d (t=%5.2f s): tip from rest %.4f m, sideways %.4f m\n", i,
                                (i + 1) * gap, tip, sw);
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, msaaFbo);
                    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolveFbo);
                    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, resolveFbo);
                    glFinish();
                    writePpm(out + "/tail_" + std::to_string(i) + ".ppm", W, H);
                }
                std::printf("%s: tip travel %.4f .. %.4f m, sideways %.4f .. %.4f m over %d shots\n", key,
                            tipMin, tipMax, swMin, swMax, frames);
                std::printf("%s\n", engine.frameStats().c_str());
            }
            if (found) break;
        }
        if (!found) std::printf("nobody wearing %s near the spawn; there are: %s\n", mesh, seen.c_str());
        eglTerminate(dpy);
        return found ? 0 : 1;
    }
    // ASH_CLOTH=<mesh>[:frames[:seconds apart[:distance[:side angle[:pitch]]]]]: the garment film -
    // finds a walking person in that mesh and films their clothes from behind and to the side,
    // printing each shot's garment offset (cloth.h maxOff: how far the most displaced particle sits
    // from where the body carries its rest). The straight walk is the point: with the anchors riding
    // the walk pose and the stride's capsules kicking the hem, the offset should oscillate visibly
    // shot to shot (the old body-only anchors read ~0 while walking); ASH_DEBUG_FLAGS=DBG_NO_CLOTH
    // films the static garment for an A/B. cloth_<n>.ppm.
    if (const char* clothEnv = std::getenv("ASH_CLOTH")) {
        char mesh[64] = {};
        int frames = 10;
        float gap = 0.12f, dist = 2.6f, side = 1.0f, pitch = -0.2f;
        std::sscanf(clothEnv, "%63[^:]:%d:%f:%f:%f:%f", mesh, &frames, &gap, &dist, &side, &pitch);
        ash::World::setCastOverride(mesh);
        engine.setSeed(seed + 1);
        engine.setSeed(seed);
        std::vector<ash::Structure> list;
        gen.structuresNear(spawn.x, spawn.z, 2500, list);
        std::vector<std::pair<float, ash::Vec3>> towns = {{0.f, {spawn.x, 0, spawn.z}}};
        for (const auto& s : list)
            if (s.kind == ash::StructureKind::VILLAGE || s.kind == ash::StructureKind::CITY)
                towns.push_back({std::hypot(s.x - spawn.x, s.z - spawn.z), {s.x, 0, s.z}});
        std::sort(towns.begin(), towns.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        bool found = false;
        std::string seen;
        for (const auto& t : towns) {
            engine.teleport(t.second.x, t.second.z);
            engine.simulate(2, 1.f / 60.f);
            std::string all = engine.peopleNear(120);
            seen += all + ";";
            size_t at = 0;
            while (at < all.size() && !found) {
                size_t end = all.find(';', at);
                std::string item = all.substr(at, end == std::string::npos ? std::string::npos : end - at);
                at = end == std::string::npos ? all.size() : end + 1;
                char key[96], m[64];
                float px, pz, pyaw;
                if (std::sscanf(item.c_str(), "%95[^|]|%63[^|]|%f|%f|%f", key, m, &px, &pz, &pyaw) != 5 || std::string(m) != mesh) continue;
                // only a walker shows the stride: stand near them a moment and see if they go anywhere
                float qx = px, qz = pz;
                {
                    engine.teleport(px + 3.f, pz + 3.f);
                    engine.face(std::atan2(-3.f, -3.f), pitch);
                    for (int k = 0; k < 60; ++k) engine.simulate(1, 1.f / 60.f);  // a second
                    const std::string again = engine.peopleNear(30);
                    size_t at2 = 0;
                    while (at2 < again.size()) {
                        size_t e2 = again.find(';', at2);
                        std::string it2 = again.substr(at2, e2 == std::string::npos ? std::string::npos : e2 - at2);
                        at2 = e2 == std::string::npos ? again.size() : e2 + 1;
                        char k2[96], m2[64];
                        float ax, az, ayaw;
                        if (std::sscanf(it2.c_str(), "%95[^|]|%63[^|]|%f|%f|%f", k2, m2, &ax, &az, &ayaw) == 5 &&
                            std::string(k2) == key) {
                            qx = ax, qz = az, pyaw = ayaw;
                            break;
                        }
                    }
                }
                if (std::hypot(qx - px, qz - pz) < 0.5f) continue;  // standing still: not the story
                found = true;
                px = qx, pz = qz;
                // behind them and off to one side, aimed a little low: the hem is the story
                const float a = pyaw + ash::PI + side;
                float cx = px + std::sin(a) * dist, cz = pz + std::cos(a) * dist;
                float dx = px - cx, dz = pz - cz;
                std::printf("%s (%s) at %.1f %.1f, filming from %.1f %.1f\n", key, m, px, pz, cx, cz);
                engine.teleport(cx, cz);
                engine.face(std::atan2(-dx, -dz), pitch);
                auto run = [&](int n) { for (int k = 0; k < n; ++k) engine.simulate(1, 1.f / 60.f), engine.renderNow(); };
                run(90);  // settle
                float offMin = 1e9f, offMax = -1e9f;
                for (int i = 0; i < frames; ++i) {
                    run(std::max(1, (int)std::lround(gap * 60)));
                    const float off = engine.clothOffset(key);
                    // where they are now (a film of someone who stopped walking is not the story)
                    float nx = px, nz = pz;
                    {
                        const std::string again = engine.peopleNear(60);
                        size_t at2 = 0;
                        while (at2 < again.size()) {
                            size_t e2 = again.find(';', at2);
                            std::string it2 = again.substr(at2, e2 == std::string::npos ? std::string::npos : e2 - at2);
                            at2 = e2 == std::string::npos ? again.size() : e2 + 1;
                            char k2[96], m2[64];
                            float ax, az, ayaw;
                            if (std::sscanf(it2.c_str(), "%95[^|]|%63[^|]|%f|%f|%f", k2, m2, &ax, &az, &ayaw) == 5 &&
                                std::string(k2) == key) {
                                nx = ax, nz = az;
                                break;
                            }
                        }
                    }
                    if (off >= 0.f) offMin = std::min(offMin, off), offMax = std::max(offMax, off);
                    std::printf("cloth %2d (t=%5.2f s): garment offset %.4f m at %.1f %.1f\n", i, (i + 1) * gap, off, nx, nz);
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, msaaFbo);
                    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolveFbo);
                    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, resolveFbo);
                    glFinish();
                    writePpm(out + "/cloth_" + std::to_string(i) + ".ppm", W, H);
                }
                std::printf("%s: garment offset %.4f .. %.4f m over %d shots\n", key, offMin, offMax, frames);
                std::printf("%s\n", engine.frameStats().c_str());
            }
            if (found) break;
        }
        if (!found) std::printf("nobody wearing %s near the spawn; there are: %s\n", mesh, seen.c_str());
        eglTerminate(dpy);
        return found ? 0 : 1;
    }
    if (const char* softEnv = std::getenv("ASH_SOFT")) {
        char mesh[64] = {};
        int frames = 40;
        float gap = 0.075f, dist = 2.5f, side = 0.5236f;  // 30 degrees off her front-side: speaking
        // to her from there swings her body through its turn-towards-you arc (the excursion that shows)
        std::sscanf(softEnv, "%63[^:]:%d:%f:%f:%f", mesh, &frames, &gap, &dist, &side);
        const bool seam = std::getenv("ASH_SOFT_SEAM") != nullptr;
        const int cadence = std::max(1, (int)std::lround(gap * 60));  // simulated frames between shots
        // the towns' cast dressed in this mesh, exactly like the tail block (the chunks are rebuilt below)
        ash::World::setCastOverride(mesh);
        engine.setSeed(seed + 1);
        engine.setSeed(seed);
        std::vector<ash::Structure> list;
        gen.structuresNear(spawn.x, spawn.z, 2500, list);
        std::vector<std::pair<float, ash::Vec3>> towns = {{0.f, {spawn.x, 0, spawn.z}}};
        for (const auto& s : list)
            if (s.kind == ash::StructureKind::VILLAGE || s.kind == ash::StructureKind::CITY)
                towns.push_back({std::hypot(s.x - spawn.x, s.z - spawn.z), {s.x, 0, s.z}});
        std::sort(towns.begin(), towns.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        struct Cand { std::string key; float x, z, yaw; };
        std::vector<Cand> cands;
        std::string seen;
        for (const auto& t : towns) {
            engine.teleport(t.second.x, t.second.z);
            engine.simulate(2, 1.f / 60.f);
            std::string all = engine.peopleNear(120);
            seen += all + ";";
            size_t at = 0;
            while (at < all.size()) {
                size_t end = all.find(';', at);
                std::string item = all.substr(at, end == std::string::npos ? std::string::npos : end - at);
                at = end == std::string::npos ? all.size() : end + 1;
                char key[96], m[64];
                float px, pz, pyaw;
                if (std::sscanf(item.c_str(), "%95[^|]|%63[^|]|%f|%f|%f", key, m, &px, &pz, &pyaw) != 5 ||
                    std::string(m) != mesh)
                    continue;
                cands.push_back({key, px, pz, pyaw});
            }
            if (!cands.empty()) break;
        }
        if (cands.empty()) {
            std::printf("nobody wearing %s near the spawn; there are: %s\n", mesh, seen.c_str());
            eglTerminate(dpy);
            return 1;
        }
        // the film takes the one whose spot is clear of neighbours - the dialogue must reach her
        // (the nearest person within 3.2 m), or the turn that excites the chest goes to someone
        // else; the seam pair wants someone standing still (street walkers keep patrolling at 12 m)
        Cand pick = cands[0];
        if (seam) {
            // a patrol can start a beat after the pick (the first check at 90 frames kept seating
            // a walker: her chest then jiggled through the "at rest" pair and the seam check read
            // her walk, not the hand-back), so the standers are checked over the take's whole span
            engine.simulate(240, 1.f / 60.f);
            std::string all = engine.peopleNear(120);
            float best = 1e9f;
            for (const Cand& c : cands) {
                size_t p = all.find(c.key + "|");
                char m[64];
                float px, pz, pyaw;
                if (p == std::string::npos ||
                    std::sscanf(all.c_str() + p, "%*[^|]|%63[^|]|%f|%f|%f", m, &px, &pz, &pyaw) != 4)
                    continue;
                float moved = std::hypot(px - c.x, pz - c.z);
                if (moved < best) best = moved, pick = c;
            }
            std::printf("seam subject %s (moved %.3f m over the 240-frame pick window)\n", pick.key.c_str(), best);
        } else {
            int rivals = 1 << 30;
            for (const Cand& c : cands) {
                float sx = c.x + std::sin(c.yaw + side) * dist, sz = c.z + std::cos(c.yaw + side) * dist;
                int near = 0;
                for (const Cand& o : cands)
                    if (&o != &c && std::hypot(o.x - sx, o.z - sz) < 3.2f) ++near;
                if (near < rivals) rivals = near, pick = c;
            }
            if (rivals > 0)
                std::printf("warning: %d other people within reach of the film spot; the dialogue may reach them\n",
                            rivals);
        }
        const Cand& c = pick;
        // in front of her, unlike the tail block's behind (she faces +z turned by yaw), the camera
        // aimed at the chest: 1.1 m from an 1.68 m eye, so the crop centres on the region
        const float a = c.yaw + side;
        auto faceHer = [&](float x, float z, float d) {
            engine.face(std::atan2(-(c.x - x), -(c.z - z)), -std::atan2(1.68f - 1.1f, d));
        };
        auto run = [&](int n) { for (int k = 0; k < n; ++k) engine.simulate(1, 1.f / 60.f), engine.renderNow(); };
        auto snap = [&](const std::string& tag) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, msaaFbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolveFbo);
            glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, resolveFbo);
            glFinish();
            writePpm(out + "/" + tag + ".ppm", W, H);
        };
        if (seam) {
            // the 12 m gate hands the chest back to the static mesh: the same person, at rest, at
            // 11.9 m (sim live), 11.9 m with the sim off (the seam in isolation) and 12.1 m (past
            // the gate); soft_gif.py --seam compares the chest crops
            float x = c.x + std::sin(a) * 11.9f, z = c.z + std::cos(a) * 11.9f;
            engine.teleport(x, z);
            faceHer(x, z, 11.9f);
            run(150);  // at rest: her turn-towards-you spring and the handles settle
            snap("seam_near");
            std::printf("seam offsets at rest: %.4f m\n", engine.softOffset(c.key));
            // the same frame without the sim (no simulate: identical time, pose, breath): the cut
            // alone changes, so the crop measures the sim-vs-static hand-back, not two poses
            engine.setDebugFlags(ash::DBG_NO_SOFT);
            engine.renderNow();
            snap("seam_off");
            engine.setDebugFlags(0);
            engine.renderNow();
            x = c.x + std::sin(a) * 12.1f, z = c.z + std::cos(a) * 12.1f;
            engine.teleport(x, z);
            faceHer(x, z, 12.1f);
            // no simulate here: the same animation time as seam_near, so the pair differs only in the
            // camera's 0.2 m and the gate - not in breath or idle pose (but it still has to draw)
            engine.renderNow();
            snap("seam_far");
            std::printf("%s (%s) filmed at 11.9 / 12.1 m: seam_near, seam_off, seam_far written\n", c.key.c_str(), mesh);
        } else {
            float camX = c.x + std::sin(a) * dist, camZ = c.z + std::cos(a) * dist;
            engine.teleport(camX, camZ);
            faceHer(camX, camZ, dist);
            std::printf("%s (%s) at %.1f %.1f, filming from %.1f %.1f (in front, %.1f m)\n", c.key.c_str(), mesh,
                        c.x, c.z, camX, camZ, dist);
            float px = camX, pz = camZ;
            run(90);  // settle
            // the choreography: 1.5 s of rest, then speak to her - her body swings its whole
            // turn-towards-you arc while the camera takes a 0.8 m side-step over 0.3 s, so the
            // chest's anchors swing and the handles lag - then hold to watch it settle. The aim is
            // re-held at her chest every frame: opening the dialogue auto-turns the *view* to her
            // head, which would otherwise swing the framing away from the crop.
            const int stepStart = 90, stepFrames = 18;
            const float stepLen = 0.8f;
            float vx = c.x - camX, vz = c.z - camZ, vl = std::hypot(vx, vz);
            const float rX = -vz / vl, rZ = vx / vl;  // the camera's right: stepping along it opens
            float peak = 0, last = -1;                // the angle to her, so she turns the farther
            int shot = 0;
            const int total = frames * cadence;
            for (int f = 0; f < total && shot < frames; ++f) {
                if (f == stepStart) engine.setDialogueOpen(true);
                if (f >= stepStart && f <= stepStart + stepFrames) {
                    float s = (float)(f - stepStart) / stepFrames;
                    s = s * s * (3 - 2 * s);  // ease in and out
                    px = camX + rX * stepLen * s, pz = camZ + rZ * stepLen * s;
                    engine.teleport(px, pz);  // the side-step, interpolated
                }
                engine.simulate(1, 1.f / 60.f);
                faceHer(px, pz, std::hypot(c.x - px, c.z - pz));  // hold the chest crop
                engine.renderNow();
                if ((f + 1) % cadence) continue;
                float off = engine.softOffset(c.key);
                if (off >= 0) peak = std::max(peak, off);
                last = off;
                std::printf("soft %2d (t=%5.2f s): max handle offset %.4f m\n", shot, (f + 1) / 60.f, off);
                snap("soft_" + std::to_string(shot));
                ++shot;
            }
            engine.setDialogueOpen(false);
            std::printf("%s: peak offset %.4f m, settled %.4f m, %d shots %d sim frames apart (%.0f ms)\n",
                        c.key.c_str(), peak, last, shot, cadence, cadence * 1000.f / 60.f);
            std::printf("%s\n", engine.frameStats().c_str());
        }
        eglTerminate(dpy);
        return 0;
    }
    if (const char* walkEnv = std::getenv("ASH_WALKFOLLOW")) {
        // Places the camera once, 3.5 m ahead of where a fast foreground NPC is heading, and lets the
        // NPC walk through the frame while we sample its chest/cloth sim excursion every 1/3 s. This
        // is the "convulsion" repro: the ASH_SOFT block stands the subject still in a dialogue, which
        // barely moves the anchors, so it never saw the walk-cycle bounce. The camera does not follow
        // (each teleport clears STATE_READY and rebuilds the 81 chunks around the new position, which
        // is what hung the first version); 3.5 m ahead of a ~5 s walk is within the built village
        // footprint, so the world stays ready the whole time.
        const float secs = std::max(4.f, (float)std::atof(walkEnv));
        const int totalFrames = (int)std::lround(secs * 60.f);
        auto np = engine.npcReport();
        std::string walkKey; float walkX = 0, walkZ = 0, walkYaw = 0;
        float bestSpd = 0;
        size_t at = 0;
        while (at < np.size()) {
            size_t end = np.find(';', at);
            std::string item = np.substr(at, end == std::string::npos ? std::string::npos : end - at);
            at = end == std::string::npos ? np.size() : end + 1;
            char key[96], tier[16];
            float x = 0, z = 0, yaw = 0, spd = 0, moved = 0;
            int valid = 0, comp = 0;
            if (std::sscanf(item.c_str(), "%95[^|]|%15[^|]|%f|%f|%f|%f|%f|%d|%d",
                            key, tier, &x, &z, &yaw, &spd, &moved, &valid, &comp) != 9)
                continue;
            if (std::string(tier) != "fg" || !valid || spd < 0.8f) continue;
            if (spd > bestSpd) bestSpd = spd, walkKey = key, walkX = x, walkZ = z, walkYaw = yaw;
        }
        if (walkKey.empty()) {
            std::printf("WALKFOLLOW: no walking foreground NPC (report: %s)\n", np.c_str());
            std::fflush(stdout);
            eglTerminate(dpy);
            return 1;
        }
        // the subject heads `yaw` (it faces +z turned by yaw); stand 3.5 m *ahead* of where it is now
        // so it walks through the frame; aim down its travel line
        const float aheadX = walkX + std::sin(walkYaw) * 3.5f;
        const float aheadZ = walkZ + std::cos(walkYaw) * 3.5f;
        std::printf("following %s (%.2f m/s, heading %.2f rad) from %.1f,%.1f; camera at %.1f,%.1f\n",
                    walkKey.c_str(), bestSpd, walkYaw, walkX, walkZ, aheadX, aheadZ);
        std::fflush(stdout);
        engine.teleport(aheadX, aheadZ);
        engine.face(walkYaw, -0.06f);
        engine.simulate(90, 1.f / 60.f);  // settle: the subject reaches the camera's spot, chest goes live
        float peakS = 0, peakC = 0, lastS = -1, lastC = -1;
        int liveFrames = 0, samples = 0;
        for (int f = 0; f < totalFrames; ++f) {
            engine.simulate(1, 1.f / 60.f);
            if ((f + 1) % 18 != 0) continue;  // a render every 0.3 s keeps the sim's fixed substep on
                                              // rhythm (the 0.5 s gap is the reset threshold) and
                                              // cuts llvmpipe cost to 1/18
            engine.renderNow();
            float so = engine.softOffset(walkKey);
            float co = engine.clothOffset(walkKey);
            if (so > 0) ++liveFrames;
            if (so > peakS) peakS = so;
            if (co > peakC) peakC = co;
            lastS = so, lastC = co;
            ++samples;
            std::printf("t=%5.2f s: chest %.4f m%s, garment %.4f m%s\n", (f + 1) / 60.f, so, so < 0 ? " (static)" : "",
                       co, co < 0 ? " (static)" : "");
            std::fflush(stdout);
        }
        std::printf("WALKFOLLOW %d/%d samples had a live chest; peak chest %.4f m, garment %.4f m\n",
                    liveFrames, samples, peakS, peakC);
        std::fflush(stdout);
        eglTerminate(dpy);
        return 0;
    }
    if (const char* labMesh = std::getenv("ASH_SOFT_LAB")) {
        // Debug anatomy lab: the chest sim alone on a flat background (DBG_SOFT_ONLY), camera 0.7 m
        // in front and 30 degrees to the side, aimed at the chest. Settle, then poke the handles at
        // 0.5 / 1.7 / 2.9 s (down, up, lateral) and film each spring's ring-down. This is a test
        // view, not the shipped look; the sim's springs and tuning are untouched.
        char mesh[64] = {};
        std::sscanf(labMesh, "%63s", mesh);
        ash::World::setCastOverride(mesh);
        engine.setSeed(seed + 1);
        engine.setSeed(seed);
        std::vector<ash::Structure> list;
        gen.structuresNear(spawn.x, spawn.z, 2500, list);
        std::vector<std::pair<float, ash::Vec3>> towns = {{0.f, {spawn.x, 0, spawn.z}}};
        for (const auto& s : list)
            if (s.kind == ash::StructureKind::VILLAGE || s.kind == ash::StructureKind::CITY)
                towns.push_back({std::hypot(s.x - spawn.x, s.z - spawn.z), {s.x, 0, s.z}});
        std::sort(towns.begin(), towns.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        struct Cand { std::string key; float x, z, yaw; };
        std::vector<Cand> cands;
        std::string seen;
        for (const auto& t : towns) {
            engine.teleport(t.second.x, t.second.z);
            engine.simulate(2, 1.f / 60.f);
            std::string all = engine.peopleNear(120);
            seen += all + ";";
            size_t at = 0;
            while (at < all.size()) {
                size_t end = all.find(';', at);
                std::string item = all.substr(at, end == std::string::npos ? std::string::npos : end - at);
                at = end == std::string::npos ? all.size() : end + 1;
                char key[96], m[64];
                float px, pz, pyaw;
                if (std::sscanf(item.c_str(), "%95[^|]|%63[^|]|%f|%f|%f", key, m, &px, &pz, &pyaw) != 5 ||
                    std::string(m) != mesh)
                    continue;
                cands.push_back({key, px, pz, pyaw});
            }
            if (!cands.empty()) break;
        }
        if (cands.empty()) {
            std::printf("nobody wearing %s near the spawn; there are: %s\n", mesh, seen.c_str());
            eglTerminate(dpy);
            return 1;
        }
        // a close-up cannot follow a patrol: settle the town, then take whoever moved least
        engine.simulate(90, 1.f / 60.f);
        std::string all = engine.peopleNear(120);
        Cand pick = cands[0];
        float moved = 1e9f;
        for (const Cand& c : cands) {
            size_t p = all.find(c.key + "|");
            char m[64];
            float px, pz, pyaw;
            if (p == std::string::npos ||
                std::sscanf(all.c_str() + p, "%*[^|]|%63[^|]|%f|%f|%f", m, &px, &pz, &pyaw) != 4)
                continue;
            float d = std::hypot(px - c.x, pz - c.z);
            if (d < moved) moved = d, pick = {c.key, px, pz, pyaw};
        }
        const float dist = 0.7f, side = 0.5236f;  // 0.7 m in front, ~30 degrees off her front
        const float chestY = 1.10f;               // the soft band's centre in character space
        auto spot = [&](const Cand& c, float& x, float& z) {
            const float a = c.yaw + side;
            x = c.x + std::sin(a) * dist;
            z = c.z + std::cos(a) * dist;
        };
        auto aim = [&](const Cand& c, float x, float z) {
            const float dx = c.x - x, dz = c.z - z, d = std::max(std::hypot(dx, dz), 1e-3f);
            const float chest = gen.height(c.x, c.z) + chestY;
            const float eye = gen.height(x, z) + 1.68f;  // Engine::teleport's camera height
            engine.face(std::atan2(-dx, -dz), std::atan2(chest - eye, d));
        };
        auto subject = [&](Cand& out) {
            std::string near = engine.peopleNear(120);
            size_t p = near.find(pick.key + "|");
            char m[64];
            float px, pz, pyaw;
            if (p == std::string::npos ||
                std::sscanf(near.c_str() + p, "%*[^|]|%63[^|]|%f|%f|%f", m, &px, &pz, &pyaw) != 4)
                return false;
            out = {pick.key, px, pz, pyaw};
            return true;
        };
        float camX, camZ;
        spot(pick, camX, camZ);
        engine.teleport(camX, camZ);
        aim(pick, camX, camZ);
        engine.setDebugFlags(ash::DBG_SOFT_ONLY);
        std::printf("%s (%s) at %.1f %.1f: lab camera at %.1f %.1f, moved %.3f m over the settle\n",
                    pick.key.c_str(), mesh, pick.x, pick.z, camX, camZ, moved);
        auto run = [&](int n) { for (int k = 0; k < n; ++k) engine.simulate(1, 1.f / 60.f), engine.renderNow(); };
        run(60);  // settle the springs before the first poke
        // re-aim if she drifted during the settle, then keep the chest centred between shots
        Cand now = pick;
        if (subject(now)) {
            if (std::hypot(now.x - pick.x, now.z - pick.z) > 0.01f) {
                spot(now, camX, camZ);
                engine.teleport(camX, camZ);
                aim(now, camX, camZ);
            }
            pick = now;
        }
        const int frames = 60, cadence = 5;  // 5 sim frames = 83 ms between shots
        const float pokeT[3] = {0.5f, 1.7f, 2.9f};
        const ash::Vec3 poke[3] = {{0, -0.04f, 0}, {0, 0.03f, 0}, {0.03f, -0.02f, 0}};
        float peak[3] = {}, last = 0;
        int poked = 0, shot = 0;
        for (int f = 0; f < frames * cadence; ++f) {
            engine.simulate(1, 1.f / 60.f);
            const float t = (f + 1) / 60.f;
            const bool capture = (f + 1) % cadence == 0;
            if (capture && subject(now)) {
                // keep the 0.7 m close-up centred if she drifts between shots
                if (std::hypot(now.x - pick.x, now.z - pick.z) > 0.02f || std::fabs(now.yaw - pick.yaw) > 0.02f) {
                    spot(now, camX, camZ);
                    engine.teleport(camX, camZ);
                    aim(now, camX, camZ);
                }
                pick = now;
            }
            engine.renderNow();  // frameParams steps the chest sim and streams the batch
            if (!capture) continue;
            while (poked < 3 && t >= pokeT[poked] - 1e-4f) {
                engine.softPoke(poke[poked]);
                // the same instant again: frameParams has no substep left to run, so this skins the
                // impulse itself (the next simulate lets the shipped springs pull it back)
                engine.renderNow();
                std::printf("poke %d (t=%.2f s): %+.2f %+.2f %+.2f m\n", poked, pokeT[poked], poke[poked].x,
                            poke[poked].y, poke[poked].z);
                ++poked;
            }
            const float off = engine.softOffset(pick.key);
            if (poked > 0) peak[poked - 1] = std::max(peak[poked - 1], off);
            last = off;
            std::printf("lab %2d (t=%5.2f s): max |pos-anchor| %.4f m\n", shot, t, off);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, msaaFbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolveFbo);
            glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, resolveFbo);
            glFinish();
            if (!writePpm(out + "/lab/soft_" + std::to_string(shot) + ".ppm", W, H))
                std::fprintf(stderr, "cannot write %s/lab/soft_%d.ppm (make the directory?)\n", out.c_str(), shot);
            ++shot;
        }
        std::printf("%s: lab peaks %.4f / %.4f / %.4f m, final %.4f m, %d shots %d sim frames apart\n",
                    pick.key.c_str(), peak[0], peak[1], peak[2], last, shot, cadence);
        std::printf("%s\n", engine.frameStats().c_str());
        eglTerminate(dpy);
        return 0;
    }
    if (const char* perfMesh = std::getenv("ASH_SOFT_PERF")) {
        // the perf A/B: a town dressed in one mesh, the camera standing among >= 6 of them within
        // the 12 m gate, reading the engine's own EMAs. Run twice, once plain and once with
        // ASH_DEBUG_FLAGS=1048576 (DBG_NO_SOFT); the delta is the sim's cost.
        char mesh[64] = {};
        int frames = 600;
        std::sscanf(perfMesh, "%63[^:]:%d", mesh, &frames);
        ash::World::setCastOverride(mesh);
        engine.setSeed(seed + 1);
        engine.setSeed(seed);
        std::vector<ash::Structure> list;
        gen.structuresNear(spawn.x, spawn.z, 2500, list);
        std::vector<std::pair<float, ash::Vec3>> towns = {{0.f, {spawn.x, 0, spawn.z}}};
        for (const auto& s : list)
            if (s.kind == ash::StructureKind::VILLAGE || s.kind == ash::StructureKind::CITY)
                towns.push_back({std::hypot(s.x - spawn.x, s.z - spawn.z), {s.x, 0, s.z}});
        std::sort(towns.begin(), towns.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<std::pair<float, float>> crowd;  // everyone wearing this mesh near the town
        bool found = false;
        size_t most = 0;  // the most chests seen in any town so far
        float bestX = 0, bestZ = 0;
        for (const auto& t : towns) {
            engine.teleport(t.second.x, t.second.z);
            engine.simulate(2, 1.f / 60.f);
            crowd.clear();
            std::string all = engine.peopleNear(60);
            size_t at = 0;
            while (at < all.size()) {
                size_t end = all.find(';', at);
                std::string item = all.substr(at, end == std::string::npos ? std::string::npos : end - at);
                at = end == std::string::npos ? all.size() : end + 1;
                char key[96], m[64];
                float px, pz, pyaw;
                if (std::sscanf(item.c_str(), "%95[^|]|%63[^|]|%f|%f|%f", key, m, &px, &pz, &pyaw) != 5 ||
                    std::string(m) != mesh)
                    continue;  // beasts and anyone the override did not dress have no chest
                crowd.push_back({px, pz});
            }
            // stand where the most of them are within the 12 m gate: a 2 m grid over the square, not
            // just a person's feet (a spread-out group can all be within 12 m of an empty spot)
            size_t best = 0;
            float gx = t.second.x, gz = t.second.z;
            for (float ox = -30.f; ox <= 30.f; ox += 2.f)
                for (float oz = -30.f; oz <= 30.f; oz += 2.f) {
                    size_t n = 0;
                    for (const auto& o : crowd)
                        if (std::hypot(o.first - (t.second.x + ox), o.second - (t.second.z + oz)) < 12.f) ++n;
                    if (n > best) best = n, gx = t.second.x + ox, gz = t.second.z + oz;
                }
            if (best > most) most = best, bestX = gx, bestZ = gz, found = true;
            if (most >= 7) break;
        }
        if (!found || most < 6) {
            std::printf("no town with 6 %s chests within 12 m near the spawn (best %zu)\n", mesh, most);
            eglTerminate(dpy);
            return 1;
        }
        engine.teleport(bestX, bestZ);
        engine.simulate(2, 1.f / 60.f);
        // warm the chunks, shader compiles and the sims, then a long steady run for the EMAs
        for (int i = 0; i < 150; ++i) engine.simulate(1, 1.f / 60.f), engine.renderNow();
        auto a = std::chrono::steady_clock::now();
        for (int i = 0; i < frames; ++i) engine.simulate(1, 1.f / 60.f), engine.renderNow();
        double wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count() / frames;
        // how many chests the sim actually carried (and whether it was gated off)
        const std::string near12 = engine.peopleNear(12);
        int in12 = near12.empty() ? 0 : 1;
        for (char ch : near12) in12 += ch == ';';  // n items, n-1 semicolons
        const char* dbg = std::getenv("ASH_DEBUG_FLAGS");
        const bool softOn = !(dbg && (std::atoi(dbg) & ash::DBG_NO_SOFT));
        std::printf("SOFTPERF %s: %d people within 12 m, %d chests simmed, %d frames, soft %s, %.2f ms wall/frame\n",
                    mesh, in12, engine.softSimmed(), frames, softOn ? "on" : "off (DBG_NO_SOFT)", wall);
        std::printf("%s\n", engine.frameStats().c_str());
        eglTerminate(dpy);
        return 0;
    }
    std::vector<int> probeMasks;
    const char* probe = std::getenv("ASH_FOLIAGE_PROBE");
    if (probe && std::string(probe) == "1") {
        probeMasks.push_back(ash::DBG_NO_FOLIAGE);
        if (const char* extra = std::getenv("ASH_FOLIAGE_MASKS")) {
            const std::string list(extra);
            for (size_t start = 0; start < list.size();) {
                const size_t end = std::min(list.find(',', start), list.size());
                int mask = 0;
                const auto parsed = std::from_chars(list.data() + start, list.data() + end, mask);
                if (parsed.ec != std::errc{} || parsed.ptr != list.data() + end || mask < 0) {
                    std::fprintf(stderr, "ASH_FOLIAGE_MASKS expects comma-separated nonnegative decimal integers\n");
                    eglTerminate(dpy);
                    return 1;
                }
                if (std::find(probeMasks.begin(), probeMasks.end(), mask) == probeMasks.end()) probeMasks.push_back(mask);
                start = end + 1;
            }
        }
    }
    auto resolveAndDrain = [&] {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, msaaFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolveFbo);
        glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, resolveFbo);
        glFinish();
    };
    for (const Shot& s : shots) {
        if (only && std::string(only).find(s.name) == std::string::npos) continue;
        float bx = spawn.x, bz = spawn.z;
        if (s.name[0] == '@') {
            std::string what = s.name.substr(1);
            size_t dash = what.find('-');
            if (dash != std::string::npos) what = what.substr(0, dash);
            if (!findPlace(what, bx, bz)) { std::printf("%s: not found\n", s.name.c_str()); continue; }
        }
        auto a0 = std::chrono::steady_clock::now();
        engine.teleport(bx + s.x, bz + s.z);
        engine.face(s.yaw, s.pitch);
        engine.simulate((int)(s.seconds * 60), 1.f / 60.f);
        // the dense grass ring is built on its own thread; give it a moment and stream again so it lands
        for (int i = 0; i < 30; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            engine.simulate(0, 0.f);
        }
        double build = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a0).count();
        // warm up shader compiles and first-use driver allocations, then time steady-state frames
        for (int i = 0; i < 3; ++i) engine.renderNow();
        glFinish();  // exclude all three warmup frames, not just their CPU submission
        auto a = std::chrono::steady_clock::now();
        int frames = std::getenv("ASH_FRAMES") ? std::atoi(std::getenv("ASH_FRAMES")) : 10;
        if (frames < 1) frames = 1;
        // Optional deterministic camera sweep to exercise changes to cell visibility, not just
        // a stationary camera. Simulation time (and therefore lighting and wind) stays fixed.
        const char* pan = std::getenv("ASH_PAN_SHOT");
        for (int i = 0; i < frames; ++i) {
            if (pan && s.name == pan)
                engine.face(s.yaw + .62f * std::sin(i * .043f), s.pitch + .07f * std::sin(i * .062f));
            engine.renderNow();
        }
        resolveAndDrain();
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count() / frames;
        std::string path = out + "/" + s.name + ".ppm";
        if (path.find('@') != std::string::npos) path.replace(path.find('@'), 1, "");
        writePpm(path, W, H);
        if (std::getenv("ASH_AUDIO")) {
            int secs = std::getenv("ASH_AUDIO_SECS") ? std::atoi(std::getenv("ASH_AUDIO_SECS")) : 8;
            if (secs < 1) secs = 1;
            const int rate = 48000;
            std::vector<float> pcm((size_t)rate * secs * 2);
            auto at0 = std::chrono::steady_clock::now();
            engine.renderAudio(pcm.data(), rate * secs, rate);
            double ams = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - at0).count();
            std::printf("  audio %d s in %.1f ms (%.0fx real time)\n", secs, ams, 1000.0 * secs / ams);
            std::string apath = out + "/" + s.name + ".wav";
            if (apath.find('@') != std::string::npos) apath.replace(apath.find('@'), 1, "");
            writeWav(apath, pcm, rate);
        }
        std::printf("%-18s at %7.0f %7.0f  build %6.0f ms  %6.1f ms/frame  time %5.2fh  %s  %s\n", s.name.c_str(), bx + s.x,
                    bz + s.z, build, ms, engine.worldTime(), engine.placeInfo().c_str(), engine.frameStats().c_str());
        if (std::getenv("ASH_SHADOW_PROBE")) {
            engine.forceShadowProbe();engine.renderNow();
            std::printf("REFRESH %s %s\n",s.name.c_str(),engine.frameStats().c_str());
        }
        {
            const std::string inf = engine.info();
            const size_t at = inf.find("scene:");
            if (at != std::string::npos) std::printf("    %s\n", inf.substr(at, inf.find('\n', at) - at).c_str());
        }
        for (int mask : probeMasks) {
            for (int batch = 0; batch < 4; ++batch) {
                const bool variant = batch == 1 || batch == 2;
                const int flags = variant ? (originalFlags | mask) : originalFlags;
                engine.setDebugFlags(flags);
                for (int i = 0; i < 12; ++i) engine.renderNow();
                resolveAndDrain();
                const auto start = std::chrono::steady_clock::now();
                for (int i = 0; i < frames; ++i) engine.renderNow();
                resolveAndDrain();
                const double total = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                std::printf("FOLIAGE_PROBE shot=%s mask=%d batch=%d case=%c flags=%d frames=%d "
                            "batch_ms=%.3f ms_per_frame=%.3f stats=%s\n", s.name.c_str(), mask, batch + 1,
                            variant ? 'B' : 'A', flags, frames, total, total / frames, engine.frameStats().c_str());
            }
            // The last A batch leaves originalFlags active for the next comparison or shot.
        }
    }
    eglTerminate(dpy);
    return 0;
}
