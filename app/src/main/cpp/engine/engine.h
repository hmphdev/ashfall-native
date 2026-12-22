// Game loop + thread-safe API. The UI thread pushes input; the GL thread simulates and renders; a worker
// thread builds the chunks of the endless world around the player.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "ambient.h"
#include "assets.h"
#include "audio.h"
#include "aurora.h"
#include "combat.h"
#include "mind/melee.h"
#include "proc_texture.h"
#include "renderer.h"
#include "world.h"
#include "worldgen.h"

namespace ash {

enum StateFlags : int {
    STATE_NEAR_NPC = 1,
    STATE_READY = 2,             // the ground around you is built and drawn (the loading veil can lift)
    STATE_DIALOGUE_FOCUSED = 4,
    STATE_SWIMMING = 16,
};

enum QualityLevel : int { QUALITY_LOW = 0, QUALITY_BALANCED = 1, QUALITY_HIGH = 2 };

class Engine {
public:
    Engine();
    ~Engine();

    // ---- GL thread ----
    bool onSurfaceCreated();
    void onSurfaceChanged(int w, int h);
    void onDrawFrame();

    // ---- any thread ----
    // Starts loading the packs (idempotent); the app calls this before the surface exists so the
    // load overlaps Compose startup instead of the first frame.
    void preload();
    void setMove(float x, float y);
    void addLook(float dx, float dy);  // radians
    void setDialogueOpen(bool open);
    void setSprint(bool on) { sprintWanted_.store(on); }
    float stamina() const { return staminaOut_.load(); }  // 0..1, negative while winded
    float temperature() const { return ambientCOut_.load(); }  // air temperature, degrees C
    float feelsLike() const { return feelsCOut_.load(); }      // wind/wet adjusted, degrees C
    float warmth() const { return warmthOut_.load(); }         // 0..1 core warmth (1 = warm)
    void combatAttack() { combatButtons_.fetch_or(1); }
    void combatDodge() { combatButtons_.fetch_or(2); }
    void toggleSword() { combatButtons_.fetch_or(8); }
    int swordEquip() const { return static_cast<int>(swordEquipOut_.load()); }
    void setCombatBlock(bool on) {
        if (combatBlock_.exchange(on) != on && on) combatButtons_.fetch_or(4);
    }
    float combatHealth() const { return combatHealthOut_.load(); }
    float combatPosture() const { return combatPostureOut_.load(); }
    int combatStatus() const { return combatStatusOut_.load(); }
    void setQuality(int level);
    void setForestBudgetPreset(bool balanced) { forestBudgetPreset_.store(balanced); }
    // Every graphics option on its own (the app's settings screen); replaces the preset level.
    void setGraphics(const Quality& q);
    static Quality qualityFor(int level);  // a preset's settings
    float gpuMs() const { return gpuMsOut_.load(); }        // GPU ms per frame, -1 without a timer
    float renderScale() const { return scaleOut_.load(); }  // dynamic resolution: this frame's scale
    void setPaused(bool paused);
    void setDebugFlags(int flags) { debugFlags_.store(flags); }
    // 0 = automatic (each biome's own chance of rain or snow), 1 = always clear, 2 = always rain/snow
    void setWeather(int mode) { weatherMode_.store(mode < 0 || mode > 2 ? 0 : mode); }
    float precipitation() const { return rainNow_.load(); }  // 0..1, for the HUD
    // The world clock: hours since midnight, 0..24. Advances only while the game is running.
    float worldTime() const { return clockHours_.load(); }
    // Sets the clock, e.g. when loading a save. Values outside a day wrap; NaN is ignored.
    void setWorldTime(float hours);
    void setSoundEnabled(bool on) { soundOn_.store(on); }
    // Desktop tools: mix `frames` stereo frames of the current soundscape (no audio device needed).
    void renderAudio(float* out, int frames, int rate) { audio_.render(out, frames, rate); }
    int stateFlags() const;
    float fps() const { return fps_.load(); }
    float cpuMs() const { return cpuMs_.load(); }  // smoothed CPU ms per frame (update + GL submit)
    int drawCalls() const { return draws_.load(); }
    // A text block for perf reports: GPU, render size, quality, what the world around you draws.
    std::string info();
    // One line of this frame's costs: CPU ms for streaming / simulation / draw submission, draws,
    // triangles, shadow map redraws.
    std::string frameStats();

    // ---- the world ----
    // Starts (or switches to) the world of this seed; you appear at its spawn unless a pose is restored.
    void setSeed(uint32_t seed);
    // App startup: allow Compose and GL initialization to proceed during the first seed build.
    void startSeed(uint32_t seed);
    uint32_t seed() const { return seed_.load(); }
    // Puts the player here (x, z, yaw), e.g. loading a save or fast travel; the ground there is built first.
    void restorePose(float x, float z, float yaw, float pitch = 2.f); // 2 = retain current pitch
    // x, z, yaw (radians; 0 faces north / -z, increasing turns left) of the player right now.
    void pose(float out[3]) const { out[0] = poseX_.load(); out[1] = poseZ_.load(); out[2] = poseYaw_.load(); }
    // "<biome title>|<structure name>|<structure kind>" for where you stand (the last two may be empty).
    std::string placeInfo();
    // Who you can talk to right now as "<key>|<mesh>|<role>|<place>|<place kind>|<biome title>", "" = nobody
    // in reach. While talking, the one you're talking to.
    std::string talkTarget();
    // Nearest person within 14 m (or your conversation partner): talkTarget()'s fields + "|<metres>"; "" = nobody.
    std::string nearbyPerson();
    // The horse: "Horse|<metres>" when it is close enough to mount, "" otherwise.
    std::string mountTarget();
    // Mount or dismount (only does anything within reach, or while already riding).
    void mount() { mountReq_.store(3); }  // render thread decides mount vs dismount
    // Structures within `radius` of (x, z): "<kind>|<x>|<z>|<name>|<id>" joined with ';'.
    std::string structuresNear(float x, float z, float radius);
    // The world as the storyteller needs it, all of it engine truth, nothing assumed:
    // "home|<spawn village>|lands|<BIOME TITLE>;...|places|<structure kind>;...".
    std::string worldFacts();
    // World map pixels (ARGB), `size` x `size`, centred on (x, z).
    std::vector<uint32_t> mapImage(float x, float z, float metresPerPixel, int size);

    // ---- moods (the catfolk's tails show them; tail.h) ----
    // Sets a person's mood by key (talkTarget()'s first field): 0 neutral, 1 happy, 2 angry, 3 scared; -1
    // gives them back to the engine (happy when you come to talk, neutral otherwise). Key "*" sets everyone
    // without a mood of their own.
    void setMood(const std::string& key, int mood);

    // ---- deterministic testing (headless harness) ----
    void setSynchronous(bool on) { sync_ = on; }
    // GL thread: the people in the loaded chunks within `radius` of the camera, "<key>|<mesh>|<x>|<z>|<yaw>" ';'-joined.
    std::string peopleNear(float radius);  // build chunks on the calling thread, all at once
    void teleport(float x, float z);
    void face(float yaw, float pitch);
    // Headless debug (soft.h): that person's largest soft-handle displacement from its anchor this
    // frame, in metres (the film loop prints it to watch the springs move); -1: no live chest.
    float softOffset(const std::string& key);
    // Headless debug (tail.h): that person's tail tip displacement from where its rest curve puts it,
    // in metres - the wag and the swing are what this measures (-1: no live tail).
    float tailOffset(const std::string& key);
    // ... and its excursion perpendicular to the rest curve there (the wag and the sweep).
    float tailSwing(const std::string& key);
    // Test lab (soft.h): shove every live chest handle by a world-space offset and let the springs
    // pull it back - an impulse, not an amplification of the shipped tuning. Debug-only.
    void softPoke(Vec3 worldOffset);
    // Headless perf (soft.h): how many chests the sim stepped and skinned last frame (0 with the
    // sim gated off). frameStats() prints it with the per-frame cost.
    int softSimmed() const { return softSimmed_; }
    // Headless debug (cloth.h): that person's largest garment displacement from the pose the body
    // carries it in, in metres (the film loop prints it to watch a hem swing); -1: no live cloth.
    float clothOffset(const std::string& key);
    // Headless perf (cloth.h): how many people's garments were stepped and skinned last frame.
    int clothSimmed() const { return clothSimmed_; }
    // Headless debug (nav.h): foreground/background NPC agents and their validity ("<key>|<tier>|<x>|<z>|<yaw>|<speed>|<moved>|<valid>|<comp>" ';'-joined).
    std::string npcReport();
    // Headless debug (wildlife food chain): active beasts and their trophic states ("<key>|<mesh>|<state>|<x>|<z>|<yaw>|<speed>|<hunger>|<stamina>" ';'-joined).
    std::string beastReport();
    void simulate(int frames, float dt);
    void renderNow();
#ifdef ASH_WORLDTEST
    void forceShadowProbe() { renderer_.invalidateShadows(); }
#endif
    void setRenderTarget(GLuint fbo) { renderer_.setTarget(fbo); }

private:
    struct SmokeSeed { float phase, speed, drift, sway; };
    struct Ember { Vec3 p, v; float life, maxLife, size; };
    struct Firefly { Vec3 home; float phase, speed, radius; };
    struct Flake { Vec3 p; float phase, speed, size; };

    bool loadAssets();
    bool finishGlInit();  // first frame after the packs are in: audio, renderer, chunk upload
    void update(float dt);
    void updateSimulation(float dt);
    void updatePlayer(float dt);
    struct NpcAgent;
    const World* combatWorld(float x, float z) const;
    bool combatClear(Vec3 a, Vec3 b) const;
    void updateCombat(float dt);
    void resetCombat(bool restoreHealth);
    void updateCombatSparks(float dt);
    void playCombatEvent(CombatEvent event);
    void updateMount(float dt);
    void updateNpc(float dt);
    void updateBeasts(float dt);
    void updateGame(float dt);
    void updateAtmosphere(float dt, bool snap);
    static Mat4 idleSway(float t, float phase);
    static Mat4 breath(float t, float phase, float chestY);
    void updateParticles(float dt);
    void updateWeather(float dt);
    void updateTemperature(float dt);
    void updateSnowMask(float dt);       // recentre and fill in the footprint mask
    void snowRecenter(float x, float z);
    void snowStampFoot(float x, float z, float fx, float fz, float depth, float side);
    void updateAudio(float dt);
    FrameParams frameParams();

    // ---- streaming ----
    struct Job { int cx, cz, lod; uint32_t gen; bool budget=false; uint32_t bakeKey=0; float bakeAmp=0.f; bool fractal=false;
                 int requestKey() const {return (int)(bakeKey<<4)|((fractal?1:0)<<3)|(budget?4:0)|lod;} };
    struct Loaded { std::unique_ptr<World> w; bool uploaded = false; uint32_t bakeKey = 0; bool fractal = false; };  // proc bake + tree mode baked in
    static int64_t key(int cx, int cz) { return (int64_t)cx * (int64_t{1} << 32) + (uint32_t)cz; }
    void stream(bool all);              // ask for missing chunks, take finished ones, drop far ones
    void worker();
    void resetWorld();                  // GL thread: drops every chunk (new seed)
    void updateGroundCoverage();        // mark the arrival playable and track the nearest unloaded ground
    bool collisionGroundReady(float x, float z) const;
    float loadedRadius_ = 0.f;          // distance to the nearest missing chunk
    float visibleHazeEnd_ = 0.f;        // eases outward as the horizon streams in
    std::shared_ptr<const WorldGen> gen() const;
    template <class F> void forNear(float radius, F&& f) const;  // loaded near chunks around the player
    std::unordered_map<int64_t, Loaded> chunks_;     // GL thread
    std::unordered_map<int64_t, int> pending_;       // GL thread: requested lod per chunk
    std::shared_ptr<const WorldGen> gen_;
    mutable std::mutex genMutex_;
    std::mutex seedRequestMutex_; // serializes seed requests, never taken by the builder
    std::thread firstSeedThread_;
    void selectSeed(uint32_t seed, bool asyncFirst);
    std::mutex worldStateMutex_;  // serializes seed changes with GL-thread streaming
    std::atomic<uint32_t> seed_{0}, genId_{0};
    uint32_t builtGen_ = 0;
    uint32_t seenBakeKey_ = 0;  // bake key the probe height cache was refreshed for
    std::vector<std::thread> workers_;    // chunk builders (WorldGen is pure, so any thread can build)
    std::thread loader_;                  // loads the packs off the GL thread (startup used to ANR)
    // Dense near-field grass ring (buildGrassRing): requested from the GL thread, built on its own thread.
    std::thread nearThread_;
    std::mutex nearMutex_;
    std::condition_variable nearCv_;
    bool nearQuit_ = false, nearRequest_ = false;
    float nearReqX_ = 0, nearReqZ_ = 0, nearAtX_ = 1e9f, nearAtZ_ = 1e9f;
    uint32_t nearReqGen_ = 0;
    std::unique_ptr<MeshBuilder> nearBuild_;
    std::vector<World::Cell> nearBuildCells_;  // nearBuild_ already sorted into cells (on the near thread)
    uint32_t nearBuildGen_ = 0;
    void nearWorker();
    std::atomic<bool> loadStarted_{false};
    std::atomic<bool> assetsReady_{false};
    std::atomic<bool> assetsOk_{false};
    std::mutex jobMutex_;
    std::condition_variable jobCv_;
    std::vector<Job> jobs_;
    std::vector<std::pair<Job, std::unique_ptr<World>>> done_;
    std::atomic<bool> quit_{false};
    std::atomic<float> focusX_{0}, focusZ_{0};  // the worker builds nearest-first from here
    bool sync_ = false;
    std::atomic<bool> spawnPending_{true};

    TexturePak textures_;
    MeshPak meshes_;
    std::vector<SkyData> skies_;
    std::vector<std::string> skyNames_;
    Renderer renderer_;
    bool assetsLoaded_ = false, glReady_ = false;

    // input (written from the UI thread)
    std::atomic<float> moveX_{0}, moveY_{0};
    std::mutex lookMutex_;
    float lookDX_ = 0, lookDY_ = 0;
    std::atomic<bool> dialogueOpen_{false}, paused_{false};
    std::atomic<int> quality_{QUALITY_BALANCED};
    std::atomic<bool> forestBudgetPreset_{true};
    std::mutex gfxMutex_;
    Quality gfx_;                      // setGraphics' settings, under gfxMutex_
    std::atomic<int> gfxGen_{0};       // bumped by setGraphics; 0 = none yet (use the preset level)
    int gfxApplied_ = 0;
    std::atomic<float> gpuMsOut_{-1.f}, scaleOut_{1.f};
    Quality currentQuality();
    std::atomic<int> debugFlags_{0};
    std::atomic<int> weatherMode_{0};
    std::atomic<bool> soundOn_{true};
    std::atomic<bool> sprintWanted_{false};
    std::atomic<float> staminaOut_{1.f};
    Audio audio_;
    int lastStep_ = 0, lastHoof_ = 0;
    float thunderDelay_ = -1, thunderGain_ = 1;
    float crowdNear_ = 0;      // how deep inside a town you are (the wash of voices)
    Surface floorSurface_ = Surface::Stone;    // what you're walking on indoors
    float strokeTimer_ = 0, gustTimer_ = 3.f;
    int appliedQuality_ = -1;

    // outputs (read from the UI thread)
    std::atomic<int> flags_{0};
    std::atomic<float> fps_{0};
    std::atomic<float> cpuMs_{0};
    std::atomic<int> draws_{0};
    float msStream_ = 0, msUpdate_ = 0, msRender_ = 0;  // smoothed CPU ms per frame
    float msSoft_ = 0;              // the soft-chest block inside frameParams (headless perf A/B)
    int softSimmed_ = 0;            // chests stepped and skinned in the last frameParams()
    float msCloth_ = 0;             // the garment block inside frameParams (headless perf A/B)
    int clothSimmed_ = 0;           // people whose garments were stepped and skinned
    int clothBudget_ = 0;           // proxy particles stepped so far this frame (cloth.h's budget)
    // the ceiling clothBudget_ is checked against, by preset: kClothParticleBudget is BALANCED's;
    // HIGH doubles it (the frame has the headroom), LOW keeps it - the budget bounds a crowded
    // frame, and LOW is already the distance-starved tier rather than a busier one
    int clothBudgetMax() const { return quality_ == QUALITY_HIGH ? kClothParticleBudget * 2 : kClothParticleBudget; }
    float phaseMs_[7] = {}, partMs_[7] = {};
    std::atomic<float> rainNow_{0};
    std::atomic<float> ambientCOut_{12.f}, feelsCOut_{12.f}, warmthOut_{1.f};
    std::atomic<float> clockHours_{8.f};  // world time, hours; advanced by update()
    static constexpr float kDaySeconds = 24.f * 60.f;  // one in-game day of play
    std::atomic<float> poseX_{0}, poseZ_{0}, poseYaw_{0};

    std::mutex poseMutex_;
    bool posePending_ = false;
    float pendingPose_[3] = {0, 0, 0};
    float pendingPitch_ = 2.f;

    // simulation state (GL thread only)
    struct { float x = 0, z = 0, vx = 0, vz = 0, yaw = 0, pitch = -0.02f, bob = 0, roll = 0; } player_;
    float walkPhase_ = 0, time_ = 0;
    float sprintK_ = 0;  // 0 walking .. 1 full sprint (smoothed)
    Combatant playerCombat_;
    std::atomic<unsigned> combatButtons_{0};
    std::atomic<bool> combatBlock_{false};
    std::atomic<float> combatHealthOut_{1.f}, combatPostureOut_{0.f};
    std::atomic<int> combatStatusOut_{0};
    SwordCarry swordCarry_;
    std::atomic<SwordEquip> swordEquipOut_{SwordEquip::Sheathed};
    std::string duelKey_;
    float combatAcc_ = 0, combatScan_ = 0, respawnIn_ = 0, combatKick_ = 0;
    float swingRoll_ = 0;  // first-person roll impulse from a committed swing (Light/Heavy)
    float swingRollVel_ = 0;  // spring velocity; the impulse snaps over mid-cut then overshoots back
    float combatShakePhase_ = 0;  // real-time phase for the steel-ring wobble (time_ freezes in hitstop)
    int hitstopFrames_ = 0;
    struct CombatSpark { Vec3 pos{}, vel{}; float life = 0, maxLife = 1; uint32_t color = 0; };
    CombatSpark combatSparks_[64];
    unsigned combatSparkNext_ = 0;
    Rng combatRng_{187};
    float swim_ = 0;                   // 0 on foot .. 1 swimming (smoothed)
    bool wasDialogue_ = false, focusSettled_ = false;
    float focusYaw_ = 0, focusPitch_ = 0, focusT_ = 0;
    // people within reach: (chunk, index); the active talker is kept by key across chunk swaps
    struct Talker { const World* chunk = nullptr; int index = -1; };
    Talker nearest_;
    float nearestDist_ = 1e9f;
    std::string activeKey_;
    std::mutex talkMutex_;
    std::string talkName_, nearbyName_, place_, mountName_;
    // the riding horse stands in the world on its own, not in a chunk, so streaming never moves it
    Vec3 mountPos_{0, -1e9f, 0};
    float mountYaw_ = 0;
    bool mountAlive_ = false, riding_ = false, mountBuilt_ = false;
    std::atomic<int> mountReq_{0};  // 3 = toggle on the render thread
    MeshBuilder mountMesh_;
    float placeTimer_ = 0;
    std::unordered_map<std::string, Vec3> heads_;  // per person key: smoothed head yaw (x), pitch (y), body turn (z)
    std::unordered_map<std::string, float> walkBlend_;  // per person key: smoothed 0..1 walk gait weight
    std::unordered_map<std::string, float> paceBlend_;   // per person key: smoothed 0..1 stroll..run
    struct NpcAgent {
        enum Tier : uint8_t { TIER_FOREGROUND = 0, TIER_BACKGROUND = 1 };
        enum Activity : uint8_t { ACT_IDLE = 0, ACT_WALK = 1, ACT_BG_SPOT = 2 };
        Vec3 pos{}, home{}, bgSpot{};
        float yaw = 0.f, maxSpeed = 1.25f, speed = 0.f;
        Vec2 goal{};
        mind::Mind mind;   // born once from the key (genotype layer is pure; drift is serialised later)
        mind::MeleeTactics melee;
        Combatant combat;
        float recoilAt = -10.f, fellAt = -10.f; // simulation time: hitstop holds both poses
        bool hostile = false;
        std::vector<Vec2> path;
        size_t pathIndex = 0;
        float walkPhase = 0.f;
        float repathAt = 0.f, backoff = 2.f, idleUntil = 0.f, stuckT = 0.f, bgFlipAt = 0.f;
        int32_t homeComp = 0;
        Activity activity = ACT_IDLE;
        Tier tier = TIER_FOREGROUND;
        Rng rng{1};
        bool init = false;
    };
    std::unordered_map<std::string, NpcAgent> npcAgents_;  // per person key: authoritative simulated state
    NavPathfinder pathfinder_;
    size_t pathCursor_ = 0;
    float bgTickAcc_ = 0.f;
    void reconcileChunkAgents(World& w);
    struct BeastAgent {
        enum Species : uint8_t { SP_RABBIT = 0, SP_CROW, SP_DEER, SP_BOAR, SP_WOLF, SP_HORSE };
        enum State : uint8_t {
            ST_GRAZE = 0,   // calm foraging / pecking / resting
            ST_WANDER,      // strolling / flying between spots or to water
            ST_ALERT,       // RDR2 beat: freezes, turns head toward noise/sight, decides
            ST_STALK,       // predator creeps toward prey from outside its bolt cone
            ST_CHASE,       // predator sprints after prey (stamina-limited)
            ST_THREATEN,    // carnivore/omnivore stands ground, snarls/grunts or bluff-charges
            ST_FLEE,        // bolts from predator or threatening player (crow takes flight)
            ST_FEED,        // predator feeding or crow/boar scavenging at a carcass
            ST_DEAD         // downed carcass on its side, attracts scavengers then sinks
        };
        Species species = SP_RABBIT;
        State state = ST_GRAZE;
        Vec3 pos{}, home{}, goal{};
        float yaw = 0.f, lookYaw = 0.f;
        float speed = 0.f, walkPhase = 0.f;
        float hunger = 0.5f, stamina = 1.f, fear = 0.f;
        float stateTimer = 0.f, senseTimer = 0.f, callCooldown = 0.f;
        float flyHeight = 0.f;  // crow altitude above ground when flying
        float deadTime = 0.f;   // seconds since killed
        std::string targetKey;
        Vec3 threatPos{};
        Rng rng{1};
        bool init = false;
    };
    std::unordered_map<std::string, BeastAgent> beastAgents_;
    std::vector<Vec3> carcassSites_;  // active carcass locations for AmbientLife scavengers/raptors
    void reconcileChunkBeasts(World& w);
    std::unordered_map<std::string, TailSim> tails_;  // per person key: their tail's rope
    std::unordered_map<std::string, SoftSim> softs_;  // per person key: their chest's handles
    std::unordered_map<std::string, ClothSim> cloths_;  // per person key: their garments' proxy
    // this frame's skinned tails and chest regions (world space), one dynamic batch
    std::vector<Vertex> tailVerts_;
    std::vector<uint32_t> tailIdx_;
    std::mutex moodMutex_;
    std::unordered_map<std::string, int> moods_;      // set by the app (setMood)
    float peopleT_ = 0;
    Vec3 camPos_{0, 1.68f, 0};
    float light_[2] = {9, 10}, flicker_ = 0.5f;
    int width_ = 1, height_ = 1;
    std::mutex infoMutex_;
    std::string glInfo_;

    // where you are: the blended biome weights around the camera and what they look like
    BiomeMix here_;
    float hereWeights_[32] = {};    // smoothed per-biome weights at the camera
    int dominant_ = -1;             // the strongest biome right now
    Atmosphere atmos_;
    int skyFrom_ = -1, skyTo_ = -1;
    float skyFade_ = 1;
    World probe_;                   // an empty chunk that answers height / water queries for ambient life
    std::string ambientBiome_;

    // the nearest fires, lanterns and smoke, gathered from the loaded chunks
    std::vector<World::Fire> fires_;
    std::vector<World::Light> lights_;
    std::vector<SmokeSource> smokeNear_;
    float gatherTimer_ = 0;
    std::vector<Ember> embers_;
    std::vector<Firefly> fireflies_;
    Vec3 fireflyCentre_{1e9f, 0, 1e9f};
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
    struct { float rain = 0, target = 0, timer = 30, wet = 0, flash = 0, flashTimer = 10, flashT = 0, snowFlashTimer = 240; } wx_;
    // temperature and cold (GL thread): ambient/feels-like in C, warmth 0..1, coldK 0 comfortable..1 freezing
    float ambientC_ = 12.f, feelsC_ = 12.f, night_ = 0.f, warmth_ = 1.f, coldK_ = 0.f, bodyWet_ = 0.f, heat_ = 0.f;
    bool snowing_ = false;
    // cold breath: exhale timer and the puffs drifting out in front of the mouth
    struct BreathPuff { Vec3 p{}, v{}; float life = 0, maxLife = 1, size = 0.04f, alpha = 0.2f; };
    std::vector<BreathPuff> breathPuffs_;
    float breathTimer_ = 1.5f, breathT_ = -1.f;
    int breathNext_ = 0;
    // footprints in snow: a world-anchored 256x256 mask around the player, RGBA8
    // r = pressed depth, gb = surface slope x/z (0.5 = flat), a = pushed-up rim
    std::vector<float> snowHeight_;      // signed height (positive = lowered), for slopes
    std::vector<uint8_t> snowMask_;
    float snowMaskCX_ = 0, snowMaskCZ_ = 0;
    uint32_t snowMaskVersion_ = 1;
    float snowDecayAcc_ = 0, snowTrailAcc_ = 0, snowFootSide_ = 1.f;
    bool snowMaskHas_ = false;
    // aurora: slow solar-storm activity and the curtain mesh
    float auroraStorm_ = 0.4f, auroraStormTarget_ = 0.6f, auroraStormTimer_ = 20.f;
    Aurora aurora_;
    float waterNear_ = 0, waterTimer_ = 0;
    float canopy_ = 0, canopyTimer_ = 0;  // 0 open ground .. 1 under a closed canopy (the leaves' bed)
    std::vector<PointVertex> points_, framePoints_;  // merged only while a melee burst is alive
    Rng rng_{777};

    std::chrono::steady_clock::time_point last_{};
    std::chrono::steady_clock::time_point born_{std::chrono::steady_clock::now()};
    bool firstFrame_ = false;
    bool readyLogged_ = false;
    bool haveLast_ = false;
    int fpsFrames_ = 0;
    float fpsTime_ = 0;
};

}  // namespace ash
