#pragma once
#include "math.h"

namespace ash {

// One combat frame is 1/60 s independent of the display rate.
inline constexpr float kCombatTick = 1.f / 60.f;
enum class CombatState : uint8_t { Idle, WindingUp, Active, Recovery, Blocking, Parrying, Staggered, Dead, Dodging, BladeLock };
// Player equipment, separate from the combat state and attack timings.
enum class SwordEquip : uint8_t { Sheathed, Drawing, Drawn, Sheathing };
struct SwordCarry {
    static constexpr int kTravelTicks = 27;
    SwordEquip state = SwordEquip::Sheathed;
    int ticks = 0;

    void advance(bool toggle, bool canToggle) {
        if (toggle && canToggle) {
            if (state == SwordEquip::Sheathed) state = SwordEquip::Drawing;
            else if (state == SwordEquip::Drawn) state = SwordEquip::Sheathing;
        }
        if (state == SwordEquip::Drawing && ++ticks == kTravelTicks) state = SwordEquip::Drawn;
        if (state == SwordEquip::Sheathing && --ticks == 0) state = SwordEquip::Sheathed;
    }
    bool ready() const { return state == SwordEquip::Drawn; }
    float progress() const { return static_cast<float>(ticks) / kTravelTicks; }
};
enum class Strike : uint8_t { Light, Heavy, Perilous };
enum class CombatCue : uint8_t { None, Hit, Guard, Deflect, Break, Deathblow, Clash, Escape };
struct Capsule { Vec3 base{}, tip{}; float radius = 0.f; };
struct AttackFrames {
    int windup, active, recovery;
    float stamina, damage, posture;
};
const AttackFrames& attackFrames(Strike strike);

// In fighter space (+X sword side, +Z forward). Yaw/pitch are blade angles in radians;
// the body channels are weight on the lead foot, shoulder turn, and knee compression.
struct DuelPose {
    Vec3 guard{.31f, 1.32f, .28f};  // blade root at shoulder height, just above the fist
    float yaw = .56f, pitch = .78f;
    float weight = 0.f, twist = -.13f, crouch = .12f;
};

struct Combatant {
    DuelPose entryPose{};  // capture on transition so a feint/parry recovers from the actual contact pose
    float health = 1, posture = 0, stamina = 1;
    CombatState current_state = CombatState::Idle;
    Capsule weapon_hitbox{}, hurtbox{};
    Vec3 feet{}, dodgeDirection{};
    float yaw = 0, attackYaw = 0;
    Strike strike = Strike::Light;
    int frame = 0, postureDelay = 0, staminaDelay = 0, parryCooldown = 0;
    int attackBuffer = 0, dodgeBuffer = 0, mash = 0;
    bool winded = false, hitThisSwing = false;
    bool finishedSwing = false;  // recovery may instead start from a parry, hit, or blade lock
    // slash-echo history: the last kTrailSamples blade spans, young[0] newest. resolveCombat
    // pushes while a swing is live; advanceCombat ages/fades it outside the strike.
    static constexpr int kTrailSamples = 8;
    Capsule trail[kTrailSamples]{};
    float trailAge[kTrailSamples]{};
};
struct CombatInput {
    bool attack = false, block = false, blockPressed = false, dodge = false, feint = false;
    Strike strike = Strike::Light;
    Vec3 dodgeDirection{};
};
struct CombatEvent {
    CombatCue cue = CombatCue::None;
    Vec3 at{};
    int hitstop = 0;
};

// Baked attack clip frame (tools/assets/blender_combat.py). loc[] follows assets.h RigSlot order
// (15 humanoid slots; slot 16/extra untouched), each a pure world rotation in character space
// under evalRig's contract; root is the hips offset in character space (applied through the
// body matrix); blade is the sword capsule in fighter space (x mirrored), ready for
// swordPose's [right|up|fw] basis — hitboxes, enemy render and the first-person viewmodel all
// follow the baked cut.
struct CombatClipFrame {
    Mat4 loc[16];
    Vec3 root{};
    Vec3 bladeBase{}, bladeTip{};
};
// phase: 0 windup, 1 active, 2 recovery. False when the strike has no baked clip or the
// frame is out of range.
bool combatClipFrame(Strike strike, int phase, int frame, CombatClipFrame& out);
int combatClipPhase(const Combatant& fighter);
// The body/blade facing the state machine commits to (attackYaw while swinging). Also the
// body yaw a playing clip should render under, so the rig and the blade agree.
float combatFacing(const Combatant& fighter);

// At most one opponent per duel; movement and obstacle checks are owned by the engine. Call advance
// once per fighter then resolve for the pair. `reachable` is the engine's wall/terrain gate.
void advanceCombat(Combatant& fighter, const CombatInput& input);
CombatEvent resolveCombat(Combatant& a, Combatant& b, bool reachable = true);
void cancelCombat(Combatant& fighter);
float combatMovement(const Combatant& fighter);
DuelPose duelPose(const Combatant& fighter);
Capsule swordPose(const Combatant& fighter);  // shared by collision and the world-space blades
bool sweptBladeHits(const Capsule& from, const Capsule& to, const Capsule& target);
void setCombatPose(Combatant& fighter, Vec3 feet, float yaw);

}  // namespace ash
