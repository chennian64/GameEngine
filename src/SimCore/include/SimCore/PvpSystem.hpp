#pragma once

#include "CoreBase/EntityHandle.hpp"
#include "CoreBase/Math.hpp"
#include "ObjectDB/ObjectTypes.hpp"
#include "SimCore/RpgWorldSystems.hpp"
#include "SimCore/TerrainMap.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wce {

enum class PvpMode : uint8_t {
    None = 0,
    Duel1v1,
    Arena1v1,
    Arena2v2,
    Arena3v3,
    BgCaptureFlag,
    BgDomination
};

enum class PvpMatchPhase : uint8_t {
    Idle = 0,
    DuelPending,   // 野外决斗邀请等待响应
    DuelCountdown, // 野外决斗 3 秒倒计时
    Preparing,     // 竞技场/战场准备室
    Active,        // 正式交战
    Settling       // 结算展示与等待离场
};

enum class PvpArenaMap : uint8_t {
    FourPillars = 0, // 四柱掩体竞技场
    TwinBridges,     // 双桥高台竞技场
    CentralAltar,    // 中央祭坛遗迹
    Custom           // 当前地图自定义竞技场
};

enum class DuelEndReason : uint8_t {
    None = 0,
    Defeat,      // 生命值触及 1 HP 非致死结算
    Forfeit,     // 主动认输
    OutOfBounds, // 离开决斗圈超时
    Declined,    // 目标拒绝决斗邀请
    Expired,     // 邀请超时未响应
    Invalidated  // 参与者失效/阵亡/离场
};

struct PvpBalanceConfig {
    float pvpDamageMult = 0.60f;            // PvP 全局伤害系数（防 PvE 爆发秒杀）
    float pvpHealMult = 0.85f;              // PvP 全局治疗与护盾系数
    float pvpCritDamageMult = 0.90f;        // PvP 暴击额外缩放系数
    float maxResilienceMitigation = 0.45f;  // 韧性最高减伤比例（45%）
    float maxHardCcSec = 6.0f;              // PvP 单次硬控基础时长上限（秒）
    float breakOnDamageHpPct = 0.05f;       // PvP 伤害破控阈值（目标最大生命值 5%）
    int32_t pvpCombatHoldTicks = 150;       // PvP 强战斗状态保底时长（5.0s @ 30Hz）
    int32_t trinketCooldownTicks = 3600;    // 角斗士徽章冷却（120s @ 30Hz）
    int32_t trinketCcImmunityTicks = 15;    // 角斗士徽章短暂免控窗口（0.5s @ 30Hz）
    float dampeningStartSec = 180.0f;       // 竞技场抑制起始时间
    float dampeningStepSec = 10.0f;         // 抑制递增间隔
    float dampeningStepPct = 0.02f;         // 每次递增抑制幅度
    float shadowSightSpawnSec = 90.0f;      // 暗影之眼首次刷新时间
    float shadowSightIntervalSec = 60.0f;   // 暗影之眼后续刷新间隔
    float shadowSightDurationSec = 15.0f;   // 暗影之眼拾取后持续时间
    float shadowSightDetectRadius = 18.0f;  // 暗影之眼反隐侦测半径（米）
    float stealthBaseDetectRadius = 4.5f;   // 敌对潜行英雄基础侦测半径（米）
    int32_t arenaPrepTicks = 900;           // 竞技场准备室倒计时（30s @ 30Hz）
    int32_t arenaReadyShortenTicks = 90;    // 全员就绪后缩短至 3s（90 ticks）
    float duelMaxRequestDist = 18.0f;       // 发起决斗最大距离（米）
    float duelRadius = 24.0f;               // 决斗圈半径（米）
    int32_t duelInviteTimeoutTicks = 900;   // 决斗邀请超时（30s @ 30Hz）
    int32_t duelCountdownTicks = 90;        // 决斗开战倒计时（3s @ 30Hz）
    int32_t duelOutOfBoundsTicks = 300;     // 离开决斗圈判负时长（10s @ 30Hz）
    bool normalizeGearInArena = true;       // 竞技场默认启用公平属性模板
    int32_t normalizedArenaLevel = 60;      // 公平模板统一英雄等级
    int32_t normalizedItemLevel = 86;       // 公平模板装等（T3/86 级标准套装）
    float normalizedArenaResilience = 0.25f; // 公平模板基础 PvP 韧性（25%）
    bool operator==(const PvpBalanceConfig&) const = default;
};

struct PvpCustomArenaConfig {
    bool enabled = false;
    std::string displayName = "自定义竞技场";
    int32_t defaultMode = 0;   // 0=1v1, 1=2v2, 2=3v3
    int32_t maxMatchSec = 600; // 单局硬上限（秒）
    std::array<Vec2, 3> team1Spawns{Vec2{7.5f, 22.0f}, Vec2{6.5f, 19.5f}, Vec2{6.5f, 24.5f}};
    std::array<Vec2, 3> team2Spawns{Vec2{48.5f, 22.0f}, Vec2{49.5f, 19.5f}, Vec2{49.5f, 24.5f}};
    std::array<Vec2, 2> shadowSightPositions{Vec2{28.0f, 12.0f}, Vec2{28.0f, 32.0f}};
    std::vector<std::string> gateIds; // 准备室大门 InteractableDef::id 列表（倒计时结束自动开启）
    bool operator==(const PvpCustomArenaConfig&) const = default;
};

struct PvpDuelRecord {
    bool active = false;
    PvpMatchPhase phase = PvpMatchPhase::Idle;
    EntityHandle challenger = kInvalidEntity;
    EntityHandle target = kInvalidEntity;
    int32_t challengerOwner = 0;
    int32_t targetOwner = 0;
    // 决斗结束后精准还原双方原有外交关系与共享标记
    AllianceState prevRelAB = AllianceState::Ally;
    AllianceState prevRelBA = AllianceState::Ally;
    bool prevVisAB = false;
    bool prevVisBA = false;
    bool prevLootAB = false;
    bool prevLootBA = false;
    bool allianceOverridden = false;
    Vec2 flagPos{};
    float radius = 24.0f;
    std::string flagInteractableId;
    int32_t phaseRemainTicks = 0;
    std::array<int32_t, 2> outOfBoundsTicks{0, 0};
    // 最近一次决斗结算结果（供 UI / 测试查询）
    EntityHandle lastWinner = kInvalidEntity;
    EntityHandle lastLoser = kInvalidEntity;
    DuelEndReason lastEndReason = DuelEndReason::None;
    uint32_t completedDuels = 0;
};

struct PvpPlayerRecord {
    int32_t playerId = 1;
    int32_t teamId = 1; // 1 = 蓝队(联盟), 2 = 红队(部落), 0 = FFA
    EntityHandle heroHandle = kInvalidEntity;
    std::string heroClass;
    bool isBot = false;
    bool ready = false;
    bool alive = true;
    int32_t kills = 0;
    int32_t deaths = 0;
    int32_t assists = 0;
    int32_t objectiveScore = 0;
    double damageDealt = 0.0;
    double healingDone = 0.0;
    double ccSecondsApplied = 0.0;
    int32_t ratingDelta = 0;
    int32_t honorGained = 0;
};

struct PvpMatchState {
    bool active = false;
    PvpMode mode = PvpMode::None;
    PvpMatchPhase phase = PvpMatchPhase::Idle;
    PvpArenaMap arenaMap = PvpArenaMap::FourPillars;
    uint64_t seed = 20261229ULL;
    bool gearNormalized = true;
    bool gatesOpen = false;
    std::string displayName;
    int32_t phaseRemainTicks = 0;
    int32_t matchElapsedTicks = 0;
    int32_t maxMatchTicks = 30 * 600; // 10 分钟硬上限
    float dampeningRatio = 0.0f;      // [0.0 .. 0.80]
    int32_t shadowSightSpawnsCount = 0;
    int32_t nextShadowSightTick = 0;
    std::array<Vec2, 2> shadowSightPositions{};
    std::vector<std::string> gateIds;
    std::array<Vec2, 3> team1Spawns{};
    std::array<Vec2, 3> team2Spawns{};
    std::array<int32_t, 3> teamScore{0, 0, 0}; // 1=蓝队, 2=红队
    int32_t winnerTeam = 0;           // 0=平局/进行中, 1=蓝胜, 2=红胜
    std::string endReason;
    std::vector<PvpPlayerRecord> players;
};

struct GeneratedArenaLayout {
    TerrainMap terrain;
    std::vector<InteractableDef> interactables;
    std::array<Vec2, 3> team1Spawns{};
    std::array<Vec2, 3> team2Spawns{};
    std::array<Vec2, 2> shadowSightPositions{};
    std::vector<std::string> gateIds;
    WeatherType weather = WeatherType::Clear;
    float startHour = 14.0f;
    std::string displayName;
};

class PvpArenaGenerator {
public:
    static GeneratedArenaLayout Generate(PvpArenaMap map, uint64_t seed = 20261229ULL);
    static const char* ArenaMapNameZh(PvpArenaMap map) noexcept;
    static int32_t TeamSizeForMode(PvpMode mode) noexcept;
};

// Pure deterministic PvP math helpers (tested directly & consumed by SimWorld)
inline float ComputeResilienceMitigation(const PvpBalanceConfig& cfg, float resilienceFraction) noexcept {
    return std::clamp(resilienceFraction, 0.0f, std::clamp(cfg.maxResilienceMitigation, 0.0f, 0.80f));
}

inline float ComputePvpDamageMultiplier(const PvpBalanceConfig& cfg, float targetResilienceFraction) noexcept {
    const float base = std::max(0.05f, cfg.pvpDamageMult);
    const float mit = ComputeResilienceMitigation(cfg, targetResilienceFraction);
    return base * (1.0f - mit);
}

inline float ComputePvpHealMultiplier(const PvpBalanceConfig& cfg, float dampeningRatio) noexcept {
    const float base = std::max(0.05f, cfg.pvpHealMult);
    const float damp = std::clamp(dampeningRatio, 0.0f, 0.80f);
    return base * (1.0f - damp);
}

inline float ClampPvpHardCcDurationSec(const PvpBalanceConfig& cfg, float requestedSec) noexcept {
    if (requestedSec <= 0.0f) return requestedSec;
    return std::min(requestedSec, std::max(0.5f, cfg.maxHardCcSec));
}

inline float ComputePvpStealthDetectRadius(const PvpBalanceConfig& cfg, int32_t viewerLevel, int32_t targetLevel) noexcept {
    const float lvlDelta = static_cast<float>(viewerLevel - targetLevel);
    return std::clamp(cfg.stealthBaseDetectRadius + lvlDelta * 0.35f, 2.0f, 8.5f);
}

struct PvpPlayerProfile {
    int32_t honorPoints = 0;          // 累计可用 PvP 荣誉点数
    int32_t arenaRating = 1500;       // 当前竞技场等级分
    int32_t peakArenaRating = 1500;   // 赛季历史最高竞技场评分
    int32_t arenaWins = 0;            // 竞技场胜场数
    int32_t arenaMatches = 0;         // 竞技场总场次
    int32_t duelWins = 0;             // 野外 1v1 决斗胜场数
    std::vector<std::string> claimedMilestones; // 已领取的赛季里程碑 ID（升序去重）
    bool operator==(const PvpPlayerProfile&) const = default;
};

struct PvpRewardEntry {
    std::string itemId;
    std::string setId;
    ArmorClass armorClass = ArmorClass::Plate;
    int32_t tier = 4;                 // 4 = T4 角斗士(传奇94), 5 = T5 残酷角斗士(神话99)
    bool isWeapon = false;            // true = 武器/副手盾/魔典，false = 6部位防具
    int32_t honorCost = 350;          // 兑换消耗荣誉点数
    int32_t minRating = 0;            // 所需历史最高竞技场评分（0 = 无评分要求）
    int32_t minWinsUnlock = 0;        // 胜场保底解锁（arenaWins >= minWinsUnlock 同样可解锁）
    bool operator==(const PvpRewardEntry&) const = default;
};

struct PvpMilestoneDef {
    std::string id;
    std::string titleZh;
    std::string descZh;
    int32_t tier = 4;                 // 4 or 5
    bool grantsWeapon = false;        // true = 发放本职业配套 PvP 武器，false = 发放本甲系头+胸 2 件套
    int32_t reqWins = 1;              // 达标胜场（满足 reqWins 或 peakArenaRating >= reqRating 即可领）
    int32_t reqRating = 0;            // 达标评分（0 = 仅按胜场解锁）
    std::vector<std::string> customItemIds; // 可选：非空时优先直接发放这些物品，留空按职业自动匹配 T4/T5 装备
    bool operator==(const PvpMilestoneDef&) const = default;
};

struct PvpRewardConfig {
    // 单局竞技场与决斗荣誉/评分奖励数值（可在地图编辑器中可视化调优）
    int32_t arenaWinHonor = 150;
    int32_t arenaDrawHonor = 75;
    int32_t arenaLossHonor = 50;
    int32_t arenaWinRating = 24;
    int32_t arenaLossRating = -16;
    int32_t duelWinHonor = 40;
    int32_t duelLossHonor = 15;
    // 自定义兑换目录与赛季里程碑（false = 使用引擎内置 72 件 T4/T5 套装武器与 4 档里程碑）
    bool customizeCatalog = false;
    std::vector<PvpRewardEntry> catalog;
    bool customizeMilestones = false;
    std::vector<PvpMilestoneDef> milestones;
    bool operator==(const PvpRewardConfig&) const = default;
};

const std::vector<PvpRewardEntry>& GetPvpRewardCatalog() noexcept;
const PvpRewardEntry* FindPvpRewardEntry(std::string_view itemId) noexcept;
const std::vector<PvpMilestoneDef>& GetPvpMilestoneDefs() noexcept;
std::vector<std::string> ResolveMilestoneRewardItems(std::string_view milestoneId, HeroClass heroClass);

void MixPvpStateHash(uint64_t& h, const PvpDuelRecord& duel, const PvpMatchState& match) noexcept;
void MixPvpRewardStateHash(uint64_t& h,
                           const std::array<PvpPlayerProfile, 8>& profiles,
                           const std::array<std::vector<std::string>, 8>& pendingRewards) noexcept;

} // namespace wce
