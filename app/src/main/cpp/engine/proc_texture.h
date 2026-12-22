// Procedural textures generated at runtime (no pack data): a tileable value-noise
// detail map with matching normal map, uploaded as single-slice 2D arrays.
// The terrain fragment shader samples them when the preset enables
// Quality::procedural (HIGH). Generation is pure CPU; the upload is the only
// GL work, done in Renderer::init (and lazily in setQuality).
#pragma once

#include <atomic>
#include <memory>
#include <vector>

#include "platform.h"

namespace ash {

constexpr int kProcSize = 256;                 // texels per side, level 0 (mips 256..1)

// Builds the albedo detail texture (rgb = height detail around 0.5, a =
// roughness, kept matte >= 0.8) and its normal map (rg = tangent xy).
// On failure both handles are 0 and the caller runs without procedural detail.
bool makeProcTextures(GLuint& albedo, GLuint& normal);

// Pure-CPU halves, split so the heightfield bake is available before the GL
// thread uploads anything (generation has no GL dependency):
//   generateProcTextures() — builds the dataset once per process and publishes
//                            the CPU height field. GL thread only (today's
//                            callers all are); workers only READ the snapshot.
//   uploadProcTextures()   — uploads the cached dataset; on failure it zeroes
//                            the bake amplitude so relief never outlives detail.
bool generateProcTextures();
bool uploadProcTextures(GLuint& albedo, GLuint& normal);

// CPU copy of the generated height field (level 0, 256x256, values around 0.5),
// retained so the world heightfield can bake the SAME field the GPU samples
// for detail: displacement then agrees with collision, scatter and seating by
// construction. Published as an immutable shared_ptr snapshot by
// generateProcTextures(); generation happens once, on the GL thread, before
// any amp>0 job exists, so readers never race the assignment.
float sampleProcHeight(float x, float z);  // 0.33 tiles/m, matching the terrain FS exactly

// Effective displacement amplitude (metres at h=1) the heightfield bake uses.
// Atomic: set from the GL thread (Renderer::setQuality / init), read lock-free
// in WorldGen::raw on worker threads. 0 = bake off (any preset without
// displacement, or before textures exist). Generation bumps bump the counter
// below so chunk requests can be invalidated when the field appears.
extern std::atomic<float> gProcBakeAmp;
extern std::atomic<uint32_t> gProcGen;  // increments once, at generation
void setProcBakeAmp(float amp);

// The bake state a chunk was built with, captured at job enqueue: generation
// counter in the high bits, amplitude-on in bit 0. Loaded chunks record it so
// a later toggle rebuilds them instead of leaving mismatched relief.
inline uint32_t procBakeKey() {
    return (gProcGen.load(std::memory_order_relaxed) << 1) |
           (gProcBakeAmp.load(std::memory_order_relaxed) > 0.f ? 1u : 0u);
}

// Per-thread build override: a chunk worker builds with the amplitude captured
// in its Job, not whatever the preset says mid-build. Negative = follow the
// global (runtime queries, near-grass ring, map queries).
extern thread_local float gProcBakeAmpLocal;
struct ProcBakeScope {
    explicit ProcBakeScope(float amp) : prev(gProcBakeAmpLocal) { gProcBakeAmpLocal = amp; }
    ~ProcBakeScope() { gProcBakeAmpLocal = prev; }
    float prev;
};

}  // namespace ash
