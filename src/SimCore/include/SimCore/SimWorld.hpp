#pragma once

#include "CoreBase/EntityHandle.hpp"
#include "CoreBase/Math.hpp"
#include "ObjectDB/ObjectDatabase.hpp"
#include "ObjectDB/Reputation.hpp"
#include "ScriptRuntime/LuaSandboxVM.hpp"
#include "ScriptRuntime/SimHostBridge.hpp"
#include "SimCore/AudioOcclusion.hpp"
#include "SimCore/CollisionSystem.hpp"
#include "SimCore/Components.hpp"
#include "SimCore/DungeonSystem.hpp"
#include "SimCore/NavMeshAndRvo.hpp"
#include "SimCore/PvpSystem.hpp"
#include "SimCore/QuestAndCustomUi.hpp"
#include "SimCore/RenderSnapshot.hpp"
#include "SimCore/RpgWorldSystems.hpp"
#include "SimCore/SpatialGrid.hpp"
#include "SimCore/TerrainMap.hpp"

#include <entt/entt.hpp>

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace wce {

enum class SimCommandKind : uint8_t {
    MoveUnits = 0,
    AttackMoveUnits,
    CastAbilityPoint,
    CastAbilitySlot,
    UpgradeAbility,
    UseItemSlot,
    DropItemSlot,
    EquipFromInv,
    UnequipSlot,
    EnchantSlot,
    LearnTalent,
    SpawnHeroClass,
    BuyFromShop,
    SellToShop,
    ReviveHero,
    OrderHarvest,
    ConstructBuilding,
    TrainUnit,
    ResearchUpgrade,
    PlayerChat,
    ClickUiButton,
    DialogueChoice,
    DamageInteractable,
    EnterDungeon,
    LearnExtraAbility,
    SpawnUnit,
    AttackTarget,
    AttackInteractable,
    ResetTalents,
    UpgradeInventory,
    SortInventory,
    SellJunk,
    StopUnits,
    DirectSteer,
    JumpUnit,
    SetHeroAutoAI,
    ExitDungeon,
    ResetDungeon,
    CancelBuff,
    PetCommand,
    UseHearthstone,
    UseFood,
    UseDrink,
    PickupGroundItem,
    RepairEquipment,
    RecruitCompanion,
    DismissCompanion,
    SetCompanionStance,
    SetMainHero,
    DistributeGearToCompanions,
    TransferItemToCompanion,
    // ---- v37: Mount / Glyph / Rune commands (append-only: kind is serialized as uint8) ----
    ToggleMount,
    InscribeGlyph,
    SocketRune,
    RemoveRune,
    StopCasting,     // /stopcasting: cancel the unit's active cast/channel
    ToggleAutoPickup, // toggle walk-over auto loot for a player
    LootRoll,         // need/greed roll on a ground item (slotIndex 1 = need, 2 = greed)
    SetCoopParty,     // P1: 5 人联机队伍结盟（slotIndex = 队伍人数 2..5；玩家 1..N 互为盟友并共享视野/经验/金币）
    ApplyGearSet,     // 装备方案一键切换: protoOrAbilityId = 各装备槽目标物品 id 的 ';' 分隔列表（空 = 该槽留空）
    LoadRpgHeroChunk, // 联机分片读档: slotIndex=目标玩家ID, level=(总片数<<16)|片序号, protoOrAbilityId=存档JSON分片
    ResetCombatStats, // 清空伤害/承伤/治疗/仇恨统计面板累计数据
    // ---- v44: 附魔商人（append-only） ----
    SalvageItem,      // units={英雄[,附魔商人]}；slotIndex>=0 分解该背包格；slotIndex<0 按品质批量分解(level=最高品质 0..5)
    SocketGemAtNpc,   // units={英雄[,附魔商人]}；slotIndex=装备槽；protoOrAbilityId=rune id（优先消耗背包宝石，否则扣材料+金币）
    ReforgeItemAffixes, // units={英雄[,附魔商人]}；slotIndex=装备槽；重新随机 roll 该已穿戴装备（含套装）的随机词缀
    // ---- v49: PvP System Commands (append-only: kind is serialized as uint8) ----
    RequestDuel,         // units={发起者, 目标英雄}
    RespondDuel,         // slotIndex=1 接受 / 0 拒绝
    ForfeitDuel,         // 主动认输（cmd.player）
    SetPvpTeams,         // protoOrAbilityId="1:1;2:2;..." (playerId:teamId)，全端一致写入 AllianceMatrix
    CastPvpTrinket,      // units={英雄}；施放角斗士徽章解除控制并获得短暂免控
    StartPvpMatch,       // slotIndex=(mode<<8)|arenaMap, level=(normalizeGear?1:0), protoOrAbilityId=seed十进制串
    ReadyPvpMatch,       // cmd.player 在准备室点击提前就绪
    LeavePvpMatch,       // 结算或放弃离开竞技场并还原大世界与原装备
    InteractPvpObjective,// units={英雄}, protoOrAbilityId=interactableId（拾取暗影之眼等）
    // ---- v50: PvP T4/T5 Reward Exchange & Milestone Claim (append-only) ----
    ClaimPvpReward       // slotIndex=0 荣誉兑换(protoOrAbilityId=itemId); slotIndex=1 领取里程碑(protoOrAbilityId=milestoneId)
};

struct SimCommand {
    uint64_t tick = 0;
    int32_t player = 1;
    SimCommandKind kind = SimCommandKind::MoveUnits;
    std::vector<EntityHandle> units;
    Vec2 targetPos;
    std::string protoOrAbilityId;
    int32_t level = INT32_MIN; // DirectSteer: encoded facing angle; INT32_MIN = keep current facing
    int32_t slotIndex = 0;
};

struct ReplayLog {
    uint64_t seed = 0x57434532303236ULL;
    std::vector<SimCommand> commands;
    std::vector<std::pair<uint64_t, uint64_t>> checkpoints; // (tick, worldHash)
};

struct AbilityView {
    std::string abilityId;
    std::string displayName;
    std::string hotkey;
    std::string targetType;
    std::string spellEffect;
    DamageSchool damageSchool = DamageSchool::Frost;
    int32_t level = 1;
    int32_t maxLevel = 4;
    float damage = 0.0f;
    float nextDamage = 0.0f;
    float heal = 0.0f;
    float nextHeal = 0.0f;
    float manaCost = 0.0f;
    float nextManaCost = 0.0f;
    float cooldownSec = 0.0f;
    float maxCooldownSec = 1.0f;
    float nextCooldownSec = 1.0f;
    float castRange = 8.0f;
    float minRange = 0.0f;
    float aoeRadius = 3.0f;
    bool isPassive = false;
    bool canUpgrade = false;
    // v17: Talent-driven targeted ability modifiers & keystone unlock flag
    float talentDmgMult = 1.0f;
    float talentCdMult = 1.0f;
    float talentManaMult = 1.0f;
    float talentCritBonus = 0.0f;
    // v34: 范围 / 施法距离 / 吟唱时间强化
    float talentRangeMult = 1.0f;
    float talentRadiusMult = 1.0f;
    float talentCastTimeMult = 1.0f;
    float baseCastTimeSec = 0.0f;
    float effectiveCastTimeSec = 0.0f;
    bool fromTalent = false;
    bool fromEquipment = false;
    int32_t comboDelta = 0; // >0 generates Rogue Combo Points, <0 consumes all CP as Finisher
    float resourceGenerate = 0.0f; // >0 restores/generates Rage, Focus, or Mana on cast
    float weaponDmgPct = 0.0f; // >0 = WoW-style weapon strike: adds weapon_dmg_pct x main-hand swing
    bool triggersGcd = true;
    float schoolLockoutSec = 0.0f;
};

// WoW-style implicit-target category used by the client HUD / cursor.
enum class AbilityTargetMode : uint8_t {
    SelfCast = 0,   // 自身施放（self / cone）
    UnitTarget,     // 指向性敌方单体（unit_enemy）
    AllyTarget,     // 指向性友方单体（unit_ally）
    GroundArea,     // 点地范围（point_ground）
    GroundPoint     // 点地落点（Blink / Charge）
};

inline AbilityTargetMode ClassifyAbilityTarget(const AbilityView& ab) noexcept {
    if (ab.targetType == "unit_enemy") return AbilityTargetMode::UnitTarget;
    if (ab.targetType == "unit_ally") return AbilityTargetMode::AllyTarget;
    if (ab.targetType == "point_ground") {
        if (ab.spellEffect == "blink" || ab.spellEffect == "dash_knockback") return AbilityTargetMode::GroundPoint;
        return AbilityTargetMode::GroundArea;
    }
    return AbilityTargetMode::SelfCast;
}

struct ItemSlotView {
    int32_t slot = 0;
    bool occupied = false;
    std::string itemId;
    std::string displayName;
    std::string itemKind;
    ItemRarity rarity = ItemRarity::Common;
    int32_t itemLevel = 10;
    int32_t reqHeroLevel = 0;
    EquipSlot equipSlot = EquipSlot::None;
    ArmorClass armorClass = ArmorClass::None;
    WeaponHandedness handedness = WeaponHandedness::None;
    WeaponType weaponType = WeaponType::None;
    int32_t charges = 0;
    int32_t stackCount = 1;
    float weaponMinDmg = 0.0f;
    float weaponMaxDmg = 0.0f;
    float weaponDmgScale = 1.0f;     // 该实例武器白字伤害 roll 倍率（已体现在 weaponMinDmg/MaxDmg 中）
    float weaponAspd = 0.0f; // seconds per swing (WoW-style weapon speed)
    float weaponRangeBonus = 0.0f;
    float blockChance = 0.0f;
    float blockValue = 0.0f;
    float bonusHp = 0.0f;
    float bonusMana = 0.0f;
    float bonusStr = 0.0f;
    float bonusAgi = 0.0f;
    float bonusInt = 0.0f;
    float bonusSta = 0.0f;
    float bonusSpi = 0.0f;
    float bonusDamage = 0.0f;
    float bonusAttackPower = 0.0f;
    float bonusSpellDamage = 0.0f;
    float bonusArmor = 0.0f;
    float bonusSpeedPct = 0.0f;
    float bonusAspdPct = 0.0f;
    float bonusSpellHaste = 0.0f;
    float bonusMeleeHaste = 0.0f;
    float bonusRangedHaste = 0.0f;
    float bonusHaste = 0.0f;
    WeaponType bonusWeaponSkillType = WeaponType::None;
    int32_t bonusWeaponSkill = 0;
    std::string grantAbilityId;
    std::string grantAbilityName;
    float bonusCrit = 0.0f;
    float bonusCritDamage = 0.0f;
    float bonusDodge = 0.0f;
    float bonusHit = 0.0f;
    float bonusSpellHit = 0.0f;
    float bonusMagicResist = 0.0f;
    float bonusResilience = 0.0f;
    float healOnUse = 0.0f;
    float manaOnUse = 0.0f;
    float healPctOnUse = 0.0f;   // v48: restore fraction of max HP on use (0.30 = 30%)
    float manaPctOnUse = 0.0f;   // v48: restore fraction of max mana on use
    float useCooldownSec = 0.0f; // v48: shared consumable-use cooldown applied on use
    int32_t goldCost = 0;
    std::string setId;
    std::string setName;
    std::string classRestriction;   // "" = all classes, or "mage"/"warrior"/etc.
    std::string bindType;           // "" = 无绑定, "bop" = 拾取绑定, "boe" = 装备绑定
    bool bound = false;             // 实例是否已绑定
    int32_t addRuneSocket = 0;      // consumable: 使用后为传奇及以上装备增加的宝石孔数
    int32_t runeSockets = 0;        // 装备当前总宝石孔数（含实例额外孔）
    std::array<std::string, kRuneSocketCap> runes{}; // 各孔已镶嵌的符文 id（空串 = 空孔）
    std::vector<RolledAffix> affixes; // 该物品实例的随机词缀（bonus* 字段已含词缀加成）
};

struct EquipSlotView {
    EquipSlot slot = EquipSlot::MainHand;
    bool occupied = false;
    bool lockedByTwoHand = false;
    std::string itemId;
    std::string displayName;
    ItemRarity rarity = ItemRarity::Common;
    int32_t itemLevel = 10;
    int32_t reqHeroLevel = 0;
    ArmorClass armorClass = ArmorClass::None;
    WeaponHandedness handedness = WeaponHandedness::None;
    WeaponType weaponType = WeaponType::None;
    float weaponMinDmg = 0.0f;
    float weaponMaxDmg = 0.0f;
    float weaponDmgScale = 1.0f;     // 该实例武器白字伤害 roll 倍率（已体现在 weaponMinDmg/MaxDmg 中）
    float weaponAspd = 0.0f; // seconds per swing (WoW-style weapon speed)
    float weaponRangeBonus = 0.0f;
    float blockChance = 0.0f;
    float blockValue = 0.0f;
    float bonusHp = 0.0f;
    float bonusMana = 0.0f;
    float bonusStr = 0.0f;
    float bonusAgi = 0.0f;
    float bonusInt = 0.0f;
    float bonusSta = 0.0f;
    float bonusSpi = 0.0f;
    float bonusDamage = 0.0f;
    float bonusAttackPower = 0.0f;
    float bonusSpellDamage = 0.0f;
    float bonusArmor = 0.0f;
    float bonusSpeedPct = 0.0f;
    float bonusAspdPct = 0.0f;
    float bonusSpellHaste = 0.0f;
    float bonusMeleeHaste = 0.0f;
    float bonusRangedHaste = 0.0f;
    float bonusHaste = 0.0f;
    WeaponType bonusWeaponSkillType = WeaponType::None;
    int32_t bonusWeaponSkill = 0;
    std::string grantAbilityId;
    std::string grantAbilityName;
    float bonusCrit = 0.0f;
    float bonusCritDamage = 0.0f;
    int32_t durability = 0;
    int32_t maxDurability = 0;
    float bonusDodge = 0.0f;
    float bonusHit = 0.0f;
    float bonusSpellHit = 0.0f;
    float bonusMagicResist = 0.0f;
    float bonusResilience = 0.0f;
    int32_t goldCost = 0;
    std::string setId;
    std::string setName;
    std::string classRestriction;   // "" = all classes, or "mage"/"warrior"/etc.
    std::string bindType;           // "" = 无绑定, "bop" = 拾取绑定, "boe" = 装备绑定
    bool bound = false;             // 实例是否已绑定
    std::string enchantId;
    std::string enchantName;
    Color4 enchantGlow{1.0f, 0.55f, 0.2f, 1.0f};
    int32_t runeSockets = 0;
    std::array<std::string, kRuneSocketCap> runes{};
    std::vector<RolledAffix> affixes; // 该物品实例的随机词缀（bonus* 字段已含词缀加成）
};

struct ActiveSetView {
    std::string setId;
    std::string displayName;
    int32_t equippedCount = 0;
    bool tier2Active = false;
    bool tier4Active = false;
    bool tier6Active = false;
    float pieces2Hp = 0.0f;
    float pieces2Armor = 0.0f;
    float pieces2Crit = 0.0f;
    float pieces2AspdPct = 0.0f;
    float pieces4DmgPct = 0.0f;
    float pieces4SpeedPct = 0.0f;
    float pieces4MagicRes = 0.0f;
    float pieces4HpRegen = 0.0f;
    float pieces6Hp = 0.0f;
    float pieces6Armor = 0.0f;
    float pieces6Crit = 0.0f;
    float pieces6AspdPct = 0.0f;
    float pieces6DmgPct = 0.0f;
    float pieces6SpeedPct = 0.0f;
    float pieces6MagicRes = 0.0f;
    float pieces6HpRegen = 0.0f;
    float pieces6Str = 0.0f;
    float pieces6Agi = 0.0f;
    float pieces6Int = 0.0f;
    float pieces6Sta = 0.0f;
    float pieces6Spi = 0.0f;
    float pieces2Hit = 0.0f;
    float pieces4Hit = 0.0f;
    float pieces6Hit = 0.0f;
    float pieces2SpellHit = 0.0f;
    float pieces4SpellHit = 0.0f;
    float pieces6SpellHit = 0.0f;
    float pieces2AttackPower = 0.0f;
    float pieces4AttackPower = 0.0f;
    float pieces6AttackPower = 0.0f;
    float pieces2SpellDamage = 0.0f;
    float pieces4SpellDamage = 0.0f;
    float pieces6SpellDamage = 0.0f;
    float pieces4CritDamage = 0.0f;
    float pieces6CritDamage = 0.0f;
    float pieces2Haste = 0.0f;
    float pieces4Haste = 0.0f;
    float pieces6Haste = 0.0f;
    float pieces2SpellHaste = 0.0f;
    float pieces4SpellHaste = 0.0f;
    float pieces6SpellHaste = 0.0f;
    float pieces2Resilience = 0.0f;
    float pieces4Resilience = 0.0f;
    float pieces6Resilience = 0.0f;
};

struct ShopItemView {
    std::string itemId;
    std::string displayName;
    ItemRarity rarity = ItemRarity::Common;
    int32_t itemLevel = 10;
    int32_t reqHeroLevel = 0;
    int32_t goldCost = 0;
    int32_t lumberCost = 0;
    int32_t stock = 0;
    int32_t maxStock = 3;
    float restockSec = 0.0f;
    // v38: 购买声望门槛与折后价（inspectShop 按玩家计算）
    std::string reqFaction;
    std::string reqFactionName;
    int32_t reqStandingMin = -1;
    bool eligibleReputation = true;
    int32_t effectiveGoldCost = 0;
};

struct ShopView {
    EntityHandle shopHandle;
    std::string displayName;
    Vec2 pos;
    float interactRange = 12.0f;
    std::vector<ShopItemView> items;
};

// ---- v37: Reputation / Mount / Glyph / Rune UI views ----
struct ReputationFactionView {
    std::string factionId;
    std::string displayName;
    std::string desc;
    std::string icon;
    std::string group;
    Color4 color{0.83f, 0.69f, 0.22f, 1.0f};
    int32_t value = 0;
    int32_t standing = 3;        // ob::ReputationStanding (0..7)
    int32_t tierFloor = 0;       // current tier lower bound (inclusive)
    int32_t tierCeil = 3000;     // current tier upper bound (exclusive; kRepMax+1 on Exalted)
    bool isMaxTier = false;
    float discountPct = 0.0f;    // 0 / 5 / 10 / 15 / 20
    float priceMultiplier = 1.0f;
};

struct ReputationView {
    int32_t player = 1;
    std::vector<ReputationFactionView> factions;
};

struct MountEntryView {
    std::string mountId;
    std::string displayName;
    std::string desc;
    std::string icon;
    std::string modelKind;
    float speedPct = 0.6f;
    float riderHeight = 0.55f;
    float scale = 1.0f;
    float castTimeSec = 1.5f;
    bool canFly = false;
    bool unlocked = false;
    int32_t levelRequired = 1;
    std::string reqFaction;
    std::string reqFactionName;
    int32_t reqStandingMin = -1;
    bool eligibleLevel = true;
    bool eligibleReputation = true;
    bool active = false; // currently mounted on this mount
};

struct MountCollectionView {
    int32_t player = 1;
    std::string selectedMountId;
    std::string pendingMountId;
    bool isMounted = false;
    int32_t castRemainTicks = 0;
    int32_t castTotalTicks = 0;
    float castRemainSec = 0.0f;
    std::vector<MountEntryView> mounts;
};

struct GlyphSlotView {
    int32_t slotIndex = 0;
    bool major = true;
    bool unlocked = false;
    int32_t unlockLevel = 1;
    std::string glyphId;
    std::string displayName;
    std::string glyphType;
    std::string enhanceAbilityId;
    std::string unlockAbilityId;
};

struct GlyphLearnEntryView {
    std::string glyphId;
    std::string displayName;
    std::string desc;
    std::string icon;
    std::string glyphType;
    std::string classRestriction;
    int32_t reqHeroLevel = 1;
    std::string enhanceAbilityId;
    std::string enhanceAbilityName;
    std::string unlockAbilityId;
    std::string unlockAbilityName;
    bool inscribed = false;
    bool eligibleLevel = true;
    bool eligibleClass = true;
};

struct GlyphView {
    EntityHandle hero = kInvalidEntity;
    int32_t heroLevel = 1;
    std::vector<GlyphSlotView> slots;
    std::vector<GlyphLearnEntryView> knownGlyphs;
};

struct RuneSocketView {
    std::string runeId;
    std::string displayName;
    std::string runeType;
    int32_t tier = 0;
};

struct RuneEquipSlotView {
    int32_t equipSlotIdx = 0;
    bool occupied = false;
    std::string itemId;
    std::string itemName;
    std::string slotLabel;
    int32_t socketCount = 0;
    std::array<RuneSocketView, kRuneSocketCap> sockets{};
};

struct RuneBagEntryView {
    int32_t invSlot = -1;
    std::string itemId;
    std::string itemName;
    std::string runeId;
    std::string runeName;
    std::string runeType;
    int32_t tier = 0;
    int32_t count = 1;
};

// ---- v44: 附魔商人 ----
struct SalvagePreview {
    bool ok = false;
    std::string reason;                    // !ok 时的中文原因
    std::vector<MaterialCostEntry> yield;  // 分解可获得的材料
};

struct ReforgePreview {
    bool ok = false;
    std::string reason;                   // !ok 时的中文原因（ok 时若不可负担则写费用不足提示）
    std::vector<MaterialCostEntry> cost;  // 洗练所需材料
    int32_t gold = 0;                     // 洗练所需金币
    int32_t affixCount = 0;               // 当前随机词缀条数
    float quality = 0.0f;                 // 当前词缀平均完美度 (0..1)
};

struct RuneView {
    EntityHandle hero = kInvalidEntity;
    std::vector<RuneEquipSlotView> equipSlots;
    std::vector<RuneBagEntryView> bagRunes;
};

struct TalentNodeView {
    std::string talentId;
    std::string displayName;
    std::string branch;
    std::string classRestriction;
    bool isClassTalent = false;
    int32_t tier = 1;
    int32_t currentRank = 0;
    int32_t maxRank = 3;
    int32_t reqHeroLevel = 1;
    std::string prereqId;
    std::string prereqName;
    float strPerRank = 0.0f;
    float agiPerRank = 0.0f;
    float intPerRank = 0.0f;
    float staPerRank = 0.0f;
    float spiPerRank = 0.0f;
    float hpPerRank = 0.0f;
    float armorPerRank = 0.0f;
    float critPerRank = 0.0f;
    float dodgePerRank = 0.0f;
    float dmgPctPerRank = 0.0f;
    float spellPwrPerRank = 0.0f;
    float attackPowerPerRank = 0.0f;
    float spellDamagePerRank = 0.0f;
    float hitPerRank = 0.0f;
    float spellHitPerRank = 0.0f;
    float parryPerRank = 0.0f;
    float blockChancePerRank = 0.0f;
    float blockValuePerRank = 0.0f;
    float healPctPerRank = 0.0f;
    float spellDurationPctPerRank = 0.0f;
    float mp5PerRank = 0.0f;
    float threatPctPerRank = 0.0f;
    float spellHastePerRank = 0.0f;
    float meleeHastePerRank = 0.0f;
    float rangedHastePerRank = 0.0f;
    float hastePerRank = 0.0f;
    int32_t weaponSkillPerRank = 0;
    int32_t reqBranchPoints = 0;
    int32_t branchPointsSpent = 0;
    std::string enhanceAbilityIds;
    std::string enhanceAbilityNames;
    float abilityDmgPctPerRank = 0.0f;
    float abilityCdPctPerRank = 0.0f;
    float abilityManaPctPerRank = 0.0f;
    float abilityCritPerRank = 0.0f;
    float abilityRadiusPctPerRank = 0.0f;
    float abilityRangePctPerRank = 0.0f;
    float abilityCastTimePctPerRank = 0.0f;
    std::string unlockAbilityId;
    std::string unlockAbilityName;
    bool canLearn = false;
};

struct ActivePetView {
    EntityHandle handle;
    std::string protoId;
    std::string displayName;
    float hp = 0.0f;
    float maxHp = 0.0f;
    float attackDamage = 0.0f;
    float remainingSec = 0.0f;
    bool permanent = false; // true = permanent hunter pet (summon_duration <= 0)
    bool hasBestialWrath = false;
};

struct ActiveBuffView {
    std::string buffId;
    std::string name;
    std::string icon;
    std::string tip;
    uint64_t instanceId = 0;
    float remainingSec = 0.0f;
    float totalSec = 1.0f;
    int32_t stacks = 1;
    int32_t maxStacks = 1;
    bool isHarmful = true;
    bool canCancel = false; // player may right-click cancel (non-harmful, non-stance/aura)
    bool permanent = false; // true = never expires automatically (duration == 0)
    int32_t dispelType = 0; // 0=none, 1=magic, 2=curse, 3=disease, 4=poison
};

struct TargetThreatInfo {
    bool hasThreat = false;
    EntityHandle topTarget = kInvalidEntity;
    std::string topTargetName;
    float topThreat = 0.0f;
    float viewerThreat = 0.0f;
    float threatPercent = 0.0f;       // viewerThreat / baselineThreat * 100
    float otThresholdPercent = 110.0f;// 110% melee (<=3.5m) / 130% ranged (>3.5m)
    bool viewerIsAggroTarget = false;
    int32_t threatRank = 0;
};

// One damage tick in the 5-second death recap window (source / ability / amount).
struct DeathRecapHitView {
    std::string sourceName;
    std::string ability;
    float amount = 0.0f;
    float agoSec = 0.0f;
};

struct WeaponSkillEntryView {
    WeaponType weaponType = WeaponType::None;
    std::string name;
    int32_t current = 0;
    int32_t maxBase = 5;
    int32_t bonus = 0;
    int32_t effective = 0;
    bool equippedMain = false;
    bool equippedOff = false;
};

struct UnitInspectorView {
    EntityHandle handle;
    std::string protoId;
    std::string modelKind;
    std::string artIcon;
    Color4 tint{0.3f, 0.6f, 1.0f, 1.0f};
    std::string displayName;
    int32_t owner = 1;
    bool isHero = false;
    bool isCompanion = false;
    CompanionStance companionStance = CompanionStance::FollowAssist;
    int32_t unitLevel = 1;
    UnitRank unitRank = UnitRank::Normal;
    bool inCombat = false;
    float combatRemainSec = 0.0f;
    float foodRemainSec = 0.0f;
    float drinkRemainSec = 0.0f;
    float itemUseCooldownRemainSec = 0.0f; // v48: shared consumable-use cooldown remaining (0 = ready)
    bool manaFsrLocked = false;
    float manaFsrRemainSec = 0.0f;
    HeroClass heroClass = HeroClass::None;
    ResourceType resourceType = ResourceType::Mana;
    int32_t comboPoints = 0;
    int32_t maxComboPoints = 5;
    int32_t soulShards = 0;
    int32_t maxSoulShards = 5;
    ArmorClass armorProficiency = ArmorClass::Plate;
    float averageItemLevel = 0.0f;
    uint8_t weaponVisualKind = 0;
    bool hasEquipmentSlots = false;
    WeaponType mainHandWeaponType = WeaponType::None;
    WeaponHandedness mainHandHandedness = WeaponHandedness::None;
    std::string mainHandItemId;
    WeaponType offHandWeaponType = WeaponType::None;
    WeaponHandedness offHandHandedness = WeaponHandedness::None;
    std::string offHandItemId;
    bool weaponsUnsheathed = false;
    bool hasShield = false;
    bool hasWeaponEnchant = false;
    Color4 weaponEnchantGlow{0.75f, 0.92f, 1.0f, 1.0f};
    bool hasOffHandEnchant = false;
    Color4 offHandEnchantGlow{0.75f, 0.92f, 1.0f, 1.0f};
    HeroArmorVisuals armorVisuals;
    Vec2 pos;
    float jumpZ = 0.0f;
    float hp = 0.0f;
    float maxHp = 0.0f;
    float mana = 0.0f;
    float maxMana = 0.0f;
    float stamina = 0.0f;
    float strength = 0.0f;
    float agility = 0.0f;
    float intelligence = 0.0f;
    float spirit = 0.0f;
    std::string primaryAttr;
    float moveSpeed = 0.0f;
    float armor = 0.0f;
    float physicalReduction = 0.0f;
    float dodgeChance = 0.0f;
    float parryChance = 0.0f;
    ArmorType armorType = ArmorType::Medium;
    DamageType damageType = DamageType::Normal;
    float magicResist = 0.0f;
    float resilience = 0.0f;
    std::array<float, 6> schoolResists{};
    bool isPolymorphed = false;
    bool isRooted = false;
    float blockChance = 0.0f;
    float blockValue = 0.0f;
    float hpRegen = 0.0f;
    float manaRegen = 0.0f;
    float attackDamage = 0.0f;
    float attackPower = 0.0f;
    float minDamage = 0.0f;
    float maxDamage = 0.0f;
    float attackCooldown = 1.0f;
    float attacksPerSec = 1.0f;
    float expectedDps = 0.0f;
    float critChance = 0.0f;
    float critMult = 2.0f;
    float spellCritMult = 1.5f;
    float bonusCritDamage = 0.0f;
    float spellPower = 1.0f;
    float spellDamage = 0.0f;
    float healingPower = 0.0f; // 50 Spell Damage = 100 Healing Power (2.0x)
    float hitChance = 0.0f;
    float spellHitChance = 0.0f;
    float spellMissVsHero = 0.0f;
    float spellMissVsBoss = 0.0f;
    bool dualWielding = false;
    float mainHandMissChance = 0.0f;
    float offHandMissChance = 0.0f;
    // v39: haste & weapon skill snapshot
    float spellHastePct = 0.0f;
    float meleeHastePct = 0.0f;
    float rangedHastePct = 0.0f;
    float omniHastePct = 0.0f;
    float effectiveSpellGcdSec = 1.5f;
    float effectiveMeleeGcdSec = 1.5f;
    int32_t mainHandWeaponSkill = 5;
    int32_t mainHandWeaponSkillMax = 5;
    int32_t mainHandWeaponSkillBonus = 0;
    std::vector<WeaponSkillEntryView> weaponSkills;
    AIProfile aiProfile = AIProfile::LaneAttacker;
    AIState aiState = AIState::Idle;
    int32_t heroLevel = 1;
    int32_t heroExp = 0;
    int32_t expToNext = 100;
    int32_t skillPoints = 0;
    int32_t talentPoints = 0;
    int32_t bagLevel = 1;
    int32_t maxBagLevel = 10;
    int32_t bagCapacity = 60;
    int32_t bagUsed = 0;
    int32_t nextBagUpgradeCost = 150;
    bool isCasting = false;
    bool castInterruptible = true;
    DamageSchool castSchool = DamageSchool::Arcane;
    EntityHandle currentTarget = kInvalidEntity;
    EntityHandle targetOfTarget = kInvalidEntity;
    std::string targetOfTargetName;
    float targetOfTargetHp = 0.0f;
    float targetOfTargetMaxHp = 0.0f;
    int32_t targetOfTargetLevel = 0;
    int32_t targetOfTargetOwner = 0;
    float gcdRemainSec = 0.0f;
    float gcdTotalSec = 1.5f;
    std::array<float, 6> schoolLockoutSec{};
    std::array<int32_t, 6> drStages{};
    std::array<float, 6> drResetRemainSec{};
    EntityHandle primaryThreatTarget = kInvalidEntity;
    float primaryThreatValue = 0.0f;
    int32_t queuedSlotIndex = -1;
    std::string castAbilityId;
    std::string castAbilityName;
    float castElapsedSec = 0.0f;
    float castTotalSec = 0.0f;
    std::vector<std::string> activeBuffs;
    std::vector<std::string> activeBuffIcons;
    std::vector<std::string> activeBuffTips;
    std::vector<ActiveBuffView> buffViews;
    std::vector<ActivePetView> activePets;
    std::vector<AbilityView> abilities;
    std::vector<ItemSlotView> inventory;
    std::array<EquipSlotView, EquipmentComp::kSlotCount> equipment{};
    std::vector<ActiveSetView> activeSets;
    std::vector<TalentNodeView> talents;
    uint8_t marker = 0; // raid target marker: 0 = none, 1 = skull, 2 = cross, 3 = moon, 4 = square
    std::vector<DeathRecapHitView> deathRecap; // incoming damage during the last 5 seconds
};

// Scripted camera request consumed by the presentation layer (GameClient / PIE viewport).
struct CameraDirective {
    bool active = false;
    bool reset = false;
    Vec3 target{0.0f, 0.0f, 0.0f};
    float distance = 22.0f;
    float yawRad = 0.0f;
    float pitchRad = 0.85f;
    float fovDeg = 0.0f; // >0: apply this vertical FOV while the directive is active
    float rollRad = 0.0f; // camera roll around view axis
    float nearZ = 0.0f;   // >0: override near clip plane
    float farZ = 0.0f;    // >0: override far clip plane
    float durationSec = 0.6f;
    uint64_t version = 0;
};

// Scripted center-screen message (WE "Game - Text Message" equivalent).
struct HudMessageState {
    bool active = false;
    std::string text;
    uint64_t startTick = 0;
    float durationSec = 3.0f;
};

// Scripted scoreboard (WE "Leaderboard" equivalent).
struct LeaderboardState {
    bool visible = false;
    std::string title = "排行榜";
    std::vector<std::pair<std::string, int32_t>> rows; // sorted descending by score
};

// Per-class starting kit (abilities / gear / enchants / school resists).
// Authored in map extras.json ("hero_class_kits"); defaults live in DefaultHeroClassKits().
struct HeroClassKitDef {
    std::string classId;                                       // "mage", "warrior", ...
    std::vector<std::string> abilities;                        // starting ability ids (empty = keep unit.hero.<class>.ability_list)
    std::vector<std::string> items;                            // equipped item ids (equipItemDirect)
    std::vector<std::string> enchants;                         // "main_hand:enchant.base.frostbrand"
    std::vector<std::pair<std::string, float>> schoolResists;  // "frost" -> 0.30
};
std::vector<HeroClassKitDef> DefaultHeroClassKits();

// Map-authored gameplay rules (WE: Map Properties / Gameplay Constants).
// Authored in the WorldEditor, serialized to map.json + .wmap manifest, consumed at runtime.
struct MapRules {
    int32_t startingGold = 1200;
    int32_t startingLumber = 200;
    int32_t maxPlayers = 4;
    int32_t teamCount = 2;
    std::string victoryCondition = "defeat_boss"; // defeat_boss / survive_waves / destroy_base / custom
    int32_t heroMaxLevel = 60;
    int32_t openWorldHeroMaxLevel = 40;
    int32_t maxPartyCompanions = 4;
    int32_t creepUpgradeIntervalSec = 90;
    // Hero progression (WE: Gameplay Constants / hero points).
    int32_t startingSkillPoints = 1;
    int32_t startingTalentPoints = 2;
    int32_t skillPointsPerLevel = 1;
    int32_t talentPointsPerLevel = 1;
    int32_t talentResetCostGold = 0; // 0 = free respec
    // Client camera feel (WE: Gameplay Constants / camera).
    float cameraThirdPersonDistance = 10.5f;
    float cameraPanSpeed = 16.0f;
    // true = the client clears map-placed owner-1 heroes and opens the class hall on start.
    bool forceClassHall = true;
    // true = single-player debug cheat commands are enabled (PIE always allows cheats regardless).
    bool allowCheats = true;
    // Default fog-of-war state when opening the map in GameClient / PIE.
    bool enableFogOfWar = true;
    // true = render the minimap canvas in GameClient HUD.
    bool showMinimap = true;
    // Hero class spawned when entering a dungeon with no living hero (empty = "paladin").
    std::string dungeonReviveClass = "paladin";
    // Player id (1..7) -> team number. 0 = unset (keep the default all-enemy matrix).
    std::array<int8_t, 8> playerTeam{};
    // Player tech-tree availability overrides (WE: Scenario - Techtree Availability).
    // key = "playerId:unitOrUpgradeProtoId" -> false disables training/research for that player.
    std::map<std::string, bool> techAvailability;
};

// Outcome of the map-authored victory condition (evaluated every tick once the map starts).
enum class MapOutcome : uint8_t { Ongoing = 0, Victory, Defeat };

// Pure Headless Deterministic Game Simulation World (ZERO graphics/UI dependency!)
class SimWorld : public ISimHost {
public:
    static constexpr int32_t kHeroMaxLevel = 60;            // hard hero level cap
    static constexpr int32_t kOpenWorldHeroMaxLevel = 40;   // open-world exp/loot cap; 40~60 only levels up inside dungeons
    // Monster level caps by rank: normal 60, elite 61, rare elite 62, boss 63.
    static constexpr int32_t kMaxMonsterLevelNormal = 60;
    static constexpr int32_t kMaxMonsterLevelElite = 61;
    static constexpr int32_t kMaxMonsterLevelRareElite = 62;
    static constexpr int32_t kMaxMonsterLevelBoss = 63;
    static int32_t MaxMonsterLevelForRank(UnitRank rank) noexcept {
        switch (rank) {
            case UnitRank::Elite: return kMaxMonsterLevelElite;
            case UnitRank::RareElite: return kMaxMonsterLevelRareElite;
            case UnitRank::Boss: return kMaxMonsterLevelBoss;
            default: return kMaxMonsterLevelNormal;
        }
    }
    // WoW-style kill exp scaling by level difference (monsterLevel - heroLevel):
    // lower by 1/2/3/4 -> 80%/60%/40%/20%; lower by >=5 (gray) -> 0; equal or higher -> 100%.
    static float ComputeMonsterExpMultiplier(int32_t heroLevel, int32_t monsterLevel) noexcept {
        const int32_t below = heroLevel - monsterLevel;
        if (below >= 5) return 0.0f;
        if (below <= 0) return 1.0f;
        return static_cast<float>(5 - below) * 0.2f;
    }
    // Map-authored rules (map.json / .wmap manifest). Set before startGame(); initialize() re-applies them.
    void setMapRules(const MapRules& rules);
    // Map-authored player slot start position (player id 1..8) used by Hearthstone / -hg recall fallback.
    void setPlayerStartPos(int32_t player, Vec2 pos) {
        if (player < 1 || player > 8) return;
        playerStartPos_[static_cast<std::size_t>(player)] = pos;
        hasPlayerStartPos_[static_cast<std::size_t>(player)] = true;
    }
    Vec2 playerStartPos(int32_t player) const noexcept {
        if (player < 1 || player > 8) return {0.0f, 0.0f};
        return playerStartPos_[static_cast<std::size_t>(player)];
    }
    bool hasPlayerStartPos(int32_t player) const noexcept {
        if (player < 1 || player > 8) return false;
        return hasPlayerStartPos_[static_cast<std::size_t>(player)];
    }
    // Resolves the authoritative spawn / hearthstone recall position for `player`
    // (map-authored player start slot -> player town hall -> placed hero -> map center).
    Vec2 resolvePlayerHomePos(int32_t player) const;
    void setPlayerHandicap(int32_t player, int32_t pct);
    int32_t getPlayerHandicap(int32_t player) const noexcept override;
    void setPlayerRace(int32_t player, std::string_view race);
    std::string getPlayerRace(int32_t player) const override;
    const MapRules& mapRules() const noexcept { return rules_; }
    int32_t heroMaxLevel() const noexcept { return rules_.heroMaxLevel; }
    int32_t openWorldHeroMaxLevel() const noexcept { return rules_.openWorldHeroMaxLevel; }
    int32_t maxPartyCompanions() const noexcept { return rules_.maxPartyCompanions; }
    int32_t creepUpgradeIntervalSec() const noexcept { return rules_.creepUpgradeIntervalSec; }
    int32_t maxMonsterLevelForRank(UnitRank rank) const noexcept;
    // Map-authored victory condition outcome (defeat_boss / survive_waves / destroy_base / custom).
    MapOutcome mapOutcome() const noexcept { return outcome_; }
    const std::string& outcomeReason() const noexcept { return outcomeReason_; }
    void declareVictory(std::string_view reason = {}) override;
    void declareDefeat(std::string_view reason = {}) override;
    // Open-world creep upgrade pacing: one tier every 90s, capped at the open-world hero cap (Lv.40).
    static constexpr int32_t kCreepUpgradeIntervalSec = 90;
    static constexpr int32_t kCreepUpgradeMaxTier = kOpenWorldHeroMaxLevel - 1;
    SimWorld();
    ~SimWorld() override;

    bool initialize(BakedObjectDB bakedDb, TerrainMap terrain, uint64_t rngSeed = 0x57434532303236ULL,
                    const SandboxConfig& sandboxCfg = {});
    bool loadScriptSource(std::string_view luaSource, std::string_view chunkName, SourceMap sourceMap = {}, std::string* outError = nullptr);
    bool loadScriptBytecode(std::span<const uint8_t> bytecode, std::string_view chunkName, SourceMap sourceMap = {}, std::string* outError = nullptr);

    void startGame(); // Spawns initial map units and dispatches OnMapInit!

    // Enqueues a deterministic player command for execution at current/future tick
    void enqueueCommand(SimCommand cmd);
    // P1 5 人联机：客户端 UI 统一命令提交入口。注册了锁步转发器时命令进入本地锁步回合队列（由 LockstepSession
    // 广播给全部 5 端按相同顺序执行）；未注册时退化为 enqueueCommand（单人模式行为不变）。
    void setCommandRouter(std::function<void(SimCommand)> router) { commandRouter_ = std::move(router); }
    void submitCommand(SimCommand cmd) {
        if (commandRouter_) { commandRouter_(std::move(cmd)); return; }
        enqueueCommand(std::move(cmd));
    }
    void loadReplayForPlayback(const ReplayLog& replay);
    const ReplayLog& recordedReplay() const noexcept { return recordedReplay_; }

    // Advances simulation by 1 fixed tick (1/30s). Returns false if paused on script breakpoint!
    bool stepTick();

    // Deterministic world state hash for lockstep & replay regression verification
    uint64_t computeWorldHash() const noexcept;

    // Inspection & Snapshot Bridge
    const SnapshotDoubleBuffer& snapshotBuffer() const noexcept { return snapshotBuffer_; }
    RenderSnapshot buildSnapshotNow() const;
    std::optional<UnitInspectorView> inspectUnit(EntityHandle h) const;
    std::optional<ShopView> inspectShop(EntityHandle shopNpc, int32_t player = 1) const;
    std::vector<EntityHandle> allShopNpcs() const;
    // Moves `hero` to a walkable point inside `interactRange` of a merchant (shop / enchanter NPC).
    // Unlike sending MoveUnits to the NPC's exact center (usually blocked by collision), this guarantees a reachable goal.
    bool approachMerchant(EntityHandle hero, Vec2 merchantPos, float interactRange);
    const std::vector<DeadHeroRecord>& deadHeroes() const noexcept { return deadHeroes_; }
    const std::vector<CorpseRecord>& corpses() const noexcept { return corpses_; }
    std::vector<EntityHandle> allAliveUnits() const;
    std::size_t aliveUnitCount() const;

    const TerrainMap& terrain() const noexcept { return terrain_; }
    // Dynamic acoustic occluders (living units, gates/portals, trees/props) for 3D sound.
    void collectAudioOccluders(std::vector<AudioOccluder>& out) const;
    void collectAudioOccludersNear(Vec2 center, float maxRadius, std::vector<AudioOccluder>& out) const;
    uint32_t terrainRevision() const noexcept { return terrainRevision_; }
    uint32_t terrainPathingRevision() const noexcept { return terrainPathingRevision_; }
    // Class balance: spec-branch driven combat role and damage/healing multipliers (public for UI & tests).
    std::string dominantTalentBranch(entt::entity e) const;
    std::string dominantTalentBranchFor(EntityHandle h) const;
    CompanionRole heroSpecRole(entt::entity e) const;
    float heroSpecHealMult(entt::entity e) const;
    GameBalanceConfig& balanceConfig() noexcept { return balanceConfig_; }
    const GameBalanceConfig& balanceConfig() const noexcept { return balanceConfig_; }
    const DungeonRunState& dungeonState() const noexcept { return dungeonState_; }
    bool learnAdditionalAbility(EntityHandle h, std::string_view abilityId);
    const NavMesh& navMesh() const { ensureNavMeshUpToDate(); return navMesh_; }
    void rebuildNavMesh(const std::vector<NavBridgeLink>& bridges = {});
    std::vector<Vec2> findUnitPath(Vec2 start, Vec2 goal, bool smooth = true,
                                   MovementType moveType = MovementType::Ground) const;
    // Cached goal flow field for shared-goal group steering (rebuilt on terrain edits)
    const FlowField& cachedFlowField(Vec2 goal) const;
    Vec2 flowFieldDirection(Vec2 goal, Vec2 worldPos) const;
    const std::vector<uint8_t>& dynamicObstacleGrid() const noexcept { return dynamicObstacleGrid_; }
    const CollisionSystem& collisionSystem() const noexcept { return collisionSystem_; }
    const BakedObjectDB& objectDB() const noexcept { return bakedDb_; }
    LuaSandboxVM& scriptVM() noexcept { return vm_; }
    const LuaSandboxVM& scriptVM() const noexcept { return vm_; }

    // Quests, Cinematics & Custom UI State (authoring + runtime)
    void setInitialQuestsAndUi(std::vector<QuestDef> quests,
                               std::vector<CinematicTrackDef> cinematics,
                               std::vector<CustomUiWidgetDef> widgets);
    void setInitialRpgWorldSystems(std::vector<DialogueTreeDef> dialogues,
                                   std::vector<InteractableDef> interactables,
                                   std::vector<CreepCampDef> creepCamps,
                                   std::vector<BgmZoneDef> bgmZones);
    void setInitialWaveAndAiSystems(std::vector<WaveDef> waves, std::vector<AiPlayerDef> aiPlayers);
    // Per-theme dungeon definitions authored in the map (empty entries fall back to built-in defaults).
    void setDungeonThemeDefs(std::vector<DungeonThemeDef> defs);
    const std::vector<DungeonThemeDef>& dungeonThemeDefs() const noexcept { return dungeonThemeDefs_; }
    // Per-class starting kits authored in the map (empty = DefaultHeroClassKits()).
    void setHeroClassKitDefs(std::vector<HeroClassKitDef> defs);
    const std::vector<HeroClassKitDef>& heroClassKitDefs() const noexcept { return heroClassKitDefs_; }
    const std::vector<QuestDef>& quests() const noexcept { return quests_; }
    // Auto-tracked quest: the active primary quest, or the first active quest when no primary is active.
    const std::string& trackedQuestId() const noexcept { return trackedQuestId_; }
    bool setTrackedQuest(std::string_view questId);
    // Hero Auto-Pilot AI (一键自动：刷怪 / 刷副本 / 升级技能与天赋 / 自动配装)
    void setHeroAutoAI(int32_t player, bool enabled) override;
    bool isHeroAutoAIEnabled(int32_t player) const noexcept override;

    // Multi-Hero Party Mode (1 Main Hero + up to kMaxPartyCompanions AI Companions)
    static constexpr int32_t kMaxPartyCompanions = 4;
    struct CompanionUpgradePreview {
        EntityHandle companion = kInvalidEntity;
        HeroClass companionClass = HeroClass::None;
        float gain = 0.0f;
        bool isSourceHeroUpgrade = false;
    };
    EntityHandle recruitCompanionHero(int32_t owner, std::string_view classId, float x, float y,
                                      CompanionStance stance = CompanionStance::FollowAssist);
    bool dismissCompanionHero(EntityHandle h);
    bool setCompanionStance(EntityHandle h, CompanionStance stance);
    bool setMainHero(int32_t player, EntityHandle h);
    EntityHandle getMainHero(int32_t player) const;
    std::vector<EntityHandle> getPartyHeroes(int32_t player) const;
    int32_t countCompanionHeroes(int32_t player) const;
    bool isCompanionHero(EntityHandle h) const;
    CompanionUpgradePreview previewCompanionUpgradeForSlot(EntityHandle sourceHero, int32_t invSlot) const;
    int32_t countDistributableCompanionUpgrades(EntityHandle sourceHero, bool skipSourceUpgrades = true) const;
    bool transferAndEquipToCompanion(EntityHandle sourceHero, int32_t invSlot,
                                     EntityHandle targetCompanion = kInvalidEntity,
                                     bool allowNonUpgrade = false);
    int32_t distributeUpgradesToCompanions(EntityHandle sourceHero, bool skipSourceUpgrades = true);
    const std::vector<CinematicTrackDef>& cinematics() const noexcept { return cinematics_; }
    const std::vector<CustomUiWidgetDef>& customUiWidgets() const noexcept { return customUiWidgets_; }
    const ActiveCinematicState& activeCinematic() const noexcept { return activeCinematic_; }
    void stopCinematic() { activeCinematic_.active = false; }

    // Diplomacy, Fog Viewer, Stealth, Dialogue, Interactables, Clock/Weather, Chat, UI Click & RPG Save/Load
    AllianceMatrix& alliance() noexcept { return alliance_; }
    const AllianceMatrix& alliance() const noexcept { return alliance_; }
    void setFogViewerPlayer(int32_t player) noexcept { fogViewerPlayer_ = player; }
    bool isUnitVisibleTo(EntityHandle target, int32_t viewerOwner) const;
    bool canPlayerSeeUnit(int32_t viewerPlayer, EntityHandle target) const { return isUnitVisibleTo(target, viewerPlayer); }

    // ---- v49: PvP Rules, Faction Semantics & 1v1 Duel APIs ----
    PvpBalanceConfig& pvpBalanceConfig() noexcept { return pvpBalance_; }
    const PvpBalanceConfig& pvpBalanceConfig() const noexcept { return pvpBalance_; }
    PvpCustomArenaConfig& customPvpArenaConfig() noexcept { return customPvpArena_; }
    const PvpCustomArenaConfig& customPvpArenaConfig() const noexcept { return customPvpArena_; }
    void setCustomPvpArenaConfig(PvpCustomArenaConfig cfg) { customPvpArena_ = std::move(cfg); }
    const PvpDuelRecord& pvpDuelState() const noexcept { return pvpDuel_; }
    const PvpMatchState& pvpMatchState() const noexcept { return pvpMatch_; }
    static constexpr int32_t kMaxPvpParticipantOwner = 6;
    static constexpr int32_t kNeutralHostileOwner = 7;
    bool isParticipantOwner(int32_t owner) const noexcept { return owner >= 1 && owner <= kMaxPvpParticipantOwner; }
    bool isNeutralHostileOwner(int32_t owner) const noexcept { return owner == kNeutralHostileOwner; }
    bool areEnemies(int32_t a, int32_t b) const noexcept { return alliance_.isEnemy(a, b); }
    bool areEntitiesHostile(EntityHandle a, EntityHandle b) const;
    bool areEntitiesAllied(EntityHandle a, EntityHandle b) const;
    bool isPvpDamageContext(EntityHandle source, EntityHandle target) const;
    bool isUnitInPvpCombat(EntityHandle h) const;
    bool isDuelPair(EntityHandle a, EntityHandle b) const noexcept;
    bool isThirdPartyBlockedByDuel(EntityHandle actor, EntityHandle target) const;
    bool requestDuel(EntityHandle challenger, EntityHandle target);
    bool respondDuel(int32_t responderPlayer, bool accept);
    bool forfeitDuel(int32_t player);
    bool setPvpTeams(const std::vector<std::pair<int32_t, int32_t>>& playerTeams);
    bool setPvpTeamsFromSpec(std::string_view spec);
    bool castPvpTrinket(EntityHandle hero);
    float getPvpTrinketCooldownSec(EntityHandle hero) const;
    void setUnitResilience(EntityHandle h, float resilienceFraction);
    float getUnitResilience(EntityHandle h) const;
    bool enterPvpArena(PvpMode mode, PvpArenaMap arenaMap = PvpArenaMap::FourPillars,
                       bool normalizeGear = true, uint64_t seed = 20261229ULL);
    bool readyPvpMatch(int32_t player);
    bool leavePvpMatch();
    bool interactPvpObjective(EntityHandle hero, std::string_view interactableId);
    bool hasShadowSight(EntityHandle h) const;
    float getShadowSightRemainSec(EntityHandle h) const;
    // ---- v50: PvP T4/T5 Set & Weapon Rewards, Honor & Milestones ----
    PvpRewardConfig& pvpRewardConfig() noexcept { return pvpRewardConfig_; }
    const PvpRewardConfig& pvpRewardConfig() const noexcept { return pvpRewardConfig_; }
    void setPvpRewardConfig(PvpRewardConfig cfg) { pvpRewardConfig_ = std::move(cfg); }
    const std::vector<PvpRewardEntry>& activePvpRewardCatalog() const noexcept;
    const std::vector<PvpMilestoneDef>& activePvpMilestones() const noexcept;
    std::vector<std::string> resolveMilestoneItemsForHero(std::string_view milestoneId, HeroClass hc) const;
    const PvpPlayerProfile& pvpProfile(int32_t player) const noexcept;
    void addPvpHonor(int32_t player, int32_t delta);
    void setPvpRating(int32_t player, int32_t rating);
    void addPvpWins(int32_t player, int32_t delta);
    void resetPvpProfile(int32_t player);
    bool canClaimPvpReward(int32_t player, std::string_view itemId, std::string* outReason = nullptr) const;
    bool claimPvpReward(int32_t player, std::string_view itemId, std::string* outReason = nullptr);
    bool isPvpMilestoneUnlocked(int32_t player, std::string_view milestoneId) const;
    bool isPvpMilestoneClaimed(int32_t player, std::string_view milestoneId) const;
    bool claimPvpMilestone(int32_t player, std::string_view milestoneId, std::string* outReason = nullptr);
    const std::vector<std::string>& pendingPvpRewardItems(int32_t player) const noexcept;
    void addBuffFromSource(EntityHandle source, EntityHandle target, std::string_view buffId, float durationOverride = -1.0f,
                           bool periodicRefresh = false);
    void setUnitAegisRevive(EntityHandle h, bool enabled);

    const std::vector<DialogueTreeDef>& dialogues() const noexcept { return dialogues_; }
    const ActiveDialogueSession& activeDialogue() const noexcept { return activeDialogue_; }
    const DialogueNodeDef* currentDialogueNode() const;
    bool isDialogueChoiceAvailable(const DialogueChoiceDef& ch, EntityHandle hero) const;
    bool selectDialogueChoice(int32_t choiceIdx);
    void closeDialogue() override { activeDialogue_.open = false; }

    const std::vector<InteractableDef>& interactables() const noexcept { return interactables_; }
    const InteractableDef* findInteractable(std::string_view interactableId) const noexcept;
    bool damageInteractable(std::string_view interactableId, float dmg, EntityHandle attacker = kInvalidEntity) override;
    int32_t damageInteractablesInRange(Vec2 center, float radius, float dmg, EntityHandle attacker = kInvalidEntity,
                                       std::string_view excludeId = "");
    // Prototype-driven runtime spawners & sound cue emitter (backed by BakedObjectDB v11 tables)
    std::string spawnDestructibleFromProto(std::string_view destructibleProtoId, float x, float y, std::string_view customId = "") override;
    uint64_t spawnProjectileFromProto(std::string_view projProtoId,
                                      EntityHandle source,
                                      EntityHandle target,
                                      Vec2 targetPos,
                                      float damage,
                                      DamageSchool school = DamageSchool::Physical,
                                      bool isBasicAttack = false);
    uint64_t spawnProjectileFromProto(std::string_view projProtoId,
                                      EntityHandle source,
                                      EntityHandle target,
                                      float targetX,
                                      float targetY,
                                      float damage,
                                      int32_t schoolIdx = 0) override;
    void playSoundProto(std::string_view soundIdOrClip, float x, float y, bool force2D = false) override;
    const std::vector<ProjectileEntity>& activeProjectiles() const noexcept { return projectiles_; }
    const std::vector<CreepCampDef>& creepCamps() const noexcept { return creepCamps_; }
    const std::vector<WaveDef>& waves() const noexcept { return waves_; }
    const std::vector<AiPlayerDef>& aiPlayers() const noexcept { return aiPlayers_; }
    const WorldClockState& worldClock() const noexcept { return clock_; }
    WorldClockState& worldClock() noexcept { return clock_; }

    void submitPlayerChat(int32_t player, std::string_view message);
    bool triggerUiButton(int32_t player, std::string_view widgetId);

    // ---- Single-Player Debug Cheat System ----
    void setMultiplayerSession(bool active) noexcept;
    bool isMultiplayerSession() const noexcept { return multiplayerSession_; }
    void setPieCheatOverride(bool enabled) noexcept { pieCheatOverride_ = enabled; }
    bool isPieCheatOverride() const noexcept { return pieCheatOverride_; }
    bool canExecuteCheats() const noexcept {
        if (multiplayerSession_ || playbackMode_) return false;
        return pieCheatOverride_ || rules_.allowCheats;
    }
    bool isCheatGodMode(int32_t player) const noexcept {
        return canExecuteCheats() && player >= 0 && player < 8 && cheatGodMode_[static_cast<std::size_t>(player)];
    }
    bool isCheatNoCooldown(int32_t player) const noexcept {
        return canExecuteCheats() && player >= 0 && player < 8 && cheatNoCooldown_[static_cast<std::size_t>(player)];
    }
    bool isCheatRevealMap() const noexcept { return canExecuteCheats() && cheatRevealMap_; }
    // Parses and executes a single-player debug cheat command.
    // Returns true if `message` matched a known cheat command (even when rejected by multiplayer/map rules).
    bool tryExecuteCheatCommand(int32_t player, std::string_view message, std::string* outFeedback = nullptr);
    const std::string& lastCheatFeedback() const noexcept { return lastCheatFeedback_; }

    // RPG Character Progress Save / Load (.wsave JSON)
    std::string saveRpgStateJson(int32_t player = 1) const;
    bool loadRpgStateJson(std::string_view jsonText, int32_t player = 1, std::string* outError = nullptr,
                          bool includeItems = true);
    // Restore only inventory/equipment from a saved hero block onto an existing hero. Used by
    // campaigns that carry items but not the hero itself (the player picks a fresh hero).
    bool loadCarriedItemsJson(std::string_view jsonText, EntityHandle hero, std::string* outError = nullptr);
    // Campaign cross-map variable handoff. Only names listed in carryList (comma separated)
    // are imported from a saved state; an empty list imports nothing.
    bool loadCampaignVariablesJson(std::string_view jsonText, std::string_view carryList, std::string* outError = nullptr);
    void setCampaignVariable(std::string_view key, std::string_view value) override;
    std::string campaignVariable(std::string_view key) const override;
    bool terrainBlightAt(float x, float y) const override;
    const std::map<std::string, std::string>& campaignVariables() const noexcept { return campaignVariables_; }
    // Teleport a live unit to an exact world position (clamped to terrain bounds).
    bool setUnitPosition(EntityHandle h, Vec2 pos);
    bool saveRpgToFile(const std::filesystem::path& path, int32_t player = 1, std::string* outError = nullptr) const;
    bool loadRpgFromFile(const std::filesystem::path& path, int32_t player = 1, std::string* outError = nullptr);
    // 联机帧同步存档：把多名玩家的 saveRpgStateJson 打包为 wsave_party_v1 合档；
    // 分片函数把任意大小的存档 JSON 切成不超过 3500 字节的 SimCommand 序列，跨回合传输时单包远小于 8192 字节 UDP 接收缓冲。
    std::string buildPartySaveJson(const std::vector<int32_t>& playerIds) const;
    static std::vector<SimCommand> makeRpgRestoreCommands(int32_t targetPlayerId, std::string_view saveJson);
    // 解析合档为按目标玩家 ID 升序排列的 (playerId, blockJson)；单人 wsave 格式返回首项 playerId=0（由调用方决定目标玩家）。
    static std::vector<std::pair<int32_t, std::string>> parsePartySaveBlocks(std::string_view jsonText);
    bool canPlaceBuildingAt(float x, float y, float radius = 1.1f) const;
    std::vector<EntityHandle> allPlayerBuildings(int32_t owner) const;
    std::vector<EntityHandle> allPlayerWorkers(int32_t owner) const;
    std::vector<EntityHandle> allGoldMines() const;
    std::vector<TrainQueueEntry> inspectTrainQueue(EntityHandle building) const;
    float buildingConstructionRatio(EntityHandle building) const;

    // ---- ISimHost Implementation ----
    uint64_t currentTick() const noexcept override { return tick_; }
    const std::deque<CombatLogEntry>& combatLog() const noexcept { return combatLog_; }
    // Raid target markers (0 = none, 1 = skull, 2 = cross, 3 = moon, 4 = square).
    void setUnitMarker(EntityHandle h, uint8_t marker);
    uint8_t getUnitMarker(EntityHandle h) const;
    // Incoming damage during the 5 seconds before the player's most recent hero death (death recap).
    const std::vector<DeathRecapHitView>& lastDeathRecap(int32_t owner) const;
    // Combat statistics (damage dealt/taken, healing, shield absorb, cumulative & live threat).
    struct CombatStatView {
        uint64_t trackKey = 0;
        EntityHandle handle{};
        std::string name;
        HeroClass heroClass = HeroClass::None;
        bool isCompanion = false;
        bool isAlive = true;
        double damageDone = 0.0;
        double damageTaken = 0.0;
        double healingDone = 0.0;
        double shieldAbsorbed = 0.0;
        double threatGenerated = 0.0;
        double currentThreat = 0.0;
        uint64_t damageHits = 0;
        uint64_t healCount = 0;
    };
    std::vector<CombatStatView> getCombatStatistics(int32_t player = -1) const;
    void resetCombatStatistics();
    // Loot: walk-over auto pickup switch + need/greed party roll (deterministic via rng_).
    void setAutoPickup(int32_t player, bool on);
    bool isAutoPickupEnabled(int32_t player) const;
    std::string lootRoll(int32_t player, uint64_t groundItemId, int32_t rollKind);
    const std::string& lastLootRollText() const noexcept { return lastLootRollText_; }
    uint64_t lastLootRollTick() const noexcept { return lastLootRollTick_; }
    EntityHandle createUnit(int32_t owner, std::string_view protoId, float x, float y) override;
    EntityHandle getUnitByTag(std::string_view tag) const override;
    std::vector<EntityHandle> getUnitsByTag(std::string_view tag) const override;
    bool setUnitTag(EntityHandle h, std::string_view tag) override;
    std::string getUnitTag(EntityHandle h) const override;
    // Terrain for scene authoring extras (lights / water bodies / ambient emitters) and tooling.
    TerrainMap& mutableTerrain() noexcept { return terrain_; }
    bool isTechAvailable(int32_t player, std::string_view protoId) const override;
    void setTechAvailability(int32_t player, std::string_view protoId, bool available) override;
    bool isUnitAlive(EntityHandle h) const override;
    void killUnit(EntityHandle h) override;
    void removeUnit(EntityHandle h) override;
    bool getUnitPos(EntityHandle h, float& outX, float& outY) const override;
    float getUnitHP(EntityHandle h) const override;
    float getUnitMaxHP(EntityHandle h) const override;
    void setUnitMaxHP(EntityHandle h, float maxHp);
    void triggerWeaponRunesOnHit(EntityHandle attacker, EntityHandle victim);
    void setUnitHP(EntityHandle h, float hp) override;
    int32_t getUnitOwner(EntityHandle h) const override;
    std::string getUnitProtoId(EntityHandle h) const override;

    void orderMoveTo(EntityHandle h, float x, float y) override;
    void orderAttackMoveTo(EntityHandle h, float x, float y) override;
    void orderAttackUnit(EntityHandle h, EntityHandle target) override;
    void orderAttackInteractable(EntityHandle h, std::string_view interactableId) override;
    bool orderStop(EntityHandle h) override;
    bool jumpUnit(EntityHandle h);
    void orderDirectSteer(EntityHandle h, Vec2 moveDir, float speedMult, bool hasFacing, float facingRad);
    float getUnitJumpZ(EntityHandle h) const;
    bool orderPatrol(EntityHandle h, float x1, float y1, float x2, float y2) override;
    void orderPatrol(EntityHandle h, Vec2 a, Vec2 b);
    bool setUnitFacing(EntityHandle h, float radians) override;
    bool setUnitOwner(EntityHandle h, int32_t owner) override;
    bool setUnitHold(EntityHandle h, bool hold) override;

    // Scripted presentation directives (camera / center-screen message)
    void cameraFocus(float x, float y, float distance, float yawDeg, float pitchDeg, float durationSec) override;
    void cameraReset(float durationSec) override;
    bool playCameraPreset(std::string_view presetId) override;
    void campaignAdvance() override { campaignAdvanceRequested_ = true; }
    bool campaignAdvanceRequested() const noexcept { return campaignAdvanceRequested_; }
    void showHudMessage(std::string_view text, float durationSec) override;
    void setLeaderboard(std::string_view title, std::string_view rowsCsv) override;
    void hideLeaderboard() override;
    const CameraDirective& cameraDirective() const noexcept { return cameraDirective_; }
    void clearCameraDirective() noexcept { cameraDirective_.active = false; }
    const HudMessageState& hudMessage() const noexcept { return hudMessage_; }
    const LeaderboardState& leaderboard() const noexcept { return leaderboard_; }

    // Dynamic scripted regions (WE "Region - Add/Remove Region")
    bool addRegion(std::string_view id, std::string_view name, float minX, float minY, float maxX, float maxY) override;
    bool removeRegion(std::string_view id) override;

    // Map-authored playable area: unit move orders are clamped into this rectangle.
    void setPlayableRect(Rect rect);
    const Rect& playableRect() const noexcept { return playableRect_; }
    Vec2 clampToPlayable(Vec2 p) const;

    void dealDamage(EntityHandle source, EntityHandle target, float amount) override;
    void addBuff(EntityHandle target, std::string_view buffId, float durationOverride) override;
    void removeBuff(EntityHandle target, std::string_view buffId) override;
    bool cancelBuffInstance(EntityHandle target, uint64_t instanceId, int32_t requestingPlayer);
    void castAbilityAtPoint(EntityHandle caster, std::string_view abilityId, float x, float y, int32_t level) override;

    // RPG Systems: Attributes, Exp/Level, Items/Recipes, AbilityBook, Talents, Collisions
    float getUnitMana(EntityHandle h) const override;
    float getUnitMaxMana(EntityHandle h) const override;
    void setUnitMana(EntityHandle h, float mp) override;
    void addHeroExp(EntityHandle h, int32_t exp) override;
    int32_t getHeroLevel(EntityHandle h) const override;
    // Advances a hero directly to targetLevel (clamped to rules_.heroMaxLevel; does not downgrade).
    bool setHeroLevel(EntityHandle h, int32_t targetLevel);
    // Campaign option "carry hero level = false": strip per-level base stats and return to Lv.1.
    void resetHeroLevel(EntityHandle h);
    bool giveItem(EntityHandle h, std::string_view itemId) override;
    bool useItemSlot(EntityHandle h, int32_t slotIndex) override;
    bool dropItemSlot(EntityHandle h, int32_t slotIndex) override;
    bool hasItem(EntityHandle h, std::string_view itemId) const override;
    void spawnGroundItem(std::string_view itemId, float x, float y, bool rollLootAffixes = false) override;
    // Manual loot pickup: grabs the ground item with the given id when the hero is within 6 units.
    bool pickupGroundItem(EntityHandle h, uint64_t groundItemId);
    // Equipment durability: returns the gold cost to fully repair the hero's equipped items.
    int32_t repairEquipmentCost(EntityHandle h) const;
    bool repairEquipment(EntityHandle h);
    bool upgradeAbility(EntityHandle h, std::string_view abilityId) override;
    bool castAbilitySlot(EntityHandle h, int32_t slotIndex, float x, float y) override;
    bool castAbilitySlotOnTarget(EntityHandle h, int32_t slotIndex, EntityHandle explicitTarget, float x, float y);
    bool learnTalent(EntityHandle h, std::string_view talentId) override;
    bool resetTalents(EntityHandle h);
    bool upgradeInventory(EntityHandle h, bool payGold = true);
    bool sortInventory(EntityHandle h);
    int32_t sellJunkItems(EntityHandle seller, int32_t maxRarity = static_cast<int32_t>(ItemRarity::Uncommon), bool skipUpgrades = true);
    int32_t getInventoryCapacity(EntityHandle h) const;
    int32_t getInventoryBagLevel(EntityHandle h) const;
    int32_t getTalentRank(EntityHandle h, std::string_view talentId) const override;
    uint32_t lastTickCollisionCount() const override { return lastTickCollisionCount_; }

    // Paper-Doll Equipment, Sets, Weapons/DPS, Enchants, Armor & Monster AI
    bool equipFromInventory(EntityHandle h, int32_t invSlot) override;
    bool equipItemDirect(EntityHandle h, std::string_view itemId) override;
    bool unequipSlot(EntityHandle h, int32_t equipSlotIdx) override;
    bool enchantEquipSlot(EntityHandle h, int32_t equipSlotIdx, std::string_view enchantId) override;
    // 装备方案：按 EquipSlot 槽位逐槽切换（空字符串 = 该槽留空），物品从背包取；返回实际变动的槽数。
    int32_t applyGearSet(EntityHandle h, const std::vector<std::string>& itemsBySlot);
    float getUnitDps(EntityHandle h) const override;
    int32_t getActiveSetPieces(EntityHandle h, std::string_view setId) const override;
    std::string getUnitAIState(EntityHandle h) const override;

    // ---- v37: Reputation System ----
    int32_t getReputation(int32_t player, std::string_view factionId) const override;
    bool addReputation(int32_t player, std::string_view factionId, int32_t delta) override;
    bool setReputation(int32_t player, std::string_view factionId, int32_t value) override;
    int32_t getReputationStanding(int32_t player, std::string_view factionId) const override; // 0..7
    ob::ReputationStanding reputationStandingOf(int32_t player, std::string_view factionId) const;
    ReputationView inspectReputation(int32_t player) const;

    // ---- v37: Mount System ----
    bool learnMount(int32_t player, std::string_view mountId) override;
    bool hasMount(int32_t player, std::string_view mountId) const override;
    bool toggleMount(EntityHandle hero, std::string_view mountId = "") override;
    bool dismountHero(EntityHandle hero, bool showMessage = true) override;
    bool isMounted(EntityHandle hero) const override;
    MountCollectionView inspectMountCollection(int32_t player) const;

    // ---- v37: Glyph & Rune Systems ----
    bool learnGlyph(EntityHandle hero, std::string_view glyphId) override;
    bool inscribeGlyph(EntityHandle hero, int32_t slotIndex, std::string_view glyphId) override;
    bool clearGlyph(EntityHandle hero, int32_t slotIndex) override;
    bool hasGlyph(EntityHandle hero, std::string_view glyphId) const override;
    GlyphView inspectGlyphs(EntityHandle hero) const;
    bool socketRune(EntityHandle hero, int32_t equipSlotIdx, std::string_view runeId) override;
    bool removeRune(EntityHandle hero, int32_t equipSlotIdx, int32_t socketIdx) override;
    bool hasRune(EntityHandle hero, int32_t equipSlotIdx) const override;
    RuneView inspectRunes(EntityHandle hero) const;

    // ---- v44: 附魔商人（装备分解 → 材料；材料 + 金币 → 附魔 / 镶嵌宝石）----
    std::vector<EntityHandle> allEnchanterNpcs() const;
    EntityHandle nearestEnchanterInRange(EntityHandle hero) const;
    int32_t countItem(EntityHandle h, std::string_view itemId) const;
    SalvagePreview previewSalvage(EntityHandle hero, int32_t invSlot) const;
    bool canAffordCost(EntityHandle hero, const std::vector<MaterialCostEntry>& mats, int32_t gold) const;
    bool salvageInventoryItem(EntityHandle hero, EntityHandle npc, int32_t invSlot);
    int32_t salvageInventoryByRarity(EntityHandle hero, EntityHandle npc, int32_t maxRarity);
    bool enchantViaNpc(EntityHandle hero, EntityHandle npc, int32_t equipSlotIdx, std::string_view enchantId);
    ReforgePreview previewReforgeAffixes(EntityHandle hero, int32_t equipSlotIdx) const;
    bool reforgeItemAffixes(EntityHandle hero, EntityHandle npc, int32_t equipSlotIdx);
    bool socketGemViaNpc(EntityHandle hero, EntityHandle npc, int32_t equipSlotIdx, std::string_view runeId);
    // 使用背包中的打孔道具给指定已穿戴装备增加宝石孔（equipSlotIdx 为 EquipSlot 下标；非打孔道具或未达标返回 false）
    bool punchEquipmentSocket(EntityHandle hero, int32_t bagSlotIndex, int32_t equipSlotIdx);

    // ---- AI scripting (Engine.RegisterAI + AI control API; implemented in SimWorldScriptAI.cpp) ----
    std::string getUnitAIProfile(EntityHandle h) const override;
    bool setUnitAIProfile(EntityHandle h, std::string_view profile) override;
    std::string getUnitAIScript(EntityHandle h) const override;
    bool setUnitAIScript(EntityHandle h, std::string_view scriptTag) override;
    bool setUnitAIState(EntityHandle h, std::string_view state) override;
    bool getAIHome(EntityHandle h, float& x, float& y) const override;
    bool setAIHome(EntityHandle h, float x, float y) override;
    float getAILeashRange(EntityHandle h) const override;
    bool setAILeashRange(EntityHandle h, float range) override;
    bool setAIFleeHpRatio(EntityHandle h, float ratio) override;
    void addAIThreat(EntityHandle h, EntityHandle attacker, float amount) override;
    void clearAIThreat(EntityHandle h) override;
    float getAIThreat(EntityHandle h, EntityHandle attacker) const override;
    EntityHandle getAIThreatTarget(EntityHandle h) const override;
    bool setAIPatrol(EntityHandle h, const std::vector<float>& xyPairs) override;
    bool setAIEnraged(EntityHandle h, bool enraged) override;
    bool isAIEnraged(EntityHandle h) const override;
    EntityHandle getUnitTarget(EntityHandle h) const override;
    bool setUnitTarget(EntityHandle h, EntityHandle target) override;
    float getUnitAttackRange(EntityHandle h) const override;
    float getUnitAcquireRange(EntityHandle h) const override;
    EntityHandle findNearestEnemy(EntityHandle h, float radius) const override;
    std::vector<EntityHandle> getEnemiesInRange(EntityHandle h, float radius) const override;
    bool isUnitStunned(EntityHandle h) const override;
    bool isUnitSilenced(EntityHandle h) const override;
    bool isUnitCasting(EntityHandle h) const override;
    int32_t getUnitAbilityCount(EntityHandle h) const override;
    std::string getUnitAbilityId(EntityHandle h, int32_t slot) const override;
    float getUnitAbilityCooldown(EntityHandle h, int32_t slot) const override;
    bool isAbilitySlotReady(EntityHandle h, int32_t slot) const override;
    bool castAbilitySlotOnUnit(EntityHandle h, int32_t slot, EntityHandle target) override;
    std::string getUnitOrderKind(EntityHandle h) const override;
    bool autoCastAbilities(EntityHandle h, EntityHandle target) override;
    bool heroAutoManage(EntityHandle h) override;
    void dealDamageTyped(EntityHandle source, EntityHandle target, float amount, int32_t dmgType) override;
    void dealDamageEx(EntityHandle source, EntityHandle target, float amount, DamageType dmgType, bool canBlock = true,
                      DamageSchool school = DamageSchool::Physical, bool isBasicAttack = false,
                      bool isDot = false, bool preResolvedMelee = false, MeleeOutcome preOutcome = MeleeOutcome::Hit,
                      bool skillCrit = false, bool suppressSwingArc = false, bool suppressSpark = false);
    bool interruptUnitCast(EntityHandle interrupter, EntityHandle target, float lockoutSec = 4.0f);
    void addHealingThreat(EntityHandle healer, float effectiveHeal);
    void addSpellThreat(EntityHandle source, float threatAmount);
    float threatMultFor(EntityHandle source) const;
    float getGcdRemainSec(EntityHandle h) const;
    float getSchoolLockoutSec(EntityHandle h, DamageSchool school) const;
    int32_t getDrStage(EntityHandle h, DrCategory cat) const;
    float getDrResetRemainSec(EntityHandle h, DrCategory cat) const;
    TargetThreatInfo getThreatInfoForTarget(EntityHandle target, EntityHandle viewer) const;
    bool hasCombatLineOfSight(Vec2 from, Vec2 to, MovementType moveType) const;
    static bool IsAttackFromBehind(Vec2 attackerPos, Vec2 targetPos, float targetFacing) noexcept;
    static MeleeOutcome RollMeleeAttackTable(float missP, float dodgeP, float parryP, float glancingP,
                                             float blockP, float critP, float crushingP,
                                             bool fromBehind, float roll01) noexcept;
    // 物理技能（WoW 黄色命中）攻击表：5% 基准未命中 + 武器技能/等级差修正 - 命中属性；命中后再掷躲闪/招架/格挡
    // （背后不触发；昏迷/变形目标不可躲闪招架格挡；远程物理射击只可未命中）。返回 Miss/Dodge/Parry/Block/Hit。
    MeleeOutcome RollSpecialAttackOutcome(EntityHandle attacker, EntityHandle target, bool rangedAttack);
    // v39: Haste & Weapon Skill API
    float getSpellHaste(EntityHandle h) const;
    float getMeleeHaste(EntityHandle h) const;
    float getRangedHaste(EntityHandle h) const;
    int32_t getWeaponSkill(EntityHandle h, WeaponType wt) const;
    int32_t getWeaponSkillBase(EntityHandle h, WeaponType wt) const;
    int32_t getWeaponSkillMax(EntityHandle h) const;
    bool setWeaponSkill(EntityHandle h, WeaponType wt, int32_t value);
    static float ComputeGlancingDamageMult(int32_t attackerWeaponSkill, int32_t defenderDefense) noexcept;
    static void ComputeWeaponSkillTableAdjust(int32_t attackerWeaponSkill, int32_t defenderDefense,
                                              float& outMissDelta, float& outDodgeDelta,
                                              float& outParryDelta, float& outCritDelta) noexcept;
    void dealSchoolDamage(EntityHandle source, EntityHandle target, float amount, int32_t schoolIdx) override;
    bool blinkUnit(EntityHandle h, float x, float y) override;
    bool blinkUnitEx(EntityHandle h, float x, float y, std::string_view labelZh);
    bool polymorphUnit(EntityHandle target, float durationSec) override;
    bool isUnitPolymorphed(EntityHandle h) const override;
    bool isUnitRooted(EntityHandle h) const override;
    int32_t getItemRarity(std::string_view itemId) const override;
    int32_t getItemLevel(std::string_view itemId) const override;
    void playSpellVfx(std::string_view vfxKind, float x, float y, int32_t schoolIdx, float radius) override;
    void setUnitSchoolResist(EntityHandle h, DamageSchool school, float resist);
    EntityHandle spawnHeroClass(int32_t owner, std::string_view classId, float x, float y) override;
    std::string getHeroClass(EntityHandle h) const override;
    std::string getUnitResourceType(EntityHandle h) const override;
    int32_t getUnitComboPoints(EntityHandle h) const override;
    int32_t getUnitSoulShards(EntityHandle h) const;
    void addUnitSoulShards(EntityHandle h, int32_t delta);
    void addUnitResource(EntityHandle h, float delta) override;
    int32_t getGold(int32_t player) const override;
    void addGold(int32_t player, int32_t delta) override;
    int32_t getLumber(int32_t player) const override;
    void addLumber(int32_t player, int32_t delta) override;
    bool buyFromShop(EntityHandle buyer, EntityHandle shopNpc, std::string_view itemId) override;
    bool sellToShop(EntityHandle seller, EntityHandle shopNpc, int32_t invSlot) override;
    int32_t rollLootTable(std::string_view lootTableId, float x, float y) override;
    // Per-object Drops table: each entry rolls independently; used before lootTableId fallback.
    int32_t rollInlineDrops(const std::vector<InlineDropEntry>& drops, float x, float y);
    // 掉落上下文：按（副本分档 + 英雄等级衰减 + 装备阶位过滤）执行掉落；heroLevel <= 0 时取当前最高英雄等级。
    int32_t rollLootTableForContext(std::string_view lootTableId, float x, float y, int32_t heroLevel, bool inDungeon,
                                    bool ensureOneDrop = false, float chanceMult = 1.0f);
    int32_t rollInlineDropsForContext(const std::vector<InlineDropEntry>& drops, float x, float y, int32_t heroLevel, bool inDungeon);
    int32_t currentLootContextLevel() const;
    EntityHandle reviveDeadHero(int32_t player, int32_t index, bool payBuyout) override;

    int32_t getFoodUsed(int32_t player) const override;
    int32_t getFoodCap(int32_t player) const override;
    bool orderHarvest(EntityHandle worker, EntityHandle targetOrMine, float fallbackX, float fallbackY) override;
    EntityHandle constructBuilding(EntityHandle worker, std::string_view buildingProtoId, float x, float y) override;
    bool trainUnit(EntityHandle building, std::string_view unitProtoId) override;
    bool researchUpgrade(int32_t player, std::string_view upgradeId) override;
    int32_t getUpgradeLevel(int32_t player, std::string_view upgradeId) const override;
    // Tech-tree gate queries shared by simulation and command UI (buildings/upgrades/prerequisites).
    bool unitRequirementsMet(int32_t player, std::string_view unitProtoId) const;
    bool upgradeRequirementsMet(int32_t player, std::string_view upgradeId) const;
    void createQuest(std::string_view questId, std::string_view title, std::string_view desc,
                     int32_t rewardGold, int32_t rewardExp = 150) override;
    void updateQuestObjective(std::string_view questId, int32_t objIdx, int32_t delta) override;
    void completeQuest(std::string_view questId) override;
    // Quest lifecycle: accept checks level/prereq/repeatable; fail marks quest failed.
    bool acceptQuest(std::string_view questId, EntityHandle hero = kInvalidEntity) override;
    void failQuest(std::string_view questId) override;
    void addQuestObjective(std::string_view questId, std::string_view desc, int32_t target) override;
    bool playCinematic(std::string_view trackId) override;
    void setUiWidgetText(std::string_view widgetId, std::string_view text) override;
    void setUiWidgetVisible(std::string_view widgetId, bool visible) override;
    void setUiWidgetValue(std::string_view widgetId, float value) override;
    void setAlliance(int32_t a, int32_t b, std::string_view rel) override;
    bool areAllies(int32_t a, int32_t b) const override;
    int32_t dispelBuffs(EntityHandle target, bool harmfulOnly) override;
    int32_t dispelBuffsMasked(EntityHandle target, bool harmfulOnly, int32_t mask);
    float getTimeOfDay() const override { return clock_.timeOfDay; }
    void setTimeOfDay(float hour) override;
    bool isNightTime() const override { return clock_.isNight(); }
    void setWeather(std::string_view weather) override;
    bool openDialogue(EntityHandle hero, std::string_view dialogueId, EntityHandle npc = kInvalidEntity) override;
    bool enterRandomDungeon(int32_t themeIdx, int32_t level, int32_t difficultyIdx, uint32_t affixes, uint64_t seed) override;
    // Leave the current dungeon and restore the saved overworld (terrain, systems & hero positions).
    bool exitDungeon();
    bool useHearthstone(int32_t player);
    float hearthstoneCooldownSec(int32_t player) const noexcept;
    bool useFood(EntityHandle hero);
    bool useDrink(EntityHandle hero);
    // Fresh run of the same dungeon (same theme/level/difficulty/affixes/seed).
    bool resetCurrentDungeon();
    int32_t getDungeonLevel() const override { return dungeonState_.active ? dungeonState_.level : 0; }
    int32_t getDungeonKilledCount() const override { return dungeonState_.killedMonsters; }
    int32_t getDungeonTotalCount() const override { return dungeonState_.totalMonsters; }

    // ---- 大秘境钥石闭环：持久化钥石等级（每个玩家 2..20，默认 +2 初始钥石） ----
    // 通关史诗(非大秘境)副本保底刷新至 +2；大秘境限时通关按剩余时间写回 +1/+2/+3，
    // 超时通关等级不变，未通关离场降 1 级（不低于 +2）。大秘境词缀由 钥石层数+种子 自动轮换。
    int32_t getKeystoneLevel(int32_t player = 1) const noexcept;
    void setKeystoneLevel(int32_t player, int32_t level) noexcept;

    // ---- P1: 5-player co-op party & party-size monster auto-balance ----
    // 玩家 1..playerCount（2..5 人）结为盟友：互相盟友关系 + 共享视野/经验/金币；
    // 地图中原本以 owner 2..N 放置的敌对怪物改归 owner 7（中立敌对），保证对所有人仍为敌人。
    // 通过 SetCoopParty 命令驱动，保证锁步各端执行完全一致。
    void enableCoopParty(int32_t playerCount);
    int32_t coopPartySize() const noexcept { return coopPartySize_; }
    // 当前存活英雄数（所有玩家阵营的主英雄 + AI 同伴），怪物血量/伤害按此自动平衡。
    int32_t livePartyHeroCount() const;
    int32_t lastPartyScaleHeroCount() const noexcept { return lastPartyScaleHeroCount_; }
    // 当前按人数自动平衡后的怪物生命/伤害倍率（供 UI 显示）。
    float partyScaleHpMult() const;
    float partyScaleDamageMult() const;

    std::vector<EntityHandle> getUnitsInRange(float x, float y, float radius, int32_t ownerFilter) const override;
    bool getRegionCenter(std::string_view regionId, float& outX, float& outY) const override;

    void addScore(int32_t player, int32_t delta) override;
    int32_t getScore(int32_t player) const override;
    float randomFloat(float lo, float hi) override;
    void showFloatingText(std::string_view text, float x, float y) override;
    void playEffect(std::string_view fxKind, float x, float y) override;

private:
    struct HandleSlot {
        uint32_t generation = 1;
        entt::entity entity = entt::null;
        bool alive = false;
    };

    struct DeferredEvent {
        std::string eventName;
        std::string filterKey; // regionId or abilityId if applicable
        EventContext ctx;
    };

    entt::entity resolveEntity(EntityHandle h) const noexcept;
    // Iterate a copy: createUnit/removeUnit mutate liveHandles_ and would invalidate a live iterator.
    std::vector<EntityHandle> liveHandlesSnapshot() const { return liveHandles_; }
    EntityHandle allocateHandle(entt::entity e);
    void releaseHandle(EntityHandle h);

    void executeCommand(const SimCommand& cmd);
    void drainDeferredEvents();
    void recomputeDerivedAttributes(entt::entity e);
    void recomputeWeaponAndSetBonuses(entt::entity e);

    void applyItemModifiers(entt::entity e, const ItemInstance& inst, bool add);
    void applyEnchantModifiers(entt::entity e, uint64_t modSrc, std::string_view enchantId, bool add);
    bool socketRuneImpl(EntityHandle hero, int32_t equipSlotIdx, std::string_view runeId, bool consumeBagItem);
    bool consumeCost(entt::entity e, const std::vector<MaterialCostEntry>& mats, int32_t gold);
    int32_t giveGroundItemStack(EntityHandle h, GroundItemEntity& g); // 把地面物品（含词缀/宝石/耐久）原样放入背包并扣减堆叠数
    void pushGroundItemInstance(const ItemInstance& inst, float x, float y);
    EntityHandle resolveEnchanter(EntityHandle hero, EntityHandle npc, bool announce);
    bool salvageCore(EntityHandle hero, int32_t invSlot, std::vector<MaterialCostEntry>& totals, std::string* nameOut);
    void triggerWeaponEnchantOnHit(EntityHandle attacker, EntityHandle victim);
    // v37: mount / reputation / glyph / rune internals
    void updateMountState();
    bool meetsReputationRequirement(int32_t player, const std::string& reqFaction, int32_t reqStandingMin) const;
    void effectiveShopRequirement(EntityHandle shopNpc, const BakedItemProto& ip, std::string& outFaction, int32_t& outStandingMin) const;
    void grantKillReputation(int32_t killerOwner, const BakedUnitProto& deadProto);
    void applyRuneModifiers(entt::entity e, uint64_t modSrc, std::string_view runeId, bool add);
    void applyRunesForEquippedSlot(entt::entity e, std::size_t slotIdx);
    void clearRuneModifiersForEquippedSlot(entt::entity e, std::size_t slotIdx);
    void applyGlyphModifiers(entt::entity e, uint64_t modSrc, std::string_view glyphId, bool add);
    void reapplyAllGlyphs(entt::entity e);
    bool revokeGlyphUnlockedAbility(entt::entity e, const std::string& abilityId);
    // P0-1: replay a talent's stat modifiers at the given rank (no points / UI side effects).
    void applyTalentRankStats(entt::entity e, const BakedTalentProto& tp, int32_t newRank);
    // P0-1: restore gear / inventory / spellbook / talents / glyphs captured in DeadHeroRecord.
    void restoreHeroBuild(EntityHandle h, const DeadHeroRecord& rec);
    void tryAutoSynthesizeRecipes(EntityHandle h);
    void updateMonsterAI();
    // Keeps a player's hero party cohesive across teleports: main hero teleport brings companions along;
    // a companion teleported away alone (without the main hero) is pulled back beside the main hero.
    void updateHeroTeleportSync();
    bool tryCastMonsterAbility(EntityHandle h, entt::entity e, EntityHandle target, float dist, int32_t gcdTicks);
    // Runs map-script AI handlers (Engine.RegisterAI) for `h`; true = a handler took over this think.
    bool runScriptAI(EntityHandle h, std::initializer_list<std::string_view> categories);
    void updateShopsAndRevivals();
    void updateWorkersAndProduction();
    void updateChannelingAurasAndSummons();
    void updateTotems();
    // On-hit class mechanics: Paladin seals (seal damage / mana / heal), Judgement debuffs,
    // Hunter Aspect of the Viper focus restore. Called from dealDamageEx for landed basic attacks.
    void triggerOnHitClassMechanics(EntityHandle source, EntityHandle target, float swingDamage);
    void updateInteractablesAndCamps();
    void updateWavesAndAiPlayers();
    void updateHeroAutoAI();
    void updateCompanionHeroAI();
    void autoSpendHeroPoints(EntityHandle h);
    void autoEquipHeroUpgrades(EntityHandle h);
    // Automatically moves equipment from the main hero's bag to companions it upgrades for and equips it on them.
    int32_t autoShareEquipmentWithCompanions(EntityHandle mainHero);
    // Auto-sell equipment in h's bag that cannot be used by (or is obsolete for) both self and all living companions.
    int32_t autoSellUnusablePartyEquipment(EntityHandle h);
    // Out of combat: walk to a friendly shop and purchase affordable level-eligible upgrades for self & companions.
    bool autoBuyPartyUpgrades(EntityHandle mainHero, int32_t player);
    // Out of combat: salvage unneeded gear at a friendly Enchanter NPC and auto-enchant / socket gems for self & companions.
    bool partyNeedsEnchantOrGemWork(int32_t owner) const;
    bool autoEnchantAndGemParty(EntityHandle mainHero, int32_t player);
    void autoSocketBagGemsForHero(EntityHandle h);
    // Auto learn all class-compatible glyphs and inscribe the best glyph in every unlocked slot.
    void autoGlyphsForHero(EntityHandle h);
    // Consume mount reins / glyph tomes sitting in the hero's bag.
    void autoConsumeUnlockItemsForHero(EntityHandle h);
    // Out of combat and heading on a long move: summon the fastest unlocked eligible mount.
    bool autoTryUseMountForHero(EntityHandle h);
    // Out of combat: buy affordable mounts (reins) and rune stones from friendly shops for the party.
    bool autoBuyMountAndRuneStones(EntityHandle mainHero, int32_t player, bool buyMounts, bool buyRunes);
    void autoUseHeroItems(EntityHandle h);
    bool autoRepairHeroEquipment(EntityHandle h);
    void autoCastHeroAbilities(EntityHandle h, entt::entity e, EntityHandle targetUnit, Vec2 targetPos, float dist);
    bool autoHuntForHero(EntityHandle h, int32_t player);
    // True while `h` has a Move order whose goal lies near a friendly shop/enchanter (player-issued merchant trip).
    bool orderHeadingToFriendlyMerchant(EntityHandle h, int32_t player) const;
    // True while hero is traveling to / standing at a merchant after an explicit "go to merchant" request.
    bool heroInMerchantGrace(EntityHandle h);
    struct MerchantVisitGuard {
        EntityHandle hero;
        Vec2 merchantPos{0.0f, 0.0f};
        float range = 12.0f;
        uint64_t expireTick = 0;
    };
    std::vector<MerchantVisitGuard> merchantVisitGuards_;
    void autoStepCompanionHero(EntityHandle h, int32_t player, EntityHandle leader, int32_t slotIdx, int32_t totalCompanions);
    void updateWorldClockAndBgm();
    // P1: 怪物按队伍英雄数自动平衡（副本内重算 kDungeonModId；主世界给敌对怪挂 kPartyScaleModId，
    // 始终保持当前血量百分比）。
    void updatePartySizeScaling(bool force = false);
    void applyPartyScaleToOverworldMonster(entt::entity e, int32_t heroCount, bool preserveHpRatio);
    bool isHostileMonsterUnit(entt::entity e) const;
    // PvE 阵营归属辅助（仅用于 PvE 刷怪/波次/胜利判定）：0（中立友好）或 1..6 中与玩家 1 结盟的槽位。
    // PvP 战斗/声望/预警等逻辑禁止依赖此函数，应使用 isParticipantOwner / areEntitiesHostile / isPvpDamageContext。
    bool isPvEPlayerSideOwner(int32_t owner) const;
    // 将召唤物/图腾溯源至其归属英雄；若本身是英雄则直接返回自身。
    EntityHandle resolveHeroOwnerEntity(EntityHandle h) const;
    void updatePvpSystems();
    void updatePvpArenaMatch();
    void updatePvpBotAI();
    void openArenaGates();
    void spawnArenaShadowSightCrystals();
    void applyArenaGearNormalization(EntityHandle h);
    void onPvpArenaHeroKilled(EntityHandle victim, EntityHandle killer);
    void settlePvpArenaMatch(int32_t winnerTeam, std::string_view reason);
    void finishDuel(EntityHandle winner, EntityHandle loser, DuelEndReason reason);
    bool tryInterceptDuelLethalDamage(EntityHandle source, EntityHandle target);
    float applyPvpHealingScale(EntityHandle healer, EntityHandle target, float rawHeal) const;
    void markPvpCombatIfNeeded(EntityHandle source, EntityHandle target);
    // 联机合作模式下把地图/波次里以玩家槽位 owner 2..N 投放的怪物改归 owner 7。
    int32_t resolveMonsterSpawnOwner(int32_t owner) const;
    // preserveHpFraction = true: 动态重算时保持怪物当前血量百分比（初始生成传 false = 满血）。
    void applyDungeonBalanceScalingToUnit(entt::entity e, bool isBoss, bool preserveHpFraction = false);
    bool isBossImmuneToCc(entt::entity e) const noexcept;
    void updateDungeonAffixes();
    void resetDungeonAfterWipe();
    void spawnDungeonPlacedUnits(); // P1-3: shared placement spawner for enterRandomDungeon() & wipe reset
    void petCommand(const SimCommand& cmd);
    void wearHeroEquipment(entt::entity e, float damageAmount);
    void damageAllHeroEquipment(entt::entity e, int32_t percentLoss);
    Vec2 teleportPlayerHeroesHome(int32_t player);
    void spawnPlacedUnitsFromTerrain(bool skipPlayerHeroes);
    void completeDungeonRun();
    void updateCreepUpgrades();
    void updateVictoryCondition();
    void applyCreepUpgradeToUnit(entt::entity e);
    bool isCreepUpgradeEligible(entt::entity e) const;
    void applyTowerUpgradeToUnit(entt::entity e);
    bool isTowerUpgradeEligible(entt::entity e) const;
    void addHeroExpRaw(EntityHandle h, int32_t exp, int32_t levelCap);
    void executeAbilityPayload(EntityHandle caster, const BakedAbilityProto& ab, float x, float y, int32_t level,
                               EntityHandle targetUnit = kInvalidEntity);
    // WoW implicit-target resolution: validates the clicked point against the ability's
    // target_type (unit_enemy / unit_ally / point_ground / self / cone) and rejects the cast
    // (with a floating toast) before any resource is spent. On success inOutX/Y hold the
    // final cast point and outTargetUnit the resolved unit (kInvalidEntity for ground/self).
    bool resolveCastTarget(entt::entity casterE, const BakedAbilityProto& ab, float clickX, float clickY,
                           float& inOutX, float& inOutY, EntityHandle& outTargetUnit, bool lenient,
                           EntityHandle explicitTarget = kInvalidEntity);
    void castAbilityAtPointInternal(EntityHandle caster, std::string_view abilityId, float x, float y, int32_t level,
                                    EntityHandle targetUnit);
    // WoW party/raid support filter: hero group heals/buffs cover heroes plus their summons;
    // monster casters keep supporting their own faction.
    bool isPartySupportTarget(EntityHandle caster, EntityHandle target) const;
    void updateCinematicState();
    void updateCustomUiBindings();
    void applyPlayerUpgradesToUnit(entt::entity e, int32_t owner);
    void updateRegenAndCooldowns();
    // Starts the swing animation window: duration derived from attack_point so the damage frame
    // lands on the visual strike, with a heavier variant for crits.
    void startAttackAnim(CombatComp& combat, float attackPointSec, float attackIntervalSec, bool crit);
    void updateBuffs();
    void updateMovement();
    void updateCollisionsAndPickups();
    void rebuildDynamicObstacles();
    // Shared death finalization (rewards, dungeon progress, respawn queue, loot, hero record, events).
    // Both dealDamageEx and scripted killUnit go through this so they never diverge.
    void processUnitDeath(EntityHandle target, EntityHandle source);
    Vec2 findSafeFleePoint(Vec2 selfPos, Vec2 threatPos, float fleeDist) const;
    void rebuildSpatialGrid();
    void updateCombat();
    void updateProjectiles();
    void updateRegions(entt::entity e, EntityHandle h, Vec2 pos, RegionTrackerComp& tracker);
    void updateFogOfWar();
    void finalizeDeadUnits();
    void refreshTrackedQuest();
    // Quest runtime helpers (rewards, objective auto-progress, one-shot dialogue rewards)
    void completeQuestInternal(std::string_view questId, int32_t player, EntityHandle hero);
    void grantQuestRewards(const QuestDef& q, int32_t player, EntityHandle hero);
    void advanceQuestObjectives(QuestObjectiveType type, std::string_view targetId, int32_t delta,
                                int32_t player, EntityHandle hero);
    void onQuestObjectivesChanged(QuestDef& q, int32_t player, EntityHandle hero);
    void notifyQuestItemCollected(EntityHandle h, std::string_view itemId);
    std::string dialogueChoiceKey(const DialogueChoiceDef& ch) const;
    bool isDialogueChoiceClaimed(const DialogueChoiceDef& ch) const;
    using TalentAbilityMods = CachedTalentAbilityMods;
    void ensureTalentSpecCache(const TalentTreeComp& tree) const;
    std::string_view dominantTalentBranchView(entt::entity e) const;
    void ensureNavMeshUpToDate() const;
    TalentAbilityMods computeTalentAbilityMods(entt::entity e, std::string_view abilityId) const;
    int32_t computeBranchPointsSpent(entt::entity e, std::string_view branch, bool classTalent) const;
    void applyUnitPlacementOverrides(EntityHandle h, const UnitPlacement& up);
    void initHeroWeaponSkills(entt::entity e, HeroClass hc, int32_t heroLevel);
    void recomputeWeaponSkillBonuses(entt::entity e);
    void tryGainWeaponSkillOnAttack(entt::entity attackerE, EntityHandle attackerH, WeaponType wt, int32_t targetLevel);
    void removeBuffModifiers(StatsComp& stats, uint64_t instId);

    BakedObjectDB bakedDb_;
    TerrainMap terrain_;
    mutable NavMesh navMesh_;
    mutable bool navMeshDirty_ = true;
    std::vector<NavBridgeLink> navBridgeLinks_;
    CollisionSystem collisionSystem_;
    LuaSandboxVM vm_;
    DeterministicRng rng_;
    DeterministicRng procRng_; // dedicated deterministic stream for item/enchant procs (never perturbs combat rolls)
    DeterministicRng lootAffixRng_; // dedicated stream for equipment affix rolls (never perturbs combat/loot rolls)
    entt::registry registry_;
    UniformSpatialGrid spatialGrid_;

    std::vector<HandleSlot> slots_;
    std::vector<uint32_t> freeSlots_;
    std::vector<EntityHandle> liveHandles_; // Maintained sorted by index for deterministic iteration!

    std::vector<ProjectileEntity> projectiles_;
    std::vector<ActiveGroundZone> groundZones_;
    std::vector<PendingGroundAoe> pendingGroundAoes_; // P2-3: telegraphed dodgeable ground eruptions
    std::vector<GroundItemEntity> groundItems_;
    std::vector<DeadHeroRecord> deadHeroes_;
    std::vector<CorpseRecord> corpses_;
    uint64_t nextProjectileId_ = 1;
    uint64_t nextGroundItemId_ = 1;
    uint64_t nextItemInstId_ = 100000;
    uint64_t nextTalentModId_ = 200000;
    uint64_t nextSetModId_ = 300000;
    std::unordered_map<uint64_t, uint64_t> procCooldowns_; // key: (handle << 32) ^ hash(procKey), value: tick ready
    bool tryTriggerProc(EntityHandle attacker, std::string_view procKey, float chance, float cooldownSec,
                        const std::string& selfBuffId, float glowSec, const Color4& glowColor, std::string_view label);
    uint64_t nextEnchantModId_ = 400000;
    uint64_t nextRuneModId_ = 500000;   // v37: rune modifier source range
    uint64_t nextMountModId_ = 600000;  // v37: mount move-speed modifier source range
    uint64_t nextGlyphModId_ = 700000;  // v37: glyph modifier source range
    uint64_t nextBuffInstanceId_ = 1;
    uint32_t lastTickCollisionCount_ = 0;

    std::deque<DeferredEvent> deferredEvents_;
    std::vector<VisualEvent> pendingVisualEvents_;
    std::deque<CombatLogEntry> combatLog_;
    struct CombatStatRecord {
        EntityHandle lastHandle{};
        std::string name;
        HeroClass heroClass = HeroClass::None;
        int32_t owner = 0;
        bool isCompanion = false;
        bool isHero = false;
        double damageDone = 0.0;
        double damageTaken = 0.0;
        double healingDone = 0.0;
        double shieldAbsorbed = 0.0;
        double threatGenerated = 0.0;
        uint64_t damageHits = 0;
        uint64_t healCount = 0;
    };
    std::unordered_map<uint64_t, CombatStatRecord> combatStats_;
    uint64_t nextStatTrackId_ = 1;
    uint64_t statKeyForHandle(EntityHandle h) const;
    CombatStatRecord& mutableStatFor(EntityHandle h);
    void recordDamageStat(EntityHandle source, EntityHandle target, float amount);
    void recordHealingStat(EntityHandle healer, float amount, bool isShield = false);
    void recordThreatStat(EntityHandle source, float amount);
    // Ability display name currently resolving (attribution for combat log / death recap).
    std::string activeAbilityName_;
    struct DeathRecapEntry {
        uint64_t tick = 0;
        std::string sourceName;
        std::string ability;
        float amount = 0.0f;
    };
    std::unordered_map<uint64_t, std::deque<DeathRecapEntry>> deathRecap_;
    std::unordered_map<uint64_t, uint8_t> unitMarkers_;
    std::array<std::vector<DeathRecapHitView>, 8> lastDeathRecap_{};
    std::array<uint64_t, 8> lastOpenWorldCapHintTick_{};
    std::array<uint64_t, 8> lastGrayMobHintTick_{};
    std::array<bool, 8> autoPickup_{true, true, true, true, true, true, true, true};
    std::string lastLootRollText_;
    uint64_t lastLootRollTick_ = 0;
    void logCombatEvent(uint8_t kind, EntityHandle source, EntityHandle target, float amount, bool crit, bool isDot);
    std::vector<uint8_t> fogOfWar_;
    std::vector<int32_t> fogVisibleTiles_;
    std::shared_ptr<const std::vector<uint8_t>> publishedFogGrid_;
    uint64_t fogRevision_ = 0;
    uint64_t lastFogVisionHash_ = 0;
    bool hasFogVisionHash_ = false;
    void invalidateFogOfWarCache() noexcept {
        hasFogVisionHash_ = false;
        publishedFogGrid_.reset();
    }
    void buildSnapshotInto(RenderSnapshot& snap) const;
    std::vector<uint8_t> dynamicObstacleGrid_;
    std::vector<int32_t> dynamicObstacleMarkedTiles_;
    uint64_t lastDynamicObstacleHash_ = 0;
    bool hasDynamicObstacleHash_ = false;
    std::array<int32_t, 8> playerScores_{};
    std::array<int32_t, 8> hearthstoneCooldownTicks_{};
    std::array<int32_t, 8> playerGold_{};
    std::array<int32_t, 8> playerLumber_{};
    std::array<int32_t, 8> playerKeystoneLevel_{}; // 大秘境钥石等级（每玩家，0 表示无钥石，有效 2..20）
    int32_t keystoneOwner_ = 1;                    // 当前大秘境钥石归属玩家（发起进本者，默认玩家1）
    std::array<std::map<std::string, int32_t>, 8> playerUpgrades_;
    // v37: ordered map keeps save output & world hash deterministic; only mentions touched factions.
    std::array<std::map<std::string, int32_t>, 8> playerReputation_;
    std::array<std::vector<std::string>, 8> playerMounts_;      // unlocked mount ids per player (ordered)
    std::array<std::string, 8> selectedMountByPlayer_;          // last selected mount per player

    std::vector<QuestDef> quests_;
    std::set<std::string> usedDialogueChoices_; // 一次性对话奖励已领取记录
    bool suppressQuestProgress_ = false;        // 发放奖励/读档时暂停目标自动推进
    std::vector<CinematicTrackDef> cinematics_;
    std::vector<CustomUiWidgetDef> customUiWidgets_;
    ActiveCinematicState activeCinematic_;

    AllianceMatrix alliance_;
    int32_t fogViewerPlayer_ = 1;
    std::vector<DialogueTreeDef> dialogues_;
    ActiveDialogueSession activeDialogue_;
    std::vector<InteractableDef> interactables_;
    std::vector<CreepCampDef> creepCamps_;
    std::vector<WaveDef> waves_;
    std::vector<AiPlayerDef> aiPlayers_;
    std::vector<DungeonThemeDef> dungeonThemeDefs_;
    std::vector<HeroClassKitDef> heroClassKitDefs_;
    std::vector<BgmZoneDef> bgmZones_;
    std::string activeBgmTrack_ = "town_peace";
    std::string bgmPlaylistZoneId_;
    int32_t bgmPlaylistIndex_ = 0;
    float bgmPlaylistElapsedSec_ = 0.0f;
    std::string activeAmbientTrack_;
    int32_t activeRegionReverb_ = 0;     // acoustics of the region the hero stands in
    float activeRegionReverbWet_ = -1.0f;
    float activeRegionReverbDecay_ = -1.0f;
    int32_t regionWeatherOverride_ = -1; // active region weather effect, -1 = map weather
    std::string activeRegionId_;         // region the player hero is currently inside
    WorldClockState clock_;
    bool prevWasNight_ = false;
    CameraDirective cameraDirective_;
    std::map<std::string, std::string> campaignVariables_;
    bool campaignAdvanceRequested_ = false;
    HudMessageState hudMessage_;
    LeaderboardState leaderboard_;
    Rect playableRect_{0.0f, 0.0f, 0.0f, 0.0f};
    struct PendingUnitRespawn { UnitPlacement placement; int32_t remainingTicks = 300; };
    std::vector<PendingUnitRespawn> pendingUnitRespawns_;

    void applyPlayerHandicapToUnit(entt::entity e, int32_t owner, bool preserveHpRatio = true);

    MapRules rules_;
    std::unordered_map<uint64_t, Vec2> lastHeroSyncPos_;
    std::array<Vec2, 9> playerStartPos_{};
    std::array<bool, 9> hasPlayerStartPos_{};
    std::array<int32_t, 9> playerHandicapPct_{100, 100, 100, 100, 100, 100, 100, 100, 100};
    std::array<std::string, 9> playerRace_{"human", "human", "human", "human", "human", "human", "human", "human", "human"};
    MapOutcome outcome_ = MapOutcome::Ongoing;
    std::string outcomeReason_;
    int32_t victoryBossTotal_ = 0;       // boss units present when the map started (defeat_boss)
    int32_t victoryEnemyBaseTotal_ = 0;  // enemy structures present when the map started (destroy_base)
    GameBalanceConfig balanceConfig_;
    PvpBalanceConfig pvpBalance_;
    PvpCustomArenaConfig customPvpArena_;
    PvpRewardConfig pvpRewardConfig_;
    std::vector<std::pair<int32_t, int32_t>> pvpSealedGateTiles_;
    PvpDuelRecord pvpDuel_;
    PvpMatchState pvpMatch_;
    std::array<PvpPlayerProfile, 8> pvpProfiles_{};
    std::array<std::vector<std::string>, 8> pvpPendingRewardItems_{};
    struct PvpOverworldHeroBackup {
        DeadHeroRecord buildRec;
        Vec2 pos{};
        float hp = 100.0f;
        float mana = 100.0f;
        float resilience = 0.0f;
        bool wasMainHero = false;
    };
    std::vector<PvpOverworldHeroBackup> pvpHeroBackups_;
    AllianceMatrix pvpPrevAlliance_;
    bool pvpHasAllianceBackup_ = false;
    std::array<bool, 8> pvpPrevHeroAutoAI_{};
    int32_t pvpBotThinkTimer_ = 0;
    DungeonRunState dungeonState_;
    int32_t coopPartySize_ = 1;            // P1: 联机合作队伍人数上限（1 = 单人；2..5 = 联机队伍）
    int32_t lastPartyScaleHeroCount_ = -1; // P1: 最近一次按人数平衡时统计的存活英雄数
    bool dungeonWipeResetPending_ = false;
    bool dungeonExitPending_ = false;
    // Overworld snapshot saved on the first dungeon entry so leaving restores the open world.
    struct OverworldBackup {
        bool valid = false;
        TerrainMap terrain;
        Rect playableRect{0.0f, 0.0f, 0.0f, 0.0f};
        std::vector<InteractableDef> interactables;
        std::vector<CreepCampDef> creepCamps;
        std::vector<WaveDef> waves;
        std::vector<AiPlayerDef> aiPlayers;
        WeatherType weather = WeatherType::Clear;
        float timeOfDay = 10.0f;
        std::vector<std::pair<EntityHandle, Vec2>> heroPositions;
    };
    OverworldBackup overworld_;
    int32_t creepUpgradeTier_ = 0;        // increments every kCreepUpgradeIntervalSec while the match runs
    int32_t creepUpgradeTimerTicks_ = 0;
    // Hero Auto-Pilot & Companion AI runtime state (not serialized; deterministic per tick)
    std::array<bool, 8> heroAutoAI_{};
    std::array<int32_t, 8> heroAutoAITimer_{};
    std::array<uint64_t, 8> lastAutoRepairTick_{};
    std::array<int32_t, 8> heroAutoAICalmTicks_{};
    std::array<int32_t, 8> companionAITimer_{};
    uint64_t heroAutoAIDungeonCounter_ = 0;
    uint32_t terrainRevision_ = 1;
    uint32_t terrainPathingRevision_ = 1;
    uint32_t dynamicObstacleRevision_ = 1;
    struct CachedFlowField {
        FlowField field;
        uint64_t lastUse = 0;
    };
    mutable std::unordered_map<int64_t, CachedFlowField> flowFieldCache_;
    mutable uint64_t flowFieldUseCounter_ = 0;
    mutable uint32_t flowFieldCacheTerrainRev_ = 0;
    mutable uint32_t flowFieldCacheDynRev_ = 0;
    int32_t tickAutoRepathBudget_ = 16;

    // Reusable per-tick scratch buffers (zero steady-state heap churn in movement/collision/spatial queries)
    std::vector<RvoAgent> rvoAgentsScratch_;
    std::vector<int32_t> rvoAgentIdxBySlot_;
    std::vector<RvoAgent> rvoNearbyScratch_;
    std::vector<EntityHandle> spatialQueryScratch_;
    std::vector<DynamicBody> collisionBodiesScratch_;
    std::vector<EntityHandle> pickupHeroScratch_;
    std::string trackedQuestId_;

    std::vector<SimCommand> pendingCommands_;
    struct RpgChunkAssembly {
        int32_t sender = 0;
        int32_t totalChunks = 0;
        std::vector<std::string> parts;
        std::vector<bool> have;
        int32_t received = 0;
    };
    std::map<int32_t, RpgChunkAssembly> rpgChunkAssemblies_; // key = targetPlayerId，跨回合确定性重组
    ReplayLog recordedReplay_;
    bool playbackMode_ = false;
    std::size_t playbackCursor_ = 0;

    uint64_t tick_ = 0;
    bool started_ = false;
    bool inStepTick_ = false;
    bool multiplayerSession_ = false;
    std::function<void(SimCommand)> commandRouter_;
    bool pieCheatOverride_ = false;
    bool bypassEquipLevelCheck_ = false;
    std::array<bool, 8> cheatGodMode_{};
    std::array<bool, 8> cheatNoCooldown_{};
    bool cheatRevealMap_ = false;
    std::string lastCheatFeedback_;
    SnapshotDoubleBuffer snapshotBuffer_;
};

} // namespace wce
