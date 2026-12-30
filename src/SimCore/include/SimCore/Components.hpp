#pragma once

#include "CoreBase/EntityHandle.hpp"
#include "CoreBase/Math.hpp"
#include "ObjectDB/ObjectTypes.hpp"
#include "SimCore/MonsterAI.hpp"
#include "SimCore/RenderSnapshot.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace wce {

struct HandleTag {
    EntityHandle handle;
};

struct TransformComp {
    Vec2 pos;
    float facing = 0.0f;
    float radius = 0.45f;
    float jumpZ = 0.0f;
    float jumpVelZ = 0.0f;
    float jumpAirTime = 0.0f;   // seconds airborne in current jump (drives Jump -> Fall transition)
    int32_t landStateTicks = 0; // remaining ticks of Land recovery after touching ground
    Vec2 airDrift{0.0f, 0.0f}; // horizontal heading carried through a jump (air-control momentum)
    // Editor-authored visual tilt (radians); gameplay still uses facing for heading.
    float visualPitch = 0.0f;
    float visualRoll = 0.0f;
};

enum class CompanionStance : uint8_t {
    FollowAssist = 0, // 跟随主英雄并协助攻击其目标/反击威胁
    Aggressive   = 1, // 主动索敌并施法，同时保持在主英雄周围活动
    Hold         = 2  // 原地待命，不追击仅在原地支援与反击
};

enum class CompanionRole : uint8_t {
    Tank      = 0, // 前排承伤、聚怪与嘲讽（战士 / 圣骑士）
    Healer    = 1, // 后排治疗、驱散与团队辅助（牧师 / 德鲁伊 / 萨满）
    RangedDps = 2, // 远程输出、风筝保持安全距离（法师 / 术士 / 猎人）
    MeleeDps  = 3  // 近战切入与爆发输出（盗贼等）
};

inline CompanionRole CompanionRoleForClass(HeroClass hc) noexcept {
    switch (hc) {
        case HeroClass::Warrior:
        case HeroClass::Paladin:
            return CompanionRole::Tank;
        case HeroClass::Priest:
        case HeroClass::Druid:
        case HeroClass::Shaman:
            return CompanionRole::Healer;
        case HeroClass::Mage:
        case HeroClass::Warlock:
        case HeroClass::Hunter:
            return CompanionRole::RangedDps;
        case HeroClass::Rogue:
        default:
            return CompanionRole::MeleeDps;
    }
}

inline const char* CompanionRoleTagZh(CompanionRole role) noexcept {
    switch (role) {
        case CompanionRole::Tank:      return "坦";
        case CompanionRole::Healer:    return "疗";
        case CompanionRole::RangedDps: return "远";
        case CompanionRole::MeleeDps:  return "近";
    }
    return "辅";
}

inline const char* CompanionRoleDescZh(CompanionRole role) noexcept {
    switch (role) {
        case CompanionRole::Tank:      return "前排聚怪嘲讽";
        case CompanionRole::Healer:    return "后排治疗保距";
        case CompanionRole::RangedDps: return "远程风筝输出";
        case CompanionRole::MeleeDps:  return "近战突袭输出";
    }
    return "智能协助";
}

struct UnitIdentityComp {
    uint32_t protoIndex = 0;
    ProtoId protoId;
    int32_t owner = 1;
    bool isStructure = false;
    bool isHero = false;
    HeroClass heroClass = HeroClass::None;
    ArmorClass armorProficiency = ArmorClass::Plate;
    int32_t unitLevel = 1;
    UnitRank unitRank = UnitRank::Normal;
    MovementType movementType = MovementType::Ground;
    bool dead = false;
    bool isCompanion = false;
    CompanionStance companionStance = CompanionStance::FollowAssist;
    std::string instanceTag; // Author-assigned tag copied from UnitPlacement or set via scripts
};

struct StatsComp {
    float hp = 100.0f;
    float mana = 100.0f; // Unified primary class resource (Mana / Rage 0..100 / Energy 0..100 / Focus 0..100)
    ResourceType resourceType = ResourceType::Mana;
    int32_t comboPoints = 0;
    int32_t maxComboPoints = 5;
    int32_t soulShards = 0;         // Warlock soul shards (0..maxSoulShards), spent by Soul Fire
    int32_t maxSoulShards = 5;
    uint64_t lastCombatTick = 0;    // 0 = never entered combat; in combat for 5s (150 ticks) after attack/hit/cast
    uint64_t lastPvpCombatTick = 0; // v49: 0 = not in PvP combat; enforces strict 5s PvP combat lock
    uint64_t lastManaSpendTick = 0; // WoW Five-Second Rule (FSR): spirit mana regen pauses for 5s after spending mana
    uint64_t lastHitFlashTick = 0;  // Pure visual hit-flash timestamp (tick + 1); excluded from world hash
    float lastHitFlashStrength = 0.0f;
    int32_t lastHitFlashDurationTicks = 6;
    bool wasInCombat = false;
    int32_t pvpTrinketCooldownTicks = 0; // v49: Gladiator Medallion cooldown (ticks @ 30Hz)
    int32_t pvpCcImmuneTicks = 0;        // v49: brief CC immunity window after trinket (0.5s @ 30Hz)
    int32_t pvpShadowSightTicks = 0;     // v49: Arena Shadow Sight anti-stealth detection duration (15s @ 30Hz)
    static constexpr uint64_t kCombatTimeoutTicks = 150;  // 5.0s at 30Hz
    static constexpr uint64_t kFiveSecondRuleTicks = 150; // 5.0s at 30Hz
    static constexpr int32_t kGcdTicksDefault = 45;       // 1.5s WoW Global Cooldown at 30Hz
    static constexpr int32_t kGcdTicksEnergy = 30;        // 1.0s WoW Rogue/Energy GCD at 30Hz
    static constexpr int32_t kGcdTicksMin = 30;           // 1.0s minimum haste-reduced GCD floor at 30Hz
    static constexpr int32_t kSpellQueueWindowTicks = 9;  // 300ms Spell Queue input buffer at 30Hz
    int32_t gcdTicks = 0;
    int32_t gcdTotalTicks = kGcdTicksDefault;
    std::array<int32_t, 6> schoolLockoutTicks{};          // Per-DamageSchool interrupt lockout countdown (ticks)
    float baseHpProto = 100.0f;
    float baseManaProto = 100.0f;
    float baseDamageProto = 12.0f;
    float baseArmorProto = 0.0f;
    float baseCritProto = 0.05f;
    float baseDodgeProto = 0.05f;
    float baseAttackCdProto = 1.2f;
    float hpRegenBase = 1.0f;
    float manaRegenBase = 1.5f;
    std::string primaryAttr = "str";

    // Primary RPG Attributes (all 5 classic WoW stats backed by zero-drift ModifierStack!)
    ModifierStack stamina{12.0};
    ModifierStack strength{10.0};
    ModifierStack agility{10.0};
    ModifierStack intelligence{10.0};
    ModifierStack spirit{10.0};

    // Derived Combat & Movement Attributes (ModifierStack)
    ModifierStack maxHp{100.0};
    ModifierStack maxMana{100.0};
    ModifierStack moveSpeed{4.0};
    ModifierStack armor{0.0};
    ModifierStack dodgeChance{0.05};
    ModifierStack parryChance{0.0};
    ModifierStack magicResist{0.05};
    // 6-school elemental resistances (0:Phys unused, 1:Frost, 2:Fire, 3:Nature, 4:Shadow, 5:Arcane)
    std::array<ModifierStack, 6> schoolResist{
        ModifierStack{0.0}, ModifierStack{0.05}, ModifierStack{0.05},
        ModifierStack{0.05}, ModifierStack{0.05}, ModifierStack{0.05}
    };
    ModifierStack blockChance{0.0};
    ModifierStack blockValue{0.0};
    ModifierStack hpRegenBonus{0.0};
    ModifierStack attackDamage{12.0};
    ModifierStack attackPower{0.0};    // 攻击强度 (AP: 每14点AP = +1.0物理武器DPS，并加成物理技能)
    ModifierStack threatPct{0.0};      // 仇恨倍率增量（-0.2 = 仇恨 -20%，+0.5 = +50%）
    ModifierStack attackCooldown{1.2};
    ModifierStack attackSpeedPct{0.0}; // Positive = faster attack speed!
    ModifierStack spellHastePct{0.0};  // 法术急速 (缩短法术读条、法系GCD、DoT跳数周期)
    ModifierStack meleeHastePct{0.0};  // 近战急速 (加快近战攻速、能量回复、近战GCD)
    ModifierStack rangedHastePct{0.0}; // 远程急速 (加快远程攻速、集中值回复、远程读条/GCD)
    ModifierStack hastePct{0.0};       // 全能急速 (同时叠加至法术/近战/远程急速)
    ModifierStack critChance{0.05};
    ModifierStack critMult{2.0};       // Physical crit multiplier (base 2.0x + bonus_crit_damage)
    ModifierStack spellCritMult{1.5};  // Spell crit multiplier (WoW classic base 1.5x + bonus_crit_damage)
    ModifierStack hitChance{0.0};      // 物理命中: 抵消双持 Miss 惩罚
    ModifierStack spellHitChance{0.0}; // 法术命中: 抵消对英雄/首领的法术未命中
    ModifierStack spellPower{1.0};
    ModifierStack spellDamage{0.0};    // 法术伤害 (SP: 固定法术伤害/治疗加成，受法术强度倍率放大)
    ModifierStack healPct{0.0};        // 治疗效果 +% (天赋/增益)
    ModifierStack spellDurationPct{0.0}; // 法术与增益持续时间 +% (天赋/增益)
    ModifierStack mp5{0.0};            // 每 5 秒回复法力 (不受五秒规则影响)
    ModifierStack resilience{0.0};     // v49: PvP 韧性减伤比例 (0.20 = PvP 承伤 -20%，受上限钳制)

    // Weapon & Armor/Damage typing
    ArmorType baseArmorType = ArmorType::Medium;
    ArmorType activeArmorType = ArmorType::Medium;
    DamageType damageType = DamageType::Normal;
    float weaponMinDmg = 0.0f;
    float weaponMaxDmg = 0.0f;
    float weaponAttackSpeed = 0.0f; // Attacks per second derived from equipped weapon's swing interval (0 = unit default)
    float offHandWeaponMinDmg = 0.0f;
    float offHandWeaponMaxDmg = 0.0f;
    float offHandWeaponAttackSpeed = 0.0f;
    float baseAttackRange = 1.5f;
    float weaponRangeBonus = 0.0f;
    bool dualWielding = false;
    WeaponType mainHandWeaponType = WeaponType::Unarmed;
    WeaponType offHandWeaponType = WeaponType::None;
    bool usesRangedWeapon = false;

    float sightRange = 10.0f;
    float mass = 1.0f;

    bool isInCombat(uint64_t nowTick) const noexcept {
        return lastCombatTick > 0 && nowTick < lastCombatTick + kCombatTimeoutTicks;
    }
    bool isInPvpCombat(uint64_t nowTick, int32_t holdTicks = static_cast<int32_t>(kCombatTimeoutTicks)) const noexcept {
        return lastPvpCombatTick > 0 && nowTick < lastPvpCombatTick + static_cast<uint64_t>(std::max(1, holdTicks));
    }
    bool isManaFsrLocked(uint64_t nowTick) const noexcept {
        return resourceType == ResourceType::Mana && lastManaSpendTick > 0 &&
               nowTick < lastManaSpendTick + kFiveSecondRuleTicks;
    }
    int32_t defaultGcdTicks() const noexcept {
        return (resourceType == ResourceType::Energy) ? kGcdTicksEnergy : kGcdTicksDefault;
    }
    float effectiveSpellHaste() const noexcept {
        return std::clamp(static_cast<float>(spellHastePct.value() + hastePct.value()), -0.50f, 2.00f);
    }
    float effectiveMeleeHaste() const noexcept {
        return std::clamp(static_cast<float>(meleeHastePct.value() + hastePct.value()), -0.50f, 2.00f);
    }
    float effectiveRangedHaste() const noexcept {
        return std::clamp(static_cast<float>(rangedHastePct.value() + hastePct.value()), -0.50f, 2.00f);
    }
    float effectiveCastTimeSec(float baseCastSec, bool isRangedPhysical = false) const noexcept {
        if (baseCastSec <= 0.0f) return 0.0f;
        const float h = isRangedPhysical ? effectiveRangedHaste() : effectiveSpellHaste();
        return baseCastSec / std::max(0.50f, 1.0f + h);
    }
    int32_t effectiveGcdTicks(bool isPhysical = false, bool isRanged = false) const noexcept {
        if (resourceType == ResourceType::Energy) return kGcdTicksEnergy;
        const float h = isPhysical ? (isRanged ? effectiveRangedHaste() : effectiveMeleeHaste())
                                   : effectiveSpellHaste();
        const float raw = static_cast<float>(kGcdTicksDefault) / std::max(0.50f, 1.0f + h);
        return std::clamp(static_cast<int32_t>(std::lround(raw)), kGcdTicksMin, kGcdTicksDefault * 2);
    }
    bool isSchoolLocked(DamageSchool sc) const noexcept {
        const std::size_t idx = static_cast<std::size_t>(sc);
        return idx < schoolLockoutTicks.size() && schoolLockoutTicks[idx] > 0;
    }
    float healingPower() const noexcept {
        // Classic WoW Spell Damage -> Healing Power equivalence: 50 Spell Damage = 100 Healing Power (2.0x)
        return std::max(0.0f, static_cast<float>(spellDamage.value())) * 2.0f;
    }

    static constexpr double kMaxPhysCritMult = 3.0;
    static constexpr double kMaxSpellCritMult = 2.75;
    static constexpr float kMaxMoveSpeedCap = 12.0f;

    float effectiveAttacksPerSecond() const noexcept {
        float baseAps = (weaponAttackSpeed > 0.05f)
                        ? weaponAttackSpeed
                        : (1.0f / std::max(0.25f, static_cast<float>(attackCooldown.value())));
        float aspdBonus = static_cast<float>(attackSpeedPct.value());
        float hasteBonus = usesRangedWeapon ? effectiveRangedHaste() : effectiveMeleeHaste();
        // Additive ASPD + Haste prevents multiplicative speed explosions on endgame weapons.
        float mult = std::clamp(1.0f + aspdBonus + hasteBonus, 0.25f, 3.0f);
        return std::clamp(baseAps * mult, 0.25f, 6.0f);
    }

    float effectiveAttackInterval() const noexcept {
        return 1.0f / effectiveAttacksPerSecond();
    }

    float threatMult() const noexcept {
        return std::max(0.05f, 1.0f + static_cast<float>(threatPct.value()));
    }

    float apDamagePerSwing() const noexcept {
        float ap = std::max(0.0f, static_cast<float>(attackPower.value()));
        if (ap <= 0.001f) return 0.0f;
        float swingSec = (weaponAttackSpeed > 0.05f)
                         ? (1.0f / weaponAttackSpeed)
                         : std::max(0.25f, static_cast<float>(attackCooldown.value()));
        return (ap / 14.0f) * swingSec;
    }

    float mainHandSwingSec() const noexcept {
        return (weaponAttackSpeed > 0.05f)
               ? (1.0f / weaponAttackSpeed)
               : std::max(0.25f, static_cast<float>(attackCooldown.value()));
    }

    // Hero attackDamage (base + primary attribute + bonus damage) is normalized as a DPS-like
    // baseline so switching between 1.4s daggers and 4.0s two-handers does not make slower
    // weapons lose most of the character's primary-attribute damage. Non-hero monsters keep
    // their original per-swing attackDamage.
    bool normalizeAttackDamageDps = false;
    static float attackDamageReferenceAps(WeaponType) noexcept {
        return 1.0f;
    }
    float scaledAttackDamage(float swingSec, WeaponType wt) const noexcept {
        const float dmg = static_cast<float>(attackDamage.value());
        return normalizeAttackDamageDps
               ? dmg * std::max(0.05f, swingSec) * attackDamageReferenceAps(wt)
               : dmg;
    }
    float attackDamagePerSwing() const noexcept {
        return scaledAttackDamage(mainHandSwingSec(), mainHandWeaponType);
    }

    float effectiveMinDamage() const noexcept {
        float flatBonus = attackDamagePerSwing() + apDamagePerSwing();
        return (weaponMaxDmg > 0.0f) ? std::max(1.0f, weaponMinDmg + flatBonus) : std::max(1.0f, flatBonus * 0.9f);
    }

    float effectiveMaxDamage() const noexcept {
        float flatBonus = attackDamagePerSwing() + apDamagePerSwing();
        return (weaponMaxDmg > 0.0f) ? std::max(1.0f, weaponMaxDmg + flatBonus) : std::max(1.0f, flatBonus * 1.1f);
    }

    // Dual-wield hit penalty: main hand 15% miss, off hand 30% miss, reduced by physical hitChance.
    static constexpr float kDualWieldMainMissBase = 0.15f;
    static constexpr float kDualWieldOffMissBase = 0.30f;
    static constexpr float kDualWieldOffDamageMult = 0.50f;

    float mainHandMissChance() const noexcept {
        return dualWielding ? std::max(0.0f, kDualWieldMainMissBase - static_cast<float>(hitChance.value())) : 0.0f;
    }
    float offHandMissChance() const noexcept {
        return dualWielding ? std::max(0.0f, kDualWieldOffMissBase - static_cast<float>(hitChance.value())) : 0.0f;
    }
    float spellMissAgainstTarget(bool targetIsHero, bool targetIsBoss) const noexcept {
        // Enemy bosses resist 15% spells, enemy heroes resist 5%; spell hit rating offsets this.
        const float baseMiss = targetIsBoss ? 0.15f : (targetIsHero ? 0.05f : 0.0f);
        return std::max(0.0f, baseMiss - static_cast<float>(spellHitChance.value()));
    }
    float effectiveOffHandAttacksPerSecond() const noexcept {
        if (!dualWielding) return 0.0f;
        float baseAps = (offHandWeaponAttackSpeed > 0.05f) ? offHandWeaponAttackSpeed : 1.0f;
        float aspdBonus = static_cast<float>(attackSpeedPct.value());
        float mult = std::clamp(1.0f + aspdBonus + effectiveMeleeHaste(), 0.25f, 3.0f);
        return std::clamp(baseAps * mult, 0.25f, 6.0f);
    }
    float effectiveOffHandMinDamage() const noexcept {
        if (!dualWielding) return 0.0f;
        float aps = offHandWeaponAttackSpeed > 0.05f ? offHandWeaponAttackSpeed : 1.0f;
        float swingSec = 1.0f / std::max(0.05f, aps);
        float apSwing = std::max(0.0f, static_cast<float>(attackPower.value())) / 14.0f * swingSec;
        float flat = (scaledAttackDamage(swingSec, offHandWeaponType) + apSwing) * kDualWieldOffDamageMult;
        return std::max(1.0f, offHandWeaponMinDmg * kDualWieldOffDamageMult + flat);
    }
    float effectiveOffHandMaxDamage() const noexcept {
        if (!dualWielding) return 0.0f;
        float aps = offHandWeaponAttackSpeed > 0.05f ? offHandWeaponAttackSpeed : 1.0f;
        float swingSec = 1.0f / std::max(0.05f, aps);
        float apSwing = std::max(0.0f, static_cast<float>(attackPower.value())) / 14.0f * swingSec;
        float flat = (scaledAttackDamage(swingSec, offHandWeaponType) + apSwing) * kDualWieldOffDamageMult;
        return std::max(1.0f, offHandWeaponMaxDmg * kDualWieldOffDamageMult + flat);
    }

    float computeExpectedDps() const noexcept {
        float avgHit = 0.5f * (effectiveMinDamage() + effectiveMaxDamage());
        float cc = static_cast<float>(std::clamp(critChance.value(), 0.0, 0.65));
        float cm = static_cast<float>(std::clamp(critMult.value(), 1.0, kMaxPhysCritMult));
        float dps = avgHit * (1.0f + cc * (cm - 1.0f)) * effectiveAttacksPerSecond() * (1.0f - mainHandMissChance());
        if (dualWielding) {
            float ohAvg = 0.5f * (effectiveOffHandMinDamage() + effectiveOffHandMaxDamage());
            dps += ohAvg * (1.0f + cc * (cm - 1.0f)) * effectiveOffHandAttacksPerSecond() * (1.0f - offHandMissChance());
        }
        return dps;
    }
};

struct HeroProgressComp {
    int32_t level = 1;
    int32_t exp = 0;
    int32_t expToNext = 100;
    int32_t skillPoints = 1;
    int32_t talentPoints = 2; // Start with 2 talent points so players can test Talent Tree immediately!
    float strPerLevel = 2.5f;
    float agiPerLevel = 1.8f;
    float intPerLevel = 2.0f;
    float staPerLevel = 2.6f;
    float spiPerLevel = 2.0f;
    // Companion tactical AI cooldowns (deterministic tick counters)
    int32_t companionTauntCooldownTicks = 0;
    int32_t companionKiteCooldownTicks = 0;
    uint64_t statTrackId = 0; // stable combat-statistics key preserved across death/revival
};

struct AbilitySlot {
    std::string abilityId;
    int32_t level = 1;
    int32_t cooldownTicks = 0;
};

struct SpellQueueEntry {
    bool active = false;
    int32_t slotIndex = -1;
    Vec2 targetPos;
    EntityHandle targetUnit = kInvalidEntity;
    int32_t expireTicks = 0;
};

struct AbilityBookComp {
    std::vector<AbilitySlot> slots;
    SpellQueueEntry queuedSpell;
};

inline constexpr std::size_t kRuneSocketCap = 3;

// 暗黑式随机词缀：掉落时一次性 roll 定数值并存在物品实例上（随穿脱、丢弃、存档一起走）。
struct RolledAffix {
    std::string stat;      // 词缀属性 key，如 "str" / "crit"
    float value = 0.0f;    // roll 出的实际值（百分比词缀存小数，0.03 = 3%）
    float minValue = 0.0f; // 本次 roll 区间的下限（用于算完美度）
    float maxValue = 0.0f; // 本次 roll 区间的上限
};

struct ItemInstance {
    uint64_t instanceId = 0;
    std::string itemId;
    int32_t charges = 0;
    int32_t stackCount = 1;
    int32_t durability = -1; // <0 = full durability (max_durability from the item prototype)
    // v37: socketed rune ids (travel with the item across equip / unequip / save)
    std::array<std::string, kRuneSocketCap> runes{};
    int32_t extraRuneSockets = 0; // 打孔道具为该物品实例额外增加的宝石孔数（与 runes 一起随实例移动）
    bool bound = false; // BoP/BoE：拾取绑定或装备绑定后置 true（绑定后不可流通）
    std::vector<RolledAffix> affixes; // 随机词缀；掉落装备实例上生成（套装也额外叠少量随机词缀，固定底子不动）
    float weaponDmgScale = 1.0f;     // 武器白字伤害区间浮动倍率（掉落/洗练在 0.85~1.15 roll；1.0 = 模板原值）
};

struct InventoryComp {
    static constexpr std::size_t kSlotsPerBagLevel = 60;
    static constexpr int32_t kMaxBagLevel = 10;
    static constexpr std::size_t kDefaultSlots = 60;
    int32_t bagLevel = 1;
    std::vector<std::optional<ItemInstance>> slots = std::vector<std::optional<ItemInstance>>(kDefaultSlots);

    std::size_t capacity() const noexcept { return slots.size(); }
    int32_t usedCount() const noexcept {
        int32_t n = 0;
        for (const auto& s : slots) {
            if (s.has_value()) ++n;
        }
        return n;
    }
};

struct EquippedSlotItem {
    ItemInstance item;
    std::string enchantId;
    uint64_t enchantModSourceId = 0;
    std::array<uint64_t, kRuneSocketCap> runeModSources{}; // v37: active rune modifier sources per socket
};

// v48: shared consumable-use cooldown per unit (set by items with use_cooldown_sec > 0, e.g. 生命/魔法药水).
// Attached to the user entity on first drink; ticks down in updateRegenAndCooldowns and dies with the entity.
struct ItemUseCooldownComp {
    int32_t remainingTicks = 0;
};

struct EquipmentComp {
    static constexpr std::size_t kSlotCount = static_cast<std::size_t>(EquipSlot::Count);
    std::array<std::optional<EquippedSlotItem>, kSlotCount> slots{};
    bool offHandLockedByTwoHand = false;
    // Active set modifier sources: setId -> (count, modSourceId)
    std::unordered_map<std::string, int32_t> activeSetCounts;
    std::unordered_map<std::string, uint64_t> setModSources;
    // v39: Abilities automatically granted by equipped items (e.g. legendary weapon skills)
    std::vector<std::string> grantedAbilities;
};

// v39: Hero Weapon Skill Proficiency (WoW classic: cap = heroLevel * 5, bonuses can exceed cap)
struct WeaponSkillComp {
    static constexpr std::size_t kTypeCount = static_cast<std::size_t>(WeaponType::Count);
    std::array<int32_t, kTypeCount> skill{};      // learned base skill (0 = unlearned; 1..heroLevel*5)
    std::array<int32_t, kTypeCount> bonusSkill{}; // typed bonus from items
    int32_t globalBonusSkill = 0;                 // untyped bonus from items/enchants/runes/talents

    static int32_t MaxBaseForLevel(int32_t heroLevel) noexcept {
        return std::max(5, heroLevel * 5);
    }
    int32_t baseSkill(WeaponType wt) const noexcept {
        const std::size_t idx = static_cast<std::size_t>(wt);
        return (idx > 0 && idx < kTypeCount) ? skill[idx] : 0;
    }
    int32_t extraBonus(WeaponType wt) const noexcept {
        const std::size_t idx = static_cast<std::size_t>(wt);
        const int32_t typed = (idx > 0 && idx < kTypeCount) ? bonusSkill[idx] : 0;
        return typed + globalBonusSkill;
    }
    int32_t effectiveSkill(WeaponType wt) const noexcept {
        const int32_t base = baseSkill(wt);
        return std::max(1, base + extraBonus(wt));
    }
};

struct CachedTalentAbilityMods {
    float dmgMult = 1.0f;
    float cdMult = 1.0f;
    float manaMult = 1.0f;
    float critBonus = 0.0f;
    float rangeMult = 1.0f;     // 施法距离倍率
    float radiusMult = 1.0f;    // 范围半径倍率
    float castTimeMult = 1.0f;  // 吟唱时间倍率 (<= 1 = 更快)
};

struct TalentTreeComp {
    // talentId -> current invested rank
    std::unordered_map<std::string, int32_t> ranks;
    std::unordered_map<std::string, uint64_t> modifierSources;
    std::vector<std::string> unlockedAbilities; // abilities granted by T5 keystone talents

    // Derived caches (invalidated on learnTalent/resetTalents/restoreDeadHero; not serialized)
    mutable bool specCacheDirty = true;
    mutable std::string cachedDominantBranch;
    mutable int32_t cachedDominantBranchAllPts = 0;
    mutable float cachedSpecHealMult = 1.0f;
    mutable uint32_t cachedGlyphRev = 0;
    mutable std::unordered_map<uint64_t, CachedTalentAbilityMods> abilityModsCache;

    void invalidateCache() noexcept {
        specCacheDirty = true;
        cachedDominantBranch.clear();
        cachedDominantBranchAllPts = 0;
        cachedSpecHealMult = 1.0f;
        abilityModsCache.clear();
    }
};

// ---- v37: Mount / Glyph runtime components ----

struct MountComp {
    std::string mountId;        // currently ridden mount prototype id ("" = not mounted)
    std::string pendingMountId; // mount being summoned (cast bar in progress)
    int32_t castRemainTicks = 0;
    int32_t castTotalTicks = 0;
    uint64_t speedModSource = 0; // ModifierStack source id currently applied to moveSpeed
};

// Glyph slot rules: 0..2 = major (unlock Lv 10/20/30), 3..5 = minor (unlock Lv 15/25/35).
inline constexpr int32_t kGlyphMajorSlotCount = 3;
inline constexpr int32_t kGlyphMinorSlotCount = 3;
inline constexpr int32_t kGlyphSlotCount = kGlyphMajorSlotCount + kGlyphMinorSlotCount;
inline constexpr int32_t kGlyphSlotUnlockLevels[kGlyphSlotCount] = {10, 20, 30, 15, 25, 35};
inline constexpr int32_t GlyphSlotUnlockLevel(int32_t slotIndex) noexcept {
    return (slotIndex >= 0 && slotIndex < kGlyphSlotCount) ? kGlyphSlotUnlockLevels[slotIndex] : 1;
}
inline bool GlyphSlotUnlocked(int32_t heroLevel, int32_t slotIndex) noexcept {
    return slotIndex >= 0 && slotIndex < kGlyphSlotCount && heroLevel >= GlyphSlotUnlockLevel(slotIndex);
}

struct GlyphComp {
    std::array<std::string, kGlyphMajorSlotCount> majorSlots{};
    std::array<std::string, kGlyphMinorSlotCount> minorSlots{};
    std::array<uint64_t, kGlyphSlotCount> modifierSources{}; // 0..2 major, 3..5 minor
    std::array<bool, kGlyphSlotCount> slotGrantedAbility{};  // slot added its unlock ability to the spellbook
    std::vector<std::string> knownGlyphs;                    // learned glyphs, insertion ordered
    uint32_t slotRevision = 1;                               // bumped on inscribe/clear/reapply for cache invalidation
};

struct GroundItemEntity {
    uint64_t id = 0;
    std::string itemId;
    Vec2 pos;
    int32_t charges = 0;
    int32_t stackCount = 1;
    float pickupRadius = 1.15f;
    // 完整物品实例（保留随机词缀、宝石、耐久、绑定）；非空时优先于上面的摘要字段。
    std::optional<ItemInstance> instance;
};

struct ShopStockEntry {
    std::string itemId;
    int32_t stock = 3;
    int32_t maxStock = 3;
    int32_t restockTimerTicks = 0;
    int32_t restockIntervalTicks = 600; // 20s per restock
};

struct ShopComp {
    float interactRange = 12.0f;
    std::vector<ShopStockEntry> stock;
};

// v44: 附魔商人标记（分解装备 / 按材料附魔 / 按材料镶嵌宝石）
struct EnchanterComp {
    float interactRange = 12.0f;
};

struct DeadHeroRecord {
    int32_t owner = 1;
    std::string protoId;
    HeroClass heroClass = HeroClass::None;
    int32_t level = 1;
    int32_t reviveRemainingTicks = 300; // 10s default altar revival
    int32_t buyoutGoldCost = 150;
    Vec2 spawnPos{24.5f, 16.0f};
    bool hasSpawnPos = false;
    bool isCompanion = false;
    CompanionStance companionStance = CompanionStance::FollowAssist;
    // P0-1: full character build snapshot taken at death so altar revival does NOT wipe
    // gear / inventory / talents / spellbook / glyphs. (std::optional: old records stay valid.)
    std::optional<HeroProgressComp> progress;
    std::optional<AbilityBookComp> abilityBook;
    std::optional<InventoryComp> inventory;
    std::optional<EquipmentComp> equipment;
    std::optional<TalentTreeComp> talents;
    std::optional<GlyphComp> glyphs;
    std::optional<WeaponSkillComp> weaponSkills;
};

// A unit that died and lingers as a corpse until it decays (or is removed by script).
struct CorpseRecord {
    EntityHandle sourceHandle = kInvalidEntity;
    ProtoId protoId;
    int32_t owner = 0;
    Vec2 pos{};
    float facing = 0.0f;
    int32_t decayTicks = 0;
    int32_t maxDecayTicks = 1;
    bool isHero = false;
    bool skeleton = false;
};

enum class WorkerPhase : uint8_t {
    Idle = 0,
    MovingToResource,
    Harvesting,
    ReturningCargo,
    Building
};

struct WorkerComp {
    WorkerPhase phase = WorkerPhase::Idle;
    bool harvestingGold = true; // true = Gold Mine, false = Lumber Tree
    EntityHandle resourceTarget = kInvalidEntity;
    Vec2 resourcePos{0.0f, 0.0f};
    EntityHandle buildTarget = kInvalidEntity;
    int32_t carryAmount = 0;
    int32_t gatherTicksRemaining = 0;
};

struct ConstructionComp {
    bool complete = false;
    int32_t progressTicks = 0;
    int32_t totalTicks = 120;
};

struct TrainQueueEntry {
    std::string unitProtoId;
    int32_t remainingTicks = 90;
    int32_t totalTicks = 90;
};

struct ProductionComp {
    std::vector<TrainQueueEntry> queue;
    Vec2 rallyPoint{0.0f, 0.0f};
    bool hasRally = false;
};

struct GoldMineComp {
    int32_t goldRemaining = 12500;
};

enum class OrderKind : uint8_t {
    Idle = 0,
    Move,
    AttackMove,
    AttackUnit,
    AttackInteractable,
    Patrol,
    DirectSteer
};

struct OrderComp {
    OrderKind kind = OrderKind::Idle;
    Vec2 goal;
    EntityHandle targetUnit = kInvalidEntity;
    std::string targetInteractableId;
    std::vector<Vec2> path;
    std::size_t pathIndex = 0;
    uint64_t lastRepathTick = 0;
    Vec2 lastRepathGoal{0.0f, 0.0f};
    Vec2 lastMovePos{0.0f, 0.0f};
    uint16_t stuckTicks = 0;
    // Patrol loop (OrderKind::Patrol): cycles through these points forever.
    std::vector<Vec2> patrolPoints;
    std::size_t patrolIndex = 0;
    // Hold position: stay put and do not auto-acquire new targets (explicit attack orders still work).
    bool holdPosition = false;
    // WoW-style direct kinematic steering (WASD / AutoRun / Dual-Mouse Run) without A* lag
    Vec2 directDir{0.0f, 0.0f};
    float directSpeedMult = 1.0f;
    float directFacing = 0.0f;
    bool hasDirectFacing = false;
    int32_t directSteerTimeoutTicks = 0;
};

enum class MeleeOutcome : uint8_t {
    Hit = 0,
    Miss,
    Dodge,
    Parry,
    Glancing,
    Block,
    Crit,
    Crushing
};

struct CombatComp {
    float attackRange = 1.5f;
    float acquireRange = 7.0f;
    float projectileSpeed = 0.0f;
    int32_t cooldownTicks = 0;
    int32_t offHandCooldownTicks = 0; // dual-wield off-hand swing timer
    // Attack windup (前摇/伤害点): damage or projectile launch happens when windupTicks reaches 0.
    int32_t windupTicks = 0;
    float windupDamage = 0.0f;
    EntityHandle windupTarget = kInvalidEntity;
    std::string windupInteractableId;
    bool windupCrit = false;
    bool windupMiss = false;
    bool windupPreResolved = false;
    MeleeOutcome windupOutcome = MeleeOutcome::Hit;
    int32_t attackAnimTicks = 0;
    int32_t attackAnimTotalTicks = 0; // 本次攻击动画总时长（tick），用于把 animPhase 归一化到 [0..1]
    bool attackAnimCrit = false;      // 本次攻击动画是否为暴击变体（持续整段动画，不随 windup 清除）
    int32_t castAnimTicks = 0;
    EntityHandle currentTarget = kInvalidEntity;
    AnimState anim = AnimState::Idle;
    float animPhase = 0.0f;
    AnimState locomotion = AnimState::Idle; // independent lower-body / locomotion state
    float locomotionPhase = 0.0f;          // seconds (looping or clamped one-shot age)
    float landAgeSec = 0.0f;
    uint64_t procGlowUntilTick = 0;        // active Proc body-sheen expiry tick
    Color4 procGlowColor{1.0f, 0.85f, 0.3f, 1.0f};
};

enum class DrCategory : uint8_t {
    None = 0,
    Stun,
    Incapacitate,
    Root,
    Silence,
    Disarm,
    Count
};

inline const char* DrCategoryNameZh(DrCategory cat) noexcept {
    switch (cat) {
        case DrCategory::Stun:         return "昏迷";
        case DrCategory::Incapacitate: return "变形";
        case DrCategory::Root:         return "定身";
        case DrCategory::Silence:      return "沉默";
        case DrCategory::Disarm:       return "缴械";
        default:                       return "控制";
    }
}

inline DrCategory ClassifyBuffDrCategory(bool isStunned, bool isPolymorph, bool isRooted,
                                         bool isSilenced, bool isDisarmed) noexcept {
    if (isStunned)   return DrCategory::Stun;
    if (isPolymorph) return DrCategory::Incapacitate;
    if (isRooted)    return DrCategory::Root;
    if (isSilenced)  return DrCategory::Silence;
    if (isDisarmed)  return DrCategory::Disarm;
    return DrCategory::None;
}

struct DrTrackerEntry {
    int32_t stage = 0;      // 0=100%, 1=50%, 2=25%, >=3=Immune
    int32_t resetTicks = 0; // 18.0s (540 ticks at 30Hz) after CC ends to reset stage -> 0
};

struct ActiveBuff {
    uint64_t instanceId = 0;
    ProtoId buffId;
    EntityHandle source = kInvalidEntity;
    int32_t remainingTicks = 0;
    int32_t totalTicks = 0; // duration at application (for HUD cooldown sweep)
    float dotPerSec = 0.0f;
    float dotTickDamage = 0.0f;   // v39: full damage per DoT tick (unchanged when haste shortens interval)
    DamageSchool dotSchool = DamageSchool::Fire;
    int32_t dotTickInterval = 30; // hasted periodic DoT tick interval (30 ticks = 1.0s base at 30Hz)
    int32_t dotTickAccum = 0;
    bool isPolymorph = false;
    bool isRooted = false;
    bool breakOnDamage = false;
    bool isStunned = false;
    bool isSilenced = false;
    bool isDisarmed = false;
    bool isTaunted = false;
    EntityHandle tauntSource = kInvalidEntity;
    bool isInvulnerable = false;
    bool isStealth = false;
    bool isHarmful = true;
    int32_t dispelType = 1; // 0=none, 1=magic, 2=curse, 3=disease, 4=poison
    int32_t stacks = 1;
    int32_t maxStacks = 1;
    float shieldRemaining = 0.0f;
    float breakDamageAccum = 0.0f; // v49: PvP break-on-damage accumulated damage toward 5% maxHP threshold
    DrCategory drCategory = DrCategory::None;
};

struct BuffListComp {
    static constexpr int32_t kDrResetTicks = 540; // 18.0s WoW DR reset window at 30Hz
    std::vector<ActiveBuff> active;
    std::array<DrTrackerEntry, static_cast<std::size_t>(DrCategory::Count)> drTrackers{};

    bool hasActiveDrCategory(DrCategory cat) const noexcept {
        if (cat == DrCategory::None) return false;
        for (const auto& b : active) {
            if (b.drCategory == cat) return true;
        }
        return false;
    }
    bool isDrImmune(DrCategory cat) const noexcept {
        const std::size_t idx = static_cast<std::size_t>(cat);
        return idx > 0 && idx < drTrackers.size() && drTrackers[idx].stage >= 3;
    }

    bool hasBuff(ProtoId id) const noexcept {
        for (const auto& b : active) if (b.buffId == id) return true;
        return false;
    }
    bool isPolymorphed() const noexcept {
        for (const auto& b : active) if (b.isPolymorph) return true;
        return false;
    }
    bool isRooted() const noexcept {
        for (const auto& b : active) if (b.isRooted) return true;
        return false;
    }
    bool isStunned() const noexcept {
        for (const auto& b : active) if (b.isStunned) return true;
        return false;
    }
    bool isSilenced() const noexcept {
        for (const auto& b : active) if (b.isSilenced) return true;
        return false;
    }
    bool isDisarmed() const noexcept {
        for (const auto& b : active) if (b.isDisarmed) return true;
        return false;
    }
    bool isInvulnerable() const noexcept {
        for (const auto& b : active) if (b.isInvulnerable) return true;
        return false;
    }
    bool isStealthed() const noexcept {
        for (const auto& b : active) if (b.isStealth) return true;
        return false;
    }
    EntityHandle tauntTarget() const noexcept {
        for (const auto& b : active) if (b.isTaunted && b.tauntSource.valid()) return b.tauntSource;
        return kInvalidEntity;
    }
    float totalShield() const noexcept {
        float s = 0.0f;
        for (const auto& b : active) s += std::max(0.0f, b.shieldRemaining);
        return s;
    }
};

struct ChannelingComp {
    bool active = false;
    std::string abilityId;
    int32_t level = 1;
    Vec2 targetPos;
    // WoW-style unit target: the resolved unit is locked for the whole cast and re-validated
    // (alive / range / line of sight) before the payload fires.
    EntityHandle targetUnit = kInvalidEntity;
    int32_t remainingTicks = 0;
    int32_t totalTicks = 30;
    DamageSchool school = DamageSchool::Arcane;
    bool interruptible = true;
    int32_t pushbackCount = 0;
    static constexpr int32_t kMaxPushbacks = 2;
    static constexpr int32_t kPushbackTicks = 15; // 0.5s spell pushback at 30Hz
};

struct SummonLifetimeComp {
    int32_t remainingTicks = 600;
    EntityHandle ownerHero = kInvalidEntity;
    std::string sourceAbilityId;
};

// Shaman totem: stationary summoned pulse unit bound to its caster (one totem per element).
struct TotemComp {
    EntityHandle ownerHero = kInvalidEntity;
    int32_t ownerId = 0;
    std::string element;              // "earth" / "air" / "fire" / "water"
    float radius = 10.0f;
    std::string auraBuffId;           // e.g. "buff.class.totem_stoneskin" (empty for pure pulse totems)
    float auraBuffDuration = 2.0f;
    float pulseDamage = 0.0f;         // per-pulse single-target damage (Searing Totem)
    float pulseHeal = 0.0f;           // per-pulse lowest-ally heal (Healing Stream Totem)
    DamageSchool school = DamageSchool::Nature;
    std::string sourceAbilityId;
    int32_t remainingTicks = 0;
    int32_t pulseIntervalTicks = 45;
    int32_t ticksUntilNextPulse = 45;
};

struct UnitInstanceMetaComp {
    std::string overrideLootTable;
    float lootChanceMult = 1.0f; // Non-guaranteed drop chance multiplier for this unit instance
    float respawnSec = 0.0f;
    Vec2 spawnPos;
    float spawnFacing = 0.0f;
    float spawnPitch = 0.0f;
    float spawnRoll = 0.0f;
    int32_t startLevel = 1;
    std::vector<Vec2> patrolWaypoints;
    std::string dialogueId;
    std::string questGiverId;
    uint32_t bossPhaseMask = 0;        // data-driven phase bits from BakedUnitProto::bossPhases
    int32_t bossFightTicks = 0;        // ticks spent in combat since pull (enrage timer)
    bool bossEnrageTimerDone = false;  // enrage countdown already fired
    bool isBossSummon = false;         // summoned add, removed on wipe reset
    bool hasAegisRevive = false; // Lethal-damage survival hook (revive shield!)
    int32_t foodRemainTicks = 0;   // out-of-combat food rest (interrupted by damage/movement/combat)
    int32_t drinkRemainTicks = 0;  // out-of-combat drink rest
    Vec2 restAnchorPos{0.0f, 0.0f};
    int32_t durabilityWearAccum = 0; // accumulated damage taken toward the next durability point
    int32_t durabilityWearStep = 0;  // round-robin slot cursor so wear spreads across equipped items
    // P2-6 instance-level overrides: 0 / empty / hasTintOverride=false inherits prototype
    float visualScaleOverride = 0.0f;
    std::string skinModelKind;
    std::string teamColorHex;
    float collisionRadiusOverride = 0.0f;
    Color4 tintOverride{0.0f, 0.0f, 0.0f, 1.0f};
    bool hasTintOverride = false;
};

struct RegionTrackerComp {
    std::vector<std::string> insideRegions;
};

struct ProjectileEntity {
    uint64_t id = 0;
    std::string protoId;
    EntityHandle source;
    EntityHandle target;
    std::string targetInteractableId;
    Vec2 startPos;
    Vec2 pos;
    Vec2 lastTargetPos;
    float speed = 20.0f;
    float arcHeight = 0.0f;
    bool homing = true;
    float collisionRadius = 0.25f;
    int32_t pierceRemaining = 0;
    std::vector<uint64_t> piercedHandles;
    float totalDistance = 1.0f;
    float traveledDistance = 0.0f;
    float damage = 15.0f;
    bool isBasicAttack = false;
    bool isCrit = false;
    DamageSchool school = DamageSchool::Physical;
    float lifestealRatio = 0.0f;
    std::string impactVfx;
    std::string sfxImpact;
    Color4 color{1.0f, 0.85f, 0.25f, 1.0f};
    std::string applyBuffId;
    float buffDuration = 0.0f;
    float aoeRadius = 0.0f;
};

struct ActiveGroundZone {
    EntityHandle caster;
    int32_t casterOwner = 1;
    Vec2 pos;
    float radius = 4.0f;
    float damagePerPulse = 0.0f;
    float targetMaxHpPct = 0.0f; // Optional % of victim maxHp per pulse (e.g. Mythic+ Sanguine)
    float healPerPulse = 0.0f;
    DamageSchool school = DamageSchool::Frost;
    std::string vfxKind;
    std::string applyBuffId;
    float buffDuration = 0.0f;
    int32_t remainingPulses = 6;
    int32_t pulseIntervalTicks = 15; // 0.5s at 30Hz
    int32_t ticksUntilNextPulse = 15;
    bool followCaster = false;
    bool isHealZone = false;
    // Pure visual fields for melee whirlwind/bladestorm pulses (excluded from computeWorldHash)
    bool emitSpinSwing = false;
    float spinYaw = 0.0f;
    Color4 spinColor{0.92f, 0.96f, 1.0f, 0.96f};
    bool spinCrit = false;
};

// P2-3: telegraphed (dodgeable) ground eruption scheduled by affixes such as Volcanic.
// Drawn via CastTelegraphSnapshot while counting down; detonates once remainingTicks hits 0,
// hitting only enemies still standing inside `radius` at that moment.
struct PendingGroundAoe {
    Vec2 pos;
    float radius = 3.2f;
    float damage = 0.0f;
    float targetMaxHpPct = 0.0f; // Optional % of victim maxHp on detonation (e.g. Mythic+ Volcanic/Quaking)
    DamageSchool school = DamageSchool::Fire;
    int32_t casterOwner = 7;
    int32_t totalTicks = 60;     // wind-up length (2.0s at 30Hz fixed tick)
    int32_t remainingTicks = 60; // counts down to detonation
    std::string vfxKind = "pyroblast";
    std::string label; // display name shown on the telegraph + floating text
};

} // namespace wce
