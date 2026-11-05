// Living tails (the catfolk): the tail chain from rig.json (tail_0 .. tail_3, tools/assets/catfolk.py) gives
// the tail's rest centreline; the engine resamples it into a finer verlet rope pinned at the hips. Every step
// each point is pulled towards a mood shape (a profile of bend angles from root to tip), a travelling
// side-to-side wave is added to that shape, and a hull of the body (radius around the vertical axis per
// height and direction, from the character's own vertices: legs, skirt, hanging hair) keeps the rope outside
// it. The tail's vertices are skinned on the CPU every frame along a smooth curve through the rope (so it
// bends round, not in rigid pieces); the rest of the character stays a static batch.
//
// Life: each segment is a direction on an angular spring and damper towards its shape direction (positions
// chain from the directions, so the lengths are exact and nothing fights; stable however it's pushed). The
// springs soften towards the tip, so a turn of the body reaches the tip late, like a whip, overshoots a
// little and settles. While idle the tail sweeps slowly, its tip curls and uncurls, and every few seconds
// the tip twitches.
//
// Each segment's spring aims at its bend *relative to its parent's actual direction* (as VRM SpringBone and
// Dynamic Bone do), blended with a little of the absolute shape (`hold`) so the pose is kept: a bend at the
// root carries the rest of the tail with it instead of every segment fighting for its own place. Weight
// (`grav`) sags the tail more towards the tip, and the root's acceleration swings it the other way, so it
// trails a start, a stop, a turn or a hop and swings back.
//
//   mood      shape                                         spring     puff   wag             weight
//   neutral   leaves the back, droops, the tip flicks up    loose      1      small, slow     heavy
//   happy     up, the tip curled over (a question mark)     medium     1      slow            held up
//   angry     puffed, arched up from the root, tip down     firm       1.55x  fast lashing    held up
//   scared    down and curled in under, round the legs      firm       1.45x  a tremble       clamped
#pragma once
#include <memory>
#include <vector>

#include "assets.h"

namespace ash {

enum TailMood : int { MOOD_AUTO = -1, MOOD_NEUTRAL = 0, MOOD_HAPPY = 1, MOOD_ANGRY = 2, MOOD_SCARED = 3 };

constexpr float kTailSimDistance = 40.f;  // metres: beyond, the tail is the static one in the mesh

struct TailRig {
    static constexpr int kSegs = 12;     // rope segments (the rig's bones only give the rest curve)
    static constexpr int kSamples = 6;   // curve samples per segment for skinning
    static constexpr int kDense = kSegs * kSamples;
    static constexpr int kSectors = 24;
    Vec3 rest[kSegs + 1];                // the rope at rest (character space), root first
    float len[kSegs] = {};
    Vec3 rootT, rootN;                   // the rest curve's frame at the root
    float radius = 0.025f;               // typical thickness, for collision
    float swing = 0.8f;                  // rig.json: 0 stiff .. 1 loose
    // every tail vertex rides on the curve: at dense sample `at` (+ frac towards the next), offset in the
    // curve's frame there (tangent, normal, binormal), its normal likewise
    struct Ride { uint16_t at; float frac; Vec3 off, nrm; };
    struct Skin {
        std::vector<Vertex> verts;   // as in the pack
        std::vector<Ride> ride;
        std::vector<uint32_t> idx;   // into verts
    } skin[2];                       // the full mesh's tail, the _lod1 mesh's tail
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
    static constexpr int kKeys = 5;  // the shape's bend profile: degrees above straight back at s = 0 .. 1
    Vec3 p[TailRig::kSegs + 1];                     // the rope's points (world space), chained from dir
    Vec3 dir[TailRig::kSegs], spin[TailRig::kSegs];  // each segment's direction and angular velocity (world)
    bool live = false;
    float acc = 0, phase = 0, lastT = -1;
    float side = 0;  // degrees: this one's tail leans a little to one side (set before the first step)
    uint32_t seed = 1;  // this one's idle timing (set before the first step)
    // idle life on top of the wag: a slow sweep, the tip curling and uncurling, now and then a twitch
    float clock = 0, nextFlick = 2, flickT = -1, flickDir = 1;
    // the shape now, eased towards the mood's
    float keys[kKeys] = {}, freq = 7, zeta = 0.5f, puff = 1, wagAmp = 5, wagSpeed = 1.6f, grav = 8, hold = 0.3f, wrap = 0;
    // the root's last velocity (world), for its acceleration
    Vec3 rootVel{};
    int rootSteps = 0;
    float sweep = 0, curl = 0, flick = 0, every = 4;

    // Advances to time t (seconds) at a fixed 60 Hz; body is the character's transform this frame.
    void step(const TailRig& rig, const Mat4& body, int mood, float t);
    // Appends the skinned tail (world space) of skin `which` (0 full, 1 lod).
    void skin(const TailRig& rig, const Mat4& body, int which, std::vector<Vertex>& verts,
              std::vector<uint32_t>& idx) const;

private:
    // the shape now (character space): each segment's direction, and the points they chain into
    void shape(const TailRig& rig, Vec3* dir, Vec3* target) const;
    void substep(const TailRig& rig, const Mat4& body, const Mat4& inv);
};

}  // namespace ash
