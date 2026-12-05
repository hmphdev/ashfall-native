// terrainmap: dumps hillshaded terrain images straight from WorldGen::raw(), no GL involved.
//
//   terrainmap <out_dir> [size] [mpp] [cx] [cz]
//
// Rendering the real game needs EGL, which a bare chroot cannot always provide; the terrain's *shape*
// does not need it. This samples the height field on a grid and shades it the way a map is shaded
// (north-west light, height tint) so a change to raw() can be eyeballed next to the old one.
//
// Writes <out_dir>/terrain.ppm plus a small text summary of the relief statistics.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "worldgen.h"

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: terrainmap <out_dir> [size] [mpp] [cx] [cz]\n");
        return 2;
    }
    const std::string dir = argv[1];
    const int size = argc > 2 ? std::atoi(argv[2]) : 900;
    const float mpp = argc > 3 ? (float)std::atof(argv[3]) : 2.f;
    const float cx = argc > 4 ? (float)std::atof(argv[4]) : 0.f;
    const float cz = argc > 5 ? (float)std::atof(argv[5]) : 0.f;
    const char* seedEnv = std::getenv("ASH_SEED");
    const uint32_t seed = seedEnv ? (uint32_t)std::strtoul(seedEnv, nullptr, 10) : 20251029u;

    ash::WorldGen gen(seed);
    std::vector<float> h((size_t)size * size);
    // heights, sampled once
    for (int j = 0; j < size; ++j)
        for (int i = 0; i < size; ++i)
            h[(size_t)j * size + i] = gen.height(cx + (i - size * 0.5f) * mpp, cz + (j - size * 0.5f) * mpp);

    // relief statistics: how much of the world is flat, and how the slope distribution looks
    double sum = 0, sum2 = 0;
    int flat = 0, rolling = 0, rugged = 0;
    float lo = 1e9f, hi = -1e9f;
    for (float v : h) {
        sum += v;
        sum2 += (double)v * v;
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    const double mean = sum / h.size();
    const double var = sum2 / h.size() - mean * mean;
    for (int j = 1; j + 1 < size; ++j)
        for (int i = 1; i + 1 < size; ++i) {
            const float dx = (h[(size_t)j * size + i + 1] - h[(size_t)j * size + i - 1]) / (2 * mpp);
            const float dz = (h[(size_t)(j + 1) * size + i] - h[(size_t)(j - 1) * size + i]) / (2 * mpp);
            const float slope = std::sqrt(dx * dx + dz * dz);
            if (slope < 0.05f) ++flat;
            else if (slope < 0.25f) ++rolling;
            else ++rugged;
        }
    const double area = (double)(size - 2) * (size - 2);
    std::printf("terrain: %.0f..%.0f m, mean %.1f, sd %.1f\n", lo, hi, mean, std::sqrt(var));
    std::printf("slopes: flat %.1f%%  rolling %.1f%%  rugged %.1f%%\n", 100.0 * flat / area, 100.0 * rolling / area,
                100.0 * rugged / area);

    // hillshade from the north-west, tinted by height (water dark blue, low green, high grey/white)
    std::string path = dir + "/terrain.ppm";
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        std::fprintf(stderr, "cannot write %s\n", path.c_str());
        return 1;
    }
    std::fprintf(f, "P6\n%d %d\n255\n", size, size);
    std::vector<unsigned char> px((size_t)size * size * 3);
    for (int j = 0; j < size; ++j)
        for (int i = 0; i < size; ++i) {
            const size_t k = (size_t)j * size + i;
            const float hv = h[k];
            const int i0 = std::max(0, i - 1), i1 = std::min(size - 1, i + 1);
            const int j0 = std::max(0, j - 1), j1 = std::min(size - 1, j + 1);
            const float dx = (h[(size_t)j * size + i1] - h[(size_t)j * size + i0]) / (2 * mpp);
            const float dz = (h[(size_t)j1 * size + i] - h[(size_t)j0 * size + i]) / (2 * mpp);
            // light from the north-west, 45 degrees up
            const float shade = std::max(0.f, 0.72f - 0.85f * (dx * 0.707f + dz * 0.707f));
            float r, g, b;
            if (hv < 0.f) { r = 0.16f; g = 0.28f; b = 0.42f; }
            else if (hv < 3.f) { r = 0.30f; g = 0.42f; b = 0.26f; }
            else if (hv < 20.f) { r = 0.42f; g = 0.46f; b = 0.32f; }
            else if (hv < 55.f) { r = 0.48f; g = 0.44f; b = 0.38f; }
            else { r = 0.72f; g = 0.73f; b = 0.75f; }
            const float s = 0.45f + shade;
            px[k * 3 + 0] = (unsigned char)std::min(255.f, 255.f * r * s);
            px[k * 3 + 1] = (unsigned char)std::min(255.f, 255.f * g * s);
            px[k * 3 + 2] = (unsigned char)std::min(255.f, 255.f * b * s);
            // water where the ground is under its own surface: the sea, a lake, or a river running at
            // its own height. Drawn over the shading so springs, joins and mouths read against the land.
            const ash::Ground gr = gen.ground(cx + (i - size * 0.5f) * mpp, cz + (j - size * 0.5f) * mpp);
            const float depth = gr.water - gr.h;
            if (depth > 0.05f) {
                const float t = std::min(1.f, (depth - 0.05f) / 1.2f);
                px[k * 3 + 0] = (unsigned char)(px[k * 3 + 0] * (1.f - t) + 30.f * t);
                px[k * 3 + 1] = (unsigned char)(px[k * 3 + 1] * (1.f - t) + 90.f * t);
                px[k * 3 + 2] = (unsigned char)(px[k * 3 + 2] * (1.f - t) + 200.f * t);
            }
        }
    std::fwrite(px.data(), 1, px.size(), f);
    std::fclose(f);
    std::printf("wrote %s (%d x %d at %.1f m/px centred %.0f,%.0f)\n", path.c_str(), size, size, mpp, cx, cz);
    return 0;
}
