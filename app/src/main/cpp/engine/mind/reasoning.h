// mind/reasoning.h — Layer 4, REASONING: how a mind actually decides, in the moment, given
// everything else. Two systems, Kahneman-style:
//
//   SYSTEM 1  fast habit. Runs on competence (skill level), always available, needs no time and
//             no calm. A master's hands do the right thing while the head panics — this is why
//             decades of drill can carry a dull king through a war. But S1 has no ideas, and in
//             an UNFAMILIAR situation S1 is whoever you are: everyone blunders.
//   SYSTEM 2  slow thought. Needs a calm head and ~a second. Spends effective g: deduces,
//             plans (planDepth lookahead steps), builds lies against its model of the target.
//             Under ambush nobody gets S2 — genius and dull both fall to habit, which is why
//             the same man can be unbeatable with a week to plan and hopeless with a heartbeat.
//
// The interlocks: nerves/grit set how much g survives pressure (state.h); skill levels feed S1;
// crystallized feeds wisdom, which trims mistakes and keeps a mind from overplaying its hand;
// adaptation (L5) is consulted separately per trick, not rolled here.
#pragma once
#include <algorithm>
#include <cmath>
#include <string>
#include "genotype.h"
#include "development.h"
#include "state.h"
#include "knowledge.h"
#include "adaptation.h"
#include "personality.h"

namespace ash::mind {

enum Mode : uint8_t { SYSTEM1 = 0, SYSTEM2 = 1 };

// Emergent, not a stored stat: age that has seen things + compounded mastery + an even keel.
// Wise minds blunder less and — the real skill — know what they don't know.
inline float wisdom(const Genotype& g, const Development& d) {
    float w = (float)std::max(0, d.ageYears - 25) / 45.f + d.crystallized / 24.f + (1.f - g.nerves) * 0.25f;
    return std::max(0.f, std::min(1.f, w));
}

// Creativity is only worth what the horsepower can execute (threshold theory): past ~120 g it
// is all creativity, below that g drags on ideas. A 145 drone has no ideas; a 115 inventor has.
inline float innovation(const Genotype& g) {
    return std::max(0.f, std::min(1.5f, g.g / 120.f)) * (g.creativity / 100.f);
}

struct Situation {
    std::string skillId;       // the craft this decision runs on ("" = none: pure S1 stumble)
    std::string targetKey;     // who it's played against (deception quality models THEM)
    float stakes = 0.5f;       // 0..1 what's riding on it
    float seconds = 2.f;       // deliberation time the situation allows (ambush ≈ 0.3, council ≈ 60)
    float familiarity = -1.f;  // optional 0..1 override; -1 = derive from skill level
};

struct Decision {
    Mode mode;
    int effectiveG;            // the number this decision was actually made with
    float mistakeChance;       // 0..1 — blunders: wrong path, misread, fumble, forgotten order
    float reactionSeconds;     // latency before the mind commits
    int planDepth;             // S2 lookahead steps (S1 is always 1: do the drilled thing)
    float deceptionQuality;    // 0..1 IF they lie — how well it holds against THIS target
    float deceptiveUrge;       // 0..1 how much this mind wants to lie here
};

// Which system runs: purely situational. Calm + a second to think opens S2 (curious minds take
// it whenever offered; anyone takes it when stakes are high); otherwise habit answers.
inline Mode pickMode(const Genotype& g, const CognitiveState& st, const Situation& s) {
    const bool calm = calmness(st) > 0.35f;
    const bool time = s.seconds >= 1.2f;
    if (calm && time && (g.curiosity > 0.25f || s.stakes > 0.5f)) return SYSTEM2;
    return SYSTEM1;
}

inline Decision reason(const Genotype& g, const Development& d, const CognitiveState& st,
                       const Knowledge& k, const SpeciesProfile& sp, const Personality& p,
                       const Situation& s) {
    Decision dec{};
    dec.mode = pickMode(g, st, s);
    dec.effectiveG = effectiveG(g, d, st, s.stakes, s.seconds);
    const float wise = wisdom(g, d);
    const int skillLv = k.findSkill(s.skillId) ? k.findSkill(s.skillId)->level() : 0;
    float familiar = s.familiarity >= 0 ? s.familiarity : skillLv / 5.f;

    if (dec.mode == SYSTEM1) {
        // Habit answers: competence is everything, novelty is the tax. A master under sudden
        // raid keeps their head (0.30 → 0.03 as skill rises); an untrained genius ambushed at
        // dinner blunders as hard as anyone — brilliance needs time to be brilliance.
        dec.mistakeChance = std::max(0.f, 0.30f - 0.055f * (float)skillLv);
        if (familiar < 0.25f) dec.mistakeChance += 0.15f;             // nothing drilled to fall back on
        dec.mistakeChance *= 1.f + 0.6f * g.nerves * st.fear;        // alarm rattles trained hands too
        dec.planDepth = 1;
    } else {
        // Thought answers: mistakes fall off exponentially with effective g (0.55 at 70,
        // 0.085 at 100, 0.013 at 130), wisdom trims them further — the old are rarely clever
        // but seldom stupid — and fear re-rattles even a thinking head.
        dec.mistakeChance = 0.55f * std::exp(-(float)(dec.effectiveG - 70) / 16.f);
        dec.mistakeChance *= 1.f + 0.5f * st.fear;
        dec.mistakeChance *= 1.f - 0.35f * wise;
        dec.planDepth = std::max(1, std::min(8, (dec.effectiveG - 75) / 11));
    }

    // Latency: reflexes (speed subfactor), trained composure (grit), and the body's chemistry.
    dec.reactionSeconds = std::max(0.25f,
        0.9f - 0.002f * (float)(g.speed - 100) - 0.1f * g.grit + 0.8f * st.fear + 0.5f * st.drunk);

    // Deception. QUALITY is the brain's work: social reading + horsepower + a learned craft of
    // lying, halved against a target already suspicious of you, hedged if the target is modelled
    // as clearly the sharper, and helped in the opening by charm (first meetings are where the
    // charming do their damage). Dull minds collapse here naturally — the numbers take them to
    // ~0.02: they tell on themselves. URGE is appetite: sharp-and-cold minds lie habitually,
    // and the dark triad lies REGARDLESS of band — the psychopath and the schemer reach for the
    // lie no matter how bright they are (what Machs lack in brains they compensate in belief:
    // a dull schemer lies just as often, just worse).
    float base = 0.15f + 0.006f * (float)(g.social - 100) + 0.004f * (float)(dec.effectiveG - 100);
    const Skill* lying = k.findSkill("deception");
    if (lying) base += 0.12f * (float)lying->level();
    base += 0.10f * p.charm;
    const Relationship* rel = k.findRelationship(s.targetKey);
    if (rel) {
        base *= 1.f - 0.5f * rel->suspicion;
        if (rel->modeledG > (float)dec.effectiveG + 15.f) base *= 0.8f;   // knows better than to try
    }
    dec.deceptionQuality = std::max(0.01f, std::min(0.95f, base));
    float urge = ((int)band(g.g) >= (int)BAND_SHARP ? 0.4f : 0.15f) * (1.f - g.warmth);
    urge += 0.35f * std::max(p.psychopathy, p.machiavellianism) + 0.10f * p.narcissism;
    dec.deceptiveUrge = std::max(0.f, std::min(1.f, urge));
    (void)sp;
    return dec;
}

}  // namespace ash::mind
