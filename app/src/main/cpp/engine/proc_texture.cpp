#include "proc_texture.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ash {
namespace {

// Per-octave lattice hash: small ints only, so the tile wraps exactly.
uint32_t hashCell(int x, int y, uint32_t salt) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + salt * 2654435761u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (h ^ (h >> 16)) & 0xFFFFu;
}

// Value noise over a cell grid wrapping at `period` cells: f(0) == f(period)
// by construction, so the tile is seamless at any mip.
float tileNoise(float u, float v, int period, uint32_t salt) {
    const int ix = (int)std::floor(u), iy = (int)std::floor(v);
    const float fx = u - ix, fy = v - iy;
    const float sx = fx * fx * (3.f - 2.f * fx), sy = fy * fy * (3.f - 2.f * fy);
    auto at = [&](int dx, int dy) {
        int x = (ix + dx) % period; if (x < 0) x += period;
        int y = (iy + dy) % period; if (y < 0) y += period;
        return hashCell(x, y, salt) * (1.f / 65535.f);
    };
    const float a = at(0, 0), b = at(1, 0), c = at(0, 1), d = at(1, 1);
    return a + (b - a) * sx + (c - a) * sy + (a - b - c + d) * sx * sy;
}

float tileFbm(float u, float v, uint32_t salt) {  // u, v in tile units 0..1
    float sum = 0, norm = 0;
    for (int p = 4, oct = 0; p <= 64; p *= 2, ++oct) {
        const float amp = 1.f / (float)(1 << oct);
        sum += amp * tileNoise(u * p, v * p, p, salt + (uint32_t)oct * 7919u);
        norm += amp;
    }
    return norm > 0 ? sum / norm : 0.5f;
}

// One level of wrapped 2x2 box downsampling.
std::vector<uint8_t> downsample(const std::vector<uint8_t>& src, int side) {
    const int half = std::max(1, side / 2), ch = 4;
    std::vector<uint8_t> dst((size_t)half * half * ch);
    for (int y = 0; y < half; ++y)
        for (int x = 0; x < half; ++x)
            for (int c = 0; c < ch; ++c) {
                int s = 0;
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx) {
                        const int px = (2 * x + dx) % side, py = (2 * y + dy) % side;
                        s += src[((size_t)py * side + px) * ch + c];
                    }
                dst[((size_t)y * half + x) * ch + c] = (uint8_t)((s + 2) / 4);
            }
    return dst;
}

struct ProcData {
    std::vector<std::vector<uint8_t>> albedo, normal;  // per mip level
    std::vector<float> height;  // level-0 height detail (~0.5 mean), kept for the CPU heightfield
};

ProcData generateProcData() {
    const int S = kProcSize;
    std::vector<float> hgt((size_t)S * S), rgh((size_t)S * S);
    float lo = 1e9f, hi = -1e9f;
    for (int y = 0; y < S; ++y)
        for (int x = 0; x < S; ++x) {
            const float u = (float)x / S, v = (float)y / S;
            const size_t i = (size_t)y * S + x;
            hgt[i] = tileFbm(u, v, 1);
            rgh[i] = tileFbm(u + 0.371f, v + 0.617f, 2);  // different field, still wrapped
            lo = std::min(lo, hgt[i]);
            hi = std::max(hi, hgt[i]);
        }
    const float inv = hi > lo ? 1.f / (hi - lo) : 0.f;
    auto norm = [&](size_t i) { return (hgt[i] - lo) * inv; };
    ProcData d;
    std::vector<uint8_t> alb((size_t)S * S * 4), nrm((size_t)S * S * 4);
    const float strength = 1.6f;
    for (int y = 0; y < S; ++y)
        for (int x = 0; x < S; ++x) {
            const size_t i = (size_t)y * S + x;
            const float h = norm(i);
            auto hw = [&](int dx, int dy) {
                const int px = ((x + dx) % S + S) % S, py = ((y + dy) % S + S) % S;
                return norm((size_t)py * S + px);
            };
            const float dx = ((hw(1, -1) + 2.f * hw(1, 0) + hw(1, 1)) - (hw(-1, -1) + 2.f * hw(-1, 0) + hw(-1, 1))) * 0.25f;
            const float dy = ((hw(-1, 1) + 2.f * hw(0, 1) + hw(1, 1)) - (hw(-1, -1) + 2.f * hw(0, -1) + hw(1, -1))) * 0.25f;
            const float invLen = 1.f / std::sqrt(dx * dx * strength * strength + dy * dy * strength * strength + 1.f);
            const float detail = 0.5f + (h - 0.5f) * 0.85f;
            d.height.push_back(detail);
            const uint8_t db = (uint8_t)std::lround(std::clamp(detail, 0.f, 1.f) * 255.f);
            uint8_t* a = &alb[i * 4];
            a[0] = a[1] = a[2] = db;
            a[3] = (uint8_t)(205 + std::lround(std::clamp(rgh[i], 0.f, 1.f) * 45.f));  // 205..250: stays matte
            uint8_t* n = &nrm[i * 4];
            n[0] = (uint8_t)std::lround((-dx * strength * invLen * 0.5f + 0.5f) * 255.f);
            n[1] = (uint8_t)std::lround((-dy * strength * invLen * 0.5f + 0.5f) * 255.f);
            n[2] = (uint8_t)std::lround((invLen * 0.5f + 0.5f) * 255.f);
            n[3] = 255;
        }
    d.albedo.push_back(std::move(alb));
    d.normal.push_back(std::move(nrm));
    for (int side = S; side > 1; side /= 2) {
        d.albedo.push_back(downsample(d.albedo.back(), side));
        d.normal.push_back(downsample(d.normal.back(), side));
    }
    return d;
}

bool uploadArray(GLuint& tex, const std::vector<std::vector<uint8_t>>& levels, GLenum format) {
    for (int bail = 0; bail < 64 && glGetError() != GL_NO_ERROR; ++bail) {}  // drain stale errors, bounded
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D_ARRAY, tex);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, (GLsizei)levels.size(), format, kProcSize, kProcSize, 1);
    if (glGetError() != GL_NO_ERROR) return false;
    for (size_t m = 0; m < levels.size(); ++m) {
        const GLsizei side = std::max(1, kProcSize >> (int)m);
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, (GLint)m, 0, 0, 0, side, side, 1, GL_RGBA, GL_UNSIGNED_BYTE, levels[m].data());
        if (glGetError() != GL_NO_ERROR) return false;
    }
    return true;
}

}  // namespace

std::shared_ptr<const std::vector<float>> gProcHeight;  // immutable snapshot, see proc_texture.h
std::atomic<float> gProcBakeAmp{0.f};
std::atomic<uint32_t> gProcGen{0};
thread_local float gProcBakeAmpLocal = -1.f;
void setProcBakeAmp(float amp) { gProcBakeAmp.store(amp, std::memory_order_release); }

// Generated once per process and cached: the CPU field and every GL upload
// (context rebuilds included) come from this one dataset, so the baked relief
// and the sampled detail texture can never disagree.
std::shared_ptr<const ProcData> gProcDataCache;

bool generateProcTextures() {
    if (gProcDataCache) return true;
    auto d = std::make_shared<ProcData>(generateProcData());
    gProcDataCache = d;
    gProcHeight = std::make_shared<const std::vector<float>>(d->height);
    gProcGen.fetch_add(1, std::memory_order_release);
    return true;
}

bool uploadProcTextures(GLuint& albedo, GLuint& normal) {
    if (albedo) glDeleteTextures(1, &albedo);
    if (normal) glDeleteTextures(1, &normal);
    albedo = normal = 0;
    if (!generateProcTextures()) return false;
    const ProcData& d = *gProcDataCache;
    // Linear RGBA8, not sRGB: the shader centres the detail on 0.5, so an sRGB
    // decode would darken near terrain (mean 0.5 -> ~0.21).
    if (!uploadArray(albedo, d.albedo, GL_RGBA8)) {
        glDeleteTextures(1, &albedo);
        albedo = 0;
        setProcBakeAmp(0.f);  // no texture to match: no baked relief either
        return false;
    }
    if (!uploadArray(normal, d.normal, GL_RGBA8)) {
        glDeleteTextures(1, &albedo);
        glDeleteTextures(1, &normal);
        albedo = normal = 0;
        setProcBakeAmp(0.f);
        return false;
    }
    return true;
}

bool makeProcTextures(GLuint& albedo, GLuint& normal) {
    return generateProcTextures() && uploadProcTextures(albedo, normal);
}

float sampleProcHeight(float x, float z) {
    // Held by value: a concurrent regeneration on the GL thread swaps in a new
    // snapshot and must not free the one being sampled.
    const std::shared_ptr<const std::vector<float>> snap = gProcHeight;
    const std::vector<float>* f = snap.get();
    if (!f || f->empty()) return 0.5f;
    const float S = (float)kProcSize;
    const float u = x * 0.33f, v = z * 0.33f;  // same scale as the terrain FS (puvw * 0.33)
    const float fx = u - std::floor(u), fy = v - std::floor(v);
    const float px = fx * S - 0.5f, py = fy * S - 0.5f;  // texel centres, like gl texcoord addressing
    const int x0 = (int)std::floor(px), y0 = (int)std::floor(py);
    const float tx = px - (float)x0, ty = py - (float)y0;
    auto at = [&](int ix, int iy) {
        const int wx = ((ix % kProcSize) + kProcSize) % kProcSize;
        const int wy = ((iy % kProcSize) + kProcSize) % kProcSize;
        return (*f)[(size_t)wy * kProcSize + wx];
    };
    const float a = at(x0, y0), b = at(x0 + 1, y0), c = at(x0, y0 + 1), d = at(x0 + 1, y0 + 1);
    return a + (b - a) * tx + (c - a) * ty + (a - b - c + d) * tx * ty;
}

}  // namespace ash
