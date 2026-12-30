#pragma once

#include "CoreBase/Math.hpp"
#include "CoreBase/StringId.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace wce {

enum class FieldType : uint8_t {
    Int = 0,
    Float,
    Bool,
    String
};

using FieldValue = std::variant<int64_t, double, bool, std::string, std::vector<double>>;

struct SchemaField {
    std::string key;
    FieldType type = FieldType::Float;
    std::string category = "General";
    std::string refType; // "", "string_key", "ability", "buff", "model"
    bool isLeveled = false;
    std::optional<double> minVal;
    std::optional<double> maxVal;
    FieldValue defaultValue = 0.0;
};

struct ObjectRecord {
    std::string id;
    std::string kind;    // "unit", "ability", "buff"
    std::string baseId;  // Empty if root prototype
    bool readOnly = false;
    std::unordered_map<std::string, FieldValue> deltas;
};

struct ReferenceHit {
    std::string sourceObjectId;
    std::string fieldKey;
};

// Localization StringTable isolated from immutable ProtoId / StringId keys
class StringTable {
public:
    void setLocale(std::string locale) { activeLocale_ = std::move(locale); }
    const std::string& activeLocale() const noexcept { return activeLocale_; }

    void set(const std::string& locale, const std::string& key, std::string text) {
        tables_[locale][key] = std::move(text);
    }

    std::string lookup(const std::string& key, const std::string& localeOverride = "") const {
        const std::string& loc = localeOverride.empty() ? activeLocale_ : localeOverride;
        if (auto lit = tables_.find(loc); lit != tables_.end()) {
            if (auto it = lit->second.find(key); it != lit->second.end()) return it->second;
        }
        if (auto en = tables_.find("en-US"); en != tables_.end()) {
            if (auto it = en->second.find(key); it != en->second.end()) return it->second;
        }
        return key;
    }

    std::vector<std::string> locales() const {
        std::vector<std::string> out;
        for (const auto& [k, _] : tables_) out.push_back(k);
        std::sort(out.begin(), out.end());
        return out;
    }

    const std::unordered_map<std::string, std::unordered_map<std::string, std::string>>& raw() const noexcept {
        return tables_;
    }

    void clear() { tables_.clear(); }

private:
    std::string activeLocale_ = "zh-CN";
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> tables_;
};

// Dynamic Attribute Modifier Stack:
// FinalValue = Override ? *Override : (BaseValue + SumFlat) * (1 + SumPercent) + BonusFlat
// Zero floating-point drift when adding/removing Buffs because it recomputes from active modifiers!
enum class ModifierOp : uint8_t {
    Flat = 0,       // Added to BaseValue before percentage scaling
    Percent,        // Summed as (1 + sumPct)
    BonusFlat,      // Added after percentage scaling
    Override        // Forces exact value (highest priority wins)
};

struct StatModifier {
    uint64_t sourceId = 0; // Buff/Item instance ID
    ModifierOp op = ModifierOp::Flat;
    double value = 0.0;
    int32_t priority = 0;
};

class ModifierStack {
public:
    explicit ModifierStack(double base = 0.0) noexcept : base_(base), cached_(base), dirty_(false) {}

    void setBase(double base) noexcept {
        if (base_ != base) {
            base_ = base;
            dirty_ = true;
        }
    }
    double base() const noexcept { return base_; }

    void addModifier(const StatModifier& mod) {
        mods_.push_back(mod);
        dirty_ = true;
    }

    void removeBySource(uint64_t sourceId) {
        auto oldSize = mods_.size();
        mods_.erase(std::remove_if(mods_.begin(), mods_.end(),
                                   [sourceId](const StatModifier& m) { return m.sourceId == sourceId; }),
                    mods_.end());
        if (mods_.size() != oldSize) dirty_ = true;
    }

    void clearModifiers() {
        if (!mods_.empty()) {
            mods_.clear();
            dirty_ = true;
        }
    }

    double value() const noexcept {
        if (dirty_) recompute();
        return cached_;
    }

    std::size_t modifierCount() const noexcept { return mods_.size(); }

private:
    void recompute() const noexcept {
        double sumFlat = 0.0;
        double sumPct = 0.0;
        double bonusFlat = 0.0;
        bool hasOverride = false;
        int32_t overridePrio = INT32_MIN;
        double overrideVal = 0.0;

        for (const auto& m : mods_) {
            switch (m.op) {
                case ModifierOp::Flat: sumFlat += m.value; break;
                case ModifierOp::Percent: sumPct += m.value; break;
                case ModifierOp::BonusFlat: bonusFlat += m.value; break;
                case ModifierOp::Override:
                    if (!hasOverride || m.priority >= overridePrio) {
                        hasOverride = true;
                        overridePrio = m.priority;
                        overrideVal = m.value;
                    }
                    break;
            }
        }
        cached_ = hasOverride ? overrideVal : (base_ + sumFlat) * (1.0 + sumPct) + bonusFlat;
        dirty_ = false;
    }

    double base_ = 0.0;
    std::vector<StatModifier> mods_;
    mutable double cached_ = 0.0;
    mutable bool dirty_ = true;
};

enum class EquipSlot : uint8_t {
    MainHand = 0, // 主手
    OffHand,      // 副手 / 盾牌
    Head,         // 头部
    Chest,        // 胸甲
    Legs,         // 腿甲
    Feet,         // 脚部
    Hands,        // 手部
    Accessory,    // 饰品
    Neck,         // 颈部（项链/护符）
    Ring1,        // 指环 1
    Ring2,        // 指环 2
    Shoulder,     // 肩部（肩甲/披饰）
    Count,
    None = 255
};

// 低等级装备不提供符文孔（T1=12、25 级武器等），避免前期用符文把属性/急速/触发堆爆。
inline constexpr int32_t kMinRuneSocketItemLevel = 30;
inline int32_t EffectiveRuneSocketCap(int32_t itemLevel, int32_t baseSockets, int32_t extraSockets) noexcept {
    if (itemLevel < kMinRuneSocketItemLevel) return 0;
    return std::clamp(baseSockets + extraSockets, 0, 3);
}

enum class WeaponHandedness : uint8_t {
    None = 0,
    OneHand,       // 单手武器
    TwoHand,       // 双手武器（占用副手槽！）
    OffHandShield  // 副手盾牌
};

enum class WeaponType : uint8_t {
    None = 0,
    Unarmed,   // 徒手
    Sword1H,   // 单手剑
    Sword2H,   // 双手剑
    Axe1H,     // 单手斧
    Axe2H,     // 双手斧
    Mace1H,    // 单手锤
    Mace2H,    // 双手锤
    Dagger,    // 匕首
    Staff,     // 法杖
    Polearm,   // 长柄武器
    Fist,      // 拳套
    Bow,       // 弓
    Crossbow,  // 弩
    Gun,       // 枪械
    Wand,      // 魔杖
    Count
};

inline const char* WeaponTypeNameZh(WeaponType wt) noexcept {
    switch (wt) {
        case WeaponType::Unarmed:  return "徒手";
        case WeaponType::Sword1H:  return "单手剑";
        case WeaponType::Sword2H:  return "双手剑";
        case WeaponType::Axe1H:    return "单手斧";
        case WeaponType::Axe2H:    return "双手斧";
        case WeaponType::Mace1H:   return "单手锤";
        case WeaponType::Mace2H:   return "双手锤";
        case WeaponType::Dagger:   return "匕首";
        case WeaponType::Staff:    return "法杖";
        case WeaponType::Polearm:  return "长柄武器";
        case WeaponType::Fist:     return "拳套";
        case WeaponType::Bow:      return "弓";
        case WeaponType::Crossbow: return "弩";
        case WeaponType::Gun:      return "枪械";
        case WeaponType::Wand:     return "魔杖";
        default:                   return "无";
    }
}

inline const char* WeaponTypeKey(WeaponType wt) noexcept {
    switch (wt) {
        case WeaponType::Unarmed:  return "unarmed";
        case WeaponType::Sword1H:  return "sword_1h";
        case WeaponType::Sword2H:  return "sword_2h";
        case WeaponType::Axe1H:    return "axe_1h";
        case WeaponType::Axe2H:    return "axe_2h";
        case WeaponType::Mace1H:   return "mace_1h";
        case WeaponType::Mace2H:   return "mace_2h";
        case WeaponType::Dagger:   return "dagger";
        case WeaponType::Staff:    return "staff";
        case WeaponType::Polearm:  return "polearm";
        case WeaponType::Fist:     return "fist";
        case WeaponType::Bow:      return "bow";
        case WeaponType::Crossbow: return "crossbow";
        case WeaponType::Gun:      return "gun";
        case WeaponType::Wand:     return "wand";
        default:                   return "none";
    }
}

inline WeaponType ParseWeaponType(std::string_view s) noexcept {
    if (s == "unarmed")  return WeaponType::Unarmed;
    if (s == "sword_1h" || s == "sword") return WeaponType::Sword1H;
    if (s == "sword_2h" || s == "greatsword") return WeaponType::Sword2H;
    if (s == "axe_1h" || s == "axe") return WeaponType::Axe1H;
    if (s == "axe_2h" || s == "greataxe") return WeaponType::Axe2H;
    if (s == "mace_1h" || s == "mace" || s == "scepter") return WeaponType::Mace1H;
    if (s == "mace_2h" || s == "hammer_2h") return WeaponType::Mace2H;
    if (s == "dagger")   return WeaponType::Dagger;
    if (s == "staff")    return WeaponType::Staff;
    if (s == "polearm" || s == "spear" || s == "halberd") return WeaponType::Polearm;
    if (s == "fist" || s == "claw") return WeaponType::Fist;
    if (s == "bow")      return WeaponType::Bow;
    if (s == "crossbow") return WeaponType::Crossbow;
    if (s == "gun")      return WeaponType::Gun;
    if (s == "wand")     return WeaponType::Wand;
    return WeaponType::None;
}

inline bool IsRangedWeaponType(WeaponType wt) noexcept {
    return wt == WeaponType::Bow || wt == WeaponType::Crossbow || wt == WeaponType::Gun || wt == WeaponType::Wand;
}

inline WeaponType InferWeaponTypeFromItem(std::string_view idStr, std::string_view nameKey,
                                          WeaponHandedness hand, float rangeBonus) noexcept {
    if (hand == WeaponHandedness::None || hand == WeaponHandedness::OffHandShield) return WeaponType::None;
    const auto has = [&](std::string_view needle) {
        return idStr.find(needle) != std::string_view::npos || nameKey.find(needle) != std::string_view::npos;
    };
    const bool twoH = (hand == WeaponHandedness::TwoHand);
    if (has("crossbow")) return WeaponType::Crossbow;
    if (has("gun") || has("rifle") || has("blunderbuss")) return WeaponType::Gun;
    if (has("bow") || has("rhokdelar") || has("windrunner") || has("quiver")) return WeaponType::Bow;
    if (has("wand")) return WeaponType::Wand;
    if (has("staff") || has("atiesh") || has("benediction")) return WeaponType::Staff;
    if (has("dagger") || has("fang") || has("perdition") || has("shiv") || has("dirk")) return WeaponType::Dagger;
    if (has("fist") || has("claw") || has("knuckle")) return WeaponType::Fist;
    if (has("polearm") || has("halberd") || has("spear") || has("glaive_pole") || has("lance")) return WeaponType::Polearm;
    if (has("greataxe") || has("gorehowl") || has("arcanite_reaper")) return WeaponType::Axe2H;
    if (has("axe")) return twoH ? WeaponType::Axe2H : WeaponType::Axe1H;
    if (has("greatsword") || has("ashbringer") || has("frostmourne") || has("claymore")) return WeaponType::Sword2H;
    if (has("mace") || has("hammer") || has("doomhammer") || has("scepter") || has("sulfuras") || has("maul")) {
        return twoH ? WeaponType::Mace2H : WeaponType::Mace1H;
    }
    if (has("sword") || has("blade") || has("warglaive") || has("thunderfury") || has("sabre") || has("scimitar")) {
        return twoH ? WeaponType::Sword2H : WeaponType::Sword1H;
    }
    if (rangeBonus >= 3.0f) return WeaponType::Bow;
    return twoH ? WeaponType::Sword2H : WeaponType::Sword1H;
}

enum class ArmorClass : uint8_t {
    None = 0,
    Cloth,   // 布甲（法师/牧师/术士）
    Leather, // 皮甲（盗贼/德鲁伊）
    Mail,    // 锁甲（萨满）
    Plate    // 板甲（战士/圣骑士）
};

enum class HeroClass : uint8_t {
    None = 0,
    Mage,     // 法师
    Priest,   // 牧师
    Warrior,  // 战士
    Rogue,    // 盗贼
    Warlock,  // 术士
    Paladin,  // 圣骑士
    Druid,    // 德鲁伊
    Shaman,   // 萨满
    Hunter    // 猎人
};

enum class ResourceType : uint8_t {
    Mana = 0, // 法力（法师/牧师/术士/圣骑士/德鲁伊/萨满）
    Rage,     // 怒气（战士：0..100，攻击/受击获取，脱战衰减）
    Energy,   // 能量（盗贼：0..100，高速回复 + 连击点 0..5）
    Focus     // 集中值（猎人：0..100，稳定回复 + 射击回复）
};

inline const char* ResourceTypeNameZh(ResourceType rt) noexcept {
    switch (rt) {
        case ResourceType::Mana:   return "法力";
        case ResourceType::Rage:   return "怒气";
        case ResourceType::Energy: return "能量";
        case ResourceType::Focus:  return "集中值";
    }
    return "法力";
}

inline const char* ResourceTypeKey(ResourceType rt) noexcept {
    switch (rt) {
        case ResourceType::Mana:   return "mana";
        case ResourceType::Rage:   return "rage";
        case ResourceType::Energy: return "energy";
        case ResourceType::Focus:  return "focus";
    }
    return "mana";
}

inline Color4 ResourceTypeColor(ResourceType rt) noexcept {
    switch (rt) {
        case ResourceType::Mana:   return {0.22f, 0.56f, 0.98f, 1.0f}; // 蓝
        case ResourceType::Rage:   return {0.88f, 0.18f, 0.18f, 1.0f}; // 猩红
        case ResourceType::Energy: return {0.96f, 0.80f, 0.14f, 1.0f}; // 金黄
        case ResourceType::Focus:  return {0.98f, 0.52f, 0.14f, 1.0f}; // 橙黄
    }
    return {0.22f, 0.56f, 0.98f, 1.0f};
}

inline ResourceType HeroClassDefaultResource(HeroClass hc) noexcept {
    switch (hc) {
        case HeroClass::Warrior: return ResourceType::Rage;
        case HeroClass::Rogue:   return ResourceType::Energy;
        case HeroClass::Hunter:  return ResourceType::Focus;
        default:                 return ResourceType::Mana;
    }
}

inline const char* ArmorClassNameZh(ArmorClass ac) noexcept {
    switch (ac) {
        case ArmorClass::Cloth:   return "布甲";
        case ArmorClass::Leather: return "皮甲";
        case ArmorClass::Mail:    return "锁甲";
        case ArmorClass::Plate:   return "板甲";
        default: return "通用";
    }
}

inline const char* HeroClassNameZh(HeroClass hc) noexcept {
    switch (hc) {
        case HeroClass::Mage:    return "法师";
        case HeroClass::Priest:  return "牧师";
        case HeroClass::Warrior: return "战士";
        case HeroClass::Rogue:   return "盗贼";
        case HeroClass::Warlock: return "术士";
        case HeroClass::Paladin: return "圣骑士";
        case HeroClass::Druid:   return "德鲁伊";
        case HeroClass::Shaman:  return "萨满";
        case HeroClass::Hunter:  return "猎人";
        default: return "通用";
    }
}

inline const char* HeroClassKey(HeroClass hc) noexcept {
    switch (hc) {
        case HeroClass::Mage:    return "mage";
        case HeroClass::Priest:  return "priest";
        case HeroClass::Warrior: return "warrior";
        case HeroClass::Rogue:   return "rogue";
        case HeroClass::Warlock: return "warlock";
        case HeroClass::Paladin: return "paladin";
        case HeroClass::Druid:   return "druid";
        case HeroClass::Shaman:  return "shaman";
        case HeroClass::Hunter:  return "hunter";
        default: return "";
    }
}

inline HeroClass HeroClassFromKey(std::string_view key) noexcept {
    if (key == "mage")    return HeroClass::Mage;
    if (key == "priest")  return HeroClass::Priest;
    if (key == "warrior") return HeroClass::Warrior;
    if (key == "rogue")   return HeroClass::Rogue;
    if (key == "warlock") return HeroClass::Warlock;
    if (key == "paladin") return HeroClass::Paladin;
    if (key == "druid")   return HeroClass::Druid;
    if (key == "shaman")  return HeroClass::Shaman;
    if (key == "hunter")  return HeroClass::Hunter;
    return HeroClass::None;
}

inline ArmorClass HeroClassMaxArmor(HeroClass hc) noexcept {
    switch (hc) {
        case HeroClass::Mage:
        case HeroClass::Priest:
        case HeroClass::Warlock: return ArmorClass::Cloth;
        case HeroClass::Rogue:
        case HeroClass::Druid:   return ArmorClass::Leather;
        case HeroClass::Shaman:
        case HeroClass::Hunter:  return ArmorClass::Mail;
        case HeroClass::Warrior:
        case HeroClass::Paladin: return ArmorClass::Plate;
        default: return ArmorClass::Plate;
    }
}

inline bool CanClassWearArmor(HeroClass hc, ArmorClass itemArmor) noexcept {
    if (itemArmor == ArmorClass::None || hc == HeroClass::None) return true;
    return itemArmor == HeroClassMaxArmor(hc); // strict: a class only wears its own armor type
}

inline std::vector<WeaponType> HeroClassDefaultWeaponTypes(HeroClass hc) {
    switch (hc) {
        case HeroClass::Warrior:
            return {WeaponType::Unarmed, WeaponType::Sword1H, WeaponType::Sword2H, WeaponType::Axe1H, WeaponType::Axe2H,
                    WeaponType::Mace1H, WeaponType::Mace2H, WeaponType::Dagger, WeaponType::Polearm, WeaponType::Fist,
                    WeaponType::Bow, WeaponType::Crossbow, WeaponType::Gun};
        case HeroClass::Paladin:
            return {WeaponType::Unarmed, WeaponType::Sword1H, WeaponType::Sword2H, WeaponType::Axe1H, WeaponType::Axe2H,
                    WeaponType::Mace1H, WeaponType::Mace2H, WeaponType::Polearm};
        case HeroClass::Rogue:
            return {WeaponType::Unarmed, WeaponType::Dagger, WeaponType::Sword1H, WeaponType::Mace1H, WeaponType::Fist,
                    WeaponType::Bow, WeaponType::Crossbow, WeaponType::Gun};
        case HeroClass::Hunter:
            return {WeaponType::Unarmed, WeaponType::Bow, WeaponType::Crossbow, WeaponType::Gun,
                    WeaponType::Axe1H, WeaponType::Axe2H, WeaponType::Sword1H, WeaponType::Sword2H,
                    WeaponType::Dagger, WeaponType::Polearm, WeaponType::Staff, WeaponType::Fist};
        case HeroClass::Mage:
            return {WeaponType::Unarmed, WeaponType::Staff, WeaponType::Sword1H, WeaponType::Dagger, WeaponType::Mace1H, WeaponType::Wand};
        case HeroClass::Priest:
            return {WeaponType::Unarmed, WeaponType::Staff, WeaponType::Mace1H, WeaponType::Dagger, WeaponType::Wand};
        case HeroClass::Warlock:
            return {WeaponType::Unarmed, WeaponType::Staff, WeaponType::Sword1H, WeaponType::Dagger, WeaponType::Mace1H, WeaponType::Wand};
        case HeroClass::Druid:
            return {WeaponType::Unarmed, WeaponType::Staff, WeaponType::Mace1H, WeaponType::Mace2H, WeaponType::Dagger, WeaponType::Fist, WeaponType::Polearm};
        case HeroClass::Shaman:
            return {WeaponType::Unarmed, WeaponType::Mace1H, WeaponType::Mace2H, WeaponType::Axe1H, WeaponType::Axe2H,
                    WeaponType::Staff, WeaponType::Dagger, WeaponType::Fist};
        default:
            return {WeaponType::Unarmed, WeaponType::Sword1H, WeaponType::Sword2H, WeaponType::Axe1H, WeaponType::Axe2H,
                    WeaponType::Mace1H, WeaponType::Mace2H, WeaponType::Dagger, WeaponType::Staff, WeaponType::Polearm,
                    WeaponType::Fist, WeaponType::Bow, WeaponType::Crossbow, WeaponType::Gun, WeaponType::Wand};
    }
}

inline constexpr uint32_t WeaponTypeBit(WeaponType wt) noexcept {
    return (static_cast<uint32_t>(wt) < 32u) ? (1u << static_cast<uint32_t>(wt)) : 0u;
}

inline constexpr uint32_t HeroClassWeaponMask(HeroClass hc) noexcept {
    constexpr uint32_t kAll =
        WeaponTypeBit(WeaponType::Unarmed) | WeaponTypeBit(WeaponType::Sword1H) | WeaponTypeBit(WeaponType::Sword2H) |
        WeaponTypeBit(WeaponType::Axe1H) | WeaponTypeBit(WeaponType::Axe2H) | WeaponTypeBit(WeaponType::Mace1H) |
        WeaponTypeBit(WeaponType::Mace2H) | WeaponTypeBit(WeaponType::Dagger) | WeaponTypeBit(WeaponType::Staff) |
        WeaponTypeBit(WeaponType::Polearm) | WeaponTypeBit(WeaponType::Fist) | WeaponTypeBit(WeaponType::Bow) |
        WeaponTypeBit(WeaponType::Crossbow) | WeaponTypeBit(WeaponType::Gun) | WeaponTypeBit(WeaponType::Wand);
    switch (hc) {
        case HeroClass::Warrior:
            return WeaponTypeBit(WeaponType::Unarmed) | WeaponTypeBit(WeaponType::Sword1H) | WeaponTypeBit(WeaponType::Sword2H) |
                   WeaponTypeBit(WeaponType::Axe1H) | WeaponTypeBit(WeaponType::Axe2H) | WeaponTypeBit(WeaponType::Mace1H) |
                   WeaponTypeBit(WeaponType::Mace2H) | WeaponTypeBit(WeaponType::Dagger) | WeaponTypeBit(WeaponType::Polearm) |
                   WeaponTypeBit(WeaponType::Fist) | WeaponTypeBit(WeaponType::Bow) | WeaponTypeBit(WeaponType::Crossbow) |
                   WeaponTypeBit(WeaponType::Gun);
        case HeroClass::Paladin:
            return WeaponTypeBit(WeaponType::Unarmed) | WeaponTypeBit(WeaponType::Sword1H) | WeaponTypeBit(WeaponType::Sword2H) |
                   WeaponTypeBit(WeaponType::Axe1H) | WeaponTypeBit(WeaponType::Axe2H) | WeaponTypeBit(WeaponType::Mace1H) |
                   WeaponTypeBit(WeaponType::Mace2H) | WeaponTypeBit(WeaponType::Polearm);
        case HeroClass::Rogue:
            return WeaponTypeBit(WeaponType::Unarmed) | WeaponTypeBit(WeaponType::Dagger) | WeaponTypeBit(WeaponType::Sword1H) |
                   WeaponTypeBit(WeaponType::Mace1H) | WeaponTypeBit(WeaponType::Fist) | WeaponTypeBit(WeaponType::Bow) |
                   WeaponTypeBit(WeaponType::Crossbow) | WeaponTypeBit(WeaponType::Gun);
        case HeroClass::Hunter:
            return WeaponTypeBit(WeaponType::Unarmed) | WeaponTypeBit(WeaponType::Bow) | WeaponTypeBit(WeaponType::Crossbow) |
                   WeaponTypeBit(WeaponType::Gun) | WeaponTypeBit(WeaponType::Axe1H) | WeaponTypeBit(WeaponType::Axe2H) |
                   WeaponTypeBit(WeaponType::Sword1H) | WeaponTypeBit(WeaponType::Sword2H) | WeaponTypeBit(WeaponType::Dagger) |
                   WeaponTypeBit(WeaponType::Polearm) | WeaponTypeBit(WeaponType::Staff) | WeaponTypeBit(WeaponType::Fist);
        case HeroClass::Mage:
            return WeaponTypeBit(WeaponType::Unarmed) | WeaponTypeBit(WeaponType::Staff) | WeaponTypeBit(WeaponType::Sword1H) |
                   WeaponTypeBit(WeaponType::Dagger) | WeaponTypeBit(WeaponType::Mace1H) | WeaponTypeBit(WeaponType::Wand);
        case HeroClass::Priest:
            return WeaponTypeBit(WeaponType::Unarmed) | WeaponTypeBit(WeaponType::Staff) | WeaponTypeBit(WeaponType::Mace1H) |
                   WeaponTypeBit(WeaponType::Dagger) | WeaponTypeBit(WeaponType::Wand);
        case HeroClass::Warlock:
            return WeaponTypeBit(WeaponType::Unarmed) | WeaponTypeBit(WeaponType::Staff) | WeaponTypeBit(WeaponType::Sword1H) |
                   WeaponTypeBit(WeaponType::Dagger) | WeaponTypeBit(WeaponType::Mace1H) | WeaponTypeBit(WeaponType::Wand);
        case HeroClass::Druid:
            return WeaponTypeBit(WeaponType::Unarmed) | WeaponTypeBit(WeaponType::Staff) | WeaponTypeBit(WeaponType::Mace1H) |
                   WeaponTypeBit(WeaponType::Mace2H) | WeaponTypeBit(WeaponType::Dagger) | WeaponTypeBit(WeaponType::Fist) |
                   WeaponTypeBit(WeaponType::Polearm);
        case HeroClass::Shaman:
            return WeaponTypeBit(WeaponType::Unarmed) | WeaponTypeBit(WeaponType::Mace1H) | WeaponTypeBit(WeaponType::Mace2H) |
                   WeaponTypeBit(WeaponType::Axe1H) | WeaponTypeBit(WeaponType::Axe2H) | WeaponTypeBit(WeaponType::Staff) |
                   WeaponTypeBit(WeaponType::Dagger) | WeaponTypeBit(WeaponType::Fist);
        default:
            return kAll;
    }
}

inline bool CanClassUseWeaponType(HeroClass hc, WeaponType wt) noexcept {
    if (hc == HeroClass::None || wt == WeaponType::None || wt == WeaponType::Unarmed) return true;
    return (HeroClassWeaponMask(hc) & WeaponTypeBit(wt)) != 0u;
}

enum class ArmorType : uint8_t {
    Unarmored = 0, // 无甲
    Light,         // 轻甲
    Medium,        // 中甲
    Heavy,         // 重甲
    Fortified      // 城甲/建筑
};

enum class DamageType : uint8_t {
    Normal = 0, // 普通物理
    Pierce,     // 穿刺
    Siege,      // 攻城
    Magic,      // 魔法
    Chaos       // 混乱（全护甲 1.0x）
};

enum class DamageSchool : uint8_t {
    Physical = 0, // 物理伤害
    Frost,        // 冰霜（法术）
    Fire,         // 火焰（法术）
    Nature,       // 自然（法术）
    Shadow,       // 暗影（法术）
    Arcane        // 奥术（法术）
};

enum class ItemRarity : uint8_t {
    Common = 0,   // 普通（白）
    Uncommon,     // 优秀（绿）
    Rare,         // 稀有（蓝）
    Epic,         // 史诗（紫）
    Legendary,    // 传奇（橙）
    Mythic        // 神话（红金）
};

inline const char* DamageSchoolNameZh(DamageSchool s) noexcept {
    switch (s) {
        case DamageSchool::Physical: return "物理";
        case DamageSchool::Frost:    return "冰霜";
        case DamageSchool::Fire:     return "火焰";
        case DamageSchool::Nature:   return "自然";
        case DamageSchool::Shadow:   return "暗影";
        case DamageSchool::Arcane:   return "奥术";
    }
    return "物理";
}

inline Color4 DamageSchoolColor(DamageSchool s) noexcept {
    switch (s) {
        case DamageSchool::Physical: return {1.00f, 0.35f, 0.30f, 1.0f};
        case DamageSchool::Frost:    return {0.22f, 0.78f, 1.00f, 1.0f};
        case DamageSchool::Fire:     return {1.00f, 0.48f, 0.15f, 1.0f};
        case DamageSchool::Nature:   return {0.30f, 0.92f, 0.42f, 1.0f};
        case DamageSchool::Shadow:   return {0.76f, 0.40f, 1.00f, 1.0f};
        case DamageSchool::Arcane:   return {0.62f, 0.65f, 1.00f, 1.0f};
    }
    return {1.0f, 1.0f, 1.0f, 1.0f};
}

inline const char* ItemRarityNameZh(ItemRarity r) noexcept {
    switch (r) {
        case ItemRarity::Common:    return "普通";
        case ItemRarity::Uncommon:  return "优秀";
        case ItemRarity::Rare:      return "稀有";
        case ItemRarity::Epic:      return "史诗";
        case ItemRarity::Legendary: return "传奇";
        case ItemRarity::Mythic:    return "神话";
    }
    return "普通";
}

inline Color4 ItemRarityColor(ItemRarity r) noexcept {
    switch (r) {
        case ItemRarity::Common:    return {0.92f, 0.93f, 0.95f, 1.0f};
        case ItemRarity::Uncommon:  return {0.20f, 0.85f, 0.38f, 1.0f};
        case ItemRarity::Rare:      return {0.28f, 0.60f, 1.00f, 1.0f};
        case ItemRarity::Epic:      return {0.72f, 0.36f, 1.00f, 1.0f};
        case ItemRarity::Legendary: return {1.00f, 0.56f, 0.12f, 1.0f};
        case ItemRarity::Mythic:    return {1.00f, 0.25f, 0.32f, 1.0f};
    }
    return {1.0f, 1.0f, 1.0f, 1.0f};
}

inline float ItemRarityStatMultiplier(ItemRarity r) noexcept {
    switch (r) {
        case ItemRarity::Common:    return 1.00f;
        case ItemRarity::Uncommon:  return 1.10f;
        case ItemRarity::Rare:      return 1.25f;
        case ItemRarity::Epic:      return 1.45f;
        case ItemRarity::Legendary: return 1.75f;
        case ItemRarity::Mythic:    return 2.10f;
    }
    return 1.0f;
}

enum class AIProfile : uint8_t {
    PlayerControlled = 0,
    StaticTurret,
    LaneAttacker,
    GuardLeash,
    BossCaster,
    SkirmisherFlee
};

inline const char* EquipSlotNameZh(EquipSlot s) noexcept {
    switch (s) {
        case EquipSlot::MainHand: return "主手";
        case EquipSlot::OffHand:  return "副手";
        case EquipSlot::Head:     return "头部";
        case EquipSlot::Chest:    return "胸甲";
        case EquipSlot::Legs:     return "腿甲";
        case EquipSlot::Feet:     return "脚部";
        case EquipSlot::Hands:    return "手部";
        case EquipSlot::Accessory:return "饰品";
        case EquipSlot::Neck:     return "颈部";
        case EquipSlot::Ring1:    return "指环1";
        case EquipSlot::Ring2:    return "指环2";
        case EquipSlot::Shoulder: return "肩部";
        default: return "无";
    }
}

inline const char* ArmorTypeNameZh(ArmorType t) noexcept {
    switch (t) {
        case ArmorType::Unarmored: return "无甲";
        case ArmorType::Light:     return "轻甲";
        case ArmorType::Medium:    return "中甲";
        case ArmorType::Heavy:     return "重甲";
        case ArmorType::Fortified: return "城甲";
    }
    return "中甲";
}

inline const char* DamageTypeNameZh(DamageType t) noexcept {
    switch (t) {
        case DamageType::Normal: return "普通";
        case DamageType::Pierce: return "穿刺";
        case DamageType::Siege:  return "攻城";
        case DamageType::Magic:  return "魔法";
        case DamageType::Chaos:  return "混乱";
    }
    return "普通";
}

// Warcraft III Armor vs Damage Type Multiplier Matrix
inline float ArmorDamageMultiplier(DamageType dmg, ArmorType arm) noexcept {
    static constexpr float kTable[5][5] = {
        // Unarm  Light  Med    Heavy  Fort
        { 1.00f, 1.00f, 1.35f, 1.00f, 0.70f }, // Normal
        { 1.35f, 1.50f, 0.85f, 0.85f, 0.50f }, // Pierce
        { 1.25f, 1.00f, 0.75f, 1.00f, 1.50f }, // Siege
        { 1.00f, 1.20f, 0.90f, 1.50f, 0.55f }, // Magic
        { 1.00f, 1.00f, 1.00f, 1.00f, 1.00f }  // Chaos
    };
    // Enums come from archives / JSON: an out-of-range value must not index past the table.
    const int d = static_cast<int>(dmg);
    const int a = static_cast<int>(arm);
    if (d < 0 || d >= 5 || a < 0 || a >= 5) return 1.0f;
    return kTable[d][a];
}

// Physical damage reduction from armor (WoW-style hyperbolic curve, hard-capped at 75%):
//   DR = armor / (armor + K)
// K is the armor value that yields 50% reduction. It is calibrated to this game's armor
// economy (a fully geared Lv.60 plate tank sits near 206 armor -> ~58% DR, cloth near 86
// -> ~36%), matching WoW's level-60 tank (~59%) / caster (~30%) spread.
inline constexpr float kArmorMitigationK = 150.0f;
inline constexpr float kMaxArmorPhysicalReduction = 0.75f;

inline float ArmorPhysicalDamageMultiplier(float armor) noexcept {
    // Negative armor (sunder / mortal wounds) amplifies damage through the same curve.
    const float denom = std::max(armor + kArmorMitigationK, 1.0f);
    return std::clamp(kArmorMitigationK / denom, 1.0f - kMaxArmorPhysicalReduction, 2.0f);
}

inline float ArmorPhysicalReduction(float armor) noexcept {
    return 1.0f - ArmorPhysicalDamageMultiplier(armor);
}

enum class UnitRank : uint8_t {
    Normal = 0,
    Elite,
    RareElite,
    Boss
};

enum class MovementType : uint8_t {
    Ground = 0,
    Amphibious,
    Air
};

inline MovementType ParseMovementType(std::string_view s) noexcept {
    if (s == "amphibious" || s == "water") return MovementType::Amphibious;
    if (s == "air" || s == "flying" || s == "fly") return MovementType::Air;
    return MovementType::Ground;
}

inline const char* MovementTypeKey(MovementType m) noexcept {
    switch (m) {
        case MovementType::Amphibious: return "amphibious";
        case MovementType::Air:        return "air";
        default:                       return "ground";
    }
}

inline const char* UnitRankNameZh(UnitRank r) noexcept {
    switch (r) {
        case UnitRank::Normal:    return "普通";
        case UnitRank::Elite:     return "精英";
        case UnitRank::RareElite: return "稀有精英";
        case UnitRank::Boss:      return "首领";
    }
    return "普通";
}

inline UnitRank ParseUnitRank(std::string_view s) noexcept {
    if (s == "elite") return UnitRank::Elite;
    if (s == "rare" || s == "rare_elite") return UnitRank::RareElite;
    if (s == "boss") return UnitRank::Boss;
    return UnitRank::Normal;
}

// Runtime Flyweight Baked Prototypes (contiguous memory, O(1) lookup by protoIndex)
struct InlineDropEntry {
    std::string itemId;
    float chance = 0.25f; // 0..1, rolled independently per entry
};

// Data-driven boss phase step: when the boss HP ratio drops to threshold, cast ability & banner.
struct BossPhaseDef {
    float hpThreshold = 0.0f;   // 0..1 of max HP
    std::string abilityId;      // ability to cast at the boss position (may be empty)
    std::string banner;         // screen-wide warning banner text (may be empty)
};

struct BakedUnitProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    std::string modelKind;
    std::string artIcon; // Optional UI icon/portrait override (assets-relative path)
    Color4 tint{0.3f, 0.6f, 0.95f, 1.0f};
    float scale = 1.0f;
    float maxHp = 100.0f;
    float maxMana = 100.0f;
    float hpRegen = 1.0f;
    float manaRegen = 1.5f;
    std::string primaryAttr = "str"; // "str", "agi", "int"
    float baseStr = 10.0f;
    float baseAgi = 10.0f;
    float baseInt = 10.0f;
    float baseSta = 12.0f;
    float baseSpi = 10.0f;
    float strPerLevel = 2.5f;
    float agiPerLevel = 1.8f;
    float intPerLevel = 2.0f;
    float staPerLevel = 2.6f;
    float spiPerLevel = 2.0f;
    float moveSpeed = 4.0f;
    float collisionRadius = 0.45f;
    float mass = 1.0f;
    float armor = 0.0f;
    ArmorType armorType = ArmorType::Medium;
    float dodgeChance = 0.05f;
    float magicResist = 0.05f;
    float resilience = 0.0f; // v49: PvP 韧性减伤比例 (0.0..0.80)
    DamageType damageType = DamageType::Normal;
    float attackDamage = 12.0f;
    float attackRange = 1.5f;
    float attackCooldown = 1.2f;
    float attackPoint = 0.25f; // seconds from attack start to damage point
    float acquireRange = 7.0f;
    float critChance = 0.05f;
    float critMult = 1.75f;
    float projectileSpeed = 0.0f;
    AIProfile aiProfile = AIProfile::LaneAttacker;
    float leashRange = 10.0f;
    float fleeHpRatio = 0.0f;
    std::string aiScript; // optional named AI handler tag (Engine.RegisterAI(tag, fn))
    int32_t bountyGold = 10;
    int32_t bountyExp = 25;
    float corpseDecay = 30.0f; // seconds a corpse lingers before removal (0 = remove instantly)
    std::string lootTableId;
    std::vector<InlineDropEntry> inlineDrops; // per-object Drops table; takes precedence over lootTableId
    bool isShop = false;
    std::vector<std::string> shopItems;
    bool isEnchanter = false; // v44: 附魔商人 NPC（可分解装备、按材料附魔 / 镶嵌宝石）
    int32_t goldCost = 100;
    int32_t lumberCost = 0;
    int32_t foodCost = 0;
    int32_t foodProvided = 0;
    float buildTimeSec = 4.0f;
    bool isWorker = false;
    bool isTownHall = false;
    bool isGoldMine = false;
    std::vector<std::string> trainUnits;
    std::vector<std::string> requiresBuildings;
    std::vector<std::string> requiresUpgrades;
    bool isStructure = false;
    bool isHero = false;
    HeroClass heroClass = HeroClass::None;
    ResourceType resourceType = ResourceType::Mana;
    ArmorClass armorProficiency = ArmorClass::Plate;
    float sightRange = 10.0f;
    bool hasTrueSight = false;
    float trueSightRange = 9.0f;
    std::string sfxAttack = "sfx.hit";
    std::string sfxDeath = "sfx.death";
    // Unit voice set prefix: clips are voice.<set>.ready/what/yes/attack/death.
    std::string voiceSet;
    ProtoId defaultAbilityId;
    std::string defaultAbilityStr;
    std::vector<std::string> abilityList;
    // v18: Unit level & rank classification (Normal / Elite / RareElite / Boss)
    int32_t unitLevel = 1;
    UnitRank unitRank = UnitRank::Normal;
    // v23: Movement passability type (Ground / Amphibious / Air)
    MovementType movementType = MovementType::Ground;
    // v29: Data-driven Boss phase timeline & enrage timer
    std::vector<BossPhaseDef> bossPhases;
    float bossEnrageSec = 0.0f; // 0 = no timer (legacy 50% HP enrage only)
    // v37: 声望 — 击杀该单位给予击杀者的声望阵营与数值
    std::string factionId;
    int32_t repKillAmount = 0;
};

struct BakedAbilityProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    // v32: WoW-style implicit-target enum
    //  "unit_enemy"   — 指向性单体（必须解析到有效敌方单位）
    //  "unit_ally"    — 指向性友方（治疗/增益目标）
    //  "point_ground" — 点地范围
    //  "self"         — 自身为中心（是否影响友方由 hitsAllies 决定）
    //  "cone"         — 正面锥形（coneAngleDeg 张角）
    std::string targetType = "point_ground";
    std::string spellEffect = "aoe_damage"; // "aoe_damage", "blink", "polymorph", "shadow_bolt", "entangle"
    DamageSchool damageSchool = DamageSchool::Frost;
    std::string vfxKind = "frost_nova";
    std::string hotkey = "Q";
    int32_t maxLevel = 4;
    std::vector<float> damage;
    std::vector<float> heal;
    std::vector<float> manaCost;
    std::vector<float> cooldown;
    float castRange = 8.0f;
    float aoeRadius = 3.0f;
    // v32: 最小射程（猎人死区），0 = 无最小射程
    float minRange = 0.0f;
    // v32: cone 张角（度）
    float coneAngleDeg = 90.0f;
    // v32: 显式目标数量上限，0 = 使用全局 AoE 上限（10）
    int32_t maxTargets = 0;
    // v32: self/point 系技能是否结算友方（治疗/增益），否则结算敌方
    bool hitsAllies = false;
    ProtoId applyBuffId;
    std::string applyBuffStr;
    float buffDuration = 4.0f;
    float castTimeSec = 0.0f;
    float zoneDurationSec = 2.5f; // zone_dot / zone_hot lifetime
    float zoneIntervalSec = 0.5f; // seconds between zone pulses
    std::string summonProtoId;
    int32_t summonCount = 1;
    float summonDurationSec = 20.0f;
    int32_t chainBounces = 0;
    float knockbackDist = 0.0f;
    float shieldAmount = 0.0f;
    bool isPassive = false;
    bool isAura = false;
    bool auraAffectsEnemies = false;
    float resourceGenerate = 0.0f; // e.g. Charge +25 Rage, Evocation +120 Mana
    int32_t comboDelta = 0;        // >0 generates Rogue Combo Points, <0 Finisher consuming all CP
    // v26: WoW-style weapon damage scaling (0 = flat-only, 1.0 = +100% main-hand weapon swing)
    float weaponDmgPct = 0.0f;
    // v51: per-ability AP/SP coefficient scalar (1.0 = the 0.45 AP / 0.85 SP baseline).
    float coeffPct = 1.0f;
    std::string sfxCast = "sfx.spell";
    // v25: WoW GCD, interruptible cast & school lockout duration
    bool triggersGcd = true;
    bool interruptible = true;
    float lockoutSec = 4.0f;
    // v31: bitmask of dispel types this ability can remove (bit N = dispelType N: 1=magic 2=curse 3=disease 4=poison)
    int32_t dispelMask = 0x1E;
    // v36: fraction of ability damage returned as healing to caster (0..1)
    float lifestealRatio = 0.0f;
    // v43: flat bonus threat generated per enemy hit by this ability (before threatPct multiplier)
    float threatBonus = 0.0f;

    float damageAtLevel(int32_t lvl) const noexcept {
        if (damage.empty()) return 0.0f;
        int32_t idx = std::clamp(lvl - 1, 0, static_cast<int32_t>(damage.size()) - 1);
        return damage[static_cast<std::size_t>(idx)];
    }
    float healAtLevel(int32_t lvl) const noexcept {
        if (heal.empty()) return 0.0f;
        int32_t idx = std::clamp(lvl - 1, 0, static_cast<int32_t>(heal.size()) - 1);
        return heal[static_cast<std::size_t>(idx)];
    }
    float manaCostAtLevel(int32_t lvl) const noexcept {
        if (manaCost.empty()) return 0.0f;
        int32_t idx = std::clamp(lvl - 1, 0, static_cast<int32_t>(manaCost.size()) - 1);
        return manaCost[static_cast<std::size_t>(idx)];
    }
    float cooldownAtLevel(int32_t lvl) const noexcept {
        if (cooldown.empty()) return 1.0f;
        int32_t idx = std::clamp(lvl - 1, 0, static_cast<int32_t>(cooldown.size()) - 1);
        return cooldown[static_cast<std::size_t>(idx)];
    }
};

struct BakedBuffProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    std::string tipKey;
    std::string artIcon;
    float duration = 4.0f;
    float moveSpeedPct = 0.0f;
    float armorFlat = 0.0f;
    float damagePct = 0.0f;
    float attackSpeedPct = 0.0f;
    float dotPerSec = 0.0f;
    DamageSchool dotSchool = DamageSchool::Fire;
    bool isPolymorph = false;
    bool isRooted = false;
    bool breakOnDamage = false;
    bool isStunned = false;
    bool isSilenced = false;
    bool isDisarmed = false;
    bool isTaunted = false;
    bool isInvulnerable = false;
    bool isStealth = false;
    bool isHarmful = true;
    // 0=none (undispellable), 1=magic, 2=curse, 3=disease, 4=poison.
    int32_t dispelType = 1;
    int32_t maxStacks = 1;
    // 0=refresh duration only, 1=stack up to maxStacks, 2=independent instances.
    int32_t stackRule = 1;
    float shieldAbsorb = 0.0f;
    // Non-empty: shape/stance/aura forms in the same group are mutually exclusive (applying one cancels the others).
    std::string formGroup;
    // v31: threat multiplier delta (e.g. -0.2 = -20% threat generated, +0.5 = +50%)
    float threatPct = 0.0f;
    // v39: full haste fields (spell / melee / ranged / omni haste)
    float spellHastePct = 0.0f;
    float meleeHastePct = 0.0f;
    float rangedHastePct = 0.0f;
    float hastePct = 0.0f;
};

// Equipment hero level requirement aligned with T0-T6 item tiers:
//   T0 (ilvl < 26)   -> Lv.1  (Lv.1-39 max T0)
//   T1 (ilvl 26..41) -> Lv.40 (Lv.40-59 max T1)
//   T2+ (ilvl >= 42) -> Lv.60 (T2 and above require at least Lv.60)
inline constexpr int32_t RequiredHeroLevelForItemLevel(int32_t itemLevel) noexcept {
    if (itemLevel < 26) return 1;
    if (itemLevel < 42) return 40;
    return 60;
}

struct BakedItemProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    std::string itemKind = "equipment"; // "equipment", "consumable"
    ItemRarity rarity = ItemRarity::Common;
    int32_t itemLevel = 10;
    int32_t reqHeroLevel = 0;       // 0 = auto-derived from itemLevel tier (T0=1, T1=40, T2+=60)
    EquipSlot equipSlot = EquipSlot::None;
    ArmorClass armorClass = ArmorClass::None;
    WeaponHandedness handedness = WeaponHandedness::None;
    float weaponMinDmg = 0.0f;
    float weaponMaxDmg = 0.0f;
    float weaponAttackSpeed = 0.0f; // seconds per swing (WoW-style weapon speed; 0 = use unit base)
    float weaponRangeBonus = 0.0f;
    std::string armorTypeGrant;     // optional override e.g. "heavy"
    float blockChance = 0.0f;
    float blockValue = 0.0f;
    float bonusMagicResist = 0.0f;
    std::string setIdStr;
    std::string classRestriction;   // "" = all classes, or "mage"/"warrior"/etc.
    std::string bindType;           // "" = 无绑定, "bop" = 拾取绑定, "boe" = 装备绑定
    int32_t goldCost = 100;
    int32_t lumberCost = 0;
    int32_t maxCharges = 0;
    int32_t maxStack = 1; // >1 enables stacking in a single inventory slot
    int32_t maxDurability = 100; // equipment durability pool; 0 = indestructible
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
    float bonusHit = 0.0f;
    float bonusSpellHit = 0.0f;
    float bonusArmor = 0.0f;
    float bonusSpeedPct = 0.0f;
    float bonusAspdPct = 0.0f;
    float bonusCrit = 0.0f;
    float bonusCritDamage = 0.0f;
    float bonusDodge = 0.0f;
    float bonusResilience = 0.0f; // v49: 装备提供的 PvP 韧性减伤比例 (0.0..0.80)
    float healOnUse = 0.0f;
    float manaOnUse = 0.0f;
    // v48: 百分比恢复与使用冷却（0.30 = 恢复最大生命/法力值的 30%；useCooldownSec 为共享喝药冷却秒数，0 = 无冷却）
    float healPctOnUse = 0.0f;
    float manaPctOnUse = 0.0f;
    float useCooldownSec = 0.0f;
    std::string useBuffStr;
    std::vector<std::string> recipeInputs;
    std::string weaponModel; // v36: optional 3D weapon model key (assets/models/weapons/*.glb)
    // v37: 解锁与镶嵌 / 声望门槛
    std::string teachesMount;    // consumable: permanently unlocks this mount on use
    std::string teachesGlyph;    // consumable: permanently learns this glyph on use
    std::string socketRune;      // consumable/material: rune id socketed into an equipment slot
    int32_t runeSockets = 1;     // equipment: number of rune sockets (0..3)
    int32_t addRuneSocket = 0;   // consumable: 使用后为传奇及以上装备增加的宝石孔数
    std::string reqFaction;      // optional: required faction id for purchase/equip
    int32_t reqStandingMin = -1; // -1 = none, else ob::ReputationStanding value
    // v38: 仅商店购买门槛（不影响装备）
    std::string shopReqFaction;
    int32_t shopReqStandingMin = -1;
    // v39: 武器类型、全维度急速词条、武器技能加成与武器自带技能
    WeaponType weaponType = WeaponType::None;
    float bonusSpellHaste = 0.0f;
    float bonusMeleeHaste = 0.0f;
    float bonusRangedHaste = 0.0f;
    float bonusHaste = 0.0f;
    WeaponType bonusWeaponSkillType = WeaponType::None; // None + bonusWeaponSkill>0 applies to all weapons
    int32_t bonusWeaponSkill = 0;
    std::string grantAbilityId; // ability automatically granted while equipped

    float weaponBaseDps() const noexcept {
        if (weaponMaxDmg <= 0.0f || weaponAttackSpeed <= 0.0f) return 0.0f;
        return 0.5f * (weaponMinDmg + weaponMaxDmg) / weaponAttackSpeed;
    }

    int32_t effectiveReqHeroLevel() const noexcept {
        if (equipSlot == EquipSlot::None) return 0;
        if (reqHeroLevel > 0) return reqHeroLevel;
        return RequiredHeroLevelForItemLevel(itemLevel);
    }
};

struct BakedSetProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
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
    // v39: set haste bonuses
    float pieces2Haste = 0.0f;
    float pieces4Haste = 0.0f;
    float pieces6Haste = 0.0f;
    float pieces2SpellHaste = 0.0f;
    float pieces4SpellHaste = 0.0f;
    float pieces6SpellHaste = 0.0f;
    // v50: PvP set resilience bonuses
    float pieces2Resilience = 0.0f;
    float pieces4Resilience = 0.0f;
    float pieces6Resilience = 0.0f;
};

// v44: 附魔 / 宝石所需材料（CSV 形式 "item.mat.arcane_dust:4,item.mat.magic_essence:1"）
struct MaterialCostEntry {
    std::string itemId;
    int32_t count = 1;
};

inline std::vector<MaterialCostEntry> ParseMaterialCost(const std::string& csv) {
    std::vector<MaterialCostEntry> out;
    std::size_t pos = 0;
    while (pos <= csv.size()) {
        std::size_t end = csv.find(',', pos);
        if (end == std::string::npos) end = csv.size();
        std::string tok = csv.substr(pos, end - pos);
        pos = end + 1;
        const auto b = tok.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) continue;
        const auto e = tok.find_last_not_of(" \t\r\n");
        tok = tok.substr(b, e - b + 1);
        MaterialCostEntry m;
        const auto colon = tok.rfind(':');
        if (colon == std::string::npos) {
            m.itemId = tok;
        } else {
            m.itemId = tok.substr(0, colon);
            m.count = std::max(1, std::atoi(tok.c_str() + colon + 1));
        }
        if (!m.itemId.empty()) out.push_back(std::move(m));
    }
    return out;
}

inline std::string FormatMaterialCost(const std::vector<MaterialCostEntry>& v) {
    std::string out;
    for (const auto& m : v) {
        if (!out.empty()) out += ',';
        out += m.itemId + ':' + std::to_string(m.count);
    }
    return out;
}

struct BakedEnchantProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    std::string targetCategory = "weapon"; // "weapon" or "armor"
    Color4 glowColor{1.0f, 0.4f, 0.15f, 1.0f};
    float bonusDamage = 0.0f;
    float bonusAttackPower = 0.0f;
    float bonusSpellDamage = 0.0f;
    float bonusAspdPct = 0.0f;
    float bonusArmor = 0.0f;
    float bonusHp = 0.0f;
    float bonusMagicResist = 0.0f;
    float bonusStr = 0.0f;
    float bonusAgi = 0.0f;
    float bonusSta = 0.0f;
    float bonusSpi = 0.0f;
    float bonusSpeedPct = 0.0f;
    float bonusCrit = 0.0f;
    float bonusCritDamage = 0.0f;
    float bonusDodge = 0.0f;
    float bonusHit = 0.0f;
    float bonusSpellHit = 0.0f;
    std::string onHitBuffStr;
    float onHitLifesteal = 0.0f;
    // Proc (on-hit triggered self-buff / burst): procChance in (0..1] (0 = 100%), procCooldownSec = ICD.
    float procChance = 0.0f;
    float procCooldownSec = 0.0f;
    std::string procSelfBuffStr; // buff applied to the attacker on proc
    float procGlowSec = 0.0f;    // body flowing-sheen duration (falls back to buff duration when 0)
    // v39: haste & weapon skill enchant bonuses
    float bonusSpellHaste = 0.0f;
    float bonusMeleeHaste = 0.0f;
    float bonusRangedHaste = 0.0f;
    float bonusHaste = 0.0f;
    int32_t bonusWeaponSkill = 0;
    // v44: 附魔商人收取的材料与金币
    std::vector<MaterialCostEntry> materialCost;
    int32_t goldCost = 0;

    bool allowsEquipSlot(int32_t equipSlotIdx) const noexcept {
        const bool isWeaponSlot = (equipSlotIdx == static_cast<int32_t>(EquipSlot::MainHand)) ||
                                  (equipSlotIdx == static_cast<int32_t>(EquipSlot::OffHand));
        if ((targetCategory == "weapon") != isWeaponSlot) return false;
        // 风行迅捷为鞋类专属附魔，避免在全部 10 个非武器槽重复堆叠。
        if (idStr == "enchant.base.swiftness" &&
            equipSlotIdx != static_cast<int32_t>(EquipSlot::Feet)) return false;
        return true;
    }
};

struct BakedLootEntry {
    std::string itemId;
    float chance = 0.25f;
};

struct BakedLootTableProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    int32_t dropRolls = 1;
    std::vector<BakedLootEntry> entries;
};

struct BakedUpgradeProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    int32_t maxLevel = 3;
    int32_t goldCost = 150;
    int32_t lumberCost = 50;
    float damagePerLevel = 0.0f;
    float armorPerLevel = 0.0f;
    float spellPwrPerLevel = 0.0f;
    std::vector<std::string> requiresBuildings;
    std::vector<std::string> requiresUpgrades;
};

struct BakedTalentProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    std::string branch = "战斗";
    std::string classRestriction; // "" = all classes, or "mage"/"warrior"/etc.
    int32_t tier = 1;
    int32_t maxRank = 3;
    int32_t reqHeroLevel = 1;
    ProtoId prereqTalentId;
    std::string prereqTalentStr;
    float strPerRank = 0.0f;
    float agiPerRank = 0.0f;
    float intPerRank = 0.0f;
    float staPerRank = 0.0f;
    float spiPerRank = 0.0f;
    float hpPerRank = 0.0f;
    float dmgPctPerRank = 0.0f;
    float armorPerRank = 0.0f;
    float critPerRank = 0.0f;
    float dodgePerRank = 0.0f;
    float spellPwrPerRank = 0.0f;
    float attackPowerPerRank = 0.0f;
    float spellDamagePerRank = 0.0f;
    float hitPerRank = 0.0f;
    float spellHitPerRank = 0.0f;
    // v17: Tier depth gating, targeted ability enhancement & keystone new ability unlock
    int32_t reqBranchPoints = 0;
    std::string enhanceAbilityStr; // comma-separated ability IDs boosted by this talent
    float abilityDmgPctPerRank = 0.0f;
    float abilityCdPctPerRank = 0.0f;
    float abilityManaPctPerRank = 0.0f;
    float abilityCritPerRank = 0.0f;
    // v34: 范围半径 / 施法距离 / 吟唱时间强化
    float abilityRadiusPctPerRank = 0.0f;    // 影响范围半径 +%
    float abilityRangePctPerRank = 0.0f;     // 施法距离 +%
    float abilityCastTimePctPerRank = 0.0f;  // 吟唱时间 -%
    std::string unlockAbilityStr;  // granted into AbilityBookComp at rank >= 1, revoked on reset
    // v39: haste & weapon skill talent scaling
    float spellHastePerRank = 0.0f;
    float meleeHastePerRank = 0.0f;
    float rangedHastePerRank = 0.0f;
    float hastePerRank = 0.0f;
    int32_t weaponSkillPerRank = 0;
    // v42: 招架 / 格挡 / 治疗效果 / 法术持续时间 / 五秒回蓝
    float parryPerRank = 0.0f;
    float blockChancePerRank = 0.0f;
    float blockValuePerRank = 0.0f;
    float healPctPerRank = 0.0f;
    float spellDurationPctPerRank = 0.0f;
    float mp5PerRank = 0.0f;
    float threatPctPerRank = 0.0f;
    // Branch-root talent only: flat healing multiplier for the spec once it is the dominant branch.
    float specHealMult = 1.0f;
};

struct BakedDoodadProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    std::string modelKind = "pine_tree";
    std::string categoryTag = "foliage";
    Color4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    float defaultScale = 1.0f;
    float minScale = 0.85f;
    float maxScale = 1.25f;
    bool randomYaw = true;
    bool castsShadow = true;
    bool blocksPath = true;
    float collisionRadius = 0.45f;
    bool walkableTop = false;
};

struct BakedDestructibleProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    std::string modelKind = "rock";
    Color4 tint{0.83f, 0.64f, 0.35f, 1.0f};
    float scale = 1.0f;
    float maxHp = 200.0f;
    float armor = 2.0f;
    ArmorType armorType = ArmorType::Fortified;
    float collisionRadius = 1.2f;
    bool blocksPath = true;
    bool blocksSight = false;
    int32_t lumberYield = 0;
    std::string lootTableId;
    std::vector<InlineDropEntry> inlineDrops; // per-object Drops table; takes precedence over lootTableId
    float explosionRadius = 0.0f;
    float explosionDamage = 0.0f;
    std::string sfxHit = "sound.base.hit";
    std::string sfxDeath = "sound.base.death";
};

struct BakedProjectileProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    std::string modelKind = "orb";
    std::string vfxKind = "frost_nova";
    Color4 tint{0.22f, 0.74f, 0.97f, 1.0f};
    float speed = 18.0f;
    float arcHeight = 0.35f;
    bool homing = true;
    float collisionRadius = 0.30f;
    float splashRadius = 0.0f;
    int32_t pierceCount = 0;
    ProtoId impactBuffId;
    std::string impactBuffStr;
    std::string sfxLaunch = "sound.base.spell";
    std::string sfxImpact = "sound.base.hit";
};

struct BakedSoundProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    std::string clipId = "sfx.click";
    std::string filePath;
    std::string channel = "sfx";
    float volume = 0.85f;
    float pitch = 1.0f;
    float pitchVariance = 0.05f;
    bool is3D = true;
    float minDistance = 4.0f;
    float maxDistance = 45.0f;
    bool loop = false;
    int32_t priority = 50;
};

// v37: 坐骑原型
struct BakedMountProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    std::string descKey;
    std::string icon;
    std::string modelKind;            // optional render model key; empty = procedural fallback
    float riderHeight = 0.55f;        // rider seat height above the mount root (world units)
    float scale = 1.0f;               // mount model scale
    float speedPct = 0.6f;            // movement speed bonus while mounted (0.6 = +60%)
    bool canFly = false;              // reserved (v1 does not path-fly)
    float castTimeSec = 1.5f;         // summon cast time
    bool dismountOnDamage = true;     // taking damage dismounts
    bool dismountInCombat = true;     // entering combat dismounts
    int32_t levelRequired = 1;        // hero level gate
    std::string reqFaction;           // optional faction requirement
    int32_t reqStandingMin = -1;      // -1 = none, else ob::ReputationStanding value
};

// v37: 声望阵营原型
struct BakedFactionProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    std::string descKey;
    std::string icon;
    Color4 color{0.83f, 0.69f, 0.22f, 1.0f};
    std::string group = "主要阵营";
    int32_t initialRep = 0;           // starting reputation value (clamped -42000..42000)
    bool visible = true;              // shown in the reputation UI
};

// v37: 雕文原型
struct BakedGlyphProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    std::string descKey;
    std::string icon;
    std::string glyphType = "major";  // "major" (主雕文) or "minor" (次级雕文)
    std::string classRestriction;     // "" = all classes
    int32_t reqHeroLevel = 1;
    std::string enhanceAbilityId;     // ability id enhanced by the per-ability modifiers
    std::string unlockAbilityId;      // ability id granted while inscribed ("" = none)
    float abilityDmgPct = 0.0f;
    float abilityCdPct = 0.0f;
    float abilityManaPct = 0.0f;
    float abilityCrit = 0.0f;
    float abilityRadiusPct = 0.0f;
    float abilityRangePct = 0.0f;
    float abilityCastTimePct = 0.0f;
    float bonusStr = 0.0f;
    float bonusAgi = 0.0f;
    float bonusInt = 0.0f;
    float bonusSta = 0.0f;
    float bonusSpi = 0.0f;
    float bonusHp = 0.0f;
    float bonusDamagePct = 0.0f;
    float bonusCrit = 0.0f;
};

// v37: 符文原型（镶嵌到装备槽位）
struct BakedRuneProto {
    ProtoId id;
    std::string idStr;
    std::string nameKey;
    std::string descKey;
    std::string icon;
    std::string runeType = "offense"; // offense/defense/utility/prismatic (UI filter only)
    int32_t tier = 1;
    std::string classRestriction;     // "" = all classes
    float bonusDamage = 0.0f;
    float bonusAttackPower = 0.0f;
    float bonusSpellDamage = 0.0f;
    float bonusAspdPct = 0.0f;
    float bonusArmor = 0.0f;
    float bonusHp = 0.0f;
    float bonusMagicResist = 0.0f;
    float bonusStr = 0.0f;
    float bonusAgi = 0.0f;
    float bonusSta = 0.0f;
    float bonusSpi = 0.0f;
    // v47: 符文智力 / 每5秒回蓝（治疗与法系符文）
    float bonusInt = 0.0f;
    float bonusMp5 = 0.0f;
    float bonusSpeedPct = 0.0f;
    float bonusCrit = 0.0f;
    float bonusDodge = 0.0f;
    float bonusHit = 0.0f;
    float bonusSpellHit = 0.0f;
    float bonusCritDamage = 0.0f;
    std::string onHitBuffStr;
    float onHitLifesteal = 0.0f;
    // Proc (on-hit triggered self-buff / burst): procChance in (0..1] (0 = 100%), procCooldownSec = ICD.
    float procChance = 0.0f;
    float procCooldownSec = 0.0f;
    std::string procSelfBuffStr; // buff applied to the attacker on proc
    float procGlowSec = 0.0f;    // body flowing-sheen duration (falls back to buff duration when 0)
    // v39: haste & weapon skill rune bonuses
    float bonusSpellHaste = 0.0f;
    float bonusMeleeHaste = 0.0f;
    float bonusRangedHaste = 0.0f;
    float bonusHaste = 0.0f;
    int32_t bonusWeaponSkill = 0;
    // v44: 附魔商人镶嵌该宝石所需材料与金币
    std::vector<MaterialCostEntry> materialCost;
    int32_t goldCost = 0;
};

} // namespace wce
