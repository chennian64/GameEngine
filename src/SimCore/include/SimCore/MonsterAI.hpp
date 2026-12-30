#pragma once

#include "CoreBase/EntityHandle.hpp"
#include "CoreBase/Math.hpp"
#include "ObjectDB/ObjectTypes.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace wce {

enum class AIState : uint8_t {
    Idle = 0,     // 待机警戒
    Patrol,       // 巡逻行进
    Chase,        // 仇恨追击
    Combat,       // 激战 / 施法
    Flee,         // 残血逃跑
    ReturnLeash   // 脱战回巢
};

inline const char* AIStateNameZh(AIState s) noexcept {
    switch (s) {
        case AIState::Idle:        return "待机警戒";
        case AIState::Patrol:      return "巡逻行进";
        case AIState::Chase:       return "仇恨追击";
        case AIState::Combat:      return "战斗交锋";
        case AIState::Flee:        return "残血逃跑";
        case AIState::ReturnLeash: return "脱战回巢";
    }
    return "待机";
}

struct ThreatEntry {
    EntityHandle source;
    float threat = 0.0f;
};

// Deterministic Monster AI Finite State Machine Component
struct MonsterAIComp {
    AIProfile profile = AIProfile::LaneAttacker;
    AIState state = AIState::Idle;
    std::string aiScript; // optional named script tag matched by Engine.RegisterAI(tag, fn)
    Vec2 homePos{0.0f, 0.0f};
    float leashRange = 10.0f;
    float fleeHpRatio = 0.0f;
    bool enraged = false;
    bool openingCastStaggered = false; // staggers pack opening casts on combat entry
    int32_t thinkCooldownTicks = 0;
    int32_t spellCooldownTicks = 0;
    int32_t kiteCooldownTicks = 0;    // ranged back-off cadence guard
    int32_t dangerCooldownTicks = 0;  // hostile ground-zone escape cadence guard
    int32_t returnLeashTicks = 0;     // ticks spent returning home; prevents infinite evade loops
    int32_t returnLeashStuckCount = 0;
    EntityHandle primaryThreatTarget = kInvalidEntity;
    std::vector<Vec2> patrolWaypoints;
    std::size_t patrolIdx = 0;
    // Stored as vector sorted deterministically (never unordered_map!)
    std::vector<ThreatEntry> threatTable;

    void addThreat(EntityHandle attacker, float amount) {
        if (!attacker.valid() || amount <= 0.0f) return;
        for (auto& e : threatTable) {
            if (e.source == attacker) {
                e.threat += amount;
                return;
            }
        }
        threatTable.push_back({attacker, amount});
    }

    void clearThreat() {
        threatTable.clear();
        primaryThreatTarget = kInvalidEntity;
    }

    void decayThreat(float factor) {
        for (auto& e : threatTable) e.threat *= factor;
        threatTable.erase(std::remove_if(threatTable.begin(), threatTable.end(),
                                         [](const ThreatEntry& e) { return e.threat < 0.5f; }),
                          threatTable.end());
    }
};

} // namespace wce
