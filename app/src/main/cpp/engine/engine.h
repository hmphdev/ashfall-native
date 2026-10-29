// Game loop + thread-safe API. The UI thread pushes input; the GL thread simulates and renders.
#pragma once
#include <atomic>
#include <chrono>
#include <mutex>
#include <vector>

#include "ambient.h"
#include "assets.h"
#include "audio.h"
#include "renderer.h"
#include "world.h"

namespace ash {

enum StateFlags : int {
    STATE_NEAR_NPC = 1,
    STATE_READY = 2,
    STATE_DIALOGUE_FOCUSED = 4,
};

enum QualityLevel : int { QUALITY_LOW = 0, QUALITY_BALANCED = 1, QUALITY_HIGH = 2 };

// Performance bisection switches (DebugFlags in renderer.h), toggled from the HUD at runtime.

class Engine {
public:
    // ---- GL thread ----
    bool onSurfaceCreated();
    void onSurfaceChanged(int w, int h);
    void onDrawFrame();

    // ---- any thread ----
    void setMove(float x, float y);
    void addLook(float dx, float dy);  // radians
    void setDialogueOpen(bool open);
    void setSprint(bool on) { sprintWanted_.store(on); }
    float stamina() const { return staminaOut_.load(); }  // 0..1, for the HUD
    void setQuality(int level);
    void setPaused(bool paused);
    void setDebugFlags(int flags) { debugFlags_.store(flags); }
    void setBiome(int index);           // rebuilt on the GL thread before the next frame
    // 0 = automatic (each biome's own chance of rain or snow), 1 = always clear, 2 = always rain/snow
    void setWeather(int mode) { weatherMode_.store(mode < 0 || mode > 2 ? 0 : mode); }
    float precipitation() const { return rainNow_.load(); }  // 0..1, for the HUD
    void setSoundEnabled(bool on) { soundOn_.store(on); }
    // Desktop tools: mix `frames` stereo frames of the current soundscape (no audio device needed).
    void renderAudio(float* out, int frames, int rate) { audio_.render(out, frames, rate); }
    int biome() const { return biomeWanted_.load(); }
    int stateFlags() const;
    float fps() const { return fps_.load(); }
    float cpuMs() const { return cpuMs_.load(); }  // smoothed CPU ms per frame (update + GL submit)
    int drawCalls() const { return draws_.load(); }
    // A text block for perf reports: GPU, render size, quality, what the current world draws.
    std::string info();
    // Who you can talk to right now ("" = nobody within reach), and the nearest person within 14 m as
    // "name|metres" (for greetings as you walk up). Names are pack mesh names ("mara", "pip", ...).
    std::string talkTarget();
    std::string nearbyPerson();

    // ---- deterministic testing (headless harness) ----
    void teleport(float x, float z);
    void face(float yaw, float pitch);
    void simulate(int frames, float dt);
    void renderNow();
    void setRenderTarget(GLuint fbo) { renderer_.setTarget(fbo); }

private:
    struct SmokeSeed { float phase, speed, drift, sway; };
    struct SmokeSystem { Vec3 origin; float size; std::vector<SmokeSeed> seeds; };
    struct Ember { Vec3 p, v; float life, maxLife, size; };
    struct Firefly { Vec3 home; float phase, speed, radius; };
    struct Flake { Vec3 p; float phase, speed, size; };

    bool loadAssets();
    void buildBiome(int index);
    void update(float dt);
    void updatePlayer(float dt);
    void updateNpc(float dt);
    static Mat4 idleSway(float t, float phase);
    static Mat4 breath(float t, float phase, float chestY);
    void updateParticles(float dt);
    void updateWeather(float dt);
    void updateAudio(float dt);
    FrameParams frameParams();
    static Quality qualityFor(int level);

    TexturePak textures_;
    MeshPak meshes_;
    SkyData sky_;
    World world_;
    Renderer renderer_;
    bool assetsLoaded_ = false, glReady_ = false;
    int builtBiome_ = -1;

    // input (written from the UI thread)
    std::atomic<float> moveX_{0}, moveY_{0};
    std::mutex lookMutex_;
    float lookDX_ = 0, lookDY_ = 0;
    std::atomic<bool> dialogueOpen_{false}, paused_{false};
    std::atomic<int> quality_{QUALITY_BALANCED};
    std::atomic<int> debugFlags_{0};
    std::atomic<int> biomeWanted_{0};
    std::atomic<int> weatherMode_{0};
    std::atomic<bool> soundOn_{true};
    std::atomic<bool> sprintWanted_{false};
    std::atomic<float> staminaOut_{1.f};
    Audio audio_;
    int lastStep_ = 0;
    float thunderDelay_ = -1, thunderGain_ = 1;
    int appliedQuality_ = -1;

    // outputs (read from the UI thread)
    std::atomic<int> flags_{0};
    std::atomic<float> fps_{0};
    std::atomic<float> cpuMs_{0};
    std::atomic<int> draws_{0};
    std::atomic<float> rainNow_{0};

    // simulation state (GL thread only)
    struct { float x = 0, z = 18, vx = 0, vz = 0, yaw = 0, pitch = -0.02f, bob = 0, roll = 0; } player_;
    float walkPhase_ = 0, time_ = 0;
    float stamina_ = 1, sprintK_ = 0;  // sprintK_: 0 walking .. 1 full sprint (smoothed)
    bool winded_ = false;              // ran dry: no sprinting until stamina is back to 35%
    bool wasDialogue_ = false, focusSettled_ = false;
    float focusYaw_ = 0, focusPitch_ = 0, focusT_ = 0;
    // talkers: -1 = Mara (the main NPC), 0.. = world_.people; -2 = nobody
    int nearestTalker_ = -2, activeTalker_ = -2;
    float nearestDist_ = 1e9f;
    std::mutex talkMutex_;
    std::string talkName_, nearbyName_;
    Vec3 talkerHead(int i) const;
    std::string talkerName(int i) const;
    float npcYaw_ = 0, headYaw_ = 0, headPitch_ = 0;
    float peopleT_ = 0;
    std::vector<Vec3> peopleHead_;  // per person: smoothed head yaw (x) and pitch (y)
    Vec3 camPos_{0, 1.68f, 18};
    bool nearNpc_ = false;
    float light_[2] = {9, 10}, flicker_ = 0.5f;
    int width_ = 1, height_ = 1;
    std::mutex infoMutex_;
    std::string glInfo_, worldInfo_;
    void updateInfo();

    std::vector<SmokeSystem> smoke_;
    std::vector<Ember> embers_;
    std::vector<Firefly> fireflies_;
    std::vector<Flake> flakes_;
    std::vector<Flake> snow_;      // snowfall (weather); size scales with intensity
    struct Drop { Vec3 p; float speed, len; };
    std::vector<Drop> drops_;      // rain streaks around the camera
    struct Splash { Vec3 p; float life; };
    std::vector<Splash> splashes_;
    size_t splashNext_ = 0;
    std::vector<LineVertex> rainLines_;
    AmbientLife ambient_;
    AmbientEvents ambientEv_;
    std::vector<LineVertex> creatures_;
    // weather (GL thread): rain = current intensity, target = where it's heading; wet lags behind
    struct { float rain = 0, target = 0, timer = 30, wet = 0, flash = 0, flashTimer = 10, flashT = 0; } wx_;
    std::vector<PointVertex> points_;
    Rng rng_{777};

    std::chrono::steady_clock::time_point last_{};
    bool haveLast_ = false;
    int fpsFrames_ = 0;
    float fpsTime_ = 0;
};

}  // namespace ash
