#pragma once
#include "combat.h"

// First-person blade framing. Shared verbatim by Renderer::drawSword and the CPU-only
// swing preview so the preview shows exactly what the player sees, not the world capsule.
namespace ash::viewmodel_map {

struct ViewModelSpan { Vec3 base, axis; float side, low, depth; };
struct SwipeInfo { float lagX = 0, lagY = 0, drop = 0; bool active = false; };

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
                                  float projX, const Capsule& blade) {
    const Vec3 span = blade.tip - blade.base;
    const Vec3 levelBack = normalize(Vec3{back.x, 0, back.z});
    const Vec3 levelRight{levelBack.z, 0, -levelBack.x};
    const Vec3 rel = blade.base - camPos;
    ViewModelSpan vm;
    vm.axis = Vec3{dot(span, levelRight), span.y, dot(span, levelBack)};
    const float lowCut = smoothstep(.42f, .95f, -vm.axis.y);
    const float highCut = smoothstep(.75f, 1.15f, vm.axis.y);
    // When the world blade points near the eye, its camera-space Z collapses. Keep the
    // viewmodel's screen length instead: minimum axis Z, and roll the foreshortened part
    // into screen X so the cut sweeps across the view rather than into a stub.
    const float len = length(span);
    const float flat = std::sqrt(std::max(0.f, vm.axis.x * vm.axis.x + vm.axis.y * vm.axis.y));
    const float minFlat = .72f * len;
    if (flat < minFlat) {
        const float stretch = minFlat / std::max(flat, 1e-4f);
        vm.axis.x *= stretch;
        vm.axis.y *= stretch;
    }
    vm.axis.z = std::max(vm.axis.z, -.55f * len);
    const float fwdPull = smoothstep(.75f, 1.15f, std::max(-dot(span, levelBack), 0.f));
    vm.depth = std::max(1.38f - .40f * dot(rel, levelBack), .76f + std::max(vm.axis.z, 0.f)) +
               .42f * lowCut + .45f * fwdPull;
    vm.side = clampf(.18f + .95f * dot(rel, levelRight) + .08f * highCut, -.30f, .60f * vm.depth / projX);
    vm.low = clampf(-.59f + .85f * (rel.y + .64f) + .08f * lowCut + .14f * highCut, -1.05f, .28f);
    const SwipeInfo sw = swipeInfo(camPos, camRight, blade);
    vm.side += sw.active ? -sw.lagX * .10f : 0.f;
    vm.low += sw.active ? (sw.lagY * .06f - sw.drop * .05f) : 0.f;
    vm.base = camPos + camRight * vm.side + camUp * vm.low - back * vm.depth;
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
