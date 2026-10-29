#pragma once
#include <vector>

#include "assets.h"
#include "platform.h"
#include "world.h"

namespace ash {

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
    int shadowTaps = 4;
    bool normalMaps = true;
    bool outlines = true;  // ink outlines on buildings and props (characters always have them)
    float clutterScale = 1.f;  // scales every grass / clutter cull distance (clutter LOD)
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
    DBG_FLAT_SHADING = 8192, // lit shader: texture x vertex colour only (no lighting, fog, grade)
    DBG_NO_SKY = 16384,      // skip the sky dome
    DBG_NO_SORT = 32768,     // cells in storage order instead of near-to-far rings
    DBG_NO_PREPASS = 65536,  // foliage without its depth prepass (every stacked card fully shaded)
    DBG_NO_WATER = 131072,   // skip lakes and rivers
};

constexpr float kCharacterLodDistance = 8.f;  // metres: beyond, characters draw their _lod1 mesh
constexpr float kGrassFar = 30.f;             // metres: the farthest any grass or fern clump reaches (thins out from 12 m)
constexpr float kClutterFar = 65.f;           // metres: the farthest any clutter instance reaches

struct FrameParams {
    Mat4 view, proj;
    Vec3 camPos, camRight, camUp;
    float time = 0;
    float light[2] = {1, 1};  // flicker multipliers for the two point lights
    float fireGlow = 1, lanternGlow = 1;  // halo multipliers
    Mat4 npcBody, npcHead, npcBreath, ember;
    struct PersonPose { Mat4 body, head, breath; };
    std::vector<PersonPose> people;  // one per World::people, same order
    Mat4 flames[3];
    const std::vector<PointVertex>* particles = nullptr;
    const std::vector<LineVertex>* rain = nullptr;  // streaks, two vertices each
    const std::vector<LineVertex>* creatures = nullptr;  // birds, insects, leaves: flat triangles
    // weather: overcast dims the sun and greys the sky, wet darkens the ground, flash = lightning
    float overcast = 0, wet = 0, rainAmount = 0, flash = 0;
    int debug = 0;  // DebugFlags
};

class Renderer {
public:
    // Creates programs and the texture arrays. Called on every new GL context.
    bool init(const TexturePak& tex, const Quality& q);
    // Uploads a built world and its sky; rebuilds the (static) shadow map.
    void setWorld(const World& world, const SkyData& sky);
    void resize(int w, int h);
    void setQuality(const Quality& q);
    void render(const FrameParams& f);
    bool msaa() const { return samples_ > 1; }
    void setTarget(GLuint fbo);

private:
    struct Batch {
        GLuint vao = 0, vbo = 0, ibo = 0;
        GLsizei count = 0;
        GLenum indexType = GL_UNSIGNED_INT;
    };
    struct LitProgram {
        GLuint id = 0;
        GLint viewProj, model, model2, nrmMat, nrmMat2, skin, breath, fade, shadowVP, time, cam, sunDir, sunCol, hemiSky,
            hemiGround, plPos, plCol, fogCol, fogSunCol, skySunDir, fogDensity, shadowTexel, mode, fxAlpha,
            exposure, grade, invRes, tex, nrm, shadow, debug, shadowTaps, normalMap, terrain, glowCol, toon, outline,
            weather;
    };

    // Lit programs, one per mode (see shaders.h). `lit_` is a copy of the bound one's locations, so
    // glUniform*(lit_.x) always targets the current program. Per-frame uniforms are re-sent to a
    // program the first time it's bound in a frame; per-draw state (toon, outline, fade, skin,
    // fx alpha) lives in members and is pushed on every switch.
    static constexpr int kLitModes = 9;
    LitProgram litVar_[kLitModes];
    int litCur_ = -1;
    unsigned frameNo_ = 0, litStamp_[kLitModes] = {};
    const FrameParams* frame_ = nullptr;
    float toonV_ = 1.f, outlineV_ = 0.f, fadeV_[2] = {0.f, 0.f}, fxAlphaV_ = 1.f;
    int skinV_ = 0;
    void useLit(int mode);
    void frameUniforms();
    void otherProgram(GLuint p) { glUseProgram(p); litCur_ = -1; }
    void setToon(float v) { toonV_ = v; if (litCur_ >= 0) glUniform1f(lit_.toon, v); }
    void setOutline(float v) { outlineV_ = v; if (litCur_ >= 0) glUniform1f(lit_.outline, v); }
    void setFade(float a, float b) { fadeV_[0] = a; fadeV_[1] = b; if (litCur_ >= 0) glUniform2f(lit_.fade, a, b); }
    void setSkin(int v) { skinV_ = v; if (litCur_ >= 0) glUniform1i(lit_.skin, v); }
    void setFxAlpha(float v) { fxAlphaV_ = v; if (litCur_ >= 0) glUniform1f(lit_.fxAlpha, v); }

    Batch uploadMesh(const MeshBuilder& mb);
    Batch uploadGlow(const std::vector<GlowVertex>& v, const std::vector<uint16_t>& idx);
    void freeBatch(Batch& b);
    void buildShadowMap();
    void drawLit(const Batch& b, const Mat4& model, int mode, GLsizei first = 0, GLsizei count = -1);
    void drawShadowCaster(GLint modelLoc, const Batch& b, const Mat4& model, GLsizei first = 0, GLsizei count = -1);
    void drawCharacters(const FrameParams& f, bool outline);
    // Draws the cells of a static batch that intersect the view frustum (and, if maxDist > 0, lie
    // within maxDist of the camera); visible neighbours merge into one draw call.
    void drawCells(const Batch& b, const std::vector<World::Cell>& cells, int mode, float maxDist = 0);
    bool visible(Vec3 lo, Vec3 hi) const;
public:
    int drawCalls() const { return draws_; }
private:
    int draws_ = 0;
    int debug_ = 0;
    float frustum_[6][4] = {};  // view-frustum planes (xyz normal pointing in, w offset), set per frame
    Vec3 camPos_;

    LitProgram lit_{};
    GLuint shadowProg_ = 0, shadowCutProg_ = 0, skyProg_ = 0, glowProg_ = 0, particleProg_ = 0, waterProg_ = 0,
           lineProg_ = 0;
    struct {
        GLint viewProj, tex, nrm, sky, ripple, time, cam, sunDir, sunCol, hemiSky, shallow, deep, skyRot, skyLift,
            skyScale, overcast, weather, exposure, grade, invRes;
    } wt_{};
    GLint lnVP_ = -1, skyOvercast_ = -1, skyFlash_ = -1;
    GLuint lineVao_ = 0, lineVbo_ = 0;
    size_t lineCap_ = 0;
    GLint shLightVP_ = -1, shModel_ = -1, scLightVP_ = -1, scModel_ = -1, scTex_ = -1;
    GLint skyVPR_ = -1, skyRot_ = -1, skyLift_ = -1, skyScale_ = -1, skySun_ = -1, skyDisc_ = -1, skyFog_ = -1,
          skyFogSun_ = -1, skyExposure_ = -1, skyGrade_ = -1, skyInvRes_ = -1;
    GLint glVP_ = -1, glCam_ = -1, glRight_ = -1, glUp_ = -1, glFlick_ = -1;
    GLint ptVP_ = -1, ptScale_ = -1, ptFog_ = -1, ptTex_ = -1, ptMaxSize_ = -1, ptSoft_ = -1;

    Batch grass_, clutter_, clutterCut_;
    Batch water_;
    Batch opaque_, foliage_, terrain_, decals_, npc_, characters_, ember_, flames_[3], halos_, pools_, skyDome_;
    GLuint particleVao_ = 0, particleVbo_ = 0;
    size_t particleCap_ = 0;

    GLuint texArray_ = 0, nrmArray_ = 0, skyTex_ = 0, shadowTex_ = 0, shadowFbo_ = 0;
    Mat4 shadowVP_{}, lightVP_{};
    Quality quality_{};
    const World* world_ = nullptr;
    int softLayer_ = 0;

    // per-biome lighting, derived from the biome and its sky
    Vec3 sunDir_, skySunDir_, sunCol_, hemiSky_, hemiGround_, fogCol_, fogSunCol_, sunDisc_;
    float skyRotation_ = 0, skyLiftRad_ = 0, skyLum_ = 0.5f;
    // this frame's light after the weather (overcast, lightning)
    Vec3 curSun_, curHemiSky_, storm_;

    int width_ = 1, height_ = 1, samples_ = 0;
    bool hasAniso_ = false;
    GLuint target_ = 0;
};

}  // namespace ash
