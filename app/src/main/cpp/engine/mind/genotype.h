// mind/genotype.h — Layer 0, GENOTYPE: what a being is born with, rolled once and locked forever.
//
// Everything here is a pure function of (world seed, person key, species): the same being always
// rolls the same mind no matter which thread or chunk asks, exactly like the terrain — so nothing
// in this layer ever needs saving. Identity is "seed:key", the numbers come out of named streams
// (FNV-1a over the stream name split-mixed into a xorshift64*), so adding a new roll later can
// never shift the ones already taken: a 96th villager born after a code change keeps their g,
// their age and their nerves, and only rolls fresh numbers for the new trait.
//
// The model is deliberately psychometric rather than gamey:
//   g          the general factor ("IQ", median 100, SD 15 by default) — the headline number
//   subfactors verbal/spatial/social/memory/speed, each 0.65-loaded onto g with its own noise,
//              so a con artist rolls high verbal/low spatial and a tactician the inverse
//   creativity a separate roll — past ~120 g, ideas are owned by creativity, not raw horsepower
//              (the 145-IQ drone with no ideas, the 115 inventor)
//   temperament curiosity / grit / nerves / warmth — hunger to learn, grind tolerance,
//              panic under fire, and how much they care about others
//   age        implied age at first meeting (a full life-cycle can advance it later)
//   nurture    a −3..+3 environmental nudge baked in at birth: genes set most of it, childhood
//              moves it a little, and past ~16 it is locked (age the NPC spawns as already lived it)
//
// Bands are for behaviour tables and debug prints, never gates: a dull innkeeper keeps the inn
// (see knowledge.h — competence is a separate axis; the dumb king can still be a great king).
#pragma once
#include <cmath>
#include <cstdint>
#include <string>

namespace ash::mind {

// --- identity hashing ------------------------------------------------------------
// FNV-1a over bytes with a splitmix64 finaliser: cheap, decent avalanche, no state to seed twice.
inline uint64_t fnv1a(const void* data, size_t len, uint64_t salt = 0) {
    uint64_t h = 0xcbf29ce484222325ull ^ salt;
    const unsigned char* p = (const unsigned char*)data;
    for (size_t i = 0; i < len; ++i) { h ^= p[i]; h *= 0x100000001b3ull; }
    h ^= h >> 30; h *= 0xbf58476d1ce4e5b9ull;
    h ^= h >> 27; h *= 0x94d049bb133111ebull;
    h ^= h >> 31;
    return h;
}
inline uint64_t fnv1a(const std::string& s, uint64_t salt = 0) { return fnv1a(s.data(), s.size(), salt); }

// A named stream of stable pseudo-random numbers. Pull in stream order; never re-seed.
struct MindRng {
    uint64_t s;
    double cache = 0.0;   // Box-Muller makes gaussians in pairs; hold the second back
    bool haveCache = false;

    // stream("g") etc. — each trait gets its own hash of the identity + name, so traits are
    // independent and adding a new one never re-rolls the old ones. (The explicit std::string is
    // load-bearing: fnv1a has a (data,len) overload and a bare const char* would match it,
    // hashing the salt as a length.)
    static MindRng stream(const std::string& personKey, uint32_t worldSeed, const char* name) {
        const std::string id = std::to_string(worldSeed) + ":" + personKey;
        return MindRng{(fnv1a(id) ^ fnv1a(std::string(name), 0x9E3779B97F4A7C15ull)) | 1ull};
    }
    uint64_t nextU() {
        s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
        return s * 0x2545F4914F6CDD1Dull;
    }
    double next() {  // uniform [0,1)
        return (double)(nextU() >> 11) * (1.0 / 9007199254740992.0);
    }
    double range(double lo, double hi) { return lo + next() * (hi - lo); }
    // standard normal via Box-Muller (uses the spare on alternate calls)
    double gauss() {
        if (haveCache) { haveCache = false; return cache; }
        double u1 = std::max(next(), 1e-12), u2 = next();
        double r = std::sqrt(-2.0 * std::log(u1));
        cache = r * std::sin(6.283185307179586 * u2);
        haveCache = true;
        return r * std::cos(6.283185307179586 * u2);
    }
    float roll(const float lo[2]) { return (float)range(lo[0], lo[1]); }
};

// --- species ---------------------------------------------------------------------
// Cognitive baseline of a species. g stays on the human 100-scale for every species (a wolf's 60
// is a real 60), because cross-species encounters are exactly where a common scale pays off.
struct SpeciesProfile {
    const char* name = "human";

    // the horsepower curve
    float gMean = 100, gSd = 15;
    float creativityMean = 100, creativitySd = 18;

    // species offsets on the subfactors (in IQ points), applied after the g-loading
    float verbalBias = 0, spatialBias = 0, socialBias = 0, memoryBias = 0, speedBias = 0;

    // temperament ranges (each trait rolls uniform within [lo,hi])
    float curiosity[2] = {0.25f, 0.85f};
    float grit[2] = {0.25f, 0.85f};
    float nerves[2] = {0.20f, 0.80f};
    float warmth[2] = {0.30f, 0.90f};

    float adaptMult = 1.0f;     // multiplier on exposures-to-see-through (fast learners of patterns)
    float lifespan = 80;        // used when a life-cycle system advances age; documentation for now
};

// Named presets. Unknown species fall back to human — new kinds of folk just add a line here.
inline const SpeciesProfile& speciesProfile(const std::string& name) {
    static const SpeciesProfile human{};
    static const SpeciesProfile catfolk = [] {
        SpeciesProfile p{};              // cat folk: same median, mercurial spread — more dulls
        p.name = "catfolk";               // AND more geniuses, quick but flighty
        p.gSd = 17;
        p.spatialBias = 6; p.speedBias = 8; p.verbalBias = -2;
        p.curiosity[0] = 0.35f; p.curiosity[1] = 0.95f;
        p.warmth[0] = 0.20f; p.warmth[1] = 0.75f;
        p.adaptMult = 1.15f;
        p.lifespan = 60;
        return p;
    }();
    static const SpeciesProfile wolf = [] {
        SpeciesProfile p{};               // beasts are people too, someday: a wolf's mind on the
        p.name = "wolf";                  // human scale — sharp nose and eyes, no letters, pack-smart
        p.gMean = 60; p.gSd = 8;
        p.creativityMean = 80; p.creativitySd = 10;
        p.verbalBias = -40; p.spatialBias = 10; p.speedBias = 12; p.memoryBias = 6; p.socialBias = 8;
        p.curiosity[0] = 0.4f; p.curiosity[1] = 0.9f;
        p.grit[0] = 0.4f;  p.grit[1] = 0.9f;
        p.warmth[0] = 0.1f; p.warmth[1] = 0.5f;
        p.adaptMult = 1.4f;
        p.lifespan = 14;
        return p;
    }();
    if (name == "catfolk") return catfolk;
    if (name == "wolf") return wolf;
    (void)human;
    return human;
}

// --- the genotype ----------------------------------------------------------------
struct Genotype {
    int g = 100;                 // the general factor: the number the bands cut up
    int verbal = 100, spatial = 100, social = 100, memory = 100, speed = 100;  // subfactors
    int creativity = 100;        // idea engine; see reasoning.h for the IQ-threshold interplay
    int nurture = 0;            // −3..+3 childhood environment share, baked into g below
    int ageYears = 30;           // implied age at first meeting; a life-cycle can advance it
    float curiosity = 0.5f, grit = 0.5f, nerves = 0.5f, warmth = 0.5f;          // temperament
    const SpeciesProfile* species = nullptr;  // borrowed; profiles are static for the process
};

// The five behaviour bands. Thresholds are the classic IQ cut lines: about 2% dull, 22% simple,
// 52% ordinary, 22% sharp, 2% brilliant. Bands drive effect tables — never who may do what job.
enum Band : uint8_t { BAND_DULL = 0, BAND_SIMPLE, BAND_ORDINARY, BAND_SHARP, BAND_BRILLIANT };

inline Band band(int iq) {
    if (iq < 70) return BAND_DULL;
    if (iq < 90) return BAND_SIMPLE;
    if (iq <= 110) return BAND_ORDINARY;
    if (iq <= 130) return BAND_SHARP;
    return BAND_BRILLIANT;
}
inline const char* bandName(Band b) {
    static const char* names[] = {"dull", "simple", "ordinary", "sharp", "brilliant"};
    return names[(int)b];
}

// Roll a being. Pure: same key + seed + species => same mind, every time, forever.
inline Genotype rollGenotype(const std::string& personKey, uint32_t worldSeed, const SpeciesProfile& sp) {
    Genotype g;
    g.species = &sp;
    // raw horsepower + the environmental share. Nurture is small on purpose: genes and early
    // development own the number; this is the sliver the world gets before the window locks (~16).
    MindRng rg = MindRng::stream(personKey, worldSeed, "g");
    g.nurture = (int)std::lround(6.0 * (rg.next() * 2.0 - 1.0));
    int raw = (int)std::lround((double)sp.gMean + sp.gSd * rg.gauss());
    g.g = std::max(40, std::min(160, raw + g.nurture));

    // Subfactors: 0.65-loading in z-space (sub = 100 + 15*(0.65*z_g + 0.76*z_e) + species bias).
    // The g-share makes a smart being smart at most things, the noise keeps a bright mind able
    // to be hopeless with words, and a simple one razor-sharp at reading faces.
    const double zg = (g.g - 100) / 15.0;
    auto sub = [&](const char* streamName, double bias) {
        MindRng r = MindRng::stream(personKey, worldSeed, streamName);
        double z = 0.65 * zg + 0.76 * r.gauss();
        return std::max(25, std::min(175, (int)std::lround(100.0 + 15.0 * z + bias)));
    };
    g.verbal  = sub("verbal",  sp.verbalBias);
    g.spatial = sub("spatial", sp.spatialBias);
    g.social   = sub("social",   sp.socialBias);
    g.memory  = sub("memory",  sp.memoryBias);
    g.speed   = sub("speed",   sp.speedBias);

    // creativity: independent of g on purpose (threshold theory is applied where it's used)
    MindRng rc = MindRng::stream(personKey, worldSeed, "creativity");
    g.creativity = std::max(25, std::min(175,
        (int)std::lround((double)sp.creativityMean + sp.creativitySd * rc.gauss())));

    // temperament
    MindRng rt = MindRng::stream(personKey, worldSeed, "temperament");
    g.curiosity = rt.roll(sp.curiosity);
    g.grit = rt.roll(sp.grit);
    g.nerves = rt.roll(sp.nerves);
    g.warmth = rt.roll(sp.warmth);

    // implied age at first meeting: adults skewing younger-middle, the way towns feel
    MindRng ra = MindRng::stream(personKey, worldSeed, "age");
    g.ageYears = 16 + (int)(50.0 * std::pow(ra.next(), 1.6));
    return g;
}

}  // namespace ash::mind
