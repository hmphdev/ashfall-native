#pragma once
#include "combat.h"

// First-person blade framing. Shared verbatim by Renderer::drawSword and the CPU-only
// swing preview so the preview shows exactly what the player sees, not the world capsule.
namespace ash::viewmodel_map {

struct ViewModelSpan { Vec3 base, axis; float side, low, depth; };
struct SwipeInfo { float lagX = 0, lagY = 0, drop = 0; bool active = false; };
// First-person viewmodel swing, separate from the world hitbox: the world cut crosses the
// eye line mid-swing, which would flip the on-screen blade in one frame. The viewmodel
// follows a clean screen-space arc instead, keyed to the same attack timeline.
struct SwingVisual { int strike = 0; float t = 0.f; float weight = 0.f; };
struct SwingArc { float angle, side, low; };

inline SwingArc swingArc(int strike, float t) {
    // angle in radians in the screen plane: + = up-right, - = down-left.
    const float readyA = .95f, readyS = .32f, readyL = -.28f;
    if (strike == 1) {  // heavy: overhead chop, +85 deg -> -70 deg
        const float cut = smoothstep(.36f, .58f, t), back = smoothstep(.68f, 1.f, t);
        const float a = lerpf(lerpf(readyA, 1.48f, smoothstep(0.f, .36f, t)), -1.90f, cut);
        const float s = lerpf(lerpf(readyS, .18f, smoothstep(0.f, .36f, t)), -.06f, cut);
        const float l = lerpf(lerpf(readyL, -.18f, smoothstep(0.f, .36f, t)), -.56f, cut);
        return {lerpf(a, readyA, back), lerpf(s, readyS, back), lerpf(l, readyL, back)};
    }
    // light: kesa-giri, 45 deg up-right at the shoulder -> 45 deg down-left at the hip.
    const float cut = smoothstep(.34f, .58f, t), back = smoothstep(.68f, 1.f, t);
    const float a = lerpf(lerpf(readyA, .85f, smoothstep(0.f, .34f, t)), -2.30f, cut);
    const float s = lerpf(lerpf(readyS, .36f, smoothstep(0.f, .34f, t)), -.22f, cut);
    const float l = lerpf(lerpf(readyL, -.24f, smoothstep(0.f, .34f, t)), -.60f, cut);
    return {lerpf(a, readyA, back), lerpf(s, readyS, back), lerpf(l, readyL, back)};
}

inline SwipeInfo swipeInfo(Vec3 camPos, Vec3 camRight, const Capsule& blade) {
    SwipeInfo info{0.f, 0.f, 0.f, false};
    if (blade.radius <= 0.f) return info;
    const Vec3 span = blade.tip - blade.base;
    const float len = length(span);
    if (len < 1e-4f) return info;
    const Vec3 rel = blade.base - camPos;
    info.lagX = clampf(dot(rel, camRight) * 1.6f, -.35f, .5f);
    info.lagY = clampf(rel.y * 1.2f, -.4f, .3f);
    info.drop = clampf(-rel.y * 1.4f, 0.f, 1.f);
    info.active = length(rel) < 3.5f;
    return info;
}

inline ViewModelSpan viewModelMap(Vec3 camPos, Vec3 camRight, Vec3 camUp, Vec3 back,
                                  float projX, const Capsule& blade,
                                  const SwingVisual* swing = nullptr) {
    const Vec3 span = blade.tip - blade.base;
    const Vec3 levelBack = normalize(Vec3{back.x, 0, back.z});
    const Vec3 levelRight{levelBack.z, 0, -levelBack.x};
    const Vec3 rel = blade.base - camPos;
    ViewModelSpan vm;
    // True projected world span: no hard floors or stretching on the axis. Those snap the
    // blade direction discontinuously when it crosses the eye line, which reads as a flip
    // instead of a cut. Foreshortening is handled smoothly by depth below.
    vm.axis = Vec3{dot(span, levelRight), span.y, dot(span, levelBack)};
    const float lowCut = smoothstep(.42f, .95f, -vm.axis.y);
    const float highCut = smoothstep(.75f, 1.15f, vm.axis.y);
    const float fwdPull = smoothstep(.55f, 1.20f, std::max(-vm.axis.z, 0.f));
    vm.depth = std::max(1.38f - .40f * dot(rel, levelBack), .76f + std::max(vm.axis.z, 0.f)) +
               .42f * lowCut + .45f * fwdPull;
    vm.side = clampf(.18f + .95f * dot(rel, levelRight) + .08f * highCut, -.30f, .60f * vm.depth / projX);
    vm.low = clampf(-.59f + .85f * (rel.y + .64f) + .08f * lowCut + .14f * highCut, -1.05f, .28f);
    const SwipeInfo sw = swipeInfo(camPos, camRight, blade);
    vm.side += sw.active ? -sw.lagX * .10f : 0.f;
    vm.low += sw.active ? (sw.lagY * .06f - sw.drop * .05f) : 0.f;
    if (swing && swing->weight > 0.f) {
        const SwingArc arc = swingArc(swing->strike, swing->t);
        const float len = length(span);
        const Vec3 want = Vec3{std::cos(arc.angle) * .92f, std::sin(arc.angle) * .92f, -.39f} * len;
        vm.axis = lerp(vm.axis, want, swing->weight);
        vm.side = lerpf(vm.side, arc.side, swing->weight);
        vm.low = lerpf(vm.low, arc.low, swing->weight);
        vm.base = camPos + camRight * vm.side + camUp * vm.low - back * vm.depth;
    } else {
        vm.base = camPos + camRight * vm.side + camUp * vm.low - back * vm.depth;
    }
    return vm;
}

inline Mat4 bladeFrame(Vec3 axis, float settle) {
    const Vec3 ax = normalize(axis);
    const Mat4 base = Mat4::alignY(ax);
    if (settle <= 0.f) return base;
    Vec3 across = cross(ax, Vec3{0, 0, 1});
    const float m = length(across);
    if (m < .06f) return base;
    across *= 1.f / m;
    const Vec3 x0 = base.dir(Vec3{1, 0, 0});
    const float phi = std::atan2(dot(ax, cross(x0, across)), std::max(dot(x0, across), -1.f));
    return base * Mat4::rotY(phi * settle);
}

}  // namespace ash::viewmodel_map
