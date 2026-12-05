// mind/development.h — Layer 2, DEVELOPMENT: the slow arcs of a life. Everything here is mutable
// and persisted; the birth roll in genotype.h is not.
//
//   fluid        raw processing horsepower against the clock. Rises through adolescence, peaks
//                around 25, slides gently after 40 — the young are quick, the old are deep.
//   crystallized  everything ever mastered, compounded. Starts from the implied history of a
//                being's age (an old healer arrives knowing things), grows when skills level,
//                and never declines: it is what the dumb king runs on.
//   drift        the life events that move IQ itself, capped −15/+10 by agreement: losing
//                points is easy (a head wound), gaining them is slow (years of study), and
//                nobody grinds their way to genius.
//
// currentG() is the number the rest of the mind actually uses: birth g + fluid arc + crystallized
// + drift. ageYears comes from the genotype at first meeting and can be advanced by a life-cycle
// later; development serialises it either way.
#pragma once
#include <algorithm>
#include <cmath>
#include "genotype.h"

namespace ash::mind {

struct Development {
    int ageYears = 30;        // advances if/when a life-cycle drives it
    float crystallized = 0;   // 0..12 points: the compounded mastery bonus
    float trauma = 0;         // 0..1 normalised ledger; −15 IQ at full
    float study = 0;         // 0..1 normalised ledger; +10 IQ at full
};

// Raw horsepower vs age: +0.55/yr climbing to the peak at 25, −0.16/yr sliding off it after
// (≈ −4 points by 50, −9 by 81). Adolescents and elders are both a little behind the peak,
// for opposite reasons, which is exactly how it feels.
inline float fluidBonus(int ageYears) {
    if (ageYears <= 25) return (float)(ageYears - 16) * 0.55f;
    return -(float)(ageYears - 25) * 0.16f;
}

// The crystallized balance a being arrives with, from an implied life of practice: ~2.6 at 22,
// ~5.4 at 30, ~11.5 at 66. Old NPCs are quietly wiser the day you meet them.
inline float impliedCrystallized(int ageYears) {
    return std::min(12.f, 1.5f * std::sqrt((float)std::max(0, ageYears - 16)));
}

// Life events. Trauma is cumulative (three bad head wounds ≈ one full ledger); study is a
// grind (each deep learning season moves a sliver). Both clamp — see the cap rant above.
inline void applyTrauma(Development& d, float amount) { d.trauma = std::min(1.f, d.trauma + amount); }
inline void applyStudy(Development& d, float amount)  { d.study  = std::min(1.f, d.study  + amount); }

// A skill levelling up compounds into crystallized knowledge — this is the loop that makes
// "anyone can master a craft, given years" also make them steadier everywhere else.
inline void addCrystallized(Development& d, float amount) { d.crystallized = std::min(12.f, d.crystallized + amount); }

// The number the mind runs on right now, before moment-to-moment state.
inline int currentG(const Genotype& g, const Development& d) {
    float iq = (float)g.g + fluidBonus(d.ageYears) + d.crystallized - 15.f * d.trauma + 10.f * d.study;
    return std::max(40, std::min(160, (int)std::lround(iq)));
}

// Seed a fresh development from a genotype (implied age → implied mastery).
inline Development startDevelopment(const Genotype& g) {
    Development d;
    d.ageYears = g.ageYears;
    d.crystallized = impliedCrystallized(g.ageYears);
    return d;
}

}  // namespace ash::mind
