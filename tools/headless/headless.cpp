// Headless test harness: runs the real engine on desktop through any GLES3-capable EGL
// (Mesa llvmpipe via the surfaceless platform works without a display or GPU).
//
//   headless <out_dir> [width height [quality [shot-filter]]]
//
// ASH_ASSETS=<dir> points at the built packs (default app/src/main/assets), ASH_BIOME=<index> picks the
// biome (default: every biome in turn), ASH_DEBUG_FLAGS=<bits> sets DebugFlags, ASH_WEATHER=1/2 forces
// clear / rain (or snow).
//
// Renders a fixed set of camera shots to <out_dir>/<name>.ppm and prints frame timings.
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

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

void GL_APIENTRY onGlDebug(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* msg, const void*) {
    static int count = 0;
    if (count++ < 12) std::fprintf(stderr, "GL debug [type 0x%x sev 0x%x]: %s\n", type, severity, msg);
}

struct Shot {
    const char* name;
    float x, z, yaw, pitch;
    bool dialogue;
    int biome;
};

}  // namespace

int main(int argc, char** argv) {
    std::string out = argc > 1 ? argv[1] : ".";
    int W = argc > 3 ? std::atoi(argv[2]) : 1280;
    int H = argc > 3 ? std::atoi(argv[3]) : 600;

    auto getPlatformDisplay = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay dpy = getPlatformDisplay ? getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr)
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
    if (const char* dbg = std::getenv("ASH_DEBUG_FLAGS")) engine.setDebugFlags(std::atoi(dbg));
    if (const char* wx = std::getenv("ASH_WEATHER")) engine.setWeather(std::atoi(wx));  // 1 clear, 2 rain/snow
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

    const Shot shots[] = {
        {"p_spawn", 0, 18, 0, -0.02f, false, 0},
        {"p_river", 0, -16, 0.49f, -0.10f, false, 0},
        {"p_bank", -6, -20, 1.09f, -0.12f, false, 0},
        {"p_pond", 12, -8, -0.83f, -0.08f, false, 0},
        {"p_stream", 30, 0, -0.91f, -0.10f, false, 0},
        {"p_side", -30, -24, 2.11f, -0.05f, false, 0},
        {"d_spawn", 0, 18, 0, -0.02f, false, 1},
        {"d_oasis", 0, -16, 0.46f, -0.10f, false, 1},
        {"d_wide", 0, 0, 1.57f, 0.03f, false, 1},
        {"m_spawn", 0, 18, 0, 0.05f, false, 2},
        {"m_lake", -20, 24, 1.99f, -0.06f, false, 2},
        {"m_stream", -6, 40, 2.00f, -0.02f, false, 2},
        {"m_up", -22, 30, -2.87f, 0.25f, false, 2},
        {"m_peaks", 0, 0, 3.14f, 0.15f, false, 2},
        {"s_spawn", 0, 18, 0, 0.05f, false, 3},
        {"s_peaks", 0, 0, 1.57f, 0.12f, false, 3},
        {"s_trees", 10, 10, -0.8f, 0.0f, false, 3},
        {"f_spawn", 0, 18, 0, -0.02f, false, 4},
        {"f_lake", 0, -18, 0.59f, -0.10f, false, 4},
        {"f_stream", -6, -44, 1.82f, -0.08f, false, 4},
        {"f_up", 0, 0, 0.5f, 0.35f, false, 4},
        {"r_spawn", 0, 18, 0, 0.05f, false, 5},
        {"r_creek", -2, -20, 0.10f, -0.12f, false, 5},
        {"r_bank", 10, -30, 0.87f, -0.10f, false, 5},
        {"r_trib", -22, 12, 1.82f, -0.10f, false, 5},
        {"r_up", 0, 5, 0.3f, 0.55f, false, 5},
        {"spawn", 0, 18, 0, -0.02f, false, 6},
        {"village", -1.5f, 9, 0.12f, -0.05f, false, 6},
        {"mara", 2.2f, 4.6f, 0.45f, -0.12f, false, 6},
        {"dialogue", 2.0f, 4.4f, 0.4f, 0, true, 6},
        {"fire", 1.8f, 1.2f, 1.1f, -0.25f, false, 6},
        {"sunset", 4, 6, 0.48f, 0.05f, false, 6},
        {"houses", 2.5f, -4, 1.2f, 0.02f, false, 6},
        {"meadow", -14, 20, -2.4f, -0.08f, false, 6},
        {"forest", 16, 18, 0.9f, 0.0f, false, 6},
        {"mara_close", 3.4f, 4.15f, 0.0f, -0.22f, false, 6},
        {"mara_face", 3.4f, 3.45f, 0.0f, -0.05f, false, 6},
        {"extras", 1.0f, 9.0f, -0.2f, -0.1f, false, 6},
        {"w_rook", 1.8f, 4.0f, 0.0f, -0.12f, false, 7},
        {"w_spawn", 0, 18, 0, -0.02f, false, 7},
        {"w_ruins", 2.5f, 6, 0.3f, -0.05f, false, 7},
        {"w_brazier", 1.5f, 2.5f, 0.2f, -0.3f, false, 7},
        {"w_wide", -12, 14, -2.5f, 0.0f, false, 7},
    };

    const char* only = argc > 5 ? argv[5] : nullptr;
    // ASH_SHOTS="name:biome:x:z:yaw:pitch:seconds;..." renders custom views instead of the list above
    std::vector<Shot> custom;
    std::vector<std::string> names;
    std::vector<float> seconds;
    if (const char* list = std::getenv("ASH_SHOTS")) {
        std::string all = list;
        size_t start = 0;
        while (start < all.size()) {
            size_t end = all.find(';', start);
            std::string item = all.substr(start, end == std::string::npos ? std::string::npos : end - start);
            start = end == std::string::npos ? all.size() : end + 1;
            char name[64];
            int bi = 0;
            float x, z, yaw, pitch, sec = 0.4f;
            if (std::sscanf(item.c_str(), "%63[^:]:%d:%f:%f:%f:%f:%f", name, &bi, &x, &z, &yaw, &pitch, &sec) >= 6) {
                names.push_back(name);
                seconds.push_back(sec);
                custom.push_back({nullptr, x, z, yaw, pitch, false, bi});
            }
        }
        for (size_t i = 0; i < custom.size(); ++i) custom[i].name = names[i].c_str();
    }
    size_t shotIndex = 0;
    std::vector<Shot> all(std::begin(shots), std::end(shots));
    if (!custom.empty()) all = custom;
    for (const Shot& s : all) {
        float simSeconds = custom.empty() ? -1.f : seconds[shotIndex];
        shotIndex++;
        if (only && std::string(only).find(s.name) == std::string::npos) continue;
        if (const char* bi = std::getenv("ASH_BIOME"))
            if (std::atoi(bi) != s.biome) continue;
        engine.setBiome(s.biome);
        engine.simulate(1, 1.f / 60.f);  // builds the biome if it changed
        engine.teleport(s.x, s.z);
        engine.face(s.yaw, s.pitch);
        engine.setDialogueOpen(s.dialogue);
        engine.simulate(simSeconds > 0 ? (int)(simSeconds * 60) : (s.dialogue ? 120 : (std::getenv("ASH_WEATHER") ? 90 : 20)),
                        1.f / 60.f);
        auto a = std::chrono::steady_clock::now();
        const int frames = 3;
        for (int i = 0; i < frames; ++i) engine.renderNow();
        glBindFramebuffer(GL_READ_FRAMEBUFFER, msaaFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolveFbo);
        glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, resolveFbo);
        glFinish();
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count() / frames;
        std::string path = out + "/" + s.name + ".ppm";
        writePpm(path, W, H);
        std::printf("%-9s %6.1f ms/frame (software)  near=%d  gl=0x%x\n", s.name, ms,
                    (engine.stateFlags() & ash::STATE_NEAR_NPC) ? 1 : 0, glGetError());
    }
    eglTerminate(dpy);
    return 0;
}
