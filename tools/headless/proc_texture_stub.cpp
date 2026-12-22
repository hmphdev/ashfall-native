// CPU-only stand-ins for proc_texture.* so worldgen.cpp links in the
// terrainmap tool (which has no GL). The bake is inert here: amplitude 0 and
// a flat 0.5 field, matching a LOW/BALANCED run. The real implementation
// lives in app/src/main/cpp/engine/proc_texture.cpp.
#include "proc_texture.h"

namespace ash {

std::atomic<float> gProcBakeAmp{0.f};
std::atomic<uint32_t> gProcGen{0};
thread_local float gProcBakeAmpLocal = -1.f;

void setProcBakeAmp(float) {}

bool generateProcTextures() { return false; }
bool uploadProcTextures(GLuint&, GLuint&) { return false; }
bool makeProcTextures(GLuint&, GLuint&) { return false; }

float sampleProcHeight(float, float) { return 0.5f; }

}  // namespace ash
