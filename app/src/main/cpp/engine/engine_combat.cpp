#include "engine.h"

namespace ash {
namespace {
using S = CombatState;
struct DuelRange {
    static constexpr float engage = 4.6f;
    static constexpr float leave = 10.f;
};
}

const World* Engine::combatWorld(float x, float z) const {
    auto it = chunks_.find(key(int(std::floor(x / kChunk)), int(std::floor(z / kChunk))));
    return it != chunks_.end() && it->second.w && it->second.w->lod == 0 ? it->second.w.get() : nullptr;
}

bool Engine::combatClear(Vec3 a, Vec3 b) const {
    if (std::fabs(a.y - b.y) > 1.15f) return false;
    // Reject narrow props/walls too: test their actual extents against this short segment.
    const float minX = std::min(a.x, b.x), maxX = std::max(a.x, b.x);
    const float minZ = std::min(a.z, b.z), maxZ = std::max(a.z, b.z);
    const float dx = b.x - a.x, dz = b.z - a.z, span = dx * dx + dz * dz;
    for (int z = int(std::floor(minZ / kChunk)); z <= int(std::floor(maxZ / kChunk)); ++z) {
        for (int x = int(std::floor(minX / kChunk)); x <= int(std::floor(maxX / kChunk)); ++x) {
            const auto it = chunks_.find(key(x, z));
            if (it == chunks_.end() || !it->second.w || it->second.w->lod != 0) return false;
            const World& w = *it->second.w;
            for (const auto& c : w.boxes) {
                if (c.minX > maxX || c.maxX < minX || c.minZ > maxZ || c.maxZ < minZ) continue;
                float tmin = 0, tmax = 1;
                auto slab = [&](float p, float dv, float lo, float hi) {
                    if (std::fabs(dv) < 1e-5f) return p > lo && p < hi;
                    const float t1 = (lo - p) / dv, t2 = (hi - p) / dv;
                    tmin = std::max(tmin, std::min(t1, t2));
                    tmax = std::min(tmax, std::max(t1, t2));
                    return tmin < tmax;
                };
                if (slab(a.x, dx, c.minX, c.maxX) && slab(a.z, dz, c.minZ, c.maxZ)) return false;
            }
            for (const auto& c : w.circles) {
                if (c.x - c.r > maxX || c.x + c.r < minX || c.z - c.r > maxZ || c.z + c.r < minZ) continue;
                const float t = span > 1e-5f ? clampf(((c.x - a.x) * dx + (c.z - a.z) * dz) / span, 0, 1) : 0;
                const float px = a.x + dx * t - c.x, pz = a.z + dz * t - c.z;
                if (px * px + pz * pz < c.r * c.r) return false;
            }
        }
    }
    const Vec3 mid = (a + b) * .5f;
    return probe_.height(mid.x, mid.z) < mid.y + .55f;
}

void Engine::resetCombat(bool restoreHealth) {
    auto it = npcAgents_.find(duelKey_);
    if (it != npcAgents_.end()) {
        cancelCombat(it->second.combat);
        it->second.speed = 0.f;
    }
    if (restoreHealth) playerCombat_ = Combatant();  // explicit: GCC 13 rejects `= {}` on the aggregate members
    else cancelCombat(playerCombat_);
    duelKey_.clear();
    hitstopFrames_ = 0;
    combatScan_ = restoreHealth ? 0.f : .4f;
    if (restoreHealth) {
        swordCarry_ = {};
        swordEquipOut_.store(swordCarry_.state);
        respawnIn_ = combatKick_ = combatAcc_ = swingRoll_ = swingRollVel_ = 0;
        staminaOut_.store(1.f);
        combatButtons_.store(0);
        combatBlock_.store(false);
        for (auto& spark : combatSparks_) spark.life = 0;
    }
    combatStatusOut_.store(0);
    combatHealthOut_.store(playerCombat_.health);
    combatPostureOut_.store(playerCombat_.posture);
}

void Engine::updateCombat(float dt) {
    if (!probe_.gen) return;
    const unsigned buttons = combatButtons_.exchange(0);
    const Vec3 feet{player_.x, probe_.height(player_.x, player_.z), player_.z};
    setCombatPose(playerCombat_, feet, player_.yaw);
    if (playerCombat_.current_state == S::Dead) {
        if ((respawnIn_ -= dt) <= 0) {
            float yaw = 0;
            const Vec3 home = probe_.gen->spawn(&yaw);
            respawnIn_ = 2.f;  // stream() consumes this once on the next frame
            restorePose(home.x, home.z, yaw);
        }
        return;
    }
    const bool enabled = !riding_ && !dialogueOpen_.load() && probe_.waterDepth(feet.x, feet.z) < .65f;
    NpcAgent* enemy = nullptr;
    if (!duelKey_.empty()) {
        auto it = npcAgents_.find(duelKey_);
        if (it != npcAgents_.end() && it->second.combat.current_state != S::Dead) enemy = &it->second;
        if (!enabled || !enemy || !combatWorld(enemy->home.x, enemy->home.z) || length(enemy->pos - feet) > DuelRange::leave) {
            resetCombat(false);
            enemy = nullptr;
        }
    }
    if (enabled && !enemy && (combatScan_ -= dt) <= 0) {
        combatScan_ = .18f;
        float best = DuelRange::engage;
        const int cx = int(std::floor(feet.x / kChunk)), cz = int(std::floor(feet.z / kChunk));
        for (int z = cz - 1; z <= cz + 1; ++z) for (int x = cx - 1; x <= cx + 1; ++x) {
            auto it = chunks_.find(key(x, z));
            if (it == chunks_.end() || !it->second.w || it->second.w->lod != 0) continue;
            for (const auto& p : it->second.w->people) {
                if (p.role != "mercenary") continue;
                auto ai = npcAgents_.find(p.key);
                if (ai == npcAgents_.end() || !ai->second.init || ai->second.combat.current_state == S::Dead) continue;
                NpcAgent& ag = ai->second;
                const float d = length(ag.pos - feet);
                if (d > best || (d == best && enemy && p.key >= duelKey_) || !combatClear(feet, ag.pos)) continue;
                best = d;
                enemy = &ag;
                duelKey_ = p.key;
            }
        }
        if (enemy) {
            enemy->path.clear();
            enemy->pathIndex = 0;
        }
    }
    const bool bladeWasReady = swordCarry_.ready();
    if (enabled) {
        const auto oldEquip = swordCarry_.state;
        const auto stance = playerCombat_.current_state;
        swordCarry_.advance((buttons & 8) != 0, stance == S::Idle || stance == S::Blocking);
        if (swordCarry_.state != oldEquip) swordEquipOut_.store(swordCarry_.state);
    }
    CombatInput in;
    if (enabled) {
        // A tap on the last draw tick is still a tap while drawing, not a buffered attack.
        const bool armed = bladeWasReady && swordCarry_.ready();
        if (!armed) playerCombat_.attackBuffer = 0;
        in.attack = armed && (buttons & 1) != 0;
        in.dodge = (buttons & 2) != 0;
        in.blockPressed = armed && (buttons & 4) != 0;
        in.block = armed && combatBlock_.load();
        if (in.dodge) {
            const float sy = std::sin(player_.yaw), cy = std::cos(player_.yaw);
            in.dodgeDirection = Vec3{cy, 0, -sy} * moveX_.load() + Vec3{-sy, 0, -cy} * moveY_.load();
        }
    } else if (playerCombat_.current_state != S::Idle) cancelCombat(playerCombat_);
    advanceCombat(playerCombat_, in);
    // First-person roll impulse: kicked on the windup -> active edge, when the cut
    // actually commits (Light / Heavy only). This is the one `frame == 0` tick that
    // cannot be re-read - enter() resets it on the same tick - so the impulse fires
    // exactly once even if the render frame spans several combat ticks. The spring
    // overshoots back to level through the follow-through.
    if (playerCombat_.current_state == S::Active && playerCombat_.frame == 0 &&
        (playerCombat_.strike == Strike::Light || playerCombat_.strike == Strike::Heavy)) {
        swingRoll_ = 0.f;
        swingRollVel_ = playerCombat_.strike == Strike::Heavy ? -2.4f : -1.5f;
    } else if (playerCombat_.current_state != S::WindingUp && playerCombat_.current_state != S::Active &&
               playerCombat_.current_state != S::Recovery) {
        swingRoll_ = swingRollVel_ = 0.f;
    }

    if (enemy) {
        const Vec3 delta = feet - enemy->pos;
        if (enemy->combat.current_state != S::Active && enemy->combat.current_state != S::WindingUp &&
            enemy->combat.current_state != S::Recovery && enemy->combat.current_state != S::BladeLock) {
            const float aim = std::atan2(-delta.x, -delta.z);
            enemy->yaw = lerpAngle(enemy->yaw, aim + PI, .25f);  // models face +Z; combat faces -Z
        }
        setCombatPose(enemy->combat, enemy->pos, enemy->yaw - PI);
        mind::MeleeIntent intent = mind::meleeThink(enemy->mind, enemy->melee, enemy->combat, playerCombat_, enemy->rng);
        advanceCombat(enemy->combat, intent.input);
        Vec3 velocity = intent.movement * (2.85f * combatMovement(enemy->combat));
        if (enemy->combat.current_state == S::Dodging)
            velocity = enemy->combat.dodgeDirection * lerpf(5.f, 2.f, enemy->combat.frame / 17.f);
        enemy->speed = 0;
        if (dot(velocity, velocity) > .0001f) {
            const World* home = combatWorld(enemy->home.x, enemy->home.z);
            // Contact steering uses live capsule clearance and the existing walkable component.
            // If a panic step hits cover, try either side instead of running in place.
            const Vec3 moves[] = {velocity, {-velocity.z, 0, velocity.x}, {velocity.z, 0, -velocity.x}};
            for (const Vec3 move : moves) {
                Vec3 next = enemy->pos + move * dt;
                if (!home || !home->owns(next.x, next.z) || home->blocked(next.x, next.z, NavGrid::kAgentRadius) ||
                    home->waterDepth(next.x, next.z) > .22f || std::hypot(next.x - feet.x, next.z - feet.z) < .68f) continue;
                next.y = home->height(next.x, next.z);
                int ix = 0, iz = 0;
                const auto& nav = home->nav();
                const float dist = std::hypot(next.x - enemy->pos.x, next.z - enemy->pos.z);
                if (std::fabs(next.y - enemy->pos.y) > dist * 1.35f ||
                    (!nav.empty() && (!nav.worldToCell(next.x, next.z, ix, iz) || !nav.walkable(ix, iz)))) continue;
                enemy->pos = next;
                enemy->speed = dist / dt;
                enemy->walkPhase += dist * (PI / .655f);
                break;
            }
        }
        setCombatPose(enemy->combat, enemy->pos, enemy->yaw - PI);
        const bool close = dot(delta, delta) < 3.f * 3.f;
        const bool contact = close && (playerCombat_.current_state == S::Active || enemy->combat.current_state == S::Active ||
                                       playerCombat_.current_state == S::BladeLock);
        const float enemyHealth = enemy->combat.health;
        const CombatEvent event = resolveCombat(playerCombat_, enemy->combat, contact && combatClear(feet, enemy->pos));
        if (enemy->combat.health < enemyHealth) enemy->recoilAt = time_;
        if (enemy->combat.current_state == S::Dead) enemy->fellAt = time_;
        if (event.cue != CombatCue::None) {
            mind::meleeLearn(enemy->mind, enemy->melee, event.cue);
            playCombatEvent(event);
        }
        if (playerCombat_.current_state == S::Dead) {
            respawnIn_ = 1.65f;
            cancelCombat(enemy->combat);
            duelKey_.clear();
            combatStatusOut_.store(3);
        } else if (enemy->combat.current_state == S::Dead) {
            enemy->speed = 0;
            duelKey_.clear();
            combatStatusOut_.store(0);
        } else {
            const auto state = enemy->combat.current_state;
            combatStatusOut_.store(state == S::BladeLock ? 2 : state == S::Staggered ? 5 :
                                    state == S::WindingUp && enemy->combat.strike == Strike::Perilous ? 4 : 1);
        }
    } else {
        playerCombat_.health = std::min(1.f, playerCombat_.health + dt * .09f * (1.f - coldK_));
        combatStatusOut_.store(0);
    }
    combatHealthOut_.store(playerCombat_.health);
    combatPostureOut_.store(playerCombat_.posture);
}

void Engine::playCombatEvent(CombatEvent event) {
    hitstopFrames_ = std::max(hitstopFrames_, event.hitstop);
    audio_.params.meleeKind.store(static_cast<int>(event.cue));
    audio_.params.meleeEvents.fetch_add(1);
    const bool bright = event.cue == CombatCue::Deflect || event.cue == CombatCue::Clash || event.cue == CombatCue::Break;
    combatKick_ = bright || event.cue == CombatCue::Deathblow ? .028f : .020f;
    const unsigned count = bright ? 30 : event.cue == CombatCue::Deathblow ? 36 : 14;
    for (unsigned i = 0; i < count; ++i) {
        auto& spark = combatSparks_[combatSparkNext_++ % 64];
        const float yaw = combatRng_.range(0, 2.f * PI), speed = combatRng_.range(1.2f, bright ? 6.5f : 3.4f);
        spark.pos = event.at;
        spark.vel = {std::cos(yaw) * speed, combatRng_.range(.4f, 4.6f), std::sin(yaw) * speed};
        spark.life = spark.maxLife = combatRng_.range(.11f, .38f);
        spark.color = bright ? (i % 3 == 0 ? 0xfff3b0 : 0xff992e) : (i % 3 == 0 ? 0xffc486 : 0xef4e35);
    }
}

void Engine::updateCombatSparks(float dt) {
    combatKick_ = std::max(0.f, combatKick_ - dt * .16f);
    // Swing roll impulse: kicked at cut start, springy overshoot back to level over
    // the swing + pickup. Runs on real time, so it reads through hitstop.
    {
        const float stiff = 120.f, damp = 13.f;
        swingRollVel_ += (-stiff * swingRoll_ - damp * swingRollVel_) * dt;
        swingRoll_ += swingRollVel_ * dt;
        if (std::fabs(swingRoll_) < 1e-4f && std::fabs(swingRollVel_) < 1e-3f)
            swingRoll_ = swingRollVel_ = 0.f;
    }
    combatShakePhase_ += dt * 120.f;  // ~19 Hz: the blade's ring through the hitstop
    for (auto& spark : combatSparks_) {
        if (spark.life <= 0) continue;
        spark.life -= dt;
        spark.pos += spark.vel * dt;
        spark.vel.y -= dt * 13.f;
    }
}
}  // namespace ash
