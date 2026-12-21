// Model contract, no GL context: the shader culls back faces, and the sword is
// drawn by scaling local Y to the existing combat span (not vice versa).
#include "sword_model.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace {
using namespace ash;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)

Vec3 pos(const Vertex& v) { return {v.px, v.py, v.pz}; }
using Key = std::array<int, 3>;
Key key(Vec3 p) {
    return {int(std::lround(p.x*1e6f)), int(std::lround(p.y*1e6f)), int(std::lround(p.z*1e6f))};
}

void closedMesh(const MeshBuilder& mesh) {
    CHECK(!mesh.idx.empty() && mesh.idx.size() % 3 == 0);
    CHECK(mesh.idx.size()/3 <= 2000 && mesh.verts.size() <= 65535);
    // The mesh splits vertices at hard normals and paint boundaries. Weld by
    // position when checking that each edge is shared by two opposite faces.
    struct Uses { int count{}, winding{}; };
    std::map<std::pair<Key, Key>, Uses> edges;
    for (size_t t=0; t<mesh.idx.size(); t+=3) {
        Vec3 p[3], n[3];
        for (int i=0; i<3; ++i) {
            CHECK(mesh.idx[t+i] < mesh.verts.size());
            const Vertex& v = mesh.verts[mesh.idx[t+i]];
            p[i] = pos(v);
            CHECK(std::isfinite(dot(p[i],p[i])));
            n[i] = Vec3{float(v.nx),float(v.ny),float(v.nz)} * (1.f/127.f);
        }
        const Vec3 face = cross(p[1]-p[0], p[2]-p[0]);
        CHECK(length(face)>1e-9f);
        for (int i=0; i<3; ++i) {
            CHECK(dot(n[i],normalize(face))>.99f);
            auto a=key(p[i]), b=key(p[(i+1)%3]);
            auto& e = edges[std::minmax(a,b)];
            ++e.count;
            e.winding += a<b ? 1 : -1;
        }
    }
    for (const auto& e : edges) CHECK(e.second.count==2 && e.second.winding==0);
}
}  // namespace

int main() {
    const auto sword = ash::makeDuelSword(), scabbard = ash::makeDuelScabbard();
    closedMesh(sword);
    closedMesh(scabbard);
    float hi=-1.f, lo=0.f;
    for (const auto& v : sword.verts) {
        hi=std::max(hi,v.py); lo=std::min(lo,v.py);
        if (v.py>=1.f) CHECK(v.px==0.f && v.pz==0.f); // tip stays on the animated axis
    }
    CHECK(hi==1.f && lo<-.26f); // both existing hand sockets must land above the pommel
    std::printf("Duel sword: %zu triangles, scabbard: %zu; mesh checks passed.\n",
                sword.idx.size()/3,scabbard.idx.size()/3);
}
