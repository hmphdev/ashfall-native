// Asset stage using Ashfall's native Renderer, with the stock Plains noon atmosphere.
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
    std::fprintf(stderr, "birch_preview: %s\n", message);
    return 1;
}

bool capture(Renderer& renderer, FrameParams& frame, const std::string& path,
             Vec3 eye, Vec3 target, float fov, int debug = 0) {
    const Vec3 forward = normalize(target - eye);
    frame.camPos = eye;
    frame.camRight = normalize(cross(forward, {0, 1, 0}));
    frame.camUp = cross(frame.camRight, forward);
    frame.view = lookAt(eye, target, {0, 1, 0});
    frame.proj = perspective(fov * PI / 180.f, (float)W / H, 0.1f, 280.f);
    frame.debug = debug;
    renderer.render(frame);
    std::vector<uint8_t> rgba((size_t)W * H * 4), row(W * 3);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    const auto error = glGetError();
    if (error != GL_NO_ERROR) {
        std::fprintf(stderr, "birch_preview: GL error 0x%x\n", error);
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
    if (argc < 5) return fail("usage: birch_preview <stock assets> <pack directory> <pack stem> <out directory> [actors...]");
    const bool orbit = std::string(argv[3]) == "meshes_turntable";
    const bool wardrobeStudy = std::string(argv[3]) == "mara_stage_outfit";
    const bool fitStudy = wardrobeStudy || std::string(argv[3]) == "mara_base_fit";
    const bool portrait = fitStudy || std::string(argv[3]) == "mara_portrait";
    const std::string stem = (orbit || portrait) ? "meshes" : argv[3], out = argv[4];
    TexturePak textures;
    MeshPak pack;
    std::vector<SkyData> sky(1);
    const bool kit = stem == "woodland_kit";
    const bool cast = stem == "meshes";  // packed character inspection stage
    std::vector<const char*> actors = {"mara", "hobb", "rook"};
    if (argc > 5) {
        if (!cast || portrait) return fail("actor selection requires meshes or meshes_turntable");
        actors.assign(argv+5, argv+argc);
    }
    const Biome& plains = biomes().at(biomeIndex(kit ? "forest" : "plains"));
    AssetSource::setDirectory(argv[1]);
    if (!textures.load("textures.pak") || !sky[0].load("sky_" + plains.sky + ".sky"))
        return fail("stock textures or sky missing");
    AssetSource::setDirectory(argv[2]);
    if (kit && !textures.append("woodland_kit_tex.pak")) return fail("kit atlas missing");
    if (!pack.load(stem + ".pak", textures, cast)) return fail("asset pack missing or invalid");
    if (cast && !pack.loadRigs("rig.json")) return fail("character rig missing");

    World stage;
    struct Tree { const char* variant; float x; };
    if (!kit && !cast) for (const auto& tree : {Tree{"fork", 4.85f}, Tree{"spire", -0.4f}, Tree{"clump", -4.30f}}) {
        const auto* mesh = pack.find(stem + "_" + tree.variant);
        if (!mesh || mesh->idx.empty() || mesh->cutout) return fail("expected an opaque birch mesh");
        appendMesh(stage.opaque, *mesh, Mat4::translation({tree.x, 0, 0}) * Mat4::rotY(PI));
    }
    if (cast) {
        for (const char* name : actors) {
            const auto* mesh = pack.find(name);
            const auto* rig = pack.rig(name);
            if (!mesh || mesh->idx.empty() || !rig) return fail("cast mesh or matching rig missing");
            World::Person person{};
            person.first = stage.characters.idx.size();
            person.count = mesh->idx.size();
            appendMesh(stage.characters, *mesh, Mat4::identity(), {1,1,1}, 1.f, rig);
            stage.people.push_back(person);
            std::printf("%s: %u triangles, y=[%.4f,%.4f]\n", name, person.count/3, mesh->lo.y, mesh->hi.y);
        }
    }
    const int grass = textures.find((kit || cast) ? "flat" : plains.groundA);
    if (grass < 0) return fail("stock terrain layer missing");
    for (int& layer : stage.terrainLayers) layer = grass;
    for (float& tile : stage.terrainTile) tile = plains.tileA;
    Geo ground;
    auto corner = [&](float x, float z) { ground.addVertex({x, 0, z}, {0, 1, 0}, {x, z}); };
    corner(-220, -220); corner(-220, 220); corner(220, 220); corner(220, -220);
    ground.tri(0, 1, 2); ground.tri(0, 2, 3);
    Material turf;
    turf.layer = grass;
    turf.metalness = 1.f;  // terrain stores the first splat weight in this byte
    turf.roughness = 0.f;
    ground.col.assign(4, (kit || cast) ? Vec3{.46f,.45f,.41f} : plains.tintA);
    stage.terrain.add(ground, Mat4::identity(), turf);
    stage.lo = {-220, -1, -220}; stage.hi = {220, 12, 220};
    World::sortCells(stage.opaque, stage.opaqueCells, World::kCell);
    World::sortCells(stage.terrain, stage.terrainCells, World::kCell);

    // EGL_PLATFORM=surfaceless selects the software CI runner's display.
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
    quality.anisotropy = 1.f;  // llvmpipe aniso mis-samples the constant UVs on vertex-colored assets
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
    const Vec3 eye{-2.1f, 4.6f, -18.3f}, target{0.55f, 4.5f, 0};
    const Vec3 closeEye{7.6f, 4.15f, -8.0f}, closeTarget{4.85f, 4.5f, 0};
    bool ok=true;
    if (cast) {
        int index = 0;
        for (const char* name : actors) {
            FrameParams::PersonPose pose{};
            pose.chunk = &stage;
            pose.index = index++;
            pose.head = pose.body = pose.breath = Mat4::identity();
            frame.people = {pose}; // LOD0, baked pose; no time-dependent rig/cloth motion
            std::string prefix = out + "/native-" + name;
            if (portrait) {
                ok = capture(renderer, frame, prefix+"-face.ppm", {0,1.48f,.85f}, {0,1.44f,0}, 30.f)
                  && capture(renderer, frame, prefix+"-three-quarter.ppm", {.50f,1.48f,.69f}, {0,1.44f,0}, 30.f)
                  && capture(renderer, frame, prefix+"-reverse.ppm", {-.50f,1.48f,.69f}, {0,1.44f,0}, 30.f)
                  && capture(renderer, frame, prefix+"-pony.ppm", {.52f,1.51f,-.64f}, {0,1.43f,-.03f}, 30.f)
                  && capture(renderer, frame, prefix+"-full.ppm", {0,.91f,3.45f}, {0,.82f,0}, 31.f);
                // Separate, explicitly labelled daylight diagnostic: face the same
                // plains sun toward the sitter instead of leaving the face backlit.
                // Do this on BOTH revisions, without touching exposure or shaders.
                a.sunAzimuth += PI;
                ok = ok && capture(renderer, frame, prefix+"-daylight.ppm", {0,1.48f,.85f}, {0,1.44f,0}, 30.f);
                if (ok && wardrobeStudy) {
                    ok = capture(renderer, frame, prefix+"-studio.ppm", {0,.91f,3.45f}, {0,.82f,0}, 31.f)
                      && capture(renderer, frame, prefix+"-outfit-turn.ppm", {1.66f,.98f,2.97f}, {0,.82f,0}, 31.f)
                      && capture(renderer, frame, prefix+"-outfit-back.ppm", {-1.54f,.98f,-3.04f}, {0,.82f,0}, 31.f);
                }
                if (ok && fitStudy) {
                    // Inspect the transferred wrists and elbows under the actual packed rig.
                    // Same pivots/pose on both packs; no pose, physics or shader changes in-game.
                    Mat4 local[RIG_SLOTS];
                    for (auto& m : local) m = Mat4::identity();
                    local[RIG_UPPERARM_L] = Mat4::rotZ(.33f) * Mat4::rotX(-.35f);
                    local[RIG_FOREARM_L] = Mat4::rotX(-.78f);
                    local[RIG_UPPERARM_R] = Mat4::rotX(.22f);
                    local[RIG_FOREARM_R] = Mat4::rotX(-.30f);
                    evalRig(*pack.rig(name), local, frame.people[0].rig);
                    frame.people[0].rigOn = true;
                    ok = capture(renderer, frame, prefix+"-gesture.ppm", {.40f,1.05f,2.8f}, {0,.91f,0}, 34.f);
                    if (ok && wardrobeStudy) {
                        local[RIG_THIGH_L] = Mat4::rotX(-.30f);
                        local[RIG_SHIN_L] = Mat4::rotX(.48f);
                        local[RIG_THIGH_R] = Mat4::rotX(.22f);
                        evalRig(*pack.rig(name), local, frame.people[0].rig);
                        ok = capture(renderer, frame, prefix+"-stride.ppm", {1.09f,.91f,3.25f}, {0,.82f,0}, 31.f);
                    }
                }
                break;  // first person on the stage is Mara
            }
            if (orbit) {
                for (int step = 0; ok && step < 8; ++step) {
                    const float angle = step * PI * .25f;
                    ok = capture(renderer, frame, prefix+"-"+std::to_string(step*45)+".ppm",
                                 {3.45f*std::sin(angle), .91f, 3.45f*std::cos(angle)}, {0,.82f,0}, 31.f);
                }
                if (!ok) break;
                continue;
            }
            if (argc > 5) {
                // Frame the eyes relative to the neck so short and tall actors share the camera.
                const auto* rig = pack.rig(name);
                const int head = rig->find("head");
                if (head < 0) return fail("actor has no head");
                const float y = rig->parts[head].pivot.y + .13f;
                a.sunAzimuth += PI;
                ok = capture(renderer, frame, prefix+"-face.ppm", {0,y+.04f,.87f}, {0,y,0}, 30.f)
                  && capture(renderer, frame, prefix+"-turn.ppm", {.56f,y+.04f,.68f}, {0,y,0}, 30.f)
                  && capture(renderer, frame, prefix+"-front.ppm", {0,.94f,3.58f}, {0,.87f,0}, 31.f)
                  && capture(renderer, frame, prefix+"-back.ppm", {-1.65f,.98f,-3.17f}, {0,.87f,0}, 31.f);
                a.sunAzimuth -= PI;
                if (!ok) break;
                continue;
            }
            ok = capture(renderer, frame, prefix+"-front.ppm", {0,.91f,3.45f}, {0,.82f,0}, 31.f)
              && capture(renderer, frame, prefix+"-back.ppm", {-1.95f,1.06f,-2.85f}, {0,.82f,0}, 31.f)
              && capture(renderer, frame, prefix+"-face.ppm", {0,1.48f,.85f}, {0,1.44f,0}, 30.f);
            if (!ok) break;
        }
    } else if(kit) {
        for(int i=0;i<9 && ok;++i) {
            renderer.removeChunk(stage); stage.opaque={}; stage.foliage={};
            const auto* mesh=pack.find("kit_near_"+std::to_string(i)); if(!mesh) return fail("missing specimen");
            auto& dst=(i==3 || i==4 || i==5 || i==8)?stage.foliage:stage.opaque;
            appendMesh(dst,*mesh,Mat4::identity());
            World::sortCells(stage.opaque,stage.opaqueCells,16);World::sortCells(stage.foliage,stage.foliageCells,16);
            renderer.addChunk(stage); renderer.invalidateShadows();
            Vec3 target=(mesh->lo+mesh->hi)*.5f, extent=mesh->hi-mesh->lo;
            float reach=std::max({extent.x,extent.y*1.48f,extent.z*.75f});
            Vec3 dir=normalize(Vec3{-.69f,.67f,1.24f});  // display side (+Blender Y); exposes the chipped face and open log mouth
            ok=capture(renderer,frame,out+"/specimen-"+std::to_string(i)+".ppm",target+dir*(reach*1.86f),target,29.f)
              && capture(renderer,frame,out+"/reverse-"+std::to_string(i)+".ppm",target+Vec3{.65f,.47f,-1.14f}*(reach*1.32f),target,29.f);
        }
    } else {
        ok = capture(renderer, frame, out + "/birch_native.ppm", eye, target, 38.f)
          && capture(renderer, frame, out + "/birch_native_detail.ppm", closeEye, closeTarget, 39.f)
          && capture(renderer, frame, out + "/birch_native_unlit.ppm", eye, target, 38.f, DBG_FLAT_SHADING);
    }
    renderer.clearChunks();
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, context);
    eglDestroySurface(display, surface);
    eglTerminate(display);
    return ok ? 0 : fail("capture failed");
}
