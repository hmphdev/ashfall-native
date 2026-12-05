// mind/personality.h — Layer 0b, PERSONALITY: the social self, rolled at birth and locked beside
// the genotype. The cognitive layers say how WELL the hardware runs; personality says how it
// PRESENTS — the loner who watches, the chattering charmer, the callous wit everyone likes at
// first and regrets later.
//
// The model is the real one: the Big Five plus the Dark Triad. Four of the five live in the
// temperament rolls of genotype.h (curiosity≈openness, grit≈conscientiousness, nerves≈
// neuroticism, warmth≈agreeableness); extraversion is rolled here with the dark traits, because
// it is the axis most tangled with them (narcissists need a crowd, psychopaths work one).
//
//   extraversion        crowd-lover (1) .. quiet corner (0). The smart-loner effect is real and
//                      modest, so high g nudges it down a little — never decides it: chatty
//                      geniuses exist, they just get rarer as g climbs.
//   psychopathy         callousness + fearlessness + (the famous one) SUPERFICIAL CHARM. Real
//                      marker, checklist item and all: they land well on first meeting. The
//                      charm and the coldness are the same trait, not a contradiction.
//   narcissism          grandiosity, needs an audience — talks more, performs kindness.
//   machiavellianism    manipulation as craft, ends over means. Correlates with g NEGATIVELY
//                      in the studies ("what Machs lack in brains they compensate in belief"):
//                      a dumb schemer is a bumbling schemer. The brain does the quality
//                      (reasoning.h); this is only the appetite.
//
// Facets are DERIVED, not rolled — they are the personality as it meets people:
//   talkativeness  how long they hold an exchange (dialogue verbosity, later)
//   charm          first-impression likability. NOTE: charm is not trust — relationships
//                 (knowledge.h) own trust; charm is how fast you get to zero from
//   loner          preference for solitude
//   bluntness      says the thing without varnish — honest-farmer kind, not rude-kind
//   humor          jokes, irony, timing
//
// Uniqueness: nothing here is a type or a label — every trait is a continuous roll conditioned
// on the genotype, so two villagers with identical IQ can be opposite people. Personalities
// aren't serialised: like the genotype, they reborn from (seed, key) on load.
#pragma once
#include <algorithm>
#include <string>
#include "genotype.h"

namespace ash::mind {

struct Personality {
    // the rolled core (0..1 each; dark traits are right-skewed — most people are near zero)
    float extraversion = 0.5f;
    float psychopathy = 0.f;       // callous + fearless + superficially charming
    float narcissism = 0.f;        // grandiose, audience-seeking
    float machiavellianism = 0.f;  // strategic manipulation, appetite only (see header)

    // the derived facets — presentation, what other people meet
    float talkativeness = 0.5f;
    float charm = 0.5f;
    float loner = 0.5f;
    float bluntness = 0.5f;
    float humor = 0.5f;
};

inline Personality rollPersonality(const Genotype& g, uint32_t worldSeed, const std::string& key) {
    Personality p;

    // extraversion: uniform, with the smart-loner nudge — above 115 g the crowd loses a little
    // of its appeal, at most −0.15 by 145 (the real effect is modest, and so is this)
    MindRng re = MindRng::stream(key, worldSeed, "extraversion");
    p.extraversion = (float)re.range(0.15, 0.90);
    if (g.g > 115) p.extraversion -= 0.15f * std::min(1.f, (g.g - 115) / 30.f);
    p.extraversion = std::max(0.02f, std::min(0.98f, p.extraversion));

    // the dark triad: right-skewed rolls (u^k — most folk near zero, a real tail of callous
    // schemers), then conditioned on temperament: cold people get a bit colder, fearless
    // people a bit bolder. Correlations with noise, never fate.
    MindRng rp = MindRng::stream(key, worldSeed, "psychopathy");
    p.psychopathy = (float)std::pow(rp.next(), 3.0) * std::max(0.4f, 1.3f - 0.6f * g.warmth);
    MindRng rn = MindRng::stream(key, worldSeed, "narcissism");
    p.narcissism = (float)std::pow(rn.next(), 2.5) * (0.8f + 0.4f * p.extraversion);
    MindRng rm = MindRng::stream(key, worldSeed, "machiavellianism");
    p.machiavellianism = (float)std::pow(rm.next(), 2.2) * std::max(0.4f, 1.2f - 0.4f * g.warmth);
    auto clamp01 = [](float v) { return std::max(0.f, std::min(1.f, v)); };
    p.psychopathy = clamp01(p.psychopathy);
    p.narcissism = clamp01(p.narcissism);
    p.machiavellianism = clamp01(p.machiavellianism);

    // --- the facets, derived from everything -----------------------------------
    // charm: first meetings love an extravert; psychopaths and narcissists score HIGH here —
    // that is the clinical finding, not a bug. Social subfactor is the reading-people part.
    p.charm = clamp01(0.25f + 0.45f * p.extraversion + 0.15f * ((float)g.social - 100.f) / 40.f +
                       0.30f * p.psychopathy + 0.10f * p.narcissism);

    // talkativeness: extraverts talk; narcissists perform; loners don't
    p.talkativeness = clamp01(0.20f + 0.60f * p.extraversion + 0.15f * p.narcissism);

    // loner: the flip of extraversion, nudged up by the same smart-loner effect as above
    p.loner = clamp01((1.f - p.extraversion) + 0.25f * std::max(0.f, (float)(g.g - 110) / 40.f));

    // bluntness: charming people varnish, callous people don't bother, and honest warmth
    // without charm is the farmer who says the thing
    p.bluntness = clamp01(0.7f - 0.6f * p.charm - 0.3f * p.machiavellianism + 0.2f * (1.f - g.warmth));

    // humor: openness and wit breed jokes; extraverts deliver them
    p.humor = clamp01(0.2f + 0.45f * g.curiosity + 0.20f * ((float)g.creativity - 100.f) / 40.f +
                      0.15f * p.extraversion);
    return p;
}

}  // namespace ash::mind
