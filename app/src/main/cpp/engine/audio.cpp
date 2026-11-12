#include "audio.h"

#include <cmath>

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
    // the stream can't be reopened from this thread: flag it for Audio::poll()
    if (err == AAUDIO_ERROR_DISCONNECTED) static_cast<Audio*>(user)->markDisconnected();
}
#endif
}  // namespace

// ---------------------------------------------------------------- stream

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
// Per surface: body low-pass (Hz) and level, texture band centre (Hz), damping and level, grain rate
// (per second; 0 = smooth noise), grain decay (s), length (s), toe level relative to the heel.
float fade(float a, float b, float x) { x = std::fmin(1.f, std::fmax(0.f, (x - a) / (b - a))); return x * x * (3 - 2 * x); }

struct StepVoice { float bodyHz, body, texHz, texQ, tex, grains, grainDecay, dur, toe; };
const StepVoice kStepVoices[] = {
    {140, 0.55f, 1700, 1.4f, 0.20f, 700, 0.0025f, 0.24f, 0.7f},   // grass: soft thud, leafy rustle
    {170, 0.75f, 2300, 1.2f, 0.12f, 350, 0.0015f, 0.20f, 0.6f},   // dirt: firmer thud, a little grit
    {120, 0.40f, 1400, 1.8f, 0.16f, 0, 0, 0.30f, 0.8f},           // sand: muffled, a slow soft shush
    {150, 0.45f, 1900, 1.0f, 0.26f, 1300, 0.0018f, 0.30f, 0.9f},  // snow: packed crunch
    {220, 0.60f, 2800, 0.9f, 0.10f, 120, 0.0010f, 0.14f, 0.5f},   // rock: short knock, tiny scuff
    {260, 0.35f, 900, 1.2f, 0.30f, 0, 0, 0.36f, 0.6f},            // water: a slosh
    {110, 0.45f, 1100, 1.8f, 0.14f, 200, 0.0030f, 0.28f, 0.8f},   // ash: dull and powdery
};
}  // namespace

void Audio::triggerStep(int surface, float gain) {
    Step& s = steps_[stepNext_];
    stepNext_ = (stepNext_ + 1) % 3;
    const int foot = stepFoot_ ^= 1;
    s = Step{};
    s.t = 0;
    s.surface = surface < 0 || surface > 6 ? 0 : surface;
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
                tMaster = paused_.load() ? 0.f : params.master.load();
    const float tSpace = params.space.load(), tWaterCut = params.waterCut.load(), tFireCut = params.fireCut.load(),
                tCryCut = params.cryCut.load(), tPlopCut = params.plopCut.load();
    int steps = params.steps.load();
    if (steps != seenSteps_) {
        seenSteps_ = steps;
        triggerStep(params.stepSurface.load(), params.stepGain.load());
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
        cry_ = Cry{};
        cry_.t = 0;
        cry_.kind = params.cryKind.load();
        cry_.gain = params.cryGain.load();
        cry_.pan = params.cryPan.load();
        cry_.notes = cry_.kind == 1 ? 2 + (uni() < 0.5f ? 1 : 0) : 1;
    }
    int chimes = params.chimes.load();
    if (chimes != seenChimes_) {
        seenChimes_ = chimes;
        chime_ = Chime{};
        chime_.t = 0;
        chime_.kind = params.chimeKind.load();
    }
    int thunders = params.thunders.load();
    if (thunders != seenThunders_) {
        seenThunders_ = thunders;
        thunderT_ = 0;
        thunderGain_ = params.thunderGain.load();
    }
    const float windF0 = svfF(260, rate);
    const float lpK = 1.f - std::exp(-kTau * 7000.f / rate);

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
                float w = (windLp_[c] * 2.0f + band * 0.22f) * sWind_ * (0.3f + 0.7f * gust_);
                (c ? R : L) += w * 0.55f;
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

        // ---- thunder: a sharp crack, then a rolling rumble over ~6 s
        if (thunderT_ >= 0) {
            thunderT_ += dt;
            float t = thunderT_;
            float n = white();
            thunderLp_ += (n - thunderLp_) * 0.02f;
            thunderLp2_ += (thunderLp_ - thunderLp2_) * 0.05f;
            rollPh_ += dt * (1.3f + 0.8f * std::sin(t * 0.7f));
            float rumbleEnv = std::fmin(1.f, t / 0.35f) * std::exp(-t / 2.2f) * (0.6f + 0.4f * std::sin(rollPh_ * kTau));
            float crack = t < 0.4f ? n * std::exp(-t / 0.07f) * 0.5f * thunderGain_ : 0.f;
            float s = (thunderLp2_ * 14.f * rumbleEnv + crack) * thunderGain_;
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

        // ---- distant bird cries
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
            } else {  // boar: short low nasal grunt
                const float dur = 0.42f;
                if (t > dur) cry_.t = -1;
                float f = 140.f - 45.f * (t / dur) + 12.f * std::sin(t * kTau * 32.f);
                cry_.phase += kTau * f * dt;
                float saw = std::fmod(cry_.phase / kTau, 1.f) * 2.f - 1.f;
                float env = std::fmin(1.f, t / 0.03f) * std::exp(-t / 0.16f);
                s = cry_.f.process(saw * 0.8f + white() * 0.5f, svfF(480.f, rate), 0.8f) * env * 0.6f;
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
            L += s;
            R += s;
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
            L += s * (1.f - st.pan) * 2.f;
            R += s * st.pan * 2.f;
        }

        // space: one short stereo reverb send, so the world sounds like a place and not a studio
        const float send = (L + R) * 0.5f * sSpace_;
        L += reverbSample(send, 0);
        R += reverbSample(send, 1);

        // master: a gentle low-pass (~7 kHz) takes the digital fizz off the noise sources, then a soft clip
        masterLp_[0] += (L - masterLp_[0]) * lpK;
        masterLp_[1] += (R - masterLp_[1]) * lpK;
        L = masterLp_[0] * sMaster_;
        R = masterLp_[1] * sMaster_;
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
