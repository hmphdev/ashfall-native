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
// Renders a fixed set of camera shots to <out_dir>/<name>.ppm and prints frame timings.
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

}  // namespace

int main(int argc, char** argv) {
#if defined(__ANDROID__)
    (void)tlsAlignPad;
#endif
    std::string out = argc > 1 ? argv[1] : ".";
    int W = argc > 3 ? std::atoi(argv[2]) : 1280;
    int H = argc > 3 ? std::atoi(argv[3]) : 600;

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
