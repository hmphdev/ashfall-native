// The soft chest: rig.json's soft_L / soft_R parts (tools/assets/anime.py) are soft-body handles, the
// reduced model of arXiv:2608.17930 ("Love Handles"): a handful of handles whose nearby vertices get
// weighted movement, each with compact support, so the modes that read (bounce, sway, sag) cost two
// point masses instead of the FEM tet mesh the target phone cannot run. This file is only the rig
// data: where each handle sits (the part's pivot), how soft it is (the `soft` field, 0 stiff .. 1
// loose: tuning for the sim), and the baked skin - the region's vertices with their rest positions,
// sides and weights.
//
// A weight is two falloffs multiplied. The radial one is the compact support of the paper:
// w = smoothstep(1 - d / radius), 1 at the pivot and exactly 0 at the support radius (the farthest
// vertex from the pivot, x1.15, so the zero sits past every vertex). But the drawn region's boundary
// is not that ball - it is wherever all-soft triangles end, and the asset claim follows vertex
// labels, not distance, so the cut runs along triangle connectivity through verts well inside the
// support (a neckline, a side seam). The seam fade (soft.cpp extract) takes every vert that also
// appears in a mixed triangle to exactly 0 and eases its neighbours down over a quarter of the
// radius, so the hand-back to the static mesh is continuous wherever the cut actually falls -
// without it the two copies of a boundary vert tear apart by w x the handle's excursion.
//
// The sim (soft.cpp) is a *deforming* region, not a sliding rigid patch. Each side carries two masses
// on springs: the pole (near the pivot, the part that is attached) and the free lower edge, which
// lags it. Their offsets are combined per vertex by a directional blend that follows the body's own
// axes, so a drop stretches the cross-section along the free edge and compresses it across, the two
// sides can go out of phase, and the shading is rebuilt from the displaced neighbourhood so a fold
// actually reads. The weights stay baked; only the displacement they carry is new.
// As with the tail (tail.h), the region's triangles are cut out of the static character batch and
// redrawn from the sim: moveSoftLast moves them to the end of a person's index range, just before
// the tail's - soft is gated at 12 m, the tail at 40 m, so a cut composed from the end stays correct
// at every distance (see world.cpp addCharacter; the renderer's cut is the later task).
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

#include "assets.h"

namespace ash {

constexpr float kSoftSimDistance = 12.f;  // metres: beyond, the chest is the static one in the mesh
constexpr float kSoftFade = 1.5f;         // the last metres before the gate blend the deformation out

struct SoftRig {
    struct Side { Vec3 pivot; float radius = 0; float soft = 0.5f; };
    Side side[2];                       // 0: x >= 0 (character's left), 1: x < 0
    struct Skin {
        std::vector<Vertex> verts;      // as in the pack (rest pose, character space)
        std::vector<float> w;           // per-vert compact-support weight, 0 at boundary
        std::vector<uint8_t> side;      // per-vert 0/1
        std::vector<uint32_t> idx;
    } skin[2];                          // 0 full mesh, 1 _lod1 (falls back to skin[0])

    // From a character's full mesh and rig, and its _lod1 (lod / lodRig may be null). Null without
    // soft parts or soft vertices.
    static std::shared_ptr<const SoftRig> build(const PakMesh& full, const PakRig& rig,
                                                const PakMesh* lod, const PakRig* lodRig);
};

// Moves the triangles of idx[first, first + count) whose three vertices (idx - base indexes the pack
// mesh) all ride on soft parts to the end of that range; returns how many indices they are.
uint32_t moveSoftLast(std::vector<uint32_t>& idx, uint32_t first, uint32_t count, uint32_t base,
                      const PakRig& rig);

// The live chest: each side carries two masses, the pole (near the pivot) and the free lower edge,
// each a damped spring towards where the body carries it (the anchor: the pivot this frame, breathing
// included, exactly where the static mesh would draw it). The handles simulate in the body's
// co-moving frame: step() moves them with the anchors kinematically, so the walk's own motion - its
// bob, its onset - never forces the springs (a tracking spring resonated with the walk's ~2 Hz bob,
// right on the free edge's natural frequency, and flapped the whole region; a walk's onset lurch
// threw it 8 cm off the body before the springs caught up). What the flesh feels of the walk is its
// acceleration alone: kIn times the anchors' acceleration, measured once per frame, smoothed, and
// capped (a snapped or teleported pose is not a shove - the tail's kMaxAccel idiom), so a walk's bob
// reads as a small jiggle and nothing convulses. The pole carries the region; the edge is a slower
// spring aimed at the pole's *displaced* position, so it lags, swings further and goes out of phase
// with the other side. Weight sags both. The tether at radius * 0.6 is inelastic: the outward
// velocity dies with the clamp, so a hard shove slides around the limit instead of bouncing off it.
//
// skin() combines them into a deformation instead of a rigid translation: a vertex takes a blend of
// the two offsets that its baked weight and its height on the side choose, then that displacement is
// split along the body's axes - along the offset it compresses the cross-section, across it the skin
// stretches, which is what makes a drop read as squish rather than slide. Normals are rebuilt from
// the displaced neighbourhood (the tail's frame idiom), so a crease shades; the result hands back to
// the static mesh exactly at the support boundary, and the last kSoftFade metres fade the whole
// deformation out before the 12 m gate. Appended to the tail's dynamic batch.
struct SoftSim {
    Vec3 pos[2][2], vel[2][2];  // [side][0] the pole, [side][1] the free lower edge, world space
    Vec3 lastAnchor[2][2];      // last frame's anchors: their per-frame travel is the ride-along
    Vec3 lastAnchorVel[2][2];   // the anchors' last velocity, for their acceleration (the inertia)
    Vec3 lastInertia[2][2];     // the last smoothed inertia force, so a pose pop stays a small kick
    bool live = false;
    float acc = 0, lastT = -1;

    // Advances to time t (seconds) at fixed 60 Hz substeps; body/breath are this frame's pose, and
    // `torso` the walk rig's torso transform (character space; identity at rest). The anchors ride
    // it - the shader's own formula - so the walk's torso counter-twist swings the chest too,
    // instead of the body-only anchors leaving the region dead on a straight walk.
    void step(const SoftRig& rig, const Mat4& body, const Mat4& torso, const Mat4& breath, float t);
    // Appends the skinned region (world space) of skin `which` (0 full, 1 lod) to verts/idx, with
    // the deformation faded by `fade` (1 live, 0 the authored rest pose: the gate hand-back).
    void skin(const SoftRig& rig, const Mat4& body, const Mat4& torso, const Mat4& breath, int which,
              float fade, std::vector<Vertex>& verts, std::vector<uint32_t>& idx) const;

    // The farthest either handle has travelled from its own anchor this step, in metres (headless
    // film and the seam check read it; 0 when nothing is live).
    float maxOffset() const;

private:
    void substep(const SoftRig& rig, const Vec3 anchor[2][2], const Vec3 inertia[2][2]);
    // one 1/60 s tick of all four masses; `inertia` is the per-frame anchor acceleration shove
    // step() computed and capped - the only trace of the walk the springs ever feel
};

}  // namespace ash
