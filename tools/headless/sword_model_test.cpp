// Model contract, no GL context: the shader culls back faces, and the sword is
// drawn by scaling local Y to the existing combat span (not vice versa).
#include "sword_model.h"
#include "sword_grip.h"
#include "combat_clips.h"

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

void checkGrip(const Mat4& sword, float draw) {
    using namespace sword_grip;
    for (float projY : {1.1f, 1.8f}) {
        const Rig rig = solve(sword, draw, .85f, projY);
        CHECK(rig.scale > 0.f && rig.scale <= 1.f);
        for (int i = 0; i < 2; ++i) {
            const Pose& arm = rig.arms[i];
            const Vec3 joint = arm.hand.point(wrist);
            const Vec3 elbow = arm.forearm.point({0,1,0});
            const Vec3 root = shoulder(i ? -1.f : 1.f);
            CHECK(length(joint - arm.forearm.point({})) < 1e-5f);
            CHECK(length(elbow - arm.upper.point({})) < 1e-5f);
            CHECK(length(root - arm.upper.point({0,1,0})) < 1e-5f);
            CHECK(std::fabs(length(elbow - joint) - foreLength) < 1e-5f);
            CHECK(std::fabs(length(root - elbow) - upperLength) < 1e-5f);
            for (const Mat4& bone : {arm.forearm, arm.upper}) {
                const Vec3 x = bone.dir({1,0,0}), y = normalize(bone.dir({0,1,0}));
                CHECK(dot(cross(x,y), bone.dir({0,0,1})) > .9999f);
            }
            if (draw >= (i ? .94f : .16f)) {
                for (float y : {0.f, -.115f}) {
                    const Vec3 target = sword.point({0, y - (i ? .13f : 0.f), 0}) * rig.scale;
                    CHECK(length(arm.hand.point({0,y,0}) - target) < 1e-5f);
                }
            }
            if (draw == 0.f || (i && draw <= .60f)) CHECK(joint.y * projY < joint.z);
        }
    }
}

template<size_t N>
void checkSwing(const CombatClipFrameData (&frames)[N]) {
    for (const auto& frame : frames) {
        const auto& b = frame.blade;
        Vec3 axis{b[3]-b[0], b[4]-b[1], b[2]-b[5]};
        checkGrip(Mat4::translation({b[0], b[1]-1.6f, -1.5f}) *
                  Mat4::alignY(axis) * Mat4::scale({1, length(axis), 1}), 1.f);
    }
}
}  // namespace

int main() {
    checkSwing(kClipLightWindup);
    checkSwing(kClipLightActive);
    checkSwing(kClipLightRecovery);
    checkSwing(kClipHeavyWindup);
    checkSwing(kClipHeavyActive);
    checkSwing(kClipHeavyRecovery);
    for (int i = 0; i <= 100; ++i)
        checkGrip(Mat4::translation({.35f,-.15f,-1.5f}) * Mat4::scale({1,1.28f,1}), i / 100.f);
    // A far, cross-body grip must move both hands and the weapon together.
    const Mat4 far = Mat4::translation({1.7f, .4f, -3.f}) * Mat4::rotX(-1.3f);
    CHECK(sword_grip::solve(far, 1.f, .85f, 1.8f).scale < 1.f);
    checkGrip(far, 1.f);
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
