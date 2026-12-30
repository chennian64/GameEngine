#pragma once

#include "SimCore/Components.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace wce {

// 暗黑式装备随机词缀池（只作用于掉落/宝箱的装备实例，不修改 BakedItemProto 模板）。
enum ItemAffixSlotMask : uint8_t {
    ItemAffix_Weapon  = 1u << 0,
    ItemAffix_Armor   = 1u << 1,
    ItemAffix_Shield  = 1u << 2,
    ItemAffix_Jewelry = 1u << 3,
};

struct ItemAffixDef {
    const char* key;
    const char* labelZh;
    bool percent;       // true = 数值为小数比例（0.03 = 3%），false = 整数点数
    uint8_t slotMask;   // 允许出现的部位类别
    float baseMin, baseMax;
    float perLevelMin, perLevelMax;
};

namespace item_affix_detail {
constexpr uint8_t kW = ItemAffix_Weapon;
constexpr uint8_t kA = ItemAffix_Armor | ItemAffix_Shield; // 盾牌也能出护甲类词缀
constexpr uint8_t kS = ItemAffix_Shield;
constexpr uint8_t kJ = ItemAffix_Jewelry;

inline constexpr ItemAffixDef kItemAffixPool[] = {
    {"str",           "力量",       false, kW | kA | kJ,          3.0f,    7.0f,    0.06f,    0.20f},
    {"agi",           "敏捷",       false, kW | kA | kJ,          3.0f,    7.0f,    0.06f,    0.20f},
    {"int",           "智力",       false, kW | kA | kJ,          3.0f,    7.0f,    0.06f,    0.20f},
    {"sta",           "耐力",       false, kW | kA | kS | kJ,     4.0f,    9.0f,    0.08f,    0.24f},
    {"spi",           "精神",       false, kW | kA | kJ,          3.0f,    6.0f,    0.05f,    0.16f},
    {"hp",            "生命值",     false, kA | kS | kJ,         20.0f,   45.0f,    0.60f,    2.00f},
    {"mana",          "法力值",     false, kW | kA | kJ,         20.0f,   50.0f,    0.60f,    2.40f},
    {"damage",        "攻击伤害",   false, kW | kJ,               2.0f,    5.0f,    0.04f,    0.14f},
    {"ap",            "攻击强度",   false, kW | kA | kJ,          5.0f,   12.0f,    0.10f,    0.40f},
    {"sp",            "法术强度",   false, kW | kA | kJ,          6.0f,   14.0f,    0.12f,    0.45f},
    {"armor",         "护甲",       false, kA | kS | kJ,          2.0f,    5.0f,    0.05f,    0.15f},
    {"crit",          "暴击几率",   true,  kW | kA | kJ,          0.010f,  0.020f,  0.00010f, 0.00025f},
    {"crit_dmg",      "暴击伤害",   true,  kW | kJ,               0.020f,  0.045f,  0.00015f, 0.00045f},
    {"hit",           "物理命中",   true,  kW | kJ,               0.008f,  0.015f,  0.00008f, 0.00020f},
    {"spell_hit",     "法术命中",   true,  kW | kJ,               0.008f,  0.015f,  0.00008f, 0.00020f},
    {"dodge",         "闪避几率",   true,  kA | kS | kJ,          0.005f,  0.010f,  0.00004f, 0.00010f},
    {"aspd",          "攻击速度",   true,  kW | kJ,               0.012f,  0.022f,  0.00010f, 0.00025f},
    {"haste",         "全能急速",   true,  kW | kA | kJ,          0.010f,  0.018f,  0.00008f, 0.00020f},
    {"spell_haste",   "法术急速",   true,  kW | kJ,               0.012f,  0.022f,  0.00010f, 0.00025f},
    {"melee_haste",   "近战急速",   true,  kW,                    0.012f,  0.022f,  0.00010f, 0.00025f},
    {"ranged_haste",  "远程急速",   true,  kW,                    0.012f,  0.022f,  0.00010f, 0.00025f},
    {"magic_resist",  "法术抗性",   true,  kA | kS | kJ,          0.010f,  0.020f,  0.00010f, 0.00025f},
    {"speed",         "移动速度",   true,  kA | kJ,               0.010f,  0.020f,  0.00003f, 0.00008f},
    {"block_chance",  "格挡几率",   true,  kS,                    0.012f,  0.025f,  0.00010f, 0.00025f},
    {"block_value",   "格挡值",     false, kS,                    2.0f,    5.0f,    0.06f,    0.20f},
};
} // namespace item_affix_detail

// 武器白字伤害区间 roll（Diablo 式面板浮动）：在模板 weaponMinDmg~MaxDmg 基础上乘 85%~115% 倍率（步进 1%）。
inline constexpr float kWeaponDmgRollMin = 0.85f;
inline constexpr float kWeaponDmgRollMax = 1.15f;

inline bool WeaponEligibleForDamageRoll(const BakedItemProto& ip) noexcept {
    return ip.itemKind == "equipment" && ip.weaponMaxDmg > 0.01f &&
           (ip.equipSlot == EquipSlot::MainHand ||
            (ip.equipSlot == EquipSlot::OffHand && ip.handedness == WeaponHandedness::OneHand));
}

inline float RollWeaponDamageScale(const BakedItemProto& ip, DeterministicRng& rng) noexcept {
    if (!WeaponEligibleForDamageRoll(ip)) return 1.0f;
    return static_cast<float>(rng.nextInt(85, 115)) * 0.01f; // nextInt 为双闭区间
}

inline float WeaponDamageRollQuality(float scale) noexcept {
    return std::clamp((scale - kWeaponDmgRollMin) / (kWeaponDmgRollMax - kWeaponDmgRollMin), 0.0f, 1.0f);
}

inline void ScaledWeaponBaseDmg(float baseMin, float baseMax, float scale,
                                float& outMin, float& outMax) noexcept {
    outMin = baseMin;
    outMax = baseMax;
    if (baseMax <= 0.01f) return;
    const float s = std::clamp(scale > 0.0f ? scale : 1.0f, 0.5f, 2.0f);
    outMin = std::max(1.0f, std::round(baseMin * s));
    outMax = std::max(outMin + 1.0f, std::round(baseMax * s));
}

template <typename TView>
void ApplyWeaponScaleToView(TView& v, float scale) {
    float mn = 0.0f, mx = 0.0f;
    ScaledWeaponBaseDmg(v.weaponMinDmg, v.weaponMaxDmg, scale, mn, mx);
    v.weaponMinDmg = mn;
    v.weaponMaxDmg = mx;
    v.weaponDmgScale = scale > 0.0f ? std::clamp(scale, 0.5f, 2.0f) : 1.0f;
}

inline uint8_t ItemAffixSlotMaskFor(const BakedItemProto& ip) noexcept {
    if (ip.equipSlot == EquipSlot::MainHand) return ItemAffix_Weapon;
    if (ip.equipSlot == EquipSlot::OffHand) {
        return (ip.handedness == WeaponHandedness::OneHand) ? ItemAffix_Weapon
                                                          : (ItemAffix_Armor | ItemAffix_Shield);
    }
    switch (ip.equipSlot) {
        case EquipSlot::Head:
        case EquipSlot::Chest:
        case EquipSlot::Legs:
        case EquipSlot::Feet:
        case EquipSlot::Hands:
        case EquipSlot::Shoulder:
            return ItemAffix_Armor;
        case EquipSlot::Neck:
        case EquipSlot::Ring1:
        case EquipSlot::Ring2:
        case EquipSlot::Accessory:
            return ItemAffix_Jewelry;
        default:
            return 0;
    }
}

// 套装与非套装装备、武器/防具/首饰都参与随机：套装的固定底子与套装效果不动，额外叠少量随机词缀。
inline bool ItemEligibleForRandomAffixes(const BakedItemProto& ip) noexcept {
    return ip.itemKind == "equipment" && ip.equipSlot != EquipSlot::None && ItemAffixSlotMaskFor(ip) != 0;
}

inline const ItemAffixDef* FindItemAffixDef(std::string_view key) noexcept {
    for (const auto& d : item_affix_detail::kItemAffixPool) {
        if (key == d.key) return &d;
    }
    return nullptr;
}

inline void AffixCountRangeForItem(const BakedItemProto& ip, int32_t& minCount, int32_t& maxCount) noexcept {
    // 套装已有固定模板属性和套装效果，随机部分给得更克制；非套装散件给完整随机词缀条数。
    if (!ip.setIdStr.empty()) {
        switch (ip.rarity) {
            case ItemRarity::Common:    minCount = 1; maxCount = 1; break;
            case ItemRarity::Uncommon:  minCount = 1; maxCount = 2; break;
            case ItemRarity::Rare:      minCount = 1; maxCount = 2; break;
            case ItemRarity::Epic:      minCount = 2; maxCount = 3; break;
            case ItemRarity::Legendary: minCount = 2; maxCount = 4; break;
            case ItemRarity::Mythic:    minCount = 3; maxCount = 4; break;
            default:                    minCount = 1; maxCount = 1; break;
        }
        return;
    }
    switch (ip.rarity) {
        case ItemRarity::Common:    minCount = 1; maxCount = 2; break;
        case ItemRarity::Uncommon:  minCount = 2; maxCount = 3; break;
        case ItemRarity::Rare:      minCount = 3; maxCount = 4; break;
        case ItemRarity::Epic:      minCount = 4; maxCount = 5; break;
        case ItemRarity::Legendary: minCount = 5; maxCount = 6; break;
        case ItemRarity::Mythic:    minCount = 5; maxCount = 6; break;
        default:                    minCount = 1; maxCount = 2; break;
    }
}

// forcedCount < 0 时按品质区间随机条数；同一件装备不会重复出现同一种词缀。
inline std::vector<RolledAffix> RollRandomItemAffixes(const BakedItemProto& ip, DeterministicRng& rng,
                                                      int32_t forcedCount = -1) {
    std::vector<RolledAffix> out;
    if (!ItemEligibleForRandomAffixes(ip)) return out;

    const uint8_t mask = ItemAffixSlotMaskFor(ip);
    std::vector<const ItemAffixDef*> pool;
    const bool isRanged = IsRangedWeaponType(ip.weaponType);
    for (const auto& d : item_affix_detail::kItemAffixPool) {
        if ((d.slotMask & mask) == 0) continue;
        if (std::string_view(d.key) == "melee_haste" && isRanged) continue;
        if (std::string_view(d.key) == "ranged_haste" && !isRanged) continue;
        pool.push_back(&d);
    }
    if (pool.empty()) return out;

    int32_t minC = 1, maxC = 1;
    AffixCountRangeForItem(ip, minC, maxC);
    // 注意：DeterministicRng::nextInt(lo, hi) 是双闭区间 [lo, hi]。
    int32_t count = (forcedCount >= 0) ? forcedCount : rng.nextInt(minC, maxC);
    count = std::clamp(count, 1, static_cast<int32_t>(pool.size()));

    const float ilvl = static_cast<float>(std::max(1, ip.itemLevel));
    for (int32_t i = 0; i < count && !pool.empty(); ++i) {
        const std::size_t pick = static_cast<std::size_t>(rng.nextInt(0, static_cast<int32_t>(pool.size()) - 1));
        const ItemAffixDef* def = pool[pick];
        pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(pick));

        RolledAffix r;
        r.stat = def->key;
        if (def->percent) {
            // 以 0.1%（0.001）为最小步进 roll，保证显示干净且能精确判断完美度
            const int32_t loT = std::max(1, static_cast<int32_t>(std::lround((def->baseMin + def->perLevelMin * ilvl) * 1000.0f)));
            const int32_t hiT = std::max(loT, static_cast<int32_t>(std::lround((def->baseMax + def->perLevelMax * ilvl) * 1000.0f)));
            const int32_t vT = rng.nextInt(loT, hiT);
            r.value = static_cast<float>(vT) * 0.001f;
            r.minValue = static_cast<float>(loT) * 0.001f;
            r.maxValue = static_cast<float>(hiT) * 0.001f;
        } else {
            const int32_t lo = std::max(1, static_cast<int32_t>(std::lround(def->baseMin + def->perLevelMin * ilvl)));
            const int32_t hi = std::max(lo, static_cast<int32_t>(std::lround(def->baseMax + def->perLevelMax * ilvl)));
            r.value = static_cast<float>(rng.nextInt(lo, hi));
            r.minValue = static_cast<float>(lo);
            r.maxValue = static_cast<float>(hi);
        }
        out.push_back(std::move(r));
    }
    return out;
}

inline float RolledAffixQuality(const RolledAffix& a) noexcept {
    if (a.maxValue <= a.minValue) return 1.0f;
    return std::clamp((a.value - a.minValue) / (a.maxValue - a.minValue), 0.0f, 1.0f);
}

// 所有随机词缀的平均完美度（0..1），用于 tooltip 展示“看 RP”程度。
inline float ItemAffixesQuality(const std::vector<RolledAffix>& affixes) noexcept {
    if (affixes.empty()) return 0.0f;
    float sum = 0.0f;
    for (const auto& a : affixes) sum += RolledAffixQuality(a);
    return sum / static_cast<float>(affixes.size());
}

inline std::string FormatRolledAffixValue(const RolledAffix& a) {
    const auto* def = FindItemAffixDef(a.stat);
    const char* label = def ? def->labelZh : a.stat.c_str();
    if (def && def->percent) return std::format("+{:.1f}% {}", a.value * 100.0f, label);
    return std::format("+{:.0f} {}", a.value, label);
}

inline std::string FormatRolledAffixRange(const RolledAffix& a) {
    const auto* def = FindItemAffixDef(a.stat);
    if (def && def->percent) {
        return std::format("{:.1f}%~{:.1f}%", a.minValue * 100.0f, a.maxValue * 100.0f);
    }
    return std::format("{:.0f}~{:.0f}", a.minValue, a.maxValue);
}

// 把实例词缀叠加到 UI 视图字段（视图在叠加前先填模板值，因此视图字段即最终面板总值）。
template <typename TView>
void ApplyItemAffixesToView(TView& v, const std::vector<RolledAffix>& affixes) {
    for (const auto& a : affixes) {
        const float x = a.value;
        if (a.stat == "str") v.bonusStr += x;
        else if (a.stat == "agi") v.bonusAgi += x;
        else if (a.stat == "int") v.bonusInt += x;
        else if (a.stat == "sta") v.bonusSta += x;
        else if (a.stat == "spi") v.bonusSpi += x;
        else if (a.stat == "hp") v.bonusHp += x;
        else if (a.stat == "mana") v.bonusMana += x;
        else if (a.stat == "damage") v.bonusDamage += x;
        else if (a.stat == "ap") v.bonusAttackPower += x;
        else if (a.stat == "sp") v.bonusSpellDamage += x;
        else if (a.stat == "armor") v.bonusArmor += x;
        else if (a.stat == "crit") v.bonusCrit += x;
        else if (a.stat == "crit_dmg") v.bonusCritDamage += x;
        else if (a.stat == "hit") v.bonusHit += x;
        else if (a.stat == "spell_hit") v.bonusSpellHit += x;
        else if (a.stat == "dodge") v.bonusDodge += x;
        else if (a.stat == "aspd") v.bonusAspdPct += x;
        else if (a.stat == "haste") v.bonusHaste += x;
        else if (a.stat == "spell_haste") v.bonusSpellHaste += x;
        else if (a.stat == "melee_haste") v.bonusMeleeHaste += x;
        else if (a.stat == "ranged_haste") v.bonusRangedHaste += x;
        else if (a.stat == "magic_resist") v.bonusMagicResist += x;
        else if (a.stat == "resilience") v.bonusResilience += x;
        else if (a.stat == "speed") v.bonusSpeedPct += x;
        else if (a.stat == "block_chance") v.blockChance += x;
        else if (a.stat == "block_value") v.blockValue += x;
    }
}

// AI 换装/留装评分用的词缀价值（粗略对齐 AutoItemScoreForClass 的主属性权重）。
inline float ScoreItemAffixesForAi(const std::vector<RolledAffix>& affixes) noexcept {
    float s = 0.0f;
    for (const auto& a : affixes) {
        const float v = a.value;
        if (a.stat == "str" || a.stat == "agi" || a.stat == "int") s += v * 2.0f;
        else if (a.stat == "sta") s += v * 1.6f;
        else if (a.stat == "spi") s += v * 1.0f;
        else if (a.stat == "hp") s += v * 0.35f;
        else if (a.stat == "mana") s += v * 0.08f;
        else if (a.stat == "damage") s += v * 5.0f;
        else if (a.stat == "ap") s += v * 0.6f;
        else if (a.stat == "sp") s += v * 0.8f;
        else if (a.stat == "armor") s += v * 1.2f;
        else if (a.stat == "crit") s += v * 650.0f;
        else if (a.stat == "crit_dmg") s += v * 130.0f;
        else if (a.stat == "hit" || a.stat == "spell_hit") s += v * 500.0f;
        else if (a.stat == "dodge" || a.stat == "block_chance") s += v * 450.0f;
        else if (a.stat == "block_value") s += v * 1.5f;
        else if (a.stat == "magic_resist") s += v * 250.0f;
        else if (a.stat == "speed") s += v * 150.0f;
        else if (a.stat == "haste" || a.stat == "aspd" || a.stat == "melee_haste" ||
                 a.stat == "ranged_haste" || a.stat == "spell_haste") s += v * 550.0f;
    }
    return s;
}

} // namespace wce
