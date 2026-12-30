#pragma once

#include "CoreBase/EntityHandle.hpp"
#include "CoreBase/Math.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace wce {

// ---- 1. Faction & Diplomacy Alliance Matrix ----
enum class AllianceState : uint8_t {
    Ally = 0,
    Enemy,
    NeutralFriendly,
    NeutralHostile
};

struct AllianceMatrix {
    static constexpr int32_t kMaxPlayers = 13; // 0=NeutralFriendly, 1..12=Players, 7=NeutralHostile Creeps
    std::array<std::array<AllianceState, kMaxPlayers>, kMaxPlayers> rel{};
    std::array<std::array<bool, kMaxPlayers>, kMaxPlayers> sharedVision{};
    std::array<std::array<bool, kMaxPlayers>, kMaxPlayers> sharedExpGold{};

    AllianceMatrix() { resetDefault(); }

    void resetDefault() {
        for (int a = 0; a < kMaxPlayers; ++a) {
            for (int b = 0; b < kMaxPlayers; ++b) {
                sharedVision[a][b] = (a == b);
                sharedExpGold[a][b] = (a == b);
                if (a == b) {
                    rel[a][b] = AllianceState::Ally;
                } else if (a == 0 || b == 0) {
                    rel[a][b] = AllianceState::NeutralFriendly;
                } else if (a == 7 || b == 7) {
                    rel[a][b] = AllianceState::NeutralHostile;
                } else {
                    rel[a][b] = AllianceState::Enemy;
                }
            }
        }
    }

    void setRelation(int32_t a, int32_t b, AllianceState state, bool mutual = true, bool shareVis = false, bool shareLoot = false) {
        if (a < 0 || a >= kMaxPlayers || b < 0 || b >= kMaxPlayers || a == b) return;
        rel[a][b] = state;
        sharedVision[a][b] = (state == AllianceState::Ally) && shareVis;
        sharedExpGold[a][b] = (state == AllianceState::Ally) && shareLoot;
        if (mutual) {
            rel[b][a] = state;
            sharedVision[b][a] = sharedVision[a][b];
            sharedExpGold[b][a] = sharedExpGold[a][b];
        }
    }

    bool isEnemy(int32_t a, int32_t b) const noexcept {
        if (a < 0 || a >= kMaxPlayers || b < 0 || b >= kMaxPlayers) return false;
        auto s = rel[a][b];
        return s == AllianceState::Enemy || s == AllianceState::NeutralHostile;
    }

    bool isAlly(int32_t a, int32_t b) const noexcept {
        if (a < 0 || a >= kMaxPlayers || b < 0 || b >= kMaxPlayers) return false;
        return rel[a][b] == AllianceState::Ally;
    }

    bool sharesVision(int32_t viewer, int32_t source) const noexcept {
        if (viewer < 0 || viewer >= kMaxPlayers || source < 0 || source >= kMaxPlayers) return false;
        return viewer == source || sharedVision[viewer][source];
    }

    bool sharesExpAndGold(int32_t killer, int32_t ally) const noexcept {
        if (killer < 0 || killer >= kMaxPlayers || ally < 0 || ally >= kMaxPlayers) return false;
        return killer != ally && sharedExpGold[killer][ally];
    }
};

// ---- 2. NPC Dialogue Tree & Quest Giver System ----
struct DialogueChoiceDef {
    std::string text;
    std::string nextNodeId;        // "" closes dialogue
    int32_t reqHeroLevel = 0;      // 0 = no restriction
    std::string reqItemId;         // "" = none
    std::string reqQuestId;        // "" = none
    bool reqQuestCompleted = false;
    std::string grantQuestId;      // accepts/activates this quest
    std::string completeQuestId;   // turns in & completes this quest
    std::string giveItemId;        // optional gift item
    int32_t rewardGold = 0;
    std::string luaEventTag;       // fires OnDialogueChoice with this tag
    // 奖励类选项（给金币/物品）默认一次性领取，防止反复点击刷奖励；设为 false 可重复领取。
    bool once = true;
};

struct DialogueNodeDef {
    std::string id;
    std::string speaker;
    std::string bodyText;
    std::vector<DialogueChoiceDef> choices;
};

struct DialogueTreeDef {
    std::string id;
    std::string npcName;
    std::string startNodeId = "start";
    std::vector<DialogueNodeDef> nodes;
};

struct ActiveDialogueSession {
    bool open = false;
    EntityHandle hero = kInvalidEntity;
    EntityHandle npc = kInvalidEntity;
    std::string dialogueId;
    std::string currentNodeId;
};

// ---- 3. Interactable World Objects & Destructibles ----
enum class InteractableKind : uint8_t {
    Waygate = 0,        // Teleports unit from pos -> targetPos
    DestructibleChest,  // Attackable chest dropping lootTableId
    DestructibleGate,   // Attackable gate that unblocks terrain walkability when destroyed
    HealingFountain,    // Restores HP & MP in aura radius
    SwitchTrap,         // Stepping on it triggers damage/buff or opens linkedGateId
    DuelFlag,           // v49: 1v1 PvP duel banner marking arena center & radius
    ShadowSightCrystal  // v49: Arena anti-stealth crystal (15s wide stealth detection on pickup)
};

struct InteractableDef {
    std::string id;
    std::string name;
    InteractableKind kind = InteractableKind::Waygate;
    Vec2 pos{16.0f, 16.0f};
    Vec2 targetPos{24.0f, 16.0f}; // For Waygate
    float radius = 1.6f;
    float maxHp = 250.0f;         // For Destructibles
    float hp = 250.0f;
    bool destroyed = false;
    bool active = true;
    std::string lootTableId;      // Dropped on chest/destructible destruction
    std::string linkedId;         // For SwitchTrap -> opens DestructibleGate id
    float effectValue = 25.0f;    // Heal/sec for Fountain or Damage for Trap
    int32_t cooldownTicks = 0;
    // Prototype-driven BakedDestructibleProto binding (optional; defaults keep aggregate init compatible)
    std::string destructibleProtoId;
    float armor = 0.0f;
    int32_t lumberYield = 0;
    bool blocksPath = false;
    bool blocksSight = false;
    std::string sfxHit;
    std::string sfxDeath;
    float explosionRadius = 0.0f;
    float explosionDamage = 0.0f;
    std::vector<std::pair<std::string, float>> inlineDrops; // Per-proto independent-chance drops (appended to keep aggregate init compatibility)
    float yaw = 0.0f;   // Per-instance visual rotation (radians, Y axis)
    float scale = 0.0f; // Per-instance visual scale (0 = inherit prototype/default)
    int32_t triggerCooldownTicks = 0; // Authoring: cooldown applied after triggering; 0 = kind default (waygate 45 / trap 90)
    float lootChanceMult = 1.0f; // Non-guaranteed chest/loot chance multiplier (1 = unchanged)
};

// ---- 4. Creep Camps & Boss Multi-Phase ----
struct CreepCampDef {
    std::string id;
    std::string name;
    std::string protoId = "unit.base.melee";
    int32_t owner = 7; // Neutral Hostile Creeps by default!
    Vec2 pos{12.0f, 10.0f};
    int32_t maxAlive = 3;
    float respawnSec = 25.0f;
    float triggerProximity = 0.0f; // 0 = always active, >0 = spawns when player hero enters range
    std::vector<Vec2> patrolWaypoints;
    // Runtime state (not serialized to authoring JSON)
    std::vector<EntityHandle> liveHandles;
    int32_t respawnTimerTicks = 0;
    bool triggered = false;
    bool initialSpawnDone = false;
    int32_t level = 0; // 0 = prototype level; >0 = fixed camp monster level (open-world zone difficulty)
    float patrolRadius = 0.0f; // 0 = default 1.8m spawn scatter; >0 = spawn scatter radius around pos
};

// ---- 5. Day/Night Clock, Dynamic Weather & BGM Zones ----
enum class WeatherType : uint8_t {
    Clear = 0,
    Rain,
    Snow,
    Fog
};

struct WorldClockState {
    float timeOfDay = 10.0f;      // 0..24 hours (starts 10:00 AM)
    float dayLengthSec = 120.0f;  // 120 real seconds per 24h cycle
    bool paused = false;
    WeatherType weather = WeatherType::Clear;

    bool isNight() const noexcept { return timeOfDay < 6.0f || timeOfDay >= 18.0f; }
    float sightMultiplier() const noexcept { return isNight() ? 0.65f : 1.0f; }
};

struct BgmZoneDef {
    std::string regionId;
    std::string bgmTrack; // e.g. "town_peace", "battle_epic", "boss_dread"
    std::string nightTrack; // optional override played at night; empty = keep bgmTrack
    int32_t priority = 0;   // higher wins when regions overlap
    std::vector<std::string> playlist; // optional rotation; overrides bgm/night tracks when non-empty
    float trackSeconds = 90.0f;        // seconds per playlist entry
};

// ---- 6. Scheduled Spawn Waves & Computer Player Operations AI ----
struct WaveDef {
    std::string id;
    std::string name;
    std::string protoId = "unit.base.melee";
    int32_t owner = 7;
    Vec2 spawnPos{8.0f, 16.0f};
    Vec2 targetPos{60.0f, 36.0f};
    int32_t count = 3;            // units spawned per wave
    float firstDelaySec = 8.0f;   // delay before wave 1
    float intervalSec = 25.0f;    // time between waves
    int32_t maxWaves = 0;         // 0 = infinite
    // Runtime state (not serialized to authoring JSON)
    int32_t wavesSpawned = 0;
    int32_t timerTicks = 0;
    std::string targetRegionId;   // if set, overrides targetPos with the region centre
    bool announce = true;         // show the floating wave banner on spawn
};

enum class AiConditionKind : uint8_t {
    Always = 0,
    GoldAtLeast,
    LumberAtLeast,
    CombatUnitsAtLeast,
    HeroLevelAtLeast,
    EnemyNearBase
};

enum class AiActionKind : uint8_t {
    TrainUnit = 0,
    AttackMove,
    ResearchUpgrade,
    SetAttackTarget,
    BuildStructure
};

// One visual AI rule: condition -> action. Evaluated on a per-player cooldown.
struct AiRule {
    bool enabled = true;
    AiConditionKind condition = AiConditionKind::Always;
    float threshold = 0.0f;
    AiActionKind action = AiActionKind::TrainUnit;
    std::string param;          // unit proto id / upgrade id
    Vec2 target{60.0f, 36.0f};  // used by AttackMove / SetAttackTarget
    float cooldownSec = 10.0f;
    // Runtime only (not serialized)
    int32_t cooldownTicks = 0;
};

struct AiUnitWeight {
    std::string unit;     // unit proto id
    float weight = 1.0f;  // relative share of the training queue
};

struct AiPlayerDef {
    int32_t player = 2;
    bool enabled = true;
    std::vector<std::string> trainOrder; // unit proto ids auto-trained round-robin
    // Optional weighted composition. When non-empty it overrides trainOrder for auto-training,
    // producing the same deterministic repeating schedule for every run of the map.
    std::vector<AiUnitWeight> composition;
    float trainIntervalSec = 6.0f;       // seconds between train attempts
    float attackIntervalSec = 45.0f;     // seconds between attack waves
    Vec2 attackTargetPos{60.0f, 36.0f};
    int32_t maxCombatUnits = 16;         // cap before training more
    // AI Editor depth: difficulty scales tempo, buildOrder is a real construction queue,
    // scouting periodically sends one idle unit out, retreat pulls wounded units home.
    int32_t difficulty = 1;              // 0 easy / 1 normal / 2 hard
    std::vector<std::string> buildOrder; // structure proto ids, built in order
    float buildIntervalSec = 10.0f;
    float scoutIntervalSec = 90.0f;
    float retreatHpPct = 0.20f;
    // Expansion: periodically build `expandBuilding` next to a gold mine far from the main base.
    std::string expandBuilding;          // "" disables expansion
    float expandIntervalSec = 0.0f;      // <= 0 disables expansion
    // Hero ability usage: periodically cast the first ready ability at a nearby enemy.
    bool heroAutoCast = true;
    float heroCastIntervalSec = 5.0f;
    std::vector<AiRule> rules;           // visual AI rule list (evaluated after the base loop)
    // Runtime state (not serialized to authoring JSON)
    int32_t trainTimerTicks = 0;
    int32_t attackTimerTicks = 0;
    int32_t buildTimerTicks = 0;
    int32_t scoutTimerTicks = 0;
    int32_t expandTimerTicks = 0;
    int32_t heroCastTimerTicks = 0;
    std::size_t trainIdx = 0;
    std::size_t buildIdx = 0;
};

} // namespace wce
