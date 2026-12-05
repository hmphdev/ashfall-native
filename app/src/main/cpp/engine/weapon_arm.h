#pragma once

#include "assets.h"
#include "combat.h"

namespace ash::weapon_arm {

// Orthonormal frame with X along x, Y as close to the hint as possible.
inline Mat4 frame(Vec3 x, Vec3 yHint) {
    x = normalize(x);
    Vec3 z = cross(x, yHint);
    if (dot(z, z) < 1e-8f)
        z = cross(x, std::fabs(x.y) < .8f ? Vec3{0, 1, 0} : Vec3{1, 0, 0});
    z = normalize(z);
    const Vec3 y = cross(z, x);
    Mat4 m = Mat4::identity();
    m.m[0] = x.x; m.m[1] = x.y; m.m[2] = x.z;
    m.m[4] = y.x; m.m[5] = y.y; m.m[6] = y.z;
    m.m[8] = z.x; m.m[9] = z.y; m.m[10] = z.z;
    return m;
}

inline Mat4 inverseRotation(const Mat4& m) {
    Mat4 r = Mat4::identity();
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) r.m[i*4+j] = m.m[j*4+i];
    return r;
}

// Aim in torso space: no baked-in yaw convention or euler signs. Only the frame's
// copy of the blade moves if the grip is out of reach; its world span stays fixed.
inline void aim(const PakRig& rig, const Mat4& body, Mat4 loc[RIG_SLOTS], Capsule& blade) {
    const int ua = rig.find("upperarm_R"), fa = rig.find("forearm_R"), hand = rig.find("hand_R");
    if (ua < 0 || fa < 0 || hand < 0 || rig.parts[fa].parent != ua || rig.parts[hand].parent != fa) return;
    const int torso = rig.parts[ua].parent;
    if (torso < 0 || torso >= ua || rig.parts[torso].name != "torso") return;
    const Vec3 S = rig.parts[ua].pivot, E = rig.parts[fa].pivot, W = rig.parts[hand].pivot;
    const float a = length(E - S), b = length(W - E);
    const Vec3 span = blade.tip - blade.base;
    if (a < 1e-4f || b < 1e-4f || length(span) < 1e-4f) return;

    // Read the actual accumulated parent, including pivot sandwiches and hip motion.
    Mat4 globals[RIG_SLOTS];
    evalRig(rig, loc, globals);
    const Mat4 parent = body * globals[RIG_TORSO];
    const Mat4 inv = inverseRotation(parent);
    // drawSword's grip center is -.086 along the unit-length blade mesh, not the guard.
    const Vec3 target = inv.dir((blade.base - parent.point(S)) - span * .086f);
    const Vec3 axis = normalize(inv.dir(span));

    // The rigid hand extends past its wrist. Close the fist around the hilt: fingers wrap
    // across the blade (the wrist stays behind the grip), the handle runs the thumb-pinky
    // line, thumb towards the tip, using the 7.5 cm grip offset from preview_weapons.py.
    constexpr float palmLength = .075f;
    const Vec3 down = normalize(W - E);
    const Mat4 restPalm = frame(down, {0, 0, 1});
    // Swing a forward-reaching fist with the blade from upright to its current
    // direction. Projecting the reach vector onto the grip plane instead would
    // flip the wrist as a thrust passes through alignment with the forearm.
    const Vec3 swung = Mat4::alignY(axis).dir({0, 0, 1});
    const Vec3 palmDir = normalize(swung - axis * dot(swung, axis));
    // Rest-palm axes (weapon_arm conjugation): X = fingers, Y = palm normal, Z = thumb line.
    // The fist maps fingers -> palmDir (across the blade), palm normal -> cross(palmDir,
    // axis) (the grip plane), thumb line -> -axis: frame(palmDir, cross(palmDir, axis)).
    const Mat4 palm = frame(palmDir, cross(palmDir, axis)) * inverseRotation(restPalm);
    const Vec3 wantWrist = target - palmDir * palmLength;

    // Law of cosines. The negative-X (right) elbow bends out and slightly down.
    const float reach = length(wantWrist);
    const Vec3 aimDir = reach > 1e-6f ? wantWrist * (1.f / reach) : down;
    const Mat4 bend = frame(aimDir, {-1, -.55f, -.22f});
    const float d = clampf(reach, std::max(std::fabs(a - b), 1e-6f), a + b);
    const float along = (d*d + (a-b)*(a+b)) / (2.f*d);
    const float height = std::sqrt(std::max(0.f, a*a - along*along));
    const Vec3 upper = bend.dir({along, height, 0});
    const Vec3 wrist = aimDir * d;
    const Vec3 fore = wrist - upper;

    // Both desired bone frames share their hinge axis, including at full extension.
    // The rest pole is forward (the direction the hanging forearm flexes towards).
    const Vec3 hinge = bend.dir({0, 0, -1});
    const Mat4 U = frame(upper, hinge) * inverseRotation(frame(E-S, cross(E-S, Vec3{0,0,1})));
    const Mat4 F = frame(fore, hinge) * inverseRotation(frame(W-E, cross(W-E, Vec3{0,0,1})));
    loc[RIG_UPPERARM_R] = U;
    loc[RIG_FOREARM_R] = inverseRotation(U) * F;
    loc[RIG_HAND_R] = inverseRotation(F) * palm;

    const Vec3 residual = parent.dir(wrist - wantWrist);
    blade.base += residual;
    blade.tip += residual;
}

}  // namespace ash::weapon_arm
