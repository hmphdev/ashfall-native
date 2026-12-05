#pragma once
#include "../combat.h"
#include "mind.h"

namespace ash::mind {

// Keep one per active duel. None of this state is saved in Mind.
struct MeleeTactics {
    enum class Defense { Ignore, Guard, Parry, Dodge };
    enum class Response { Open, Guard, Parry };

    int planWait = 0, attackWait = 8, feintAt = 0, orbit = 1;
    int feintParryFrames = 0, feintGuardFrames = 0, feintGuardRecent = 0;
    int reaction = 12, tellDelay = 12, tellAge = 0, guardHold = 0, emergencyWait = 0;
    int mashWait = 0;
    bool fleeing = false, panic = false, locking = false;
    bool sawTell = false, answered = false, emergency = false;
    Defense defense = Defense::Ignore;
    float stress = 0.f, skill = 0.f, cunning = 0.f, pressure = 0.f, mistake = .4f;

    float guardHabit = .12f, parryHabit = .05f;
    bool watchingSwing = false;
    int exposure = 0;
    Response response = Response::Open;
    ash::CombatCue exchange = ash::CombatCue::None;
};

struct MeleeIntent {
    ash::CombatInput input{};
    ash::Vec3 movement{};  // Ground-plane world direction; the engine owns speed and navigation.
};

namespace melee_detail {
using S = ash::CombatState;
using D = MeleeTactics::Defense;
using R = MeleeTactics::Response;
constexpr float kDodgeCost = .24f;  // advanceCombat's cost, including windup cancellation

inline float unit(float x) { return clampf(x, 0.f, 1.f); }
inline void tickDown(int& ticks) { if (ticks > 0) --ticks; }

inline void observeResponse(const Mind& mind, MeleeTactics& t, const Combatant& self,
                            const Combatant& player, bool close) {
    const bool winding = self.current_state == S::WindingUp;
    const bool swing = winding || self.current_state == S::Active;
    const CombatCue cue = t.exchange;
    t.exchange = CombatCue::None;
    const bool contact = cue != CombatCue::None && self.hitThisSwing;
    if (winding && !t.watchingSwing && self.strike != Strike::Perilous) {
        t.watchingSwing = true;
        t.exposure = 0;
        t.response = R::Open;
    }
    if (!t.watchingSwing) return;
    // Count each exposed windup once. A resolved cue tells us when to sample, not who parried.
    if (close && (swing || contact)) {
        if (winding) ++t.exposure;
        if (player.current_state == S::Parrying) t.response = R::Parry;
        else if (t.response == R::Open && player.current_state == S::Blocking) t.response = R::Guard;
    }
    if (swing && !self.hitThisSwing) return;
    // Feints can draw a response. Neither a whiff nor an ambiguous break proves an opening.
    if (t.exposure >= 4 && ((contact && cue == CombatCue::Hit) || t.response != R::Open)) {
        const float rate = .13f + .16f * unit((mind.currentIQ() - 70.f) / 60.f);
        t.guardHabit = lerpf(t.guardHabit, t.response == R::Guard ? 1.f : 0.f, rate);
        t.parryHabit = lerpf(t.parryHabit, t.response == R::Parry ? 1.f : 0.f, rate);
    }
    t.watchingSwing = false;
}

inline void replan(const Mind& mind, MeleeTactics& t, const Combatant& self,
                   const Combatant& player, float distance, Rng& rng) {
    CognitiveState st{};
    st.pain = unit(1.f - self.health);
    st.fatigue = unit(1.f - self.stamina);
    const float losing = unit(player.health - self.health);
    const float grit = mind.g.grit, nerves = mind.g.nerves;
    const float danger = .64f * st.pain + .25f * self.posture + .18f * st.fatigue
                       + .20f * losing + .42f * t.stress;
    // High nerves means jittery (low composure); grit steadies the same level of danger.
    st.fear = unit(danger * (.65f + .85f * nerves) - .25f * grit);
    st.morale = -losing;
    t.panic = st.fear > .50f + .10f * grit;
    // Hysteresis: don't turn around as soon as the distance opens up.
    t.fleeing = t.fleeing ? st.fear > .46f
                          : st.fear > .70f + .08f * grit && (self.health < .58f || self.posture > .78f);

    const bool underBlade = distance < 2.55f;
    const Situation situation{mind.know.findSkill("melee") ? "melee" : "war", "",
                              unit(.42f + .56f * danger), underBlade ? .35f : 1.4f};
    const Decision d = mind.g.species ? mind.reason(st, situation)
        : reason(mind.g, mind.dev, st, mind.know, speciesProfile("human"), mind.pers, situation);
    const int iq = mind.currentIQ();
    t.mistake = unit(d.mistakeChance);
    t.skill = unit(.48f * (1.f - t.mistake) + .52f * unit((d.effectiveG - 64.f) / 65.f));
    t.cunning = unit(.34f * unit((iq - 73.f) / 57.f) + .26f * unit(innovation(mind.g))
                   + .23f * mind.pers.machiavellianism + .17f * d.deceptionQuality
                   + .03f * (d.planDepth - 1)) * (1.f - .55f * st.fear);
    t.pressure = grit * unit((107.f - iq) / 36.f);
    // Mind's deliberation latency sets a reflex scale, not literal seconds to block a blade.
    t.reaction = std::clamp(static_cast<int>(7.f + 7.f * d.reactionSeconds - 6.f * t.skill), 7, 21);
    t.planWait = 13 + static_cast<int>(rng.next() * 7.f);
    if (rng.next() < .22f) t.orbit = -t.orbit;
}

inline bool readFeintResponse(MeleeTactics& t, const Combatant& player, bool close) {
    constexpr int confirm = 5;
    const bool guard = close && player.current_state == S::Blocking;
    const bool parry = close && player.current_state == S::Parrying;
    t.feintParryFrames = parry ? std::min(confirm, t.feintParryFrames + 1) : 0;
    tickDown(t.feintGuardRecent);
    if (!guard) t.feintGuardFrames = 0;
    else if (t.feintGuardFrames >= 0) {
        t.feintGuardFrames = std::min(confirm, t.feintGuardFrames + 1);
        if (t.feintGuardFrames == confirm) t.feintGuardRecent = 7;
    }
    return t.feintParryFrames == confirm || t.feintGuardRecent > 0;
}

inline void dodge(MeleeIntent& out, Vec3 dir) {
    out.input.dodge = true;
    out.input.dodgeDirection = dir;
    out.movement = dir;
}
}  // namespace melee_detail

// Call once per combat tick, after poses are updated and before advanceCombat.
inline MeleeIntent meleeThink(Mind& mind, MeleeTactics& t, const ash::Combatant& self,
                              const ash::Combatant& player, ash::Rng& rng) {
    using namespace melee_detail;
    MeleeIntent out{};
    if (self.current_state == S::Dead || player.current_state == S::Dead) return out;

    const Vec3 delta = player.feet - self.feet;
    const Vec3 flat{delta.x, 0.f, delta.z};
    const float distance = length(flat);
    const bool level = std::abs(delta.y) < 1.f;
    const Vec3 toward = distance > .001f ? flat * (1.f / distance)
                                        : Vec3{-std::sin(self.yaw), 0.f, -std::cos(self.yaw)};
    tickDown(t.planWait);
    tickDown(t.guardHold);
    tickDown(t.emergencyWait);
    t.stress *= .992f;
    observeResponse(mind, t, self, player, level && distance < 2.12f);

    if (self.current_state == S::BladeLock) {
        if (!t.locking) {
            t.locking = true;
            t.mashWait = 9 + static_cast<int>(rng.next() * 5.f);
            t.feintAt = t.guardHold = 0;
            t.sawTell = false;
        }
        if (--t.mashWait <= 0) {
            out.input.attack = true;
            // Deliberate taps (at most 4 Hz), slow enough to beat on touch.
            t.mashWait = 15 + static_cast<int>(rng.next() * 4.f + 2.f * (1.f - mind.g.grit));
        }
        return out;
    }
    t.locking = false;
    if (!t.planWait) replan(mind, t, self, player, distance, rng);
    if (t.fleeing) {
        t.feintAt = t.guardHold = 0;
        out.movement = -toward;  // give up the guard and get away as soon as the current move allows
        return out;
    }

    const Vec3 side = Vec3{-toward.z, 0.f, toward.x} * static_cast<float>(t.orbit);
    const bool canAct = self.current_state == S::Idle || self.current_state == S::Blocking;
    const bool canDodge = !self.winded && self.stamina >= kDodgeCost;
    const bool winding = player.current_state == S::WindingUp;
    const bool liveTell = winding || player.current_state == S::Active;
    const bool perilous = liveTell && player.strike == Strike::Perilous;
    const bool dangerRange = level && distance < 2.50f;

    if (!liveTell) t.sawTell = false;
    else if (!t.sawTell && dangerRange) {
        t.sawTell = true;
        t.tellAge = 0;
        t.tellDelay = t.reaction;
        t.answered = false;
        // Roll once per tell; failed defense isn't rerolled every frame.
        const float choice = rng.next();
        const float evade = .19f + .37f * t.skill + .16f * t.cunning;
        if (perilous) t.defense = choice < evade ? D::Dodge : D::Ignore;
        else if (t.panic) t.defense = choice < .37f ? D::Dodge : choice < .65f ? D::Guard : D::Ignore;
        else if (choice < .13f + .41f * t.skill - .12f * t.pressure) t.defense = D::Parry;
        else if (choice < .60f + .25f * t.skill - .33f * t.pressure) t.defense = D::Guard;
        else t.defense = D::Ignore;
        t.emergency = !t.emergencyWait && rng.next() < (t.panic ? .28f : .14f);
    } else if (t.sawTell && t.tellAge < 60) ++t.tellAge;

    if (level && distance < 2.25f && (self.winded || self.stamina < .25f || t.panic))
        out.movement = side * .65f - toward * .65f;
    else if (!level || distance > 1.38f - .25f * t.pressure) out.movement = toward;
    else if (distance < .72f - .30f * t.pressure) out.movement = -toward;
    else out.movement = side * (.82f - .26f * t.pressure) + toward * (.65f * t.pressure);

    if (self.current_state == S::Dodging) {
        out.movement = self.dodgeDirection;
        return out;
    }
    if (self.current_state == S::WindingUp) {
        // A bait is still a real heavy unless the player visibly reacts before the cutoff.
        // advanceCombat pre-increments frame and needs both flags to use the lateral direction.
        if (t.feintAt && self.frame + 1 < attackFrames(self.strike).windup - 3) {
            const bool tookBait = readFeintResponse(t, player, dangerRange);
            if (dangerRange && tookBait && self.frame >= t.feintAt && canDodge) {
                out.input.feint = true;
                dodge(out, side);
                t.feintAt = 0;
            }
        }
        return out;
    }
    t.feintAt = 0;
    if (canAct) tickDown(t.attackWait);

    const bool pending = t.sawTell && !t.answered && dangerRange;
    if (pending && canAct) {
        const int lead = winding ? attackFrames(player.strike).windup - player.frame : -player.frame;
        if (t.tellAge >= t.tellDelay) {
            if (t.defense == D::Dodge && canDodge && lead <= 3 && lead >= -2) {
                dodge(out, side);
                t.answered = true;
                return out;
            }
            if (!perilous && (t.defense == D::Guard || t.defense == D::Parry) && lead <= 6 && lead >= -3) {
                out.input.blockPressed = t.defense == D::Parry && lead <= 4 && self.parryCooldown <= 1;
                // A parry plan can wait for its window; if on cooldown use plain guard.
                if (t.defense == D::Guard || out.input.blockPressed || lead <= 4) {
                    t.guardHold = 17;
                    t.answered = true;
                }
            }
        }
        if (!t.answered && !perilous && t.emergency && t.tellAge >= 7 && lead <= 2 && lead >= -2) {
            t.guardHold = 15;
            t.emergencyWait = 55;
            t.answered = true;
        }
    }
    out.input.block = t.guardHold > 0;
    if (!canAct || out.input.block || self.winded || t.attackWait || !level || distance > 1.58f) return out;
    // Once the tell has registered, don't always challenge it. Gritty brawlers still trade.
    if (t.sawTell && dangerRange && t.tellAge >= t.tellDelay && t.pressure < .48f && t.defense != D::Ignore) return out;
    const Vec3 facing{-std::sin(self.yaw), 0.f, -std::cos(self.yaw)};
    if (dot(facing, toward) < .70f) return out;

    const bool opening = player.frame >= t.reaction &&
        (player.current_state == S::Recovery || player.current_state == S::Staggered);
    const auto& heavyFrames = attackFrames(Strike::Heavy);
    const float heavyReserve = lerpf(.10f, .015f, t.pressure);
    const float lightFloor = attackFrames(Strike::Light).stamina + lerpf(.12f, .015f, t.pressure);
    // Pressure fighters save up for the next heavy rather than spending every refill on a light.
    const float staminaFloor = !opening && !t.panic
        ? lerpf(lightFloor, heavyFrames.stamina + heavyReserve, unit((t.pressure - .30f) / .30f))
        : lightFloor;
    if (self.stamina < staminaFloor) return out;
    t.attackWait = 6 + static_cast<int>(rng.next() * 8.f + 9.f * (1.f - t.pressure));
    if (rng.next() < .33f * t.mistake) return out;  // missed opening, not a perfect loop

    const float guardRead = t.guardHabit + .50f * t.parryHabit;
    const bool roomForHeavy = !opening || player.current_state == S::Staggered ||
        attackFrames(player.strike).recovery - player.frame > heavyFrames.windup;
    const float mixup = t.cunning * (1.f - .65f * t.pressure);
    const float bait = !t.panic && !opening && self.stamina >= heavyFrames.stamina + kDodgeCost + .06f
        ? mixup * (.09f + .62f * t.parryHabit + .22f * t.guardHabit) : 0.f;
    const float peril = !t.panic && !opening && self.stamina >= attackFrames(Strike::Perilous).stamina + .09f
        ? .045f + (.13f + .57f * guardRead) * mixup : 0.f;
    const float heavy = !t.panic && (roomForHeavy || t.pressure > .50f) &&
        self.stamina >= heavyFrames.stamina + heavyReserve
        ? .09f + .26f * t.skill + .62f * t.pressure + (opening ? .23f : 0.f) : 0.f;
    const float choice = rng.next();
    Strike strike = Strike::Light;
    if (choice < bait) {
        strike = Strike::Heavy;
        t.feintAt = 8 + static_cast<int>(rng.next() * 8.f);
        t.feintGuardRecent = t.feintParryFrames = 0;
        // A guard already held before the windup isn't a reaction to the bait.
        t.feintGuardFrames = player.current_state == S::Blocking ? -1 : 0;
    } else if (choice < bait + peril) {
        strike = Strike::Perilous;  // combat owns the full telegraphed windup
    } else if (choice < bait + peril + heavy) {
        strike = Strike::Heavy;
    }
    out.input.attack = true;
    out.input.strike = strike;
    return out;
}

// Call once after a resolved event. Cues do not identify who hit, guarded, or lost a lock.
inline void meleeLearn(Mind&, MeleeTactics& t, ash::CombatCue cue) {
    float alarm;
    switch (cue) {
        case CombatCue::Hit: alarm = .14f; break;
        case CombatCue::Guard: alarm = .05f; break;
        case CombatCue::Deflect: alarm = .09f; break;
        case CombatCue::Break: alarm = .23f; break;
        case CombatCue::Deathblow: alarm = .26f; break;
        case CombatCue::Clash: alarm = .08f; break;
        case CombatCue::Escape: alarm = -.06f; break;
        case CombatCue::None: return;
        default: return;
    }
    t.stress = melee_detail::unit(t.stress + alarm);
    if (t.watchingSwing) t.exchange = cue;
}

}  // namespace ash::mind
