#pragma once
#include <vector>

#include "assets.h"
#include "combat.h"
#include "platform.h"
#include "world.h"

namespace ash {

// The sun's azimuth at solar noon (it sets behind the far end of the village road). The day/night
// arc in Engine::updateAtmosphere centres the sun's daily sweep on this; defined in renderer.cpp.
extern const float kSunAzimuth;

struct PointVertex {
    float x, y, z, size;
    uint8_t r, g, b, a;   // display-space colour, straight alpha
    uint8_t mode, pad0, pad1, pad2;  // 0 alpha-blended (smoke, ash), 1 additive (embers, fireflies)
};
static_assert(sizeof(PointVertex) == 24, "point layout");

// Rain streak vertex (GL_LINES): display-space colour, straight alpha.
struct LineVertex {
    float x, y, z;
    uint8_t r, g, b, a;
};
static_assert(sizeof(LineVertex) == 16, "line layout");

// A four-float vector, for the grass's uniform-style state (math.h has no Vec4; this is the only
// user). Aggregate-initialisable and contiguous so it can be uploaded straight as a uniform array.
struct Vec4 {
    float x = 0, y = 0, z = 0, w = 0;
};
static_assert(sizeof(Vec4) == 16, "vec4 layout");

struct Quality {
    int shadowSize = 2048;
    float anisotropy = 4.f;
    int shadowTaps = 4;        // 0: no shadows at all (the shadow map isn't drawn either)
    bool normalMaps = true;
    bool outlines = true;  // ink outlines on buildings and props (characters always have them)
    float clutterScale = 1.f;  // scales every grass / clutter cull distance (clutter LOD)
    float grassFar = 48.f;     // metres: blade grass is microgeometry, so its cull distance is the fill budget
    bool fxaa = true;          // the anti-aliasing half of the post pass
    bool shafts = true;        // screen-space sun shafts (the other half)
    // Resolution. The window may be larger than the scene: the scene is then drawn at renderShort
    // (its short side, in pixels; 0 = the window's) and upscaled to the window in one more pass.
    int renderShort = 0;
    int upscaler = 1;          // that pass: 0 bilinear, 1 SGSR (edge-adaptive)
    // GPU grass ring (plan §5.2): instance counts per layer and the blade-width multiplier - the
    // source's less(share, wide): fewer blades, each wider. These are the BALANCED tier; the HIGH
    // tier is what the seed buffers in init() are sized for (60k/180k/12k), so per-tier wiring (in
    // Engine::qualityFor, plan §5.2) must keep the values at or below those caps. Changing either
    // needs no re-upload: the draw count and uSize.x just shrink.
    int grassNear = 36000, grassFarInst = 100000, flowerInst = 7000;
    float grassWide = 1.3f;
    // Dynamic resolution: > 0 keeps GPU time inside this frame rate by drawing the scene smaller
    // (down to dynMin of renderShort) when it can't, measured with GPU timer queries.
    int dynFps = 0;
    float dynMin = 0.65f;
};

// Bits for FrameParams::debug: each one removes a single cost so it can be measured on device.
enum DebugFlags : int {
    DBG_NO_PARTICLES = 1,    // smoke, embers, fireflies
    DBG_SMALL_POINTS = 2,    // cap gl_PointSize at 32 px instead of 90
    DBG_NO_GLOWS = 4,        // additive halos and ground light pools
    DBG_NO_POINT_LIGHTS = 8, // fire + lantern lights skipped in the lit shader
    DBG_NO_DECALS = 16,      // blended path decal
    DBG_NO_FLAMES = 32,      // additive flame cones
    DBG_NO_SPECULAR = 64,    // lit shader: skip GGX specular (sun and point lights)
    DBG_ONE_SHADOW_TAP = 128,// lit shader: 1 PCF tap instead of 4
    DBG_NO_SHADOWS = 256,    // lit shader: no shadow map lookups at all
    DBG_NO_FOLIAGE = 512,    // skip the cutout batch (leaves, needles, grass, ferns)
    DBG_NO_OUTLINES = 1024,  // skip every ink-outline pass (characters and buildings)
    DBG_NO_TERRAIN = 2048,   // skip the splat ground
    DBG_NO_CHARACTERS = 4096,// skip the NPC and the people
    DBG_NO_SLASH = 8192,     // skip the white slash-echo arcs
    DBG_FLAT_SHADING = 8192, // lit shader: texture x vertex colour only (no lighting, fog, grade)
    DBG_NO_SKY = 16384,      // skip the sky dome
    DBG_NO_SORT = 32768,     // cells in storage order instead of near-to-far rings
    DBG_NO_PREPASS = 65536,  // foliage without its depth prepass (every stacked card fully shaded)
    DBG_NO_WATER = 131072,   // skip lakes and rivers
    DBG_NO_TONEMAP = 262144, // lit shader: skip vignette, grade and ACES (straight sqrt encode)
    DBG_NO_POST = 524288,    // copy the scene to the window instead of the FXAA + sun shaft pass
    DBG_NO_SOFT = 1048576,   // skip the soft-chest sim; the static mesh draws the region (perf A/B)
    DBG_SOFT_ONLY = 2097152, // test lab: flat background, only the streamed dynamic batch (the chest region)
    DBG_NO_CLOTH = 4194304,  // skip the garment sim; the static mesh draws the clothes (perf A/B)
    DBG_GRASS_RING = 8388608,  // draw the CPU-built near ring instead of the GPU ring (perf A/B); it
                               // also re-enables the ring's worker build, so the flag pays the old cost
};

// The full characters are ~35k triangles: worth it face to face (talking happens within ~4 m), not
// across a square, where five or six of them were most of a town frame.
constexpr float kCharacterLodDistance = 6.f;  // metres: beyond, characters draw their _lod1 mesh (~12k tris)
constexpr float kCharacterLod2Distance = 18.f;// ...and beyond this their _lod2 (~3.7k tris, static tail)
constexpr float kCharacterInkDistance = 18.f; // metres: beyond, no ink outline (a sub-pixel line there)
// Which version of a character to draw at this distance: 0 full, 1 _lod1, 2 _lod2.
inline int characterLevel(float d) { return d > kCharacterLod2Distance ? 2 : d > kCharacterLodDistance ? 1 : 0; }
constexpr float kGrassFar = 48.f;             // metres: the farthest any grass or fern clump reaches (thins out from 16 m)
constexpr float kClutterFar = 72.f;           // metres: the farthest any clutter instance reaches

// The light and air of where you are: the engine blends every biome's settings by how much of each is
// around the camera, so walking from the plains into the wastes slowly turns the sky red.
struct Atmosphere {
    int skyA = 0, skyB = 0;      // sky textures (see setSkies); B fades in over A by skyMix
    float skyMix = 0;
    float skyScaleA = 1, skyScaleB = 1, skyLiftA = 0.08f, skyLiftB = 0.08f;  // lift in radians
    float sunElevation = 0.6f;   // radians; set by the day/night arc in updateAtmosphere
    float sunAzimuth = -2.0525f; // radians; == kSunAzimuth at solar noon, swings +-kSunSweep by hour
    Vec3 sunColor{3.f, 2.6f, 2.2f};  // colour * intensity
    float ambientSky = 1.3f, ambientGround = 0.5f;
    Vec3 groundBounce{0.24f, 0.19f, 0.14f};
    Vec3 fogTint{1, 1, 1};
    float exposure = 1.3f;
    Vec3 grade{1, 1, 1};
    float toon = 1;
    Vec3 waterShallow{0.30f, 0.62f, 0.60f}, waterDeep{0.05f, 0.20f, 0.32f};
    // The world is streamed in 9 x 9 chunks, so it is guaranteed to exist out to 256 m. Haze has to
    // end inside that or you see the ground stop; it starts late enough that the midground is clear.
    float hazeStart = 190, hazeEnd = 245;  // metres: distance haze, hiding where the world stops
    float skySat = 1;                      // sky and horizon-haze saturation (Biome::skySat)
};

struct FrameParams {
    Mat4 view, proj;
    Vec3 camPos, camRight, camUp;
    float time = 0;
    Atmosphere atmos;
    // the two point lights (nearest fires / lanterns); radius 0 = off
    struct PointLight { Vec3 pos, color; float radius = 0; };
    PointLight lights[2];
    float fireGlow = 1, lanternGlow = 1;  // halo multipliers
    // flames and glowing embers drawn at the nearest fires
    struct FireFx { Mat4 ember, flames[3]; };
    std::vector<FireFx> fires;
    // people to draw: which chunk, which of its people, and their pose
    // tail / soft: their living tail / chest is in tailVerts (so the batch's static ones are left out)
    struct PersonPose {
        const World* chunk = nullptr; int index = 0; Mat4 body, head, breath;
        Mat4 rig[16];
        bool rigOn = false;
        bool tail = false, soft = false, cloth = false;
        int level = 0;      // characterLevel() of its distance, picked once so engine and renderer agree
        float dist = 0;     // metres from the camera
    };
    std::vector<PersonPose> people;
    // One duel. World-space base-to-tip spans from swordPose(); radius 0 hides a blade.
    Capsule playerBlade{}, enemyBlade{};
    // slash echoes: the recent blade spans of a live swing, newest first (world space; the
    // player's are pulled through the first-person viewmodel mapping when drawn). Age counts
    // down from 10 ticks; 0 marks an empty slot. Radius 0 hides an echo.
    struct SlashEcho { Capsule span[Combatant::kTrailSamples]; float age[Combatant::kTrailSamples]; };
    SlashEcho playerEcho{}, enemyEcho{};
    Vec3 enemyCombatHead{};      // world-space head anchor; the marker sits a little above this
    float enemyPosture = -1.f;   // < 0 hides the bar; 0..1 fills it (1 = bright red)
    float enemyPeril = 0.f;      // > 0 flashes the windup marker (strength 0..1)
    // the player's horse: one mesh, drawn wherever it stands (it is not part of any chunk)
    bool mount = false, mountRigOn = false;
    Mat4 mountModel;
    Mat4 mountRig[16];
    // the living tails and chest regions of the people above, skinned this frame (world space)
    const std::vector<Vertex>* tailVerts = nullptr;
    const std::vector<uint32_t>* tailIdx = nullptr;
    const std::vector<PointVertex>* particles = nullptr;
    const std::vector<LineVertex>* rain = nullptr;  // streaks, two vertices each
    const std::vector<LineVertex>* creatures = nullptr;  // birds, insects, leaves: flat triangles
    // weather: overcast dims the sun and greys the sky, wet darkens the ground, flash = lightning
    float overcast = 0, wet = 0, rainAmount = 0, flash = 0;
    // GPU grass (plan §3): the frame's ground state. push: xy pos, z radius, w strength - slot 0 is
    // the player, 1..3 are combat events (unused yet). wind: xy dir, z strength. scorch: x ash-pale,
    // y charred, z dried, w grass-gone. g1..g4: the meadow's greens (fresh, yellow, straw, lush) from
    // the biome blend. petal: the flower head colours, source order.
    Vec4 push[4];
    Vec4 wind{0.85f, 0.53f, 0.35f, 0};
    Vec4 scorch;
    Vec3 g1{0.34f, 0.70f, 0.23f}, g2{0.55f, 0.78f, 0.23f}, g3{0.81f, 0.82f, 0.35f}, g4{0.16f, 0.55f, 0.27f};
    Vec3 petal[5] = {{0.91f, 0.27f, 0.18f}, {0.25f, 0.44f, 0.90f}, {1.0f, 0.965f, 0.89f},
                     {0.97f, 0.81f, 0.16f}, {0.94f, 0.60f, 0.78f}};
    int debug = 0;  // DebugFlags
};

class Renderer {
public:
    // Creates programs, texture arrays and procedural effect meshes on every new GL context.
    bool init(const TexturePak& tex, const Quality& q);
    // Uploads every sky (indexed by Atmosphere::skyA / skyB).
    void setSkies(const std::vector<SkyData>& skies);
    // Uploads a built chunk; the World must stay alive (and unchanged) until removeChunk.
    // replacing: the same chunk at another detail level took the place of one just removed. Its shadow
    // casters are near enough the same, so that doesn't redraw the shadow map.
    void addChunk(const World& w, bool replacing = false);
    void removeChunk(const World& w);
    void clearChunks();
    // Dense player-centred grass ring, drawn opaque with the blade batches (see buildGrassRing).
    // `cells` are mb sorted by World::sortCells (4 m); the caller does that off the GL thread.
    void setNearGrass(MeshBuilder& mb, std::vector<World::Cell>&& cells);
    // GPU grass (plan §2.3/§6): uploads one baked ground rect (bakeGrassGround) into the immutable
    // kind/height textures and records the rect's world origin for the shaders' uGrassMap. Called
    // on the GL thread from where setNearGrass was, at the bake's own coarser cadence.
    void setGrassGround(const uint8_t* kind, const float* height, float x0, float z0, uint32_t gen);
    // Uploads the riding horse once; the engine places it every frame through FrameParams::mountModel.
    void setMount(const MeshBuilder& mb);
    void resize(int w, int h);
    void setQuality(const Quality& q);
    void render(const FrameParams& f);
    bool msaa() const { return samples_ > 1; }
    void setTarget(GLuint fbo);
    // The shadow map follows the camera; call when nearby chunks change so it's redrawn.
    void invalidateShadows() { shadowDirty_ = true; }
    // A/B for the GPU grass: true draws the old CPU-built near ring (setNearGrass) instead of the
    // instanced ring. Both at once would double the near-field grass, so it's one or the other.
    void setGrassRing(bool on) { useGrassRing_ = on; }
    size_t chunkCount() const { return chunks_.size(); }

private:
    struct Batch {
        GLuint vao = 0, vbo = 0, ibo = 0;
        GLsizei count = 0;
        GLsizei instances = 0;   // 0: a plain (non-instanced) draw; > 0: glDrawElementsInstanced
        GLuint seedVbo = 0;      // instanced only: the per-instance seed attribute (divisor 1)
        GLenum indexType = GL_UNSIGNED_INT;
    };
    struct LitProgram {
        GLuint id = 0;
        GLint viewProj, model, model2, nrmMat, nrmMat2, skin, breath, rig, rigOn, fade, push, shadowVP, time, cam, sunDir,
            sunCol, hemiSky, hemiGround, plPos, plCol, fogCol, fogSunCol, skySunDir, shadowTexel, mode, fxAlpha,
            exposure, grade, invRes, tex, nrm, shadow, debug, shadowTaps, normalMap, terrain, terrainL, terrainT, haze,
            glowCol, toon, outline, weather;
    };
    struct ChunkGpu {
        const World* w = nullptr;
        Batch opaque, foliage, grass, blades, clutter, clutterCut, terrain, water, decals, characters, halos, pools;
        bool terrainMatte = false;  // all four ground layers are rough: the terrain can't reach specular
        float dist = 0;  // to the camera this frame (near-to-far order)
    };

    Batch nearGrass_;                  // player-centred dense grass ring
    Batch mount_;                      // the riding horse
    std::vector<World::Cell> nearCells_;
    std::vector<uint16_t> idx16_;      // uploadMesh scratch (16-bit index copy)
    // ---- GPU grass (plan §1-§4) ----
    // Static instanced geometry, built once in init(): near/far blade strips, flower stems, head
    // quads, each with its own fixed seed field. Drawing fewer instances or wider blades is the
    // whole of quality scaling (the source's less()).
    Batch grassNear_, grassFar_, flowerStems_, flowerHeads_;
    GLuint grassKindTex_ = 0, grassHeightTex_ = 0;  // immutable 192^2 RGBA8 + R16F, per plan §2.2
    Vec4 grassMap_;                   // the baked rect: x0, z0, 1/size, size (world metres)
    bool grassReady_ = false;         // a bake has been uploaded (until then nothing grows)
    bool useGrassRing_ = false;       // A/B: draw the CPU-built near ring instead of the GPU ring
    // the standalone programs: blades (near, full lighting), far blades (GRASS_CHEAP), stems
    // (both blade programs and stems draw with the grass FS), heads
    struct GrassProg {
        GLuint id = 0;
        GLint viewProj = -1, view = -1, proj = -1, cam = -1, time = -1, tile = -1, fade = -1, size = -1,
              push = -1, wind = -1, scorch = -1, map = -1, kind = -1, height = -1, sunDir = -1,
              sunCol = -1, hemiSky = -1, hemiGround = -1, g1 = -1, g2 = -1, g3 = -1, g4 = -1,
              frost = -1, ash = -1, weather = -1, shadowVP = -1, shadowTaps = -1, shadow = -1,
              toon = -1, plPos = -1, plCol = -1, petal = -1, haze = -1, fogCol = -1, fogSunCol = -1,
              skySunDir = -1, exposure = -1, grade = -1, invRes = -1;
    };
    GrassProg gp_{}, gpFar_{}, fstem_{}, fhead_{};
    // gpFar_ is the far layer: the same kGrassVS source compiled with GRASS_CHEAP, which swaps
    // bladeLit for the source's shadowless, lampless variant so the meadow's mass of blades
    // costs near the source's per-vertex budget.
    // Sets every uniform the four programs share (locations are -1 where a program optimized it
    // out; those uploads are silently ignored). Per-layer uTile/uFade/uSize are set by drawGrass.
    void setGrassFrame(const GrassProg& p, const FrameParams& f, const Mat4& viewProj);
    Batch uploadInstanced(const Vertex* v, int vCount, const uint32_t* idx, int iCount,
                          const float* seeds, int instanceCount);
    void drawInstanced(const Batch& b);
    // The ring itself: near + far blade layers and the stems, opaque and per-vertex lit (called
    // where the old near ring drew); drawGrassHeads is its transparent tail (before the decals).
    void drawGrass(const FrameParams& f);
    void drawGrassHeads(const FrameParams& f);
    // modes 0-8 (see the lit shader), then the specialised extras: blades and characters
    static constexpr int kBladeMode = 9;
    // characters (skinned: head weight + breathing), lit and ink; everything else is compiled without
    static constexpr int kCharMode = 10, kCharInkMode = 11;
    // terrain whose ground layers are all too rough for specular: the same shader with the GGX compiled
    // out. Specular is a branch, but registers are sized for it anyway (47 vs 31 on Mali-G52, which is
    // half vs full occupancy), and the ground covers most of the screen.
    static constexpr int kTerrainMatteMode = 12;
    static constexpr int kLitModes = 13;
    bool buildLit(int debug);
    int litDebug_ = 0, litShadowTaps_ = -1;
    bool litNormalMaps_ = false;
    bool litCel_ = true;  // the programs have uToon = 1 baked in (every biome is fully cel-lit)
    // per texture layer: its alpha (roughness) never drops below 0.75 in any mip, so nothing drawn
    // with it alone takes the specular branch
    std::vector<uint8_t> layerMatte_;
    LitProgram litVar_[kLitModes];
    int litCur_ = -1;
    unsigned frameNo_ = 0, litStamp_[kLitModes] = {};
    const FrameParams* frame_ = nullptr;
    float toonV_ = 1.f, outlineV_ = 0.f, fadeV_[2] = {0.f, 0.f}, fxAlphaV_ = 1.f, pushV_ = 0.f;
    int skinV_ = 0;
    void useLit(int mode);
    void frameUniforms();
    void otherProgram(GLuint p) { glUseProgram(p); litCur_ = -1; }
    void setToon(float v) { toonV_ = v; if (litCur_ >= 0) glUniform1f(lit_.toon, v); }
    void setOutline(float v) { outlineV_ = v; if (litCur_ >= 0) glUniform1f(lit_.outline, v); }
    // Ink is authored in screen pixels: uOutline is a world width per metre of depth, so it has to be
    // rescaled by the render height and the current fov. A fixed 0.0011 gave ~1 px at 1080p but
    // ~0.55 px at 600p, where the line breaks into dots.
    float inkWidth(float pixels, const FrameParams& f) const { return pixels * 2.f / (sceneH_ * f.proj.m[5]); }
    void setFade(float a, float b) { fadeV_[0] = a; fadeV_[1] = b; if (litCur_ >= 0) glUniform2f(lit_.fade, a, b); }
    void setPush(float v) { pushV_ = v; if (litCur_ >= 0) glUniform1f(lit_.push, v); }
    void setSkin(int v) { skinV_ = v; if (litCur_ >= 0) glUniform1i(lit_.skin, v); }
    void setFxAlpha(float v) { fxAlphaV_ = v; if (litCur_ >= 0) glUniform1f(lit_.fxAlpha, v); }

    Batch uploadMesh(const MeshBuilder& mb);
    Batch uploadGlow(const std::vector<GlowVertex>& v, const std::vector<uint16_t>& idx);
    void freeBatch(Batch& b);
    void freeChunk(ChunkGpu& c);
    void makeShadowTarget();
    void renderShadows(Vec3 centre);
    void drawLit(const Batch& b, const Mat4& model, int mode, GLsizei first = 0, GLsizei count = -1);
    void drawShadowCaster(GLint modelLoc, const Batch& b, const Mat4& model, GLsizei first = 0, GLsizei count = -1);
    // a static batch into the shadow map: only the cells whose bounds land on the map
    void drawShadowCells(const Batch& b, const std::vector<World::Cell>& cells);
    bool onShadowMap(Vec3 lo, Vec3 hi) const;
    GLint activeShadowModel_ = -1;  // the model uniform of the shadow program in use
    void drawCharacters(const FrameParams& f, bool outline);
    void drawSword(const FrameParams& f, const Mat4& viewProj, const Capsule& blade, bool player);
    void drawSlashEcho(const FrameParams& f, const Mat4& viewProj, const FrameParams::SlashEcho& echo, bool player);
    void drawCombatMarker(const FrameParams& f, const Mat4& viewProj);
    // Draws the cells of a static batch that intersect the view frustum (and, if maxDist > 0, lie
    // within maxDist of the camera); visible neighbours merge into one draw call.
    void drawCells(const Batch& b, const std::vector<World::Cell>& cells, int mode, float maxDist = 0,
                   bool shadowed = true);
    bool visible(Vec3 lo, Vec3 hi) const;
    void lighting(const Atmosphere& a);
public:
    int drawCalls() const { return draws_; }
    // this frame: triangles submitted (each pass counts), triangles drawn into the shadow map (0 when it
    // wasn't redrawn), and how many times the shadow map has been redrawn so far
    int triangles() const { return tris_; }
    int shadowTriangles() const { return shadowTris_; }
    int shadowRenders() const { return shadowRenders_; }
    // triangles per category this frame: opaque, clutter, terrain, foliage, clutterCut, grass, characters, other
    int catTris[8] = {};
private:
    int draws_ = 0, tris_ = 0, shadowTris_ = 0, shadowRenders_ = 0;
    int debug_ = 0;
    float frustum_[6][4] = {};  // view-frustum planes (xyz normal pointing in, w offset), set per frame
    Vec3 camPos_;

    LitProgram lit_{};
    GLuint shadowProg_ = 0, shadowCutProg_ = 0, skyProg_ = 0, glowProg_ = 0, particleProg_ = 0, waterProg_ = 0,
           lineProg_ = 0;
    struct {
        GLint viewProj, tex, nrm, sky, ripple, time, cam, sunDir, sunCol, hemiSky, shallow, deep, skyRot, skyLift,
            skyScale, overcast, weather, exposure, grade, invRes, haze, fogCol;
    } wt_{};
    struct {
        GLuint id = 0;
        GLint vp, model, normal, cam, sunDir, sun, ambient, fog, fogColor, cue, exposure, grade, invRes;
    } swordProg_{};
    struct {
        GLuint id = 0;
        GLint anchor, sizes, cue;
    } combatMark_{};
    GLint lnVP_ = -1, skyOvercast_ = -1, skyFlash_ = -1;
    GLuint lineVao_ = 0, lineVbo_ = 0;
    size_t lineCap_ = 0;
    std::vector<LineVertex> echoVerts_;  // slash-echo ribbon scratch, rebuilt per frame
    GLint shLightVP_ = -1, shModel_ = -1, scLightVP_ = -1, scModel_ = -1, scTex_ = -1;
    GLint skySat_ = -1, skyVPR_ = -1, skyRot_ = -1, skyLift_ = -1, skyScale_ = -1, skySun_ = -1, skyDisc_ = -1, skyFog_ = -1,
          skyFogSun_ = -1, skyExposure_ = -1, skyGrade_ = -1, skyInvRes_ = -1, skyTex2_ = -1, skyPrm2_ = -1, skyMix_ = -1,
          skyTex1_ = -1;
    GLint glVP_ = -1, glCam_ = -1, glRight_ = -1, glUp_ = -1, glFlick_ = -1;
    GLint ptVP_ = -1, ptScale_ = -1, ptFog_ = -1, ptTex_ = -1, ptMaxSize_ = -1, ptSoft_ = -1;

    std::vector<ChunkGpu> chunks_;
    std::vector<ChunkGpu*> order_;  // this frame's chunks, near to far
    // Cells are stored in world-grid order; the colour passes sort this per draw so early-Z sees
    // near surfaces first instead of shading every building behind them.
    std::vector<std::pair<float, const World::Cell*>> cellOrder_;
    Batch ember_, flames_[3], skyDome_, sword_, swordSleeve_;
    GLsizei bareSwordCount_ = 0;  // index count before the first-person hand
    Batch tails_;  // streamed every frame
    size_t tailVCap_ = 0, tailICap_ = 0;
    void streamTails(const FrameParams& f);
    GLuint particleVao_ = 0, particleVbo_ = 0;
    size_t particleCap_ = 0;

    struct Sky { GLuint tex = 0; float rotation = 0, sunElevation = 0; Vec3 zenith, horizon; };
    std::vector<Sky> skies_;
    GLuint texArray_ = 0, nrmArray_ = 0, shadowTex_ = 0, shadowFbo_ = 0;
    Mat4 shadowVP_{}, lightVP_{};
    Vec3 shadowCentre_{1e9f, 0, 1e9f}, shadowSun_;
    bool shadowDirty_ = true;
    Quality quality_{};
    int softLayer_ = 0, rippleLayer_ = 0;

    // this frame's lighting, from the atmosphere and the skies
    Vec3 sunDir_, skySunDir_, sunCol_, hemiSky_, hemiGround_, fogCol_, fogSunCol_, sunDisc_;
    float skyLum_ = 0.5f;
    Atmosphere atmos_;
    // this frame's light after the weather (overcast, lightning)
    Vec3 curSun_, curHemiSky_, storm_;

    int width_ = 1, height_ = 1, samples_ = 0;
    bool hasAniso_ = false;
    bool isMali_ = false;  // foliage: alpha test instead of the depth prepass (see render)
    GLuint target_ = 0;

    // FXAA: the scene renders to this buffer, then one fullscreen pass blends it into target_.
    // 4x MSAA costs ~40% of the frame with this much thin geometry and blades alias badly at 540p.
    GLuint sceneFbo_ = 0, sceneTex_ = 0, sceneDepth_ = 0;
    GLuint fxaaVao_ = 0;
    struct FxaaProg { GLuint id = 0; GLint tex = -1, texel = -1, uvScale = -1, uvMax = -1, sun = -1, rayCol = -1, rays = -1; };
    FxaaProg fxaa_[2];  // [0] FXAA + shafts, [1] shafts only
    // Upscaling: the scene buffer is sceneMax (renderShort, or the window), this frame draws scene
    // (smaller under dynamic resolution); when that isn't the window, FXAA writes postTex_ at the
    // scene size and one more pass scales it up into the window.
    int sceneMaxW_ = 1, sceneMaxH_ = 1, sceneW_ = 1, sceneH_ = 1;
    GLuint postFbo_ = 0, postTex_ = 0;
    struct UpProg { GLuint id = 0; GLint src = -1, srcInfo = -1, srcScale = -1, invOut = -1; };
    UpProg up_[2];  // [0] bilinear, [1] SGSR
    bool hasGather_ = false;
    void updateSceneSize();
    void makeSceneTarget();
    void drawFxaa();
    void drawUpscale(GLuint tex, int texW, int texH);
    GLuint sceneTarget() const { return sceneFbo_ ? sceneFbo_ : target_; }
    // Dynamic resolution: GPU time per frame from GL_EXT_disjoint_timer_query (a few frames late),
    // or the frame interval where there is no timer.
    bool hasTimer_ = false;
    GLuint gpuQ_[4] = {};
    unsigned gpuQIssued_ = 0, gpuQRead_ = 0;
    float gpuMs_ = 0.f, frameMs_ = 0.f, dynScale_ = 1.f;
    int dynCalm_ = 0;
    double lastFrameT_ = 0;
    void dynamicResolution();
public:
    float gpuMs() const { return hasTimer_ ? gpuMs_ : -1.f; }
    float renderScale() const { return dynScale_; }
    int sceneWidth() const { return sceneW_; }
    int sceneHeight() const { return sceneH_; }
};

}  // namespace ash
