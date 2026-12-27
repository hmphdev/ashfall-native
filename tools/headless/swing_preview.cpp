// CPU-only dump of the exact first-person viewmodel for the swing preview.
// Uses viewmodel_map.h + sword_grip.h verbatim from the engine — no GL, no Blender.
#include "combat.h"
#include "sword_grip.h"
#include "viewmodel_map.h"

#include <cstdio>

using namespace ash;

int main() {
    // Portrait phone framing matching engine.cpp: aspect < 0.9 -> fov 84 deg.
    const float aspect = 0.462f, fovy = 84.f * PI / 180.f;
    const float projX = (1.f / std::tan(fovy * .5f)) / aspect;
    const float projY = 1.f / std::tan(fovy * .5f);
    const Vec3 camRight{1, 0, 0}, camUp{0, 1, 0}, back{0, 0, 1};

    for (Strike strike : {Strike::Light, Strike::Heavy}) {
        Combatant f;
        setCombatPose(f, {2, 0, 3}, 0.f);
        CombatInput in;
        in.attack = true;
        in.strike = strike;
        advanceCombat(f, in);
        const auto& spec = attackFrames(strike);
        const int total = spec.windup + spec.active + spec.recovery;
        for (int i = 0; i < total; ++i) {
            const Capsule blade = swordPose(f);
            const Vec3 camPos = f.feet + Vec3{0, 1.60f, 0};
            const Vec3 b = blade.base - camPos, t = blade.tip - camPos;
            const auto& atk = attackFrames(strike);
            const int off = f.current_state == CombatState::WindingUp ? 0
                          : f.current_state == CombatState::Active ? atk.windup
                                                                  : atk.windup + atk.active;
            const int total = atk.windup + atk.active + atk.recovery;
            const viewmodel_map::SwingVisual sv{
                int(strike), clampf(float(off + f.frame) / float(total), 0.f, 1.f),
                smoothstep(0.f, 3.f, float(off + f.frame)) *
                    smoothstep(0.f, 4.f, float(total - off - f.frame))};
            const viewmodel_map::ViewModelSpan vm = viewmodel_map::viewModelMap(
                camPos, camRight, camUp, back, projX, blade, &sv);
            const Mat4 grip = viewmodel_map::bladeFrame(normalize(vm.axis), 1.f);
            const float second = (f.current_state == CombatState::Active ||
                                  f.current_state == CombatState::WindingUp &&
                                      f.frame >= atk.windup - 4)
                                     ? 0.f
                                     : smoothstep(0.f, 6.f, float(f.frame));
            const sword_grip::Rig rig = sword_grip::solve(
                Mat4::translation({vm.side, vm.low, -vm.depth}) * grip *
                Mat4::scale({1, length(vm.axis), 1}), 1.f, projX, projY, second);
            const char* state = f.current_state == CombatState::WindingUp ? "windup"
                              : f.current_state == CombatState::Active ? "active" : "recovery";
            const float hi = .60f * vm.depth / projX;
            const int hits = (vm.side <= -.30f + .001f || vm.side >= hi - .001f) |
                             ((vm.low <= -1.05f + .001f || vm.low >= .28f - .001f) << 1);
            std::printf("%s %s %d %d %.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f",
                        strike == Strike::Light ? "light" : "heavy", state, f.frame, hits,
                        vm.side, vm.low, vm.depth, vm.axis.x, vm.axis.y, vm.axis.z,
                        b.x, b.y, b.z, second);
            for (int a = 0; a < 2; ++a) {
                const Vec3 wrist = rig.arms[a].hand.point(sword_grip::wrist);
                const Vec3 elbow = rig.arms[a].forearm.point({0, 1, 0});
                const Vec3 shoulder = rig.arms[a].upper.point({0, 1, 0});
                std::printf(" %.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f",
                            shoulder.x, shoulder.y, shoulder.z,
                            elbow.x, elbow.y, elbow.z,
                            wrist.x, wrist.y, wrist.z);
            }
            std::printf("\n");
            CombatInput none;
            advanceCombat(f, none);
        }
    }
    return 0;
}
