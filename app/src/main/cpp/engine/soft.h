// The soft chest: rig.json's soft_L / soft_R parts (tools/assets/anime.py) are soft-body handles, the
// reduced model of arXiv:2608.17930 ("Love Handles"): a handful of handles whose nearby vertices get
// weighted movement, each with compact support, so the modes that read (bounce, sway, sag) cost two
// point masses instead of the FEM tet mesh the target phone cannot run. This file is only the rig
// data: where each handle sits (the part's pivot), how soft it is (the `soft` field, 0 stiff .. 1
// loose: tuning for the sim), and the baked skin - the region's vertices with their rest positions,
// sides and weights.
//
// A weight is a compact-support falloff from the handle: w = smoothstep(1 - d / radius), 1 at the
// pivot and exactly 0 at the support radius (the farthest vertex from the pivot, x1.15, so the zero
// sits past every vertex and the seam where the region hands back to the static mesh never shows).
// Sides are told by the pivot's x sign, so any part name with a `soft` field works: two handles, one
// per side.
//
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

// The live chest: each side is one point mass (its handle) on a spring towards its anchor - where
// the pivot sits this frame, breathing included, exactly where the static mesh would draw it - so a
// walk, a turn or a bob arrives late and settles; its own weight sags it a little, and the anchor's
// acceleration drags it along (the tail's rootVel idea, smoothed so a snapped transform is not a
// shove). The skin rides along: every vertex takes its handle's offset from the anchor, rotated
// into the body's frame, times its baked weight - zero at the support boundary, so the region hands
// back to the static mesh exactly and the seam never shows. Appended to the tail's dynamic batch.
struct SoftSim {
    Vec3 pos[2], vel[2];        // handle point masses, world space
    Vec3 lastAnchor[2];         // the anchors at the last substep, for the anchor's velocity
    Vec3 lastAnchorVel[2];      // the anchor's last smoothed velocity, for its acceleration (inertia)
    bool live = false;
    float acc = 0, lastT = -1;

    // Advances to time t (seconds) at fixed 60 Hz substeps; body/breath are this frame's pose.
    void step(const SoftRig& rig, const Mat4& body, const Mat4& breath, float t);
    // Appends the skinned region (world space) of skin `which` (0 full, 1 lod) to verts/idx.
    void skin(const SoftRig& rig, const Mat4& body, const Mat4& breath, int which,
              std::vector<Vertex>& verts, std::vector<uint32_t>& idx) const;

private:
    void substep(const SoftRig& rig, const Vec3 anchor[2]);  // one 1/60 s tick of both handles
};

}  // namespace ash
