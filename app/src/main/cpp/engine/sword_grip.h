#pragma once
#include "math.h"

namespace ash::sword_grip {
// Camera-space viewmodel units. The glove mesh is mirrored for the lower grip.
constexpr Vec3 wrist{.038f, -.115f, .064f};
constexpr float upperLength = .80f, foreLength = .72f;
struct Pose { Mat4 hand, forearm, upper; };
struct Rig { Pose arms[2]; float scale = 1.f; };

inline Vec3 shoulder(float side) { return {side * .36f, -.43f, 0.f}; }

// Intersect the grip's camera ray with the shoulder's reach sphere. Reserve room
// for glove rotation and a slight elbow bend even at full extension.
inline float reachScale(Vec3 grip, Vec3 root) {
    constexpr float radius = upperLength + foreLength - .11f;
    const float a = dot(grip, grip), b = dot(grip, root);
    if (length(grip - root) <= radius) return 1.f;
    return (b + std::sqrt(b*b + a*(radius*radius - dot(root,root)))) / a;
}

inline Vec3 elbowFor(Vec3 root, Vec3 joint, float side) {
    const Vec3 delta = joint - root;
    const float distance = length(delta);
    const Vec3 axis = normalize(delta);
    // The pole keeps the elbow out and down. Bias toward the camera so
    // the forearm leads the upper arm as the hands rise.
    const Vec3 pole{side * .38f, -.72f, .55f};
    Vec3 bend = pole - axis * dot(pole, axis);
    if (dot(bend,bend) < 1e-6f) bend = cross(axis, Vec3{1,0,0});
    const float along = (distance*distance + upperLength*upperLength - foreLength*foreLength)
                      / (2.f * std::max(distance, .0001f));
    const float height = std::sqrt(std::max(0.f, upperLength*upperLength - along*along));
    return root + axis * along + normalize(bend) * height;
}

// Each bone runs from local y=0 to y=1. Use the bend plane for roll to avoid
// alignY's half-turn near a vertically downward arm.
inline Mat4 bone(Vec3 start, Vec3 end, Vec3 normal) {
    const Vec3 y = end - start, z = normalize(normal), x = normalize(cross(y,z));
    Mat4 m = Mat4::translation(start);
    m.m[0] = x.x; m.m[1] = x.y; m.m[2] = x.z;
    m.m[4] = y.x; m.m[5] = y.y; m.m[6] = y.z;
    m.m[8] = z.x; m.m[9] = z.y; m.m[10] = z.z;
    return m;
}

inline Rig solve(const Mat4& sword, float draw, float projX, float projY, float secondHand = 1.f) {
    Rig rig;
    // Lower hand wraps the same hilt from the far side: rotate 180 deg around the blade
    // axis instead of mirroring (a negative scale flips handedness and turns the glove).
    const Mat4 grips[] = {sword, sword * Mat4::translation({0,-.13f,0}) * Mat4::rotY(PI)};
    // One uniform scale about the eye preserves the projection of both blade
    // endpoints, the scabbard and the slash trail, including during extraction.
    for (int i = 0; i < 2; ++i) {
        if (i == 1 && secondHand <= 0.f) continue;
        const Vec3 center = grips[i].point({0,wrist.y,0});
        rig.scale = std::min(rig.scale, reachScale(center, shoulder(i ? -1.f : 1.f)));
    }
    const float s = rig.scale;
    for (int i = 0; i < 2; ++i) {
        const float side = i ? -1.f : 1.f;
        const Vec3 root = shoulder(side);
        const Mat4 grip = Mat4::scale({s,s,s}) * grips[i];
        const float reach = i ? smoothstep(.60f, .94f, draw) * secondHand
                              : smoothstep(0.f, .16f, draw);
        const Vec3 start{side * std::min(.50f, .34f/projX), -.62f/projY - .25f, -.62f};
        // Turn the palm around the handle toward the elbow, limited to 40 degrees.
        // Solve again at the rotated socket so the glove never slips off the grip.
        const Vec3 hint = lerp(start, grip.point(wrist), reach);
        const Vec3 toward = normalize(elbowFor(root, hint, side) - hint);
        const Vec3 tangent = normalize(grip.dir({wrist.z, 0, -wrist.x}));
        const float twist = .70f * dot(tangent, toward) * reach;
        Mat4 hand = grip * Mat4::rotY(twist);
        const Vec3 socket = hand.point(wrist);
        hand = Mat4::translation((start - socket) * (1.f - reach)) * hand;
        const Vec3 joint = hand.point(wrist);
        const Vec3 elbow = elbowFor(root, joint, side);
        const Vec3 normal = cross(elbow - root, joint - elbow);
        rig.arms[i] = {hand, bone(joint, elbow, normal), bone(elbow, root, normal)};
    }
    return rig;
}
}  // namespace ash::sword_grip
