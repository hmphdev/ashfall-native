// Painted grass cards on the real Plains atmosphere, through Ashfall's own shaders.
//
//   grass_preview <stock assets> <pack directory> <out directory>
//
// Stages the four grass_painted clumps on painted turf at in-game scale and photographs them from
// standing height, close up, and out across the field (where the terrain's anti-tiling blend shows).
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "biome.h"
#include "renderer.h"

using namespace ash;

namespace {
constexpr int W = 1600, H = 1000;

int fail(const char* message) {
    std::fprintf(stderr, "grass_preview: %s\n", message);
    return 1;
}

bool capture(Renderer& renderer, FrameParams& frame, const std::string& path, Vec3 eye, Vec3 target,
             float fov, int debug = 0) {
    const Vec3 forward = normalize(target - eye);
    frame.camPos = eye;
    frame.camRight = normalize(cross(forward, {0, 1, 0}));
    frame.camUp = cross(frame.camRight, forward);
    frame.view = lookAt(eye, target, {0, 1, 0});
    frame.proj = perspective(fov * PI / 180.f, (float)W / H, 0.1f, 400.f);
    frame.debug = debug;
    renderer.render(frame);
    std::vector<uint8_t> rgba((size_t)W * H * 4), row(W * 3);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    const auto error = glGetError();
    if (error != GL_NO_ERROR) {
        std::fprintf(stderr, "grass_preview: GL error 0x%x\n", error);
        return false;
    }
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) return false;
    std::fprintf(file, "P6\n%d %d\n255\n", W, H);
    for (int y = H - 1; y >= 0; --y) {
        for (int x = 0; x < W; ++x)
            for (int c = 0; c < 3; ++c) row[x * 3 + c] = rgba[(y * W + x) * 4 + c];
        std::fwrite(row.data(), 1, row.size(), file);
    }
    const bool ok = !std::ferror(file);
    return std::fclose(file) == 0 && ok;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) return fail("usage: grass_preview <stock assets> <pack directory> <out directory>");
    const std::string out = argv[3];
    TexturePak textures;
    MeshPak pack;
    std::vector<SkyData> sky(1);
    const Biome& plains = biomes().at(biomeIndex("plains"));
    AssetSource::setDirectory(argv[2]);
    // The merged textures.pak carries every stock layer plus grass_painted, so it is the one to load:
    // loading the stock pak instead leaves the new layer unresolved and the cards draw as flat white.
    if (!textures.load("textures.pak")) return fail("merged texture pack missing");
    if (textures.find("grass_painted0") < 0) return fail("merged texture pack has no grass_painted layers");
    if (!pack.load("meshes.pak", textures)) return fail("merged mesh pack missing");
    AssetSource::setDirectory(argv[1]);
    if (!sky[0].load("sky_" + plains.sky + ".sky")) return fail("stock sky missing");
    AssetSource::setDirectory(argv[2]);

    World stage;
    // Two rows of the four clumps: 0.9 m apart, so they read at the density the scatter uses.
    const char* names[4] = {"grass_painted0", "grass_painted1", "grass_painted2", "grass_painted3"};
    for (int i = 0; i < 4; ++i) {
        const PakMesh* m = pack.find(names[i]);
        if (!m) {
            std::fprintf(stderr, "grass_preview: missing mesh %s\n", names[i]);
            return 1;
        }
        if (m->idx.empty()) { std::fprintf(stderr, "grass_preview: %s is empty\n", names[i]); return 1; }
        appendMesh(stage.grass, *m, Mat4::translation({(i - 1.5f) * 0.9f, 0, 0}) * Mat4::rotY(0.4f * i));
        appendMesh(stage.grass, *m, Mat4::translation({(i - 1.5f) * 0.9f, 0, -2.4f}) * Mat4::rotY(1.1f + 0.6f * i));
        std::printf("grass_preview: %s %zu verts %zu tris\n", names[i], m->verts.size(), m->idx.size() / 3);
    }
    World::sortCells(stage.grass, stage.grassCells, World::kCell);

    const int grass = textures.find(plains.groundA);
    if (grass < 0) return fail("stock terrain layer missing");
    // The dirt the player actually walks on. In-game the terrain splats groundA and groundB together,
    // and on the plains most of the middle distance pulls to B, so this is the layer that covers the
    // frame where the ground looked worst - it deserves its own look, not just the grass.
    const int dirt = textures.find(plains.groundB);
    if (dirt < 0) return fail("stock dirt layer missing");
    auto stageGround = [&](int layer, float tile, Vec3 tint) {
        stage.terrain.clear();  // MeshBuilder::clear
        stage.terrainCells.clear();
        for (int& l : stage.terrainLayers) l = layer;
        for (float& t : stage.terrainTile) t = tile;
        Geo ground;
        auto corner = [&](float x, float z) { ground.addVertex({x, 0, z}, {0, 1, 0}, {x, z}); };
        corner(-300, -300); corner(-300, 300); corner(300, 300); corner(300, -300);
        ground.tri(0, 1, 2); ground.tri(0, 2, 3);
        Material turf;
        turf.layer = layer;
        turf.metalness = 1.f;  // terrain stores the first splat weight in this byte
        turf.roughness = 0.f;
        ground.col.assign(4, tint);
        stage.terrain.add(ground, Mat4::identity(), turf);
        stage.lo = {-300, -1, -300}; stage.hi = {300, 12, 300};
        World::sortCells(stage.terrain, stage.terrainCells, World::kCell);
    };
    stageGround(grass, plains.tileA, plains.tintA);

    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_ES_API)) return fail("EGL init failed");
    const EGLint configAttr[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8, EGL_NONE};
    EGLint count = 0;
    EGLConfig config;
    if (!eglChooseConfig(display, configAttr, &config, 1, &count) || !count) return fail("no EGL config");
    const EGLint surfaceAttr[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    const EGLint contextAttr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, surfaceAttr);
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttr);
    if (!eglMakeCurrent(display, surface, surface, context)) return fail("EGL context failed");

    Renderer renderer;
    Quality quality;
    quality.anisotropy = 1.f;  // llvmpipe aniso mis-samples constant UVs
    if (!renderer.init(textures, quality)) return fail("renderer init failed");
    renderer.setSkies(sky);
    renderer.resize(W, H);
    renderer.addChunk(stage);

    FrameParams frame{};
    Atmosphere& a = frame.atmos;
    a.skyScaleA = a.skyScaleB = plains.skyScale;
    a.skyLiftA = a.skyLiftB = plains.skySunLiftDeg * PI / 180.f;
    a.skySat = plains.skySat;
    a.sunAzimuth = kSunAzimuth;
    a.sunElevation = plains.sunElevationDeg * PI / 180.f;
    a.sunColor = plains.sunColor * plains.sunIntensity;
    a.ambientSky = plains.ambientSky;
    a.ambientGround = plains.ambientGround;
    a.groundBounce = plains.groundBounce;
    a.fogTint = plains.fogTint;
    a.exposure = plains.exposure;
    a.grade = plains.grade;
    a.toon = plains.toon;
    frame.time = 2.5f;

    // The renderer copies the chunk into its own cells on addChunk, so the dirt pass has to be staged,
    // added, rendered, and then the grass chunk re-added - mutating `stage` in place would do nothing.
    const bool dirtOk =
        (stageGround(dirt, plains.tileB, plains.tintB), true)
        && (renderer.addChunk(stage), true)
        // bare dirt across the near and middle distance: the ground the player actually stares at
        && capture(renderer, frame, out + "/dirt_field.ppm", {0.2f, 1.55f, 30.f}, {0, 0.9f, -60.f}, 46.f)
        && capture(renderer, frame, out + "/dirt_far.ppm", {0, 1.62f, 250.f}, {0, 1.35f, -280.f}, 40.f)
        && capture(renderer, frame, out + "/dirt_flat.ppm", {0.2f, 1.55f, 30.f}, {0, 0.9f, -60.f}, 46.f,
                   DBG_FLAT_SHADING)
        && (stageGround(grass, plains.tileA, plains.tintA), true)
        && (renderer.addChunk(stage), true);

    const bool ok =
        // standing height, looking at the clumps the way the game does
        capture(renderer, frame, out + "/grass_field.ppm", {0.2f, 1.62f, -4.6f}, {0, 0.45f, 0}, 52.f)
        // knees down: reads the paint, the ink edges and the silhouette
        && capture(renderer, frame, out + "/grass_close.ppm", {0.35f, 0.72f, -2.3f}, {0, 0.42f, 0}, 46.f)
        // out across the field: the terrain's far-field tiling, which the anti-tiling blend targets
        && capture(renderer, frame, out + "/grass_distance.ppm", {0, 1.62f, 0}, {0, 1.30f, 120.f}, 40.f)
        // a bare field, no cards in front: 500 m of terrain at a grazing angle, which is where the
        // tiling lattice is most legible. The eye stays inside the staged chunk's bounds.
        && capture(renderer, frame, out + "/terrain_far.ppm", {0, 1.62f, 250.f}, {0, 1.35f, -280.f}, 40.f)
        // Same far view with the shadow map and the wind grain off, to tell the two apart: a lattice
        // from the tile, streaks from the shadow map at a grazing angle, or the wind field's own bands.
        && capture(renderer, frame, out + "/terrain_far_noshadow.ppm", {0, 1.62f, 250.f}, {0, 1.35f, -280.f}, 40.f,
                   DBG_NO_SHADOWS)
        && capture(renderer, frame, out + "/terrain_far_flat.ppm", {0, 1.62f, 250.f}, {0, 1.35f, -280.f}, 40.f,
                   DBG_FLAT_SHADING);  // now shows the sampled texture, not a constant splat weight
    renderer.clearChunks();
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, context);
    eglDestroySurface(display, surface);
    eglTerminate(display);
    return ok ? 0 : fail("capture failed");
}