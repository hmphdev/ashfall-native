// Living tails (the catfolk): the tail chain from rig.json (tail_0 .. tail_3, tools/assets/catfolk.py) is a
// verlet rope pinned at the hips. Every step each point is pulled towards a mood shape (a curve of bend
// angles, steeper towards the tip: base + curl * s^2), a travelling side-to-side wave is added to that
// shape, and a hull of the body (radius around the vertical axis per height and direction, from the
// character's own vertices: legs, skirt, hanging hair) keeps the rope outside it. The engine skins the
// tail's vertices on the CPU from the rope every frame; the rest of the character stays a static batch.
//
//   mood      shape                          stiffness  puff   wag
//   neutral   low, the tip curving up        loose      1      small, slow
//   happy     up, the tip curled over        medium     1      slow
//   angry     low and straight               stiff      1.3x   fast, wide lashing
//   scared    tucked down behind the legs    stiff      1.4x   a tremble
#pragma once
#include <memory>
#include <vector>

#include "assets.h"

namespace ash {

enum TailMood : int { MOOD_AUTO = -1, MOOD_NEUTRAL = 0, MOOD_HAPPY = 1, MOOD_ANGRY = 2, MOOD_SCARED = 3 };

constexpr float kTailSimDistance = 40.f;  // metres: beyond, the tail is the static one in the mesh

struct TailRig {
    static constexpr int kMaxSeg = 6;
    static constexpr int kSectors = 24;
    int segs = 0;
    Vec3 joint[kMaxSeg + 1];  // tail_0 .. tail_n pivots, then the tip (character space)
    float len[kMaxSeg] = {};
    float radius = 0.025f;    // typical thickness, for collision
    float swing = 0.8f;       // rig.json: 0 stiff .. 1 loose
    struct Skin {
        std::vector<Vertex> verts;  // character space, as in the pack
        std::vector<uint8_t> seg;   // which segment each vertex rides on
        std::vector<uint32_t> idx;  // into verts
    } skin[2];                      // the full mesh's tail, the _lod1 mesh's tail
    // the body hull: per row (hullDy metres, from hullY0) and sector (around the axis), the farthest the
    // body reaches out from the vertical axis through (axisX, axisZ); 0 = nothing there
    float hullY0 = 0, hullDy = 0.04f, axisX = 0, axisZ = 0;
    int hullRows = 0;
    std::vector<float> hull;

    // From a character's full mesh and rig, and its _lod1 (lod / lodRig may be null). Null without a tail.
    static std::shared_ptr<const TailRig> build(const PakMesh& full, const PakRig& rig, const PakMesh* lod,
                                                const PakRig* lodRig);
    float hullAt(Vec3 q) const;
};

// Tail parts of a rig (tail_<n>), by part index.
std::vector<bool> tailParts(const PakRig& rig);
// Moves the triangles of idx[first, first + count) whose three vertices (idx - base indexes the pack mesh)
// all ride on tail parts to the end of that range; returns how many indices they are.
uint32_t moveTailLast(std::vector<uint32_t>& idx, uint32_t first, uint32_t count, uint32_t base, const PakRig& rig);

struct TailSim {
    Vec3 p[TailRig::kMaxSeg + 1], prev[TailRig::kMaxSeg + 1];
    bool live = false;
    float acc = 0, phase = 0, lastT = -1;
    // the shape now, eased towards the mood's (angles in degrees)
    float base = -55, curl = 85, stiff = 0.06f, puff = 1, wagAmp = 5, wagSpeed = 1.6f;

    // Advances to time t (seconds) at a fixed 60 Hz; body is the character's transform this frame.
    void step(const TailRig& rig, const Mat4& body, int mood, float t);
    // Appends the skinned tail (world space) of skin `which` (0 full, 1 lod).
    void skin(const TailRig& rig, const Mat4& body, int which, std::vector<Vertex>& verts,
              std::vector<uint32_t>& idx) const;

private:
    void shape(const TailRig& rig, Vec3* target) const;  // the mood shape now (character space)
    void substep(const TailRig& rig, const Mat4& body, const Mat4& inv);
};

}  // namespace ash
