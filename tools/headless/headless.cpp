// Headless test harness: runs the real engine on desktop through any GLES3-capable EGL
// (Mesa llvmpipe via the surfaceless platform works without a display or GPU).
//
//   headless <out_dir> [width height [quality [shot-filter]]]
//
// ASH_ASSETS=<dir> points at the built packs (default app/src/main/assets), ASH_SEED=<n> picks the world
// (default 20251029), ASH_DEBUG_FLAGS=<bits> sets DebugFlags, ASH_WEATHER=1/2 forces clear / rain (or snow).
//
// ASH_SHOTS="name:x:z:yaw:pitch[:seconds];..." renders custom views; x, z are metres from the spawn point.
// A name starting with "@<biome id>" puts the camera in the nearest stretch of that biome instead (x, z
// then offset from there), "@<kind>" (village, city, outpost, ruins, oasis, camp, shrine) by the nearest
// structure of that kind.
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
// Renders a fixed set of camera shots to <out_dir>/<name>.ppm and prints frame timings.
//
// ASH_SELFTEST=1: runs the soft rig + sim selftest (soft.h) on a synthetic rig and mesh and exits,
// before any GL or world work.
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <algorithm>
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

#include "../../app/src/main/cpp/engine/engine.h"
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
    addVert({-0.08f, 1.15f, 0.04f}, 2);       // 6: at soft_R's pivot, w = 1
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
            inner = inner && s0.w[i] > 0.f;  // every full-mesh vert is inside (the 15% margin)
            sides = sides && s0.side[i] == (i < 3 ? 0 : 1);
        }
        mono = s0.w[0] > s0.w[1] && s0.w[1] > s0.w[2] && s0.w[3] > s0.w[4] && s0.w[4] >= s0.w[5];
        expect(range, "weights in [0,1]");
        expect(s0.w[0] == 1.f && s0.w[3] == 1.f, "weight 1 at the pivots");
        bool below = true;
        for (size_t i = 0; i < s0.w.size(); ++i) below = below && (i == 0 || i == 3 || s0.w[i] < 1.f);
        expect(below, "weight 1 only at the pivots");
        expect(inner, "weights positive inside");
        expect(sides, "per-vert side");
        expect(mono, "weights fall off with distance");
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
        atRest.step(*r, body, br, 0.f);
        for (int which = 0; which < 2; ++which) {
            const SoftRig::Skin& sk = r->skin[which];
            std::vector<Vertex> verts;
            std::vector<uint32_t> idx;
            verts.push_back(Vertex{});  // someone else's region is already in the buffer
            atRest.skin(*r, body, br, which, verts, idx);
            expect(verts.size() == sk.verts.size() + 1 && idx.size() == sk.idx.size(), "skin size");
            bool seam = true, noBreath = true, remap = true;
            for (size_t i = 0; i < sk.verts.size(); ++i) {
                const Vertex& x = sk.verts[i];
                Vec3 rest{x.px, x.py, x.pz};
                Vec3 want = body.point(lerp(rest, br.point(rest), x.a / 255.f));
                const Vertex& got = verts[i + 1];  // + 1: past the junk vertex
                seam = seam && length(Vec3{got.px, got.py, got.pz} - want) < 1e-5f;
                noBreath = noBreath && got.a == 0;
                remap = remap && idx[i] == 1 + sk.idx[i];
            }
            expect(seam, "skin at rest is the static mesh's formula");
            expect(noBreath, "skin output a == 0");
            expect(remap, "skin idx offset by the pre-append size");
        }

        // (e) a 1 cm displacement rings out: the offset decays (peak past 0.5 s under the peak in
        // the first 0.1 s; it settles onto the sag, not exactly 0)
        SoftSim decay;
        decay.step(*r, body, br, 0.f);
        decay.pos[0] += Vec3{0.01f, 0, 0};
        const Vec3 anchor0 = body.point(br.point(r->side[0].pivot));
        float early = 0, late = 0;
        for (int n = 1; n <= 180; ++n) {  // 3 s at 60 Hz
            decay.step(*r, body, br, n / 60.f);
            float off = length(decay.pos[0] - anchor0);
            if (n <= 6) early = std::max(early, off);  // the first 0.1 s
            if (n >= 30) late = std::max(late, off);   // past 0.5 s
        }
        expect(late < early, "a displacement decays");

        // (f) a 10 cm anchor jump (a teleport) after those 3 s: both handles stay within
        // radius * 0.6 of their anchors - the clamp, not the springs, does the work
        const Mat4 jumped = Mat4::translation({0.1f, 0, 0}) * body;
        float worst[2] = {0, 0};
        for (int n = 1; n <= 120; ++n) {
            decay.step(*r, jumped, br, 3.f + n / 60.f);
            for (int h = 0; h < 2; ++h)
                worst[h] = std::max(worst[h],
                                    length(decay.pos[h] - jumped.point(br.point(r->side[h].pivot))));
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
        one.step(*r, body, br, 0.f);
        const Vec3 anchor0 = body.point(br.point(r->side[0].pivot));
        const Vec3 offset{0.01f, 0, 0};  // world: 1 cm along +x
        one.pos[0] = anchor0 + offset;
        std::vector<Vertex> verts;
        std::vector<uint32_t> idx;
        one.skin(*r, body, br, 0, verts, idx);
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
            expect(length(got - want(x, r->skin[0].w[partial])) < 1e-5f,
                   "skin offset: partial weight and the soft_L side");
        }
    }

    if (fails) return 1;
    std::printf("SELFTEST PASS\n");
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
#if defined(__ANDROID__)
    (void)tlsAlignPad;
#endif
    std::string out = argc > 1 ? argv[1] : ".";
    int W = argc > 3 ? std::atoi(argv[2]) : 1280;
    int H = argc > 3 ? std::atoi(argv[3]) : 600;

    // ASH_SELFTEST=1: the soft rig and sim on a synthetic rig and mesh, before any GL or world work
    if (std::getenv("ASH_SELFTEST")) return softSelftest();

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
    // ASH_DYN_FPS=<fps> turns dynamic resolution on (ASH_DYN_MIN: its floor, percent)
    if (std::getenv("ASH_RENDER_SHORT") || std::getenv("ASH_DYN_FPS") || std::getenv("ASH_FXAA")) {
        ash::Quality q = ash::Engine::qualityFor(argc > 4 ? std::atoi(argv[4]) : ash::QUALITY_BALANCED);
        auto env = [](const char* n, int d) { const char* v = std::getenv(n); return v ? std::atoi(v) : d; };
        q.renderShort = env("ASH_RENDER_SHORT", 0);
        q.upscaler = env("ASH_UPSCALER", 1);
        q.dynFps = env("ASH_DYN_FPS", 0);
        q.dynMin = env("ASH_DYN_MIN", 65) / 100.f;
        q.fxaa = env("ASH_FXAA", 1) != 0;
        engine.setGraphics(q);
    }
    if (const char* dbg = std::getenv("ASH_DEBUG_FLAGS")) engine.setDebugFlags(std::atoi(dbg));
    if (const char* wx = std::getenv("ASH_WEATHER")) engine.setWeather(std::atoi(wx));  // 1 clear, 2 rain/snow
    if (const char* mood = std::getenv("ASH_MOOD")) engine.setMood("*", std::atoi(mood));  // tails: 0..3, see tail.h
    ash::AssetSource::setDirectory(std::getenv("ASH_ASSETS") ? std::getenv("ASH_ASSETS") : "app/src/main/assets");
    auto t0 = std::chrono::steady_clock::now();
    if (!engine.onSurfaceCreated()) { std::fprintf(stderr, "engine init failed\n"); return 1; }
    // Off-screen 4x MSAA target (like a phone's window surface) + single-sample resolve target.
    GLuint msaaFbo, resolveFbo, rb[3];
    glGenRenderbuffers(3, rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_RGBA8, W, H);
    glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_DEPTH24_STENCIL8, W, H);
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
    engine.setSynchronous(true);
    engine.setSeed(seed);
    ash::WorldGen gen(seed);  // the same world, for finding places to point the camera at
    float yaw0 = 0;
    const ash::Vec3 spawn = gen.spawn(&yaw0);
    std::printf("seed %u: spawn at %.0f, %.0f (%s)\n", seed, spawn.x, spawn.z, gen.spawnVillage().name.c_str());

    // the packs load on a worker thread; pump frames until the renderer is live and the ground exists
    for (int i = 0; i < 400 && !(engine.stateFlags() & ash::STATE_READY); ++i) {
        engine.onDrawFrame();
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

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
                for (int i = 0; i < frames; ++i) {
                    run(std::max(1, (int)std::lround(gap * 60)));
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, msaaFbo);
                    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolveFbo);
                    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, resolveFbo);
                    glFinish();
                    writePpm(out + "/tail_" + std::to_string(i) + ".ppm", W, H);
                }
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
            engine.simulate(90, 1.f / 60.f);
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
            std::printf("seam subject %s (moved %.3f m over 90 frames)\n", pick.key.c_str(), best);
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
        auto a = std::chrono::steady_clock::now();
        int frames = std::getenv("ASH_FRAMES") ? std::atoi(std::getenv("ASH_FRAMES")) : 10;
        if (frames < 1) frames = 1;
        for (int i = 0; i < frames; ++i) engine.renderNow();
        glBindFramebuffer(GL_READ_FRAMEBUFFER, msaaFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolveFbo);
        glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, resolveFbo);
        glFinish();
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
        {
            const std::string inf = engine.info();
            const size_t at = inf.find("scene:");
            if (at != std::string::npos) std::printf("    %s\n", inf.substr(at, inf.find('\n', at) - at).c_str());
        }
    }
    eglTerminate(dpy);
    return 0;
}
