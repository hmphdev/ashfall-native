// mind/adaptation.h — Layer 5, ADAPTATION: "you can't fool me twice" — as a ledger. Every trick
// family (feints, baited traps, fake retreats, misdirection...) keeps an exposure count per mind;
// past the threshold, the pattern is seen through on sight.
//
// Thresholds are per band and scale with the species' adaptMult and the memory subfactor: a
// brilliant mind needs ~2 showings, a sharp one 3, ordinary 4, simple 6, a dull one 9 (dull
// DOES learn eventually — habituation is older than language — it just takes a season).
// Cat folk (adaptMult 1.15) get there ~15% faster; wolves 40%: you do not fool a wolf twice.
#pragma once
#include <string>
#include <unordered_map>
#include "genotype.h"

namespace ash::mind {

struct Adaptation {
    std::unordered_map<std::string, float> exposures;   // per trick family, ever encountered

    float exposureOf(const std::string& family) const {
        auto it = exposures.find(family);
        return it == exposures.end() ? 0.f : it->second;
    }
};

// Exposures needed before this mind stops falling for `family`. Never below 2: nobody sees
// through a trick they have never seen.
inline float exposuresToSeeThrough(const Genotype& g, const SpeciesProfile& sp) {
    static const float perBand[5] = {9.f, 6.f, 4.f, 3.f, 2.f};
    float t = perBand[(int)band(g.g)] / std::max(0.25f, sp.adaptMult);
    t *= std::sqrt(100.f / (float)std::max(40, g.memory));   // good memories spot repeats sooner
    return std::max(2.f, t);
}

// Called each time the trick is played AT this mind, before it resolves.
// Returns true = fooled again this showing; false = saw it coming (the showing still counts,
// exposure keeps rising: seen-through tricks stay seen-through).
inline bool fooledAgain(Adaptation& a, const Genotype& g, const SpeciesProfile& sp, const std::string& family) {
    float& e = a.exposures[family];
    e += 1.f;
    return e < exposuresToSeeThrough(g, sp);
}

}  // namespace ash::mind
