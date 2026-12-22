#include "combat.h"
#include "mind/melee.h"

#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <iostream>

namespace {
using namespace ash;
using State = CombatState;
using Cue = CombatCue;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::cerr << __func__ << ':' << __LINE__ << ": " << #expr << '\n'; \
        std::exit(EXIT_FAILURE); \
    } \
} while (false)

bool near(float actual, float expected) { return std::abs(actual - expected) < .00001f; }

CombatInput attack(Strike strike = Strike::Light) {
    CombatInput in;
    in.attack = true;
    in.strike = strike;
    return in;
}

CombatInput guard(bool pressed = false) {
    CombatInput in;
    in.block = true;
    in.blockPressed = pressed;
    return in;
}

CombatInput dodge() {
    CombatInput in;
    in.dodge = true;
    in.dodgeDirection = {3, 4, 0};  // Only the horizontal direction survives.
    return in;
}

struct Duel {
    Combatant a, b;

    explicit Duel(float distance = .8f) {
        setCombatPose(a, {}, 0.f);
        setCombatPose(b, {0, 0, -distance}, PI);
    }

    CombatEvent tick(CombatInput inA = {}, CombatInput inB = {}, bool reachable = true) {
        advanceCombat(a, inA);
        advanceCombat(b, inB);
        return resolveCombat(a, b, reachable);
    }
};

// Stage a fresh attack one tick before the centered part of its swing. At the next
// tick both the light slash and the overhead blade reach the other capsule.
void beforeContact(Combatant& f, Strike strike = Strike::Light) {
    const auto& spec = attackFrames(strike);
    advanceCombat(f, attack(strike));
    for (int i = 1; i < spec.windup + spec.active / 2; ++i) advanceCombat(f, {});
    CHECK(f.current_state == State::Active && f.frame == spec.active / 2 - 1);
}

void swordEquipTiming() {
    SwordCarry carry;
    CHECK(carry.state == SwordEquip::Sheathed && !carry.ready() && near(carry.progress(), 0.f));
    carry.advance(true, false);  // not allowed to toggle mid-attack
    CHECK(carry.state == SwordEquip::Sheathed);
    carry.advance(true, true);
    for (int i = 1; i < SwordCarry::kTravelTicks; ++i) {
        CHECK(carry.state == SwordEquip::Drawing && !carry.ready());
        CHECK(near(carry.progress(), float(i) / SwordCarry::kTravelTicks));
        carry.advance(true, true);  // extra taps don't interrupt the draw
    }
    CHECK(carry.state == SwordEquip::Drawn && carry.ready() && near(carry.progress(), 1.f));
    carry.advance(true, false);
    CHECK(carry.ready());
    carry.advance(true, true);
    for (int i = SwordCarry::kTravelTicks - 1; i > 0; --i) {
        CHECK(carry.state == SwordEquip::Sheathing && !carry.ready());
        CHECK(near(carry.progress(), float(i) / SwordCarry::kTravelTicks));
        carry.advance(false, true);
    }
    CHECK(carry.state == SwordEquip::Sheathed && !carry.ready() && near(carry.progress(), 0.f));
}

void attackTiming() {
    for (Strike strike : {Strike::Light, Strike::Heavy, Strike::Perilous}) {
        Combatant fighter;
        const auto& spec = attackFrames(strike);
        advanceCombat(fighter, attack(strike));
        CHECK(fighter.current_state == State::WindingUp && fighter.frame == 0);
        CHECK(near(fighter.stamina, 1.f - spec.stamina));
        for (int i = 1; i < spec.windup; ++i) {
            advanceCombat(fighter, {});
            CHECK(fighter.current_state == State::WindingUp && fighter.frame == i);
        }
        advanceCombat(fighter, {});
        CHECK(fighter.current_state == State::Active && fighter.frame == 0);
        for (int i = 1; i < spec.active; ++i) {
            advanceCombat(fighter, {});
            CHECK(fighter.current_state == State::Active && fighter.frame == i);
        }
        advanceCombat(fighter, {});
        CHECK(fighter.current_state == State::Recovery && fighter.frame == 0);
        CHECK(near(combatMovement(fighter), 0.f));
        for (int i = 1; i < spec.recovery - 1; ++i) {
            CombatInput in = i == 1 ? dodge() : CombatInput{};
            in.block = in.blockPressed = i == 1;
            advanceCombat(fighter, in);
            CHECK(fighter.current_state == State::Recovery && fighter.frame == i);
        }
        // The late attack can buffer, but can't start a tick early. The early dodge expires.
        Combatant unbuffered = fighter;
        advanceCombat(unbuffered, {});
        advanceCombat(unbuffered, {});
        CHECK(unbuffered.current_state == State::Idle && unbuffered.frame == 0);
        advanceCombat(fighter, attack());
        CHECK(fighter.current_state == State::Recovery && fighter.frame == spec.recovery - 1);
        advanceCombat(fighter, {});
        CHECK(fighter.current_state == State::WindingUp && fighter.frame == 0);
    }
}

void animationClips() {
    DuelPose chambers[3];
    for (Strike strike : {Strike::Light, Strike::Heavy, Strike::Perilous}) {
        Combatant f;
        setCombatPose(f, {13, 4, -8}, .55f);
        const Capsule ready = swordPose(f);
        advanceCombat(f, attack(strike));
        const auto& spec = attackFrames(strike);
        Capsule previous = ready;
        // Same keyed path as collision; no teleport at wind-up/active/recovery boundaries.
        for (int i = 0; i <= spec.windup + spec.active + spec.recovery; ++i) {
            const Capsule blade = swordPose(f);
            CHECK(near(length(blade.tip - blade.base), 1.28f));
            // Only the windup entry must be seamless: the active->recovery boundary
            // carries the follow-through's travel by design (wrist lag lands the
            // floor-touch in the first recovery frames).
            if (f.frame == 0 && f.current_state == State::WindingUp) {
                CHECK(length(blade.tip - previous.tip) < .01f);
                CHECK(length(blade.base - previous.base) < .01f);
            }
            if (i == spec.windup) chambers[static_cast<int>(strike)] = duelPose(f);
            previous = blade;
            advanceCombat(f, {});
        }
        CHECK(length(ready.tip - swordPose(f).tip) < .001f);
    }
    CHECK(chambers[1].guard.y > chambers[0].guard.y + .25f);
    CHECK(chambers[0].guard.y > chambers[2].guard.y + .25f);

    Duel clash(1.4f);
    // Stage one tick deeper than beforeContact: under the ease-in snap retime the
    // mirrored blades cross paths a frame later, and a tick earlier they trade hits.
    {
        const auto& spec = attackFrames(Strike::Light);
        advanceCombat(clash.a, attack()); advanceCombat(clash.b, attack());
        for (int i = 1; i < spec.windup + spec.active / 2 + 1; ++i) {
            advanceCombat(clash.a, {}); advanceCombat(clash.b, {});
        }
        CHECK(clash.a.current_state == State::Active && clash.a.frame == spec.active / 2);
    }
    // Turn the camera mid-cut. On clash the blade must freeze at the contact pose,
    // not pop onto the new facing or jump straight to the eventual blade-lock stance.
    setCombatPose(clash.a, clash.a.feet, .74f);
    advanceCombat(clash.a, {}); advanceCombat(clash.b, {});
    const Capsule atContact = swordPose(clash.a);
    CHECK(resolveCombat(clash.a, clash.b).cue == Cue::Clash);
    CHECK(length(swordPose(clash.a).tip - atContact.tip) < .001f);
    CHECK(length(swordPose(clash.a).base - atContact.base) < .001f);
}

void lightSwingCarriesToFloor() {
    const auto& timing = attackFrames(Strike::Light);
    CombatClipFrame chamber, contact, floor, settled, lift;
    CHECK(combatClipFrame(Strike::Light, 1, 0, chamber));
    CHECK(combatClipFrame(Strike::Light, 1, timing.active / 2, contact));
    CHECK(combatClipFrame(Strike::Light, 1, timing.active - 1, floor));
    CHECK(combatClipFrame(Strike::Light, 2, 2, settled));
    CHECK(combatClipFrame(Strike::Light, 2, 6, lift));
    CHECK(chamber.bladeTip.y > 2.2f && chamber.bladeTip.x > .75f);
    CHECK(contact.bladeTip.y > 1.f && contact.bladeTip.z > 1.4f);
    CHECK(floor.bladeTip.x < -.6f && floor.bladeTip.y >= 0.f && floor.bladeTip.y < .08f);
    CHECK(floor.root.y < chamber.root.y - .08f);
    CHECK(settled.bladeTip.y >= 0.f && settled.bladeTip.y < .08f);
    CHECK(lift.bladeBase.y > settled.bladeBase.y + .20f && lift.bladeTip.y < .50f);
}

void deflectAndGuard() {
    Duel parry;
    beforeContact(parry.a);
    Combatant unopposed = parry.a;
    advanceCombat(unopposed, {});
    CHECK(parry.tick({}, guard(true)).cue == Cue::Deflect);
    CHECK(length(swordPose(parry.a).tip - swordPose(unopposed).tip) < .001f);
    CHECK(parry.b.current_state == State::Parrying && parry.b.frame == 0);
    CHECK(near(parry.b.health, 1.f) && near(parry.b.posture, 0.f));
    CHECK(parry.a.current_state == State::Recovery && parry.a.frame == 0);
    CHECK(parry.a.posture > 0.f && near(parry.a.health, 1.f));
    for (int i = 1; i < 12; ++i) {
        parry.tick({}, guard());
        CHECK(parry.b.current_state == State::Parrying && parry.b.frame == i);
    }
    parry.tick({}, guard());
    CHECK(parry.b.current_state == State::Blocking && parry.b.frame == 0);
    for (int i = 13; i < 22; ++i) {
        parry.tick({}, guard(true));
        CHECK(parry.b.current_state == State::Blocking);
    }
    parry.tick({}, guard(true));
    CHECK(parry.b.current_state == State::Parrying && parry.b.frame == 0);

    Duel block;
    beforeContact(block.a);
    CHECK(block.tick({}, guard()).cue == Cue::Guard);
    CHECK(block.b.current_state == State::Blocking && near(block.b.health, 1.f));
    const float posture = attackFrames(Strike::Light).posture;
    CHECK(near(block.b.posture, posture) && near(block.a.posture, 0.f));
    CHECK(block.a.current_state == State::Active && block.a.hitThisSwing);
    CHECK(block.tick({}, guard()).cue == Cue::None);
    CHECK(near(block.b.posture, posture));  // One contact per swing, even while blades overlap.
}

void breakAndDeathblow() {
    Duel duel;
    duel.b.posture = .9f;
    beforeContact(duel.a);
    CHECK(duel.tick({}, guard()).cue == Cue::Break);
    CHECK(duel.b.current_state == State::Staggered && duel.b.frame == 0);
    CHECK(near(duel.b.posture, 1.f) && near(duel.b.health, 1.f));

    const auto& spec = attackFrames(Strike::Light);
    for (int i = 0; i < spec.active + spec.recovery && duel.a.current_state != State::Idle; ++i) {
        CHECK(duel.tick({}, guard(true)).cue == Cue::None);
        CHECK(duel.b.current_state == State::Staggered);
    }
    CHECK(duel.a.current_state == State::Idle);
    CombatEvent event = duel.tick(attack(), guard(true));
    for (int i = 0; i < spec.windup + spec.active && event.cue == Cue::None; ++i)
        event = duel.tick({}, guard(true));
    CHECK(event.cue == Cue::Deathblow);
    CHECK(duel.b.current_state == State::Dead && near(duel.b.health, 0.f));
    CHECK(duel.tick({}, attack()).cue == Cue::None);
    CHECK(duel.b.current_state == State::Dead);
}

void perilousBypassesDefense() {
    const auto& spec = attackFrames(Strike::Perilous);
    for (bool parry : {false, true}) {
        Duel duel;
        beforeContact(duel.a, Strike::Perilous);
        CHECK(duel.tick({}, guard(parry)).cue == Cue::Hit);
        CHECK(duel.b.current_state == (parry ? State::Parrying : State::Blocking));
        CHECK(near(duel.b.health, 1.f - spec.damage));
        CHECK(near(duel.b.posture, spec.posture * .75f) && near(duel.a.posture, 0.f));
    }
}

void sweptContact() {
    Duel duel;
    setCombatPose(duel.a, {-3, 0, 0}, 0.f);
    beforeContact(duel.a);
    CHECK(duel.tick().cue == Cue::None);
    const Capsule from = duel.a.weapon_hitbox;
    setCombatPose(duel.a, {3, 0, 0}, 0.f);
    CHECK(duel.tick().cue == Cue::Hit);
    const Capsule to = duel.a.weapon_hitbox;
    CHECK(!sweptBladeHits(from, from, duel.b.hurtbox));
    CHECK(!sweptBladeHits(to, to, duel.b.hurtbox));
    CHECK(near(duel.b.health, 1.f - attackFrames(Strike::Light).damage));

    // The same sweep misses a target well behind the blade.
    Duel miss;
    setCombatPose(miss.b, {0, 0, -2.8f}, PI);
    CHECK(!sweptBladeHits(from, to, miss.b.hurtbox));
}

void staminaAndWindedGuard() {
    const auto& spec = attackFrames(Strike::Light);
    Duel exhausted;
    exhausted.b.stamina = spec.stamina - .01f;
    advanceCombat(exhausted.b, attack());
    CHECK(exhausted.b.current_state == State::Idle && !exhausted.b.winded);
    exhausted.b.stamina = spec.stamina;
    advanceCombat(exhausted.b, attack());
    CHECK(exhausted.b.current_state == State::WindingUp);
    CHECK(near(exhausted.b.stamina, 0.f) && exhausted.b.winded);
    for (int i = 0; i < spec.windup + spec.active + spec.recovery; ++i)
        advanceCombat(exhausted.b, {});
    CHECK(exhausted.b.current_state == State::Idle && exhausted.b.winded);
    for (int i = 0; i < 120 && exhausted.b.stamina < .25f; ++i) advanceCombat(exhausted.b, {});
    CHECK(exhausted.b.stamina >= .25f && exhausted.b.winded);
    for (CombatInput in : {attack(), dodge()}) {
        Combatant fighter = exhausted.b;
        advanceCombat(fighter, in);
        CHECK(fighter.current_state == State::Idle);
    }
    Combatant recovered = exhausted.b;
    for (int i = 0; i < 120 && recovered.winded; ++i) advanceCombat(recovered, {});
    CHECK(!recovered.winded && recovered.stamina >= .35f);
    advanceCombat(recovered, dodge());
    CHECK(recovered.current_state == State::Dodging);

    Duel fresh;
    fresh.b.posture = exhausted.b.posture = .73f;
    beforeContact(fresh.a);
    beforeContact(exhausted.a);
    CHECK(fresh.tick({}, guard()).cue == Cue::Guard);
    CHECK(exhausted.tick({}, guard()).cue == Cue::Break);
    CHECK(fresh.b.current_state == State::Blocking && exhausted.b.current_state == State::Staggered);
    CHECK(near(exhausted.b.health, 1.f) && near(exhausted.b.posture, 1.f));
}

void simultaneousBladeContact() {
    for (Strike overhead : {Strike::Heavy, Strike::Perilous}) {
        Duel duel(1.4f);
        setCombatPose(duel.b, {.22f, 0, -1.4f}, PI);
        beforeContact(duel.a);
        beforeContact(duel.b, overhead);
        // A perilous strike bypasses defense, but a live blade can still clash with it.
        CHECK(duel.tick().cue == Cue::Clash);
        CHECK(duel.a.current_state == State::BladeLock && duel.b.current_state == State::BladeLock);
        CHECK(near(duel.a.health, 1.f) && near(duel.b.health, 1.f));
    }
}

Duel lockedDuel() {
    // Mirror two centered light swings so the blades intersect before any hit is applied.
    // Staged one tick into the snap (see animationClips): the retimed cut crosses later.
    Duel duel(1.4f);
    {
        const auto& spec = attackFrames(Strike::Light);
        advanceCombat(duel.a, attack()); advanceCombat(duel.b, attack());
        for (int i = 1; i < spec.windup + spec.active / 2 + 1; ++i) {
            advanceCombat(duel.a, {}); advanceCombat(duel.b, {});
        }
    }
    CHECK(duel.tick().cue == Cue::Clash);
    CHECK(duel.a.current_state == State::BladeLock && duel.b.current_state == State::BladeLock);
    CHECK(near(duel.a.health, 1.f) && near(duel.b.health, 1.f));
    CHECK(duel.a.mash == 0 && duel.b.mash == 0);
    return duel;
}

void fairBladeLocks() {
    for (bool aWins : {false, true}) {
        Duel duel = lockedDuel();
        CHECK(duel.tick(attack(), attack()).cue == Cue::None);
        for (int lead = 1; lead <= 4; ++lead) {
            auto event = duel.tick(aWins ? attack() : CombatInput{}, aWins ? CombatInput{} : attack());
            CHECK(event.cue == (lead < 4 ? Cue::None : Cue::Clash));
            if (lead < 4) {
                CHECK(duel.a.current_state == State::BladeLock && duel.b.current_state == State::BladeLock);
                CHECK(duel.a.mash - duel.b.mash == (aWins ? lead : -lead));
            }
        }
        CHECK(duel.a.current_state == State::Recovery && duel.b.current_state == State::Recovery);
        CHECK(duel.a.mash == 0 && duel.b.mash == 0);
        CHECK(near(duel.a.posture, aWins ? 0.f : .56f));
        CHECK(near(duel.b.posture, aWins ? .56f : 0.f));
        CHECK(near(duel.a.health, 1.f) && near(duel.b.health, 1.f));
    }

    Duel even = lockedDuel();
    for (int i = 1; i <= 68; ++i) {
        const CombatInput mash = i % 2 ? attack() : CombatInput{};
        CHECK(even.tick(mash, mash).cue == (i < 68 ? Cue::None : Cue::Escape));
        if (i < 68)
            CHECK(even.a.current_state == State::BladeLock && even.b.current_state == State::BladeLock);
    }
    CHECK(even.a.current_state == State::Recovery && even.b.current_state == State::Recovery);
    CHECK(even.a.mash == 0 && even.b.mash == 0);
    CHECK(near(even.a.posture, 0.f) && near(even.b.posture, 0.f));
}

void dodgeWindow() {
    for (int frame : {0, 1, 12, 13}) {
        Duel duel;
        beforeContact(duel.a);
        if (frame > 0) {
            advanceCombat(duel.b, dodge());
            for (int i = 1; i < frame; ++i) advanceCombat(duel.b, {});
        }
        const bool invulnerable = frame >= 1 && frame <= 12;
        CHECK(duel.tick({}, frame == 0 ? dodge() : CombatInput{}).cue == (invulnerable ? Cue::None : Cue::Hit));
        CHECK(duel.b.current_state == State::Dodging && duel.b.frame == frame);
        CHECK(near(duel.b.stamina, .76f));
        CHECK(near(duel.b.dodgeDirection.x, 1.f) && near(duel.b.dodgeDirection.y, 0.f));
        CHECK(near(duel.b.health, invulnerable ? 1.f : 1.f - attackFrames(Strike::Light).damage));
        CHECK(duel.a.hitThisSwing);
        if (frame == 12) {
            CHECK(duel.tick().cue == Cue::None);  // A dodged contact still consumes the swing.
            CHECK(duel.b.frame == 13 && near(duel.b.health, 1.f));
        }
        for (int i = duel.b.frame + 1; i <= 16; ++i) {
            advanceCombat(duel.b, {});
            CHECK(duel.b.current_state == State::Dodging && duel.b.frame == i);
        }
        advanceCombat(duel.b, {});
        CHECK(duel.b.current_state == State::Idle && duel.b.frame == 0);
    }
}

void wallGate() {
    Duel duel;
    beforeContact(duel.a);
    CHECK(duel.tick({}, {}, false).cue == Cue::None);
    CHECK(sweptBladeHits(duel.a.weapon_hitbox, duel.a.weapon_hitbox, duel.b.hurtbox));
    CHECK(near(duel.b.health, 1.f) && near(duel.b.posture, 0.f) && !duel.a.hitThisSwing);
    CHECK(duel.tick().cue == Cue::Hit);  // Opening the path doesn't require a new swing.

    Duel blocked(1.4f);
    beforeContact(blocked.a);
    beforeContact(blocked.b);
    CHECK(blocked.tick({}, {}, false).cue == Cue::None);
    CHECK(blocked.a.current_state == State::Active && blocked.b.current_state == State::Active);
    CHECK(!blocked.a.hitThisSwing && !blocked.b.hitThisSwing);

    Duel locked = lockedDuel();
    CHECK(locked.tick(attack(), {}, false).cue == Cue::None);
    CHECK(locked.a.current_state == State::Recovery && locked.b.current_state == State::Recovery);
    CHECK(near(locked.a.posture, 0.f) && near(locked.b.posture, 0.f));
}

void meleeLockPacing() {
    Duel duel = lockedDuel();
    mind::Mind npc{};
    mind::MeleeTactics tactics;
    Rng rng(123);
    int previousTap = 0;
    for (int i = 1; i <= 55; ++i) {
        const auto intent = mind::meleeThink(npc, tactics, duel.a, duel.b, rng);
        if (intent.input.attack) {
            const int gap = i - previousTap;
            CHECK(previousTap == 0 ? gap >= 9 && gap <= 13 : gap >= 15 && gap <= 20);
            previousTap = i;
        }
        CHECK(duel.tick(intent.input, intent.input).cue == Cue::None);
        CHECK(duel.a.mash == duel.b.mash);
    }
    CHECK(duel.a.mash >= 3 && duel.a.mash <= 4);
    CHECK(duel.a.current_state == State::BladeLock && duel.b.current_state == State::BladeLock);
}

void panicDropsGuard() {
    Duel duel;
    setCombatPose(duel.a, {}, 0.f);
    mind::Mind npc{};
    npc.g.nerves = .95f;
    npc.g.grit = .05f;
    mind::MeleeTactics tactics;
    Rng rng(123);
    duel.a.health = .17f;
    duel.a.posture = .85f;
    duel.a.stamina = .25f;
    advanceCombat(duel.a, guard());
    tactics.guardHold = 17;
    const auto intent = mind::meleeThink(npc, tactics, duel.a, duel.b, rng);
    CHECK(tactics.fleeing && !intent.input.block && !intent.input.attack);
    CHECK(dot(intent.movement, duel.b.feet - duel.a.feet) < 0.f);
    advanceCombat(duel.a, intent.input);
    CHECK(duel.a.current_state == State::Idle);
}

void meleeFeintTiming() {
    for (int scenario = 0; scenario < 3; ++scenario) {
        const bool late = scenario == 1;
        const bool tookBait = scenario < 2;
        Duel duel;
        mind::Mind npc{};
        mind::MeleeTactics tactics;
        Rng rng(123);
        const auto& spec = attackFrames(Strike::Heavy);
        tactics.planWait = 20;
        tactics.feintAt = spec.windup - 5;
        advanceCombat(duel.a, attack(Strike::Heavy));
        for (int i = 0; i < tactics.feintAt + static_cast<int>(late); ++i) advanceCombat(duel.a, {});
        if (tookBait) {
            duel.b.current_state = State::Parrying;
            tactics.feintParryFrames = 4;  // four prior ticks of visible commitment
        }
        const auto intent = mind::meleeThink(npc, tactics, duel.a, duel.b, rng);
        const bool cancels = tookBait && !late;
        CHECK(intent.input.feint == cancels && intent.input.dodge == cancels);
        CHECK(duel.tick(intent.input).cue == Cue::None);
        if (!cancels) {
            CHECK(duel.a.current_state == State::WindingUp && duel.a.frame == spec.windup - (late ? 3 : 4));
        } else {
            CHECK(duel.a.current_state == State::Dodging && duel.a.frame == 0);
            CHECK(near(duel.a.stamina, 1.f - spec.stamina - .24f));
            CHECK(near(duel.a.dodgeDirection.x, 1.f) && near(duel.a.dodgeDirection.z, 0.f));
        }
    }
}
// Baked attack clips (tools/assets/blender_combat.py): the data is engine-ready, and the blade
// hand-off at both ends of the clip matches the procedural DuelPose capsule.
void bakedClip() {
    CombatClipFrame frame;
    CHECK(combatClipFrame(Strike::Perilous, 0, 0, frame) == false);  // perilous is not baked
    CHECK(combatClipFrame(Strike::Light, 0, 13, frame) == false);  // past the windup
    CHECK(combatClipFrame(Strike::Light, 3, 0, frame) == false);   // bad phase

    for (Strike strike : {Strike::Light, Strike::Heavy}) {
    CHECK(combatClipFrame(strike, 0, 0, frame));
    // every slot is a rotation (unit columns) with no NaNs, for every baked frame
    const int phases[3] = {0, 1, 2};
    for (int phase : phases) {
        const auto& spec = attackFrames(strike);
        const int frames = phase == 0 ? spec.windup : phase == 1 ? spec.active : spec.recovery;
        for (int f = 0; f < frames; ++f) {
            CHECK(combatClipFrame(strike, phase, f, frame));
            for (int s = 0; s < 15; ++s) {
                for (int c = 0; c < 3; ++c) {
                    const float x = frame.loc[s].m[c * 4], y = frame.loc[s].m[c * 4 + 1], z = frame.loc[s].m[c * 4 + 2];
                    const float len = std::sqrt(x * x + y * y + z * z);
                    CHECK(std::abs(len - 1.f) < .002f);
                    CHECK(std::abs(frame.loc[s].m[c * 4 + 3]) < 1e-5f);  // pure rotation
                }
            }
            const float bladeLen = length(frame.bladeTip - frame.bladeBase);
            CHECK(std::abs(bladeLen - 1.28f) < .01f);
        }
    }

    // clip hand-off: recovery's last frame reproduces the procedural ready{} blade
    Combatant f;
    setCombatPose(f, {2, 0, 3}, .7f);
    f.strike = strike;
    f.current_state = State::Recovery;
    f.finishedSwing = true;
    f.frame = attackFrames(strike).recovery - 1;
    const Capsule out = swordPose(f);
    f.current_state = State::Idle;
    f.frame = 0;
    const Capsule idle = swordPose(f);
    CHECK(std::abs(out.base.x - idle.base.x) < .03f && std::abs(out.base.y - idle.base.y) < .03f &&
          std::abs(out.base.z - idle.base.z) < .03f);
    CHECK(std::abs(out.tip.x - idle.tip.x) < .05f && std::abs(out.tip.y - idle.tip.y) < .05f &&
          std::abs(out.tip.z - idle.tip.z) < .05f);

    // active frames are pure clip: the swept capsule is exactly the baked blade
    f.current_state = State::Active;
    f.frame = 3;
    CombatClipFrame mid;
    CHECK(combatClipFrame(strike, 1, 3, mid));
    const Capsule active = swordPose(f);
    // fighter space -> world with the facing basis swordPose uses
    const float a = combatFacing(f);
    const Vec3 fw{-std::sin(a), 0, -std::cos(a)}, right{std::cos(a), 0, -std::sin(a)};
    const Vec3 wantBase = f.feet + right * mid.bladeBase.x + Vec3{0, mid.bladeBase.y, 0} + fw * mid.bladeBase.z;
    const Vec3 wantTip = f.feet + right * mid.bladeTip.x + Vec3{0, mid.bladeTip.y, 0} + fw * mid.bladeTip.z;
    CHECK(std::abs(active.base.x - wantBase.x) < .001f && std::abs(active.base.y - wantBase.y) < .001f);
    CHECK(std::abs(active.tip.z - wantTip.z) < .001f);
    // the cut reaches forward past the idle guard
    CHECK(wantTip.z * (mid.bladeTip.z) >= 0.f);

    // entry blend: windup frame 0 is exactly the pre-attack stance capsule (no pop on attack
    // start); the clip itself opens on ready{}, so the idle hand-off is a zero-delta no-op
    f.attackYaw = .7f;  // startAttack() commits the current facing, as the real entry does
    f.current_state = State::WindingUp;
    f.frame = 0;
    const Capsule entry = swordPose(f);
    f.current_state = State::Idle;
    const Capsule fromIdle = swordPose(f);
    CHECK(std::abs(entry.base.x - fromIdle.base.x) < .0001f && std::abs(entry.tip.z - fromIdle.tip.z) < .0001f);
    }  // for each baked strike
}

void heavySwingChopsOverhead() {
    const auto& timing = attackFrames(Strike::Heavy);
    CombatClipFrame chamber, contact, floor, settled;
    CHECK(combatClipFrame(Strike::Heavy, 1, 0, chamber));
    CHECK(combatClipFrame(Strike::Heavy, 1, timing.active / 2, contact));
    CHECK(combatClipFrame(Strike::Heavy, 1, timing.active - 1, floor));
    CHECK(combatClipFrame(Strike::Heavy, 2, 2, settled));
    // Overhead chamber: blade near-vertical above the head, held at the shoulder line or above.
    CHECK(chamber.bladeTip.y > 2.6f && chamber.bladeBase.y > 1.5f);
    CHECK(std::abs(chamber.bladeTip.x) < chamber.bladeTip.y * .25f);
    // Contact carries the tip forward and still high. Wrist lag keeps the tip
    // travelling past the active window; the floor touch lands in the follow-through.
    CHECK(contact.bladeTip.y > 1.f && contact.bladeTip.z > 1.4f);
    CHECK(floor.bladeTip.y >= 0.f && floor.bladeTip.z > 1.f);
    CHECK(settled.bladeTip.y >= 0.f && settled.bladeTip.y < .15f);
    // Diagonal arc: the chop crosses the body - tip starts sword-side (+X fighter
    // space) and finishes low across to the off side (-X). Mirrored from character
    // space, where the finish reads +X.
    CombatClipFrame begin, end;
    CHECK(combatClipFrame(Strike::Heavy, 1, 0, begin));
    CHECK(combatClipFrame(Strike::Heavy, 1, timing.active - 1, end));
    CHECK(begin.bladeTip.x > .2f && end.bladeTip.x < -.2f);
}

}  // namespace

int main() {
    swordEquipTiming();
    attackTiming();
    animationClips();
    lightSwingCarriesToFloor();
    deflectAndGuard();
    breakAndDeathblow();
    perilousBypassesDefense();
    sweptContact();
    staminaAndWindedGuard();
    simultaneousBladeContact();
    fairBladeLocks();
    dodgeWindow();
    wallGate();
    meleeLockPacing();
    panicDropsGuard();
    meleeFeintTiming();
    bakedClip();
    heavySwingChopsOverhead();
    std::cout << "Combat tests passed\n";
}
