#include "engine.h"
#include "fractal_tree.h"
#include "platform.h"
#include "weapon_arm.h"
#include "trail_study.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>

#ifdef __linux__  // Android included
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace ash {

namespace {
const float kEye = 1.68f;
const float kWalkSpeed = 2.75f;
const float kSprintSpeed = 5.9f;
const float kSnowSpan = 10.24f;     // metres across the footprint mask (256 texels, 4 cm per texel)
// The walk's stride length in metres, per half cycle (one foot's step): the phase advances by
// ground distance divided by this, so cadence tracks speed instead of skating behind it. A half
// cycle is PI radians of phase, so the advance is (PI / stride) rad per metre.
const float kWalkStride = 1.20f;    // m of ground per step (half a cycle) for the player
const float kNpcStride = 0.655f;    // ...and for a townsfolk, who strolls
const float kHorseStride = 1.06f;   // m of ground per hoofbeat cycle (4 beats: a quarter of 2*PI)
// The stance foot travels this fraction of a stride through character space while the body carries
// it (52% of the cycle is stance), and the shipping 28-degree pose moves it 0.538 m - so a pose
// built for a 1.0 m stride. Scaling the leg amplitude by stride * kFootTravelPerStride keeps the
// planted foot where it landed at any pace, which is what stops the feet skating.
const float kFootTravelPerStride = 0.538f / 1.0f;
const int kRing = 4;              // chunks kept loaded around you in each direction (9 x 9)
// Box distances for chunk detail. Within kFullLod everything is built in full. Out to kNearLod the
// chunk keeps all its houses, people and clutter, but the houses are made of simple primitives
// (World::CHUNK_MID): full-detail houses were ~9400 triangles each, the bulk of a 1M-triangle town
// frame on an Adreno 610. Beyond that only landmarks and far scenery are built. Each level is kept a
// little past its edge so walking along a boundary doesn't rebuild chunks back and forth.
const float kFullLod = 40.f;
const float kFullKeep = 52.f;
const float kNearLod = 80.f;
const float kNearKeep = 100.f;
constexpr float kPlayableRadius = kChunk;
constexpr float kPlayableFullRadius = 30.f;
constexpr float kCollisionRadius = 4.f;

float chunkDistanceSq(float x, float z, int cx, int cz) {
    const float dx = std::max({cx * kChunk - x, 0.f, x - (cx + 1) * kChunk});
    const float dz = std::max({cz * kChunk - z, 0.f, z - (cz + 1) * kChunk});
    return dx * dx + dz * dz;
}

// The walk rig with every slot at rest: what the cloth and chest sims get when the rig is off
// (o.rig is only filled when it is on, and the shader skips the uRig multiply entirely then).
const Mat4 kIdRig[RIG_SLOTS] = {
    Mat4::identity(), Mat4::identity(), Mat4::identity(), Mat4::identity(),
    Mat4::identity(), Mat4::identity(), Mat4::identity(), Mat4::identity(),
    Mat4::identity(), Mat4::identity(), Mat4::identity(), Mat4::identity(),
    Mat4::identity(), Mat4::identity(), Mat4::identity(), Mat4::identity(),
};

float chunkDistance(float x, float z, int cx, int cz) { return std::sqrt(chunkDistanceSq(x, z, cx, cz)); }

// Background builders run below the GL thread. On Linux/Android nice is per thread. With four
// chunk builders and the grass thread at the same priority as rendering, a 4-8 core phone hands
// the render thread a little core (or none) whenever you walk, and the frame rate dips while
// chunks stream in. Lower priority only matters under contention: idle cores still build at full speed.
void lowerThreadPriority() {
#ifdef __linux__
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 10);
#endif
}

uint32_t hashKey(const std::string& s, uint32_t salt = 0) {
    uint32_t h = 2166136261u ^ salt;
    for (unsigned char c : s) h = (h ^ c) * 16777619u;
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    return h ? h : 1u;
}
}  // namespace

Engine::Engine() {
    // Chunks are independent and WorldGen is a pure function of the seed, so build them in parallel.
    // The first world used to take ~4 s on one worker; four brings it to about one.
    unsigned n = std::max(1u, std::min(std::thread::hardware_concurrency(), 4u));
    for (unsigned i = 0; i < n; ++i) workers_.emplace_back([this] { worker(); });
    nearThread_ = std::thread([this] { nearWorker(); });
}

Engine::~Engine() {
    quit_.store(true);
    {
        std::lock_guard<std::mutex> lock(nearMutex_);
        nearQuit_ = true;
    }
    nearCv_.notify_all();
    jobCv_.notify_all();
    for (auto& t : workers_) if (t.joinable()) t.join();
    if (nearThread_.joinable()) nearThread_.join();
    if (loader_.joinable()) loader_.join();
    if (firstSeedThread_.joinable()) firstSeedThread_.join();
}

void Engine::nearWorker() {
    lowerThreadPriority();
    for (;;) {
        float x, z;
        uint32_t gid;
        {
            std::unique_lock<std::mutex> lock(nearMutex_);
            nearCv_.wait(lock, [&] { return nearQuit_ || nearRequest_; });
            if (nearQuit_) return;
            nearRequest_ = false;
            x = nearReqX_; z = nearReqZ_; gid = nearReqGen_;
        }
        auto g = gen();
        if (!g) continue;
        auto mb = std::make_unique<MeshBuilder>();
        // Seed from the world, never from the player: the ring is a slice of one fixed world grid,
        // so a cell must hold the same tuft every rebuild. A position-dependent seed re-rolled all
        // ~2k near tufts on every step, which reads as the whole field flickering.
        buildGrassRing(*g, meshes_, x, z, 12.f, g->seed(), *mb);
        // Sort into 4 m cells here: done on the GL thread it was a stable sort of the whole ring
        // (tens of thousands of triangles) every 1.5 m walked, a hitch several times a second.
        std::vector<World::Cell> cells;
        World::sortCells(*mb, cells, 4.f);
        std::lock_guard<std::mutex> lock(nearMutex_);
        if (nearQuit_) return;
        nearBuild_ = std::move(mb);
        nearBuildCells_ = std::move(cells);
        nearBuildGen_ = gid;
    }
}

Quality Engine::qualityFor(int level) {
    Quality q;
    switch (level) {
        // 1x anisotropy smears the ground at grazing angles; 2x is the cheapest fix and still low-end.
        // 0.7 pulled grass in to ~20 m, which read as an empty midground; 0.9 keeps it low-end but visible.
        case QUALITY_LOW: q.shadowSize = 1024; q.anisotropy = 2.f; q.shadowTaps = 1; q.normalMaps = false; q.outlines = false;
            q.clutterScale = 0.9f; q.grassFar = 20.f; break;
        case QUALITY_HIGH: q.shadowSize = 2048; q.anisotropy = 4.f; q.shadowTaps = 4; q.normalMaps = true; q.procedural = true; q.displacement = true; q.fractal = true; q.alphaMasking = true; q.pcss = true; q.gtao = true; q.planarReflection = true; q.flowMap = true; break;
        // BALANCED (measured on SD665, perf report): painted textures barely show normal maps, and the
        // building outline pass cost ~4 ms of a 43 ms frame; characters keep their outlines
        // 2x left horizontal stripes across the meadow in the distance: at a grazing angle the
        // ground tile is minified ~10:1 along one axis and two taps undersample it.
        default: q.shadowSize = 2048; q.anisotropy = 4.f; q.shadowTaps = 1; q.normalMaps = false; q.outlines = false;
            q.clutterScale = 1.0f; q.grassFar = 32.f; break;
    }
    return q;
}

bool Engine::loadAssets() {
    if (assetsLoaded_) return true;
    auto t0 = std::chrono::steady_clock::now();
    if (!textures_.load("textures.pak")) { ASH_LOGE("required textures.pak failed to load"); return false; }
    if (!textures_.append("tree_textures.pak")) { ASH_LOGE("required tree_textures.pak failed to load"); return false; }
    if (!textures_.append("pine_sprig.pak")) { ASH_LOGE("required pine_sprig.pak failed to load"); return false; }
    if (!textures_.append("rock_forest_textures.pak")) { ASH_LOGE("required rock_forest_textures.pak failed to load"); return false; }
    if (!textures_.append("forest_frond.pak")) { ASH_LOGE("required forest_frond.pak failed to load"); return false; }
    if (!meshes_.load("meshes.pak", textures_)) { ASH_LOGE("required meshes.pak failed to load"); return false; }
    if (!meshes_.load("tree_meshes.pak", textures_, true)) { ASH_LOGE("required tree_meshes.pak failed to load"); return false; }
    if (!meshes_.load("rock_forest_meshes.pak", textures_, true)) { ASH_LOGE("required rock_forest_meshes.pak failed to load"); return false; }
#ifdef ASH_TRAIL_LIGHT_STUDY
    if (!textures_.append("oak_sprays.pak") || !meshes_.load("oak_crowns.pak", textures_, true)) {
        ASH_LOGE("required study oak foliage failed to load"); return false;
    }
    if (!textures_.append("study_cover_tex.pak") || !textures_.append("study_tree_imp_tex.pak") ||
        !meshes_.load("study_cover.pak", textures_, true) || !meshes_.load("study_tree_imp_mesh.pak", textures_, true)) {
        ASH_LOGE("required study cover or impostors failed to load"); return false;
    }
    for (const char* family : {"study_tuft_", "study_tuft_mid_", "study_tuft_imp_", "study_fern_imp_",
                               "imp_af_oak_", "imp_af_pine_", "imp_fir_"}) {
        const std::string key = family;
        const bool card = key.find("imp") != std::string::npos;
        const int count = key == "imp_af_pine_" ? 1 : key.rfind("imp_",0)==0 ? 2 : 3;
        for (int i=0;i<count;++i) {
            const auto* mesh = meshes_.find(key+std::to_string(i));
            if (!mesh || mesh->cutout!=card || (card && mesh->idx.size()!=12)) {
                ASH_LOGE("missing or invalid study vegetation tier %s%d",family,i); return false;
            }
        }
    }
#ifdef ASH_WOODLAND_KIT
    // The comparison harness disables only the new library; Android always loads it.
#ifdef ASH_WORLDTEST
    const bool useKit = std::getenv("ASH_COMPARE_NO_KIT") == nullptr;
#else
    constexpr bool useKit = true;
#endif
    if (useKit) {
        if (!textures_.append("woodland_kit_tex.pak") || !meshes_.load("woodland_kit.pak",textures_,true)) {
            ASH_LOGE("required authored woodland kit failed to load"); return false;
        }
        for(int id=0;id<9;++id) for(const char* tier:{"near_","mid_","imp_"}) {
            const auto* mesh=meshes_.find(std::string("kit_")+tier+std::to_string(id));
            if(!mesh || (tier[0]=='i' && (!mesh->cutout || mesh->idx.size()!=12))) {
                ASH_LOGE("invalid authored woodland tier %s%d",tier,id); return false;
            }
        }
    }
#endif
    if (!meshes_.load("pine_boughs.pak", textures_, true)) {
        ASH_LOGE("required study pine foliage failed to load"); return false;
    }
    for (const char* tier : {"", "mid_", "far_"}) {
        const auto* needles = meshes_.find(std::string("study_pine_") + tier + "0");
        if (!needles || !needles->cutout) { ASH_LOGE("missing study pine tier %s", tier); return false; }
    }
    for (const char* tier : {"", "mid_", "far_"}) for (int i : {0, 1}) {
        const auto* crown = meshes_.find(std::string("study_oak_") + tier + std::to_string(i));
        if (!crown || !crown->cutout) { ASH_LOGE("missing study oak tier %s%d", tier, i); return false; }
    }
#endif
    if (!meshes_.load("fir_lod.pak", textures_, true) || !meshes_.prepareTreeLods(textures_)) {
        ASH_LOGE("required forest tree LODs missing or invalid"); return false;
    }
    if (!meshes_.load("forest_ferns.pak", textures_, true) || !meshes_.load("forest_grass.pak", textures_, true)) {
        ASH_LOGE("required forest understory meshes failed to load"); return false;
    }
    meshes_.load("regions.pak", textures_);  // Optional regional Blender-built houses and scenery.
    if (!meshes_.loadRigs("rig.json")) ASH_LOGE("rig.json missing or unreadable: tails stay still");
    // every sky some biome uses, in a fixed order
    for (const auto& b : biomes())
        if (std::find(skyNames_.begin(), skyNames_.end(), b.sky) == skyNames_.end()) skyNames_.push_back(b.sky);
    for (const auto& n : skyNames_) {
        SkyData s;
        if (!s.load("sky_" + n + ".sky")) ASH_LOGE("sky %s failed to load", n.c_str());
        skies_.push_back(std::move(s));
    }
    assetsLoaded_ = true;
#if defined(ASH_TRAIL_LIGHT_STUDY) && defined(ASH_WOODLAND_KIT) && defined(ASH_FOREST_BUDGET)
    ASH_LOGI("woodland walk: original forest ground and dirt path, grass, ferns, crowns, boughs, 9 kit models and tree impostors loaded; Balanced budget compiled");
#endif
    ASH_LOGI("assets loaded in %.0f ms",
             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    // No default seed here. This runs on the loader thread, so `if (!gen()) setSeed(default)` raced
    // MainActivity's setSeed(save.seed): when the loader checked before that call and seeded after
    // it, the default world replaced the save's and the same coordinates landed in a different
    // biome. The host always sets the seed (MainActivity before the surface, or a new story).
    return true;
}

std::shared_ptr<const WorldGen> Engine::gen() const {
    std::lock_guard<std::mutex> lock(genMutex_);
    return gen_;
}

void Engine::startSeed(uint32_t seed) { selectSeed(seed, true); }
void Engine::setSeed(uint32_t seed) { selectSeed(seed, false); }

void Engine::selectSeed(uint32_t seed, bool asyncFirst) {
    std::lock_guard<std::mutex> request(seedRequestMutex_);
    if (!seed) seed = 1;
    if (asyncFirst && seed_.load() == seed) return; // Activity recreation during first load
    if (firstSeedThread_.joinable()) firstSeedThread_.join();
    if (seed_.load() == seed) return;
    const bool first = seed_.load() == 0;
    if (first) {
        // Set the default before returning: the Activity may immediately restore its
        // saved clock and pose. The worker must not overwrite them when it publishes.
        clockHours_.store(8.f);
        seed_.store(seed);
    }
    auto build = [this, seed, first] {
        const auto start = std::chrono::steady_clock::now();
        auto g = std::make_shared<const WorldGen>(seed);
        ASH_LOGI("seed setup in %.0f ms", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        std::lock_guard<std::mutex> stateLock(worldStateMutex_);
        {
            std::lock_guard<std::mutex> lock(genMutex_);
            gen_ = std::move(g);
        }
        if (!first) { seed_.store(seed); clockHours_.store(8.f); }
        {
            std::lock_guard<std::mutex> lock(jobMutex_);
            jobs_.clear();
        }
        genId_.fetch_add(1);
        flags_.fetch_and(~STATE_READY);
        spawnPending_ = true;
    };
    if (asyncFirst && first) firstSeedThread_ = std::thread(build);
    else build();
}

void Engine::restorePose(float x, float z, float yaw, float pitch) {
    std::lock_guard<std::mutex> lock(poseMutex_);
    pendingPose_[0] = x;
    pendingPose_[1] = z;
    pendingPose_[2] = yaw;
    pendingPitch_ = pitch;
    posePending_ = true;
    flags_.fetch_and(~STATE_READY);  // the veil stays up until the ground there is built
}

// ---------------------------------------------------------------- streaming

void Engine::worker() {
    lowerThreadPriority();
    for (;;) {
        Job job;
        std::shared_ptr<const WorldGen> g;
        {
            std::unique_lock<std::mutex> lock(jobMutex_);
            jobCv_.wait(lock, [&] { return quit_.load() || !jobs_.empty(); });
            if (quit_.load()) return;
            // Rank by chunk bounds, not centre, so nearby collision geometry comes first.
            const float fx = focusX_.load(), fz = focusZ_.load();
            size_t best = 0;
            float bd = 1e18f;
            for (size_t i = 0; i < jobs_.size(); ++i) {
                float d = chunkDistanceSq(fx, fz, jobs_[i].cx, jobs_[i].cz);
                if (d < bd) { bd = d; best = i; }
            }
            job = jobs_[best];
            jobs_.erase(jobs_.begin() + best);
        }
        g = gen();
        if (!g || job.gen != genId_.load()) continue;
        auto w = std::make_unique<World>();
        { ProcBakeScope bake(job.bakeAmp);
          w->build(*g, job.cx, job.cz, job.lod, textures_, meshes_, job.budget, job.fractal); }
        std::lock_guard<std::mutex> lock(jobMutex_);
        done_.push_back({job, std::move(w)});
    }
}

void Engine::resetWorld() {
    renderer_.clearChunks();
    chunks_.clear();
    pending_.clear();
    {
        std::lock_guard<std::mutex> lock(jobMutex_);
        jobs_.clear();
        done_.clear();
    }
    heads_.clear();
    walkBlend_.clear();
    paceBlend_.clear();
    resetCombat(true);
    npcAgents_.clear();
    beastAgents_.clear();
    carcassSites_.clear();
    pathCursor_ = 0;
    bgTickAcc_ = 0.f;
    time_ = 0.f;
    peopleT_ = 0.f;
    builtGen_ = genId_.load();
}

void Engine::stream(bool all) {
    auto g = gen();
    if (!g) return;
    const bool fractalNow = currentQuality().fractal;
    if (fractalNow && assetsReady_.load() && fractalVariantCount("af_oak_") == 0 && !textures_.layers.empty()) {
        // Prewarm before any job is queued, on this (stream) thread: the first
        // generation wins the resolver's layers for the whole session, so it
        // must happen here — under worldStateMutex_ and off the chunk workers —
        // not whichever worker happens to touch a fractal family first.
        ensureFractalTrees(fractalFamilies(), resolveFractalLayers(textures_), &textures_);
    }
    const uint32_t bk = procBakeKey();
    if (bk != seenBakeKey_) {
        // The bake appeared or toggled: cached heights predate it by up to
        // +-11 cm (grain + field). Refresh the probe cache here; loaded
        // chunks rebuild below via their recorded bakeKey.
        seenBakeKey_ = bk;
        probe_.gen = g.get();
        probe_.enableHeightCache();
        // The near-grass ring seats tufts on ground() heights of the OLD amp;
        // force its rebuild now (it otherwise only moves with the player).
        nearAtX_ = 1e9f;
    }
    if (builtGen_ != genId_.load() || probe_.gen != g.get()) {
        probe_.gen = g.get();
        probe_.enableHeightCache();
    }
    if (builtGen_ != genId_.load()) {
        resetWorld();
    }
    if (spawnPending_.exchange(false)) {
        visibleHazeEnd_ = 0.f;
        std::lock_guard<std::mutex> lock(poseMutex_);
        if (!posePending_) {
            float yaw = 0;
            Vec3 s = g->spawn(&yaw);
            player_.x = s.x;
            player_.z = s.z;
            player_.yaw = yaw;
            camPos_ = {s.x, s.y + kEye, s.z};
        }
    }
    {
        std::lock_guard<std::mutex> lock(poseMutex_);
        if (posePending_) {
            resetCombat(true);
            player_.x = pendingPose_[0];
            player_.z = pendingPose_[1];
            player_.yaw = pendingPose_[2];
            if (std::fabs(pendingPitch_) <= 1.15f) player_.pitch = pendingPitch_;
            player_.vx = player_.vz = 0;
            posePending_ = false;
            visibleHazeEnd_ = 0.f;
            placeTimer_ = gatherTimer_ = 0;
            flags_.fetch_and(~STATE_READY);  // the veil stays up until the ground here is in
            camPos_ = {player_.x, g->height(player_.x, player_.z) + kEye, player_.z};
            updateAtmosphere(0.f, true);
        }
    }
    const float px = player_.x, pz = player_.z;
    focusX_.store(px);
    focusZ_.store(pz);
    const int pcx = (int)std::floor(px / kChunk), pcz = (int)std::floor(pz / kChunk);
    auto boxDist = [&](int cx, int cz) { return chunkDistance(px, pz, cx, cz); };
    const bool arriving = !sync_ && !(flags_.load() & STATE_READY);
    // drop what's out of range
    bool nearChanged = false;
    for (auto it = chunks_.begin(); it != chunks_.end();) {
        const World& w = *it->second.w;
        if (std::max(std::abs(w.cx - pcx), std::abs(w.cz - pcz)) > kRing + 1) {
            if (it->second.uploaded) renderer_.removeChunk(w);
            it = chunks_.erase(it);
        } else {
            ++it;
        }
    }
    // Ask for playable ground first. Drop queued work that's no longer needed (for example,
    // from the old location after fast travel); in-flight jobs can finish and be discarded.
    for (auto it = pending_.begin(); it != pending_.end();) {
        const int cx = (int32_t)((uint64_t)it->first >> 32), cz = (int32_t)it->first;
        if (std::max(std::abs(cx - pcx), std::abs(cz - pcz)) > kRing || (arriving && boxDist(cx, cz) > kPlayableRadius))
            it = pending_.erase(it);
        else ++it;
    }
    std::vector<Job> want;
    const uint32_t gid = genId_.load();
    for (int dz = -kRing; dz <= kRing; ++dz)
        for (int dx = -kRing; dx <= kRing; ++dx) {
            const int cx = pcx + dx, cz = pcz + dz;
            const float d = boxDist(cx, cz);
            if (arriving && d > kPlayableRadius) continue;
            const int64_t k = key(cx, cz);
            const bool budget = forestBudgetPreset_.load() && trailStudy::budgetArea(g->seed(),(cx+.5f)*kChunk,(cz+.5f)*kChunk,kChunk*.708f);
            auto it = chunks_.find(k);
            int lod = d < kFullLod ? World::CHUNK_FULL : d < kNearLod ? World::CHUNK_MID : World::CHUNK_FAR;
            if (it != chunks_.end()) {
                const int have = it->second.w->detail;
                if (have == World::CHUNK_FULL && d < kFullKeep) lod = World::CHUNK_FULL;
                else if (have != World::CHUNK_FAR && lod == World::CHUNK_FAR && d < kNearKeep) lod = World::CHUNK_MID;
                // A chunk built before the bake field existed (or under another
                // amplitude) has different heights: queue a rebuild at the same
                // lod instead of skipping. requestKey covers queued jobs only,
                // not loaded ones.
                if (have == lod && it->second.w->balancedBudget == budget && it->second.bakeKey == bk &&
                    it->second.fractal == fractalNow) {
                    pending_.erase(k);  // cancel an unneeded LOD change if we moved back
                    continue;
                }
            }
            auto p = pending_.find(k);
            Job job{cx,cz,lod,gid,budget,bk,gProcBakeAmp.load(std::memory_order_relaxed),fractalNow};
            if (p != pending_.end() && p->second == job.requestKey()) continue;
            pending_[k] = job.requestKey();
            want.push_back(job);
        }
    // Take finished chunks: a few per frame (uploads cost a few ms each), all while loading.
    std::vector<std::pair<Job, std::unique_ptr<World>>> got;
    if (sync_) {
        for (const Job& j : want) {
            auto w = std::make_unique<World>();
            { ProcBakeScope bake(j.bakeAmp);
              w->build(*g, j.cx, j.cz, j.lod, textures_, meshes_, j.budget, j.fractal); }
            got.push_back({j, std::move(w)});
        }
    }
    {
        std::lock_guard<std::mutex> lock(jobMutex_);
        auto obsolete = [&](const Job& j) {
            auto p = pending_.find(key(j.cx, j.cz));
            return j.gen != gid || p == pending_.end() || p->second != j.requestKey();
        };
        jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(), obsolete), jobs_.end());
        if (!sync_ && !want.empty()) {
            jobs_.insert(jobs_.end(), want.begin(), want.end());
            jobCv_.notify_all();
        }
        done_.erase(std::remove_if(done_.begin(), done_.end(), [&](const auto& entry) { return obsolete(entry.first); }), done_.end());
        size_t n = all || arriving || sync_ ? done_.size() : std::min<size_t>(done_.size(), 2);
        // nearest first
        std::sort(done_.begin(), done_.end(), [&](const auto& a, const auto& b) {
            return boxDist(a.first.cx, a.first.cz) < boxDist(b.first.cx, b.first.cz);
        });
        for (size_t i = 0; i < n; ++i) got.push_back(std::move(done_[i]));
        done_.erase(done_.begin(), done_.begin() + n);
    }
    for (auto& [job, w] : got) {
        const int64_t k = key(job.cx, job.cz);
        if (job.gen != gid) continue;
        auto p = pending_.find(k);
        if (p == pending_.end() || p->second != job.requestKey()) continue;  // superseded
        pending_.erase(p);
        if (std::max(std::abs(job.cx - pcx), std::abs(job.cz - pcz)) > kRing + 1) continue;
        auto it = chunks_.find(k);
        const bool replacing = it != chunks_.end() && it->second.uploaded;
        // Hand the old World to the renderer so its GPU chunk survives the short dithered
        // detail handover instead of being freed on the spot.
        std::unique_ptr<World> old;
        if (replacing) old = std::move(it->second.w);
        Loaded l;
        l.w = std::move(w);
        l.bakeKey = job.bakeKey;  // what the job actually built with, not today's preset
        l.fractal = job.fractal;
        reconcileChunkAgents(*l.w);
        reconcileChunkBeasts(*l.w);
        if (glReady_) {
            renderer_.addChunk(*l.w, replacing, std::move(old));
            l.uploaded = true;
        }
        if (boxDist(job.cx, job.cz) < 60.f) nearChanged = true;
        chunks_[k] = std::move(l);
    }
    if (nearChanged) gatherTimer_ = 0;
    // dense grass ring: install a finished build, then ask for a new one every few metres walked
    {
        std::unique_ptr<MeshBuilder> ring;
        std::vector<World::Cell> ringCells;
        {
            std::lock_guard<std::mutex> lock(nearMutex_);
            if (nearBuild_ && nearBuildGen_ == gid) {
                ring = std::move(nearBuild_);
                ringCells = std::move(nearBuildCells_);
            }
        }
        if (ring && glReady_) renderer_.setNearGrass(*ring, std::move(ringCells));
    }
    // Rebuild every 1.5 m, not every 3.5: each rebuild adds the crescent of cells that was outside
    // the old disc, and the density taper only makes that crescent sparse where it is thin. At
    // 3.5 m the band just ahead of the player gained up to 7 tufts/m2 in one frame, which is the
    // "grass appearing out of thin air" pop. At 1.5 m it peaks near the chunk scatter's own 2/m2.
    if (glReady_ && std::hypot(px - nearAtX_, pz - nearAtZ_) > 1.5f) {
        nearAtX_ = px;
        nearAtZ_ = pz;
        std::lock_guard<std::mutex> lock(nearMutex_);
        nearReqX_ = px;
        nearReqZ_ = pz;
        nearReqGen_ = gid;
        nearRequest_ = true;
        nearCv_.notify_one();
    }
    updateGroundCoverage();
}

void Engine::updateGroundCoverage() {
    const float px = player_.x, pz = player_.z;
    const int pcx = (int)std::floor(px / kChunk), pcz = (int)std::floor(pz / kChunk);
    float radius = kRing * kChunk;
    bool playable = true;
    for (int dz = -kRing; dz <= kRing; ++dz)
        for (int dx = -kRing; dx <= kRing; ++dx) {
            const int cx = pcx + dx, cz = pcz + dz;
            const auto it = chunks_.find(key(cx, cz));
            if (it == chunks_.end() || !it->second.uploaded) {
                radius = std::min(radius, chunkDistance(px, pz, cx, cz));
            } else if (it->second.w->detail != World::CHUNK_FULL && chunkDistance(px, pz, cx, cz) < kPlayableFullRadius) {
                playable = false;
            }
        }
    loadedRadius_ = radius;
    if (playable && radius > kPlayableRadius && !(flags_.load() & STATE_READY)) {
        // A travel request can arrive while we're uploading the previous location's chunks.
        std::lock_guard<std::mutex> lock(poseMutex_);
        if (!posePending_) flags_.fetch_or(STATE_READY);
    }
}

bool Engine::collisionGroundReady(float x, float z) const {
    const int minX = (int)std::floor((x - kCollisionRadius) / kChunk), maxX = (int)std::floor((x + kCollisionRadius) / kChunk);
    const int minZ = (int)std::floor((z - kCollisionRadius) / kChunk), maxZ = (int)std::floor((z + kCollisionRadius) / kChunk);
    for (int cz = minZ; cz <= maxZ; ++cz)
        for (int cx = minX; cx <= maxX; ++cx) {
            if (chunkDistance(x, z, cx, cz) > kCollisionRadius) continue;
            const auto it = chunks_.find(key(cx, cz));
            if (it == chunks_.end() || !it->second.uploaded || it->second.w->detail != World::CHUNK_FULL) return false;
        }
    return true;
}

template <class F>
void Engine::forNear(float radius, F&& f) const {
    const int pcx = (int)std::floor(player_.x / kChunk), pcz = (int)std::floor(player_.z / kChunk);
    const int r = (int)std::ceil(radius / kChunk);
    for (int dz = -r; dz <= r; ++dz)
        for (int dx = -r; dx <= r; ++dx) {
            auto it = chunks_.find(key(pcx + dx, pcz + dz));
            if (it == chunks_.end()) continue;
            const World& w = *it->second.w;
            float bx = std::max({w.x0() - player_.x, 0.f, player_.x - (w.x0() + kChunk)});
            float bz = std::max({w.z0() - player_.z, 0.f, player_.z - (w.z0() + kChunk)});
            if (std::hypot(bx, bz) <= radius) f(w);
        }
}

// ---------------------------------------------------------------- GL thread

bool Engine::onSurfaceCreated() {
    preload();
    glReady_ = false;  // a new GL context: init once the packs are in
    return true;
}

void Engine::preload() {
    // The packs are ~165 MB; loading them in onSurfaceCreated blocked the GL thread for ~8 s while
    // GLSurfaceView held the UI thread in surfaceChanged, so every cold start ANRed. Load them in
    // the background (started before the surface exists) and do the GL work on the first frame.
    if (loadStarted_.exchange(true)) return;
    loader_ = std::thread([this] {
        bool ok = loadAssets();
        assetsOk_.store(ok);
        assetsReady_.store(true);
        jobCv_.notify_all();  // the builders wait for the packs
    });
}

bool Engine::finishGlInit() {
    if (!assetsOk_.load()) return false;
    const auto start = std::chrono::steady_clock::now();
    audio_.start();
    int level = quality_.load();
    gfxApplied_ = gfxGen_.load();
    glReady_ = renderer_.init(textures_, currentQuality());
    appliedQuality_ = level;
    if (!glReady_) return false;
    renderer_.setSkies(skies_);
    renderer_.resize(width_, height_);
    // the riding horse: one pack mesh, uploaded once and drawn with its own world matrix and rig
    if (!mountBuilt_) {
        if (const PakMesh* hm = meshes_.find("horse")) {
            mountMesh_ = MeshBuilder();
            appendMesh(mountMesh_, *hm, Mat4::identity(), {1, 1, 1}, 1.f, meshes_.rig("horse"));
            mountBuilt_ = true;
        } else {
            ASH_LOGE("horse mesh missing from the pack");
        }
    }
    if (mountBuilt_) renderer_.setMount(mountMesh_);
    // a new GL context: upload every chunk we already have again
    for (auto& [k, l] : chunks_) {
        renderer_.addChunk(*l.w);
        l.uploaded = true;
    }
    probe_.gen = nullptr;
    haveLast_ = false;
    {
        std::lock_guard<std::mutex> lock(infoMutex_);
        auto str = [](GLenum e) { const GLubyte* s = glGetString(e); return s ? std::string((const char*)s) : "?"; };
        GLint samples = 0;
        glGetIntegerv(GL_SAMPLES, &samples);
        glInfo_ = "gpu: " + str(GL_RENDERER) + "\ngl: " + str(GL_VERSION) + "\nsurface msaa: " + std::to_string(samples);
    }
    ASH_LOGI("renderer ready in %.0f ms", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    return true;
}

void Engine::onSurfaceChanged(int w, int h) {
    width_ = std::max(1, w);
    height_ = std::max(1, h);
    if (glReady_) renderer_.resize(width_, height_);
}

std::string Engine::frameStats() {
    char buf[360];
    const int* c = renderer_.catTris;
    std::snprintf(buf, sizeof buf, "cpu ms: stream %.2f update %.2f submit %.2f (soft %.3f, %d chests; cloth %.3f, %d garments) | draws %d, tris %dk (op %d cl %d ter %d fol %d clc %d gr %d), shadow %dk x%d",
                  msStream_, msUpdate_, msRender_, msSoft_, softSimmed_, msCloth_, clothSimmed_,
                  renderer_.drawCalls(), renderer_.triangles() / 1000, c[0] / 1000, c[1] / 1000,
                  c[2] / 1000, c[3] / 1000, c[4] / 1000, c[5] / 1000, renderer_.shadowTriangles() / 1000, renderer_.shadowRenders());
    char b2[160];
    std::snprintf(b2, sizeof b2, "\n    update phases ms: player %.2f atmos %.2f game %.2f npc %.2f weather %.2f audio %.2f particles %.2f",
                  phaseMs_[0], phaseMs_[1], phaseMs_[2], phaseMs_[3], phaseMs_[4], phaseMs_[5], phaseMs_[6]);
    char b3[200];
    std::snprintf(b3, sizeof b3, "\n    particle parts ms: smoke %.2f embers %.2f flies %.2f ash/snow %.2f rain %.2f shrines %.2f ambient %.2f",
                  partMs_[0], partMs_[1], partMs_[2], partMs_[3], partMs_[4], partMs_[5], partMs_[6]);
    return std::string(buf) + b2 + b3 + renderer_.budgetStats();
}

std::string Engine::info() {
    char buf[512];
    size_t verts = 0, near = 0;
    for (auto& [k, l] : chunks_) {
        const World& w = *l.w;
        verts += w.opaque.verts.size() + w.foliage.verts.size() + w.terrain.verts.size() + w.grass.verts.size() +
                 w.blades.verts.size() + w.clutter.verts.size() + w.clutterCut.verts.size();
        near += w.lod == 0;
    }
    const float gms = renderer_.gpuMs();
    char scene[160];
    std::snprintf(scene, sizeof scene, "\nscene: %dx%d (dynamic scale %.2f)  gpu ms: %s", renderer_.sceneWidth(),
                  renderer_.sceneHeight(), renderer_.renderScale(),
                  gms < 0 ? "no timer" : std::to_string(gms).substr(0, 5).c_str());
    std::snprintf(buf, sizeof buf, "render: %dx%d  quality level %d\nseed %u at %.0f, %.0f\nchunks: %zu (%zu near), %zu verts\nbiome: %s",
                  width_, height_, appliedQuality_, seed_.load(), player_.x, player_.z, chunks_.size(), near, verts,
                  dominant_ >= 0 ? biomes()[dominant_].id.c_str() : "-");
    const auto& trees = renderer_.forestModels;
    char treeLine[128];
    std::snprintf(treeLine, sizeof treeLine, "\nresident pines/oaks/firs: full %u, mid %u, far %u",
                  trees[0].load(), trees[1].load(), trees[2].load());
    std::string stats = frameStats();
    std::lock_guard<std::mutex> lock(infoMutex_);
    return glInfo_ + "\n" + buf + scene + treeLine + "\n" + stats;
}

void Engine::onDrawFrame() {
    if (!glReady_) {
        if (!assetsReady_.load() || !assetsOk_.load()) return;
        // Kick off the first chunks before the GL thread compiles shaders and uploads textures.
        // On a context rebuild, finishGlInit reuploads the existing chunks instead.
        if (!sync_ && !firstFrame_) {
            // The heightfield bake must exist before the first chunks are
            // built, or the spawn ring is baked with amp 0 and needs a rebuild.
            // Generation is pure CPU; the GL thread only uploads later.
            // The amp is published (not just the field) so the bake is live
            // from the first queued job; a failed upload clears it again.
            {
                const Quality& cq = currentQuality();
                if (cq.procedural) {
                    generateProcTextures();
                    if (cq.displacement) setProcBakeAmp(0.10f);
                }
                // Fractal templates prewarm inside stream() below, under the
                // same quality snapshot its jobs are queued with.
            }
            std::lock_guard<std::mutex> stateLock(worldStateMutex_);
            stream(true);
        }
        if (!finishGlInit()) return;
    }
    auto now = std::chrono::steady_clock::now();
    float raw = haveLast_ ? std::chrono::duration<float>(now - last_).count() : 1.f / 60.f;
    last_ = now;
    haveLast_ = true;

    int q = quality_.load();
    const int gen = gfxGen_.load();
    if (q != appliedQuality_ || gen != gfxApplied_) {
        appliedQuality_ = q;
        gfxApplied_ = gen;
        renderer_.setQuality(currentQuality());
    }
    auto ms = [](std::chrono::steady_clock::time_point a) {
        return std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - a).count();
    };
    auto t0 = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> stateLock(worldStateMutex_);
    const bool wasReady = flags_.load() & STATE_READY;
    stream(!wasReady);
    msStream_ = msStream_ * 0.9f + ms(t0) * 0.1f;
    if (!wasReady && (flags_.load() & STATE_READY) && !readyLogged_) {
        readyLogged_ = true;
        ASH_LOGI("world ready in %.0f ms (last stream %.0f ms, %zu chunks)",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - born_).count(), ms(t0),
                 chunks_.size());
    }
    if (!(flags_.load() & STATE_READY)) {
        haveLast_ = false;  // building the ground under you: don't count it as a frame
        updateAtmosphere(0.f, true);
        return;
    }
    t0 = std::chrono::steady_clock::now();
    if (paused_.load()) haveLast_ = false;  // no catch-up jump after resuming
    else update(std::min(raw, 0.05f));
    msUpdate_ = msUpdate_ * 0.9f + ms(t0) * 0.1f;
    t0 = std::chrono::steady_clock::now();
    renderer_.render(frameParams());
    if (!firstFrame_) {
        firstFrame_ = true;
        ASH_LOGI("first frame in %.0f ms",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - born_).count());
    }
    msRender_ = msRender_ * 0.9f + ms(t0) * 0.1f;
    // CPU time of this frame up to handing it to the driver (the GPU runs asynchronously)
    float cpu = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - now).count();
    cpuMs_.store(cpuMs_.load() * 0.9f + cpu * 0.1f);
    draws_.store(renderer_.drawCalls());
    gpuMsOut_.store(renderer_.gpuMs());
    scaleOut_.store(renderer_.renderScale());

    fpsFrames_++;
    fpsTime_ += raw;
    if (fpsTime_ >= 0.5f) {
        fps_.store(fpsFrames_ / fpsTime_);
        fpsFrames_ = 0;
        fpsTime_ = 0;
    }
}

// ---------------------------------------------------------------- input

void Engine::setMove(float x, float y) {
    moveX_.store(clampf(x, -1, 1));
    moveY_.store(clampf(y, -1, 1));
}

void Engine::addLook(float dx, float dy) {
    std::lock_guard<std::mutex> lock(lookMutex_);
    lookDX_ += dx;
    lookDY_ += dy;
}

void Engine::setDialogueOpen(bool open) {
    dialogueOpen_.store(open);
    if (open) { combatButtons_.store(0); combatBlock_.store(false); }
}
void Engine::setQuality(int level) {
    const int tier=std::max(0,std::min(2,level));
    quality_.store(tier); setForestBudgetPreset(tier==QUALITY_BALANCED);
}

void Engine::setGraphics(const Quality& q) {
    std::lock_guard<std::mutex> lock(gfxMutex_);
    gfx_ = q;
    gfxGen_.fetch_add(1);
}

Quality Engine::currentQuality() {
    if (gfxGen_.load() == 0) return qualityFor(quality_.load());
    std::lock_guard<std::mutex> lock(gfxMutex_);
    return gfx_;
}
void Engine::setPaused(bool paused) {
    paused_.store(paused);
    if (paused) {
        combatButtons_.store(0);
        combatBlock_.store(false);
        audio_.pause();
    } else audio_.resume();
}
int Engine::stateFlags() const { return flags_.load(); }

void Engine::setWorldTime(float hours) {
    if (!std::isfinite(hours)) return;
    hours = std::fmod(hours, 24.f);
    clockHours_.store(hours < 0 ? hours + 24.f : hours);
}

// ---------------------------------------------------------------- the world, for the app

std::string Engine::placeInfo() {
    std::lock_guard<std::mutex> lock(talkMutex_);
    return place_;
}

std::string Engine::talkTarget() {
    std::lock_guard<std::mutex> lock(talkMutex_);
    return talkName_;
}

std::string Engine::nearbyPerson() {
    std::lock_guard<std::mutex> lock(talkMutex_);
    return nearbyName_;
}

std::string Engine::mountTarget() {
    std::lock_guard<std::mutex> lock(talkMutex_);
    return mountName_;
}

std::string Engine::peopleNear(float radius) {
    std::string out;
    char buf[96];
    for (const auto& kv : chunks_) {
        if (!kv.second.w) continue;
        for (const auto& p : kv.second.w->people) {
            if (std::hypot(p.pos.x - camPos_.x, p.pos.z - camPos_.z) > radius) continue;
            if (!out.empty()) out += ';';
            std::snprintf(buf, sizeof buf, "|%.2f|%.2f|%.3f", p.pos.x, p.pos.z, p.yaw);
            out += p.key + "|" + p.mesh + buf;
            // the mind's one-line readout (iq, band, age, arcs, mastered crafts, trick counters)
            auto ait = npcAgents_.find(p.key);
            if (!p.beast && ait != npcAgents_.end() && ait->second.init)
                out += "|" + ait->second.mind.summary();
        }
    }
    return out;
}

float Engine::softOffset(const std::string& key) {
    auto it = softs_.find(key);
    if (it == softs_.end() || !it->second.live) return -1.f;
    return it->second.maxOffset();
}

float Engine::tailOffset(const std::string& key) {
    auto it = tails_.find(key);
    if (it == tails_.end() || !it->second.live) return -1.f;
    return length(it->second.p[TailRig::kSegs] - it->second.restTip);
}

float Engine::tailSwing(const std::string& key) {
    // the tip's excursion perpendicular to the rest curve's direction there - the wag and the sweep,
    // without the droop the tip's distance from rest is mostly made of
    auto it = tails_.find(key);
    if (it == tails_.end() || !it->second.live) return -1.f;
    const TailSim& ts = it->second;
    Vec3 d = ts.p[TailRig::kSegs] - ts.restTip;
    Vec3 axis = ts.restDir;
    return length(d - axis * dot(d, axis));
}

// Test lab: displace every live chest from its anchor and drop its velocity. The next substep sees a
// stretched spring, so the shipped spring/damper ring back to rest exactly as it would for a real jolt.
void Engine::softPoke(Vec3 worldOffset) {
    for (auto& kv : softs_) {
        SoftSim& ss = kv.second;
        if (!ss.live) continue;
        for (int h = 0; h < 2; ++h)
            for (int e = 0; e < 2; ++e) {
                ss.pos[h][e] = ss.lastAnchor[h][e] + worldOffset;
                ss.vel[h][e] = {};
            }
    }
}

float Engine::clothOffset(const std::string& key) {
    auto it = cloths_.find(key);
    if (it == cloths_.end() || !it->second.live) return -1.f;
    return it->second.maxOff;
}

std::string Engine::npcReport() {
    struct Entry {
        std::string key;
        const NpcAgent* ag = nullptr;
        const World* w = nullptr;
    };
    std::vector<Entry> list;
    list.reserve(npcAgents_.size());
    for (const auto& kv : npcAgents_) {
        const NpcAgent& ag = kv.second;
        if (!ag.init) continue;
        const World* foundW = nullptr;
        for (const auto& ckv : chunks_) {
            if (!ckv.second.w || ckv.second.w->lod > 0) continue;
            for (const auto& p : ckv.second.w->people)
                if (!p.beast && p.key == kv.first) {
                    foundW = ckv.second.w.get();
                    break;
                }
            if (foundW) break;
        }
        list.push_back({kv.first, &ag, foundW});
    }
    std::sort(list.begin(), list.end(), [](const Entry& a, const Entry& b) { return a.key < b.key; });
    std::string out;
    char buf[160];
    for (const Entry& e : list) {
        const NpcAgent& ag = *e.ag;
        int valid = 1;
        int comp = ag.homeComp;
        if (e.w) {
            const World& w = *e.w;
            const NavGrid& nav = w.nav();
            int ix = 0, iz = 0;
            const bool onCell = nav.worldToCell(ag.pos.x, ag.pos.z, ix, iz) && nav.walkable(ix, iz);
            const bool blk = w.blocked(ag.pos.x, ag.pos.z, 0.25f);
            const bool wet = w.waterDepth(ag.pos.x, ag.pos.z) > 0.15f;
            valid = (onCell && !blk && !wet) ? 1 : 0;
            comp = nav.worldToCell(ag.pos.x, ag.pos.z, ix, iz) ? nav.component(ix, iz) : 0;
        }
        const float moved = std::hypot(ag.pos.x - ag.home.x, ag.pos.z - ag.home.z);
        if (!out.empty()) out += ';';
        std::snprintf(buf, sizeof buf, "|%s|%.2f|%.2f|%.3f|%.2f|%.2f|%d|%d",
                      ag.tier == NpcAgent::TIER_FOREGROUND ? "fg" : "bg",
                      ag.pos.x, ag.pos.z, ag.yaw, ag.speed, moved, valid, comp);
        out += e.key + buf;
    }
    return out;
}

std::string Engine::beastReport() {
    struct Entry {
        std::string key;
        std::string mesh;
        const BeastAgent* ag = nullptr;
    };
    std::vector<Entry> list;
    for (const auto& ckv : chunks_) {
        if (!ckv.second.w || ckv.second.w->lod > 0) continue;
        for (const auto& p : ckv.second.w->people) {
            if (!p.beast || p.key.empty()) continue;
            auto it = beastAgents_.find(p.key);
            if (it != beastAgents_.end() && it->second.init)
                list.push_back({p.key, p.mesh, &it->second});
        }
    }
    std::sort(list.begin(), list.end(), [](const Entry& a, const Entry& b) { return a.key < b.key; });
    static const char* kStates[] = {"graze", "wander", "alert", "stalk", "chase", "threaten", "flee", "feed", "dead"};
    std::string out;
    char buf[160];
    for (const Entry& e : list) {
        const BeastAgent& ag = *e.ag;
        int st = (int)ag.state;
        const char* sname = (st >= 0 && st < 9) ? kStates[st] : "graze";
        if (!out.empty()) out += ';';
        std::snprintf(buf, sizeof buf, "|%s|%s|%.2f|%.2f|%.3f|%.2f|%.2f|%.2f",
                      e.mesh.c_str(), sname, ag.pos.x, ag.pos.z, ag.yaw, ag.speed, ag.hunger, ag.stamina);
        out += e.key + buf;
    }
    return out;
}

std::string Engine::structuresNear(float x, float z, float radius) {
    auto g = gen();
    if (!g) return "";
    std::vector<Structure> list;
    g->structuresNear(x, z, radius, list);
    std::string out;
    char buf[64];
    for (const auto& s : list) {
        if (!out.empty()) out += ';';
        std::snprintf(buf, sizeof buf, "|%.1f|%.1f|", s.x, s.z);
        out += std::string(structureKindName(s.kind)) + buf + s.name + "|" + std::to_string((long long)s.id);
    }
    return out;
}

std::string Engine::worldFacts() {
    auto g = gen();
    std::string out = "home|" + (g ? g->spawnVillage().name : std::string());
    out += "|lands|";
    bool first = true;
    for (const auto& b : biomes()) {
        if (b.role == BiomeRole::OCEAN) continue;  // the sea holds no people
        if (!first) out += ";";
        first = false;
        out += b.title;
    }
    out += "|places|";
    for (int k = 1; k < 16; ++k) {
        const char* n = structureKindName((StructureKind)k);
        if (!*n) break;  // the kinds are contiguous; NONE and anything past the last are nameless
        if (k > 1) out += ";";
        out += n;
    }
    return out;
}

std::vector<uint32_t> Engine::mapImage(float x, float z, float mpp, int size) {
    std::vector<uint32_t> out;
    auto g = gen();
    if (!g || size <= 0 || size > 1024) return out;
    out.resize((size_t)size * size);
    g->mapImage(x, z, mpp, size, out.data());
    return out;
}

// ---------------------------------------------------------------- simulation

void Engine::update(float dt) {
    // Effects play in real time through the stop; the clock, locomotion, NPCs and weather don't.
    updateCombatSparks(dt);
    combatAcc_ = std::min(combatAcc_ + dt, 4.f * kCombatTick);
    const bool frozen = hitstopFrames_ > 0;
    if (!frozen) updatePlayer(dt);
    while (combatAcc_ + 1e-6f >= kCombatTick) {
        combatAcc_ = std::max(0.f, combatAcc_ - kCombatTick);
        if (hitstopFrames_ > 0) --hitstopFrames_;
        else if (!frozen) {
            updateCombat(kCombatTick);
            if (hitstopFrames_ > 0) { combatAcc_ = 0; break; }
        }
    }
    if (!frozen) updateSimulation(dt);
}

void Engine::updateSimulation(float dt) {
    time_ += dt;
    // the world clock: one in-game day per kDaySeconds of play, so a village's day can be seen in one sitting
    clockHours_.store(std::fmod(clockHours_.load() + dt * (24.f / kDaySeconds), 24.f));
    auto lap = [&, t = std::chrono::steady_clock::now()](int i) mutable {
        auto n = std::chrono::steady_clock::now();
        phaseMs_[i] = phaseMs_[i] * 0.9f + std::chrono::duration<float, std::milli>(n - t).count() * 0.1f;
        t = n;
    };
    updateMount(dt);
    lap(0);
    updateAtmosphere(dt, false);
    lap(1);
    updateGame(dt);
    lap(2);
    updateNpc(dt);
    updateBeasts(dt);
    lap(3);
    updateTemperature(dt);
    lap(4);
    updateWeather(dt);
    lap(5);
    updateAudio(dt);
    lap(6);
    updateParticles(dt);

    float t = time_;
    flicker_ = 0.5f + std::sin(t * 11.3f) * 0.22f + std::sin(t * 6.7f + 1.3f) * 0.16f;
    float flicker2 = 0.5f + std::sin(t * 9.1f + 2.0f) * 0.22f + std::sin(t * 5.3f + 0.4f) * 0.16f;
    for (int i = 0; i < 2; ++i) {
        float f = i == 0 ? flicker_ : flicker2;
        int kind = i < (int)lights_.size() ? lights_[i].kind : 1;
        light_[i] = kind == 2 ? 12.5f + std::sin(t * 8.1f) * 1.2f + std::sin(t * 13.7f) * 0.7f : 7.5f + f * 4.5f;
    }
}

// The horse: a single rigid mesh the engine owns, so streaming a chunk out from under it never moves
// it. It follows the player when mounted, and finds you again if you leave it behind.
void Engine::updateMount(float dt) {
    const int req = mountReq_.exchange(0);
    const float dist = std::hypot(mountPos_.x - player_.x, mountPos_.z - player_.z);
    if ((req == 1 || (req == 3 && !riding_)) && !riding_ && mountAlive_ && dist < 3.6f &&
        duelKey_.empty() && playerCombat_.current_state == CombatState::Idle) {
        riding_ = true;
        player_.vx = player_.vz = 0;
    } else if ((req == 2 || req == 3) && riding_) {
        riding_ = false;
        // Step off on the left if the collision geometry there has streamed in.
        const float x = mountPos_.x - std::cos(player_.yaw) * 1.7f;
        const float z = mountPos_.z + std::sin(player_.yaw) * 1.7f;
        if (collisionGroundReady(x, z)) { player_.x = x; player_.z = z; }
        player_.vx = player_.vz = 0;
    }
    if (!mountAlive_ && probe_.gen) {
        Vec3 fwd{-std::sin(player_.yaw), 0, -std::cos(player_.yaw)};
        mountPos_ = {player_.x + fwd.x * 3.5f, 0, player_.z + fwd.z * 3.5f};
        mountPos_.y = probe_.height(mountPos_.x, mountPos_.z);
        mountYaw_ = player_.yaw + PI;
        mountAlive_ = true;
    }
    if (riding_) {
        mountPos_ = {player_.x, probe_.height(player_.x, player_.z), player_.z};
        mountYaw_ = player_.yaw + PI;
    } else if (mountAlive_ && dist > 60.f) {
        // shortcut: no stable map marker for a horse yet, so it comes back instead of being lost.
        Vec3 fwd{-std::sin(player_.yaw), 0, -std::cos(player_.yaw)};
        mountPos_ = {player_.x + fwd.x * 4.f, 0, player_.z + fwd.z * 4.f};
        mountPos_.y = probe_.height(mountPos_.x, mountPos_.z);
        mountYaw_ = player_.yaw + PI;
    }
    {
        std::lock_guard<std::mutex> lock(talkMutex_);
        mountName_.clear();
        if (riding_) mountName_ = "Riding|0";
        else if (mountAlive_) {
            float d = std::hypot(mountPos_.x - player_.x, mountPos_.z - player_.z);
            if (d < 3.6f) {
                char b[48];
                std::snprintf(b, sizeof b, "Horse|%.1f", d);
                mountName_ = b;
            }
        }
    }
}

void Engine::updatePlayer(float dt) {
    // Talking never freezes you: the world keeps running, you can still look around and walk (walk far
    // enough and the app ends the conversation). Opening one only turns the view towards the speaker.
    {
        std::lock_guard<std::mutex> lock(lookMutex_);
        if (lookDX_ != 0 || lookDY_ != 0) focusT_ = 0;  // looking yourself cancels the auto-turn
        player_.yaw -= lookDX_;
        player_.pitch = clampf(player_.pitch - lookDY_, -1.15f, 1.15f);
        lookDX_ = lookDY_ = 0;
    }
    if (!probe_.gen) return;
    const World* g = &probe_;
    const bool dlg = dialogueOpen_.load();
    float ix = moveX_.load();
    float iz = moveY_.load();
    float len = std::hypot(ix, iz);
    if (len > 1) { ix /= len; iz /= len; }

    Vec3 fwd{-std::sin(player_.yaw), 0, -std::cos(player_.yaw)};
    Vec3 rgt{std::cos(player_.yaw), 0, -std::sin(player_.yaw)};
    // wading slows you down; deeper than the chest you swim (slower still, no running)
    const float depth = g->waterDepth(player_.x, player_.z);
    const float wade = clampf(depth, 0.f, 1.f);
    swim_ = lerpf(swim_, depth > 1.15f ? 1.f : 0.f, 1 - std::exp(-4 * dt));
    // sprint: only pushing forward, on dry-ish ground, with stamina left (~7 s of running, ~5 s to recover)
    const float mobility = combatMovement(playerCombat_);
    const float coldMove = 1.f - 0.20f * coldK_;  // numb, shivering limbs
    const bool sprinting = sprintWanted_.load() && !dlg && iz > 0.5f && wade < 0.35f &&
                           !playerCombat_.winded && mobility == 1.f;
    if (sprinting) {
        playerCombat_.stamina = std::max(0.f, playerCombat_.stamina - dt / lerpf(7.f, 4.5f, coldK_));
        playerCombat_.staminaDelay = 24;
        if (playerCombat_.stamina <= 0) playerCombat_.winded = true;
    }
    staminaOut_.store(playerCombat_.winded ? -std::max(.001f, playerCombat_.stamina) : playerCombat_.stamina);
    sprintK_ = lerpf(sprintK_, sprinting ? 1.f : 0.f, 1 - std::exp(-5 * dt));
    const float topSpeed = lerpf(kWalkSpeed, kSprintSpeed, sprintK_) * (1.f - 0.45f * wade * (1 - swim_)) *
                           (1.f - 0.5f * swim_) * (riding_ ? 2.1f : 1.f) * coldMove;
    Vec3 want = (fwd * iz + rgt * ix) * (topSpeed * mobility);
    float k = 1.f - std::exp(-(len > 0.01f ? 10.f : 14.f) * dt * (1.f - 0.6f * swim_));
    if (playerCombat_.current_state == CombatState::Dodging) {
        want = playerCombat_.dodgeDirection * lerpf(6.2f, 2.f, playerCombat_.frame / 17.f);
        k = 1.f;
    } else if (mobility == 0.f) k = 1.f;  // no residual drift in recovery, lock or stagger
    player_.vx = lerpf(player_.vx, want.x, k);
    player_.vz = lerpf(player_.vz, want.z, k);
    const float px0 = player_.x, pz0 = player_.z;
    player_.x += player_.vx * dt;
    player_.z += player_.vz * dt;
    // Keep looking and rendering if a fast rider catches the streaming frontier, but
    // don't step into a chunk before its full-detail collision geometry is available.
    if ((player_.x != px0 || player_.z != pz0) && !collisionGroundReady(player_.x, player_.z)) {
        player_.x = px0;
        player_.z = pz0;
        player_.vx = player_.vz = 0.f;
    }
    // too steep to climb (cliffs, mountain faces): slide back
    {
        float h0 = g->height(px0, pz0), h1 = g->height(player_.x, player_.z);
        float step = std::hypot(player_.x - px0, player_.z - pz0);
        if (step > 1e-4f && (h1 - h0) / step > 1.35f && depth < 0.5f) {
            player_.x = px0;
            player_.z = pz0;
            player_.vx *= 0.2f;
            player_.vz *= 0.2f;
        }
    }
    float speed = std::hypot(player_.vx, player_.vz);
    bool moving = speed > 0.15f;
    // Phase by ground distance, not by a time curve: a step is a fixed length of ground, so the
    // cadence tracks the speed at every pace (the old pow(speed, 0.6) curve left the feet skating
    // whenever you sped up, because the stride's amplitude never grew with it).
    if (moving) walkPhase_ += speed * dt * (PI / kWalkStride) * (1.f - 0.5f * swim_);

    // colliders of the chunks around you
    forNear(kCollisionRadius, [&](const World& w) {
        for (const auto& c : w.boxes) {
            const float pad = 0.34f;
            if (player_.x > c.minX - pad && player_.x < c.maxX + pad && player_.z > c.minZ - pad && player_.z < c.maxZ + pad) {
                float dl = player_.x - (c.minX - pad), dr = (c.maxX + pad) - player_.x;
                float db = player_.z - (c.minZ - pad), df = (c.maxZ + pad) - player_.z;
                float m = std::min({dl, dr, db, df});
                if (m == dl) player_.x = c.minX - pad;
                else if (m == dr) player_.x = c.maxX + pad;
                else if (m == db) player_.z = c.minZ - pad;
                else player_.z = c.maxZ + pad;
            }
        }
        for (const auto& c : w.circles) {
            float dx = player_.x - c.x, dz = player_.z - c.z;
            float d = std::hypot(dx, dz), mn = c.r + 0.3f;
            if (d < mn && d > 0.0001f) {
                player_.x = c.x + dx / d * mn;
                player_.z = c.z + dz / d * mn;
            }
        }
        for (const auto& p : w.people) {
            if (p.beast) continue;
            auto it = npcAgents_.find(p.key);
            if (it != npcAgents_.end() && it->second.combat.current_state == CombatState::Dead) continue;
            float dx = player_.x - p.pos.x, dz = player_.z - p.pos.z;
            float d = std::hypot(dx, dz), mn = 0.6f;
            if (d < mn && d > 0.0001f) {
                player_.x = p.pos.x + dx / d * mn;
                player_.z = p.pos.z + dz / d * mn;
            }
        }
    });
    if ((player_.x != px0 || player_.z != pz0) && !collisionGroundReady(player_.x, player_.z)) {
        player_.x = px0;
        player_.z = pz0;
        player_.vx = player_.vz = 0.f;
    }

    float bob = moving ? std::sin(walkPhase_) * 0.026f * std::min(speed / kWalkSpeed, 1.6f) : std::sin(time_ * 1.35f) * 0.005f;
    if (swim_ > 0.5f) bob = std::sin(time_ * 1.6f) * 0.05f;  // bobbing in the water
    player_.bob = lerpf(player_.bob, bob, 1 - std::exp(-18 * dt));
    player_.roll = lerpf(player_.roll, -ix * 0.012f + (moving ? std::sin(walkPhase_ * 0.5f) * 0.004f : 0.f), 1 - std::exp(-6 * dt));
    const float ground = g->height(player_.x, player_.z);
    // swimming: the eyes ride just above the surface
    // in the saddle the eyes sit a horse's back above the ground, and the walk bob is the horse's
    const float rideY = riding_ ? 0.92f : 0.f;
    const float eyeY = std::max(ground + kEye + rideY, lerpf(ground + kEye, kSeaLevel + 0.45f, swim_));
    camPos_ = {player_.x, eyeY + player_.bob * (riding_ ? 0.4f : 1.f), player_.z};

    if (dlg && !wasDialogue_) {
        activeKey_.clear();
        if (nearest_.chunk && nearest_.index >= 0) {
            const auto& p = nearest_.chunk->people[nearest_.index];
            activeKey_ = p.key;
            Vec3 h = p.pos + Vec3{0, p.headPivotY + 0.08f, 0};
            float dx = h.x - camPos_.x, dz = h.z - camPos_.z, dy = h.y - camPos_.y;
            focusYaw_ = std::atan2(-dx, -dz);
            focusPitch_ = clampf(std::atan2(dy, std::max(std::hypot(dx, dz), 0.001f)), -0.5f, 0.4f);
            focusT_ = 0.9f;
            focusSettled_ = false;
        }
    }
    if (!dlg) activeKey_.clear();
    wasDialogue_ = dlg;
    if (dlg && focusT_ > 0) {
        focusT_ -= dt;
        player_.yaw = lerpAngle(player_.yaw, focusYaw_, 1 - std::exp(-7 * dt));
        player_.pitch = lerpf(player_.pitch, focusPitch_, 1 - std::exp(-7 * dt));
        if (std::fabs(player_.pitch - focusPitch_) < 0.01f) focusSettled_ = true;
    } else {
        focusSettled_ = dlg;
    }
    poseX_.store(player_.x);
    poseZ_.store(player_.z);
    poseYaw_.store(player_.yaw);
}

// Where you are, as light and air: every biome's settings weighted by how much of it is around you,
// eased over a second or two so crossing a border feels like walking into a different place.
void Engine::updateAtmosphere(float dt, bool snap) {
    auto g = gen();
    if (!g) return;
    const auto& all = biomes();
    const int n = std::min((int)all.size(), 32);
    here_ = g->biomes(camPos_.x, camPos_.z);
    float target[32] = {};
    for (int i = 0; i < here_.n; ++i) target[here_.id[i]] = here_.w[i];
    const float k = snap ? 1.f : 1.f - std::exp(-dt / 1.4f);
    float sum = 0;
    for (int i = 0; i < n; ++i) {
        hereWeights_[i] += (target[i] - hereWeights_[i]) * k;
        sum += hereWeights_[i];
    }
    if (sum <= 1e-5f) { hereWeights_[here_.top()] = 1; sum = 1; }
    for (int i = 0; i < n; ++i) hereWeights_[i] /= sum;
    int dom = 0;
    for (int i = 1; i < n; ++i)
        if (hereWeights_[i] > hereWeights_[dom]) dom = i;
    dominant_ = dom;

    Atmosphere a;
    a.sunColor = {0, 0, 0};
    a.groundBounce = a.fogTint = a.grade = a.waterShallow = a.waterDeep = {0, 0, 0};
    a.ambientSky = a.ambientGround = a.exposure = a.toon = a.sunElevation = 0;
    a.hazeStart = a.hazeEnd = 0;
    float skyScale = 0, skyLift = 0;
    a.skySat = 0;
    float skyW[16] = {};
    for (int i = 0; i < n; ++i) {
        const float w = hereWeights_[i];
        if (w <= 0) continue;
        const Biome& b = all[i];
        a.sunColor = a.sunColor + b.sunColor * (b.sunIntensity * w);
        a.sunElevation += b.sunElevationDeg * (PI / 180.f) * w;
        a.ambientSky += b.ambientSky * w;
        a.ambientGround += b.ambientGround * w;
        a.groundBounce = a.groundBounce + b.groundBounce * w;
        a.fogTint = a.fogTint + b.fogTint * w;
        a.exposure += b.exposure * w;
        a.hazeStart += b.hazeStart * w;
        a.hazeEnd += b.hazeEnd * w;
        a.grade = a.grade + b.grade * w;
        a.toon += b.toon * w;
        a.waterShallow = a.waterShallow + b.waterShallow * w;
        a.waterDeep = a.waterDeep + b.waterDeep * w;
        skyScale += b.skyScale * w;
        a.skySat += b.skySat * w;
        skyLift += b.skySunLiftDeg * (PI / 180.f) * w;
        auto it = std::find(skyNames_.begin(), skyNames_.end(), b.sky);
        if (it != skyNames_.end() && it - skyNames_.begin() < 16) skyW[it - skyNames_.begin()] += w;
    }
    // the sky: the one most of the land around you calls for, faded in over a few seconds
    int best = 0;
    for (int i = 1; i < (int)skyNames_.size() && i < 16; ++i)
        if (skyW[i] > skyW[best]) best = i;
    if (snap || skyTo_ < 0) { skyFrom_ = skyTo_ = best; skyFade_ = 1; }
    else if (best != skyTo_) {
        skyFrom_ = skyFade_ > 0.5f ? skyTo_ : skyFrom_;
        skyTo_ = best;
        skyFade_ = 0;
    }
    skyFade_ = std::min(1.f, skyFade_ + dt / 4.f);
    a.skyA = skyFrom_;
    a.skyB = skyTo_;
    a.skyMix = smoothstep(0.f, 1.f, skyFade_);
    a.skyScaleA = a.skyScaleB = skyScale;
    a.skyLiftA = a.skyLiftB = skyLift;

    // ---- day/night cycle: swing the sun on a constrained arc around the fixed world azimuth ----
    // The cel terminator is a hard band on dot(N, sunDir), so a full 360 sweep would put the sun
    // overhead at noon (flat walls) or behind the camera. Instead it oscillates +-kSunSweep around
    // kSunAzimuth and peaks at the biome's own elevation, so solar noon == the old fixed-sun look.
    {
        const float kSunSweep = 0.95f;   // azimuth half-sweep (~54 deg) dawn -> noon -> dusk
        const float kMaxSunEl = 0.96f;   // cap the peak (~55 deg) so walls never go flat
        const float kMoonEl = 0.45f;     // moon peak elevation (~26 deg): stays raking, never overhead
        const float kMoonInt = 0.55f;    // moonlight is much dimmer than the sun
        const float peakEl = std::min(a.sunElevation, kMaxSunEl);
        const float hour = clockHours_.load();
        const float cyc = (hour - 6.f) / 12.f * PI;  // 0 at 06:00, PI/2 at noon, PI at 18:00
        const float dayCurve = std::sin(cyc);         // +1 noon, 0 at the horizon, -1 midnight
        const float sunEl = peakEl * dayCurve;
        const float sunAz = kSunAzimuth + kSunSweep * std::cos(cyc);
        const float moonEl = kMoonEl * std::max(0.f, -dayCurve);
        const float moonAz = kSunAzimuth + PI - kSunSweep * std::cos(cyc);

        // the sun fades as it dips below the horizon; the moon fades in as it rises. They cross
        // while both are ~0, so handing the light direction from one to the other never pops.
        const float sunVis = smoothstep(-0.06f, 0.05f, sunEl);
        const float moonVis = smoothstep(0.02f, 0.30f, moonEl);
        const bool moonUp = moonVis > sunVis;

        const Vec3 daySun = a.sunColor;  // biome sun colour * intensity
        const Vec3 moonCol = Vec3{0.42f, 0.55f, 0.95f} * kMoonInt;
        a.sunColor = daySun * sunVis + moonCol * moonVis;
        a.sunAzimuth = moonUp ? moonAz : sunAz;
        a.sunElevation = moonUp ? std::max(moonEl, 0.02f) : sunEl;

        // night response: cool + dim the ambient, darken the painted sky, lift exposure a touch and
        // grade towards blue. Driven by the sun's depth below the horizon so twilight stays smooth.
        const float night = smoothstep(0.06f, -0.22f, sunEl);  // 0 day, 1 deep night
        night_ = night;
        a.ambientSky *= lerpf(1.f, 0.16f, night);
        a.ambientGround *= lerpf(1.f, 0.26f, night);
        a.exposure *= lerpf(1.f, 1.3f, night);
        a.grade = a.grade * Vec3{lerpf(1.f, 0.70f, night), lerpf(1.f, 0.80f, night),
                                 lerpf(1.f, 1.18f, night)};
        const float skyDim = lerpf(1.f, 0.10f, night);
        a.skyScaleA *= skyDim;
        a.skyScaleB *= skyDim;
    }

    // An opt-in daylight study at one trail junction. Keep simulation time, moon,
    // weather and camera intact; use only lighting inputs the renderer already has.
    const float clearing = trailStudy::weight(g->seed(), camPos_.x, camPos_.z);
    if (clearing > 0.f) {
        const float w = clearing * smoothstep(.05f, .30f, a.sunElevation)
                        * smoothstep(.3f, .8f, a.sunColor.x) * (1.f - smoothstep(0.f, .55f, wx_.rain));
        a.sunAzimuth += 1.15f * w;  // graze the crowns from the left of the trail
        a.sunElevation *= 1.f - .18f*w;
        a.sunColor = a.sunColor * lerp({1,1,1}, {1.33f,1.19f,.99f}, w);
        a.ambientSky *= 1.f - .24f*w;
        a.ambientGround *= 1.f - .12f*w;
        a.skySat *= 1.f - .46f*w;
        // Keep the first ranks of pines legible. The warmer light carries the
        // foreground; only the distant trees need to merge into the horizon.
        a.hazeStart = lerpf(a.hazeStart, 30.f, w);
        a.hazeEnd = lerpf(a.hazeEnd, 172.f, w);
        a.fogTint = a.fogTint * lerp({1,1,1}, {1.13f,1.01f,.82f}, w);
    }
    atmos_ = a;

    // ambient life follows the strongest biome
    if (all[dom].id != ambientBiome_) {
        ambientBiome_ = all[dom].id;
        probe_.gen = g.get();
        ambient_.build(probe_, ambientBiome_, (uint32_t)dom + 1);
    }
}

void Engine::updateGame(float dt) {
    // the nearest fires, lights and smoke: re-gathered a few times a second
    gatherTimer_ -= dt;
    if (gatherTimer_ <= 0) {
        gatherTimer_ = 0.3f;
        fires_.clear();
        lights_.clear();
        smokeNear_.clear();
        const Vec3 c = camPos_;
        forNear(70.f, [&](const World& w) {
            for (const auto& f : w.fires)
                if (std::hypot(f.pos.x - c.x, f.pos.z - c.z) < 45.f) fires_.push_back(f);
            for (const auto& l : w.lights)
                if (std::hypot(l.pos.x - c.x, l.pos.z - c.z) < 30.f) lights_.push_back(l);
            for (const auto& s : w.smoke)
                if (std::hypot(s.pos.x - c.x, s.pos.z - c.z) < 60.f) smokeNear_.push_back(s);
        });
        auto byDist = [&](auto& v) {
            std::sort(v.begin(), v.end(), [&](const auto& a, const auto& b) {
                return std::hypot(a.pos.x - c.x, a.pos.z - c.z) < std::hypot(b.pos.x - c.x, b.pos.z - c.z);
            });
        };
        byDist(fires_);
        byDist(lights_);
        byDist(smokeNear_);
        if (fires_.size() > 4) fires_.resize(4);
        if (lights_.size() > 2) lights_.resize(2);
        if (smokeNear_.size() > 8) smokeNear_.resize(8);
        // embers rise from the nearest fires (36 each)
        const size_t wantEmbers = fires_.size() * 36 + 60;
        if (embers_.size() != wantEmbers) {
            embers_.resize(wantEmbers);
            for (auto& e : embers_) e.life = e.maxLife = 0;
        }
    }
    // Approximate nearby canopy from loaded foliage cell bounds, for the rustling-leaves bed.
    canopyTimer_ -= dt;
    if (canopyTimer_ <= 0) {
        canopyTimer_ = 0.5f;
        float over = 0, total = 0;
        const Vec3 c = camPos_;
        forNear(26.f, [&](const World& w) {
            for (const auto& cell : w.foliageCells) {
                if (cell.treeGroup >= 0 && cell.treeTier != w.finestTreeTier()) continue;  // one canopy per group
                const float cx = (cell.lo.x + cell.hi.x) * 0.5f, cz = (cell.lo.z + cell.hi.z) * 0.5f;
                if (std::hypot(cx - c.x, cz - c.z) > 26.f) continue;
                total += 1.f;
                if (cell.lo.y > c.y - 1.f) over += 1.f;  // foliage overhead, not underfoot
            }
        });
        const float cover = total > 0.f ? over / total : 0.f;
        // A few low cards should not read as a wood.
        canopy_ = clampf(cover * cover * 3.f, 0.f, 1.f);
    }

    // where you are, for the HUD: the biome and any place you're inside
    const float px = player_.x, pz = player_.z;
    placeTimer_ -= dt;
    if (placeTimer_ <= 0) {
        placeTimer_ = 0.4f;
        auto g = gen();
        std::string where = dominant_ >= 0 ? biomes()[dominant_].title : "";
        std::string inside, kind;
        if (g) {
            std::vector<Structure> near;
            g->structuresNear(px, pz, 0.f, near);
            float best = 1e9f;
            for (const auto& s : near) {
                float d = std::hypot(px - s.x, pz - s.z);
                if (d < s.radius * 1.1f && d < best && s.kind != StructureKind::CAMP) {
                    best = d;
                    inside = s.name;
                    kind = structureKindName(s.kind);
                }
            }
        }
        std::lock_guard<std::mutex> lock(talkMutex_);
        place_ = where + "|" + inside + "|" + kind;
        // the acoustics of the place: a town has voices under everything, and the floor you walk on
        crowdNear_ = inside.empty() ? 0.f : (kind == "city" ? 0.75f : kind == "village" ? 0.55f : 0.2f);
        floorSurface_ = Surface::Stone;
        if (kind == "village" || kind == "city") floorSurface_ = Surface::Wood;
        else if (kind == "ruins" || kind == "outpost") floorSurface_ = Surface::Leaves;
    }
}

void Engine::setMood(const std::string& key, int mood) {
    std::lock_guard<std::mutex> lock(moodMutex_);
    if (mood < MOOD_NEUTRAL || mood > MOOD_SCARED) moods_.erase(key);
    else moods_[key] = mood;
}

Mat4 Engine::idleSway(float t, float phase) {
    float s = std::sin(t * 0.55f + phase);
    float shift = std::sin(t * 0.31f + phase * 1.9f) * 0.02f;  // weight shifts from foot to foot
    return Mat4::translation({shift, 0, 0}) * Mat4::rotZ(s * 0.012f) *
           Mat4::rotY(std::sin(t * 0.37f + phase * 1.7f) * 0.03f);
}

// Breathing: the upper body (weighted per vertex) rises a few millimetres and the chest swells.
Mat4 Engine::breath(float t, float phase, float chestY) {
    float b = 0.5f + 0.5f * std::sin(t * 1.55f + phase * 2.3f);
    return Mat4::translation({0, chestY + b * 0.006f, 0}) * Mat4::scale({1.f + b * 0.008f, 1.f, 1.f + b * 0.025f}) *
           Mat4::translation({0, -chestY, 0});
}

void Engine::reconcileChunkAgents(World& w) {
    if (w.lod > 0 || w.people.empty()) return;
    const NavGrid& nav = w.nav();
    if (nav.empty()) return;

    auto pickSpot = [&](NpcAgent& ag, float minD, float maxD) -> Vec2 {
        for (int tries = 0; tries < 24; ++tries) {
            const float a = ag.rng.range(0.f, 2.f * PI);
            const float r = ag.rng.range(minD, maxD);
            const float gx = ag.home.x + std::cos(a) * r;
            const float gz = ag.home.z + std::sin(a) * r;
            int ix = 0, iz = 0;
            if (!nav.worldToCell(gx, gz, ix, iz) || !nav.walkable(ix, iz)) continue;
            if (ag.homeComp > 0 && nav.component(ix, iz) != ag.homeComp) continue;
            const Vec2 c = nav.cellToWorld(ix, iz);
            if (std::hypot(c.x - ag.pos.x, c.y - ag.pos.z) < 2.f) continue;
            if (w.blocked(c.x, c.y, NavGrid::kAgentRadius)) continue;
            return c;
        }
        return {ag.home.x, ag.home.z};
    };

    for (auto& p : w.people) {
        if (p.beast || p.key.empty()) continue;
        NpcAgent& ag = npcAgents_[p.key];
        if (!ag.init) {
            ag.rng = Rng(hashKey(p.key, seed_.load()));
            // a mind is born: same key + seed => same intellect forever (tail = cat folk, a
            // wider and quicker cognitive spread; everyone else is human for now)
            ag.mind = mind::spawnMind(p.key, seed_.load(), p.tail ? "catfolk" : "human");
            // Ruin mercenaries pick fights; village and outpost life stays non-hostile.
            ag.hostile = p.role == "mercenary";
            int hx = 0, hz = 0;
            if (nav.nearestWalkable(p.pos.x, p.pos.z, hx, hz, 8)) {
                const Vec2 hc = nav.cellToWorld(hx, hz);
                ag.home = {hc.x, w.height(hc.x, hc.y), hc.y};
                ag.homeComp = nav.component(hx, hz);
            } else {
                ag.home = p.pos;
                ag.homeComp = 0;
            }
            ag.pos = ag.home;
            ag.yaw = p.yaw;
            ag.maxSpeed = ag.rng.range(1.1f, 1.4f);
            ag.speed = 0.f;
            ag.walkPhase = p.phase;
            ag.idleUntil = time_ + ag.rng.range(0.5f, 3.0f);
            const Vec2 sp = pickSpot(ag, 2.5f, 12.f);
            ag.bgSpot = {sp.x, w.height(sp.x, sp.y), sp.y};
            ag.bgFlipAt = time_ + ag.rng.range(90.f, 210.f);
            ag.activity = NpcAgent::ACT_IDLE;
            ag.tier = NpcAgent::TIER_BACKGROUND;
            ag.init = true;
        } else {
            int ix = 0, iz = 0;
            if (!w.owns(ag.pos.x, ag.pos.z) || !nav.worldToCell(ag.pos.x, ag.pos.z, ix, iz) ||
                !nav.walkable(ix, iz) || w.blocked(ag.pos.x, ag.pos.z, NavGrid::kAgentRadius)) {
                if (nav.nearestWalkable(ag.pos.x, ag.pos.z, ix, iz, 12, ag.homeComp) ||
                    nav.nearestWalkable(ag.home.x, ag.home.z, ix, iz, 12)) {
                    const Vec2 c = nav.cellToWorld(ix, iz);
                    ag.pos = {c.x, w.height(c.x, c.y), c.y};
                    ag.homeComp = nav.component(ix, iz);
                } else {
                    ag.pos = ag.home;
                }
                ag.path.clear();
                ag.pathIndex = 0;
                ag.speed = 0.f;
            } else {
                ag.pos.y = w.height(ag.pos.x, ag.pos.z);
                if (ag.homeComp <= 0) ag.homeComp = nav.component(ix, iz);
            }
        }
        p.pos = ag.pos;
        p.yaw = ag.yaw;
    }

    if (npcAgents_.size() > 512) {
        std::string worstKey;
        float worstD = -1.f;
        for (const auto& kv : npcAgents_) {
            if (kv.second.tier == NpcAgent::TIER_FOREGROUND) continue;
            const float d = std::hypot(kv.second.pos.x - player_.x, kv.second.pos.z - player_.z);
            if (d > worstD) {
                worstD = d;
                worstKey = kv.first;
            }
        }
        if (!worstKey.empty()) npcAgents_.erase(worstKey);
    }
}

void Engine::updateNpc(float dt) {
    int f = flags_.load() & STATE_READY;
    const bool dlg = dialogueOpen_.load();

    // Mark all agents background initially; foreground loop below promotes those within 60 m.
    for (auto& kv : npcAgents_) kv.second.tier = NpcAgent::TIER_BACKGROUND;

    struct FgRef {
        World* w;
        size_t idx;
        NpcAgent* ag;
    };
    std::vector<FgRef> fg;
    fg.reserve(32);

    const int pcx = (int)std::floor(player_.x / kChunk), pcz = (int)std::floor(player_.z / kChunk);
    for (int dz = -2; dz <= 2; ++dz) {
        for (int dx = -2; dx <= 2; ++dx) {
            auto it = chunks_.find(key(pcx + dx, pcz + dz));
            if (it == chunks_.end() || !it->second.w || it->second.w->lod > 0) continue;
            World& w = *it->second.w;
            for (size_t i = 0; i < w.people.size(); ++i) {
                auto& p = w.people[i];
                if (p.beast || p.key.empty()) continue;
                auto ait = npcAgents_.find(p.key);
                if (ait == npcAgents_.end() || !ait->second.init) {
                    reconcileChunkAgents(w);
                    ait = npcAgents_.find(p.key);
                    if (ait == npcAgents_.end()) continue;
                }
                NpcAgent& ag = ait->second;
                const float d = std::hypot(camPos_.x - ag.pos.x, camPos_.z - ag.pos.z);
                if (d <= 60.f) {
                    if (ag.tier != NpcAgent::TIER_FOREGROUND) {
                        // Entering foreground: ensure agent sits on a walkable cell.
                        int ix = 0, iz = 0;
                        const NavGrid& nav = w.nav();
                        if (!nav.empty() &&
                            (!nav.worldToCell(ag.pos.x, ag.pos.z, ix, iz) || !nav.walkable(ix, iz) ||
                             w.blocked(ag.pos.x, ag.pos.z, NavGrid::kAgentRadius))) {
                            if (nav.nearestWalkable(ag.pos.x, ag.pos.z, ix, iz, 12, ag.homeComp) ||
                                nav.nearestWalkable(ag.home.x, ag.home.z, ix, iz, 12)) {
                                const Vec2 c = nav.cellToWorld(ix, iz);
                                ag.pos = {c.x, w.height(c.x, c.y), c.y};
                            }
                            ag.path.clear();
                            ag.pathIndex = 0;
                        }
                    }
                    ag.tier = NpcAgent::TIER_FOREGROUND;
                    fg.push_back({&w, i, &ag});
                } else {
                    ag.speed = 0.f;
                    p.pos = ag.pos;
                    p.yaw = ag.yaw;
                }
            }
        }
    }

    // Deterministic order for round-robin A* search budgeting.
    std::sort(fg.begin(), fg.end(), [](const FgRef& a, const FgRef& b) {
        return a.w->people[a.idx].key < b.w->people[b.idx].key;
    });

    // Nearest talkable person (computed before and updated after movement so talk freeze knows who's in reach).
    nearest_ = {};
    nearestDist_ = 1e9f;
    for (const FgRef& r : fg) {
        const auto& p = r.w->people[r.idx];
        const float d = std::hypot(camPos_.x - p.pos.x, camPos_.z - p.pos.z);
        if (!r.ag->hostile && d < 16.f && d < nearestDist_) {
            nearestDist_ = d;
            nearest_ = {r.w, (int)r.idx};
        }
    }

    // Round-robin A* budget: at most 2 path searches per frame across all foreground agents.
    int searchesLeft = 2;
    const size_t nFg = fg.size();
    if (nFg > 0) {
        pathCursor_ %= nFg;
        for (size_t step = 0; step < nFg && searchesLeft > 0; ++step) {
            const FgRef& r = fg[(pathCursor_ + step) % nFg];
            World& w = *r.w;
            const auto& p = w.people[r.idx];
            NpcAgent& ag = *r.ag;
            const bool freeze = (dlg && p.key == activeKey_) ||
                                (nearest_.chunk == &w && nearest_.index == (int)r.idx && nearestDist_ < 3.2f);
            if (freeze || p.key == duelKey_ || ag.combat.current_state == CombatState::Dead ||
                !ag.path.empty() || time_ < ag.idleUntil || time_ < ag.repathAt) continue;

            const NavGrid& nav = w.nav();
            if (nav.empty()) continue;
            int sx = 0, sz = 0;
            if (!nav.worldToCell(ag.pos.x, ag.pos.z, sx, sz) || !nav.walkable(sx, sz)) {
                if (!nav.nearestWalkable(ag.pos.x, ag.pos.z, sx, sz, 6, ag.homeComp)) {
                    ag.idleUntil = time_ + ag.rng.range(2.f, 5.f);
                    continue;
                }
            }
            const int32_t comp = nav.component(sx, sz);
            if (comp <= 0) {
                ag.idleUntil = time_ + ag.rng.range(2.f, 5.f);
                continue;
            }

            // Rejection-sample a walkable goal 2-12 m from home, same connected component, >= 2 m away.
            Vec2 candGoal{};
            bool gotGoal = false;
            for (int tries = 0; tries < 16; ++tries) {
                const float ang = ag.rng.range(0.f, 2.f * PI);
                const float rad = ag.rng.range(2.f, 12.f);
                const float gx = ag.home.x + std::cos(ang) * rad;
                const float gz = ag.home.z + std::sin(ang) * rad;
                int gix = 0, giz = 0;
                if (!nav.worldToCell(gx, gz, gix, giz) || !nav.walkable(gix, giz)) continue;
                if (nav.component(gix, giz) != comp) continue;
                const Vec2 gw = nav.cellToWorld(gix, giz);
                if (std::hypot(gw.x - ag.pos.x, gw.y - ag.pos.z) < 2.f) continue;
                if (w.blocked(gw.x, gw.y, NavGrid::kAgentRadius)) continue;
                candGoal = gw;
                gotGoal = true;
                break;
            }
            if (!gotGoal) {
                ag.idleUntil = time_ + ag.rng.range(2.f, 6.f);
                continue;
            }

            --searchesLeft;
            pathCursor_ = (pathCursor_ + step + 1) % nFg;
            if (pathfinder_.findPath(nav, {ag.pos.x, ag.pos.z}, candGoal, ag.path)) {
                ag.goal = candGoal;
                ag.pathIndex = 0;
                ag.stuckT = 0.f;
                ag.backoff = 2.f;
                ag.repathAt = time_ + 1.5f;
                ag.activity = NpcAgent::ACT_WALK;
            } else {
                ag.path.clear();
                ag.repathAt = time_ + ag.backoff;
                ag.backoff = std::min(30.f, ag.backoff * 2.f);
                ag.idleUntil = time_ + ag.rng.range(2.f, 5.f);
                ag.activity = NpcAgent::ACT_IDLE;
            }
        }
    }

    // Foreground per-frame movement, separation steering, and collision resolution.
    for (const FgRef& r : fg) {
        World& w = *r.w;
        auto& p = w.people[r.idx];
        NpcAgent& ag = *r.ag;
        if (p.key == duelKey_ || ag.combat.current_state == CombatState::Dead) {
            p.pos = ag.pos;
            p.yaw = ag.yaw;
            continue;
        }
        const bool freeze = (dlg && p.key == activeKey_) ||
                            (nearest_.chunk == &w && nearest_.index == (int)r.idx && nearestDist_ < 3.2f);
        if (freeze) {
            ag.path.clear();
            ag.pathIndex = 0;
            ag.speed = 0.f;
            ag.activity = NpcAgent::ACT_IDLE;
            ag.idleUntil = std::max(ag.idleUntil, time_ + 1.5f);
            p.pos = ag.pos;
            p.yaw = ag.yaw;
            continue;
        }

        if (ag.pathIndex >= ag.path.size()) {
            ag.path.clear();
            ag.pathIndex = 0;
            ag.speed = lerpf(ag.speed, 0.f, 1.f - std::exp(-10.f * dt));
            ag.activity = NpcAgent::ACT_IDLE;
            p.pos = ag.pos;
            p.yaw = ag.yaw;
            continue;
        }

        // Advance past waypoints within reach.
        while (ag.pathIndex < ag.path.size()) {
            const Vec2 wp = ag.path[ag.pathIndex];
            const float reachR = (ag.pathIndex + 1 == ag.path.size()) ? 0.30f : 0.45f;
            if (std::hypot(wp.x - ag.pos.x, wp.y - ag.pos.z) <= reachR) ++ag.pathIndex;
            else break;
        }
        if (ag.pathIndex >= ag.path.size()) {
            ag.path.clear();
            ag.pathIndex = 0;
            ag.speed = 0.f;
            ag.idleUntil = time_ + ag.rng.range(2.f, 8.f);
            ag.activity = NpcAgent::ACT_IDLE;
            p.pos = ag.pos;
            p.yaw = ag.yaw;
            continue;
        }

        const Vec2 wp = ag.path[ag.pathIndex];
        float dx = wp.x - ag.pos.x, dz = wp.y - ag.pos.z;
        const float dist = std::hypot(dx, dz);
        if (dist > 1e-4f) {
            dx /= dist;
            dz /= dist;
        }

        // Light separation steering away from the player and other foreground agents.
        float sepX = 0.f, sepZ = 0.f;
        auto addSep = [&](float ox, float oz, float rad) {
            const float sx = ag.pos.x - ox, sz = ag.pos.z - oz;
            const float sd = std::hypot(sx, sz);
            if (sd < rad && sd > 1e-4f) {
                const float wSep = (rad - sd) / rad;
                sepX += (sx / sd) * wSep * 0.65f;
                sepZ += (sz / sd) * wSep * 0.65f;
            }
        };
        addSep(player_.x, player_.z, 1.1f);
        for (const FgRef& o : fg) {
            if (o.ag == &ag) continue;
            addSep(o.ag->pos.x, o.ag->pos.z, 0.95f);
        }

        float dirX = dx + sepX, dirZ = dz + sepZ;
        const float dirLen = std::hypot(dirX, dirZ);
        if (dirLen > 1e-4f) {
            dirX /= dirLen;
            dirZ /= dirLen;
        } else {
            dirX = dx;
            dirZ = dz;
        }

        const float stepReq = ag.maxSpeed * dt;
        const float x0 = ag.pos.x, z0 = ag.pos.z;
        float nx = x0 + dirX * stepReq;
        float nz = z0 + dirZ * stepReq;

        // Keep inside the chunk's 1-cell border margin.
        nx = clampf(nx, w.x0() + 1.2f, w.x0() + kChunk - 1.2f);
        nz = clampf(nz, w.z0() + 1.2f, w.z0() + kChunk - 1.2f);

        // Push out of static box and circle colliders (0.30 m radius).
        const float pad = NavGrid::kAgentRadius;
        for (const auto& c : w.boxes) {
            if (nx > c.minX - pad && nx < c.maxX + pad && nz > c.minZ - pad && nz < c.maxZ + pad) {
                const float dl = nx - (c.minX - pad), dr = (c.maxX + pad) - nx;
                const float db = nz - (c.minZ - pad), df = (c.maxZ + pad) - nz;
                const float m = std::min({dl, dr, db, df});
                if (m == dl) nx = c.minX - pad;
                else if (m == dr) nx = c.maxX + pad;
                else if (m == db) nz = c.minZ - pad;
                else nz = c.maxZ + pad;
            }
        }
        for (const auto& c : w.circles) {
            const float cdx = nx - c.x, cdz = nz - c.z;
            const float cd = std::hypot(cdx, cdz), mn = c.r + pad;
            if (cd < mn && cd > 1e-4f) {
                nx = c.x + cdx / cd * mn;
                nz = c.z + cdz / cd * mn;
            }
        }
        // Also don't walk into water, steep cliffs, or unwalkable nav cells.
        const float h0 = w.height(x0, z0), h1 = w.height(nx, nz);
        const float movedStep = std::hypot(nx - x0, nz - z0);
        const NavGrid& nav = w.nav();
        int cix = 0, ciz = 0;
        const bool cellOk = nav.empty() || (nav.worldToCell(nx, nz, cix, ciz) && nav.walkable(cix, ciz));
        if (!cellOk || w.waterDepth(nx, nz) > 0.15f ||
            (movedStep > 1e-4f && std::fabs(h1 - h0) / movedStep > 1.35f)) {
            nx = x0;
            nz = z0;
        }

        const float actualStep = std::hypot(nx - x0, nz - z0);
        ag.pos = {nx, w.height(nx, nz), nz};
        ag.speed = dt > 1e-5f ? actualStep / dt : 0.f;
        ag.walkPhase += actualStep * (PI / kNpcStride);
        if (actualStep > 1e-4f) {
            const float wantYaw = std::atan2(nx - x0, nz - z0);
            ag.yaw = lerpAngle(ag.yaw, wantYaw, 1.f - std::exp(-8.f * dt));
        }

        if (stepReq > 1e-4f && actualStep < stepReq * 0.25f) {
            ag.stuckT += dt;
            if (ag.stuckT > 0.65f) {
                ag.path.clear();
                ag.pathIndex = 0;
                ag.stuckT = 0.f;
                ag.speed = 0.f;
                ag.repathAt = time_ + 1.0f;
                ag.idleUntil = time_ + ag.rng.range(1.f, 3.f);
                ag.activity = NpcAgent::ACT_IDLE;
            }
        } else {
            ag.stuckT = std::max(0.f, ag.stuckT - dt * 0.5f);
        }

        p.pos = ag.pos;
        p.yaw = ag.yaw;
    }

    // Background 1 Hz tick: coarse anchor drift between home and bgSpot without A*.
    bgTickAcc_ += dt;
    if (bgTickAcc_ >= 1.f) {
        const float bgDt = std::floor(bgTickAcc_);
        bgTickAcc_ -= bgDt;
        for (auto& kv : npcAgents_) {
            NpcAgent& ag = kv.second;
            if (!ag.init || ag.tier == NpcAgent::TIER_FOREGROUND ||
                kv.first == duelKey_ || ag.combat.current_state == CombatState::Dead) continue;
            if (time_ >= ag.bgFlipAt) {
                ag.activity = (ag.activity == NpcAgent::ACT_BG_SPOT) ? NpcAgent::ACT_IDLE : NpcAgent::ACT_BG_SPOT;
                ag.bgFlipAt = time_ + ag.rng.range(120.f, 240.f);
            }
            const Vec3& target = (ag.activity == NpcAgent::ACT_BG_SPOT) ? ag.bgSpot : ag.home;
            const float dx = target.x - ag.pos.x, dz = target.z - ag.pos.z;
            const float d = std::hypot(dx, dz);
            const float step = ag.maxSpeed * bgDt;
            if (d <= step || d < 0.05f) {
                ag.pos = target;
                ag.speed = 0.f;
            } else {
                ag.pos.x += (dx / d) * step;
                ag.pos.z += (dz / d) * step;
                if (probe_.gen) ag.pos.y = probe_.height(ag.pos.x, ag.pos.z);
                ag.yaw = std::atan2(dx, dz);
                ag.speed = ag.maxSpeed;
            }
        }
        // Mirror background drift into any loaded LOD-0 chunks beyond the 60 m foreground radius.
        for (auto& ckv : chunks_) {
            if (!ckv.second.w || ckv.second.w->lod > 0) continue;
            World& w = *ckv.second.w;
            for (auto& p : w.people) {
                if (p.beast || p.key.empty()) continue;
                auto ait = npcAgents_.find(p.key);
                if (ait != npcAgents_.end() && ait->second.init &&
                    ait->second.tier == NpcAgent::TIER_BACKGROUND) {
                    p.pos = ait->second.pos;
                    p.yaw = ait->second.yaw;
                }
            }
        }
    }

    // Re-evaluate nearest talkable person and active conversation partner from updated positions.
    nearest_ = {};
    nearestDist_ = 1e9f;
    Talker active;
    float activeDist = 1e9f;
    forNear(16.f, [&](const World& w) {
        for (size_t i = 0; i < w.people.size(); ++i) {
            const auto& p = w.people[i];
            if (p.beast || p.role == "mercenary" || !duelKey_.empty()) continue;
            float d = std::hypot(camPos_.x - p.pos.x, camPos_.z - p.pos.z);
            if (d < nearestDist_) { nearestDist_ = d; nearest_ = {&w, (int)i}; }
            if (!activeKey_.empty() && p.key == activeKey_) { active = {&w, (int)i}; activeDist = d; }
        }
    });
    const bool reach = nearest_.chunk && nearestDist_ < 3.2f;
    if (reach && !dlg) f |= STATE_NEAR_NPC;
    if (focusSettled_) f |= STATE_DIALOGUE_FOCUSED;
    if (swim_ > 0.5f) f |= STATE_SWIMMING;
    flags_.store(f);
    auto describe = [&](const Talker& t) {
        if (!t.chunk) return std::string();
        const auto& p = t.chunk->people[t.index];
        std::string biome = biomes()[std::max(0, std::min((int)biomes().size() - 1, p.biome))].title;
        return p.key + "|" + p.mesh + "|" + p.role + "|" + p.place + "|" + p.kind + "|" + biome;
    };
    std::lock_guard<std::mutex> lock(talkMutex_);
    talkName_ = dlg ? describe(active) : (reach ? describe(nearest_) : std::string());
    nearbyName_.clear();
    // while talking, report the person you're talking to (the app ends the chat if you walk off)
    const Talker& who = dlg && active.chunk ? active : nearest_;
    const float d = dlg && active.chunk ? activeDist : nearestDist_;
    if (who.chunk && (d < 14.f || dlg)) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "|%.1f", d);
        nearbyName_ = describe(who) + buf;
    } else if (dlg && !activeKey_.empty()) {
        nearbyName_ = activeKey_ + "|||||-|99";  // they're gone (their chunk unloaded): far away
    }
}

void Engine::reconcileChunkBeasts(World& w) {
    if (w.lod > 0 || w.people.empty()) return;
    auto parseSpecies = [](const std::string& m) -> BeastAgent::Species {
        if (m == "wolf") return BeastAgent::SP_WOLF;
        if (m == "boar") return BeastAgent::SP_BOAR;
        if (m == "deer") return BeastAgent::SP_DEER;
        if (m == "crow") return BeastAgent::SP_CROW;
        if (m == "horse") return BeastAgent::SP_HORSE;
        return BeastAgent::SP_RABBIT;
    };
    for (auto& p : w.people) {
        if (!p.beast || p.key.empty()) continue;
        BeastAgent& ag = beastAgents_[p.key];
        if (!ag.init) {
            ag.rng = Rng(hashKey(p.key, seed_.load()));
            ag.species = parseSpecies(p.mesh);
            ag.home = p.pos;
            ag.pos = p.pos;
            ag.goal = p.pos;
            ag.yaw = p.yaw;
            ag.lookYaw = 0.f;
            ag.speed = 0.f;
            ag.walkPhase = p.phase;
            // Wolves and boars start moderately hungry so hunting happens naturally when prey is nearby.
            ag.hunger = (ag.species == BeastAgent::SP_WOLF || ag.species == BeastAgent::SP_BOAR)
                            ? ag.rng.range(0.50f, 0.82f)
                            : ag.rng.range(0.25f, 0.65f);
            ag.stamina = 1.f;
            ag.fear = 0.f;
            ag.state = BeastAgent::ST_GRAZE;
            ag.stateTimer = ag.rng.range(1.5f, 5.5f);
            ag.senseTimer = ag.rng.range(0.05f, 0.25f);
            ag.callCooldown = ag.rng.range(1.f, 4.f);
            ag.flyHeight = 0.f;
            ag.deadTime = 0.f;
            ag.init = true;
        } else {
            if (ag.state != BeastAgent::ST_DEAD) {
                if (w.waterDepth(ag.pos.x, ag.pos.z) > 0.2f || w.blocked(ag.pos.x, ag.pos.z, 0.35f)) {
                    ag.pos = ag.home;
                    ag.speed = 0.f;
                } else {
                    ag.pos.y = w.height(ag.pos.x, ag.pos.z) + ag.flyHeight;
                }
            } else {
                ag.pos.y = w.height(ag.pos.x, ag.pos.z) - std::max(0.f, (ag.deadTime - 32.f) * 0.08f);
            }
        }
        p.pos = ag.pos;
        p.yaw = ag.yaw;
    }
    if (beastAgents_.size() > 512) {
        std::string worstKey;
        float worstD = -1.f;
        for (const auto& kv : beastAgents_) {
            const float d = std::hypot(kv.second.pos.x - player_.x, kv.second.pos.z - player_.z);
            if (d > worstD) { worstD = d; worstKey = kv.first; }
        }
        if (!worstKey.empty()) beastAgents_.erase(worstKey);
    }
}

void Engine::updateBeasts(float dt) {
    struct Ref {
        World* w;
        size_t idx;
        BeastAgent* ag;
    };
    std::vector<Ref> active;
    active.reserve(48);

    const int pcx = (int)std::floor(player_.x / kChunk), pcz = (int)std::floor(player_.z / kChunk);
    for (int dz = -2; dz <= 2; ++dz) {
        for (int dx = -2; dx <= 2; ++dx) {
            auto it = chunks_.find(key(pcx + dx, pcz + dz));
            if (it == chunks_.end() || !it->second.w || it->second.w->lod > 0) continue;
            World& w = *it->second.w;
            for (size_t i = 0; i < w.people.size(); ++i) {
                auto& p = w.people[i];
                if (!p.beast || p.key.empty()) continue;
                auto bit = beastAgents_.find(p.key);
                if (bit == beastAgents_.end() || !bit->second.init) {
                    reconcileChunkBeasts(w);
                    bit = beastAgents_.find(p.key);
                    if (bit == beastAgents_.end()) continue;
                }
                BeastAgent& ag = bit->second;
                const float d = std::hypot(camPos_.x - ag.pos.x, camPos_.z - ag.pos.z);
                if (d <= 85.f) {
                    active.push_back({&w, i, &ag});
                } else {
                    ag.speed = 0.f;
                    p.pos = ag.pos;
                    p.yaw = ag.yaw;
                }
            }
        }
    }

    // Deterministic order across chunks.
    std::sort(active.begin(), active.end(), [](const Ref& a, const Ref& b) {
        return a.w->people[a.idx].key < b.w->people[b.idx].key;
    });

    // Trophic profile per species:
    //   Rabbit (0): wander 1.1, sprint 5.0, sight 18, hear 14
    //   Crow   (1): wander 0.9, sprint 6.8, sight 26, hear 14
    //   Deer   (2): wander 1.3, sprint 5.6, sight 24, hear 18
    //   Boar   (3): wander 1.2, sprint 4.6, sight 22, hear 15
    //   Wolf   (4): wander 1.7, sprint 6.0, sight 36, hear 24
    //   Horse  (5): wander 1.4, sprint 6.4, sight 22, hear 16
    static const float kWanderSpd[] = {1.1f, 0.9f, 1.3f, 1.2f, 1.7f, 1.4f};
    static const float kSprintSpd[] = {5.0f, 6.8f, 5.6f, 4.6f, 6.0f, 6.4f};
    static const float kSightR[]    = {18.f, 26.f, 24.f, 22.f, 36.f, 22.f};
    static const float kHearR[]     = {14.f, 14.f, 18.f, 15.f, 24.f, 16.f};

    const float hours = clockHours_.load();
    const bool isNight = (hours < 5.5f || hours > 20.f);
    const bool isDay = (hours >= 7.f && hours <= 18.5f);
    const float playerSpd = std::hypot(player_.vx, player_.vz);
    const float playerNoise = (playerSpd > 0.2f ? 0.45f : 0.12f) + sprintK_ * 0.85f + (riding_ ? 0.35f : 0.f);

    auto panToCam = [&](Vec3 src) {
        Vec3 d = normalize(Vec3{src.x - camPos_.x, 0, src.z - camPos_.z});
        Vec3 right{std::cos(player_.yaw), 0, -std::sin(player_.yaw)};
        return 0.5f + 0.4f * dot(d, right);
    };
    auto emitCall = [&](BeastAgent& ag, int kind) {
        if (ag.callCooldown > 0.f || wx_.rain > 0.65f) return;
        float d = std::hypot(ag.pos.x - camPos_.x, ag.pos.z - camPos_.z);
        if (d > 50.f) return;
        ag.callCooldown = ag.rng.range(4.f, 9.f);
        ambientEv_.cries++;
        ambientEv_.cryKind = kind;
        ambientEv_.cryGain = clampf(14.f / (d + 4.f), 0.08f, 0.65f);
        ambientEv_.cryPan = panToCam(ag.pos);
    };
    // The sound each species makes when it is simply going about its day: deer bleat to each other,
    // horses whinny, rabbits squeal, wolves howl at dusk. Crows and boars keep their alarm calls.
    auto idleCall = [&](BeastAgent& ag) {
        switch (ag.species) {
            case BeastAgent::SP_DEER: return 4;    // a bleat
            case BeastAgent::SP_HORSE: return 6;   // a whinny
            case BeastAgent::SP_RABBIT: return 5;  // a squeal
            case BeastAgent::SP_WOLF: return 10;   // a howl (heard far, so it carries)
            default: return -1;
        }
    };

    auto pickWanderGoal = [&](const World& w, BeastAgent& ag) -> Vec3 {
        // Daytime grazers occasionally walk toward a nearby water shore to drink.
        const bool wantShore = isDay && (ag.species == BeastAgent::SP_DEER || ag.species == BeastAgent::SP_HORSE ||
                                         ag.species == BeastAgent::SP_BOAR) && ag.rng.next() < 0.35f;
        Vec3 best = ag.home;
        float bestScore = 1e9f;
        for (int tries = 0; tries < 12; ++tries) {
            float a = ag.rng.range(0.f, 2.f * PI);
            float maxR = (ag.species == BeastAgent::SP_WOLF) ? 26.f : 16.f;
            float r = ag.rng.range(4.f, maxR);
            float gx = ag.home.x + std::cos(a) * r;
            float gz = ag.home.z + std::sin(a) * r;
            if (w.waterDepth(gx, gz) > 0.12f || w.blocked(gx, gz, 0.4f)) continue;
            if (std::hypot(gx - ag.pos.x, gz - ag.pos.z) < 2.5f) continue;
            float score = tries;
            if (wantShore) {
                float sd = w.shoreDistance(gx, gz);
                if (sd > 0.5f) score = std::fabs(sd - 1.8f);
            }
            if (score < bestScore) {
                bestScore = score;
                best = {gx, w.height(gx, gz), gz};
                if (!wantShore) break;
            }
        }
        return best;
    };

    carcassSites_.clear();
    for (const Ref& r : active) {
        if (r.ag->state == BeastAgent::ST_DEAD && r.ag->deadTime < 35.f)
            carcassSites_.push_back(r.ag->pos);
    }

    for (const Ref& r : active) {
        World& w = *r.w;
        auto& p = w.people[r.idx];
        BeastAgent& ag = *r.ag;
        const int sp = (int)ag.species;

        ag.callCooldown = std::max(0.f, ag.callCooldown - dt);
        ag.stateTimer -= dt;
        ag.senseTimer -= dt;

        // ---- Carcass lifecycle (ST_DEAD) ----
        if (ag.state == BeastAgent::ST_DEAD) {
            ag.deadTime += dt;
            ag.speed = 0.f;
            ag.flyHeight = 0.f;
            const float sink = std::max(0.f, (ag.deadTime - 32.f) * 0.08f);
            ag.pos.y = w.height(ag.pos.x, ag.pos.z) - sink;
            if (ag.deadTime > 42.f) {
                // Respawn fresh at home after carcass has been scavenged and sunk into the ground.
                ag.state = BeastAgent::ST_GRAZE;
                ag.pos = {ag.home.x, w.height(ag.home.x, ag.home.z), ag.home.z};
                ag.deadTime = 0.f;
                ag.stamina = 1.f;
                ag.fear = 0.f;
                ag.hunger = ag.rng.range(0.3f, 0.7f);
                ag.stateTimer = ag.rng.range(3.f, 7.f);
            }
            p.pos = ag.pos;
            p.yaw = ag.yaw;
            continue;
        }

        // Hunger rises slowly over time; wolves hunt more eagerly at dusk/night.
        const float hungerRate = (ag.species == BeastAgent::SP_WOLF) ? (isNight ? 0.020f : 0.013f) : 0.010f;
        if (ag.state != BeastAgent::ST_FEED)
            ag.hunger = std::min(1.f, ag.hunger + hungerRate * dt);
        ag.fear = std::max(0.f, ag.fear - 0.18f * dt);

        // ---- Sensory Evaluation (~5 Hz) ----
        if (ag.senseTimer <= 0.f) {
            ag.senseTimer = 0.18f + ag.rng.range(0.f, 0.06f);
            const Vec3 fwd{std::sin(ag.yaw), 0.f, std::cos(ag.yaw)};
            auto canSense = [&](Vec3 otherPos, float noiseBoost, float& outDist) -> bool {
                float dx = otherPos.x - ag.pos.x, dz = otherPos.z - ag.pos.z;
                outDist = std::hypot(dx, dz);
                if (outDist < 1e-3f) return true;
                float hearLim = kHearR[sp] * noiseBoost;
                if (outDist <= hearLim) return true;
                if (outDist <= kSightR[sp]) {
                    float cosAng = (dx * fwd.x + dz * fwd.z) / outDist;
                    if (cosAng > -0.25f) return true;  // ~210 deg vision cone
                }
                return false;
            };

            // 1. Check threats (predators, player, and panic contagion from fleeing neighbours).
            bool foundThreat = false;
            Vec3 bestThreat{};
            float bestThreatD = 1e9f;
            bool threatIsPlayer = false;

            // Player threat check
            float pDist = 1e9f;
            if (canSense(camPos_, playerNoise, pDist)) {
                if (ag.species == BeastAgent::SP_RABBIT || ag.species == BeastAgent::SP_CROW ||
                    ag.species == BeastAgent::SP_DEER || ag.species == BeastAgent::SP_HORSE) {
                    const float alertD = (ag.species == BeastAgent::SP_HORSE) ? 9.f : 15.f;
                    if (pDist < alertD * (0.75f + 0.4f * playerNoise)) {
                        foundThreat = true;
                        bestThreat = camPos_;
                        bestThreatD = pDist;
                        threatIsPlayer = true;
                    }
                } else if (ag.species == BeastAgent::SP_BOAR || ag.species == BeastAgent::SP_WOLF) {
                    if (pDist < 12.f) {
                        foundThreat = true;
                        bestThreat = camPos_;
                        bestThreatD = pDist;
                        threatIsPlayer = true;
                    }
                }
            }

            // Animal predator & herd panic contagion check
            int packAllies = 0;
            for (const Ref& o : active) {
                if (o.ag == &ag || o.ag->state == BeastAgent::ST_DEAD) continue;
                const BeastAgent& oa = *o.ag;
                float d = std::hypot(oa.pos.x - ag.pos.x, oa.pos.z - ag.pos.z);
                if (ag.species == BeastAgent::SP_WOLF && oa.species == BeastAgent::SP_WOLF && d < 18.f)
                    ++packAllies;

                // Is `oa` a predator of `ag`?
                const bool predOfMe =
                    (oa.species == BeastAgent::SP_WOLF && ag.species != BeastAgent::SP_WOLF) ||
                    (oa.species == BeastAgent::SP_BOAR && (ag.species == BeastAgent::SP_RABBIT || ag.species == BeastAgent::SP_CROW)) ||
                    (oa.species == BeastAgent::SP_DEER && ag.species == BeastAgent::SP_RABBIT && d < 5.f);
                if (predOfMe) {
                    float senseD = 1e9f;
                    float noise = (oa.state == BeastAgent::ST_STALK) ? 0.42f : (oa.speed > 2.5f ? 1.25f : 0.75f);
                    if (canSense(oa.pos, noise, senseD) && senseD < bestThreatD) {
                        foundThreat = true;
                        bestThreat = oa.pos;
                        bestThreatD = senseD;
                        threatIsPlayer = false;
                    }
                }
                // Herd panic contagion: if a nearby herbivore/bird is already bolting, panic with them!
                if (!foundThreat && oa.state == BeastAgent::ST_FLEE && d < 13.f &&
                    (ag.species == BeastAgent::SP_DEER || ag.species == BeastAgent::SP_RABBIT ||
                     ag.species == BeastAgent::SP_CROW || ag.species == BeastAgent::SP_HORSE)) {
                    ag.state = BeastAgent::ST_FLEE;
                    ag.threatPos = oa.threatPos;
                    ag.stateTimer = ag.rng.range(3.5f, 6.f);
                    ag.lookYaw = 0.f;
                    if (ag.species == BeastAgent::SP_CROW) emitCall(ag, 1);
                }
            }

            if (foundThreat) {
                ag.threatPos = bestThreat;
                if (ag.species == BeastAgent::SP_WOLF) {
                    // Carnivore defense/hunger/fear logic toward player:
                    // Scared if player sprints/rides straight at a lone wolf, else stands ground & snarls or stalks if starving.
                    const bool playerCharging = sprintK_ > 0.4f || riding_;
                    ag.fear = clampf((playerCharging ? 0.55f : 0.2f) - packAllies * 0.35f - (ag.hunger - 0.5f) * 0.4f, 0.f, 1.f);
                    if (bestThreatD < 4.8f && ag.fear > 0.55f && ag.hunger < 0.78f) {
                        ag.state = BeastAgent::ST_FLEE;
                        ag.stateTimer = ag.rng.range(2.5f, 4.5f);
                    } else if (bestThreatD < 9.5f) {
                        if (ag.state != BeastAgent::ST_THREATEN && ag.state != BeastAgent::ST_CHASE) {
                            ag.state = BeastAgent::ST_THREATEN;
                            ag.stateTimer = ag.rng.range(2.0f, 3.8f);
                            emitCall(ag, 2);  // wolf snarl/growl
                        }
                    } else if (ag.state == BeastAgent::ST_GRAZE || ag.state == BeastAgent::ST_WANDER) {
                        ag.state = BeastAgent::ST_ALERT;
                        ag.stateTimer = ag.rng.range(1.5f, 2.8f);
                    }
                } else if (ag.species == BeastAgent::SP_BOAR) {
                    // Boar: flees from wolves; against player, grunts and bluff-threatens unless charged or terrified.
                    if (!threatIsPlayer || (bestThreatD < 4.5f && (sprintK_ > 0.4f || riding_))) {
                        ag.state = BeastAgent::ST_FLEE;
                        ag.stateTimer = ag.rng.range(3.f, 5.f);
                        emitCall(ag, 3);
                    } else if (bestThreatD < 7.5f) {
                        if (ag.state != BeastAgent::ST_THREATEN) {
                            ag.state = BeastAgent::ST_THREATEN;
                            ag.stateTimer = ag.rng.range(1.6f, 2.8f);
                            emitCall(ag, 3);  // boar grunt
                        }
                    } else if (ag.state == BeastAgent::ST_GRAZE || ag.state == BeastAgent::ST_WANDER) {
                        ag.state = BeastAgent::ST_ALERT;
                        ag.stateTimer = ag.rng.range(1.2f, 2.2f);
                    }
                } else {
                    // Herbivores (deer, rabbit, horse) and crows:
                    // Immediate bolt if threat is close or sprinting; otherwise RDR2 Alert freeze & head turn first!
                    const float boltDist = (ag.species == BeastAgent::SP_RABBIT || ag.species == BeastAgent::SP_CROW) ? 7.5f : 9.5f;
                    const bool urgent = bestThreatD < boltDist || (threatIsPlayer && sprintK_ > 0.3f) || !threatIsPlayer;
                    if (urgent || ag.state == BeastAgent::ST_ALERT) {
                        if (urgent || ag.stateTimer <= 0.3f) {
                            ag.state = BeastAgent::ST_FLEE;
                            ag.stateTimer = ag.rng.range(3.5f, 6.5f);
                            if (ag.species == BeastAgent::SP_CROW) emitCall(ag, 1);
                        }
                    } else if (ag.state != BeastAgent::ST_FLEE) {
                        ag.state = BeastAgent::ST_ALERT;
                        ag.stateTimer = ag.rng.range(1.2f, 2.4f);
                    }
                }
            } else if (ag.state != BeastAgent::ST_FLEE && ag.state != BeastAgent::ST_THREATEN) {
                // 2. No immediate threat: check hunting (predators) or scavenging (crows & boars).
                if ((ag.species == BeastAgent::SP_CROW || ag.species == BeastAgent::SP_BOAR) &&
                    ag.state != BeastAgent::ST_CHASE && ag.state != BeastAgent::ST_STALK) {
                    // Look for a carcass to scavenge if no wolf is guarding it closely.
                    for (const Ref& o : active) {
                        if (o.ag->state != BeastAgent::ST_DEAD || o.ag->deadTime > 32.f) continue;
                        float cd = std::hypot(o.ag->pos.x - ag.pos.x, o.ag->pos.z - ag.pos.z);
                        if (cd > 28.f) continue;
                        bool wolfGuarding = false;
                        for (const Ref& wref : active) {
                            if (wref.ag->species == BeastAgent::SP_WOLF &&
                                std::hypot(wref.ag->pos.x - o.ag->pos.x, wref.ag->pos.z - o.ag->pos.z) < 4.5f) {
                                wolfGuarding = true;
                                break;
                            }
                        }
                        if (!wolfGuarding) {
                            ag.targetKey = o.w->people[o.idx].key;
                            ag.goal = o.ag->pos;
                            if (cd < 1.3f) {
                                ag.state = BeastAgent::ST_FEED;
                                ag.stateTimer = ag.rng.range(4.f, 8.f);
                            } else {
                                ag.state = BeastAgent::ST_WANDER;
                                ag.stateTimer = 5.f;
                            }
                            break;
                        }
                    }
                }

                // Predator hunting: Wolf hunts deer, boar, rabbit; Boar hunts rabbit when hungry.
                const bool canHunt = (ag.species == BeastAgent::SP_WOLF && ag.hunger > 0.42f) ||
                                     (ag.species == BeastAgent::SP_BOAR && ag.hunger > 0.58f);
                if (canHunt && ag.stamina > 0.55f &&
                    (ag.state == BeastAgent::ST_GRAZE || ag.state == BeastAgent::ST_WANDER || ag.state == BeastAgent::ST_ALERT)) {
                    std::string bestPrey;
                    float bestScore = 1e9f;
                    float bestD = 1e9f;
                    const float huntRange = kSightR[sp] + ag.hunger * 16.f;  // scent/hearing tracking when hungry
                    for (const Ref& o : active) {
                        if (o.ag == &ag) continue;
                        const BeastAgent& oa = *o.ag;
                        if (oa.state == BeastAgent::ST_DEAD) continue;
                        const bool validPrey =
                            (ag.species == BeastAgent::SP_WOLF &&
                             (oa.species == BeastAgent::SP_DEER || oa.species == BeastAgent::SP_RABBIT || oa.species == BeastAgent::SP_BOAR)) ||
                            (ag.species == BeastAgent::SP_BOAR && oa.species == BeastAgent::SP_RABBIT);
                        if (!validPrey) continue;
                        float d = std::hypot(oa.pos.x - ag.pos.x, oa.pos.z - ag.pos.z);
                        if (d > huntRange) continue;
                        // Prefer wounded/closer prey; deer and rabbits prioritised over boars unless wolf is very hungry.
                        float score = d + (oa.species == BeastAgent::SP_BOAR && ag.hunger < 0.72f ? 10.f : 0.f);
                        if (score < bestScore) {
                            bestScore = score;
                            bestD = d;
                            bestPrey = o.w->people[o.idx].key;
                        }
                    }
                    if (!bestPrey.empty()) {
                        ag.targetKey = bestPrey;
                        ag.state = (bestD > 12.f) ? BeastAgent::ST_STALK : BeastAgent::ST_CHASE;
                        ag.stateTimer = ag.rng.range(9.f, 14.f);
                        if (ag.state == BeastAgent::ST_CHASE && ag.species == BeastAgent::SP_WOLF)
                            emitCall(ag, 2);
                    }
                }
            }
        }

        // ---- Per-frame State Machine & Steering ----
        float wantSpeed = 0.f;
        float moveX = 0.f, moveZ = 0.f;
        float targetLookYaw = 0.f;

        auto findTarget = [&](const std::string& key) -> BeastAgent* {
            if (key.empty()) return nullptr;
            auto it = beastAgents_.find(key);
            return (it != beastAgents_.end() && it->second.init) ? &it->second : nullptr;
        };

        switch (ag.state) {
            case BeastAgent::ST_GRAZE: {
                ag.stamina = std::min(1.f, ag.stamina + 0.16f * dt);
                // the occasional contented call, more likely at dawn and dusk
                if (ag.stateTimer <= 0.f) {
                    if (!isNight || ag.species == BeastAgent::SP_WOLF) {
                        ag.goal = pickWanderGoal(w, ag);
                        ag.state = BeastAgent::ST_WANDER;
                        ag.stateTimer = ag.rng.range(4.f, 9.f);
                    } else {
                        // Herbivores mostly rest at night unless disturbed.
                        ag.stateTimer = ag.rng.range(5.f, 10.f);
                    }
                }
                const int k = idleCall(ag);
                if (k >= 0 && ag.rng.next() < dt * (ag.species == BeastAgent::SP_WOLF ? 0.05f : 0.08f))
                    emitCall(ag, k);
                break;
            }
            case BeastAgent::ST_WANDER: {
                ag.stamina = std::min(1.f, ag.stamina + 0.12f * dt);
                float dx = ag.goal.x - ag.pos.x, dz = ag.goal.z - ag.pos.z;
                float d = std::hypot(dx, dz);
                if (d < 0.8f || ag.stateTimer <= 0.f) {
                    ag.state = BeastAgent::ST_GRAZE;
                    ag.stateTimer = ag.rng.range(3.f, 7.5f);
                } else {
                    moveX = dx / d;
                    moveZ = dz / d;
                    wantSpeed = kWanderSpd[sp];
                }
                break;
            }
            case BeastAgent::ST_ALERT: {
                // Freeze in place and snap head toward the threat (RDR2's signature alert beat).
                ag.stamina = std::min(1.f, ag.stamina + 0.15f * dt);
                float dx = ag.threatPos.x - ag.pos.x, dz = ag.threatPos.z - ag.pos.z;
                float want = std::atan2(dx, dz) - ag.yaw;
                want = std::atan2(std::sin(want), std::cos(want));
                targetLookYaw = clampf(want, -1.1f, 1.1f);
                if (std::fabs(want) > 0.95f)
                    ag.yaw = lerpAngle(ag.yaw, std::atan2(dx, dz), 1.f - std::exp(-4.f * dt));
                if (ag.stateTimer <= 0.f) {
                    // Threat didn't escalate: return to grazing.
                    ag.state = BeastAgent::ST_GRAZE;
                    ag.stateTimer = ag.rng.range(3.f, 6.f);
                }
                break;
            }
            case BeastAgent::ST_THREATEN: {
                // Face the threat, snarl/grunt; if hungry wolf and threat is close, lunge/bluff-step forward.
                float dx = ag.threatPos.x - ag.pos.x, dz = ag.threatPos.z - ag.pos.z;
                float d = std::hypot(dx, dz);
                if (d > 1e-3f) {
                    ag.yaw = lerpAngle(ag.yaw, std::atan2(dx, dz), 1.f - std::exp(-8.f * dt));
                    if (ag.species == BeastAgent::SP_WOLF && ag.hunger > 0.72f && d > 2.4f && d < 7.f) {
                        moveX = dx / d;
                        moveZ = dz / d;
                        wantSpeed = kWanderSpd[sp] * 1.35f;
                    } else if (ag.species == BeastAgent::SP_BOAR && d > 2.2f && d < 5.f && ag.stateTimer > 1.0f) {
                        // Short boar bluff-step
                        moveX = dx / d;
                        moveZ = dz / d;
                        wantSpeed = kWanderSpd[sp] * 1.4f;
                    }
                }
                if (ag.stateTimer <= 0.f) {
                    if (d < 5.5f && ag.fear > 0.35f) {
                        ag.state = BeastAgent::ST_FLEE;
                        ag.stateTimer = ag.rng.range(2.5f, 4.5f);
                    } else {
                        ag.state = BeastAgent::ST_WANDER;
                        ag.goal = pickWanderGoal(w, ag);
                        ag.stateTimer = ag.rng.range(4.f, 7.f);
                    }
                }
                break;
            }
            case BeastAgent::ST_STALK: {
                BeastAgent* prey = findTarget(ag.targetKey);
                if (!prey || prey->state == BeastAgent::ST_DEAD) {
                    ag.state = BeastAgent::ST_GRAZE;
                    ag.stateTimer = 3.f;
                    break;
                }
                float dx = prey->pos.x - ag.pos.x, dz = prey->pos.z - ag.pos.z;
                float d = std::hypot(dx, dz);
                if (d < 11.5f || prey->state == BeastAgent::ST_FLEE) {
                    // Burst into sprint chase!
                    ag.state = BeastAgent::ST_CHASE;
                    ag.stateTimer = ag.rng.range(8.f, 12.f);
                    if (ag.species == BeastAgent::SP_WOLF) emitCall(ag, 2);
                } else if (d > 52.f || ag.stateTimer <= 0.f) {
                    ag.state = BeastAgent::ST_WANDER;
                    ag.stateTimer = 4.f;
                } else {
                    moveX = dx / d;
                    moveZ = dz / d;
                    wantSpeed = kWanderSpd[sp] * 1.15f;  // purposeful stalk
                }
                break;
            }
            case BeastAgent::ST_CHASE: {
                BeastAgent* prey = findTarget(ag.targetKey);
                if (!prey || prey->state == BeastAgent::ST_DEAD) {
                    ag.state = BeastAgent::ST_GRAZE;
                    ag.stateTimer = 3.f;
                    break;
                }
                float dx = prey->pos.x - ag.pos.x, dz = prey->pos.z - ag.pos.z;
                float d = std::hypot(dx, dz);
                if (d < 1.15f && prey->flyHeight < 0.8f) {
                    // Takedown! Prey becomes a carcass, predator feeds.
                    prey->state = BeastAgent::ST_DEAD;
                    prey->deadTime = 0.f;
                    prey->speed = 0.f;
                    prey->flyHeight = 0.f;
                    ag.state = BeastAgent::ST_FEED;
                    ag.stateTimer = ag.rng.range(10.f, 16.f);
                    ag.speed = 0.f;
                    break;
                }
                ag.stamina = std::max(0.f, ag.stamina - 0.14f * dt);
                if (ag.stamina <= 0.05f || d > 38.f || ag.stateTimer <= 0.f) {
                    // Out of breath or prey escaped: break off the chase.
                    ag.state = BeastAgent::ST_GRAZE;
                    ag.stateTimer = ag.rng.range(5.f, 9.f);
                    ag.targetKey.clear();
                    break;
                }
                if (d > 1e-3f) {
                    moveX = dx / d;
                    moveZ = dz / d;
                    wantSpeed = kSprintSpd[sp] * (0.75f + 0.25f * ag.stamina);
                }
                break;
            }
            case BeastAgent::ST_FLEE: {
                float dx = ag.pos.x - ag.threatPos.x, dz = ag.pos.z - ag.threatPos.z;
                float d = std::hypot(dx, dz);
                if (d < 1e-3f) { dx = std::sin(ag.yaw); dz = std::cos(ag.yaw); d = 1.f; }
                ag.stamina = std::max(0.15f, ag.stamina - 0.11f * dt);
                // a startled rabbit squeals, a bolting deer bleats its alarm
                const int k = idleCall(ag);
                if (k >= 0 && (ag.species == BeastAgent::SP_RABBIT || ag.species == BeastAgent::SP_DEER) &&
                    ag.rng.next() < dt * 1.2f)
                    emitCall(ag, k);
                if (ag.stateTimer <= 0.f && d > 22.f) {
                    ag.state = BeastAgent::ST_GRAZE;
                    ag.stateTimer = ag.rng.range(4.f, 8.f);
                } else {
                    moveX = dx / d;
                    moveZ = dz / d;
                    wantSpeed = kSprintSpd[sp] * (0.7f + 0.3f * ag.stamina);
                }
                break;
            }
            case BeastAgent::ST_FEED: {
                ag.hunger = std::max(0.f, ag.hunger - 0.08f * dt);
                ag.stamina = std::min(1.f, ag.stamina + 0.18f * dt);
                BeastAgent* meal = findTarget(ag.targetKey);
                if (meal && meal->state == BeastAgent::ST_DEAD) {
                    float dx = meal->pos.x - ag.pos.x, dz = meal->pos.z - ag.pos.z;
                    if (std::hypot(dx, dz) > 0.2f)
                        ag.yaw = lerpAngle(ag.yaw, std::atan2(dx, dz), 1.f - std::exp(-6.f * dt));
                }
                if (ag.stateTimer <= 0.f || (meal && meal->state != BeastAgent::ST_DEAD)) {
                    ag.state = BeastAgent::ST_WANDER;
                    ag.goal = pickWanderGoal(w, ag);
                    ag.stateTimer = ag.rng.range(5.f, 9.f);
                    ag.targetKey.clear();
                }
                break;
            }
            case BeastAgent::ST_DEAD:
                break;
        }

        ag.lookYaw = lerpf(ag.lookYaw, targetLookYaw, 1.f - std::exp(-6.f * dt));

        // Crow flight altitude: climbs when fleeing or wandering long distances, lands to graze/feed.
        float wantFly = 0.f;
        if (ag.species == BeastAgent::SP_CROW) {
            if (ag.state == BeastAgent::ST_FLEE) wantFly = 4.8f + std::sin(time_ * 2.5f + p.phase) * 0.6f;
            else if (ag.state == BeastAgent::ST_WANDER && wantSpeed > 0.1f) wantFly = 2.2f;
        }
        ag.flyHeight = lerpf(ag.flyHeight, wantFly, 1.f - std::exp(-3.5f * dt));

        if (wantSpeed > 0.01f) {
            // Soft separation from other live beasts and the player so packs/herds don't stack on one point.
            float sepX = 0.f, sepZ = 0.f;
            for (const Ref& o : active) {
                if (o.ag == &ag || o.ag->state == BeastAgent::ST_DEAD) continue;
                float sx = ag.pos.x - o.ag->pos.x, sz = ag.pos.z - o.ag->pos.z;
                float sd = std::hypot(sx, sz);
                if (sd < 1.1f && sd > 1e-4f) {
                    float wSep = (1.1f - sd) / 1.1f;
                    sepX += (sx / sd) * wSep * 0.55f;
                    sepZ += (sz / sd) * wSep * 0.55f;
                }
            }
            float dirX = moveX + sepX, dirZ = moveZ + sepZ;
            float dirLen = std::hypot(dirX, dirZ);
            if (dirLen > 1e-4f) { dirX /= dirLen; dirZ /= dirLen; }

            const float stepReq = wantSpeed * dt;
            const float x0 = ag.pos.x, z0 = ag.pos.z;
            float nx = x0 + dirX * stepReq;
            float nz = z0 + dirZ * stepReq;

            // Keep inside chunk bounds so the chunk's vertex range continues to own the beast cleanly.
            nx = clampf(nx, w.x0() + 1.5f, w.x0() + kChunk - 1.5f);
            nz = clampf(nz, w.z0() + 1.5f, w.z0() + kChunk - 1.5f);

            if (ag.flyHeight < 0.8f) {
                const float pad = 0.32f;
                for (const auto& c : w.boxes) {
                    if (nx > c.minX - pad && nx < c.maxX + pad && nz > c.minZ - pad && nz < c.maxZ + pad) {
                        const float dl = nx - (c.minX - pad), dr = (c.maxX + pad) - nx;
                        const float db = nz - (c.minZ - pad), df = (c.maxZ + pad) - nz;
                        const float m = std::min({dl, dr, db, df});
                        if (m == dl) nx = c.minX - pad;
                        else if (m == dr) nx = c.maxX + pad;
                        else if (m == db) nz = c.minZ - pad;
                        else nz = c.maxZ + pad;
                    }
                }
                for (const auto& c : w.circles) {
                    const float cdx = nx - c.x, cdz = nz - c.z;
                    const float cd = std::hypot(cdx, cdz), mn = c.r + pad;
                    if (cd < mn && cd > 1e-4f) {
                        nx = c.x + cdx / cd * mn;
                        nz = c.z + cdz / cd * mn;
                    }
                }
                const float h0 = w.height(x0, z0), h1 = w.height(nx, nz);
                const float movedStep = std::hypot(nx - x0, nz - z0);
                if (w.waterDepth(nx, nz) > 0.15f || (movedStep > 1e-4f && std::fabs(h1 - h0) / movedStep > 1.4f)) {
                    // Turn away from water or cliffs.
                    ag.yaw = std::atan2(std::sin(ag.yaw + 1.2f), std::cos(ag.yaw + 1.2f));
                    nx = x0;
                    nz = z0;
                }
            }

            const float actualStep = std::hypot(nx - x0, nz - z0);
            ag.pos = {nx, w.height(nx, nz) + ag.flyHeight, nz};
            ag.speed = dt > 1e-5f ? actualStep / dt : 0.f;
            ag.walkPhase += actualStep * (ag.speed > 2.5f ? 3.8f : 5.2f);
            if (actualStep > 1e-4f) {
                const float wantYaw = std::atan2(nx - x0, nz - z0);
                ag.yaw = lerpAngle(ag.yaw, wantYaw, 1.f - std::exp(-9.f * dt));
                ag.yaw = std::atan2(std::sin(ag.yaw), std::cos(ag.yaw));
            }
        } else {
            ag.speed = lerpf(ag.speed, 0.f, 1.f - std::exp(-10.f * dt));
            ag.pos.y = w.height(ag.pos.x, ag.pos.z) + ag.flyHeight;
        }

        p.pos = ag.pos;
        p.yaw = ag.yaw;
    }
}

// Ambient temperature and the player's fight against it. Everything here is driven by what is
// actually around you: climate, altitude, time of day, weather, wetness, fire, shelter.
void Engine::updateTemperature(float dt) {
    auto g = gen();
    const float climateTemp = g ? g->climate(camPos_.x, camPos_.z).temp : 0.55f;
    // climate temp 0..1 -> air temperature in C: snowfields ~ -24, snowy mountains ~ -7,
    // plains ~ +16, desert ~ +27, jungle ~ +33 (steep cold end, gentle warm end)
    const float baseC = climateTemp < 0.3f ? lerpf(-28.f, 3.f, climateTemp / 0.3f)
                                           : lerpf(3.f, 40.f, (climateTemp - 0.3f) / 0.7f);
    const float groundH = probe_.gen ? std::max(0.f, probe_.height(camPos_.x, camPos_.z)) : 0.f;
    const float altC = -groundH * 0.0065f;  // real lapse rate: 6.5 C per km
    const float hour = clockHours_.load();
    const float diurnal = std::cos((hour - 15.f) / 24.f * 2.f * PI);  // +1 at 15:00, -1 at 03:00
    const float swing = 4.f + 5.f * (1.f - climateTemp);             // clear cold nights swing harder
    float t = baseC + altC + diurnal * swing - wx_.rain * 2.f;       // falling precipitation cools the air
    ambientC_ = clampf(t, -45.f, 48.f);
    // precipitation type follows the actual air temperature, sticky through a storm
    snowing_ = snowing_ ? ambientC_ < 2.f : ambientC_ < 0.5f;

    // heat sources: nearest fire, or shelter inside a town
    float fireHeat = 0.f;
    for (const auto& f : fires_) {
        const float d = std::hypot(f.pos.x - camPos_.x, f.pos.z - camPos_.z);
        fireHeat = std::max(fireHeat, 1.f - smoothstep(1.2f, 7.f, d));
    }
    const float shelter = clampf(crowdNear_ * 1.3f, 0.f, 1.f);
    heat_ = clampf(std::max(fireHeat, shelter * 0.75f), 0.f, 1.f);

    // wet clothes / skin: rain, snow melt and swimming soak you; fire and shelter dry you
    const float wetIn = swim_ > 0.5f ? 1.f : wx_.rain > 0.15f ? (snowing_ ? wx_.rain * 0.35f : wx_.rain) : 0.f;
    if (wetIn > bodyWet_) bodyWet_ = std::min(wetIn, bodyWet_ + dt * 0.10f);
    else bodyWet_ = std::max(wetIn, bodyWet_ - dt * (0.015f + 0.06f * heat_));

    // wind chill: exposed, high, stormy or riding
    float wind = 0.3f + 0.25f * clampf(groundH / 30.f, 0.f, 1.f) + 0.35f * wx_.rain + (riding_ ? 0.25f : 0.f);
    wind *= 1.f - 0.6f * heat_;
    float chill = 0.f;
    if (ambientC_ < 10.f) chill += (10.f - ambientC_) * 0.22f * wind;
    if (ambientC_ < 15.f) chill += (15.f - ambientC_) * 0.30f * bodyWet_;
    feelsC_ = ambientC_ - chill + 6.f * heat_;

    // core warmth drifts toward what the air does to you. Shivering burns energy; fire/shelter wins.
    const float comfort = 12.f;
    float rate = 0.f;
    if (feelsC_ < comfort) {
        float loss = (comfort - feelsC_) * 0.00022f;
        loss *= 1.f + 0.9f * bodyWet_;
        if (swim_ > 0.5f) loss *= 2.2f;
        if (sprintK_ > 0.5f) loss *= 1.35f;
        if (riding_) loss *= 1.15f;
        rate -= loss * (1.f - 0.9f * heat_);
    }
    if (feelsC_ > comfort) rate += (feelsC_ - comfort) * 0.00035f;
    rate += heat_ * 0.05f;
    if (rate == 0.f && feelsC_ >= comfort) rate = 0.002f;
    warmth_ = clampf(warmth_ + rate * dt, 0.f, 1.f);
    coldK_ = smoothstep(0.72f, 0.25f, warmth_);

    // shivering drains stamina and, at the extreme, health
    if (playerCombat_.current_state != CombatState::Dead) {
        if (coldK_ > 0.25f) playerCombat_.stamina = std::max(0.f, playerCombat_.stamina - dt * 0.045f * coldK_);
        if (warmth_ < 0.12f) {
            playerCombat_.health = std::max(0.06f, playerCombat_.health - dt * 0.012f);
            combatHealthOut_.store(playerCombat_.health);
        }
    }

    // breath vapor: exhale cycle speeds up when cold or out of breath
    const float breathVis = smoothstep(13.f, -2.f, feelsC_);
    breathTimer_ -= dt;
    if (breathTimer_ <= 0.f) {
        breathTimer_ = lerpf(4.4f, 2.3f, clampf(std::max(coldK_, sprintK_ * 0.7f), 0.f, 1.f));
        if (breathVis > 0.02f) { breathT_ = 0.f; breathNext_ = 0; }
    }

    // aurora borealis: deep night, a cold-climate "magnetic latitude", clear-ish sky, slow solar storms
    const float coldLat = smoothstep(0.42f, 0.14f, climateTemp);
    auroraStormTimer_ -= dt;
    if (auroraStormTimer_ <= 0.f) {
        auroraStormTarget_ = rng_.next() < 0.55f ? rng_.range(0.35f, 1.f) : rng_.range(0.05f, 0.25f);
        auroraStormTimer_ = rng_.range(45.f, 150.f);
    }
    auroraStorm_ = lerpf(auroraStorm_, auroraStormTarget_, 1.f - std::exp(-0.15f * dt));
    const float clearSky = 1.f - 0.72f * smoothstep(0.15f, 0.8f, wx_.rain);
    aurora_.update(dt, night_, coldLat, clearSky, auroraStorm_, camPos_.x, camPos_.z);

    ambientCOut_.store(ambientC_);
    feelsCOut_.store(feelsC_);
    warmthOut_.store(warmth_);
    updateSnowMask(dt);
}

// Footprints in snow: a sliding 256x256 mask (10.24 m, 4 cm per texel) anchored to the world
// around the player. Steps stamp a small signed height brush; slopes and rim are baked into the
// texture here so the terrain shader only needs one tap. Snowfall fills the prints back in.
void Engine::snowRecenter(float x, float z) {
    const float texel = kSnowSpan / kSnowMaskRes;
    // Snap to coarse blocks, not texels: per-texel recentring would memmove the whole
    // 256x256 mask and force a full texture re-upload every 4 cm travelled. A 32-texel
    // block (1.28 m) keeps the player well inside the mask at a fraction of the cost.
    const float block = texel * 32.f;
    const float nx = std::round(x / block) * block;
    const float nz = std::round(z / block) * block;
    if (snowMask_.empty()) { snowMaskCX_ = nx; snowMaskCZ_ = nz; return; }
    const float odx = (nx - snowMaskCX_) / texel, odz = (nz - snowMaskCZ_) / texel;
    const int dx = (int)std::round(odx), dz = (int)std::round(odz);
    if (dx == 0 && dz == 0) return;
    snowMaskCX_ = nx;
    snowMaskCZ_ = nz;
    if (!snowMaskHas_) {  // nothing printed: just clear any decayed residue instead of shifting
        std::fill(snowHeight_.begin(), snowHeight_.end(), 0.f);
        std::fill(snowMask_.begin(), snowMask_.end(), (uint8_t)0);
        return;
    }
    const int res = kSnowMaskRes;
    auto shift = [res](void* data, int elemBytes, int sdx, int sdz) {
        uint8_t* p = (uint8_t*)data;
        const size_t rowB = (size_t)res * elemBytes;
        if (sdx >= res || sdx <= -res || sdz >= res || sdz <= -res) {
            std::memset(p, 0, rowB * res);
            return;
        }
        auto row = [&](int dz_, int sz_) {
            uint8_t* d = p + (size_t)dz_ * rowB;
            uint8_t* s = p + (size_t)sz_ * rowB;
            if (sdx > 0) {
                std::memmove(d, s + (size_t)sdx * elemBytes, rowB - (size_t)sdx * elemBytes);
                std::memset(d + rowB - (size_t)sdx * elemBytes, 0, (size_t)sdx * elemBytes);
            } else if (sdx < 0) {
                const size_t a = (size_t)-sdx * elemBytes;
                std::memmove(d + a, s, rowB - a);
                std::memset(d, 0, a);
            } else {
                std::memmove(d, s, rowB);
            }
        };
        if (sdz > 0) {
            for (int iz = 0; iz < res - sdz; ++iz) row(iz, iz + sdz);
            std::memset(p + (size_t)(res - sdz) * rowB, 0, (size_t)sdz * rowB);
        } else if (sdz < 0) {
            const int adz = -sdz;
            for (int iz = res - 1; iz >= adz; --iz) row(iz, iz - adz);
            std::memset(p, 0, (size_t)adz * rowB);
        } else {
            for (int iz = 0; iz < res; ++iz) row(iz, iz);
        }
    };
    shift(snowHeight_.data(), (int)sizeof(float), dx, dz);
    shift(snowMask_.data(), 4, dx, dz);
    if (snowMaskHas_) snowMaskVersion_++;
}

void Engine::updateSnowMask(float dt) {
    if (snowMask_.empty()) return;
    snowRecenter(camPos_.x, camPos_.z);
    if (!snowMaskHas_) return;
    snowDecayAcc_ += dt;
    if (snowDecayAcc_ < 0.25f) return;
    const float step = snowDecayAcc_;
    snowDecayAcc_ = 0.f;
    // fresh snowfall fills the prints; clear cold weather heals them slowly
    const float rate = 0.008f + (snowing_ ? 0.055f * clampf(wx_.rain, 0.f, 1.f) : 0.f);
    const float f = std::exp(-rate * step);
    const int n = kSnowMaskRes * kSnowMaskRes;
    float* h = snowHeight_.data();
    uint8_t* m = snowMask_.data();
    bool any = false;
    for (int i = 0; i < n; ++i) {
        float e = h[i] * f;
        if (e > 0.004f || e < -0.004f) any = true;
        else e = 0.f;
        h[i] = e;
    }
    for (int i = 0; i < n; ++i) {
        uint8_t* p = m + (size_t)i * 4;
        p[0] = (uint8_t)(p[0] * f + 0.5f);
        p[1] = (uint8_t)(128.f + (p[1] - 128.f) * f + 0.5f);
        p[2] = (uint8_t)(128.f + (p[2] - 128.f) * f + 0.5f);
        p[3] = (uint8_t)(p[3] * f + 0.5f);
    }
    snowMaskHas_ = any;
    snowMaskVersion_++;
}

void Engine::snowStampFoot(float x, float z, float fx, float fz, float depth, float side) {
    const int res = kSnowMaskRes;
    const float texel = kSnowSpan / res;
    if (snowMask_.empty()) {
        snowHeight_.assign((size_t)res * res, 0.f);
        snowMask_.assign((size_t)res * res * 4, 0);
    }
    snowRecenter(x, z);
    if (std::fabs(fx) + std::fabs(fz) < 1e-4f) return;
    const float half = kSnowSpan * 0.5f;
    const float wx0 = snowMaskCX_ - half, wz0 = snowMaskCZ_ - half;
    // alternate left/right feet, splayed slightly outward
    const float rgtX = -fz, rgtZ = fx;
    const float splay = side * 0.09f;
    const float cs = std::cos(splay), sn = std::sin(splay);
    const float dx = fx * cs - fz * sn, dz = fx * sn + fz * cs;
    const float rrX = -dz, rrZ = dx;
    const float cxf = x + rgtX * 0.105f * side, czf = z + rgtZ * 0.105f * side;
    const float hu = 0.170f, hv = 0.078f;   // boot half length / half width (m)
    const float reach = hu * 1.3f;
    const int ix0 = std::max(0, (int)std::floor((cxf - reach - wx0) / texel));
    const int ix1 = std::min(res - 1, (int)std::ceil((cxf + reach - wx0) / texel));
    const int iz0 = std::max(0, (int)std::floor((czf - reach - wz0) / texel));
    const int iz1 = std::min(res - 1, (int)std::ceil((czf + reach - wz0) / texel));
    if (ix1 < ix0 || iz1 < iz0) return;
    float* h = snowHeight_.data();
    for (int iz = iz0; iz <= iz1; ++iz) {
        const float wz = wz0 + (iz + 0.5f) * texel;
        for (int ix = ix0; ix <= ix1; ++ix) {
            const float wx = wx0 + (ix + 0.5f) * texel;
            const float lx = wx - cxf, lz = wz - czf;
            const float u = (lx * dx + lz * dz) / hu;
            const float v = (lx * rrX + lz * rrZ) / hv;
            const float r2 = u * u + v * v;
            if (r2 > 1.69f) continue;
            const float r = std::sqrt(r2);
            const float core = 1.f - smoothstep(0.50f, 1.0f, r);
            const float rim = smoothstep(0.86f, 1.02f, r) * (1.f - smoothstep(1.02f, 1.28f, r));
            const float e = (core - rim * 0.30f) * depth;
            float& hh = h[(size_t)iz * res + ix];
            hh = clampf(hh + e, -0.40f, 1.25f);
        }
    }
    // bake slopes / rim from the accumulated height in the affected box (plus one texel for normals)
    const int bx0 = std::max(0, ix0 - 1), bx1 = std::min(res - 1, ix1 + 1);
    const int bz0 = std::max(0, iz0 - 1), bz1 = std::min(res - 1, iz1 + 1);
    auto H = [&](int ix, int iz) {
        if (ix < 0 || iz < 0 || ix >= res || iz >= res) return 0.f;
        return h[(size_t)iz * res + ix];
    };
    const float slope = 0.11f;
    for (int iz = bz0; iz <= bz1; ++iz) {
        for (int ix = bx0; ix <= bx1; ++ix) {
            const float e = h[(size_t)iz * res + ix];
            const float sx = clampf((H(ix + 1, iz) - H(ix - 1, iz)) / (2.f * texel) * slope, -1.f, 1.f);
            const float sz = clampf((H(ix, iz + 1) - H(ix, iz - 1)) / (2.f * texel) * slope, -1.f, 1.f);
            uint8_t* p = &snowMask_[(size_t)(iz * res + ix) * 4];
            p[0] = (uint8_t)(clampf(e, 0.f, 1.f) * 255.f + 0.5f);
            p[1] = (uint8_t)((0.5f + 0.5f * sx) * 255.f + 0.5f);
            p[2] = (uint8_t)((0.5f + 0.5f * sz) * 255.f + 0.5f);
            p[3] = (uint8_t)(clampf(-e / 0.25f, 0.f, 1.f) * 255.f + 0.5f);
        }
    }
    snowMaskHas_ = true;
    snowMaskVersion_++;
}

void Engine::updateWeather(float dt) {
    const auto& all = biomes();
    float chance = 0;
    for (int i = 0; i < (int)all.size() && i < 32; ++i) chance += hereWeights_[i] * all[i].rainChance;
    const bool snow = snowing_;
    const int mode = weatherMode_.load();
    float rate = 0.06f;  // ~15 s from clear to a full downpour
    if (mode == 1) { wx_.target = 0; rate = 0.35f; }
    else if (mode == 2) { wx_.target = 1; rate = 0.35f; }
    else {
        wx_.timer -= dt;
        if (wx_.timer <= 0) {
            wx_.target = rng_.next() < chance ? rng_.range(0.55f, 1.f) : 0.f;
            wx_.timer = wx_.target > 0 ? rng_.range(50, 110) : rng_.range(40, 120);
        }
    }
    wx_.rain += clampf(wx_.target - wx_.rain, -rate * dt, rate * dt);
    // the ground soaks up within ~20 s and dries over a minute or so
    wx_.wet += wx_.rain > wx_.wet ? std::min(wx_.rain - wx_.wet, dt * 0.05f) : -std::min(wx_.wet - wx_.rain, dt * 0.015f);
    // Thunderstorms need warm, moist, unstable air: cold rain barely sparks, snow almost never.
    // A rare thundersnow can still fire in a heavy snowstorm near freezing.
    const float thunderK = smoothstep(2.f, 20.f, ambientC_);
    wx_.flash = 0;
    wx_.snowFlashTimer = std::max(0.f, wx_.snowFlashTimer - dt);
    if (!snow && wx_.rain > 0.75f && thunderK > 0.08f) {
        wx_.flashTimer -= dt * (0.15f + 0.85f * thunderK);
        if (wx_.flashTimer <= 0) {
            wx_.flashT = 0.0001f;
            wx_.flashTimer = rng_.range(8, 25);
            // thunder follows the flash: the shorter the wait, the nearer and louder the strike
            thunderDelay_ = rng_.range(0.4f, 3.f);
            thunderGain_ = 1.2f - thunderDelay_ * 0.22f;
        }
    } else if (snow && wx_.rain > 0.82f && ambientC_ > -12.f && ambientC_ < 1.f && wx_.snowFlashTimer <= 0.f) {
        wx_.flashT = 0.0001f;
        wx_.snowFlashTimer = rng_.range(240.f, 600.f);  // once every several minutes at most
        thunderDelay_ = rng_.range(0.6f, 2.8f);
        thunderGain_ = 0.8f - thunderDelay_ * 0.12f;
    }
    if (snow && wx_.rain < 0.5f && wx_.snowFlashTimer < 90.f) wx_.snowFlashTimer = 90.f;
    if (wx_.flashT > 0) {
        wx_.flashT += dt;
        float t = wx_.flashT;
        wx_.flash = std::max(0.f, 1.f - t / 0.09f) + (t > 0.16f ? std::max(0.f, 0.8f - (t - 0.16f) / 0.25f) : 0.f);
        if (t > 0.5f) wx_.flashT = 0;
    }
    rainNow_.store(wx_.rain);

    // precipitation particles around the camera
    const float amount = wx_.rain;
    if (snow) {
        drops_.clear();
        size_t want = (size_t)(amount * 900);
        while (snow_.size() < want)
            snow_.push_back({{rng_.range(-15, 15), rng_.range(0, 10), rng_.range(-15, 15)}, rng_.range(0, 10),
                             rng_.range(0.5f, 1.1f), rng_.range(0.055f, 0.11f)});
        if (snow_.size() > want) snow_.resize(want);
    } else {
        snow_.clear();
        size_t want = (size_t)(amount * 1100);
        while (drops_.size() < want)
            drops_.push_back({{camPos_.x + rng_.range(-13, 13), camPos_.y + rng_.range(-2, 12), camPos_.z + rng_.range(-13, 13)},
                              rng_.range(9.f, 12.f), rng_.range(0.55f, 0.95f)});
        if (drops_.size() > want) drops_.resize(want);
    }
}

namespace {
// What each biome sounds like when nothing else is happening.
// How loud and how near each ambient bed is, per biome: leaves rustling, the crowd in town.
struct SoundProfile { const char* id; float wind, birds, crickets, drone, leaves; Surface ground; };
const SoundProfile kSoundProfiles[] = {
    {"plains", 0.35f, 0.8f, 0.1f, 0.f, 0.55f, Surface::Grass},
    {"desert", 0.5f, 0.f, 0.f, 0.f, 0.1f, Surface::Sand},
    {"mountains", 0.6f, 0.35f, 0.f, 0.f, 0.15f, Surface::Grass},
    {"snowy_mountains", 0.75f, 0.f, 0.f, 0.f, 0.f, Surface::Snow},
    {"forest", 0.2f, 1.f, 0.05f, 0.f, 0.85f, Surface::Grass},
    {"redwood", 0.15f, 0.7f, 0.f, 0.f, 0.6f, Surface::Grass},
    {"snowfields", 0.7f, 0.f, 0.f, 0.f, 0.f, Surface::Snow},
    {"wastes", 0.28f, 0.f, 0.f, 1.f, 0.1f, Surface::Ash},
    {"ocean", 0.6f, 0.15f, 0.f, 0.f, 0.1f, Surface::Sand},
    {"beach", 0.55f, 0.25f, 0.f, 0.f, 0.15f, Surface::Sand},
};
}  // namespace

void Engine::updateAudio(float dt) {
    audio_.poll();
    auto& p = audio_.params;
    const Biome* b = dominant_ >= 0 ? &biomes()[dominant_] : nullptr;
    SoundProfile prof{"", 0.3f, 0.f, 0.f, 0.f, 0.f, Surface::Grass};
    if (b)
        for (const auto& sp : kSoundProfiles)
            if (b->id == sp.id) prof = sp;
    // crickets at the fireside places, a little everywhere green
    if (b && b->fireflies) prof.crickets = std::max(prof.crickets, 0.35f);
    const bool snow = snowing_;
    const float rain = wx_.rain;
    const float x = camPos_.x, z = camPos_.z;
    const float hours = clockHours_.load();
    const bool night = hours < 5.5f || hours > 19.5f;
    // wind picks up with altitude and in storms; birds go quiet when it rains
    float alt = clampf((camPos_.y - 3.f) / 20.f, 0.f, 1.f);
    p.wind.store(clampf(prof.wind + alt * 0.3f + rain * (snow ? 0.4f : 0.25f), 0.f, 1.f));
    p.birds.store(prof.birds * (1.f - 0.9f * rain) * (night ? 0.15f : 1.f));
    p.crickets.store(prof.crickets * (1.f - rain) * (night ? 1.f : 0.35f));
    p.drone.store(prof.drone);
    p.rain.store(snow ? 0.f : rain);
    // Leaves quieten in rain and at night; nearby canopy scales the ambient bed.
    p.leaves.store(prof.leaves * canopy_ * (1.f - 0.85f * rain) * (0.45f + 0.55f * p.wind.load()) *
                   (night ? 0.6f : 1.f));
    // the night: frogs on wet ground, owls in the trees, bats overhead
    p.night.store(night ? 1.f : 0.f);
    p.frogs.store(night && wx_.wet > 0.25f ? 0.5f * wx_.wet : 0.f);
    waterTimer_ -= dt;
    if (waterTimer_ <= 0 && probe_.gen) {
        waterTimer_ = 0.35f;
        const float sd = probe_.shoreDistance(x, z);
        waterNear_ = 1.f - smoothstep(0.f, 22.f, sd);
        p.waterCut.store(1.f - smoothstep(3.f, 50.f, sd));
        // the sea: close to the shore the swell and the breaking waves come up
        p.ocean.store(sd > -1.f && sd < 45.f ? 1.f - smoothstep(4.f, 45.f, std::fabs(sd)) : 0.f);
        p.waterFlow.store(clampf(0.35f + 0.65f * (sd < 0.f ? 0.f : 1.f) * std::fmin(1.f, std::fabs(sd) / 12.f), 0.f, 1.f));
    }
    p.water.store(swim_ > 0.5f ? 1.f : waterNear_);
    if (swim_ > 0.5f) {
        p.waterCut.store(1.f);
        p.ocean.store(0.f);  // underwater the shore is a long way off
    }
    float fire = 0, fireD = 1e9f;
    for (const auto& f : fires_) {
        const float d = std::hypot(f.pos.x - x, f.pos.z - z);
        fireD = std::min(fireD, d);
        fire = std::max(fire, 1.f - smoothstep(1.5f, 14.f, d));
    }
    p.fire.store(fire);
    p.fireCut.store(1.f - smoothstep(4.f, 55.f, fireD));
    // inside a town the world closes in: a wash of voices, and the reverb tightens up
    p.crowd.store(crowdNear_);
    p.space.store(b && b->id == "wastes" ? 0.18f : (crowdNear_ > 0.2f ? 0.22f : 0.35f));
    // submerged: everything muffles and narrows, and the bubbles come up past your ears
    p.under.store(swim_ > 0.5f ? 1.f : 0.f);
    // Leave headroom when multiple ambient beds and one-shots play together.
    float master = soundOn_.load() ? 1.6f : 0.f;
    if (b && b->id == "wastes") master *= 0.62f;  // the drone needs less level than the green country
    if (swim_ > 0.5f) master *= 0.7f;
    p.master.store(master);

    // a footstep every half walk cycle (the camera bob is sin(walkPhase_))
    int step = (int)std::floor(walkPhase_ / PI);
    if (step != lastStep_) {
        lastStep_ = step;
        Surface s = prof.ground;
        if (probe_.gen && probe_.waterDepth(x, z) > 0.05f) s = Surface::Water;
        // inside a building the floor under you is what you hear: boards, flagstones or dry leaves
        if (crowdNear_ > 0.25f) s = floorSurface_;
        float speed = std::hypot(player_.vx, player_.vz) / kWalkSpeed;
        p.stepSurface.store((int)s);
        // quiet when strolling, heavier when running
        p.stepGain.store(0.18f + 0.22f * clampf(speed, 0.f, 1.f) + 0.3f * sprintK_);
        p.steps.fetch_add(1);
    }
    // footprints in the snow: a boot mark every short stride, alternating feet
    {
        const bool onFoot = !riding_ && swim_ <= 0.5f && prof.ground == Surface::Snow && crowdNear_ <= 0.25f &&
                            !(probe_.gen && probe_.waterDepth(x, z) > 0.05f);
        const float sp = std::hypot(player_.vx, player_.vz);
        if (onFoot && sp > 0.5f) {
            snowTrailAcc_ += sp * dt;
            const float spacing = lerpf(0.42f, 0.56f, clampf(sp / kSprintSpeed, 0.f, 1.f));
            while (snowTrailAcc_ >= spacing) {
                snowTrailAcc_ -= spacing;
                const float inv = 1.f / sp;
                const float fx = player_.vx * inv, fz = player_.vz * inv;
                snowFootSide_ = -snowFootSide_;
                snowStampFoot(player_.x - fx * snowTrailAcc_, player_.z - fz * snowTrailAcc_, fx, fz,
                              lerpf(0.58f, 0.86f, clampf(sprintK_, 0.f, 1.f)), snowFootSide_);
            }
        } else {
            snowTrailAcc_ = 0.f;
        }
    }
    // the horse: a hoofbeat every quarter of its stride, a little stutter in the gait
    if (riding_) {
        const float speed = std::hypot(player_.vx, player_.vz);
        // A hoofbeat every quarter of a stride, and the stride itself is ground distance now, so
        // the beats land with the hooves at any pace (the old pow curve left them drifting at speed).
        const float stride = std::fmax(speed, 0.1f) / (0.5f * PI / kHorseStride);
        int beat = (int)std::floor(stride * 4.f);
        if (beat != lastHoof_) {
            lastHoof_ = beat;
            p.hoofGain.store(0.5f + 0.5f * clampf(speed / kWalkSpeed, 0.f, 1.f));
            p.hooves.fetch_add(1);
        }
        // and your wings catch the wind as you go
        gustTimer_ -= dt;
        if (gustTimer_ <= 0) {
            gustTimer_ = 3.f + 6.f * rng_.next();
            p.flutters.fetch_add(1);
        }
    }
    // swimming: one stroke per arm over, at the pace of the crawl
    if (swim_ > 0.5f) {
        strokeTimer_ -= dt;
        if (strokeTimer_ <= 0) {
            strokeTimer_ = 0.85f + 0.2f * rng_.next();
            p.strokes.fetch_add(1);
        }
    }
    // creature sounds raised by the ambient life last frame
    if (ambientEv_.plops) {
        p.plopGain.store(ambientEv_.plopGain);
        p.plopPan.store(ambientEv_.plopPan);
        p.plopCut.store(clampf(ambientEv_.plopGain * 2.2f, 0.25f, 1.f));
        p.plops.fetch_add(1);
        ambientEv_.plops = 0;
    }
    if (ambientEv_.cries) {
        p.cryKind.store(ambientEv_.cryKind);
        p.cryGain.store(ambientEv_.cryGain);
        p.cryPan.store(ambientEv_.cryPan);
        p.cryCut.store(clampf(ambientEv_.cryGain * 2.2f, 0.25f, 1.f));
        p.cries.fetch_add(1);
        ambientEv_.cries = 0;
    }
    if (thunderDelay_ >= 0) {
        thunderDelay_ -= dt;
        if (thunderDelay_ < 0) {
            p.thunderGain.store(clampf(thunderGain_, 0.4f, 1.2f));
            p.thunders.fetch_add(1);
        }
    }
}

void Engine::updateParticles(float dt) {
    const float t = time_;
    points_.clear();

    auto plap = [&, t0 = std::chrono::steady_clock::now()](int i) mutable {
        auto n = std::chrono::steady_clock::now();
        partMs_[i] = partMs_[i] * 0.9f + std::chrono::duration<float, std::milli>(n - t0).count() * 0.1f;
        t0 = n;
    };
    // smoke from the nearest chimneys and fires: each column's seeds come from its position, so it
    // looks the same every time you pass
    for (const auto& src : smokeNear_) {
        Rng sr((uint32_t)(std::lround(src.pos.x * 7.f) * 73856093) ^ (uint32_t)(std::lround(src.pos.z * 7.f) * 19349663));
        struct { Vec3 origin; float size; } sys{src.pos, src.size};
        for (size_t i = 0; i < 22; ++i) {
            SmokeSeed s{sr.next(), sr.range(0.22f, 0.42f), sr.range(-0.35f, 0.35f), sr.range(0.2f, 0.6f)};
            float life = std::fmod(t * s.speed + s.phase, 1.f);
            Vec3 p = sys.origin + Vec3{std::sin(t * 0.55f + i) * s.sway + s.drift * life + life * life * 0.9f, life * 3.6f,
                                       std::cos(t * 0.42f + i * 1.7f) * s.sway * 0.7f};
            float a = std::sin(life * PI) * 0.26f;
            uint8_t g = (uint8_t)(118 + 20 * (1 - life));
            points_.push_back({p.x, p.y, p.z, sys.size * (0.7f + life * 1.5f), g, g, (uint8_t)(g - 4), (uint8_t)(a * 255), 0});
        }
    }

    plap(0);
    // embers rising from each fire; in the wastes some also drift up from the ground around you
    const auto& all = biomes();
    float driftW = 0, flyW = 0, ashW = 0;
    for (int i = 0; i < (int)all.size() && i < 32; ++i) {
        if (all[i].emberDrift) driftW += hereWeights_[i];
        if (all[i].fireflies) flyW += hereWeights_[i];
        if (all[i].ashFall) ashW += hereWeights_[i];
    }
    const bool drift = driftW > 0.35f;
    const float groundHere = probe_.gen ? probe_.height(camPos_.x, camPos_.z) : 0.f;
    for (size_t i = 0; i < embers_.size(); ++i) {
        auto& e = embers_[i];
        e.life -= dt;
        if (e.life <= 0) {
            size_t fi = i / 36;
            e.maxLife = e.life = rng_.range(0.9f, 2.6f);
            if (fi < fires_.size()) {
                e.p = fires_[fi].pos + Vec3{rng_.range(-0.25f, 0.25f), 0.45f + rng_.range(0, 0.2f), rng_.range(-0.25f, 0.25f)};
                e.v = {rng_.range(-0.15f, 0.15f), rng_.range(0.7f, 1.6f), rng_.range(-0.15f, 0.15f)};
            } else if (drift) {
                float a = rng_.range(0, PI * 2), r = rng_.range(2, 16);
                Vec3 p{camPos_.x + std::cos(a) * r, 0, camPos_.z + std::sin(a) * r};
                p.y = probe_.height(p.x, p.z) + rng_.range(0.0f, 0.5f);
                e.p = p;
                e.v = {rng_.range(-0.2f, 0.2f), rng_.range(0.3f, 0.8f), rng_.range(-0.2f, 0.2f)};
                e.maxLife = e.life = rng_.range(2.5f, 5.0f);
            } else {
                e.life = rng_.range(0.5f, 2.f);  // nothing to rise from yet
                e.maxLife = e.life;
                e.p = {0, -1000, 0};
            }
            e.size = rng_.range(0.035f, 0.07f);
        }
        e.v.x += std::sin(t * 2.3f + e.p.y * 3.f) * 0.25f * dt;
        e.v.y *= 1 - 0.25f * dt;
        e.p += e.v * dt;
        float k = e.life / e.maxLife;
        float a = k * (0.65f + 0.35f * std::sin(t * 23.f + e.p.y * 9.f));
        points_.push_back({e.p.x, e.p.y, e.p.z, e.size, 255, (uint8_t)(120 + 90 * k), 50, (uint8_t)(clampf(a, 0, 1) * 255), 1});
    }

    plap(1);
    // fireflies over the green country at dusk: a cloud of them around you, re-seeded as you move on
    if (flyW > 0.3f) {
        if (std::hypot(camPos_.x - fireflyCentre_.x, camPos_.z - fireflyCentre_.z) > 25.f || fireflies_.empty()) {
            fireflyCentre_ = camPos_;
            fireflies_.clear();
            for (int i = 0; i < 34; ++i) {
                float a = rng_.range(0, PI * 2), r = rng_.range(5, 24);
                Vec3 home{camPos_.x + std::cos(a) * r, 0, camPos_.z + std::sin(a) * r};
                home.y = (probe_.height(home.x, home.z)) + rng_.range(0.4f, 1.7f);
                if (home.y < kSeaLevel + 0.5f) continue;
                fireflies_.push_back({home, rng_.range(0, 10), rng_.range(0.3f, 0.7f), rng_.range(0.4f, 1.4f)});
            }
        }
    } else {
        fireflies_.clear();
    }
    for (const auto& f : fireflies_) {
        float tt = t * f.speed + f.phase;
        Vec3 p = f.home + Vec3{std::sin(tt * 1.1f) * f.radius, std::sin(tt * 1.7f) * 0.25f, std::cos(tt * 0.8f) * f.radius};
        float pulse = std::max(0.f, std::sin(tt * 2.6f + f.phase * 3.f));
        pulse = pulse * pulse * pulse;
        if (pulse < 0.02f) continue;
        points_.push_back({p.x, p.y, p.z, 0.075f, 210, 255, 120, (uint8_t)(pulse * 230), 1});
    }

    plap(2);
    // ash snow: a box of flakes that wraps around the camera
    {
        size_t want = (size_t)(smoothstep(0.2f, 0.8f, ashW) * 260);
        while (flakes_.size() < want)
            flakes_.push_back({{rng_.range(-14, 14), rng_.range(0, 9), rng_.range(-14, 14)}, rng_.range(0, 10),
                               rng_.range(0.25f, 0.6f), rng_.range(0.025f, 0.06f)});
        if (flakes_.size() > want) flakes_.resize(want);
    }
    for (auto& fl : flakes_) {
        fl.p.y -= fl.speed * dt;
        fl.p.x += (std::sin(t * 0.7f + fl.phase) * 0.3f + 0.25f) * dt;
        if (fl.p.y < 0) fl.p.y += 9;
        float rx = std::fmod(fl.p.x - camPos_.x + 14 + 2800, 28.f) - 14;
        float rz = std::fmod(fl.p.z - camPos_.z + 14 + 2800, 28.f) - 14;
        Vec3 p{camPos_.x + rx, groundHere + fl.p.y - 1.0f, camPos_.z + rz};
        points_.push_back({p.x, p.y, p.z, fl.size, 150, 144, 140, 170, 0});
    }

    // snowfall: big soft flakes tumbling down in a box that wraps around the camera
    const float ground = std::max(groundHere, kSeaLevel);
    for (auto& fl : snow_) {
        fl.p.y -= fl.speed * dt;
        fl.p.x += (std::sin(t * 0.9f + fl.phase) * 0.5f + 0.35f) * dt;
        fl.p.z += std::cos(t * 0.7f + fl.phase * 1.3f) * 0.3f * dt;
        if (fl.p.y < 0) fl.p.y += 10;
        float rx = std::fmod(fl.p.x - camPos_.x + 15 + 3000, 30.f) - 15;
        float rz = std::fmod(fl.p.z - camPos_.z + 15 + 3000, 30.f) - 15;
        Vec3 p{camPos_.x + rx, ground + fl.p.y - 1.5f, camPos_.z + rz};
        points_.push_back({p.x, p.y, p.z, fl.size, 244, 247, 255, 215, 0});
    }

    plap(3);
    // rain: streaks fall slanted by the wind; each one that lands leaves a short splash. The ground
    // (or water surface) under the rain box comes from a coarse grid sampled once per frame.
    rainLines_.clear();
    constexpr int G = 9;
    constexpr float span = 28.f, cellSz = span / (G - 1);
    float grid[G][G];
    if (!drops_.empty())
        for (int j = 0; j < G; ++j)
            for (int i = 0; i < G; ++i) {
                float x = camPos_.x - span / 2 + i * cellSz, z = camPos_.z - span / 2 + j * cellSz;
                float gy = std::max(probe_.height(x, z), kSeaLevel);
                grid[j][i] = gy;
            }
    auto groundAt = [&](float x, float z) {
        float fx = clampf((x - camPos_.x + span / 2) / cellSz, 0.f, G - 1.001f);
        float fz = clampf((z - camPos_.z + span / 2) / cellSz, 0.f, G - 1.001f);
        int i = (int)fx, j = (int)fz;
        float u = fx - i, v = fz - j;
        return lerpf(lerpf(grid[j][i], grid[j][i + 1], u), lerpf(grid[j + 1][i], grid[j + 1][i + 1], u), v);
    };
    const Vec3 wind{0.9f, 0, 0.35f};
    const float lift = 0.5f + 0.5f * clampf(wx_.flash, 0.f, 1.f);
    for (auto& d : drops_) {
        d.p += (Vec3{0, -d.speed, 0} + wind) * dt;
        float gy = groundAt(d.p.x, d.p.z);
        if (d.p.y < gy) {
            if (std::fabs(d.p.x - camPos_.x) < 7 && std::fabs(d.p.z - camPos_.z) < 7 && !splashes_.empty()) {
                splashes_[splashNext_] = {{d.p.x, gy + 0.03f, d.p.z}, 0.22f};
                splashNext_ = (splashNext_ + 1) % splashes_.size();
            }
            d.p = {camPos_.x + rng_.range(-13, 13), camPos_.y + rng_.range(6, 12), camPos_.z + rng_.range(-13, 13)};
        }
        // keep the box centred on the camera as you walk
        if (d.p.x - camPos_.x > 13) d.p.x -= 26; else if (d.p.x - camPos_.x < -13) d.p.x += 26;
        if (d.p.z - camPos_.z > 13) d.p.z -= 26; else if (d.p.z - camPos_.z < -13) d.p.z += 26;
        Vec3 dir = normalize(Vec3{0, -d.speed, 0} + wind);
        Vec3 tail = d.p - dir * d.len;
        uint8_t a = (uint8_t)(clampf(0.42f + 0.35f * lift, 0.f, 1.f) * 255);
        rainLines_.push_back({tail.x, tail.y, tail.z, 190, 205, 225, 0});
        rainLines_.push_back({d.p.x, d.p.y, d.p.z, 210, 222, 240, a});
    }
    plap(4);
    // the stone shrines: a faint glow at the crown, sparks circling it, and a thin column rising
    // high enough to be seen over the trees — unexplained, like the shrines themselves
    forNear(140.f, [&](const World& w) {
        if (!w.hasShrine) return;
        Vec3 c = w.shrinePos + Vec3{0, std::sin(t * 1.6f) * 0.08f, 0};
        float pulse = 0.85f + 0.15f * std::sin(t * 3.3f);
        points_.push_back({c.x, c.y, c.z, 0.95f * pulse, 255, 130, 40, 70, 1});
        points_.push_back({c.x, c.y, c.z, 0.34f * pulse, 255, 190, 90, 255, 1});
        points_.push_back({c.x, c.y, c.z, 0.15f, 255, 245, 210, 255, 1});
        for (int i = 0; i < 10; ++i) {
            float a = t * (1.2f + i * 0.13f) + i * 0.63f, r = 0.32f + 0.12f * std::sin(t * 0.9f + i);
            points_.push_back({c.x + std::cos(a) * r, c.y + std::sin(a * 1.7f + i) * 0.2f, c.z + std::sin(a) * r, 0.045f,
                               255, 200, 110, 230, 1});
        }
        for (int i = 0; i < 40; ++i) {
            float life = std::fmod(t * 0.14f + i * 0.025f, 1.f);
            float sway = std::sin(t * 0.8f + i * 1.9f) * (0.15f + life * 1.2f);
            Vec3 q = c + Vec3{sway, 0.3f + life * 28.f, std::cos(t * 0.6f + i * 2.3f) * (0.15f + life * 1.2f)};
            points_.push_back({q.x, q.y, q.z, 0.1f + 0.14f * life, 255, (uint8_t)(200 - 90 * life), 80,
                               (uint8_t)(std::sin(life * PI) * 230), 1});
        }
    });
    creatures_.clear();
    plap(5);
    if (probe_.gen) ambient_.update(dt, t, camPos_, player_.yaw, probe_, wx_.rain, audio_.params.night.load(), points_, creatures_, ambientEv_, &carcassSites_);

    for (auto& sp : splashes_) {
        if (sp.life <= 0) continue;
        sp.life -= dt;
        float k = clampf(sp.life / 0.22f, 0.f, 1.f);
        points_.push_back({sp.p.x, sp.p.y, sp.p.z, 0.05f + 0.07f * (1 - k), 225, 232, 245, (uint8_t)(k * 150), 0});
    }
    // breath vapor in the cold: soft puffs drifting from the mouth on each exhale
    {
        const float breathVis = smoothstep(13.f, -2.f, feelsC_);
        if (breathT_ >= 0.f) {
            breathT_ += dt;
            const Vec3 fwd{-std::sin(player_.yaw), 0, -std::cos(player_.yaw)};
            const Vec3 rgt{std::cos(player_.yaw), 0, -std::sin(player_.yaw)};
            for (int i = breathNext_; i < 4 && breathT_ >= i * 0.13f; ++i) {
                breathNext_ = i + 1;
                const Vec3 p = camPos_ + fwd * 0.42f + rgt * 0.05f + Vec3{0, -0.13f, 0};
                const Vec3 v = fwd * (0.38f + 0.14f * i) + rgt * rng_.range(-0.04f, 0.04f) + Vec3{0, 0.05f, 0};
                const float life = rng_.range(0.9f, 1.35f);
                breathPuffs_.push_back({p, v, life, life, rng_.range(0.016f, 0.030f), 0.34f * breathVis});
            }
            if (breathT_ > 0.55f) breathT_ = -1.f;
        }
        for (size_t i = 0; i < breathPuffs_.size();) {
            auto& bp = breathPuffs_[i];
            bp.life -= dt;
            if (bp.life <= 0) { breathPuffs_[i] = breathPuffs_.back(); breathPuffs_.pop_back(); continue; }
            bp.p += bp.v * dt;
            bp.v = bp.v * (1.f - 1.6f * dt);
            bp.v.y += 0.06f * dt;
            const float k = clampf(bp.life / bp.maxLife, 0.f, 1.f);
            const float a = bp.alpha * std::sin((1.f - k) * PI);
            points_.push_back({bp.p.x, bp.p.y, bp.p.z, bp.size * (1.8f - 1.0f * k), 228, 236, 250,
                               (uint8_t)(clampf(a, 0.f, 1.f) * 255), 0});
            ++i;
        }
    }
    plap(6);
}

FrameParams Engine::frameParams() {
    // Re-orthonormalized matrix lerp for rig slot blending (clip playback crossfades whole-body
    // rotations; frames within a few ticks never leave the small-angle regime).
    static auto orthoBlend = [](const Mat4& a, const Mat4& b, float t) {
        Mat4 r;
        for (int i = 0; i < 16; ++i) r.m[i] = a.m[i] + (b.m[i] - a.m[i]) * t;
        for (int pass = 0; pass < 2; ++pass)
            for (int c = 0; c < 3; ++c) {
                Vec3 col{r.m[c * 4], r.m[c * 4 + 1], r.m[c * 4 + 2]};
                for (int p = 0; p < c; ++p) {
                    Vec3 prev{r.m[p * 4], r.m[p * 4 + 1], r.m[p * 4 + 2]};
                    col = col - prev * dot(col, prev);
                }
                const float len = length(col);
                if (len > 1e-6f) col = col * (1.f / len);
                r.m[c * 4] = col.x; r.m[c * 4 + 1] = col.y; r.m[c * 4 + 2] = col.z;
            }
        return r;
    };
    FrameParams f;
    f.forestBudget=forestBudgetPreset_.load() && trailStudy::budgetArea(seed_.load(),camPos_.x,camPos_.z);
    float aspect = (float)width_ / height_;
    float fov = (aspect < 0.9f ? 84.f : (aspect > 1.7f ? 62.f : 70.f)) + 5.f * sprintK_;
    f.proj = perspective(fov * PI / 180.f, aspect, 0.05f, 400.f);
    // steel-on-flesh ring: a fast decaying camera wobble through the hitstop frames (the
    // world clock freezes then, so the phase runs on the real-time spark clock)
    const float ring = hitstopFrames_ > 0 ? .0042f * (float)hitstopFrames_ * std::sin(combatShakePhase_) : 0.f;
    const float shiver = coldK_ > 0.3f ? (coldK_ - 0.3f) * 0.014f : 0.f;
    const float jitterZ = std::sin(time_ * 31.f) * shiver;
    const float jitterX = std::sin(time_ * 37.f + 1.3f) * shiver * 0.6f;
    // swingRoll_: the committed cut rolls the view into the diagonal (spring in
    // updateCombatSparks). -rotZ turns the horizon with the blade's travel.
    f.view = Mat4::rotZ(-player_.roll - combatKick_ * .30f - ring * .55f - jitterZ + swingRoll_) *
             Mat4::rotX(-player_.pitch + combatKick_ + ring + jitterX) *
             Mat4::rotY(-player_.yaw) * Mat4::translation(-camPos_);
    f.camPos = camPos_;
    f.camRight = {f.view.m[0], f.view.m[4], f.view.m[8]};
    f.camUp = {f.view.m[1], f.view.m[5], f.view.m[9]};
    if (playerCombat_.current_state != CombatState::Dead && !riding_ &&
        probe_.waterDepth(player_.x, player_.z) < .65f) {
        f.playerDraw = swordCarry_.progress();
        Combatant visual = playerCombat_;
        visual.feet = {player_.x, camPos_.y - kEye, player_.z};
        visual.yaw = player_.yaw;
        f.playerBlade = swordPose(visual);
        for (int i = 0; i < Combatant::kTrailSamples; ++i) {
            f.playerEcho.span[i] = playerCombat_.trail[i];
            f.playerEcho.age[i] = playerCombat_.trailAge[i];
        }
    }
    f.time = time_;
    f.atmos = atmos_;
    // Hide the closest unfinished edge, with a margin for movement since streaming.
    // Let the view open gradually, including while paused (the world still streams).
    const float hazeLimit = std::max(2.f, std::min(f.atmos.hazeEnd, loadedRadius_ - 3.f));
    if (sync_ || visibleHazeEnd_ <= 0.f || visibleHazeEnd_ > hazeLimit) visibleHazeEnd_ = hazeLimit;
    else visibleHazeEnd_ = std::min(hazeLimit, visibleHazeEnd_ + 1.5f);
    f.atmos.hazeEnd = visibleHazeEnd_;
    f.atmos.hazeStart = std::min(f.atmos.hazeStart, visibleHazeEnd_ * (atmos_.hazeStart / atmos_.hazeEnd));
    for (int i = 0; i < 2; ++i) {
        if (i >= (int)lights_.size()) continue;
        const auto& l = lights_[i];
        f.lights[i] = {l.pos, l.color * (light_[i] * l.power), l.radius};
    }
    f.fireGlow = light_[0] / 9.75f;
    f.lanternGlow = light_[1] / 12.5f;

    const float t = time_;
    // everyone nearby: breathing, a slow weight shift, articulated rig posing, and the head drifts or follows the player nearby
    const float pdt = clampf(t - peopleT_, 0.f, 0.1f);
    peopleT_ = t;
    const bool dlg = dialogueOpen_.load();
    tailVerts_.clear();
    tailIdx_.clear();
    float softMs = 0.f;  // this frame's chest sim + skin, for the perf report
    float clothMs = 0.f;  // and the garments' (cloth.h)
    softSimmed_ = 0;
    clothSimmed_ = 0;
    clothBudget_ = 0;

    auto poseBeastRig = [&](const PakRig& rig, BeastAgent::Species sp, BeastAgent::State st, float spd,
                            float wp, float lookY, float ph, Mat4 out[16]) {
        constexpr float D = PI / 180.f;
        Mat4 loc[16];
        for (int s = 0; s < 16; ++s) loc[s] = Mat4::identity();
        const float w = clampf(spd / 1.4f, 0.f, 1.f);
        const float g = clampf((spd - 2.2f) / 2.8f, 0.f, 1.f);
        if (sp == BeastAgent::SP_CROW) {
            if (spd > 0.25f || st == BeastAgent::ST_FLEE) {
                const float fl = std::sin(t * 16.f + ph) * 38.f * D;
                loc[RIG_HIPS] = Mat4::rotX(-12.f * D * w);
                loc[RIG_HEAD] = Mat4::rotX(8.f * D * w);
                loc[RIG_UPPERARM_L] = Mat4::rotZ(fl);
                loc[RIG_UPPERARM_R] = Mat4::rotZ(-fl);
                loc[RIG_THIGH_L] = Mat4::rotX(28.f * D * w);
                loc[RIG_THIGH_R] = Mat4::rotX(28.f * D * w);
                loc[RIG_EXTRA] = Mat4::rotX((-10.f + 8.f * std::sin(t * 8.f + ph)) * D);
            } else if (st == BeastAgent::ST_GRAZE || st == BeastAgent::ST_FEED) {
                const float pk = std::max(0.f, std::sin(t * 5.2f + ph));
                loc[RIG_HIPS] = Mat4::rotX((18.f + 22.f * pk) * D);
                loc[RIG_HEAD] = Mat4::rotX((12.f + 16.f * pk) * D) * Mat4::rotY(lookY * 0.5f);
                loc[RIG_EXTRA] = Mat4::rotX((-15.f - 18.f * pk) * D);
                loc[RIG_UPPERARM_L] = Mat4::rotZ(5.f * pk * D);
                loc[RIG_UPPERARM_R] = Mat4::rotZ(-5.f * pk * D);
            } else {
                loc[RIG_HEAD] = Mat4::rotY(lookY * 0.7f + std::sin(t * 1.4f + ph) * 14.f * D) *
                                Mat4::rotX(std::sin(t * 0.9f + ph) * 5.f * D);
                loc[RIG_EXTRA] = Mat4::rotX((-8.f + std::sin(t * 1.8f + ph) * 4.f) * D);
            }
        } else if (sp == BeastAgent::SP_RABBIT) {
            if (w > 0.02f) {
                const float s = std::sin(wp), c = std::cos(wp);
                loc[RIG_HIPS] = Mat4::rotX(-8.f * c * w * D);
                loc[RIG_HEAD] = Mat4::rotX((-10.f + 6.f * c) * w * D);
                loc[RIG_UPPERARM_L] = Mat4::rotX((-32.f * s - 10.f) * w * D);
                loc[RIG_UPPERARM_R] = Mat4::rotX((-32.f * std::sin(wp + 0.4f) - 10.f) * w * D);
                loc[RIG_THIGH_L] = Mat4::rotX((36.f * s + 10.f) * w * D);
                loc[RIG_FOOT_L] = Mat4::rotX((-22.f * s) * w * D);
                loc[RIG_THIGH_R] = Mat4::rotX((36.f * std::sin(wp + 0.3f) + 10.f) * w * D);
                loc[RIG_FOOT_R] = Mat4::rotX((-22.f * std::sin(wp + 0.3f)) * w * D);
            } else if (st == BeastAgent::ST_GRAZE || st == BeastAgent::ST_FEED) {
                const float nib = 0.5f + 0.5f * std::sin(t * 6.5f + ph);
                loc[RIG_HIPS] = Mat4::rotX(14.f * D);
                loc[RIG_HEAD] = Mat4::rotX((18.f + 8.f * nib) * D) * Mat4::rotY(lookY * 0.5f);
                loc[RIG_UPPERARM_L] = Mat4::rotX(-18.f * D);
                loc[RIG_UPPERARM_R] = Mat4::rotX(-18.f * D);
            } else {
                loc[RIG_HEAD] = Mat4::rotY(lookY * 0.65f + std::sin(t * 1.1f + ph) * 10.f * D);
            }
        } else {
            // Quadrupeds: wolf, deer, boar, horse.
            // Trot pairs diagonals (FL+BR vs FR+BL); gallop pairs forelegs with a lead offset and hindlegs opposite.
            const float pFL = wp;
            const float pFR = wp + lerpf(PI, 0.55f, g);
            const float pBL = wp + lerpf(PI, PI + 0.35f, g);
            const float pBR = wp + lerpf(0.f, PI + 0.90f, g);
            const float ampF = lerpf(28.f, 44.f, g) * w;
            const float ampB = lerpf(25.f, 40.f, g) * w;
            const float kneeAmp = lerpf(22.f, 34.f, g) * w;
            auto legF = [&](float phs, int uSlot, int sSlot, int fSlot) {
                const float sw = std::sin(phs);
                const float lift = std::max(0.f, - std::cos(phs));
                loc[uSlot] = Mat4::rotX(sw * ampF * D);
                loc[sSlot] = Mat4::rotX(lift * kneeAmp * D);
                loc[fSlot] = Mat4::rotX((-0.45f * sw * ampF) * D);
            };
            auto legB = [&](float phs, int uSlot, int sSlot, int fSlot) {
                const float sw = std::sin(phs);
                const float lift = std::max(0.f, -std::cos(phs));
                loc[uSlot] = Mat4::rotX(sw * ampB * D);
                loc[sSlot] = Mat4::rotX((-lift * kneeAmp * 0.85f) * D);
                loc[fSlot] = Mat4::rotX((0.4f * sw * ampB) * D);
            };
            if (w > 0.01f) {
                legF(pFL, RIG_UPPERARM_L, RIG_FOREARM_L, RIG_HAND_L);
                legF(pFR, RIG_UPPERARM_R, RIG_FOREARM_R, RIG_HAND_R);
                legB(pBL, RIG_THIGH_L, RIG_SHIN_L, RIG_FOOT_L);
                legB(pBR, RIG_THIGH_R, RIG_SHIN_R, RIG_FOOT_R);
            }
            float headP = (-6.f * g + std::cos(wp * 2.f) * 4.f * w) * D;
            float headY = lookY * 0.65f + std::sin(t * 0.7f + ph) * 6.f * D * (1.f - w);
            float tailX = (-10.f + 28.f * w + std::sin(wp) * 10.f * w) * D;
            float tailZ = std::sin(t * 2.1f + ph) * (6.f + 10.f * w) * D;
            if (w < 0.15f) {
                if (st == BeastAgent::ST_GRAZE) {
                    const float gz = (1.f - w / 0.15f);
                    const float dip = (sp == BeastAgent::SP_DEER) ? 52.f : (sp == BeastAgent::SP_HORSE ? 42.f : 28.f);
                    headP += (dip + 6.f * std::sin(t * 2.3f + ph)) * gz * D;
                    loc[RIG_HIPS] = Mat4::rotX(4.f * gz * D);
                    loc[RIG_UPPERARM_L] = Mat4::rotX(-6.f * gz * D);
                    loc[RIG_FOREARM_L] = Mat4::rotX(8.f * gz * D);
                } else if (st == BeastAgent::ST_FEED) {
                    const float tear = std::fabs(std::sin(t * 6.5f + ph));
                    headP += (32.f + 16.f * tear) * D;
                    loc[RIG_HIPS] = Mat4::rotX(6.f * D);
                } else if (st == BeastAgent::ST_THREATEN) {
                    headP += (14.f + 3.f * std::sin(t * 18.f)) * D;
                    tailX = 22.f * D;
                    loc[RIG_UPPERARM_L] = Mat4::rotX(-10.f * D);
                    loc[RIG_UPPERARM_R] = Mat4::rotX(8.f * D);
                } else if (st == BeastAgent::ST_ALERT) {
                    headP -= 8.f * D;
                    tailX = 12.f * D;
                }
            }
            if (st == BeastAgent::ST_STALK) {
                headP += 12.f * D;
                tailX = 8.f * D;
            }
            loc[RIG_HEAD] = Mat4::rotY(headY) * Mat4::rotX(headP);
            loc[RIG_EXTRA] = Mat4::rotX(tailX) * Mat4::rotZ(tailZ);
        }
        evalRig(rig, loc, out);
    };

    forNear(60.f, [&](const World& w) {
        for (size_t i = 0; i < w.people.size(); ++i) {
            const auto& p = w.people[i];
            float dx = camPos_.x - p.pos.x, dz = camPos_.z - p.pos.z;
            float d = std::hypot(dx, dz);
            if (d > 60.f) continue;
            const PakRig* mRig = meshes_.rig(p.mesh);
            if (p.beast) {
                // Authoritative wildlife food-chain pose from BeastAgent (articulated limbs + body motion).
                FrameParams::PersonPose o;
                o.chunk = &w;
                o.index = (int)i;
                o.dist = d;
                o.level = characterLevel(d);
                auto bit = beastAgents_.find(p.key);
                if (bit != beastAgents_.end() && bit->second.init) {
                    const BeastAgent& ag = bit->second;
                    if (ag.state == BeastAgent::ST_DEAD) {
                        // Downed carcass: lies on its side, sinking into the earth before respawning.
                        o.body = Mat4::translation(ag.pos + Vec3{0, 0.14f, 0}) * Mat4::rotY(ag.yaw) * Mat4::rotZ(1.48f);
                        o.head = o.body;
                        o.breath = Mat4::identity();
                        f.people.push_back(o);
                        continue;
                    }
                    float hop = 0.f, pitch = 0.f, roll = 0.f;
                    if (ag.speed > 0.08f) {
                        const float s = clampf(ag.speed / 4.5f, 0.15f, 1.4f);
                        hop = std::fabs(std::sin(ag.walkPhase)) * (ag.species == BeastAgent::SP_RABBIT ? 0.09f : 0.045f) * s;
                        pitch = std::cos(ag.walkPhase) * 0.05f * s;
                        roll = std::sin(ag.walkPhase * 0.5f) * 0.025f * s;
                    }
                    if (ag.state == BeastAgent::ST_STALK) {
                        pitch += 0.06f;  // crouched low while stalking
                        hop *= 0.35f;
                    }
                    const float visYaw = ag.yaw + ag.lookYaw * 0.35f;
                    o.body = Mat4::translation(ag.pos + Vec3{0, hop, 0}) * Mat4::rotY(visYaw) *
                             Mat4::rotX(pitch) * Mat4::rotZ(roll);
                    if (mRig) {
                        poseBeastRig(*mRig, ag.species, ag.state, ag.speed, ag.walkPhase, ag.lookYaw, p.phase, o.rig);
                        o.rigOn = true;
                    }
                } else {
                    o.body = Mat4::translation(p.pos) * Mat4::rotY(p.yaw);
                    if (mRig) {
                        poseBeastRig(*mRig, BeastAgent::SP_DEER, BeastAgent::ST_GRAZE, 0.f, p.phase, 0.f, p.phase, o.rig);
                        o.rigOn = true;
                    }
                }
                o.head = o.body;
                o.breath = Mat4::identity();
                f.people.push_back(o);
                continue;
            }
            Vec3& h = heads_[p.key];
            const bool talking = dlg && p.key == activeKey_;
            // someone to chat with when you are too far away to be part of it
            int partner = -1;
            float partnerD = 2.5f;
            if (d > 8.f) {
                for (size_t j = 0; j < w.people.size(); ++j) {
                    const auto& q = w.people[j];
                    if (j == i || q.beast) continue;
                    float pd = std::hypot(q.pos.x - p.pos.x, q.pos.z - p.pos.z);
                    if (pd < partnerD) { partnerD = pd; partner = (int)j; }
                }
            }
            // Walk cycle from the authoritative NpcAgent simulation (smoothly blended via walkBlend_[p.key]).
            // A step is a fixed length of ground, so the pose is a function of speed as well as phase:
            // the leg amplitude scales with the stride, which is what keeps the stance foot planted
            // (no skating), and the run blend takes the amplitude further and opens the arms.
            float rawW = 0.f;
            float pace = 0.f;  // 0 strolling .. 1 hurrying: how far past a stroll they are going
            float wp = p.phase;
            auto agIt = npcAgents_.find(p.key);
            const bool dueling = !duelKey_.empty() && p.key == duelKey_ && agIt != npcAgents_.end();
            if (agIt != npcAgents_.end() && agIt->second.combat.current_state == CombatState::Dead) {
                FrameParams::PersonPose down;
                down.chunk = &w;
                down.index = (int)i;
                // Knees give way, then the shoulder hits and settles. The collision state
                // is already Dead; only the visible body continues through this short fall.
                const float age = t - agIt->second.fellAt;
                const float fall = smoothstep(.04f, .47f, age);
                const float impact = std::sin(PI * smoothstep(.47f, .61f, age));
                down.body = Mat4::translation(p.pos + Vec3{0, .16f * fall + .025f * impact, 0}) *
                            Mat4::rotY(p.yaw) * Mat4::rotZ(1.49f * fall - .045f * impact);
                if (mRig) {
                    Mat4 loc[RIG_SLOTS];
                    for (auto& joint : loc) joint = Mat4::identity();
                    const float buckle = smoothstep(0.f, .22f, age);
                    loc[RIG_THIGH_R] = Mat4::rotX(-.52f * buckle);
                    loc[RIG_SHIN_R] = Mat4::rotX(.90f * buckle);
                    loc[RIG_FOREARM_L] = Mat4::rotX(-.68f * buckle);
                    evalRig(*mRig, loc, down.rig);
                    down.rigOn = true;
                }
                down.head = down.body;
                down.breath = Mat4::identity();
                down.dist = d;
                down.level = characterLevel(d);
                f.people.push_back(down);
                continue;
            }
            if (dueling) {
                const auto& combat = agIt->second.combat;
                f.enemyBlade = swordPose(combat);
                for (int i = 0; i < Combatant::kTrailSamples; ++i) {
                    f.enemyEcho.span[i] = combat.trail[i];
                    f.enemyEcho.age[i] = combat.trailAge[i];
                }
                f.enemyCombatHead = combat.feet + Vec3{0, p.headPivotY + .42f, 0};
                f.enemyPosture = combat.posture;
                if (combat.current_state == CombatState::WindingUp && combat.strike == Strike::Perilous)
                    f.enemyPeril = .64f + .36f * std::sin(combat.frame * .48f);
            }
            if (agIt != npcAgents_.end()) {
                const NpcAgent& ag = agIt->second;
                wp = ag.walkPhase;
                if (ag.speed > 0.05f) {
                    rawW = clampf(ag.speed / std::max(ag.maxSpeed, 0.1f), 0.f, 1.f);
                    // the townsfolk stroll at maxSpeed; anything past it is a hurry (they only ever
                    // hurry when fleeing, which is the one time a bigger stride is right)
                    pace = clampf((ag.speed - ag.maxSpeed) / std::max(ag.maxSpeed, 0.1f), 0.f, 1.f);
                }
            }
            float& wb = walkBlend_[p.key];
            wb = lerpf(wb, rawW, 1.f - std::exp(-10.f * pdt));
            // pace is smoothed on its own, slower, so a jog that lasts a beat still reads as one
            float& pb = paceBlend_[p.key];
            pb = lerpf(pb, pace, 1.f - std::exp(-6.f * pdt));
            const bool walking = wb > 0.05f;
            // The stance foot is planted for ~52% of the cycle, so it travels stride*0.52 m through
            // character space while the body carries it. The shipping pose (28 degrees of thigh swing)
            // moves it 0.538 m, which is exactly a 1.0 m stride - the pose was tuned for one speed.
            // So the amplitude is scaled by the stride against that reference: a short step gets a
            // short swing, a long one a long one, and the foot stays where it landed instead of
            // skating across the ground. wb gates it, so an idle pose is untouched.
            const float stride = lerpf(kNpcStride, kNpcStride * 1.55f, pb);
            const float amp = wb * stride * kFootTravelPerStride;
            const float liftA = wb * (1.f + 0.35f * pb);
            const float rollA = wb * (1.f + 0.5f * pb);
            const float leanA = wb * (1.f + 1.1f * pb);
            const float walkLift = std::fabs(std::sin(wp)) * 0.028f * liftA;
            const float walkRoll = std::sin(wp) * 0.018f * rollA;
            const float walkLean = 0.04f * leanA;
            {
                // the one you're talking to turns their body towards you; close by, anyone gives a small turn
                float want = std::atan2(dx, dz) - p.yaw;
                want = std::atan2(std::sin(want), std::cos(want));
                float target = 0.f;
                if (talking) {
                    target = clampf(want, -1.3f, 1.3f);
                } else if (walking) {
                    target = 0.f;
                } else if (d < 6.f) {
                    target = clampf(want, -0.35f, 0.35f) * clampf(1.f - d / 6.f, 0.f, 1.f);
                } else if (partner >= 0) {
                    target = std::atan2(w.people[partner].pos.x - p.pos.x, w.people[partner].pos.z - p.pos.z) - p.yaw;
                    target = clampf(std::atan2(std::sin(target), std::cos(target)), -0.3f, 0.3f);
                }
                h.z = lerpf(h.z, target, 1 - std::exp(-2.5f * pdt));
            }
            // a playing clip is authored in swing space: face the committed cut, not the drift yaw
            // Baked attack clip (tools/assets/blender_combat.py): while a clipped strike plays, the
            // rig locs, the root lunge and the blade all come from the bake; the procedural
            // DuelPose keeps running underneath for the blend in and out.
            CombatClipFrame clip;
            int clipPhase = -1;
            float clipW = 0.f;
            if (dueling) {
                const auto& cb = agIt->second.combat;
                clipPhase = combatClipPhase(cb);
                if (clipPhase >= 0 && combatClipFrame(cb.strike, clipPhase, cb.frame, clip)) {
                    const auto& spec = attackFrames(cb.strike);
                    clipW = clipPhase == 0 ? smoothstep(0.f, 3.f, float(cb.frame))
                          : clipPhase == 1 ? 1.f
                                           : smoothstep(0.f, 3.f, float(spec.recovery - 1 - cb.frame));
                } else {
                    clipPhase = -1;
                }
            }
            const float bodyYaw = dueling && clipPhase >= 0
                                      ? lerpAngle(p.yaw, combatFacing(agIt->second.combat), clipW)
                                      : p.yaw + (dueling ? 0.f : h.z);
            float local = std::atan2(dx, dz) - bodyYaw;
            local = std::atan2(std::sin(local), std::cos(local));
            bool looking = d < 10.f && std::fabs(local) < 1.6f;
            if (partner >= 0 && !walking) looking = false;  // they are facing each other instead
            float dy = (camPos_.y - (p.pos.y + p.headPivotY + 0.1f));
            float ty, tp;
            if (looking) {
                ty = clampf(local, -0.75f, 0.75f);
                tp = clampf(-std::atan2(dy, std::max(d, 0.3f)), -0.3f, 0.3f);
            } else if (partner >= 0 && !walking) {
                float pa = std::atan2(w.people[partner].pos.x - p.pos.x, w.people[partner].pos.z - p.pos.z) - bodyYaw;
                pa = std::atan2(std::sin(pa), std::cos(pa));
                ty = clampf(pa, -1.f, 1.f);
                tp = 0.03f * std::sin(t * 0.5f + p.phase * 1.7f);
            } else {
                ty = 0.22f * std::sin(t * 0.21f + p.phase * 3.f);
                tp = 0.04f * std::sin(t * 0.33f + p.phase);
            }
            float k = 1 - std::exp(-(looking ? 4.f : 1.5f) * pdt);
            h.x = lerpf(h.x, ty, k);
            h.y = lerpf(h.y, tp, k);
            float nod = 0.f;
            if (talking) nod = std::sin(t * 3.1f + p.phase) * 0.025f + std::sin(t * 1.7f) * 0.015f;
            else if (partner >= 0 && !walking) nod = 0.02f * std::sin(t * 1.2f + p.phase * 2.f);
            float tilt = looking ? 0.f : 0.035f * std::sin(t * 0.27f + p.phase * 4.1f);
            float lean = walking ? walkLean : (partner >= 0 ? 0.02f * std::sin(t * 0.55f + p.phase) : 0.f);
            FrameParams::PersonPose o;
            o.chunk = &w;
            o.index = (int)i;
            const DuelPose fight = dueling ? duelPose(agIt->second.combat) : DuelPose{};
            float pelvisY = walkLift, roll = walkRoll;
            if (dueling) {
                const float age = t - agIt->second.recoilAt;
                const float recoil = smoothstep(0.f, .045f, age) * (1.f - smoothstep(.045f, .24f, age));
                const float procW = 1.f - clipW;
                lean += procW * .085f * fight.weight - .15f * recoil;
                roll += procW * .045f * fight.twist + .08f * recoil;
                pelvisY -= procW * (.012f + .055f * fight.crouch);
                if (clipPhase >= 0) {
                    pelvisY += clip.root.y;
                    lean += clip.root.z * .38f;
                    roll -= clip.root.x * .55f;
                }
            }
            o.body = Mat4::translation(p.pos + Vec3{0, pelvisY, 0}) * Mat4::rotY(bodyYaw) *
                     (clipPhase >= 0 ? Mat4::translation(clip.root) : Mat4::identity()) *
                     Mat4::rotX(lean) * Mat4::rotZ(roll) * idleSway(t, p.phase);
            o.head = o.body * Mat4::translation({0, p.headPivotY, 0}) * Mat4::rotY(h.x) *
                     Mat4::rotX(h.y + nod) * Mat4::rotZ(tilt) * Mat4::translation({0, -p.headPivotY, 0});
            o.breath = breath(t, p.phase, p.chestPivotY);
            o.dist = d;
            o.level = characterLevel(d);
            const bool far = o.level == 1;
            // Articulated humanoid rig pose (walk cycle + relaxed idle/talking gesture).
            // Hips and torso swing with the stride, and the living regions read the same pose now:
            // the cloth and chest sims ride their own slot (their pinned targets are the shader's
            // formula, so the seam still matches the static mesh), and the cloth's hull walks the
            // thigh poses - a straight walk pumps the garments every step instead of only turns,
            // stops and gusts moving them. The tail reads the hips alone (o.rig[RIG_HIPS] as parent).
            const float wRig = wb;
            const float idleRig = 1.f - wb;
            if (mRig && (wRig > 1e-3f || idleRig > 1e-3f)) {
                constexpr float D = PI / 180.f;
                Mat4 loc[16];
                for (int s = 0; s < 16; ++s) loc[s] = Mat4::identity();
                const float s = std::sin(wp), c = std::cos(wp);
                // the counter-rotation grows with the pace: a stroll barely twists, a run swings.
                // wRig gates it: at rest the hips and torso are exactly identity, so the idle pose
                // is unchanged (and the chest's anchors stay where the static mesh puts them).
                const float twist = lerpf(1.f, 1.7f, pb) * amp * wRig;
                loc[RIG_HIPS] = Mat4::rotY(s * 5.f * twist * D);
                loc[RIG_TORSO] = Mat4::rotY(-s * 8.f * twist * D) * Mat4::rotX(3.f * twist * D);
                const float legW = wRig;
                if (legW > 1e-3f) {
                    // Legs: opposite thigh swing, knee bend on lift/carry, ankle flex. The swing is
                    // `amp`, so a step's length on the ground matches the stride that produced it.
                    const float A = 28.f * amp;
                    const float kB = (12.f + 14.f * pb) * amp;   // the standing knee bend, more at a run
                    const float kA = (28.f + 12.f * pb) * amp;   // ...and how much it folds on the carry
                    const float thL = -s * A * legW * D;
                    const float thR = s * A * legW * D;
                    const float shL = (kB + kA * std::max(0.f, c)) * legW * D;
                    const float shR = (kB + kA * std::max(0.f, -c)) * legW * D;
                    const float ftL = (-8.f * c + 6.f * s) * legW * D;
                    const float ftR = (8.f * c - 6.f * s) * legW * D;
                    loc[RIG_THIGH_L] = Mat4::rotX(thL);
                    loc[RIG_SHIN_L] = Mat4::rotX(shL);
                    loc[RIG_FOOT_L] = Mat4::rotX(ftL);
                    loc[RIG_THIGH_R] = Mat4::rotX(thR);
                    loc[RIG_SHIN_R] = Mat4::rotX(shR);
                    loc[RIG_FOOT_R] = Mat4::rotX(ftR);
                }
                // Arms: counter-swing opposite the legs + relaxed idle elbow bend + conversational gesture when talking
                const float idleArm = (0.5f + 0.5f * std::sin(t * 1.1f + p.phase)) * idleRig;
                const float talkGest = talking ? (0.5f + 0.5f * std::sin(t * 2.4f + p.phase)) * idleRig : 0.f;
                // the swing is scaled by amp like the legs, so a step and the arm that drives it
                // agree; a run swings the arms further and bends the elbows more
                const float armA = 24.f * amp * (1.f + 1.1f * pb);
                const float elbowA = 14.f * amp + 16.f * pb * wRig;
                const float uaL = (s * armA * wRig - 3.f * idleArm - 8.f * talkGest) * D;
                const float uaR = (-s * armA * wRig - 3.f * idleArm - 14.f * talkGest) * D;
                const float faL = ((-elbowA - elbowA * std::max(0.f, -s)) * wRig - (8.f + 4.f * idleArm) * idleRig - 18.f * talkGest) * D;
                const float faR = ((-elbowA - elbowA * std::max(0.f, s)) * wRig - (8.f + 4.f * idleArm) * idleRig - 26.f * talkGest) * D;
                loc[RIG_UPPERARM_L] = Mat4::rotX(uaL);
                loc[RIG_FOREARM_L] = Mat4::rotX(faL);
                loc[RIG_UPPERARM_R] = Mat4::rotX(uaR);
                loc[RIG_FOREARM_R] = Mat4::rotX(faR);
                if (dueling) {
                    // Load the back leg, turn from the hips, then let the chest and free hand
                    // counterbalance the cut. Keep the locomotion underneath while circling.
                    const float bend = .12f + .46f * fight.crouch;
                    loc[RIG_HIPS] = loc[RIG_HIPS] * Mat4::rotY(fight.twist * .32f);
                    loc[RIG_TORSO] = loc[RIG_TORSO] * Mat4::rotY(fight.twist * .68f);
                    loc[RIG_THIGH_R] = loc[RIG_THIGH_R] * Mat4::rotX(-bend - .14f * (1.f + fight.weight));
                    loc[RIG_THIGH_L] = loc[RIG_THIGH_L] * Mat4::rotX(-bend + .14f * (1.f + fight.weight));
                    for (auto slot : {RIG_SHIN_L, RIG_SHIN_R}) loc[slot] = loc[slot] * Mat4::rotX(bend * 1.55f);
                    for (auto slot : {RIG_FOOT_L, RIG_FOOT_R}) loc[slot] = loc[slot] * Mat4::rotX(-bend * .55f);
                    loc[RIG_UPPERARM_L] = Mat4::rotZ(.12f - .18f * fight.twist) * Mat4::rotX(-.45f + .24f * fight.weight);
                    loc[RIG_FOREARM_L] = Mat4::rotX(-.95f + .34f * fight.weight);
                }
                if (dueling) weapon_arm::aim(*mRig, o.body, loc, f.enemyBlade);
                if (dueling && clipPhase >= 0) {
                    // The bake owns the body while it plays. Blending over the aim-solved pose
                    // (not the raw walk cycle) keeps the sword hand tracking the blade through
                    // both hand-offs: windup entry and the recovery return.
                    for (int s = 0; s < RIG_SLOTS; ++s) loc[s] = orthoBlend(loc[s], clip.loc[s], clipW);
                }
                evalRig(*mRig, loc, o.rig);
                o.rigOn = true;
            }
            if (p.tail && o.level < 2 && d < kTailSimDistance && (far ? p.lodTailIdx : p.tailIdx)) {
                int mood = MOOD_AUTO;
                {
                    std::lock_guard<std::mutex> lock(moodMutex_);
                    auto it = moods_.find(p.key);
                    if (it == moods_.end()) it = moods_.find("*");
                    if (it != moods_.end()) mood = it->second;
                }
                // left to itself: tail up for whoever comes to talk (cats greet that way), else easy and low
                if (mood == MOOD_AUTO) mood = talking || (looking && d < 4.f) ? MOOD_HAPPY : MOOD_NEUTRAL;
                TailSim& ts = tails_[p.key];
                if (!ts.live) {  // each their own lean and idle timing
                    ts.side = 12.f * std::sin(p.phase * 7.3f);
                    ts.seed = (uint32_t)std::hash<std::string>()(p.key) | 1u;
                }
                // the tail rides the rig's hips, not the body: the hips carry the walk cycle, so the
                // tail inherits the stride and the turn (and turns in place swing it: the hips' angular
                // velocity is measured in their own frame, where the body's linear one is ~zero)
                ts.step(*p.tail, o.body, o.rigOn ? o.rig[RIG_HIPS] : o.body, mood, t);
                ts.skin(*p.tail, o.body, far ? 1 : 0, tailVerts_, tailIdx_);
                o.tail = true;
            }
            // a living chest nearby (soft.h): its triangles sit just before the tail's, so the
            // renderer's cut composes; the same dynamic batch carries both. DBG_NO_SOFT (the perf
            // A/B probe) leaves it to the static mesh, exactly as beyond the 12 m gate.
            if (p.soft && o.level < 2 && d < kSoftSimDistance && !(debugFlags_.load() & DBG_NO_SOFT) &&
                (far ? p.lodSoftIdx : p.softIdx)) {
                auto sb = std::chrono::steady_clock::now();
                SoftSim& ss = softs_[p.key];
                // the gate hand-back is a fade and not a pop, like the cloth's: the last metres
                // blend the deformation out so the region lands on the static mesh exactly
                const float fade = 1.f - smoothstep(kSoftSimDistance - kSoftFade, kSoftSimDistance, d);
                ss.step(*p.soft, o.body, o.rigOn ? o.rig[RIG_TORSO] : kIdRig[RIG_TORSO], o.breath, t);
                ss.skin(*p.soft, o.body, o.rigOn ? o.rig[RIG_TORSO] : kIdRig[RIG_TORSO], o.breath,
                        far ? 1 : 0, fade, tailVerts_, tailIdx_);
                o.soft = true;
                softMs += std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - sb).count();
                ++softSimmed_;
            }
            // living clothes (cloth.h): skirts, cloaks, tabards, scarves and long ponytails. Their
            // triangles sit between the chest's and the tail's in the static range, so the same cut
            // composes and the same dynamic batch carries all three. DBG_NO_CLOTH (the perf A/B probe)
            // leaves them to the static mesh, exactly as beyond the 14 m gate does.
            if (p.cloth && o.level < 2 && d < kClothSimDistance && !(debugFlags_.load() & DBG_NO_CLOTH) &&
                (far ? p.lodClothIdx : p.clothIdx) &&
                clothBudget_ + p.cloth->particles() <= clothBudgetMax()) {
                auto cb = std::chrono::steady_clock::now();
                ClothSim& cs = cloths_[p.key];
                cs.step(*p.cloth, o.body, o.head, o.breath, o.rigOn ? o.rig : kIdRig,
                        t, 1.f + wx_.rain);
                // the last metres before the gate blend the deformation out, so handing the garment
                // back to the static mesh is a fade and not a pop
                const float fade = 1.f - smoothstep(kClothSimDistance - kClothFade, kClothSimDistance, d);
                cs.skin(*p.cloth, o.body, o.head, o.breath, o.rigOn ? o.rig : kIdRig,
                        far ? 1 : 0, fade, tailVerts_, tailIdx_);
                o.cloth = true;
                clothBudget_ += p.cloth->particles();
                clothMs += std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - cb).count();
                ++clothSimmed_;
            }
            f.people.push_back(o);
        }
    });
    msSoft_ = msSoft_ * 0.9f + softMs * 0.1f;
    msCloth_ = msCloth_ * 0.9f + clothMs * 0.1f;
    if (heads_.size() > 512) heads_.clear();
    if (walkBlend_.size() > 512) walkBlend_.clear();
    if (paceBlend_.size() > 512) paceBlend_.clear();
    // the living-region sims nobody has stepped for a while are dropped one by one, not wiped: a
    // clear() here snapped every garment in view back to its authored rest pose mid-walk (a hem
    // stopped dead for a step, then woke), because enough *different* people had been seen since
    // the last wipe - not because anyone left. Two seconds past its last step is well beyond every
    // gate, so re-entry reseeds at rest either way and eviction never touches a live sim.
    auto evict = [t](auto& map) {
        if (map.size() <= 256) return;
        for (auto it = map.begin(); it != map.end();)
            it = (t - it->second.lastT > 2.f) ? map.erase(it) : std::next(it);
    };
    evict(tails_);
    evict(softs_);
    evict(cloths_);
    f.tailVerts = &tailVerts_;
    f.tailIdx = &tailIdx_;
    for (size_t fi = 0; fi < fires_.size(); ++fi) {
        const auto& fire = fires_[fi];
        FrameParams::FireFx fx;
        const float s = fire.scale / 1.35f;
        fx.ember = Mat4::translation(fire.pos + Vec3{0, 0.36f * s, 0}) * Mat4::rotY(t * 0.4f + fi) *
                   Mat4::scale(Vec3{1, 1, 1} * ((0.92f + flicker_ * 0.18f) * s));
        for (int i = 0; i < 3; ++i) {
            float sy = (1 + std::sin(t * (9 + i * 2) + i + fi) * 0.18f) * 1.f;
            float sx = 1 + std::sin(t * (7 + i) + i + fi) * 0.1f;
            Vec3 lp{(i - 1) * 0.1f * s, (0.55f + i * 0.05f) * s, ((i % 2) ? 0.08f : -0.08f) * s};
            fx.flames[i] = Mat4::translation(fire.pos + lp) * Mat4::rotY(t * (0.4f + i * 0.2f)) * Mat4::scale(Vec3{sx, sy, sx} * s);
        }
        f.fires.push_back(fx);
    }
    // the horse is drawn on its own (not part of a chunk): one draw call wherever it stands
    f.mount = mountAlive_ && std::hypot(mountPos_.x - camPos_.x, mountPos_.z - camPos_.z) < 90.f;
    if (f.mount) {
        const float mSpd = riding_ ? std::hypot(player_.vx, player_.vz) : 0.f;
        const float s = clampf(mSpd / 5.5f, 0.f, 1.3f);
        const float hop = mSpd > 0.1f ? std::fabs(std::sin(walkPhase_)) * 0.045f * s : 0.f;
        const float pitch = mSpd > 0.1f ? std::cos(walkPhase_) * 0.04f * s : 0.f;
        f.mountModel = Mat4::translation(mountPos_ + Vec3{0, hop, 0}) * Mat4::rotY(mountYaw_) * Mat4::rotX(pitch);
        if (const PakRig* hRig = meshes_.rig("horse")) {
            poseBeastRig(*hRig, BeastAgent::SP_HORSE, mSpd > 0.1f ? BeastAgent::ST_WANDER : BeastAgent::ST_ALERT,
                         mSpd, walkPhase_, 0.f, 0.7f, f.mountRig);
            f.mountRigOn = true;
        }
    }
    f.aurora = &aurora_.vertices();
    f.auroraStrength = aurora_.strength();
    if (!snowMask_.empty()) {
        f.snowMask = snowMask_.data();
        f.snowMaskVersion = snowMaskVersion_;
        f.snowMaskRes = kSnowMaskRes;
        f.snowCenterX = snowMaskCX_;
        f.snowCenterZ = snowMaskCZ_;
        f.snowSpan = kSnowSpan;
        f.snowStrength = snowMaskHas_ ? 1.f : 0.f;
    }
    f.particles = &points_;
    bool sparkBatch = false;
    for (const auto& spark : combatSparks_) {
        if (spark.life <= 0) continue;
        if (!sparkBatch) { framePoints_ = points_; sparkBatch = true; }
        const float life = spark.life / spark.maxLife;
        // Three tapering additive beads form a short trail without a second GPU batch.
        for (int i = 0; i < 3; ++i) {
            const Vec3 p = spark.pos - spark.vel * (.009f * i);
            framePoints_.push_back({p.x, p.y, p.z, (.025f + life * .037f) / (1.f + .55f * i),
                                    uint8_t(spark.color >> 16), uint8_t(spark.color >> 8), uint8_t(spark.color),
                                    uint8_t(255.f * life / (1.f + .7f * i)), 1});
        }
    }
    if (sparkBatch) f.particles = &framePoints_;
    f.rain = &rainLines_;
    f.creatures = &creatures_;
    const bool snow = snowing_;
    f.overcast = smoothstep(0.f, 0.6f, wx_.rain);
    f.wet = snow ? 0.f : wx_.wet;
    f.rainAmount = snow ? 0.f : wx_.rain;
    f.flash = wx_.flash;
    f.debug = debugFlags_.load();
    return f;
}

// ---------------------------------------------------------------- testing

void Engine::teleport(float x, float z) {
    std::lock_guard<std::mutex> stateLock(worldStateMutex_);
    resetCombat(true);
    player_.x = x;
    player_.z = z;
    player_.vx = player_.vz = 0;
    {
        std::lock_guard<std::mutex> lock(poseMutex_);
        posePending_ = false;
        spawnPending_ = false;
    }
    stream(true);
    if (auto g = gen()) camPos_ = {x, g->height(x, z) + kEye, z};
    updateAtmosphere(0.f, true);
    placeTimer_ = 0;
    gatherTimer_ = 0;
}
void Engine::face(float yaw, float pitch) { player_.yaw = yaw; player_.pitch = pitch; }
void Engine::simulate(int frames, float dt) {
    std::lock_guard<std::mutex> stateLock(worldStateMutex_);
    auto ms = [](std::chrono::steady_clock::time_point a) {
        return std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - a).count();
    };
    auto t0 = std::chrono::steady_clock::now();
    stream(sync_);
    msStream_ = msStream_ * 0.9f + ms(t0) * 0.1f;
    if (frames > 0 && sync_) updateAtmosphere(0.f, true);
    for (int i = 0; i < frames; ++i) {
        t0 = std::chrono::steady_clock::now();
        update(dt);
        msUpdate_ = msUpdate_ * 0.9f + ms(t0) * 0.1f;
    }
}
void Engine::renderNow() {
    if (!glReady_ && (!assetsReady_.load() || !finishGlInit())) return;
    auto t0 = std::chrono::steady_clock::now();
    renderer_.render(frameParams());
    msRender_ = msRender_ * 0.9f + std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count() * 0.1f;
    draws_.store(renderer_.drawCalls());
}

}  // namespace ash
