#include "combat.h"

namespace ash {
namespace {
constexpr AttackFrames kAttacks[] = {
    {13, 7, 17, .19f, .17f, .23f},
    {25, 9, 27, .29f, .26f, .35f},
    {35, 9, 32, .33f, .31f, .46f},
};
constexpr int kParryFrames = 12, kDodgeFrames = 17, kStaggerFrames = 74, kLockFrames = 68;
constexpr float kDodgeCost = .24f;
using S = CombatState;

float sq(Vec3 v) { return dot(v, v); }
Vec3 heading(float yaw) { return {-std::sin(yaw), 0, -std::cos(yaw)}; }

// Closest points on two finite segments (handles either shrinking to a point).
float segmentDistance2(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3* contact = nullptr) {
    const Vec3 u = b - a, v = d - c, w = a - c;
    const float uu = dot(u, u), vv = dot(v, v), uv = dot(u, v), uw = dot(u, w), vw = dot(v, w);
    constexpr float eps = 1e-7f;
    const float det = uu * vv - uv * uv;
    float s = det > eps ? clampf((uv * vw - uw * vv) / det, 0, 1) : 0;
    float t = vv > eps ? (uv * s + vw) / vv : 0;
    if (t < 0 || t > 1 || vv <= eps) {
        t = clampf(t, 0, 1);
        s = uu > eps ? clampf((t * uv - uw) / uu, 0, 1) : 0;
    }
    const Vec3 p = a + u * s, q = c + v * t;
    if (contact) *contact = (p + q) * .5f;
    return sq(p - q);
}

void enter(Combatant& f, S state) {
    f.current_state = state;
    f.frame = 0;
}
void exhaust(Combatant& f, float cost) {
    f.stamina = std::max(0.f, f.stamina - cost);
    if (f.stamina <= .0001f) f.winded = true;
    f.staminaDelay = 26;
}
void startAttack(Combatant& f, Strike strike) {
    f.strike = strike;
    f.attackYaw = f.yaw;
    f.hitThisSwing = false;
    f.attackBuffer = f.dodgeBuffer = 0;
    exhaust(f, attackFrames(strike).stamina);
    enter(f, S::WindingUp);
}
void startDodge(Combatant& f) {
    f.dodgeBuffer = f.attackBuffer = 0;
    exhaust(f, kDodgeCost);
    enter(f, S::Dodging);
}
void postureDamage(Combatant& f, float amount) {
    f.postureDelay = 56;
    f.posture = std::min(1.f, f.posture + amount * (f.winded ? 1.4f : 1.f));
    if (f.posture >= 1.f) {
        f.attackBuffer = f.dodgeBuffer = 0;
        enter(f, S::Staggered);
    }
}
bool guarded(const Combatant& f, const Combatant& foe) {
    Vec3 delta = foe.feet - f.feet;
    delta.y = 0;
    return dot(heading(f.yaw), delta) >= .10f * length(delta);
}
CombatEvent strikeBody(Combatant& atk, Combatant& def) {
    atk.hitThisSwing = true;
    if (def.current_state == S::Dodging && def.frame >= 1 && def.frame <= 12) return {};
    const auto& spec = attackFrames(atk.strike);
    const bool defend = atk.strike != Strike::Perilous && guarded(def, atk);
    Vec3 at;
    segmentDistance2(atk.weapon_hitbox.base, atk.weapon_hitbox.tip, def.hurtbox.base, def.hurtbox.tip, &at);
    if (defend && def.current_state == S::Parrying) {
        // Keep the full window for tightly timed multi-frame contact; holding turns into ordinary guard.
        enter(atk, S::Recovery);
        postureDamage(atk, atk.strike == Strike::Light ? .36f : .49f);
        return {atk.current_state == S::Staggered ? CombatCue::Break : CombatCue::Deflect, at, 5};
    }
    if (defend && def.current_state == S::Blocking) {
        postureDamage(def, spec.posture);
        return {def.current_state == S::Staggered ? CombatCue::Break : CombatCue::Guard, at, 3};
    }
    if (def.current_state == S::Staggered) {
        def.health = 0;
        enter(def, S::Dead);
        return {CombatCue::Deathblow, at, 5};
    }
    def.health = std::max(0.f, def.health - spec.damage);
    if (def.health <= 0) {
        enter(def, S::Dead);
    } else {
        if (def.current_state == S::WindingUp || def.current_state == S::Active) enter(def, S::Recovery);
        postureDamage(def, spec.posture * .75f);
    }
    return {def.current_state == S::Staggered ? CombatCue::Break : CombatCue::Hit, at, 4};
}

bool bladeClash(const Capsule& ap, const Capsule& ac, const Capsule& bp, const Capsule& bc, Vec3& at) {
    // Check at matching times (intersecting swept volumes alone can lock blades that passed at
    // different times). Pad each interval by its max motion to conservatively cover between samples.
    constexpr int steps = 4;
    const float r = ac.radius + bc.radius + .5f / steps * (
        std::max(length(ac.base - ap.base), length(ac.tip - ap.tip)) +
        std::max(length(bc.base - bp.base), length(bc.tip - bp.tip)));
    for (int i = 0; i < steps; ++i) {
        const float t = (i + .5f) / steps;
        if (segmentDistance2(lerp(ap.base, ac.base, t), lerp(ap.tip, ac.tip, t),
                             lerp(bp.base, bc.base, t), lerp(bp.tip, bc.tip, t), &at) <= r * r) return true;
    }
    return false;
}
}  // namespace

const AttackFrames& attackFrames(Strike strike) { return kAttacks[static_cast<int>(strike)]; }

void setCombatPose(Combatant& f, Vec3 feet, float yaw) {
    f.feet = feet;
    f.yaw = yaw;
    f.hurtbox = {feet + Vec3{0, .43f, 0}, feet + Vec3{0, 1.45f, 0}, .34f};
}

void advanceCombat(Combatant& f, const CombatInput& in) {
    f.frame = std::min(f.frame + 1, 3600);
    if (f.current_state == S::Dead) return;
    f.parryCooldown = std::max(0, f.parryCooldown - 1);
    if (f.current_state == S::BladeLock) {
        if (in.attack) ++f.mash;
        return;
    }
    f.attackBuffer = in.attack ? 10 : std::max(0, f.attackBuffer - 1);
    f.dodgeBuffer = in.dodge ? 8 : std::max(0, f.dodgeBuffer - 1);
    if (in.dodge) {
        Vec3 dir = in.dodgeDirection;
        dir.y = 0;
        f.dodgeDirection = sq(dir) > .01f ? normalize(dir) : -heading(f.yaw);
    }
    const auto& spec = attackFrames(f.strike);
    switch (f.current_state) {
        case S::WindingUp:
            if (in.feint && f.frame < spec.windup - 3 && f.stamina >= kDodgeCost) startDodge(f);
            else if (f.frame >= spec.windup) enter(f, S::Active);
            break;
        case S::Active:
            if (f.frame >= spec.active) enter(f, S::Recovery);
            break;
        case S::Recovery:
            if (f.frame >= spec.recovery) enter(f, S::Idle);
            break;
        case S::Staggered:
            if (f.frame >= kStaggerFrames) { f.posture = .47f; f.postureDelay = 35; enter(f, S::Idle); }
            break;
        case S::Dodging:
            if (f.frame >= kDodgeFrames) enter(f, S::Idle);
            break;
        case S::Parrying:
            if (f.frame >= kParryFrames) enter(f, in.block ? S::Blocking : S::Idle);
            break;
        default: break;
    }
    if (f.current_state == S::Idle || f.current_state == S::Blocking) {
        if (f.dodgeBuffer && !f.winded && f.stamina >= kDodgeCost) startDodge(f);
        else if (in.blockPressed && f.parryCooldown == 0) {
            f.parryCooldown = 22;  // mashing guard leaves a gap; holding it stays useful
            enter(f, S::Parrying);
        } else if (in.block) {
            if (f.current_state != S::Blocking) enter(f, S::Blocking);
        } else if (f.attackBuffer && !f.winded && f.stamina >= attackFrames(in.strike).stamina) startAttack(f, in.strike);
        else if (f.current_state == S::Blocking) enter(f, S::Idle);
    }
    if (f.postureDelay > 0) --f.postureDelay;
    else if (f.current_state != S::Staggered) {
        const float guardBonus = f.current_state == S::Blocking ? 1.35f : 1.f;
        f.posture = std::max(0.f, f.posture - kCombatTick * lerpf(.07f, .23f, f.health) * guardBonus);
    }
    if (f.staminaDelay > 0) --f.staminaDelay;
    else if (f.current_state == S::Idle || f.current_state == S::Blocking || f.current_state == S::Recovery) {
        f.stamina = std::min(1.f, f.stamina + kCombatTick * (f.winded ? .38f : .28f));
        if (f.stamina >= .35f) f.winded = false;
    }
}

float combatMovement(const Combatant& f) {
    switch (f.current_state) {
        case S::Idle: return 1.f;
        case S::Blocking: case S::Parrying: return .44f;
        case S::WindingUp: return .29f;
        case S::Active: return .22f;
        default: return 0.f;
    }
}

Capsule swordPose(const Combatant& f) {
    const bool attack = f.current_state == S::WindingUp || f.current_state == S::Active || f.current_state == S::Recovery;
    const bool heavy = f.strike != Strike::Light;
    const auto& spec = attackFrames(f.strike);
    const float angle = attack ? f.attackYaw : f.yaw;
    const Vec3 fw = heading(angle), right{std::cos(angle), 0, -std::sin(angle)};
    const Vec3 up{0, 1, 0};
    Vec3 hand{.33f, 1.04f, .27f}, dir{.31f, .85f, .35f};
    const Vec3 guardHand{.28f, 1.26f, .53f}, guardDir{-.77f, .65f, .12f};
    const Vec3 beginHand = heavy ? Vec3{.21f, 1.60f, .40f} : Vec3{.35f, 1.21f, .46f};
    const Vec3 endHand = heavy ? Vec3{.13f, .83f, .61f} : Vec3{-.28f, 1.13f, .52f};
    auto swingDir = [heavy](float t) {
        const float a = lerpf(heavy ? 1.23f : 1.20f, heavy ? -.63f : -1.18f, t);
        return heavy ? Vec3{.12f, std::sin(a), std::cos(a)} : Vec3{std::sin(a), .11f, std::cos(a)};
    };
    switch (f.current_state) {
        case S::WindingUp: {
            const float t = smoothstep(0, static_cast<float>(spec.windup), static_cast<float>(f.frame));
            hand = lerp(hand, beginHand, t); dir = lerp(dir, swingDir(0), t); break;
        }
        case S::Active: {
            const float t = static_cast<float>(f.frame) / (spec.active - 1);
            hand = lerp(beginHand, endHand, t); dir = swingDir(t); break;
        }
        case S::Recovery: {
            const float t = smoothstep(0, static_cast<float>(spec.recovery), static_cast<float>(f.frame));
            hand = lerp(endHand, hand, t); dir = lerp(swingDir(1), dir, t); break;
        }
        case S::Parrying: case S::Blocking: hand = guardHand; dir = guardDir; break;
        case S::BladeLock: hand = guardHand + Vec3{0, 0, .15f + .025f * std::sin(f.frame * .65f)}; dir = {-.52f, .70f, .48f}; break;
        case S::Staggered: case S::Dodging: hand = {.35f, .88f, .26f}; dir = {.50f, -.60f, .41f}; break;
        default: break;
    }
    const Vec3 base = f.feet + right * hand.x + up * hand.y + fw * hand.z;
    return {base, base + normalize(right * dir.x + up * dir.y + fw * dir.z) * 1.06f, .10f};
}

bool sweptBladeHits(const Capsule& from, const Capsule& to, const Capsule& target) {
    const float r = to.radius + target.radius;
    // Fixed chain of swept spheres. Pad by half the sample spacing so the sweep also covers
    // blade points between sphere centres, including for a fast translating or rotating blade.
    constexpr int steps = 8;
    const float radius = r + .5f / steps * std::max(length(to.tip - to.base), length(from.tip - from.base));
    for (int i = 0; i <= steps; ++i) {
        const float t = float(i) / steps;
        if (segmentDistance2(lerp(from.base, from.tip, t), lerp(to.base, to.tip, t), target.base, target.tip) <= radius * radius)
            return true;
    }
    return false;
}

CombatEvent resolveCombat(Combatant& a, Combatant& b, bool reachable) {
    const bool activeA = a.current_state == S::Active, activeB = b.current_state == S::Active;
    const Capsule ac = activeA ? swordPose(a) : Capsule{}, bc = activeB ? swordPose(b) : Capsule{};
    const Capsule ap = (a.frame == 0 || a.weapon_hitbox.radius == 0) ? ac : a.weapon_hitbox;
    const Capsule bp = (b.frame == 0 || b.weapon_hitbox.radius == 0) ? bc : b.weapon_hitbox;
    a.weapon_hitbox = ac;
    b.weapon_hitbox = bc;
    if (!reachable) {
        if (a.current_state == S::BladeLock) enter(a, S::Recovery);
        if (b.current_state == S::BladeLock) enter(b, S::Recovery);
        return {};
    }
    const Vec3 at = (a.feet + b.feet) * .5f + Vec3{0, 1.25f, 0};
    if (a.current_state == S::BladeLock && b.current_state == S::BladeLock) {
        const int lead = a.mash - b.mash;
        if (std::abs(lead) < 4 && a.frame < kLockFrames && b.frame < kLockFrames) return {};
        enter(a, S::Recovery);
        enter(b, S::Recovery);
        a.mash = b.mash = 0;
        if (lead == 0) return {CombatCue::Escape, at, 3};
        Combatant& loser = lead > 0 ? b : a;
        postureDamage(loser, .56f);
        return {loser.current_state == S::Staggered ? CombatCue::Break : CombatCue::Clash, at, 4};
    }
    const bool liveA = a.current_state == S::Active && !a.hitThisSwing && b.current_state != S::Dead;
    const bool liveB = b.current_state == S::Active && !b.hitThisSwing && a.current_state != S::Dead;
    Vec3 contact;
    if (liveA && liveB && bladeClash(ap, ac, bp, bc, contact)) {
        enter(a, S::BladeLock); enter(b, S::BladeLock);
        a.weapon_hitbox = b.weapon_hitbox = {};
        a.mash = b.mash = a.attackBuffer = b.attackBuffer = a.dodgeBuffer = b.dodgeBuffer = 0;
        return {CombatCue::Clash, contact, 4};
    }
    const bool hitA = liveA && sweptBladeHits(ap, ac, b.hurtbox);
    const bool hitB = liveB && sweptBladeHits(bp, bc, a.hurtbox);
    CombatEvent event;
    if (hitA) event = strikeBody(a, b);
    // Both contacts were measured before either state changed: simultaneous swings can trade.
    if (hitB) {
        const CombatEvent other = strikeBody(b, a);
        if (other.hitstop >= event.hitstop && other.cue != CombatCue::None) event = other;
    }
    if (a.current_state != S::Active) a.weapon_hitbox = {};
    if (b.current_state != S::Active) b.weapon_hitbox = {};
    return event;
}

void cancelCombat(Combatant& f) {
    if (f.current_state != S::Dead) {
        if (f.current_state == S::Staggered) f.posture = .47f;
        enter(f, S::Idle);
    }
    f.attackBuffer = f.dodgeBuffer = f.mash = 0;
    f.weapon_hitbox = {};
}

}  // namespace ash
