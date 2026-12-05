// Living clothes. The asset pipeline already cuts every skirt, cloak, tabard, scarf and long ponytail
// into `cloth_*` rig chains with a `swing` (tools/assets/anime.py, HANDOFF2 A) and bakes each vertex
// onto one; nothing read them until now, so a skirt was a rigid cone that clipped through legs and
// froze when its owner turned. This file makes those regions move.
//
// Two levels, after Cordier & Magnenat-Thalmann ("A Data-driven Approach for Real-Time Clothes
// Simulation", PG 2004): physics runs on a *coarse* proxy (their 4000 fine verts -> ~100 mass points;
// ours are ~450 fine verts -> <= 48 particles) and the packed mesh is recovered geometrically, one
// affine blend per vertex in a local frame - their measurement was that the coarse mesh is ~75% of the
// CPU and the fine pass nearly free, which is the budget a phone has. What we take from Baraff &
// Witkin ("Large Steps in Cloth Simulation", SIGGRAPH 1998) is the coarse level itself: cloth as
// conditions C(x) - stretch and shear per triangle, the dihedral angle per interior edge - with
// quadratic energies, integrated *backwards*, so stiffness buys stability instead of a smaller step:
//
//     A dv = b,   A = M - h df/dv - h^2 df/dx,   b = h (f0 + h df/dx v0),   x += h (v0 + dv) + y
//
// solved by modified preconditioned CG (diagonal preconditioner, pinned DOF filtered out of b, the
// residual, P^-1 r, A c and the search direction). df/dx keeps only the Gauss-Newton term
// k (dC/dx_i)(dC/dx_j)^T and df/dv only -k_d (dC/dx_i)(dC/dx_j)^T, which is what makes A symmetric
// positive definite and therefore CG-able; BW drop the same terms for the same reason. Constraints are
// exact at iteration 0, so the solve is truncated hard (kIters). `y` is their position-alteration
// term: collisions move particles rather than pushing on them (they tried Baumgarte stabilisation and
// rejected it as noisy). No self-collision - it is up to 58% of their frame time and a phone has none.
//
// The data is the asset. There is no offline training sequence to learn from, so the authored rest
// shape plays every role Cordier's baked data plays: it defines the conditions' targets (a bending
// condition aims at the *rest* dihedral, so the authored cone is the equilibrium and the hem does not
// collapse under gravity), it classifies a region tight (hugging the body hull: no physics, it would
// only explode) or floating, and it is what the fine mesh blends back to at the gate and at the pins.
//
// Seams. A triangle joins the region if *any* of its vertices rides a cloth part, so the waist band
// (on `hips`) travels with the skirt instead of cracking away from it. Every pinned vertex is written
// to exactly where the static mesh would have drawn it - body.point(mix(rest, breath*rest, c.a)) - and
// keeps its packed albedo, normal and ink width untouched, so the region hands back to the static
// batch pixel for pixel, both at the waist and at the 14 m gate (the last kClothFade metres blend the
// deformation out). As with the tail and the chest (tail.h, soft.h) the region's triangles are cut out
// of the static character batch and redrawn from the sim: moveClothLast puts them at the end of a
// person's index range, and because cloth is gated at 14 m - tighter than the tail's 40 m, looser than
// the chest's 12 m - a range reads body, soft, cloth, tail and one cut composed from the end stays
// correct at every distance (see world.cpp addCharacter, renderer.cpp drawCharacters).
//
// The look (Motomura, "Guilty Gear Xrd's Art Style", GDC 2015 and "Toon Line Control", CEDEC 2024:
// anime detail lives in vertex properties, not textures - a per-vertex shade offset and a per-vertex
// outline width) comes free with the deformation: normals are rebuilt from the deformed surface so a
// fold actually shades, the local area ratio (deformed / rest) says where the cloth is bunching into a
// crease, and that one signal both darkens the vertex albedo and widens its ink line.
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

#include "assets.h"

namespace ash {

constexpr float kClothSimDistance = 14.f;  // metres: beyond, the garment is the static one in the mesh
constexpr float kClothFade = 2.f;          // the last metres before the gate blend the deformation out
// The per-frame budget, in proxy particles across everyone at once: a whole person's garments are
// stepped or left static, so a crowded frame degrades by distance instead of by frame time.
constexpr int kClothParticleBudget = 384;

struct Mat3 {
    float m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};  // column-major, like Mat4's upper left
    Vec3 apply(Vec3 v) const {
        return {m[0] * v.x + m[3] * v.y + m[6] * v.z,
                m[1] * v.x + m[4] * v.y + m[7] * v.z,
                m[2] * v.x + m[5] * v.y + m[8] * v.z};
    }
};

struct ClothRig {
    // The coarse proxy: the particles the solver owns. Rest positions are character space, as packed.
    struct Particle {
        Vec3 rest;
        float invMass = 0;   // 0 = pinned (kinematic: it follows the body exactly)
        float pin = 0;       // 0..1, the pinned share of the fine vertices it carries
        float breathW = 0;   // the packed breath weight's mean (c.a / 255), for the pinned target
        float wind = 0;      // how much of the wind field this particle catches
        float clear = 0;     // authored distance from the body hull; <= 0 means the artist put it
                             // against the body, so the hull must not push it (see ClothRig::build)
        uint8_t slot = RIG_HIPS;  // the walk rig's palette slot this particle rides (cloth chains
                                  // share their parent's slot: skirt/tabard -> hips, coat/scarf ->
                                  // torso, hair -> head), so the anchors follow the stride's twist
                                  // and bob instead of a static body box
        float headW = 0;     // its verts' mean head weight (the pak wind byte): a ponytail's pinned
                             // ring rides the head matrix too, the static mesh's own formula
    };
    // One garment (a connected component of the region): a skirt, a scarf, a tabard panel.
    struct Garment {
        uint32_t first = 0, count = 0;  // particles [first, first + count)
    };
    // Stretch and shear on one coarse triangle, measured in the rest triangle's own frame rather than
    // in UVs (the asset UVs are scaled per garment, which would skew the condition's area weight):
    // (w_u w_v) = (dx1 dx2) * inv, `inv` the rest 2x2 inverse, a constant (BW precompute it too).
    struct Tri {
        uint16_t p[3] = {};
        float inv[4] = {};   // column-major: w_u = dx1*inv[0] + dx2*inv[2], w_v = dx1*inv[1] + dx2*inv[3]
        float a = 0;         // the rest area (the conditions' scale)
        float kStretch = 0, kShear = 0, kDamp = 0;
        int slot[9] = {};    // block-CSR slots of the ordered pairs (i,j), -1 = absent
    };
    // Bending on one interior edge: the dihedral angle between the two triangles that share it,
    // aiming at the authored angle, so the rest shape is the equilibrium and a skirt keeps its cone.
    struct Hinge {
        uint16_t p[4] = {};            // the four particles: the edge (p[0], p[1]), then each triangle's
                                       // opposite vertex (p[2], p[3])
        uint8_t a[3] = {}, b[3] = {};  // the two triangles' vertices, each in its own winding, as
                                       // indices into p (the gradients need the winding, not just the set)
        float rest = 0;                // the authored dihedral angle (radians, signed about the edge)
        float k = 0, kDamp = 0;
        int slot[16] = {};
    };
    // The block-CSR sparsity pattern of A (3x3 blocks, symmetric: (i,j) and (j,i) are both stored so
    // the matvec needs no transposes). Static, so it is built once with the rig.
    std::vector<int> rowStart, col, diagSlot;

    std::vector<Particle> part;
    std::vector<Garment> garments;
    std::vector<Tri> tris;
    std::vector<Hinge> hinges;
    // per coarse particle: its rest normal and its incident triangles (the fold signal skin() reads is
    // their deformed area against their rest area)
    std::vector<Vec3> nrmRest;
    std::vector<int> triStart, triOf;
    std::vector<float> restArea;
    float floorY = 0;   // the packed mesh's feet: the ground plane the hem may not go through
    float legY = 1e9f;  // the thighs' pivot height: hull rows below it are legs, which the walk
                        // cycle swings (rigXf[RIG_THIGH_L/R]); their sweep kicks the hem (1e9: none)
    // the two legs as the sim sees them, in the rest pose: the thigh pivots (a capsule's top), the
    // knee's height (its joint) and the body's ankle. The substep walks each as two capsules in the
    // thigh's posed frame, so a stride shoves the hem out of the leg's way like a real leg does.
    Vec3 legPiv[2] = {{}, {}};
    float legKneeY = 0, legFootY = 0;

    // the body hull the garment drapes over: per row (hullDy metres, from hullY0) and sector around
    // the vertical axis through (axisX, axisZ), how far the body reaches (the tail.cpp builder)
    float hullY0 = 0, hullDy = 0.04f, axisX = 0, axisZ = 0;
    int hullRows = 0;
    std::vector<float> hull;

    // One packed vertex of the region and how it is recovered from the proxy: three coarse corners
    // with barycentric weights, blended as a linear blend skinning with a rotation per corner
    // (Cordier's affine combination in a local frame - the frame is the corner's rotation from its
    // rest normal to its deformed one, so the authored detail rides the deformed surface instead of
    // shearing off it).
    struct Fine {
        uint16_t c[3] = {};
        float w[3] = {};
        float pin = 0;   // 1: kinematic, drawn exactly as the static mesh would (no AO, no ink change)
        uint8_t slot = RIG_HIPS;  // the walk-rig slot this vertex rides: its pinned target and seam
                                  // follow the slot's pose, the shader's own formula (shaders.h)
    };
    struct Skin {
        std::vector<Vertex> verts;  // as in the pack (rest pose, character space)
        std::vector<Fine> fine;     // per vert
        std::vector<uint32_t> idx;  // into verts
    } skin[2];                      // 0 full mesh, 1 _lod1 (falls back to skin[0])

    int garmentsSkipped = 0;  // tight regions left to the static mesh (diagnostics)

    // From a character's full mesh and rig, and its _lod1 (lod / lodRig may be null). Null without
    // cloth parts, without a simmable garment, or without a hull to drape over.
    static std::shared_ptr<const ClothRig> build(const PakMesh& full, const PakRig& rig,
                                                 const PakMesh* lod, const PakRig* lodRig);
    float hullAt(Vec3 q) const;
    int particles() const { return (int)part.size(); }
};

// Cloth parts of a rig (`cloth_*`), by part index.
std::vector<bool> clothParts(const PakRig& rig);
// Moves the triangles of idx[first, first + count) that touch a cloth part (idx - base indexes the
// pack mesh) to the end of that range; returns how many indices they are.
uint32_t moveClothLast(std::vector<uint32_t>& idx, uint32_t first, uint32_t count, uint32_t base,
                       const PakRig& rig);

// The live garments of one person: the proxy's world-space state, plus what skin() needs that is
// cheaper to keep than to recompute (each corner's shape-matched rotation, each particle's fold).
struct ClothSim {
    std::vector<Vec3> x, v;      // the proxy: positions and velocities, world space
    std::vector<Mat3> rot;       // per particle: rest normal -> deformed normal, identity when pinned
    std::vector<float> fold;     // per particle: deformed/rest incident area, < 1 where it bunches
    bool live = false;
    float acc = 0, lastT = -1;
    int iters = 0;               // the PCG iterations the last solve took (diagnostics)
    // how far the most displaced particle is from where the body carries its rest position, in metres
    // (the film loop prints it to watch a hem swing); 0 when nothing is live
    float maxOff = 0;

    // Advances to time t (seconds) at fixed 60 Hz substeps; body/breath are this frame's pose, and
    // `rigXf` the 16 walk-rig slot transforms in character space (engine.cpp's evalRig output;
    // identity at rest, when the rig is off). The anchors and the pinned seam ride their own slot's
    // pose - the shader's own formula - so the stride's hip twist and leg swing drive the garment
    // every step, and the stride's leg capsules walk the thigh poses through the hem, so a step
    // kicks it the way a real leg does. `wind` scales the gust field (1 + weather).
    void step(const ClothRig& rig, const Mat4& body, const Mat4& head, const Mat4& breath,
              const Mat4 rigXf[RIG_SLOTS], float t, float wind);
    // Appends the skinned region (world space) of skin `which` (0 full, 1 lod) to verts/idx, with the
    // deformation faded by `fade` (1 live, 0 the authored rest pose: the gate hand-back).
    void skin(const ClothRig& rig, const Mat4& body, const Mat4& head, const Mat4& breath,
              const Mat4 rigXf[RIG_SLOTS], int which, float fade, std::vector<Vertex>& verts,
              std::vector<uint32_t>& idx) const;
private:
    void substep(const ClothRig& rig, const Mat4& body, const Mat4& head, const Mat4& breath,
                 const Mat4 rigXf[RIG_SLOTS], float t, float wind);
    void solve(const ClothRig& rig, float h);
    // the rotations, folds and displacement skin() and the film loop read
    void frames(const ClothRig& rig, const Mat4& inv, const Mat4& breath, const Mat4 rigXf[RIG_SLOTS]);

    // the solver's scratch, sized once with the rig: A in block-CSR (9 floats per entry of
    // ClothRig::col), b and dv, PCG's four vectors, the external force and frames()' three
    std::vector<float> A_, b_, dv_, r_, z_, p_, q_;
    std::vector<Vec3> fext_, qc_, nrm_;
    std::vector<float> area_;
};

}  // namespace ash
