// Procedural audio: every sound is synthesized (filtered noise, oscillators, envelopes), so the
// game ships no audio files. One AAudio output stream; the engine writes target levels and events
// into Audio::Params from the game thread, the audio callback reads them and smooths every level.
//
//   ambience: wind (gusting, band-limited noise), birdsong, crickets, the wastes' low drone,
//             leaves rustling, frogs and owls at night, bats overhead
//   weather:  rain hiss + droplet ticks, thunder (crack + rolling rumble) after lightning
//   world:    water babble near rivers, ocean swell and breaking waves at the shore, campfire
//             crackle, crowds murmuring inside a town, bubbles underwater
//   player:   footsteps per surface (grass, dirt, sand, snow, rock, water, ash, wood, stone,
//             leaves), swimming strokes, wing-flutter while gliding
//   life:     creature calls (hawk, crow, wolf, boar, deer, rabbit, horse, owl, frog, bat, howl)
#pragma once
#include <atomic>
#include <cstdint>

namespace ash {

enum class Surface : int { Grass = 0, Dirt, Sand, Snow, Rock, Water, Ash, Wood, Stone, Leaves };

class Audio {
public:
    struct Params {
        std::atomic<float> master{1.f};
        std::atomic<float> wind{0.f};        // 0..1
        std::atomic<float> rain{0.f};        // 0..1
        std::atomic<float> water{0.f};       // 0..1 (proximity)
        std::atomic<float> waterFlow{0.5f};  // 0 still lake .. 1 fast stream
        std::atomic<float> fire{0.f};        // 0..1 (proximity)
        std::atomic<float> birds{0.f};       // 0..1
        std::atomic<float> crickets{0.f};    // 0..1
        std::atomic<float> drone{0.f};       // 0..1 (ember wastes)
        std::atomic<float> leaves{0.f};      // 0..1 rustling foliage near the ear
        std::atomic<float> ocean{0.f};       // 0..1 shore proximity; swell and breaking waves
        std::atomic<float> crowd{0.f};       // 0..1 inside a town: distant voices and bustle
        std::atomic<float> night{0.f};       // 0..1 how nocturnal it is (frogs, owls, bats)
        std::atomic<float> frogs{0.f};       // 0..1 wet ground at night
        std::atomic<float> under{0.f};       // 0..1 submerged: everything muffles, bubbles rise
        std::atomic<int> steps{0};           // increments once per footstep
        std::atomic<int> stepSurface{0};     // Surface of the latest step
        std::atomic<float> stepGain{1.f};
        std::atomic<int> hooves{0};          // a horse's hooves while riding
        std::atomic<float> hoofGain{1.f};
        std::atomic<int> strokes{0};         // a swimming stroke (one arm over)
        std::atomic<int> flutters{0};        // a gust catching your wings
        std::atomic<int> thunders{0};        // increments once per thunder clap
        std::atomic<float> thunderGain{1.f}; // nearer strikes are louder and sharper
        std::atomic<int> plops{0};           // a fish breaking the surface
        std::atomic<float> plopGain{0.5f}, plopPan{0.5f};
        std::atomic<int> cries{0};  // a creature call; cryKind picks the voice (see the list in audio.cpp)
        std::atomic<int> cryKind{0};
        std::atomic<float> cryGain{0.3f}, cryPan{0.5f};
        std::atomic<int> chimes{0};  // kind 0: an ember taken (bright rising bells); 1: through a waygate
        std::atomic<int> chimeKind{0};
        std::atomic<int> meleeEvents{0}, meleeKind{0};
        // space: a short stereo reverb send, and distance low-pass per source (1 bright .. 0 muffled)
        std::atomic<float> space{0.14f};
        std::atomic<float> waterCut{1.f}, fireCut{1.f}, plopCut{1.f}, cryCut{1.f};
    };

    Params params;

    // Opens the output stream (Android) and starts it. Safe to call repeatedly.
    void start();
    void pause();
    void resume();
    void stop();
    // Re-opens the stream after a disconnect (headphones plugged in or out); call once per frame.
    void poll();
    // Mixes `frames` interleaved stereo float frames at `rate` Hz (the stream callback; also used
    // offline by desktop tools to render a WAV).
    void render(float* out, int frames, int rate);
    int rate() const { return rate_; }
    void markDisconnected() { restart_.store(true); }

private:
    struct Dropl { float phase = 0, freq = 0, amp = 0, decay = 0, pan = 0.5f; };
    struct Pop { float amp = 0, decay = 0, pan = 0.5f, lp = 0; };
    struct Chirp { int notesLeft = 0; float t = 0, dur = 0, gap = 0, f0 = 0, f1 = 0, phase = 0, pan = 0.5f, amp = 0; };
    // Chamberlin state-variable filter; f = 2 sin(pi fc / rate), q = damping (1/Q). Returns band-pass.
    // The recursion only stays bounded while f + q < 2, so the damping is clamped: without it a
    // resonant filter at a high centre frequency runs away to infinity and the mix goes NaN.
    struct Svf { float lo = 0, band = 0; float process(float in, float f, float q) {
        if (q > 1.98f - f) q = 1.98f - f;
        lo += f * band; float hi = in - lo - q * band; band += f * hi; return band; } };
    // One footfall: a soft low thud (felt more than heard) under a granular surface texture (grass
    // rustle, grit, snow crunch), as two hits: heel, then toe.
    struct Step { float t = -1, dur = 0, gain = 0, pitch = 1, pan = 0.5f, gap = 0.06f, phase = 0, grain = 0,
                  body = 0, body2 = 0, tex = 0; int surface = 0; Svf f; };
    // One horse hoofbeat: a harder, brighter knock than a boot, with a short ring and a dust puff.
    struct Hoof { float t = -1, dur = 0, gain = 0, pan = 0.5f, pitch = 1, phase = 0, lp = 0; };
    // One swimming stroke: water pushed past the ear, a filtered noise swell with a bubbling edge.
    struct Stroke { float t = -1, dur = 0, gain = 0, pan = 0.5f, phase = 0; Svf f; };
    // A gust of wind catching your wings: a broad noise whoosh that swells and falls away.
    struct Flutter { float t = -1, dur = 0, gain = 0, phase = 0; Svf f; };
    // One wave breaking on the shore: a hiss that rises, crests, and drains away down the beach.
    struct Wave { float t = -1, dur = 0, gain = 0, pan = 0.5f, f = 0; Svf lp; float lpState = 0; };

    uint32_t rng_ = 0x9e3779b9u;
    float white() { rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5; return (rng_ >> 8) * (2.f / 16777216.f) - 1.f; }
    float uni() { return white() * 0.5f + 0.5f; }

    // smoothed levels (audio thread)
    float sWind_ = 0, sRain_ = 0, sWater_ = 0, sFlow_ = 0, sFire_ = 0, sBirds_ = 0, sCrickets_ = 0, sDrone_ = 0,
          sMaster_ = 0, sLeaves_ = 0, sOcean_ = 0, sCrowd_ = 0, sNight_ = 0, sFrogs_ = 0, sUnder_ = 0;
    int seenSteps_ = 0, seenThunders_ = 0, seenPlops_ = 0, seenCries_ = 0, seenChimes_ = 0;
    int seenHooves_ = 0, seenStrokes_ = 0, seenFlutters_ = 0, seenMelee_ = 0;
    struct MeleeVoice { float t = -1, phase = 0; int kind = 0; Svf filter; } melee_;
    // chimes: a few bell partials per note; kind 0 three rising notes, kind 1 a slow low chord swell
    struct Chime { float t = -1; int kind = 0; float ph[9] = {}; Svf f; } chime_;
    // fish plop: a pitched "bloop" falling in pitch, plus a little splash noise
    struct Plop { float t = -1, gain = 0, pan = 0.5f, phase = 0, f0 = 600; float lp = 0, cutLp = 0; Svf f; } plops_[2];
    int plopNext_ = 0;
    // creature calls: kind picks the voice (hawk, crow, wolf, boar, deer, rabbit, horse, owl, frog, bat)
    struct Cry { float t = -1, gain = 0, pan = 0.5f, phase = 0, phase2 = 0, lp = 0, cutLp = 0; int kind = 0, notes = 1; Svf f; } cry_;
    // Several creatures can call in the same frame; a short FIFO keeps them all instead of dropping all
    // but the last.
    static const int kCryQueue = 8;
    struct CryEvent { int kind = 0; float gain = 0, pan = 0.5f; };
    CryEvent cryQueue_[kCryQueue];
    int cryHead_ = 0, cryTail_ = 0;
    // wind
    float windLp_[2] = {0, 0}, gust_ = 0.5f, gustTarget_ = 0.5f, gustTimer_ = 0;
    Svf windBand_[2];
    // rain
    float rainHp_[2] = {0, 0}, rainPrev_[2] = {0, 0}, rainLp_[2] = {0, 0};
    Dropl drops_[16];
    // water
    Svf waterBand_[2];
    float babblePh_[4] = {0, 0, 0, 0}, babbleF_[4] = {3.1f, 5.3f, 7.9f, 11.7f}, waterLp_ = 0;
    // fire
    Pop pops_[12];
    float fireLp_ = 0;
    // birds, crickets, drone
    Chirp birds_[2];
    float birdWait_[2] = {1.f, 2.5f};
    float cricketT_ = 0, cricketPh_[2] = {0, 0};
    float dronePh_[2] = {0, 0}, droneLp_ = 0, droneLp2_ = 0;
    // thunder
    float thunderT_ = -1, thunderGain_ = 1, thunderLp_ = 0, thunderLp2_ = 0, rollPh_ = 0;
    // leaves: gusts of broad rustling noise, two clumps (near and far) for a little width
    float leafPh_[2] = {0, 0}, leafGust_[2] = {0, 0}, leafTimer_[2] = {0, 0}, leafAge_[2] = {0, 0};
    Svf leafBand_[2];
    // ocean: a slow swell under randomly spaced breaking waves
    float swellPh_ = 0, swellAm_ = 0.5f, waveTimer_ = 2.f, swellLp_ = 0, swellLp2_ = 0;
    Wave waves_[3];
    int waveNext_ = 0;
    // crowd: a loop of faint murmur (formant-ish band-passed noise) plus the odd laugh or call
    float crowdPh_ = 0, crowdLp_ = 0, murmurLp_ = 0, voiceTimer_ = 3.f;
    Svf murmurBand_[2];
    // one voice out of the wash: a short syllable of filtered noise, pitched and panned
    struct Voice { float t = -1, dur = 0, gain = 0, hz = 0, q = 1, pan = 0.5f; Svf f; };
    Voice voice_;
    // frogs: a wet-ground chorus of short croaks; each frog is its own timer and voice
    float frogTimer_[3] = {1.f, 2.5f, 4.f}, frogPh_[3] = {0, 0, 0};
    float frogT_[3] = {-1, -1, -1}, frogDur_[3] = {0, 0, 0}, frogAmp_[3] = {0, 0, 0}, frogHz_[3] = {0, 0, 0},
          frogPan_[3] = {0.5f, 0.5f, 0.5f};
    // owls: two soft hoots, the second lower, every few seconds
    float owlTimer_ = 5.f, owlPh_ = 0, owlEnv_ = 0;
    // bats: a fast chirp of falling sweeps, high and dry
    float batTimer_ = 2.f, batT_ = -1, batPh_ = 0, batF_ = 0;
    // underwater: a low rumble and rising bubbles
    float underLp_ = 0, underLp2_ = 0, bubTimer_ = 0, bubPh_ = 0;
    float masterLp_[2] = {0, 0};
    // a short stereo reverb (4 damped combs + 2 allpasses per channel); one mono send, wet return
    float sSpace_ = 0;
    float comb_[2][4][1400] = {};
    int combIdx_[2][4] = {};
    float combStore_[2][4] = {};
    float ap_[2][2][600] = {};
    int apIdx_[2][2] = {};
    float reverbSample(float in, int ch);
    // distance low-pass (water is stereo, fire is summed into two states for a small width)
    float waterDistLp_[2] = {0, 0}, fireDistLp_[2] = {0, 0};
    float sWaterCut_ = 1, sFireCut_ = 1, sCryCut_ = 1, sPlopCut_ = 1;
    // footsteps
    Step steps_[3];
    int stepNext_ = 0, stepFoot_ = 0;
    // the horse's hooves: four beats, a little stutter in the cadence like a real gait
    Hoof hooves_[4];
    int hoofNext_ = 0;
    // swimming: one stroke per arm over, alternating sides
    Stroke strokes_[2];
    int strokeNext_ = 0;
    // wing flutter
    Flutter flutter_;

    void* stream_ = nullptr;  // AAudioStream* on Android
    std::atomic<bool> restart_{false}, paused_{false};
    int rate_ = 48000;
    void open();
    void triggerStep(int surface, float gain);
};

}  // namespace ash
