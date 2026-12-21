#include "aurora.h"

#include <cmath>

#include "math.h"

namespace ash {

namespace {
constexpr int kRibbons = 3;
constexpr int kAcross = 26;   // segments across each ribbon
constexpr int kRows = 4;      // vertex rows bottom..top
constexpr float kDeg = PI / 180.f;
// All phase frequencies are multiples of 0.01 so wrapping at 2*PI*100 stays seamless.
constexpr float kPhaseWrap = PI * 200.f;

// Azimuth in degrees from world north (-Z), half-width, bottom/top elevation, and shape params.
struct Sheet {
    float azOffset, halfWidth, elBottom, elTop;
    float seed, waveAmp, foldAmp, phase;
};
constexpr Sheet kSheets[kRibbons] = {
    {  0.f, 74.f,  8.f, 43.f, 0.00f, 2.4f, 3.0f, 0.0f},  // main bright curtain
    {-14.f, 62.f,  9.f, 35.f, 0.37f, 3.0f, 3.8f, 2.1f},  // dimmer overlapping fold
    { 17.f, 52.f, 10.f, 47.f, 0.73f, 2.0f, 2.6f, 4.4f},
};
}  // namespace

void Aurora::update(float dt, float night, float coldLat, float clearSky, float storm, float camX, float camZ) {
    (void)camX;
    (void)camZ;
    phase_ += dt;
    if (phase_ > kPhaseWrap || phase_ < -kPhaseWrap)
        phase_ = std::fmod(phase_, kPhaseWrap);

    // clearSky: 1 clear, 0 overcast.
    const float clearCloud = 1.f - clampf(clearSky, 0.f, 1.f);
    strength_ = clampf(night * coldLat * (0.35f + 0.65f * storm) * (1.f - 0.8f * clearCloud), 0.f, 1.f);
    vertices_.clear();
    if (strength_ <= 0.001f) return;

    vertices_.reserve((size_t)kRibbons * kAcross * (kRows - 1) * 6);
    const float t = phase_;
    for (const Sheet& sh : kSheets) {
        AuroraVertex grid[kRows][kAcross + 1];
        for (int i = 0; i <= kAcross; ++i) {
            const float u = (float)i / (float)kAcross;
            const float azBase = sh.azOffset + (u * 2.f - 1.f) * sh.halfWidth;
            // Gently waving/folded centre line.
            const float wave = std::sin(u * 5.2f + t * 0.17f + sh.phase) * sh.waveAmp +
                               std::sin(u * 11.0f - t * 0.11f + sh.phase * 1.7f) * (sh.waveAmp * 0.35f);
            const float fold = std::sin(u * 8.5f + t * 0.13f + sh.phase * 2.3f) * sh.foldAmp;
            const float bottomAz = (azBase + wave * 0.35f) * kDeg;
            const float topAz = (azBase + wave + fold) * kDeg;
            const float bottomEl = (sh.elBottom + wave * 0.5f) * kDeg;
            const float topWave = std::sin(u * 6.4f - t * 0.09f + sh.phase * 1.3f);
            const float topEl = (sh.elTop + topWave * 3.2f + wave * 0.5f) * kDeg;
            for (int r = 0; r < kRows; ++r) {
                const float v = (float)r / (float)(kRows - 1);
                const float el = lerpf(bottomEl, topEl, v);
                float az = lerpf(bottomAz, topAz, v);
                az += std::sin(u * 15.0f + v * 2.0f + t * 0.12f + sh.phase) * 0.6f * kDeg * v;
                const float ca = std::cos(az), sa = std::sin(az);
                const float ce = std::cos(el), se = std::sin(el);
                // World north is -Z; positive azimuth turns toward +X.
                grid[r][i] = {sa * ce, se, -ca * ce, u, v, sh.seed};
            }
        }
        for (int r = 0; r < kRows - 1; ++r) {
            for (int i = 0; i < kAcross; ++i) {
                vertices_.push_back(grid[r][i]);
                vertices_.push_back(grid[r + 1][i]);
                vertices_.push_back(grid[r][i + 1]);
                vertices_.push_back(grid[r][i + 1]);
                vertices_.push_back(grid[r + 1][i]);
                vertices_.push_back(grid[r + 1][i + 1]);
            }
        }
    }
}

}  // namespace ash
