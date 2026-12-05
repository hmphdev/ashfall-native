#include "audio.h"

#include <cmath>

#include "math.h"
#include "platform.h"

#if defined(__ANDROID__)
#include <aaudio/AAudio.h>
#endif

namespace ash {

namespace {
constexpr float kTau = 6.2831853f;
inline float svfF(float hz, int rate) { return 2.f * std::sin(3.14159265f * std::fmin(hz, rate * 0.24f) / rate); }
inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

#if defined(__ANDROID__)
aaudio_data_callback_result_t onData(AAudioStream*, void* user, void* data, int32_t frames) {
    Audio* a = static_cast<Audio*>(user);
    a->render(static_cast<float*>(data), frames, a->rate());
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}
void onError(AAudioStream*, void* user, aaudio_result_t err) {
    if (err == AAUDIO_ERROR_DISCONNECTED) static_cast<Audio*>(user)->markDisconnected();
}
#endif
}  


void Audio::open() {
#if defined(__ANDROID__)
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) { ASH_LOGE("audio: no stream builder"); return; }
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setDataCallback(b, onData, this);
    AAudioStreamBuilder_setErrorCallback(b, onError, this);
    AAudioStream* s = nullptr;
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &s);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK) { ASH_LOGE("audio: open failed (%s)", AAudio_convertResultToText(r)); return; }
    rate_ = AAudioStream_getSampleRate(s);
    stream_ = s;
    if (!paused_.load()) AAudioStream_requestStart(s);
    ASH_LOGI("audio: %d Hz, burst %d frames", rate_, AAudioStream_getFramesPerBurst(s));
#endif
}

void Audio::start() {
    if (!stream_) open();
}

void Audio::pause() {
    paused_.store(true);
#if defined(__ANDROID__)
    if (stream_) AAudioStream_requestPause(static_cast<AAudioStream*>(stream_));
#endif
}

void Audio::resume() {
    paused_.store(false);
#if defined(__ANDROID__)
    if (stream_) AAudioStream_requestStart(static_cast<AAudioStream*>(stream_));
#endif
}

void Audio::stop() {
#if defined(__ANDROID__)
    if (stream_) AAudioStream_close(static_cast<AAudioStream*>(stream_));
#endif
    stream_ = nullptr;
}

void Audio::poll() {
    if (!restart_.exchange(false)) return;
    stop();
    open();
}

// ---------------------------------------------------------------- synthesis

namespace {
// cryKind, the voice a creature call uses:
//   0 hawk   1 crow    2 wolf (snarl/growl)  3 boar     4 deer     5 rabbit
//   6 horse  7 owl     8 frog               9 bat      10 wolf howl
//
// Per surface: body low-pass (Hz) and level, texture band centre (Hz), damping and level, grain rate
// (per second; 0 = smooth noise), grain decay (s), length (s), toe level relative to the heel, and
// how resonant the body is (a board rings, snow and sand don't).
float fade(float a, float b, float x) { x = std::fmin(1.f, std::fmax(0.f, (x - a) / (b - a))); return x * x * (3 - 2 * x); }

struct StepVoice { float bodyHz, body, texHz, texQ, tex, grains, grainDecay, dur, toe, ring; };
const StepVoice kStepVoices[] = {
    {140, 0.55f, 1700, 1.4f, 0.20f, 700, 0.0025f, 0.24f, 0.7f, 0.0f},   // grass: soft thud, leafy rustle
    {170, 0.75f, 2300, 1.2f, 0.12f, 350, 0.0015f, 0.20f, 0.6f, 0.0f},   // dirt: firmer thud, a little grit
    {120, 0.40f, 1400, 1.8f, 0.16f, 0, 0, 0.30f, 0.8f, 0.0f},           // sand: muffled, a slow soft shush
    {150, 0.45f, 1900, 1.0f, 0.26f, 1300, 0.0018f, 0.30f, 0.9f, 0.1f},  // snow: packed crunch
    {220, 0.60f, 2800, 0.9f, 0.10f, 120, 0.0010f, 0.14f, 0.5f, 0.25f},  // rock: short knock, tiny scuff
    {260, 0.35f, 900, 1.2f, 0.30f, 0, 0, 0.36f, 0.6f, 0.0f},            // water: a slosh
    {110, 0.45f, 1100, 1.8f, 0.14f, 200, 0.0030f, 0.28f, 0.8f, 0.0f},   // ash: dull and powdery
    {200, 0.50f, 1500, 2.2f, 0.16f, 260, 0.0012f, 0.18f, 0.5f, 0.55f},  // wood: a hollow board knock
    {240, 0.65f, 3200, 0.8f, 0.08f, 200, 0.0010f, 0.13f, 0.45f, 0.35f}, // stone: hard, bright tap
    {120, 0.42f, 2400, 1.1f, 0.24f, 1100, 0.0016f, 0.26f, 0.85f, 0.0f}, // leaves: dry, papery rustle
};
constexpr int kNumSurfaces = (int)(sizeof(kStepVoices) / sizeof(kStepVoices[0]));
}  // namespace

void Audio::triggerStep(int surface, float gain) {
    Step& s = steps_[stepNext_];
    stepNext_ = (stepNext_ + 1) % 3;
    const int foot = stepFoot_ ^= 1;
    s = Step{};
    s.t = 0;
    s.surface = surface < 0 || surface >= kNumSurfaces ? 0 : surface;
    s.gain = gain * (0.75f + 0.5f * uni());
    s.pitch = 0.88f + 0.24f * uni();
    s.pan = foot ? 0.44f : 0.56f;  // left and right foot sit a little apart
    s.gap = 0.045f + 0.035f * uni();
    s.dur = kStepVoices[s.surface].dur * (0.9f + 0.2f * uni());
}

void Audio::render(float* out, int frames, int rate) {
    const float dt = 1.f / rate;
    const float k = 1.f - std::exp(-dt / 0.35f);  // level smoothing (~0.35 s)
    const float tWind = params.wind.load(), tRain = params.rain.load(), tWater = params.water.load(),
                tFlow = params.waterFlow.load(), tFire = params.fire.load(), tBirds = params.birds.load(),
                tCrickets = params.crickets.load(), tDrone = params.drone.load(),
                tMaster = paused_.load() ? 0.f : params.master.load(),
                tLeaves = params.leaves.load(), tOcean = params.ocean.load(), tCrowd = params.crowd.load(),
                tNight = params.night.load(), tFrogs = params.frogs.load(), tUnder = params.under.load();
    const float tSpace = params.space.load(), tWaterCut = params.waterCut.load(), tFireCut = params.fireCut.load(),
                tCryCut = params.cryCut.load(), tPlopCut = params.plopCut.load();
    int steps = params.steps.load();
    if (steps != seenSteps_) {
        seenSteps_ = steps;
        triggerStep(params.stepSurface.load(), params.stepGain.load());
    }
    int hooves = params.hooves.load();
    if (hooves != seenHooves_) {
        seenHooves_ = hooves;
        Hoof& h = hooves_[hoofNext_];
        hoofNext_ = (hoofNext_ + 1) % 4;
        h = Hoof{};
        h.t = 0;
        h.gain = params.hoofGain.load() * (0.7f + 0.4f * uni());
        h.pan = 0.32f + 0.36f * uni();  // the hooves land on both sides of the horse's body
        h.pitch = 0.9f + 0.2f * uni();
        h.dur = 0.1f + 0.04f * uni();
    }
    int strokes = params.strokes.load();
    if (strokes != seenStrokes_) {
        seenStrokes_ = strokes;
        Stroke& st = strokes_[strokeNext_];
        strokeNext_ = (strokeNext_ + 1) % 2;
        st = Stroke{};
        st.t = 0;
        st.dur = 0.42f + 0.1f * uni();
        st.gain = 0.5f + 0.3f * uni();
        st.pan = strokeNext_ == 0 ? 0.36f : 0.64f;  // left arm, then right
    }
    int flutters = params.flutters.load();
    if (flutters != seenFlutters_) {
        seenFlutters_ = flutters;
        flutter_ = Flutter{};
        flutter_.t = 0;
        flutter_.dur = 0.7f + 0.5f * uni();
        flutter_.gain = 0.45f + 0.4f * uni();
    }
    int plops = params.plops.load();
    if (plops != seenPlops_) {
        seenPlops_ = plops;
        Plop& p = plops_[plopNext_];
        plopNext_ = (plopNext_ + 1) % 2;
        p = Plop{};
        p.t = 0;
        p.gain = params.plopGain.load();
        p.pan = params.plopPan.load();
        p.f0 = 450.f + 450.f * uni();
    }
    int cries = params.cries.load();
    if (cries != seenCries_) {
        seenCries_ = cries;
        if (cryTail_ - cryHead_ < kCryQueue) {  // drop only when the queue is genuinely backed up
            cryQueue_[cryTail_ % kCryQueue] = {params.cryKind.load(), params.cryGain.load(), params.cryPan.load()};
            ++cryTail_;
        }
    }
    int chimes = params.chimes.load();
    if (chimes != seenChimes_) {
        seenChimes_ = chimes;
        chime_ = Chime{};
        chime_.t = 0;
        chime_.kind = params.chimeKind.load();
    }
    const int meleeEvents = params.meleeEvents.load();
    if (meleeEvents != seenMelee_) {
        seenMelee_ = meleeEvents;
        melee_ = MeleeVoice{};
        melee_.t = 0;
        melee_.kind = params.meleeKind.load();
    }
    int thunders = params.thunders.load();
    if (thunders != seenThunders_) {
        seenThunders_ = thunders;
        thunderT_ = 0;
        thunderGain_ = params.thunderGain.load();
    }
    const float windF0 = svfF(260, rate);
    // underwater the world loses its top end and its width, and everything slows down
    const float underK = sUnder_;

    for (int i = 0; i < frames; ++i) {
        sWind_ += (tWind - sWind_) * k;
        sRain_ += (tRain - sRain_) * k;
        sWater_ += (tWater - sWater_) * k;
        sFlow_ += (tFlow - sFlow_) * k;
        sFire_ += (tFire - sFire_) * k;
        sBirds_ += (tBirds - sBirds_) * k;
        sCrickets_ += (tCrickets - sCrickets_) * k;
        sDrone_ += (tDrone - sDrone_) * k;
        sMaster_ += (tMaster - sMaster_) * k;
        sSpace_ += (tSpace - sSpace_) * k;
        sWaterCut_ += (tWaterCut - sWaterCut_) * k;
        sFireCut_ += (tFireCut - sFireCut_) * k;
        sCryCut_ += (tCryCut - sCryCut_) * k;
        sPlopCut_ += (tPlopCut - sPlopCut_) * k;
        sLeaves_ += (tLeaves - sLeaves_) * k;
        sOcean_ += (tOcean - sOcean_) * k;
        sCrowd_ += (tCrowd - sCrowd_) * k;
        sNight_ += (tNight - sNight_) * k;
        sFrogs_ += (tFrogs - sFrogs_) * k;
        sUnder_ += (tUnder - sUnder_) * k;
        float L = 0, R = 0;

        // ---- wind: low rumble plus a whistling band that rises with the gusts
        if (sWind_ > 0.002f) {
            gustTimer_ -= dt;
            if (gustTimer_ <= 0) { gustTarget_ = uni() * uni() + 0.15f * uni(); gustTimer_ = 1.5f + 3.5f * uni(); }
            gust_ += (gustTarget_ - gust_) * dt * 0.6f;
            const float f = windF0 + svfF(260.f + 650.f * gust_, rate) - windF0;
            for (int c = 0; c < 2; ++c) {
                float n = white();
                windLp_[c] += (n - windLp_[c]) * 0.015f;
                float band = windBand_[c].process(n, f, 0.45f);
                // a second, slower band an octave up: the whistle you hear in a hard gust
                float band2 = windBand_[c].process(n, f * 2.05f, 1.6f);
                float w = (windLp_[c] * 2.0f + band * 0.22f + band2 * 0.09f * gust_) * sWind_ * (0.3f + 0.7f * gust_);
                (c ? R : L) += w * 0.55f;
            }
        }

        // ---- leaves: gusts of broad rustling, two clumps a little apart for width
        if (sLeaves_ > 0.002f) {
            for (int c = 0; c < 2; ++c) {
                leafTimer_[c] -= dt;
                if (leafTimer_[c] <= 0) {
                    leafTimer_[c] = 1.2f + 3.5f * uni() / std::fmax(sLeaves_, 0.2f);
                    leafGust_[c] = 0.5f + 0.5f * uni();
                    leafAge_[c] = 0;  // the gust starts here: age it from zero, not from a constant
                }
                leafAge_[c] += dt;
                // Age from the actual start: the random interval can exceed 4.7 s, so using a
                // fixed interval minus the remaining time produces a negative, amplified envelope.
                const float age = leafAge_[c];
                float env = std::fmin(1.f, age * 2.f) * std::exp(-std::fmax(0.f, age - 0.5f) / 1.6f);
                leafPh_[c] += dt * (5.f + 4.f * leafGust_[c]);
                float wob = 0.55f + 0.45f * std::sin(leafPh_[c] * 3.1f) * std::sin(leafPh_[c] * 1.7f + c);
                float f = svfF(1800.f + 2400.f * leafGust_[c], rate);
                float rustle = leafBand_[c].process(white(), f, 0.7f);
                float flutter = leafBand_[c].process(white(), f * 0.45f, 2.2f);
                float v = (rustle * 0.6f + flutter * 0.4f) * env * wob * sLeaves_ * 0.4f;
                (c ? R : L) += v;
            }
        }

        // ---- rain: bright hiss + single droplets ticking on leaves and ground
        if (sRain_ > 0.002f) {
            for (int c = 0; c < 2; ++c) {
                float n = white();
                rainHp_[c] = 0.92f * (rainHp_[c] + n - rainPrev_[c]);
                rainPrev_[c] = n;
                rainLp_[c] += (rainHp_[c] - rainLp_[c]) * 0.45f;
                (c ? R : L) += rainLp_[c] * sRain_ * 0.16f;
            }
            if (uni() < sRain_ * 90.f * dt) {
                for (auto& d : drops_)
                    if (d.amp < 1e-4f) {
                        d.freq = 1500.f + 4000.f * uni();
                        d.amp = (0.03f + 0.09f * uni()) * sRain_;
                        d.decay = std::exp(-dt / (0.003f + 0.01f * uni()));
                        d.pan = uni();
                        d.phase = 0;
                        break;
                    }
            }
        }
        for (auto& d : drops_) {
            if (d.amp < 1e-4f) continue;
            float s = std::sin(d.phase) * d.amp;
            d.phase += kTau * d.freq * dt;
            d.freq *= 0.99995f;
            d.amp *= d.decay;
            L += s * (1 - d.pan);
            R += s * d.pan;
        }

        // ---- water: babbling band-passed noise, its pitch and loudness wobbling like a stream
        float waterL = 0, waterR = 0;
        if (sWater_ > 0.002f) {
            for (int j = 0; j < 4; ++j) {
                babblePh_[j] += kTau * babbleF_[j] * (0.6f + 0.8f * sFlow_) * dt;
                if (babblePh_[j] > kTau) babblePh_[j] -= kTau;
            }
            float am = 0.45f + 0.3f * std::sin(babblePh_[0]) * std::sin(babblePh_[1]) + 0.25f * std::sin(babblePh_[3]);
            float fc = 420.f + 520.f * (0.5f + 0.5f * std::sin(babblePh_[2])) * (0.5f + 0.5f * sFlow_);
            float f = svfF(fc, rate);
            float n0 = white();
            waterLp_ += (n0 - waterLp_) * 0.05f;
            for (int c = 0; c < 2; ++c) {
                float b = waterBand_[c].process(white(), f * (c ? 1.07f : 1.f), 0.25f);
                float v = (b * am * 0.22f + waterLp_ * 0.35f) * sWater_ * (0.45f + 0.55f * sFlow_);
                (c ? waterR : waterL) += v;
            }
        }
        {
            // distance: far water loses its top end, so a river reads as a place, not a source
            const float wc = 1.f - std::exp(-kTau * (300.f + 6700.f * sWaterCut_) / rate);
            waterDistLp_[0] += (waterL - waterDistLp_[0]) * wc;
            waterDistLp_[1] += (waterR - waterDistLp_[1]) * wc;
            L += waterDistLp_[0];
            R += waterDistLp_[1];
        }

        // ---- ocean: a slow swell under irregular breaking waves
        if (sOcean_ > 0.002f) {
            swellPh_ += dt * (0.09f + 0.05f * sFlow_);
            swellAm_ += (0.5f + 0.5f * std::sin(swellPh_ * kTau) * std::sin(swellPh_ * kTau * 0.7f + 1.1f) - swellAm_) * dt * 1.5f;
            // the swell's own low rumble, so it works wherever the wastes' drone is not
            swellLp_ += (white() - swellLp_) * 0.006f;
            swellLp2_ += (swellLp_ - swellLp2_) * 0.006f;
            float rumble = (swellLp2_ * 3.5f + swellAm_ * 0.5f) * sOcean_ * 0.5f;
            L += rumble;
            R += rumble * 0.92f;
            waveTimer_ -= dt;
            if (waveTimer_ <= 0) {
                waveTimer_ = (2.6f + 4.f * uni()) / (0.4f + 0.6f * sOcean_);
                Wave& wv = waves_[waveNext_];
                waveNext_ = (waveNext_ + 1) % 3;
                wv = Wave{};
                wv.t = 0;
                wv.dur = 1.6f + 1.6f * uni();
                wv.gain = (0.35f + 0.5f * uni()) * sOcean_;
                wv.pan = 0.25f + 0.5f * uni();
            }
        }
        for (auto& wv : waves_) {
            if (wv.t < 0) continue;
            wv.t += dt;
            if (wv.t > wv.dur) { wv.t = -1; continue; }
            const float u = wv.t / wv.dur;
            // the wave draws up (a rising hiss), breaks (a burst of spray), then drains down the beach
            float drawUp = std::fmin(1.f, u / 0.45f);
            float burst = std::exp(-std::pow((u - 0.5f) * 3.2f, 2.f)) * 0.6f;
            float drain = std::exp(-std::fmax(0.f, u - 0.6f) * 3.5f);
            float env = (drawUp * 0.6f + burst) * drain;
            // the hiss slides down as the water runs off the shingle
            wv.f += (1400.f + 2600.f * (1.f - u) - wv.f) * dt * 3.f;
            float hiss = wv.lp.process(white(), svfF(wv.f, rate), 0.5f);
            float body = wv.lp.process(white(), svfF(320.f + 200.f * (1.f - u), rate), 0.8f);
            float s = (hiss * 0.7f + body * 0.5f) * env * wv.gain * 0.7f;
            L += s * (1.f - wv.pan);
            R += s * wv.pan;
        }

        // ---- campfire: a soft roar and random crackling pops
        float fireL = 0, fireR = 0;
        if (sFire_ > 0.002f) {
            float n = white();
            fireLp_ += (n - fireLp_) * 0.03f;
            fireL += fireLp_ * sFire_ * 0.5f;
            fireR += fireLp_ * sFire_ * 0.5f;
            if (uni() < sFire_ * 18.f * dt) {
                for (auto& p : pops_)
                    if (p.amp < 1e-3f) {
                        p.amp = (0.08f + 0.5f * uni() * uni()) * sFire_;
                        p.decay = std::exp(-dt / (0.0015f + 0.006f * uni()));
                        p.pan = 0.3f + 0.4f * uni();
                        p.lp = 0;
                        break;
                    }
            }
        }
        for (auto& p : pops_) {
            if (p.amp < 1e-3f) continue;
            p.lp += (white() - p.lp) * 0.6f;
            float s = p.lp * p.amp;
            p.amp *= p.decay;
            fireL += s * (1 - p.pan);
            fireR += s * p.pan;
        }
        {
            // distance: a far fire is a dull roar, not a bright crackle
            const float fc = 1.f - std::exp(-kTau * (300.f + 6700.f * sFireCut_) / rate);
            fireDistLp_[0] += (fireL - fireDistLp_[0]) * fc;
            fireDistLp_[1] += (fireR - fireDistLp_[1]) * fc;
            L += fireDistLp_[0];
            R += fireDistLp_[1];
        }

        // ---- birds: short songs of 2-6 swept whistles, from two birds in different places
        for (int b = 0; b < 2; ++b) {
            Chirp& c = birds_[b];
            if (c.notesLeft <= 0) {
                birdWait_[b] -= dt;
                if (birdWait_[b] <= 0) {
                    birdWait_[b] = 1.5f + 6.f * uni() / std::fmax(sBirds_, 0.15f);
                    if (sBirds_ > 0.05f) {
                        c.notesLeft = 2 + (int)(uni() * 5);
                        c.pan = uni();
                        c.amp = (0.04f + 0.05f * uni()) * sBirds_;
                        c.f0 = 2600.f + 2200.f * uni();
                        c.f1 = c.f0 + (uni() - 0.4f) * 1600.f;
                        c.dur = 0.05f + 0.1f * uni();
                        c.gap = 0.03f + 0.1f * uni();
                        c.t = 0;
                    }
                }
                continue;
            }
            c.t += dt;
            if (c.t < c.dur) {
                float u = c.t / c.dur;
                float f = c.f0 + (c.f1 - c.f0) * u + std::sin(c.t * 180.f) * 120.f;
                c.phase += kTau * f * dt;
                float s = std::sin(c.phase) * std::sin(3.14159f * u) * c.amp;
                L += s * (1 - c.pan);
                R += s * c.pan;
            } else if (c.t > c.dur + c.gap) {
                c.notesLeft--;
                c.t = 0;
                float base = (c.f0 + c.f1) * 0.5f;
                c.f0 = base * (0.85f + 0.3f * uni());
                c.f1 = c.f0 + (uni() - 0.5f) * 1400.f;
            }
        }

        // ---- crickets: a 4.3 kHz tone gated into triple pulses, two insects out of step
        if (sCrickets_ > 0.002f) {
            cricketT_ += dt;
            for (int c = 0; c < 2; ++c) {
                float t = std::fmod(cricketT_ + c * 0.23f, c ? 0.61f : 0.55f);
                cricketPh_[c] += kTau * (c ? 4650.f : 4300.f) * dt;
                if (cricketPh_[c] > kTau) cricketPh_[c] -= kTau;
                float gate = t < 0.11f ? std::fmax(0.f, std::sin(kTau * 28.f * t)) : 0.f;
                (c ? R : L) += std::sin(cricketPh_[c]) * gate * 0.045f * sCrickets_;
            }
        }

        // ---- the wastes: two low beating tones and a deep rumble
        if (sDrone_ > 0.002f) {
            dronePh_[0] += kTau * 55.f * dt;
            dronePh_[1] += kTau * 82.7f * dt;
            for (float& ph : dronePh_)
                if (ph > kTau) ph -= kTau;
            droneLp_ += (white() - droneLp_) * 0.004f;
            droneLp2_ += (droneLp_ - droneLp2_) * 0.004f;
            float s = (std::sin(dronePh_[0]) * 0.05f + std::sin(dronePh_[1]) * 0.03f + droneLp2_ * 3.5f) * sDrone_ * 0.7f;
            L += s;
            R += s;
        }

        // ---- a town: a faint wash of many voices, with the odd word or laugh coming through
        if (sCrowd_ > 0.002f) {
            crowdPh_ += dt * (0.7f + 0.5f * sCrowd_);
            murmurLp_ += (white() - murmurLp_) * 0.02f;
            for (int c = 0; c < 2; ++c) {
                // two formants, gently detuned between the ears: voices, not a machine
                float b1 = murmurBand_[c].process(murmurLp_, svfF(340.f + 40.f * c, rate), 1.4f);
                float b2 = murmurBand_[c].process(murmurLp_, svfF(900.f + 90.f * c, rate), 1.1f);
                float wob = 0.6f + 0.4f * std::sin(crowdPh_ * 2.3f + c * 1.7f);
                float v = (b1 * 1.4f + b2 * 0.7f) * wob * sCrowd_ * 0.09f;
                (c ? R : L) += v;
            }
            // one voice rises out of the wash for a moment: a syllable of filtered noise
            voiceTimer_ -= dt;
            if (voiceTimer_ <= 0) {
                voiceTimer_ = 1.5f + 4.5f * uni() / std::fmax(sCrowd_, 0.25f);
                voice_ = Voice{};
                voice_.t = 0;
                voice_.dur = 0.14f + 0.12f * uni();
                voice_.gain = (0.05f + 0.09f * uni()) * sCrowd_;
                voice_.hz = 260.f + 240.f * uni();
                voice_.q = 2.2f + 1.6f * uni();
                voice_.pan = 0.25f + 0.5f * uni();
            }
            if (voice_.t >= 0) {
                voice_.t += dt;
                if (voice_.t > voice_.dur) voice_.t = -1;
                else {
                    // the syllable's pitch slides a little, the way a spoken word does
                    float f = voice_.hz * (1.f + 0.18f * std::sin(3.14159f * voice_.t / voice_.dur));
                    float env = std::fmin(1.f, voice_.t / 0.03f) * (1.f - voice_.t / voice_.dur);
                    float s = voice_.f.process(white(), svfF(f, rate), voice_.q) * env * voice_.gain;
                    L += s * (1.f - voice_.pan);
                    R += s * voice_.pan;
                }
            }
        }

        // ---- frogs: a wet-ground chorus of short croaks, each frog its own timer and voice
        if (sFrogs_ > 0.01f) {
            for (int f = 0; f < 3; ++f) {
                if (frogT_[f] >= 0) {  // mid-croak: keep going
                    frogT_[f] += dt;
                    if (frogT_[f] > frogDur_[f]) { frogT_[f] = -1; continue; }
                    const float t = frogT_[f];
                    // a croak is a low buzzy pulse train, its throat wobbling
                    float fz = frogHz_[f] * (1.f + 0.22f * std::sin(t * kTau * 55.f));
                    frogPh_[f] += kTau * fz * dt;
                    if (frogPh_[f] > kTau) frogPh_[f] -= kTau;
                    float env = std::fmin(1.f, t / 0.012f) * (1.f - t / frogDur_[f]);
                    float s = (std::sin(frogPh_[f]) * 0.7f + white() * 0.3f) * env * frogAmp_[f];
                    L += s * (1.f - frogPan_[f]);
                    R += s * frogPan_[f];
                    continue;
                }
                frogTimer_[f] -= dt;
                if (frogTimer_[f] > 0) continue;
                frogTimer_[f] = 0.35f + 2.2f * uni() * uni() / std::fmax(sFrogs_, 0.3f);
                frogT_[f] = 0;
                frogDur_[f] = 0.1f + 0.14f * uni();
                frogAmp_[f] = (0.05f + 0.09f * uni()) * sFrogs_;
                frogHz_[f] = 180.f + 160.f * uni();
                frogPan_[f] = 0.2f + 0.6f * uni();
            }
        }

        // ---- owls: two soft hoots, the second lower, every few seconds
        if (sNight_ > 0.05f) {
            if (owlEnv_ <= 0.f) {
                owlTimer_ -= dt;
                if (owlTimer_ <= 0) {
                    owlTimer_ = 6.f + 9.f * uni();
                    owlEnv_ = 0.0001f;
                }
            }
            if (owlEnv_ > 0.f) {
                owlEnv_ += dt;
                static const float hoot[2] = {380.f, 330.f};
                const float noteDur = 0.34f, gap = 0.22f;
                float t = owlEnv_;
                if (t > 2 * noteDur + gap) {
                    owlEnv_ = 0.f;  // both hoots are done
                } else if (t < noteDur + gap) {
                    if (t < noteDur) {  // the first hoot
                        owlPh_ += kTau * hoot[0] * dt;
                        float env = std::sin(3.14159f * t / noteDur);
                        // a touch of breath: owls are never pure tones
                        float s = (std::sin(owlPh_) * 0.8f + white() * 0.12f) * env * 0.09f * sNight_;
                        L += s * 0.7f;
                        R += s * 0.85f;
                    }
                    // else: the silence between the two hoots
                } else {
                    float nt = t - noteDur - gap;  // the second hoot, lower
                    owlPh_ += kTau * hoot[1] * dt;
                    float env = std::sin(3.14159f * nt / noteDur);
                    float s = (std::sin(owlPh_) * 0.8f + white() * 0.12f) * env * 0.09f * sNight_;
                    L += s * 0.7f;
                    R += s * 0.85f;
                }
            }
        }

        // ---- bats: fast chirps of falling sweeps, high and dry, overhead
        if (sNight_ > 0.1f) {
            batTimer_ -= dt;
            if (batTimer_ <= 0 && batT_ < 0) {
                batTimer_ = 0.8f + 2.5f * uni();
                batT_ = 0;
                batF_ = 9000.f + 3000.f * uni();
            }
            if (batT_ >= 0) {
                batT_ += dt;
                const float chirp = 0.075f;
                if (batT_ > chirp) { batT_ = -1; }
                else {
                    // each chirp sweeps down fast; the phase carries across so it stays one voice
                    float f = batF_ * (1.f - 0.65f * (batT_ / chirp));
                    batPh_ += kTau * f * dt;
                    if (batPh_ > kTau) batPh_ -= kTau;
                    float env = std::sin(3.14159f * batT_ / chirp);
                    float s = std::sin(batPh_) * env * 0.05f * sNight_;
                    L += s * 0.6f;
                    R += s * 1.1f;  // they pass over one shoulder
                }
            }
        }

        // ---- underwater: a low rumble, a loss of top end and width, and bubbles rising
        if (sUnder_ > 0.002f) {
            underLp_ += (white() - underLp_) * 0.02f;
            underLp2_ += (underLp_ - underLp2_) * 0.01f;
            float s = underLp2_ * 12.f * sUnder_ * 0.5f;
            L += s;
            R += s;
            bubTimer_ -= dt;
            if (bubTimer_ <= 0) {
                bubTimer_ = 0.05f + 0.4f * uni() * uni();
                bubPh_ = 0;
            }
            bubPh_ += dt;
            if (bubPh_ < 0.12f) {
                // a bubble rises, so its resonance climbs, then it pops at the surface
                float f = 400.f + 2600.f * (bubPh_ / 0.12f);
                float env = std::sin(3.14159f * bubPh_ / 0.12f);
                float ph = bubPh_ * f * kTau;
                float b = std::sin(ph) * env * 0.1f * sUnder_;
                L += b * 0.8f;
                R += b * 1.1f;
            }
        }

        // ---- thunder: a sharp crack, then a rolling rumble over ~6 s
        if (thunderT_ >= 0) {
            thunderT_ += dt;
            float t = thunderT_;
            float n = white();
            thunderLp_ += (n - thunderLp_) * 0.02f;
            thunderLp2_ += (thunderLp_ - thunderLp2_) * 0.05f;
            rollPh_ += dt * (1.3f + 0.8f * std::sin(t * 0.7f));
            float rumbleEnv = std::fmin(1.f, t / 0.35f) * std::exp(-t / 2.2f) * (0.6f + 0.4f * std::sin(rollPh_ * kTau));
            // a near strike is two cracks close together: the leader and the return stroke
            float crack = n * std::exp(-t / 0.07f) * 0.5f;
            float crack2 = n * std::exp(-std::fmax(0.f, t - 0.11f) / 0.05f) * 0.35f;
            crack += t < 0.5f ? crack2 : 0.f;
            crack *= thunderGain_;
            float s = (thunderLp2_ * 14.f * rumbleEnv + crack) * thunderGain_;
            // the crack is a point in space, so it keeps its width; the roll spreads
            L += s;
            R += s * 0.9f;
            if (t > 7.f) thunderT_ = -1;
        }

        // ---- fish plops
        for (auto& p : plops_) {
            if (p.t < 0) continue;
            float t = p.t;
            p.t += dt;
            if (t > 0.35f) { p.t = -1; continue; }
            float f = p.f0 * (0.45f + 0.55f * std::exp(-t / 0.03f));  // the bubble's pitch drops fast
            p.phase += kTau * f * dt;
            float bloop = std::sin(p.phase) * std::fmin(1.f, t / 0.003f) * std::exp(-t / 0.045f);
            float splash = p.f.process(white(), svfF(2200.f, rate), 1.2f) * std::exp(-t / 0.07f) * 0.5f;
            float s = (bloop * 0.45f + splash) * p.gain;
            const float pc = 1.f - std::exp(-kTau * (400.f + 6000.f * sPlopCut_) / rate);
            p.cutLp += (s - p.cutLp) * pc;
            s = p.cutLp;
            L += s * (1.f - p.pan) * 2.f;
            R += s * p.pan * 2.f;
        }

        // ---- creature calls
        if (cry_.t < 0 && cryHead_ < cryTail_) {
            const CryEvent& e = cryQueue_[cryHead_ % kCryQueue];
            ++cryHead_;
            if (cryHead_ == cryTail_) cryHead_ = cryTail_ = 0;  // empty: start over
            cry_ = Cry{};
            cry_.t = 0;
            cry_.kind = e.kind;
            cry_.gain = e.gain;
            cry_.pan = e.pan;
            cry_.notes = cry_.kind == 1 ? 2 + (uni() < 0.5f ? 1 : 0) : 1;
        }
        if (cry_.t >= 0) {
            float t = cry_.t;
            cry_.t += dt;
            float s = 0;
            if (cry_.kind == 0) {  // hawk: "kee-eeeer", 1 s falling scream with a fast vibrato
                const float dur = 1.1f;
                if (t > dur) cry_.t = -1;
                float f = 2900.f - 900.f * (t / dur) + 90.f * std::sin(t * kTau * 28.f);
                cry_.phase += kTau * f * dt;
                float tone = std::sin(cry_.phase) + 0.35f * std::sin(cry_.phase * 2.f);
                float env = std::fmin(1.f, t / 0.06f) * (1.f - std::fmin(1.f, std::fmax(0.f, (t - 0.55f) / 0.55f)));
                s = cry_.f.process(tone + white() * 0.25f, svfF(f, rate), 0.9f) * env * 0.35f;
            } else if (cry_.kind == 1) {  // crow: rough, nasal caws 0.3 s apart
                float k = std::fmod(t, 0.34f);
                int note = (int)(t / 0.34f);
                if (note >= cry_.notes) cry_.t = -1;
                float f = 520.f - 120.f * (k / 0.22f);
                cry_.phase += kTau * f * dt;
                float saw = std::fmod(cry_.phase / kTau, 1.f) * 2.f - 1.f;
                float env = k < 0.22f ? std::fmin(1.f, k / 0.02f) * (1.f - k / 0.22f) : 0.f;
                s = cry_.f.process(saw + white() * 0.6f, svfF(1400.f, rate), 0.6f) * env * 0.5f;
            } else if (cry_.kind == 2) {  // wolf: low guttural snarl/growl with rough subharmonic rumble
                const float dur = 0.85f;
                if (t > dur) cry_.t = -1;
                float f = 105.f - 22.f * (t / dur) + 18.f * std::sin(t * kTau * 24.f);
                cry_.phase += kTau * f * dt;
                float saw = std::fmod(cry_.phase / kTau, 1.f) * 2.f - 1.f;
                float sub = std::sin(cry_.phase * 0.5f);
                float env = std::fmin(1.f, t / 0.05f) * (1.f - std::fmin(1.f, std::fmax(0.f, (t - 0.5f) / 0.35f)));
                s = cry_.f.process(saw * 0.7f + sub * 0.5f + white() * 0.55f, svfF(380.f, rate), 0.75f) * env * 0.65f;
            } else if (cry_.kind == 3) {  // boar: short low nasal grunt
                const float dur = 0.42f;
                if (t > dur) cry_.t = -1;
                float f = 140.f - 45.f * (t / dur) + 12.f * std::sin(t * kTau * 32.f);
                cry_.phase += kTau * f * dt;
                float saw = std::fmod(cry_.phase / kTau, 1.f) * 2.f - 1.f;
                float env = std::fmin(1.f, t / 0.03f) * std::exp(-t / 0.16f);
                s = cry_.f.process(saw * 0.8f + white() * 0.5f, svfF(480.f, rate), 0.8f) * env * 0.6f;
            } else if (cry_.kind == 4) {  // deer: a high trembling bleat, rising then falling away
                const float dur = 0.7f;
                if (t > dur) cry_.t = -1;
                float f = 700.f + 300.f * std::sin(3.14159f * t / dur) - 80.f * std::sin(t * kTau * 22.f);
                cry_.phase += kTau * f * dt;
                float tone = std::sin(cry_.phase) + 0.4f * std::sin(cry_.phase * 2.f);
                float env = std::fmin(1.f, t / 0.05f) * (1.f - std::fmin(1.f, std::fmax(0.f, (t - 0.4f) / 0.3f)));
                s = cry_.f.process(tone + white() * 0.2f, svfF(1500.f, rate), 1.1f) * env * 0.3f;
            } else if (cry_.kind == 5) {  // rabbit: a thin squeal, all air and edge
                const float dur = 0.3f;
                if (t > dur) cry_.t = -1;
                float f = 2200.f - 700.f * (t / dur) + 200.f * std::sin(t * kTau * 40.f);
                cry_.phase += kTau * f * dt;
                float tone = std::sin(cry_.phase) * 0.6f + std::fmod(cry_.phase / kTau, 1.f) * 0.4f;
                float env = std::fmin(1.f, t / 0.02f) * (1.f - t / dur);
                s = cry_.f.process(tone + white() * 0.5f, svfF(f, rate), 0.7f) * env * 0.35f;
            } else if (cry_.kind == 6) {  // horse: a whinny, a tone wobbling fast up then down
                const float dur = 1.2f;
                if (t > dur) cry_.t = -1;
                float sweep = std::sin(3.14159f * std::pow(t / dur, 0.7f));
                float f = 480.f + 520.f * sweep - 200.f * std::pow(t / dur, 2.f);
                cry_.phase += kTau * f * dt;
                float tone = std::sin(cry_.phase) + 0.3f * std::sin(cry_.phase * 2.f);
                // the whinny's rasp: amplitude modulated by the same fast wobble
                float rasp = 0.6f + 0.4f * std::sin(t * kTau * 34.f);
                float env = std::fmin(1.f, t / 0.08f) * (1.f - std::fmin(1.f, std::fmax(0.f, (t - 0.7f) / 0.5f)));
                s = cry_.f.process(tone * rasp + white() * 0.25f, svfF(1200.f, rate), 0.9f) * env * 0.4f;
            } else if (cry_.kind == 7) {  // owl: a two-note hoot, the second lower
                const float noteDur = 0.3f, gap = 0.2f;
                if (t > noteDur * 2 + gap) cry_.t = -1;
                float nt = t < noteDur ? t : (t < noteDur + gap ? -1.f : t - noteDur - gap);
                if (nt < 0) {
                    s = 0.f;  // the silence between the hoots
                } else {
                    float f = nt < 0 ? 0.f : (t < noteDur ? 400.f : 330.f);
                    cry_.phase += kTau * f * dt;
                    float env = std::sin(3.14159f * nt / noteDur);
                    s = cry_.f.process(std::sin(cry_.phase) + white() * 0.15f, svfF(700.f, rate), 1.4f) * env * 0.4f;
                }
            } else if (cry_.kind == 8) {  // frog: a low buzzy croak, its throat wobbling
                const float dur = 0.22f;
                if (t > dur) cry_.t = -1;
                float f = 240.f * (1.f + 0.22f * std::sin(t * kTau * 55.f));
                cry_.phase += kTau * f * dt;
                float buzz = std::sin(cry_.phase) * 0.7f + white() * 0.3f;
                float env = std::fmin(1.f, t / 0.015f) * (1.f - t / dur);
                s = cry_.f.process(buzz, svfF(500.f, rate), 1.2f) * env * 0.6f;
            } else if (cry_.kind == 9) {  // bat: a short dry chirp sweeping down
                const float dur = 0.07f;
                if (t > dur) cry_.t = -1;
                float f = 9500.f * (1.f - 0.6f * (t / dur));
                cry_.phase += kTau * f * dt;
                float env = std::sin(3.14159f * t / dur);
                s = cry_.f.process(std::sin(cry_.phase), svfF(f, rate), 1.6f) * env * 0.5f;
            } else if (cry_.kind == 10) {  // wolf howl: a long wavering cry that rises and settles
                const float dur = 2.6f;
                if (t > dur) cry_.t = -1;
                float u = t / dur;
                float f = 300.f + 260.f * std::sin(3.14159f * u) - 60.f * u;
                cry_.phase += kTau * f * dt;
                // the waver: a slow vibrato that widens through the howl
                float vib = 1.f + 0.006f * std::sin(t * kTau * 5.5f);
                float tone = std::sin(cry_.phase * vib) + 0.25f * std::sin(cry_.phase * 2.f * vib);
                float env = std::fmin(1.f, t / 0.35f) * (1.f - std::fmin(1.f, std::fmax(0.f, (u - 0.65f) / 0.35f)));
                s = cry_.f.process(tone + white() * 0.1f, svfF(800.f, rate), 1.3f) * env * 0.55f;
            }
            cry_.lp += (s - cry_.lp) * 0.35f;  // distance takes the edge off
            s = cry_.lp * cry_.gain;
            const float cc = 1.f - std::exp(-kTau * (300.f + 6000.f * sCryCut_) / rate);
            cry_.cutLp += (s - cry_.cutLp) * cc;
            s = cry_.cutLp;
            L += s * (1.f - cry_.pan) * 2.f;
            R += s * cry_.pan * 2.f;
        }

        // ---- chimes
        if (chime_.t >= 0) {
            const float t = chime_.t;
            chime_.t += dt;
            float s = 0;
            if (chime_.kind == 0) {
                // E5, G#5, B5 a beat apart, each a struck bell: fundamental plus two inharmonic partials
                static const float notes[3] = {659.3f, 830.6f, 987.8f};
                static const float parts[3] = {1.f, 2.76f, 5.4f}, amps[3] = {1.f, 0.35f, 0.12f}, decays[3] = {1.1f, 0.45f, 0.18f};
                for (int n = 0; n < 3; ++n) {
                    float tn = t - n * 0.13f;
                    if (tn < 0) continue;
                    for (int k = 0; k < 3; ++k) {
                        float& ph = chime_.ph[n * 3 + k];
                        ph += kTau * notes[n] * parts[k] * dt;
                        s += std::sin(ph) * amps[k] * std::exp(-tn / decays[k]) * std::fmin(1.f, tn / 0.004f);
                    }
                }
                s *= 0.16f;
                if (t > 3.f) chime_.t = -1;
            } else {
                // a soft A minor swell with a breath of wind sweeping up through it
                static const float chord[4] = {220.f, 261.6f, 329.6f, 440.f};
                float env = std::fmin(1.f, t / 0.35f) * std::exp(-std::fmax(0.f, t - 0.35f) / 0.9f);
                for (int k = 0; k < 4; ++k) {
                    chime_.ph[k] += kTau * chord[k] * (1.f + 0.002f * std::sin(t * 5.f + k)) * dt;
                    s += std::sin(chime_.ph[k]) * (k == 3 ? 0.4f : 1.f);
                }
                float sweep = chime_.f.process(white(), svfF(400.f + 2400.f * std::fmin(1.f, t / 1.2f), rate), 0.5f);
                s = (s * 0.1f + sweep * 0.5f) * env;
                if (t > 4.f) chime_.t = -1;
            }
            // the waygate chord is wide and far away; the ember bells sit close
            if (chime_.kind == 0) {
                L += s * 0.9f;
                R += s * 1.1f;
            } else {
                L += s;
                R += s;
            }
        }

        // Short, inharmonic metal ring or a low, dry body impact. No asset or callback allocation.
        if (melee_.t >= 0) {
            const float t = melee_.t;
            const bool metal = melee_.kind == 2 || melee_.kind == 3 || melee_.kind == 4 || melee_.kind == 6 || melee_.kind == 7;
            const bool perfect = melee_.kind == 3;
            const float hz = metal ? (perfect ? 1240.f : 730.f) : (melee_.kind == 5 ? 88.f : 132.f);
            melee_.phase += kTau * hz * dt;
            const float crack = melee_.filter.process(white(), svfF(metal ? 3700.f : 850.f, rate), .7f);
            const float wave = std::sin(melee_.phase) + (metal ? .47f * std::sin(melee_.phase * 2.71f) : 0.f);
            const float hit = .26f * crack * std::exp(-t * 53.f) + .19f * wave * std::exp(-t * (metal ? 13.f : 33.f));
            L += hit;
            R += hit;
            melee_.t = t < .36f ? t + dt : -1.f;
        }

        // ---- the horse's hooves: a hard knock with a short ring, four beats with a stutter
        for (auto& h : hooves_) {
            if (h.t < 0) continue;
            h.t += dt;
            if (h.t > h.dur) { h.t = -1; continue; }
            const float u = h.t / h.dur;
            float env = std::fmin(1.f, u / 0.008f) * std::exp(-u * 5.f);
            // the knock: a decaying resonant tone plus a click of contact
            h.phase += kTau * (210.f + 60.f * std::sin(u * 9.f)) * h.pitch * dt;
            float knock = std::sin(h.phase) * 0.5f + std::sin(h.phase * 2.7f) * 0.2f;
            h.lp += (white() - h.lp) * 0.5f;
            float s = (knock * 0.8f + h.lp * 0.5f) * env * h.gain * 0.5f;
            L += s * (1.f - h.pan) * 1.6f;
            R += s * h.pan * 1.6f;
        }

        // ---- swimming: one stroke per arm over, water pushed past the ear
        for (auto& st : strokes_) {
            if (st.t < 0) continue;
            st.t += dt;
            if (st.t > st.dur) { st.t = -1; continue; }
            const float u = st.t / st.dur;
            // the stroke: a broad swell, catching at the start and trailing off at the end
            float env = std::pow(std::sin(3.14159f * u), 1.4f);
            st.phase += dt * (1.6f + 1.2f * (1.f - u));
            float f = svfF(500.f + 1400.f * std::fmax(0.f, 1.f - u * 1.6f), rate);
            // a little bubbling on the trailing edge
            float bub = st.f.process(white(), svfF(2200.f, rate), 2.5f) * std::exp(-std::fabs(u - 0.3f) * 6.f);
            float s = (st.f.process(white(), f, 0.9f) * 0.6f + bub * 0.4f) * env * st.gain * 0.55f;
            L += s * (1.f - st.pan) * 1.4f;
            R += s * st.pan * 1.4f;
        }

        // ---- a gust catching your wings: a broad noise whoosh that swells and falls away
        if (flutter_.t >= 0) {
            flutter_.t += dt;
            if (flutter_.t > flutter_.dur) flutter_.t = -1;
            else {
                const float u = flutter_.t / flutter_.dur;
                // the gust arrives, peaks and passes; the wobble inside it is the wing's flex
                float env = std::pow(std::sin(3.14159f * u), 1.2f);
                float wob = 0.6f + 0.4f * std::sin(u * kTau * 11.f) * std::sin(u * kTau * 3.3f);
                float f = svfF(700.f + 1800.f * env, rate);
                float s = flutter_.f.process(white(), f, 0.8f) * env * wob * flutter_.gain * 0.6f;
                // the wings are above and behind, so the whoosh leans wide
                L += s * 0.75f;
                R += s * 1.15f;
            }
        }

        // ---- footsteps
        for (auto& st : steps_) {
            if (st.t < 0) continue;
            const float t = st.t;
            st.t += dt;
            if (st.t > st.dur) { st.t = -1; continue; }
            const StepVoice& v = kStepVoices[st.surface];
            // heel then toe, each with a soft 6 ms attack (no click) and a short decay, faded out at the end
            auto hit = [](float t) { return t < 0 ? 0.f : std::fmin(1.f, t / 0.006f) * std::exp(-t / 0.045f); };
            float env = (hit(t) + v.toe * hit(t - st.gap)) * (1.f - fade(st.dur * 0.7f, st.dur, t));
            float n = white();
            // body: twice low-passed noise, a muffled thump
            float bk = 1.f - std::exp(-kTau * v.bodyHz * st.pitch / rate);
            st.body += (n - st.body) * bk;
            st.body2 += (st.body - st.body2) * bk;
            float s = st.body2 * 6.f * v.body;
            // ring: a board or a flagstone answers back with a short resonant tone
            if (v.ring > 0.f) {
                st.phase += kTau * v.bodyHz * 2.4f * st.pitch * dt;
                s += std::sin(st.phase) * v.ring * 0.5f * std::exp(-t / 0.05f);
            }
            // texture: band-passed noise, gated into tiny random grains for the crunchy surfaces
            float texIn = n;
            if (v.grains > 0) {
                if (uni() < v.grains * dt) st.grain = 0.3f + 0.7f * uni();
                st.grain *= std::exp(-dt / v.grainDecay);
                texIn = n * st.grain;
            }
            float fc = v.texHz * st.pitch;
            if ((Surface)st.surface == Surface::Water) fc *= 0.6f + 0.8f * std::fmin(1.f, t / 0.2f);  // slosh sweeps up
            float tex = st.f.process(texIn, svfF(fc, rate), v.texQ);
            st.tex += (tex - st.tex) * 0.5f;  // knock the fizz off the top
            s += st.tex * v.tex * (v.grains > 0 ? 2.8f : 1.3f);
            s *= env * st.gain;
            // gear: belt, buckles and cloth answer the step a little after the foot lands
            float gear = st.f.process(white(), svfF(3200.f, rate), 1.1f) *
                         std::fmax(0.f, std::sin(3.14159f * std::fmin(1.f, (t - st.gap) / 0.09f))) * st.gain * 0.1f;
            s += gear;
            L += s * (1.f - st.pan) * 2.f;
            R += s * st.pan * 2.f;
        }

        // space: one short stereo reverb send, so the world sounds like a place and not a studio.
        // Underwater there is no reverb, only a long slow smear, so the send fades out.
        const float send = (L + R) * 0.5f * sSpace_ * (1.f - underK);
        L += reverbSample(send, 0);
        R += reverbSample(send, 1);

        // master: a gentle low-pass takes the digital fizz off the noise sources, and underwater it
        // closes right down; then a soft clip that only bites on the loudest moments
        const float lpK = 1.f - std::exp(-kTau * (7000.f - 6300.f * underK) / rate);
        masterLp_[0] += (L - masterLp_[0]) * lpK;
        masterLp_[1] += (R - masterLp_[1]) * lpK;
        // underwater you are inside the sound: the ears' own body narrows the image
        float mid = (masterLp_[0] + masterLp_[1]) * 0.5f;
        L = lerpf(masterLp_[0], mid, underK * 0.7f);
        R = lerpf(masterLp_[1], mid, underK * 0.7f);
        L *= sMaster_;
        R *= sMaster_;
        out[i * 2] = L / (1.f + std::fabs(L));
        out[i * 2 + 1] = R / (1.f + std::fabs(R));
    }
}

// Four damped combs into two allpasses per channel; the right channel's delays are 23 samples longer
// so the wet return is wide instead of mono. Feedback 0.76 gives roughly a 0.6 s tail.
float Audio::reverbSample(float in, int ch) {
    static constexpr int kCombLen[4] = {1116, 1188, 1277, 1356};
    static constexpr int kApLen[2] = {225, 556};
    float out = 0;
    for (int c = 0; c < 4; ++c) {
        const int n = kCombLen[c] + ch * 23;
        int& i = combIdx_[ch][c];
        const float y = comb_[ch][c][i];
        combStore_[ch][c] = y * 0.75f + combStore_[ch][c] * 0.25f;  // damping
        comb_[ch][c][i] = in + combStore_[ch][c] * 0.76f;
        if (++i >= n) i = 0;
        out += y;
    }
    out *= 0.25f;
    for (int a = 0; a < 2; ++a) {
        const int n = kApLen[a] + ch * 23;
        int& i = apIdx_[ch][a];
        const float buf = ap_[ch][a][i];
        const float y = -out + buf;
        ap_[ch][a][i] = out + buf * 0.5f;
        if (++i >= n) i = 0;
        out = y;
    }
    return out * 0.5f;
}

}  // namespace ash
