#pragma once

#include "CoreBase/Math.hpp"
#include "SimCore/RpgWorldSystems.hpp"
#include "SimCore/TerrainMap.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace wce {

enum class DungeonDifficulty : uint8_t {
    Normal = 0,     // 1.0x
    Heroic,         // 1.45x
    Mythic,         // 2.0x
    MythicPlus      // 2.0x * (1.12 ^ (level - 1))
};

enum class DungeonTheme : uint8_t {
    ScarletMonastery = 0, // 血色修道院
    MoltenCore,           // 熔火之心
    IcecrownCitadel,      // 冰冠堡垒
    Stratholme,           // 斯坦索姆
    BlackTemple,          // 黑暗神殿
    Naxxramas,            // 纳克萨玛斯 (克尔苏加德)
    SunwellPlateau,       // 太阳之井高地 (基尔加丹)
    MountHyjal,           // 海加尔山之战 (阿克蒙德)
    BlackwingLair,        // 黑翼之巢 (奈法利安)
    OnyxiasLair,          // 奥妮克希亚的巢穴 (奥妮克希亚)
    TempleOfAhnQiraj,     // 安其拉神殿 (克苏恩)
    TempestKeep,          // 风暴要塞 (凯尔萨斯)
    SerpentshrineCavern   // 毒蛇神殿 (瓦斯琪女士)
};
constexpr int32_t kDungeonThemeCount = 13;

// Bitmask flags for Mythic+ Dungeon Affixes
enum DungeonAffixFlags : uint32_t {
    Affix_None       = 0,
    Affix_Fortified  = 1u << 0, // 强韧：非Boss小怪血量+25%、伤害+15%
    Affix_Tyrannical = 1u << 1, // 残暴：Boss 血量+35%、伤害+25%
    Affix_Raging     = 1u << 2, // 暴怒：怪物血量<30%时伤害+45%
    Affix_Bolstering = 1u << 3, // 激励：怪物死后强化周围友军
    Affix_Volcanic   = 1u << 4, // 火山：周期性脚下喷发火焰
    Affix_Bursting   = 1u << 5, // 崩裂：非首领怪物死亡时，全体英雄受到其最大生命值 4% 的暗影伤害
    Affix_Sanguine   = 1u << 6, // 血池：非首领怪物死亡时留下 8 秒血池，站在其中的英雄持续受到暗影伤害
    Affix_Quaking    = 1u << 7, // 震地：每 20 秒在所有英雄脚下生成 2 秒预警的地震，离开红圈可躲避
    Affix_Grievous   = 1u << 8  // 重伤：英雄生命值低于 90% 时每秒流失 1.2% 最大生命值
};

// 大秘境词缀池：基础词缀（2 层起，强韧/残暴按种子轮换）+ 6 层解锁池
constexpr uint32_t kDungeonBaseAffixes = Affix_Fortified | Affix_Tyrannical;
constexpr uint32_t kDungeonPoolAffixes = Affix_Raging | Affix_Bolstering | Affix_Volcanic |
                                         Affix_Bursting | Affix_Sanguine | Affix_Quaking | Affix_Grievous;
constexpr uint32_t kDungeonAllAffixes = kDungeonBaseAffixes | kDungeonPoolAffixes;

// 钥石闭环：钥石等级范围与词缀解锁表（WoW 式：层数越高词缀越多，按层数解锁 + 按种子轮换）
constexpr int32_t kMinKeystoneLevel = 2;
constexpr int32_t kMaxKeystoneLevel = 20;
// 副本等级上限：与英雄等级上限（heroMaxLevel 默认 60）保持一致，避免高等级英雄被钳到低层。
constexpr int32_t kMaxDungeonLevel = 60;

// 指定钥石层数下生效的词缀总数量：Lv1=0，Lv2-3=1，Lv4-6=2，Lv7-9=3，Lv10-12=4，Lv13+=5
inline constexpr int32_t DungeonAffixCountForLevel(int32_t keystoneLevel) noexcept {
    if (keystoneLevel <= 1) return 0;
    if (keystoneLevel <= 3) return 1;
    if (keystoneLevel <= 6) return 2;
    if (keystoneLevel <= 9) return 3;
    if (keystoneLevel <= 12) return 4;
    return 5;
}

// 第 slotIndex 个词缀槽位（0..4）解锁所需的最低钥石层数
inline constexpr int32_t DungeonAffixUnlockLevelForSlot(int32_t slotIndex) noexcept {
    switch (slotIndex) {
        case 0: return 2;
        case 1: return 4;
        case 2: return 7;
        case 3: return 10;
        case 4: return 13;
        default: return 99;
    }
}

// 按 (钥石层数, 轮换种子) 确定性生成大秘境词缀组合：基础槽为强韧/残暴轮换，其余槽位从词缀池洗牌抽取。
uint32_t RollDungeonAffixesForLevel(int32_t keystoneLevel, uint64_t rotationSeed) noexcept;
// 单个词缀位的中文名（未知返回 ""）。
const char* DungeonAffixNameZh(uint32_t singleFlag) noexcept;
// 词缀掩码 -> "强韧 / 火山 / 重伤"
std::string DungeonAffixNamesZh(uint32_t affixes);

// Data-driven Game Balance & Dungeon Scaling Parameters (editable in WorldEditor & via Lua!)
struct GameBalanceConfig {
    float hpScalePerLevel = 0.22f;          // +22% HP per dungeon level
    float hpScaleQuadratic = 0.015f;        // +1.5% * level^2 HP (keeps pace with gear-driven DPS growth)
    float dmgScalePerLevel = 0.18f;         // +18% Damage per dungeon level
    float armorScalePerLevel = 1.8f;        // +1.8 flat Armor per dungeon level (Lv.60 Mythic ~144 bonus armor -> ~55-60% DR, balanced physical vs magic)
    float expScalePerLevel = 0.25f;         // +25% EXP bounty per level
    float goldScalePerLevel = 0.25f;        // +25% Gold bounty per level
    float partySizeHpBonus = 0.30f;         // +30% HP per extra hero beyond 1
    float partySizeDmgBonus = 0.15f;        // +15% DMG per extra hero beyond 1
    float heroicMultiplier = 1.45f;
    float mythicMultiplier = 2.00f;
    float mythicPlusExpBase = 1.12f;        // Exponential keystone scaling per tier
    float globalPlayerDmgMult = 1.0f;       // Global player damage balance knob
    float globalMonsterDmgMult = 1.0f;      // Global monster damage balance knob
    // Hero Auto-AI policy knobs (visualized in WorldEditor AI tab & persisted per-map)
    bool heroAiDefaultEnabled = false;      // Enable Player 1 hero auto-pilot on map start
    bool heroAiAutoSpendPoints = true;      // Auto spend skill & talent points
    bool heroAiAutoEquip = true;            // Auto equip higher-score class gear
    bool heroAiAutoUsePotions = true;       // Auto drink HP/MP potions in combat
    bool heroAiAutoLoot = true;             // Auto walk to nearby ground drops when calm
    bool heroAiAutoDungeon = true;          // Auto enter level-appropriate dungeon after calm period (Lv.40+ 自动；Lv.1-39 仅手动普通副本)
    bool heroAiAutoRepair = true;           // Auto repair damaged equipment (open world & companions)
    bool heroAiAutoSellUnusable = true;     // Auto sell equipment unusable/obsolete for self & all companions
    bool heroAiAutoBuyUpgrades = true;      // Auto buy higher-level/better gear from friendly shops for self & companions
    bool heroAiAutoEnchant = true;          // Auto salvage unneeded gear & enchant equipment at Enchanter NPC
    bool heroAiAutoGem = true;              // Auto craft/socket gems onto equipment at Enchanter NPC
    bool heroAiAutoGlyph = true;            // Auto learn class glyphs & inscribe the best ones
    bool heroAiAutoMount = true;            // Auto learn/buy mounts and summon the fastest usable mount for travel
    float heroAiHealPotionHpRatio = 0.45f;  // HP ratio threshold for healing potion
    float heroAiManaPotionRatio = 0.30f;    // Mana ratio threshold for mana potion
    float heroAiLootSearchRadius = 40.0f;   // Ground loot search radius (meters)
    float heroAiDungeonCalmSec = 5.0f;      // Seconds without enemies before auto-entering dungeon
};

struct ScaledMonsterStats {
    float hpMult = 1.0f;
    float dmgMult = 1.0f;
    float bonusArmor = 0.0f;
    float expMult = 1.0f;
    float goldMult = 1.0f;
};

struct DungeonRoom {
    int32_t id = 0;
    std::string kind; // "start", "combat", "elite", "treasure", "boss"
    Rect bounds;
    Vec2 center;
};

struct DungeonRunState {
    bool active = false;
    DungeonTheme theme = DungeonTheme::MoltenCore;
    DungeonDifficulty difficulty = DungeonDifficulty::Normal;
    int32_t level = 1; // 1..20
    uint32_t affixes = Affix_None;
    uint64_t seed = 20261225ULL;
    std::string displayName;
    int32_t totalMonsters = 0;
    int32_t killedMonsters = 0;
    bool bossDefeated = false;
    bool completed = false;
    // P0-2: Mythic+ keystone timer, enemy-forces gate & exit portal
    bool timed = false;                 // true on Mythic+ (keystone run with a time limit)
    float timeLimitSec = 0.0f;          // keystone time limit
    int32_t elapsedTicks = 0;           // ticks spent inside the dungeon
    int32_t deathPenaltySec = 0;        // accumulated time lost to deaths (-5s each)
    bool timedOut = false;              // time limit already exceeded
    int32_t enemyForcesRequired = 0;    // 100% enemy forces = totalMonsters
    int32_t keystoneUpgrade = 0;        // +1 / +2 / +3 from completion time
    int32_t keystoneLevelBefore = 0;    // 本次大秘境开始时的钥石等级（非大秘境为 0）
    int32_t keystoneLevelAfter = 0;     // 写回后的钥石等级（进行中=当前层数；超时=不变；放弃=降级后）
    bool keystoneDowngraded = false;    // 是否因未通关离场而触发钥石降级
    bool returnPortalSpawned = false;   // "返回艾泽拉斯" portal created after clearing
    Vec2 returnPortalPos{};
    float remainingSec() const noexcept {
        return std::max(0.0f, timeLimitSec - static_cast<float>(elapsedTicks) * (1.0f / 30.0f)
                              - static_cast<float>(deathPenaltySec));
    }
    bool enemyForcesComplete() const noexcept {
        return enemyForcesRequired <= 0 || killedMonsters >= enemyForcesRequired;
    }
    Vec2 startSpawnPos{4.0f, 16.0f};
    Vec2 bossRoomCenter{26.0f, 16.0f};
    std::vector<DungeonRoom> rooms;
};

struct GeneratedDungeonLayout {
    TerrainMap terrain;
    std::vector<InteractableDef> interactables;
    std::vector<CreepCampDef> creepCamps;
    DungeonRunState runState;
    WeatherType weather = WeatherType::Clear;
    float startHour = 12.0f;
};

inline const char* DungeonThemeNameZh(DungeonTheme t) noexcept {
    switch (t) {
        case DungeonTheme::ScarletMonastery: return "血色修道院";
        case DungeonTheme::MoltenCore:       return "熔火之心";
        case DungeonTheme::IcecrownCitadel:  return "冰冠堡垒";
        case DungeonTheme::Stratholme:       return "斯坦索姆";
        case DungeonTheme::BlackTemple:      return "黑暗神殿";
        case DungeonTheme::Naxxramas:          return "纳克萨玛斯";
        case DungeonTheme::SunwellPlateau:     return "太阳之井高地";
        case DungeonTheme::MountHyjal:         return "海加尔山之战";
        case DungeonTheme::BlackwingLair:      return "黑翼之巢";
        case DungeonTheme::OnyxiasLair:        return "奥妮克希亚的巢穴";
        case DungeonTheme::TempleOfAhnQiraj:   return "安其拉神殿";
        case DungeonTheme::TempestKeep:        return "风暴要塞";
        case DungeonTheme::SerpentshrineCavern:return "毒蛇神殿";
    }
    return "随机秘境";
}

inline const char* DungeonDifficultyNameZh(DungeonDifficulty d) noexcept {
    switch (d) {
        case DungeonDifficulty::Normal:     return "普通";
        case DungeonDifficulty::Heroic:     return "英雄";
        case DungeonDifficulty::Mythic:     return "史诗";
        case DungeonDifficulty::MythicPlus: return "大秘境(Mythic+)";
    }
    return "普通";
}

// ---- 副本分级与掉落阶位（T0-T6）----
// 装备阶位由 item_level 分档，与现有 _t1.._t7 套装档位一一对应（T0=新兵 .. T6=灭世）：
//   T0: ilvl < 26 | T1: 26-41 | T2: 42-57 | T3: 58-71 | T4: 72-85 | T5: 86-97 | T6: >= 98
constexpr int32_t kMaxItemTierIndex = 6;
inline constexpr int32_t ItemTierIndexFromItemLevel(int32_t itemLevel) noexcept {
    if (itemLevel < 26) return 0;
    if (itemLevel < 42) return 1;
    if (itemLevel < 58) return 2;
    if (itemLevel < 72) return 3;
    if (itemLevel < 86) return 4;
    if (itemLevel < 98) return 5;
    return 6;
}
inline constexpr const char* ItemTierNameZh(int32_t tierIndex) noexcept {
    switch (tierIndex) {
        case 0: return "T0·新兵";
        case 1: return "T1·百夫长";
        case 2: return "T2·督军";
        case 3: return "T3·征服者";
        case 4: return "T4·无畏";
        case 5: return "T5·泰坦";
        case 6: return "T6·灭世";
        default: return "T?";
    }
}
inline constexpr int32_t ItemTierRequiredHeroLevel(int32_t tierIndex) noexcept {
    if (tierIndex <= 0) return 1;
    if (tierIndex == 1) return 40;
    return 60;
}

// ---- 副本难度解锁（按英雄等级）----
// Lv.1-39 仅普通；Lv.40-59 解锁英雄；Lv.60 解锁史诗与大秘境。
constexpr int32_t kDungeonHeroicUnlockLevel = 40;
constexpr int32_t kDungeonMythicUnlockLevel = 60;
inline constexpr DungeonDifficulty MaxDungeonDifficultyForHeroLevel(int32_t heroLevel) noexcept {
    if (heroLevel < kDungeonHeroicUnlockLevel) return DungeonDifficulty::Normal;
    if (heroLevel < kDungeonMythicUnlockLevel) return DungeonDifficulty::Heroic;
    return DungeonDifficulty::MythicPlus;
}
inline constexpr bool IsDungeonDifficultyUnlockedForHeroLevel(int32_t heroLevel, DungeonDifficulty diff) noexcept {
    return static_cast<uint8_t>(diff) <= static_cast<uint8_t>(MaxDungeonDifficultyForHeroLevel(heroLevel));
}

// ---- 掉落阶位区间（装备受阶位约束；药水/合剂等消耗品不受限）----
struct LootTierBand {
    int32_t minTier = 0;
    int32_t maxTier = 0;
};
// 副本（按英雄等级）：Lv.1-39 → T0；Lv.40-59 → T1；Lv.60+ → T2 及以上（T2..T6）。
inline constexpr LootTierBand DungeonLootTierBandForLevel(int32_t heroLevel) noexcept {
    if (heroLevel < kDungeonHeroicUnlockLevel) return {0, 0};
    if (heroLevel < kDungeonMythicUnlockLevel) return {1, 1};
    return {2, kMaxItemTierIndex};
}
// 大秘境按钥石层数分段掉落阶位：+2..+5 -> T2..T4，+6..+10 -> T3..T5，+11..+15 -> T4..T6，+16+ -> T5..T6。
inline constexpr LootTierBand MythicPlusLootTierBand(int32_t keystoneLevel) noexcept {
    if (keystoneLevel <= 5)  return {2, 4};
    if (keystoneLevel <= 10) return {3, 5};
    if (keystoneLevel <= 15) return {4, kMaxItemTierIndex};
    return {5, kMaxItemTierIndex};
}
// 野外：装备最高 T0。
inline constexpr LootTierBand WildLootTierBand() noexcept { return {0, 0}; }

// Data-driven per-theme dungeon definition (editable in WorldEditor, serialized to extras.json).
struct DungeonThemeDef {
    std::string nameZh;
    std::string bossProto = "unit.base.boss_warlord";
    std::string doodadKind = "rock";
    std::vector<std::string> trashPool;
    std::vector<std::string> elitePool;
    std::vector<std::string> wallKinds;
    std::vector<std::string> interiorKinds;
    std::vector<std::string> buildingKinds;
    std::vector<std::string> destructibleProtos;
    int32_t roomCount = 10;
    int32_t mobsPerCombatRoom = 4;
    int32_t eliteRooms = 2;
    int32_t treasureRooms = 2;
    int32_t trapsCount = 2;
    int32_t doodadsPerRoom = 6;
    int32_t bossGuards = 2;
    bool shallowPools = false;
    bool useSignatureBossLoot = false;
    std::array<uint8_t, 8> wallSplat{15, 20, 220, 0, 0, 0, 0, 0};
    std::array<uint8_t, 8> floorSplat{25, 195, 35, 0, 0, 0, 0, 0};
    std::array<uint8_t, 8> altFloorSplat{20, 150, 85, 0, 0, 0, 0, 0};
    int32_t tileset = 0;
    int32_t cliffType = 0;
    bool enableWater = false;
    float waterLevel = -0.25f;
    Color4 waterColor{0.14f, 0.50f, 0.74f, 0.72f};
    Color4 skyTopColor{0.14f, 0.28f, 0.55f, 1.0f};
    Color4 fogColor{0.34f, 0.46f, 0.58f, 1.0f};
    int32_t weather = 0; // 0=Clear 1=Rain 2=Snow 3=Fog
    float startHour = 12.0f;
};

// Built-in defaults for one of the 13 Warcraft themes (used when the map has no override).
DungeonThemeDef DefaultDungeonThemeDef(DungeonTheme theme);

class DungeonGenerator {
public:
    static ScaledMonsterStats ComputeMonsterScaling(const GameBalanceConfig& cfg,
                                                    int32_t dungeonLevel,
                                                    DungeonDifficulty difficulty,
                                                    uint32_t affixes,
                                                    bool isBoss,
                                                    int32_t partyHeroCount = 1) noexcept;

    // Deterministically generates a full multi-room Warcraft dungeon from (theme, level, difficulty, affixes, seed)!
    static GeneratedDungeonLayout Generate(DungeonTheme theme,
                                           int32_t level,
                                           DungeonDifficulty difficulty,
                                           uint32_t affixes,
                                           uint64_t seed,
                                           const DungeonThemeDef* defOverride = nullptr);
};

} // namespace wce
