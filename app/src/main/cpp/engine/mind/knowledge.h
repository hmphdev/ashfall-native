// mind/knowledge.h — Layer 3, KNOWLEDGE: what a mind has gathered. Persistent, serialised, and
// deliberately decoupled from IQ — this is where the dumb great king lives.
//
//   skills      per-craft XP. IQ never gates entry and never caps mastery; it only sets how fast
//               the XP converts (learningRate below). Anyone can master anything, given years.
//   beliefs     what they think they know, each with a confidence. A belief can be FALSE — the
//               world knows, the mind does not. Sharp minds deduce chains and catch their own
//               contradictions (deductionChance scales with effective g); dull ones carry
//               "the stranger was kind" and "the stranger's kind robbed us" side by side, calmly.
//   relationships  theory of mind, per person ever met: how close, how much they trust, how
//               suspicious they are, and — the fun one — their ESTIMATE of the other's wits
//               (modeledG), which deception quality is played against.
#pragma once
#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include "genotype.h"
#include "development.h"

namespace ash::mind {

// --- skills -----------------------------------------------------------------------
struct Skill {
    float xp = 0;
    // 0 untrained, 1 apprentice, 2 competent, 3 adept, 4 expert, 5 master.
    // Cost curve is deliberately gentle at the low end (weeks to competence) and steep at the
    // top (a lifetime to master): practice is a way of life, not a level-up ding.
    static int levelOf(float xp) {
        static const float th[6] = {0, 30, 90, 210, 450, 900};
        int lv = 0;
        for (int i = 5; i >= 0; --i)
            if (xp >= th[i]) { lv = i; break; }
        return lv;
    }
    int level() const { return levelOf(xp); }
};
inline const char* skillLevelName(int lv) {
    static const char* names[6] = {"untrained", "apprentice", "competent", "adept", "expert", "master"};
    return names[std::max(0, std::min(5, lv))];
}

// --- beliefs ----------------------------------------------------------------------
struct Belief {
    float confidence = 0.5f;   // 0..1 how sure they are; the truth lives in the world, not here
};

// --- theory of mind ----------------------------------------------------------------
struct Relationship {
    float familiarity = 0;     // rises with each encounter (log-ish: use ++, it is cheap)
    float trust = 0.5f;         // 0..1
    float suspicion = 0;       // 0..1 — caught them lying once, this never fully fades
    float modeledG = 100;       // their ESTIMATE of this person's wits — sees them blunder, revises
};

struct Knowledge {
    std::unordered_map<std::string, Skill> skills;
    std::unordered_map<std::string, Belief> beliefs;
    std::unordered_map<std::string, Relationship> relationships;

    Skill& skill(const std::string& id) { return skills[id]; }              // creates as untrained
    const Skill* findSkill(const std::string& id) const {
        auto it = skills.find(id);
        return it == skills.end() ? nullptr : &it->second;
    }
    void addBelief(const std::string& id, float confidence) { beliefs[id].confidence = std::max(0.f, std::min(1.f, confidence)); }
    Relationship& relate(const std::string& who) { return relationships[who]; }   // creates neutral
    const Relationship* findRelationship(const std::string& who) const {
        auto it = relationships.find(who);
        return it == relationships.end() ? nullptr : &it->second;
    }
};

// How fast XP converts for this mind: band × curiosity. A brilliant curious mind learns 2.9×
// faster than a dull incurious one; a dull GRINDING one still gets there, which is the point.
inline float learningRate(const Genotype& g) {
    static const float bandMult[5] = {0.6f, 0.8f, 1.0f, 1.35f, 1.7f};
    return bandMult[(int)band(g.g)] * (0.7f + 0.6f * g.curiosity);
}

// Grind one session of practice into a skill. Returns the number of levels gained this call
// (0 or 1) so callers can fire the once-a-level events — see addCrystallized().
inline int practice(Knowledge& k, Development& d, const std::string& skillId, float sessionXp) {
    Skill& s = k.skill(skillId);
    int before = s.level();
    s.xp += sessionXp;
    int after = s.level();
    if (after > before) addCrystallized(d, 0.35f);  // mastery compounds into steadiness everywhere
    return after - before;
}

// Seeing a contradiction between one's own beliefs — System 2 work, so it scales with the
// effective number, not the birth one. Ordinary folk often miss it; the sharp rarely do.
inline float deductionChance(int effectiveG) {
    return std::max(0.f, std::min(1.f, (effectiveG - 88) / 45.f));
}

// They watched the other person do something with their wits (brilliant move / obvious blunder):
// pull their private estimate toward what they saw. Second-hand only ever halfway.
inline void observeWits(Relationship& r, int witnessedG) {
    r.modeledG = r.modeledG + 0.4f * ((float)witnessedG - r.modeledG);
}

// Caught lying to someone: trust drops hard, suspicion is sticky forever (suspicion never
// decays on its own — being known a liar is a life sentence in a small town).
inline void caughtLying(Relationship& r) {
    r.trust = std::max(0.f, r.trust - 0.3f);
    r.suspicion = std::min(1.f, r.suspicion + 0.35f);
}

}  // namespace ash::mind
