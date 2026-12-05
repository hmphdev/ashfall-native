// mind/state.h — Layer 1, STATE: the brain as it is right this second. Volatile, never persisted,
// recomputed by whoever simulates the body (same place hunger and stamina live today).
//
// effectiveG is latent intelligence after the body has had its say: a drunk sharp is ordinary,
// a rested dull is still dull, and everyone under fire is dumber than they are calm. The panic
// maths: stakes and seconds-left squeeze, and the squeeze multiplies through temperament —
// low-grit, high-nerves minds can shed 20+ points mid-riot while a stolid one sheds 5.
// A dull-but-calm guard can therefore out-think a panicking genius, which is the whole point.
#pragma once
#include <algorithm>
#include "genotype.h"
#include "development.h"

namespace ash::mind {

struct CognitiveState {
    float fatigue = 0;   // 0..1, no sleep / forced march
    float drunk   = 0;   // 0..1, rotgut
    float fear    = 0;   // 0..1, wolves at the treeline / blade at the throat
    float pain    = 0;   // 0..1, wounds
    float morale  = 0;   // −1..+1, fed, warm, among friends (+) — starved, soaked, alone (−)
};

inline int effectiveG(const Genotype& g, const Development& d, const CognitiveState& st,
                      float stakes, float secondsAvailable) {
    int base = currentG(g, d);

    // the body's flat taxes
    float penalty = 10.f * st.fatigue + 14.f * st.drunk + 7.f * st.fear + 7.f * st.pain - 4.f * st.morale;

    // choking: high stakes on a short clock, amplified by temperament. (1-grit) because grit is
    // trained calm, nerves because it is untrained alarm; capped so nobody drops off the scale.
    float timePressure = 1.f / (1.f + std::max(0.f, secondsAvailable));
    float choke = (12.f * std::clamp(stakes, 0.f, 1.f) + 8.f * timePressure) *
                  (0.5f * (1.f - g.grit) + 1.0f * g.nerves);
    penalty += std::min(25.f, choke);

    return std::max(25, base - (int)std::lround(penalty));
}

// Calm is the ticket to System 2 (reasoning.h): below this, nobody deliberates, everyone reacts.
inline float calmness(const CognitiveState& st) {
    return 1.f - st.fear - 0.3f * st.fatigue - 0.5f * st.drunk - 0.25f * st.pain;
}

}  // namespace ash::mind
