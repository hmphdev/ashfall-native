// CPU-only dump of the engine's actual swing capsules for the 2D swing preview.
// No GL context, no Blender, no assets: g++ -iquote app/src/main/cpp/engine \
//   tools/headless/swing_preview.cpp app/src/main/cpp/engine/combat.cpp -o swing_preview
#include "combat.h"

#include <cstdio>

using namespace ash;

int main() {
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
            const Capsule c = swordPose(f);
            const Vec3 b = c.base - f.feet, t = c.tip - f.feet;
            const char* state = f.current_state == CombatState::WindingUp ? "windup"
                              : f.current_state == CombatState::Active ? "active" : "recovery";
            std::printf("%s %s %d %.5f %.5f %.5f %.5f %.5f %.5f\n",
                        strike == Strike::Light ? "light" : "heavy", state, f.frame,
                        b.x, b.y, b.z, t.x, t.y, t.z);
            CombatInput none;
            advanceCombat(f, none);
        }
    }
    return 0;
}
