#pragma once
#include <atomic>
#include <memory>
#include <vector>

#include "assets.h"
#include "aurora.h"
#include "combat.h"
#include "platform.h"
#include "world.h"

namespace ash {

// The sun's azimuth at solar noon (it sets behind the far end of the village road). The day/night
// arc in Engine::updateAtmosphere centres the sun's daily sweep on this; defined in renderer.cpp.
extern const float kSunAzimuth;

// Footprint mask resolution; the snow shader samples the same size.
static constexpr int kSnowMaskRes = 256;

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

struct Quality {
    int shadowSize = 2048;
    float anisotropy = 4.f;
    int shadowTaps = 4;        // 0: no shadows at all (the shadow map isn't drawn either)
    bool normalMaps = true;
    bool procedural = false;   // procedural detail texture (CPU-generated, see proc_texture.*)
    bool displacement = false; // procedural-height relief baked into the CPU heightfield (needs procedural)
    bool fractal = false;  // recursive fractal tree geometry (HIGH only)
    bool alphaMasking = false; // AA smooth alpha-tested cutout edges (HIGH only)
    bool pcss = false;  // percentage-closer soft shadows: PCF radius grows with occluder distance (HIGH only)
    bool gtao = false;  // ground-truth ambient occlusion from the depth buffer (HIGH only)
    bool planarReflection = false;  // mirrored scene render for water surfaces (HIGH only)
    bool flowMap = false;  // river-direction flow map on water (HIGH only)
    bool outlines = true;  // ink outlines on buildings and props (characters always have them)
    float clutterScale = 1.f;  // scales every grass / clutter cull distance (clutter LOD)
    float grassFar = 48.f;     // metres: blade grass is microgeometry, so its cull distance is the fill budget
    bool fxaa = true;          // the anti-aliasing half of the post pass
    bool shafts = true;        // screen-space sun shafts (the other half)
    // Resolution. The window may be larger than the scene: the scene is then drawn at renderShort
    // (its short side, in pixels; 0 = the window's) and upscaled to the window in one more pass.
    int renderShort = 0;
    int upscaler = 1;          // that pass: 0 bilinear, 1 SGSR (edge-adaptive)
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
    DBG_NO_FOLIAGE = 512,    // skip both solid blades and cutout cards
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
    DBG_NO_BLADES = 1 << 23, // isolate the solid near-ring and chunk grass draws
    DBG_NO_CARDS = 1 << 24,  // isolate the two-sided cutout draws (canopy and ground cover)
    DBG_NO_CLOTH = 4194304,  // skip the garment sim; the static mesh draws the clothes (perf A/B)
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
    bool forestBudget=false;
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
    float playerDraw = -1.f;  // -1 hides the equipment, 0 seated in the scabbard, 1 ready
    // First-person swing feel, derived per frame from the live blade (see swipeInfo in
    // renderer.cpp): lagX/lagY sway the viewmodel hilt behind the cut, drop drives the
    // off-hand's sink + fade through the follow-through. Zero outside a swing.
    struct SwipeInfo { float lagX = 0, lagY = 0, drop = 0; bool active = false; };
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
    const std::vector<AuroraVertex>* aurora = nullptr;  // northern lights ribbons (world-space sky directions)
    float auroraStrength = 0;
    // footprint mask on snow (RGBA8, res x res): r = pressed depth, gb = slope, a = rim
    const uint8_t* snowMask = nullptr;
    uint32_t snowMaskVersion = 0;
    int snowMaskRes = 0;
    float snowCenterX = 0, snowCenterZ = 0, snowSpan = 10.24f, snowStrength = 0;
    // weather: overcast dims the sun and greys the sky, wet darkens the ground, flash = lightning
    float overcast = 0, wet = 0, rainAmount = 0, flash = 0;
    int debug = 0;  // DebugFlags
};

class Renderer {
public:
    // Creates GL resources on every new context. tex must stay alive and unchanged while normals are deferred.
    bool init(const TexturePak& tex, const Quality& q);
    // Uploads every sky (indexed by Atmosphere::skyA / skyB).
    void setSkies(const std::vector<SkyData>& skies);
    // Uploads a built chunk; the World must stay alive (and unchanged) until removeChunk.
    // replacing: the same chunk at another detail level took the place of one just removed. Its shadow
    // casters are near enough the same, so that doesn't redraw the shadow map.
    void removeChunk(const World& w);
    void clearChunks();
    // Dense player-centred grass ring, drawn opaque with the blade batches (see buildGrassRing).
    // `cells` are mb sorted by World::sortCells (4 m); the caller does that off the GL thread.
    void setNearGrass(MeshBuilder& mb, std::vector<World::Cell>&& cells);
    // Uploads the riding horse once; the engine places it every frame through FrameParams::mountModel.
    void setMount(const MeshBuilder& mb);
    void resize(int w, int h);
    void setQuality(const Quality& q);
    void render(const FrameParams& f);
    bool msaa() const { return samples_ > 1; }
    // `retiring` is the old World of a detail swap. The renderer owns it until the short
    // dithered handover ends, so both the old and new chunk stay valid for those frames.
    void addChunk(const World& w, bool replacing = false, std::unique_ptr<World> retiring = nullptr);
    // Dithered LOD variants: opaque (base 0) and the four cutout stages used by foliage.
    // Only these programs contain `discard`; the normal batches keep early-Z and FPK.
    static constexpr int kLodMode = 13, kLodCutAMode = 14, kLodCutTestMode = 15, kLodDepthMode = 16,
                         kLodCutPostMode = 17, kLodInkMode = 18, kLodBladeMode = 19,
                         kLodCharMode = 20, kLodCharInkMode = 21, kLodTerrainMode = 22,
                         kLodTerrainMatteMode = 23;
    static constexpr int kLitModes = 24;
    void setTarget(GLuint fbo);
    // The shadow map follows the camera; call when nearby chunks change so it's redrawn.
    void invalidateShadows() { shadowDirty_ = true; }
    size_t chunkCount() const { return chunks_.size(); }

private:
    struct Batch {
        GLuint vao = 0, vbo = 0, ibo = 0;
        GLsizei count = 0;
        GLenum indexType = GL_UNSIGNED_INT;
        const std::vector<uint32_t>* sourceIndices=nullptr; // owned by resident World or nearIndices_
        struct Selection { GLuint ibo=0; bool uploaded=false; unsigned stable=0; std::vector<uint32_t> key; };
        mutable Selection color,shadow;
    };
    struct LitProgram {
        GLuint id = 0;
        GLint viewProj, model, model2, nrmMat, nrmMat2, skin, breath, rig, rigOn, fade, push, lodAlpha, shadowVP, time,
            cam, sunDir, sunCol, hemiSky, hemiGround, plPos, plCol, fogCol, fogSunCol, skySunDir, shadowTexel, mode,
            fxAlpha, exposure, grade, invRes, tex, nrm, shadow, debug, shadowTaps, normalMap, terrain, terrainL, terrainT,
            haze, glowCol, toon, outline, weather, snowMask, snowRect, procTex, procNrm, dispCentre, pcssParams,
            shadowRaw, aoTex, aoParams;
    };
    struct ChunkGpu {
        const World* w = nullptr;
        Batch opaque, foliage, grass, blades, clutter, clutterCut, terrain, water, decals, characters, halos, pools, casters;
        World::TreeChoices treeLods;  // camera hysteresis; shared by colour, depth and shadow passes
        World::TreeBlend treeBlend{}; // dithered handover to the adjacent tier, set with treeLods
        bool terrainMatte = false;  // all four ground layers are rough: the terrain can't reach specular
        float dist = 0;  // to the camera this frame (near-to-far order)
        float swapStart = -1.f; // frame time of a detail swap; -1 = no swap handover
        float swapAlpha = 1.f;  // signed chunk-level dither: outgoing > 0, incoming < 0
    };
    struct RetiredChunk {
        ChunkGpu gpu;
        std::unique_ptr<const World> world;  // keeps Batch::sourceIndices and cells alive
        float start = 0;
    };

    Batch nearGrass_;                  // player-centred dense grass ring
    Batch mount_;                      // the riding horse
    std::vector<World::Cell> nearCells_;
    std::vector<uint32_t> nearIndices_, spanKey_, packed32_;
    std::vector<uint16_t> packed16_;
    std::vector<uint16_t> idx16_;      // uploadMesh scratch (16-bit index copy)
    // modes 0-8 (see the lit shader), then the specialised extras: blades and characters
    static constexpr int kBladeMode = 9;
    // characters (skinned: head weight + breathing), lit and ink; everything else is compiled without
    static constexpr int kCharMode = 10, kCharInkMode = 11;
    // terrain whose ground layers are all too rough for specular: the same shader with the GGX compiled
    // out. Specular is a branch, but registers are sized for it anyway (47 vs 31 on Mali-G52, which is
    // half vs full occupancy), and the ground covers most of the screen.
    static constexpr int kTerrainMatteMode = 12;
    bool buildLit(int debug);
    int litDebug_ = 0, litShadowTaps_ = -1;
    bool litNormalMaps_ = false;
    bool litProcedural_ = false;
    bool litPcss_ = false;  // Q_PCSS baked into the current lit set
    bool litGtao_ = false;  // Q_GTAO baked into the current lit set
    bool litCel_ = true;  // the programs have uToon = 1 baked in (every biome is fully cel-lit)
    bool litAlphaMask_ = false;  // Q_ALPHA_MASK baked into the current lit set (like litProcedural_)
    // per texture layer: its alpha (roughness) never drops below 0.75 in any mip, so nothing drawn
    // with it alone takes the specular branch
    std::vector<uint8_t> layerMatte_;
    LitProgram litVar_[kLitModes];
    int litCur_ = -1;
    unsigned frameNo_ = 0, litStamp_[kLitModes] = {};
    bool modelIsIdentity_[kLitModes] = {};
    const FrameParams* frame_ = nullptr;
    float toonV_ = 1.f, outlineV_ = 0.f, fadeV_[2] = {0.f, 0.f}, fxAlphaV_ = 1.f, pushV_ = 0.f,
          lodAlphaV_ = 1.f;
    int skinV_ = 0;
    void useLit(int mode);
    void frameUniforms();
    bool buildShadowProgram();  // link the plain shadow program
    bool buildShadowCutProgram();  // link the cutout caster (Q_ALPHA_MASK baked in)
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
    // >= 0: keep that fraction of pixels; < 0: keep the complementary fraction (so the two
    // tiers of a crossfade tile exactly). Only the dither variants bind this uniform.
    void setLodAlpha(float v) { lodAlphaV_ = v; if (litCur_ >= 0 && lit_.lodAlpha >= 0) glUniform1f(lit_.lodAlpha, v); }

    Batch uploadMesh(const MeshBuilder& mb);
    Batch uploadGlow(const std::vector<GlowVertex>& v, const std::vector<uint16_t>& idx);
    void freeBatch(Batch& b);
    bool drawSelection(const Batch&,Batch::Selection&,bool shadow,bool shadowed,int nearCount);
    bool budgetFrame_=false;
    float shadowReach() const { return budgetFrame_ ? 24.f : 46.f; }
    int apiCalls_=0,apiTris_=0,shadowCalls_=0,uploadBytes_=0;
    void issueElements(GLenum mode,GLsizei count,GLenum type,const void* ptr) {glDrawElements(mode,count,type,ptr);++apiCalls_;if(mode==GL_TRIANGLES)apiTris_+=count/3;}
    void issueArrays(GLenum mode,GLint first,GLsizei count) {glDrawArrays(mode,first,count);++apiCalls_;if(mode==GL_TRIANGLES)apiTris_+=count/3;}
    void freeChunk(ChunkGpu& c);
    void makeShadowTarget();
    void renderShadows(Vec3 centre);
    void drawLit(const Batch& b, const Mat4& model, int mode, GLsizei first = 0, GLsizei count = -1);
    void drawShadowCaster(GLint modelLoc, const Batch& b, const Mat4& model, GLsizei first = 0, GLsizei count = -1);
    // a static batch into the shadow map: only the cells whose bounds land on the map
    void drawShadowCells(const Batch& b, const std::vector<World::Cell>& cells, const World::TreeChoices* trees = nullptr);
    bool onShadowMap(Vec3 lo, Vec3 hi) const;
    GLint activeShadowModel_ = -1;  // the model uniform of the shadow program in use
    void drawCharacters(const FrameParams& f, bool outline);
    void drawSword(const FrameParams& f, const Mat4& viewProj, const Capsule& blade, bool player);
    void drawSlashEcho(const FrameParams& f, const Mat4& viewProj, const FrameParams::SlashEcho& echo, bool player);
    void drawCombatMarker(const FrameParams& f, const Mat4& viewProj);
    // Draws the cells of a static batch that intersect the view frustum (and, if maxDist > 0, lie
    // within maxDist of the camera); visible neighbours merge into one draw call.
    void drawCells(const Batch& b, const std::vector<World::Cell>& cells, int mode, float maxDist = 0,
                   bool shadowed = true, const World::TreeChoices* trees = nullptr,
                   const World::TreeBlend* blend = nullptr, int lodPass = 0, float chunkAlpha = 1.f);
    bool visible(Vec3 lo, Vec3 hi) const;
    void lighting(const Atmosphere& a);
public:
    int drawCalls() const { return draws_; }
    std::string budgetStats() const;
    // this frame: triangles submitted (each pass counts), triangles drawn into the shadow map (0 when it
    // wasn't redrawn), and how many times the shadow map has been redrawn so far
    int triangles() const { return tris_; }
    int shadowTriangles() const { return shadowTris_; }
    int shadowRenders() const { return shadowRenders_; }
    // triangles per category this frame: opaque, clutter, terrain, foliage, clutterCut, grass, characters, other
    int catTris[8] = {};
    std::atomic<unsigned> forestModels[3]{};  // published to the phone report thread; not a visibility count
private:
    int draws_ = 0, tris_ = 0, shadowTris_ = 0, shadowRenders_ = 0;
    int debug_ = 0;
    float frustum_[6][4] = {};  // view-frustum planes (xyz normal pointing in, w offset), set per frame
    Vec3 camPos_;

    LitProgram lit_{};
    GLuint shadowProg_ = 0, shadowCutProg_ = 0, skyProg_ = 0, glowProg_ = 0, particleProg_ = 0, waterProg_ = 0,
           lineProg_ = 0, auroraProg_ = 0;
    struct {
        GLint viewProj, tex, nrm, sky, ripple, time, cam, sunDir, sunCol, hemiSky, shallow, deep, skyRot, skyLift,
            skyScale, overcast, weather, exposure, grade, invRes, haze, fogCol, reflTex, reflMat, reflStrength, flowMap;
    } wt_{};
    struct {
        GLuint id = 0;
        GLint vp, model, normal, cam, sunDir, sun, ambient, fog, fogColor, cue, exposure, grade, invRes;
    } swordProg_{};
    struct {
        GLuint id = 0;
        GLint anchor, sizes, cue;
    } combatMark_{};
    // Enemy-blade flat carry: alignY's minimal rotation spins the flat ~30deg/tick
    // through the kesa cut. Carry the previous world X across frames (transported
    // into the new blade plane) and rate-limit the remaining spin so the flat leads
    // the cut instead of corkscrewing. Reset whenever the blade is hidden/re-aimed.
    Vec3 prevEnemyFlat_{};
    bool haveEnemyFlat_ = false;
    GLint lnVP_ = -1, skyOvercast_ = -1, skyFlash_ = -1;
    GLuint lineVao_ = 0, lineVbo_ = 0;
    size_t lineCap_ = 0;
    GLuint snowTex_ = 0;
    uint32_t snowVersion_ = ~0u;
    int snowLayer_ = -1;
    GLuint auroraVao_ = 0, auroraVbo_ = 0;
    size_t auroraCap_ = 0;
    GLint auroraVPR_ = -1, auroraTime_ = -1, auroraStrength_ = -1;
    std::vector<LineVertex> echoVerts_;  // slash-echo ribbon scratch, rebuilt per frame
    GLint shLightVP_ = -1, shModel_ = -1, scLightVP_ = -1, scModel_ = -1, scTex_ = -1;

    GLint skySat_ = -1, skyVPR_ = -1, skyRot_ = -1, skyLift_ = -1, skyScale_ = -1, skySun_ = -1, skyDisc_ = -1, skyFog_ = -1,
          skyFogSun_ = -1, skyExposure_ = -1, skyGrade_ = -1, skyInvRes_ = -1, skyTex2_ = -1, skyPrm2_ = -1, skyMix_ = -1,
          skyTex1_ = -1;
    GLint glVP_ = -1, glCam_ = -1, glRight_ = -1, glUp_ = -1, glFlick_ = -1;
    GLint ptVP_ = -1, ptScale_ = -1, ptFog_ = -1, ptTex_ = -1, ptMaxSize_ = -1, ptSoft_ = -1;

    std::vector<ChunkGpu> chunks_;
    std::vector<RetiredChunk> retiring_;  // old detail levels during a swap handover
    std::vector<ChunkGpu*> order_;  // this frame's chunks, near to far
    // Cells are stored in world-grid order; the colour passes sort this per draw so early-Z sees
    // near surfaces first instead of shading every building behind them.
    std::vector<std::pair<float, const World::Cell*>> cellOrder_;
    Batch ember_, flames_[3], skyDome_, sword_, swordHand_, swordSleeve_, scabbard_;
    Batch tails_;  // streamed every frame
    size_t tailVCap_ = 0, tailICap_ = 0;
    void streamTails(const FrameParams& f);
    GLuint particleVao_ = 0, particleVbo_ = 0;
    size_t particleCap_ = 0;

    struct Sky { GLuint tex = 0; float rotation = 0, sunElevation = 0; Vec3 zenith, horizon; };
    std::vector<Sky> skies_;
    GLuint texArray_ = 0, nrmArray_ = 0, shadowTex_ = 0, shadowFbo_ = 0;
    GLuint shadowBlurProg_ = 0, shadowBlurProgH_ = 0, shadowMomentsProg_ = 0;
    GLint shBlurTex_ = -1, shBlurDir_ = -1, shBlurTexel_ = -1, shBlurTexelH_ = -1, shBlurDirH_ = -1, shBlurTexH_ = -1;
    GLint shMomentsTex_ = -1;
    GLuint shadowRawPing_ = 0, shadowRawPong_ = 0, shadowRawPingFbo_ = 0, shadowRawPongFbo_ = 0;  // PCSS moments + blur ping-pong
    GLuint rawDepthSampler_ = 0;  // compare-disabled sampler for the moments capture (raw depth .r)
    bool shadowRawReady_ = false;  // moments targets hold a capture for the current shadow map
    GLuint procAlb_ = 0, procNrm_ = 0;  // procedural detail arrays (0 = generated texture unavailable)
    GLuint cutoutSampler_ = 0;
    void makeShadowRawTarget();
    // GTAO: half-res single-channel AO render target + the scene depth texture it reads.
    GLuint aoFbo_ = 0, aoTex_ = 0;
    GLuint aoWhiteTex_ = 0;  // 1x1 white fallback: sampling it means "no occlusion"
    GLuint sceneDepthTex_ = 0;  // scene depth as a texture (GTAO on); 0 = renderbuffer path
    GLint aoViewProj_ = -1, aoInvVP_ = -1, aoParams_ = -1, aoUvScale_ = -1, aoTexLoc_ = -1, aoRight_ = -1, aoUp_ = -1;
    GLuint aoProg_ = 0;  // depth-based GTAO, rendered into aoTex_ at half res
    void makeAoTarget();
    bool aoValid_ = false;  // aoTex_ holds a completed pass (vs. cleared/uninitialized)
    // Planar reflection: the scene re-rendered mirrored about the camera's water plane
    // into reflTex_ (half res, every other frame). viewOverride_ points frameUniforms
    // at the mirrored view while the reflection pass draws.
    GLuint reflFbo_ = 0, reflTex_ = 0, reflDepth_ = 0;
    void makeReflTarget();
    bool reflWanted_ = true;  // last frame decided a reflection pass was worth rendering
    bool reflValid_ = false;  // reflTex_ holds a completed pass for the current camera water plane
    Mat4 viewOverride_{};     // mirrored view for the reflection pass (identity = main pass)
    bool viewOverrideOn_ = false;
    float reflW_ = 0, reflH_ = 0;  // target size, for stale-size detection
    const TexturePak* pendingNormals_ = nullptr;  // until nrmArray_ holds the full pack; water is always resident
    bool ensureFullNormals();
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
    bool isAdreno_ = false;  // prefer a single cheap cutout pass on the Balanced path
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
    float frameTime_ = 0;  // f.time of the last render, for swap handovers
    void dynamicResolution();
public:
    float gpuMs() const { return hasTimer_ ? gpuMs_ : -1.f; }
    float renderScale() const { return dynScale_; }
    int sceneWidth() const { return sceneW_; }
    int sceneHeight() const { return sceneH_; }
};

}  // namespace ash
