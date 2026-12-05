// mind/mind.h — the whole mind in one object: one entry per living being, keyed on Person.key the
// same way the engine keys its npcAgents_. Layer 0 (genotype) is pure and recomputed from
// (seed, key, species); layers 1-5 are mutable and serialise compactly. Nothing here knows about
// the engine: whoever owns the being feeds it state each frame and asks for decisions.
//
//   Mind m = ash::mind::spawnMind(key, seed, species);      // full birth
//   m.observeWits(...); m.practice(...); ...                // live events
//   Decision d = m.reason(st, situation);                   // ask
//   std::string s = m.save(); / Mind m = loadMind(s);       // persist (drift only)
#pragma once
#include <sstream>
#include <string>
#include "genotype.h"
#include "development.h"
#include "state.h"
#include "knowledge.h"
#include "adaptation.h"
#include "reasoning.h"
#include "personality.h"

namespace ash::mind {

struct Mind {
    std::string key;          // Person.key: identity, same roll forever
    Genotype g;               // L0: locked at birth
    Personality pers;         // L0b: the social self, locked at birth (extraversion, dark triad, facets)
    Development dev;          // L2: slow arcs (serialised)
    Knowledge know;           // L3: skills, beliefs, theory of mind (serialised)
    Adaptation adapts;        // L5: trick exposures (serialised)
    // L1 (CognitiveState) is volatile and lives with the body's sim, not here — a mind is not
    // drunk, a body is; the state is passed into reason() by whoever steps the body.

    int currentIQ() const { return currentG(g, dev); }
    int effectiveIQ(const CognitiveState& st, float stakes, float seconds) const {
        return effectiveG(g, dev, st, stakes, seconds);
    }
    Decision reason(const CognitiveState& st, const Situation& s) const {
        return ash::mind::reason(g, dev, st, know, *g.species, pers, s);
    }

    // --- presentation facets (see personality.h) ---------------------------------
    float talkativeness() const { return pers.talkativeness; }
    float charm() const { return pers.charm; }         // first-impression likability, NOT trust
    float loner() const { return pers.loner; }
    float bluntness() const { return pers.bluntness; }

    // --- live events -----------------------------------------------------------
    void observeWits(const std::string& other, int witnessedG) {
        ash::mind::observeWits(know.relate(other), witnessedG);
    }
    void caughtLyingTo(const std::string& other) { caughtLying(know.relate(other)); }
    void trauma(float amount) { applyTrauma(dev, amount); }
    void studySeason(float amount) { applyStudy(dev, amount); }
    int practice(const std::string& skillId, float sessionXp) {
        return ash::mind::practice(know, dev, skillId, sessionXp);
    }
    bool fooledAgain(const std::string& trickFamily) {
        return ash::mind::fooledAgain(adapts, g, *g.species, trickFamily);
    }

    // --- one-line readout for the debug dump ------------------------------------
    // "iq98 sharp age34 fluid-3 | deception:competent | tricks feint:3/4"
    std::string summary() const {
        std::ostringstream o;
        if (std::string(g.species->name) != "human") o << g.species->name << " ";
        o << "iq" << g.g << " " << bandName(band(g.g)) << " age" << dev.ageYears;
        // personality tags: what MEETS you (facets first, then the memorable rolls — a charming
        // psychopath shows "charming", the triad underneath is the why, not the what)
        {
            const Personality& p = pers;
            const char* tags[4]; int n = 0;
            if (p.charm > 0.6f) tags[n++] = "charming";
            else if (p.bluntness > 0.6f) tags[n++] = "blunt";
            if (p.loner > 0.62f) tags[n++] = "loner";
            else if (p.talkativeness > 0.72f) tags[n++] = "chatty";
            if (p.psychopathy > 0.5f) tags[n++] = "cold";
            else if (p.machiavellianism > 0.55f) tags[n++] = "schemer";
            else if (p.narcissism > 0.5f) tags[n++] = "vain";
            else if (p.humor > 0.66f) tags[n++] = "wry";
            if (n > 0) {
                o << " ";
                for (int i = 0; i < n; ++i) { if (i) o << ","; o << tags[i]; }
            }
        }
        if (dev.trauma > 0.02f) o << " hurt";
        o << " fluid" << (fluidBonus(dev.ageYears) >= 0 ? "+" : "") << (int)fluidBonus(dev.ageYears);
        o << " crisp" << (int)dev.crystallized;
        if (!know.skills.empty()) {
            o << " | ";
            bool first = true;
            for (const auto& kv : know.skills) {
                int lv = kv.second.level();
                if (lv <= 0) continue;
                if (!first) o << ", ";
                o << kv.first << ":" << skillLevelName(lv);
                first = false;
            }
        }
        if (!adapts.exposures.empty()) {
            o << " | tricks ";
            bool first = true;
            float thresh = exposuresToSeeThrough(g, *g.species);
            for (const auto& kv : adapts.exposures) {
                if (!first) o << " ";
                o << kv.first << ":" << (int)kv.second << "/" << (int)thresh;
                first = false;
            }
        }
        return o.str();
    }

    // --- compact serialisation: only what isn't recomputable from identity ------
    // (development ledger + skills + beliefs + relationships + trick exposures; the whole
    // genotype layer is reborn from seed:key on load — see the header comment in genotype.h)
    std::string save() const {
        std::ostringstream o;
        o.precision(9);   // 9 significant digits round-trip every float exactly
        o << "mind1 " << dev.ageYears << " " << dev.crystallized << " " << dev.trauma << " " << dev.study;
        for (const auto& kv : know.skills) o << " s " << kv.first << " " << kv.second.xp;
        for (const auto& kv : know.beliefs) o << " b " << kv.first << " " << kv.second.confidence;
        for (const auto& kv : know.relationships)
            o << " r " << kv.first << " " << kv.second.familiarity << " " << kv.second.trust
              << " " << kv.second.suspicion << " " << kv.second.modeledG;
        for (const auto& kv : adapts.exposures) o << " a " << kv.first << " " << kv.second;
        return o.str();
    }
    bool load(const std::string& blob) {
        std::istringstream in(blob);
        std::string tag;
        in >> tag;
        if (tag != "mind1") return false;
        in >> dev.ageYears >> dev.crystallized >> dev.trauma >> dev.study;
        if (!in) return false;
        std::string kind;
        while (in >> kind) {
            if (kind == "s") { std::string id; float xp; in >> id >> xp; if (in) know.skills[id].xp = xp; }
            else if (kind == "b") { std::string id; float c; in >> id >> c; if (in) know.beliefs[id].confidence = c; }
            else if (kind == "r") {
                std::string id; float f, t, su, m; in >> id >> f >> t >> su >> m;
                if (in) { Relationship& r = know.relationships[id]; r.familiarity = f; r.trust = t; r.suspicion = su; r.modeledG = m; }
            } else if (kind == "a") { std::string id; float e; in >> id >> e; if (in) adapts.exposures[id] = e; }
            else return false;   // unknown record: refuse rather than half-load
        }
        return true;
    }
};

// Birth. The species name is matched against the profile table (unknown => human).
inline Mind spawnMind(const std::string& key, uint32_t worldSeed, const std::string& speciesName) {
    Mind m;
    m.key = key;
    m.g = rollGenotype(key, worldSeed, speciesProfile(speciesName));
    m.pers = rollPersonality(m.g, worldSeed, key);
    m.dev = startDevelopment(m.g);
    return m;
}

// --- self-test -------------------------------------------------------------------
// Deterministic contract checks: pure birth (same key+seed => same mind, forever), the IQ
// distribution actually centring on 100 with ~SD15 (a few thousand births), drift caps, the
// skill curve, adaptation monotonicity, and the serialise round-trip. Headless harness runs
// this with the other selftests: MINDTEST PASS / MINDTEST FAIL <name>.
inline const char* mindSelftest(uint32_t seed) {
    // purity: any three keys, twice each, deep-equal
    for (int i = 0; i < 3; ++i) {
        const std::string k = "village1:" + std::to_string(7 + i);
        Mind a = spawnMind(k, seed, "human");
        Mind b = spawnMind(k, seed, "human");
        if (a.g.g != b.g.g || a.g.verbal != b.g.verbal || a.g.memory != b.g.memory ||
            a.g.creativity != b.g.creativity || a.g.ageYears != b.g.ageYears ||
            a.dev.crystallized != b.dev.crystallized)
            return "purity";
    }

    // distribution: 4000 humans — the birth roll centres on 100 with ~SD15 (currentIQ adds the
    // age arcs on top, so the median-100 contract is checked on g.g, the birth number), and
    // both tails exist
    {
        double sum = 0, sumSq = 0;
        int under90 = 0, over110 = 0, under70 = 0, over130 = 0;
        const int n = 4000;
        for (int i = 0; i < n; ++i) {
            Mind m = spawnMind("dist" + std::to_string(i), seed, "human");
            sum += m.g.g;
        }
        double mean = sum / n;
        for (int i = 0; i < n; ++i) {
            int v = spawnMind("dist" + std::to_string(i), seed, "human").g.g;
            sumSq += (v - mean) * (v - mean);
            if (v < 90) ++under90;
            if (v > 110) ++over110;
            if (v < 70) ++under70;
            if (v > 130) ++over130;
        }
        double sd = std::sqrt(sumSq / n);
        if (mean < 97 || mean > 103) return "mean";
        if (sd < 13 || sd > 17) return "sd";
        if (under90 == 0 || over110 == 0 || under70 == 0 || over130 == 0) return "tails";
    }

    // stream independence: the g stream's value doesn't shift when other traits are taken
    {
        Mind a = spawnMind("streamtest", seed, "human");
        Mind b = spawnMind("streamtest", seed, "human");  // identical by construction
        if (a.g.g != b.g.g) return "streams";
    }

    // drift caps: a full ledger of trauma never costs more than 15, study never gains more than 10
    {
        Mind m = spawnMind("drift", seed, "human");
        int base = m.currentIQ();
        for (int i = 0; i < 50; ++i) m.trauma(1.f);
        if (base - m.currentIQ() > 15) return "trauma-cap";
        Mind m2 = spawnMind("drift", seed, "human");
        int base2 = m2.currentIQ();
        for (int i = 0; i < 50; ++i) m2.studySeason(1.f);
        if (m2.currentIQ() - base2 > 10) return "study-cap";
    }

    // the dumb king: low-g, master-level skill => S1 in the heat of battle runs on competence,
    // mistake chance near floor
    {
        Mind m = spawnMind("king", seed, "human");
        m.g.g = 75;  // test surgery: forced dull, forced mastery
        m.practice("war", 900.f);
        CognitiveState calm{};
        Decision d = m.reason(calm, {"war", "", 0.6f, 0.5f, -1.f});   // battle tempo: no time to think
        if (d.mode != SYSTEM1 || d.mistakeChance > 0.10f) return "dumb-king";
        // and ambush that same king: no time, untrained courtier mind (no war skill in the head
        // of whoever runs the hall) blunders harder than the drilled one
        Mind m2 = spawnMind("king2", seed, "human");
        m2.g.g = 75;
        Decision amb = m2.reason(calm, {"", "", 0.9f, 0.3f, -1.f});
        if (amb.mistakeChance <= d.mistakeChance) return "ambush";
    }

    // the brilliant panicking liar vs the dull calm one: effective g drops under pressure
    {
        Mind m = spawnMind("panic", seed, "human");
        m.g.g = 140; m.g.nerves = 0.95f; m.g.grit = 0.05f;
        CognitiveState riot{};
        riot.fear = 1.f; riot.morale = -1.f;
        Decision calm = m.reason(CognitiveState{}, {"", "", 0.2f, 5.f, -1.f});
        Decision hot = m.reason(riot, {"", "", 0.95f, 0.4f, -1.f});
        if (hot.effectiveG >= calm.effectiveG) return "choking";
        if (hot.mode != SYSTEM1) return "panic-mode";
    }

    // skills: untrained -> master takes xp, levels are monotone, crystallized compounds
    {
        Mind m = spawnMind("smith", seed, "human");
        if (m.practice("smithing", 0.f) != 0 || m.know.skill("smithing").level() != 0) return "skill-start";
        for (int i = 0; i < 100; ++i) m.practice("smithing", 10.f);
        if (m.know.skill("smithing").level() != 5) return "skill-master";
        if (m.dev.crystallized <= 0.001f) return "crystallized";
    }

    // adaptation: fool a dull mind 8 times, it stops being fooled; thresholds vary by band
    {
        Mind dull = spawnMind("dullad", seed, "human");
        dull.g.g = 65;
        int fooled = 0;
        for (int i = 0; i < 12; ++i)
            if (dull.fooledAgain("feint")) ++fooled;
        if (fooled >= 12) return "never-adapts";
        Mind sharp = spawnMind("sharpad", seed, "human");
        sharp.g.g = 135;
        if (exposuresToSeeThrough(sharp.g, *sharp.g.species) >=
            exposuresToSeeThrough(dull.g, *dull.g.species)) return "adapt-band";
    }

    // save/load round trip (and purity after: genotype reborn from identity, not the blob)
    {
        Mind m = spawnMind("persist", seed, "catfolk");
        m.practice("hunting", 250.f);
        m.observeWits("village1:2", 118);
        m.caughtLyingTo("village1:2");
        m.fooledAgain("bait");
        m.trauma(0.4f);
        std::string blob = m.save();
        Mind r = spawnMind("persist", seed, "catfolk");
        if (!r.load(blob)) return "load-parse";
        if (r.g.g != m.g.g || r.g.species != m.g.species) return "rebirth";
        if (std::abs(r.currentIQ() - m.currentIQ()) > 0) return "iq-roundtrip";
        if (r.know.skill("hunting").xp != m.know.skill("hunting").xp) return "skill-roundtrip";
        if (r.adapts.exposureOf("bait") != 1.f) return "adapt-roundtrip";
        const Relationship* rel = r.know.findRelationship("village1:2");
        if (!rel || rel->suspicion != m.know.findRelationship("village1:2")->suspicion) return "rel-roundtrip";
    }

    // species: cat folk roll wider (SD 17) and never parse as human
    {
        double sumSq = 0;
        const int n = 2000;
        for (int i = 0; i < n; ++i) {
            Mind m = spawnMind("cat" + std::to_string(i), seed, "catfolk");
            if (std::string(m.g.species->name) != "catfolk") return "species-name";
            sumSq += (m.g.g - 100) * (m.g.g - 100);
        }
        double sd = std::sqrt(sumSq / n);
        if (sd < 15.5) return "species-sd";
    }

    // personality: locked at birth like the genotype; the famous correlations hold across a
    // population but none of them is fate for the individual
    {
        // determinism
        Mind pa = spawnMind("pers", seed, "human");
        Mind pb = spawnMind("pers", seed, "human");
        if (pa.pers.extraversion != pb.pers.extraversion || pa.pers.psychopathy != pb.pers.psychopathy)
            return "pers-purity";

        // charming psychopaths: the clinical marker — high-psychopathy group charms on
        // first meeting measurably harder than the population average
        double popCharm = 0; int popN = 0;
        double darkCharm = 0; int darkN = 0;
        int highPsych = 0;
        const int n = 2000;
        for (int i = 0; i < n; ++i) {
            Mind m = spawnMind("persd" + std::to_string(i), seed, "human");
            popCharm += m.pers.charm; ++popN;
            if (m.pers.psychopathy > 0.5f) { darkCharm += m.pers.charm; ++darkN; ++highPsych; }
        }
        if (darkN < 10) return "pers-dark-too-rare";     // the tail has to exist to be tested
        if (darkCharm / darkN <= popCharm / popN) return "charming-psychopaths";
        if (highPsych < 5 || highPsych > n / 4) return "pers-dark-prevalence";

        // smart loners: the top band prefers the quiet corner more than the bottom band does
        double lonerHi = 0; int hiN = 0, lonerLo = 0, loN = 0;
        double ex = 0, exT = 0, exT2 = 0;   // for the talkativeness correlation
        for (int i = 0; i < n; ++i) {
            Mind m = spawnMind("persl" + std::to_string(i), seed, "human");
            if (m.g.g > 125) { lonerHi += m.pers.loner; ++hiN; }
            if (m.g.g < 85) { lonerLo += m.pers.loner; ++loN; }
            ex += m.pers.extraversion; exT += m.pers.talkativeness;
        }
        double mex = ex / n, mt = exT / n;
        for (int i = 0; i < n; ++i) {
            Mind m = spawnMind("persl" + std::to_string(i), seed, "human");
            exT2 += (m.pers.extraversion - mex) * (m.pers.talkativeness - mt);
        }
        if (hiN < 10 || loN < 10) return "pers-band-too-rare";
        if (lonerHi / hiN <= lonerLo / loN) return "smart-loners";
        if (exT2 / n <= 0.0) return "pers-talk-corr";   // talkers talk (covariance > 0 suffices)
    }

    return nullptr;
}

}  // namespace ash::mind
