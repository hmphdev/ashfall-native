#pragma once
#include <vector>

namespace ash {

// One aurora curtain vertex: world-space sky direction (at infinity) plus ribbon uv and sheet seed.
struct AuroraVertex {
    float x, y, z;
    float u, v;
    float sheet;
};

class Aurora {
public:
    void update(float dt, float night, float coldLat, float clearSky, float storm, float camX, float camZ);
    const std::vector<AuroraVertex>& vertices() const { return vertices_; }
    float strength() const { return strength_; }

private:
    float phase_ = 0.f;
    float strength_ = 0.f;
    std::vector<AuroraVertex> vertices_;
};

}  // namespace ash
