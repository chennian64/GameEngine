#include "WowUi/WowCharacterSheet.hpp"
#include "WowUi/WowBuffBar.hpp"
#include "SimCore/ItemAffixes.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <vector>

namespace wce {
namespace {

ImVec4 ClassColor(HeroClass hc) {
    switch (hc) {
        case HeroClass::Warrior: return ImVec4(0.78f, 0.61f, 0.43f, 1.0f);
        case HeroClass::Paladin: return ImVec4(0.96f, 0.55f, 0.73f, 1.0f);
        case HeroClass::Hunter:  return ImVec4(0.67f, 0.83f, 0.45f, 1.0f);
        case HeroClass::Rogue:   return ImVec4(1.00f, 0.96f, 0.41f, 1.0f);
        case HeroClass::Priest:  return ImVec4(0.97f, 0.97f, 1.00f, 1.0f);
        case HeroClass::Shaman:  return ImVec4(0.14f, 0.58f, 0.98f, 1.0f);
        case HeroClass::Mage:    return ImVec4(0.41f, 0.80f, 0.94f, 1.0f);
        case HeroClass::Warlock: return ImVec4(0.62f, 0.52f, 0.86f, 1.0f);
        case HeroClass::Druid:   return ImVec4(1.00f, 0.49f, 0.04f, 1.0f);
        default:                 return ImVec4(0.94f, 0.82f, 0.42f, 1.0f);
    }
}

ImVec4 RarityVec4(ItemRarity r) {
    Color4 c = ItemRarityColor(r);
    return ImVec4(c.r, c.g, c.b, 1.0f);
}

ImU32 RarityU32(ItemRarity r, int alpha = 255) {
    Color4 c = ItemRarityColor(r);
    return IM_COL32(static_cast<int>(c.r * 255.0f),
                    static_cast<int>(c.g * 255.0f),
                    static_cast<int>(c.b * 255.0f),
                    alpha);
}

const char* HandednessNameZh(WeaponHandedness h) noexcept {
    switch (h) {
        case WeaponHandedness::OneHand:       return "单手武器";
        case WeaponHandedness::TwoHand:       return "双手武器";
        case WeaponHandedness::OffHandShield: return "副手盾牌";
        default: return "";
    }
}

const char* SlotWatermarkZh(EquipSlot s) noexcept {
    switch (s) {
        case EquipSlot::Head:      return "头";
        case EquipSlot::Chest:     return "胸";
        case EquipSlot::Legs:      return "腿";
        case EquipSlot::Feet:      return "脚";
        case EquipSlot::Hands:     return "手";
        case EquipSlot::Accessory: return "饰";
        case EquipSlot::Neck:      return "颈";
        case EquipSlot::Ring1:     return "戒1";
        case EquipSlot::Ring2:     return "戒2";
        case EquipSlot::Shoulder:  return "肩";
        case EquipSlot::MainHand:  return "主";
        case EquipSlot::OffHand:   return "副";
        default: return "";
    }
}

void DrawOrnateFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding = 5.0f, bool brightGold = true) {
    dl->AddRectFilledMultiColor(p0, p1,
                                IM_COL32(26, 22, 19, 240), IM_COL32(26, 22, 19, 240),
                                IM_COL32(13, 11, 10, 246), IM_COL32(13, 11, 10, 246));
    dl->AddRect(p0, p1,
                brightGold ? IM_COL32(196, 154, 72, 235) : IM_COL32(126, 100, 56, 200),
                rounding, 0, brightGold ? 1.6f : 1.15f);
    dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f},
                IM_COL32(255, 224, 140, 38), std::max(0.0f, rounding - 1.0f), 0, 1.0f);
}

void DrawMiniGlossyBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float ratio, ImU32 topCol, ImU32 botCol, const char* text) {
    ratio = std::clamp(ratio, 0.0f, 1.0f);
    dl->AddRectFilled(p0, p1, IM_COL32(12, 11, 10, 235), 3.0f);
    if (ratio > 0.002f) {
        float fx = p0.x + (p1.x - p0.x) * ratio;
        dl->AddRectFilledMultiColor(p0, {fx, p1.y}, topCol, topCol, botCol, botCol);
        float midY = p0.y + (p1.y - p0.y) * 0.42f;
        dl->AddRectFilled({p0.x + 1.0f, p0.y + 1.0f}, {fx - 1.0f, midY}, IM_COL32(255, 255, 255, 42), 2.0f);
    }
    dl->AddRect(p0, p1, IM_COL32(150, 118, 58, 210), 3.0f, 0, 1.0f);
    if (text && text[0] != '\0') {
        ImVec2 ts = ImGui::CalcTextSize(text);
        ImVec2 tp{p0.x + ((p1.x - p0.x) - ts.x) * 0.5f, p0.y + ((p1.y - p0.y) - ts.y) * 0.5f - 0.5f};
        dl->AddText({tp.x + 1.0f, tp.y + 1.0f}, IM_COL32(0, 0, 0, 235), text);
        dl->AddText(tp, IM_COL32(252, 248, 235, 255), text);
    }
}

std::string FormatEnchantBonusSummary(const BakedEnchantProto& en) {
    std::vector<std::string> parts;
    if (en.bonusDamage > 0.01f)      parts.push_back(std::format("+{:.0f}攻击", en.bonusDamage));
    if (en.bonusAttackPower > 0.01f) parts.push_back(std::format("+{:.0f}攻强", en.bonusAttackPower));
    if (en.bonusSpellDamage > 0.01f) parts.push_back(std::format("+{:.0f}法伤", en.bonusSpellDamage));
    if (en.bonusAspdPct > 0.001f)    parts.push_back(std::format("+{:.0f}%攻速", en.bonusAspdPct * 100.0f));
    if (en.bonusSpellHaste > 0.001f) parts.push_back(std::format("+{:.0f}%法术急速", en.bonusSpellHaste * 100.0f));
    if (en.bonusMeleeHaste > 0.001f) parts.push_back(std::format("+{:.0f}%近战急速", en.bonusMeleeHaste * 100.0f));
    if (en.bonusRangedHaste > 0.001f)parts.push_back(std::format("+{:.0f}%远程急速", en.bonusRangedHaste * 100.0f));
    if (en.bonusHaste > 0.001f)      parts.push_back(std::format("+{:.0f}%全能急速", en.bonusHaste * 100.0f));
    if (en.bonusWeaponSkill > 0)     parts.push_back(std::format("+{}武器技能", en.bonusWeaponSkill));
    if (en.bonusArmor > 0.01f)       parts.push_back(std::format("+{:.0f}护甲", en.bonusArmor));
    if (en.bonusHp > 0.01f)          parts.push_back(std::format("+{:.0f}生命", en.bonusHp));
    if (en.bonusMagicResist > 0.001f)parts.push_back(std::format("+{:.0f}%法抗", en.bonusMagicResist * 100.0f));
    if (en.bonusStr > 0.01f)         parts.push_back(std::format("+{:.0f}力量", en.bonusStr));
    if (en.bonusAgi > 0.01f)         parts.push_back(std::format("+{:.0f}敏捷", en.bonusAgi));
    if (en.bonusSta > 0.01f)         parts.push_back(std::format("+{:.0f}耐力", en.bonusSta));
    if (en.bonusSpi > 0.01f)         parts.push_back(std::format("+{:.0f}精神", en.bonusSpi));
    if (en.bonusCrit > 0.001f)       parts.push_back(std::format("+{:.1f}%暴击", en.bonusCrit * 100.0f));
    if (en.bonusCritDamage > 0.001f) parts.push_back(std::format("+{:.0f}%暴伤", en.bonusCritDamage * 100.0f));
    if (en.bonusDodge > 0.001f)      parts.push_back(std::format("+{:.1f}%闪避", en.bonusDodge * 100.0f));
    if (en.bonusSpeedPct > 0.001f)   parts.push_back(std::format("+{:.0f}%移速", en.bonusSpeedPct * 100.0f));
    if (en.onHitLifesteal > 0.001f) {
        if (en.onHitLifesteal <= 1.0f) parts.push_back(std::format("{:.0f}%吸血", en.onHitLifesteal * 100.0f));
        else parts.push_back(std::format("+{:.0f}命中吸血", en.onHitLifesteal));
    }
    if (parts.empty()) return "武器/护甲特效附魔";
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out += " · ";
        out += parts[i];
    }
    return out;
}

ImU32 RuneGemColorU32(std::string_view runeId, std::string_view runeType) noexcept {
    if (runeId.find("ruby") != std::string_view::npos)     return IM_COL32(240, 74, 72, 255);
    if (runeId.find("sapphire") != std::string_view::npos) return IM_COL32(78, 158, 252, 255);
    if (runeId.find("emerald") != std::string_view::npos)  return IM_COL32(66, 224, 128, 255);
    if (runeId.find("topaz") != std::string_view::npos)    return IM_COL32(252, 198, 56, 255);
    if (runeId.find("diamond") != std::string_view::npos)  return IM_COL32(182, 236, 255, 255);
    if (runeId.find("amethyst") != std::string_view::npos) return IM_COL32(176, 118, 255, 255);
    if (runeId.find("onyx") != std::string_view::npos)     return IM_COL32(126, 130, 150, 255);
    if (runeId.find("flame_stone") != std::string_view::npos) return IM_COL32(255, 116, 52, 255);
    if (runeId.find("sunstone") != std::string_view::npos) return IM_COL32(255, 214, 84, 255);
    if (runeId.find("granite") != std::string_view::npos)  return IM_COL32(176, 152, 128, 255);
    if (runeId.find("lightstone") != std::string_view::npos) return IM_COL32(255, 240, 190, 255);
    if (runeId.find("zephyr") != std::string_view::npos)   return IM_COL32(108, 236, 218, 255);
    if (runeId.find("moonstone") != std::string_view::npos) return IM_COL32(186, 202, 255, 255);
    if (runeId.find("bloodstone") != std::string_view::npos) return IM_COL32(212, 44, 68, 255);
    if (runeId.find("arcane_crystal") != std::string_view::npos) return IM_COL32(138, 128, 255, 255);
    if (runeId.find("titanite") != std::string_view::npos) return IM_COL32(128, 172, 208, 255);
    if (runeId.find("dawnstone") != std::string_view::npos) return IM_COL32(255, 204, 146, 255);
    if (runeId.find("starfire") != std::string_view::npos) return IM_COL32(255, 178, 238, 255);
    if (runeType == "offense")   return IM_COL32(240, 88, 78, 255);
    if (runeType == "defense")   return IM_COL32(92, 168, 252, 255);
    if (runeType == "utility")   return IM_COL32(74, 222, 134, 255);
    if (runeType == "prismatic") return IM_COL32(204, 164, 255, 255);
    return IM_COL32(198, 146, 252, 255);
}

std::string FormatRuneBonusSummary(const BakedRuneProto& rn, const BakedObjectDB& db) {
    std::vector<std::string> parts;
    if (rn.bonusDamage > 0.01f)      parts.push_back(std::format("+{:.0f}攻击", rn.bonusDamage));
    if (rn.bonusAttackPower > 0.01f) parts.push_back(std::format("+{:.0f}攻强", rn.bonusAttackPower));
    if (rn.bonusSpellDamage > 0.01f) parts.push_back(std::format("+{:.0f}法伤", rn.bonusSpellDamage));
    if (rn.bonusStr > 0.01f)         parts.push_back(std::format("+{:.0f}力量", rn.bonusStr));
    if (rn.bonusAgi > 0.01f)         parts.push_back(std::format("+{:.0f}敏捷", rn.bonusAgi));
    if (rn.bonusSta > 0.01f)         parts.push_back(std::format("+{:.0f}耐力", rn.bonusSta));
    if (rn.bonusSpi > 0.01f)         parts.push_back(std::format("+{:.0f}精神", rn.bonusSpi));
    if (rn.bonusInt > 0.01f)         parts.push_back(std::format("+{:.0f}智力", rn.bonusInt));
    if (rn.bonusMp5 > 0.01f)         parts.push_back(std::format("+{:.0f}/5秒回蓝", rn.bonusMp5));
    if (rn.bonusHp > 0.01f)          parts.push_back(std::format("+{:.0f}生命", rn.bonusHp));
    if (rn.bonusArmor > 0.01f)       parts.push_back(std::format("+{:.0f}护甲", rn.bonusArmor));
    if (rn.bonusMagicResist > 0.001f)parts.push_back(std::format("+{:.0f}%法抗", rn.bonusMagicResist * 100.0f));
    if (rn.bonusAspdPct > 0.001f)    parts.push_back(std::format("+{:.0f}%攻速", rn.bonusAspdPct * 100.0f));
    if (rn.bonusHaste > 0.001f)      parts.push_back(std::format("+{:.0f}%全能急速", rn.bonusHaste * 100.0f));
    if (rn.bonusSpellHaste > 0.001f) parts.push_back(std::format("+{:.0f}%法术急速", rn.bonusSpellHaste * 100.0f));
    if (rn.bonusMeleeHaste > 0.001f) parts.push_back(std::format("+{:.0f}%近战急速", rn.bonusMeleeHaste * 100.0f));
    if (rn.bonusRangedHaste > 0.001f)parts.push_back(std::format("+{:.0f}%远程急速", rn.bonusRangedHaste * 100.0f));
    if (rn.bonusCrit > 0.001f)       parts.push_back(std::format("+{:.1f}%暴击", rn.bonusCrit * 100.0f));
    if (rn.bonusCritDamage > 0.001f) parts.push_back(std::format("+{:.0f}%暴伤", rn.bonusCritDamage * 100.0f));
    if (rn.bonusHit > 0.001f)        parts.push_back(std::format("+{:.1f}%命中", rn.bonusHit * 100.0f));
    if (rn.bonusSpellHit > 0.001f)   parts.push_back(std::format("+{:.1f}%法术命中", rn.bonusSpellHit * 100.0f));
    if (rn.bonusDodge > 0.001f)      parts.push_back(std::format("+{:.1f}%闪避", rn.bonusDodge * 100.0f));
    if (rn.bonusSpeedPct > 0.001f)   parts.push_back(std::format("+{:.0f}%移速", rn.bonusSpeedPct * 100.0f));
    if (rn.bonusWeaponSkill > 0)     parts.push_back(std::format("+{}武器技能", rn.bonusWeaponSkill));
    if (rn.onHitLifesteal > 0.01f) {
        if (rn.onHitLifesteal <= 1.0f) parts.push_back(std::format("{:.0f}%吸血", rn.onHitLifesteal * 100.0f));
        else parts.push_back(std::format("+{:.0f}命中吸血", rn.onHitLifesteal));
    }
    if (!rn.onHitBuffStr.empty()) {
        std::string bName = rn.onHitBuffStr;
        if (const auto* bp = db.getBuffById(ProtoId(rn.onHitBuffStr))) bName = db.stringTable().lookup(bp->nameKey);
        parts.push_back(std::format("命中触发{}", bName));
    }
    if (!rn.procSelfBuffStr.empty()) {
        std::string bName = rn.procSelfBuffStr;
        if (const auto* bp = db.getBuffById(ProtoId(rn.procSelfBuffStr))) bName = db.stringTable().lookup(bp->nameKey);
        const float pct = (rn.procChance > 0.0f ? rn.procChance : 1.0f) * 100.0f;
        parts.push_back(std::format("{:.0f}%触发{}", pct, bName));
    }
    if (parts.empty()) return "特殊符文强化";
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out += " · ";
        out += parts[i];
    }
    return out;
}

std::string FormatSetTier2(const BakedSetProto& sp) {
    std::vector<std::string> p;
    if (sp.pieces2Hp > 0.01f)      p.push_back(std::format("最大生命 +{:.0f}", sp.pieces2Hp));
    if (sp.pieces2Armor > 0.01f)   p.push_back(std::format("护甲 +{:.0f}", sp.pieces2Armor));
    if (sp.pieces2Crit > 0.001f)   p.push_back(std::format("致命一击 +{:.1f}%", sp.pieces2Crit * 100.0f));
    if (sp.pieces2AspdPct > 0.001f)p.push_back(std::format("攻速 +{:.0f}%", sp.pieces2AspdPct * 100.0f));
    if (sp.pieces2AttackPower > 0.01f) p.push_back(std::format("攻强 +{:.0f}", sp.pieces2AttackPower));
    if (sp.pieces2SpellDamage > 0.01f) p.push_back(std::format("法伤 +{:.0f}", sp.pieces2SpellDamage));
    if (sp.pieces2Hit > 0.001f)      p.push_back(std::format("物理命中 +{:.1f}%", sp.pieces2Hit * 100.0f));
    if (sp.pieces2SpellHit > 0.001f) p.push_back(std::format("法术命中 +{:.1f}%", sp.pieces2SpellHit * 100.0f));
    if (sp.pieces2Haste > 0.001f)    p.push_back(std::format("全能急速 +{:.0f}%", sp.pieces2Haste * 100.0f));
    if (sp.pieces2SpellHaste > 0.001f) p.push_back(std::format("法术急速 +{:.0f}%", sp.pieces2SpellHaste * 100.0f));
    if (sp.pieces2Resilience > 0.001f) p.push_back(std::format("PvP韧性 +{:.1f}%", sp.pieces2Resilience * 100.0f));
    std::string out;
    for (std::size_t i = 0; i < p.size(); ++i) {
        if (i > 0) out += "，";
        out += p[i];
    }
    return out.empty() ? "基础战斗属性提升" : out;
}

std::string FormatSetTier4(const BakedSetProto& sp) {
    std::vector<std::string> p;
    if (sp.pieces4DmgPct > 0.001f)   p.push_back(std::format("全伤害 +{:.0f}%", sp.pieces4DmgPct * 100.0f));
    if (sp.pieces4SpeedPct > 0.001f) p.push_back(std::format("移速 +{:.0f}%", sp.pieces4SpeedPct * 100.0f));
    if (sp.pieces4MagicRes > 0.001f) p.push_back(std::format("魔法抗性 +{:.0f}%", sp.pieces4MagicRes * 100.0f));
    if (sp.pieces4HpRegen > 0.01f)   p.push_back(std::format("生命回复 +{:.1f}/秒", sp.pieces4HpRegen));
    if (sp.pieces4AttackPower > 0.01f) p.push_back(std::format("攻强 +{:.0f}", sp.pieces4AttackPower));
    if (sp.pieces4SpellDamage > 0.01f) p.push_back(std::format("法伤 +{:.0f}", sp.pieces4SpellDamage));
    if (sp.pieces4CritDamage > 0.001f) p.push_back(std::format("暴击伤害 +{:.0f}%", sp.pieces4CritDamage * 100.0f));
    if (sp.pieces4Hit > 0.001f)      p.push_back(std::format("物理命中 +{:.1f}%", sp.pieces4Hit * 100.0f));
    if (sp.pieces4SpellHit > 0.001f) p.push_back(std::format("法术命中 +{:.1f}%", sp.pieces4SpellHit * 100.0f));
    if (sp.pieces4Haste > 0.001f)    p.push_back(std::format("全能急速 +{:.0f}%", sp.pieces4Haste * 100.0f));
    if (sp.pieces4SpellHaste > 0.001f) p.push_back(std::format("法术急速 +{:.0f}%", sp.pieces4SpellHaste * 100.0f));
    if (sp.pieces4Resilience > 0.001f) p.push_back(std::format("PvP韧性 +{:.1f}%", sp.pieces4Resilience * 100.0f));
    std::string out;
    for (std::size_t i = 0; i < p.size(); ++i) {
        if (i > 0) out += "，";
        out += p[i];
    }
    return out.empty() ? "终极套装威能激活" : out;
}

bool HasSetTier6(const BakedSetProto& sp) noexcept {
    return sp.pieces6Hp != 0.0f || sp.pieces6Armor != 0.0f || sp.pieces6Crit != 0.0f ||
           sp.pieces6AspdPct != 0.0f || sp.pieces6DmgPct != 0.0f || sp.pieces6SpeedPct != 0.0f ||
           sp.pieces6MagicRes != 0.0f || sp.pieces6HpRegen != 0.0f || sp.pieces6Str != 0.0f ||
           sp.pieces6Agi != 0.0f || sp.pieces6Int != 0.0f || sp.pieces6Sta != 0.0f || sp.pieces6Spi != 0.0f ||
           sp.pieces6Hit != 0.0f || sp.pieces6SpellHit != 0.0f ||
           sp.pieces6AttackPower != 0.0f || sp.pieces6SpellDamage != 0.0f ||
           sp.pieces6CritDamage != 0.0f || sp.pieces6Resilience != 0.0f;
}

std::string FormatSetTier6(const BakedSetProto& sp) {
    std::vector<std::string> p;
    if (sp.pieces6Hp > 0.01f)       p.push_back(std::format("最大生命 +{:.0f}", sp.pieces6Hp));
    if (sp.pieces6Armor > 0.01f)    p.push_back(std::format("护甲 +{:.0f}", sp.pieces6Armor));
    if (sp.pieces6Crit > 0.001f)    p.push_back(std::format("致命一击 +{:.1f}%", sp.pieces6Crit * 100.0f));
    if (sp.pieces6AspdPct > 0.001f) p.push_back(std::format("攻速 +{:.0f}%", sp.pieces6AspdPct * 100.0f));
    if (sp.pieces6DmgPct > 0.001f)  p.push_back(std::format("全伤害 +{:.0f}%", sp.pieces6DmgPct * 100.0f));
    if (sp.pieces6SpeedPct > 0.001f) p.push_back(std::format("移速 +{:.0f}%", sp.pieces6SpeedPct * 100.0f));
    if (sp.pieces6MagicRes > 0.001f) p.push_back(std::format("魔法抗性 +{:.0f}%", sp.pieces6MagicRes * 100.0f));
    if (sp.pieces6HpRegen > 0.01f)  p.push_back(std::format("生命回复 +{:.1f}/秒", sp.pieces6HpRegen));
    if (sp.pieces6Str > 0.01f)      p.push_back(std::format("力量 +{:.0f}", sp.pieces6Str));
    if (sp.pieces6Agi > 0.01f)      p.push_back(std::format("敏捷 +{:.0f}", sp.pieces6Agi));
    if (sp.pieces6Int > 0.01f)      p.push_back(std::format("智力 +{:.0f}", sp.pieces6Int));
    if (sp.pieces6Sta > 0.01f)      p.push_back(std::format("耐力 +{:.0f}", sp.pieces6Sta));
    if (sp.pieces6Spi > 0.01f)      p.push_back(std::format("精神 +{:.0f}", sp.pieces6Spi));
    if (sp.pieces6AttackPower > 0.01f) p.push_back(std::format("攻强 +{:.0f}", sp.pieces6AttackPower));
    if (sp.pieces6SpellDamage > 0.01f) p.push_back(std::format("法伤 +{:.0f}", sp.pieces6SpellDamage));
    if (sp.pieces6CritDamage > 0.001f) p.push_back(std::format("暴击伤害 +{:.0f}%", sp.pieces6CritDamage * 100.0f));
    if (sp.pieces6Hit > 0.001f)      p.push_back(std::format("物理命中 +{:.1f}%", sp.pieces6Hit * 100.0f));
    if (sp.pieces6SpellHit > 0.001f) p.push_back(std::format("法术命中 +{:.1f}%", sp.pieces6SpellHit * 100.0f));
    if (sp.pieces6Haste > 0.001f)    p.push_back(std::format("全能急速 +{:.0f}%", sp.pieces6Haste * 100.0f));
    if (sp.pieces6SpellHaste > 0.001f) p.push_back(std::format("法术急速 +{:.0f}%", sp.pieces6SpellHaste * 100.0f));
    if (sp.pieces6Resilience > 0.001f) p.push_back(std::format("PvP韧性 +{:.1f}%", sp.pieces6Resilience * 100.0f));
    std::string out;
    for (std::size_t i = 0; i < p.size(); ++i) {
        if (i > 0) out += "，";
        out += p[i];
    }
    return out.empty() ? "六件套终极觉醒" : out;
}

struct UnifiedItemCard {
    std::string itemId;
    std::string displayName;
    ItemRarity rarity = ItemRarity::Common;
    int32_t itemLevel = 10;
    int32_t reqHeroLevel = 0;
    EquipSlot equipSlot = EquipSlot::None;
    ArmorClass armorClass = ArmorClass::None;
    WeaponHandedness handedness = WeaponHandedness::None;
    float weaponMinDmg = 0.0f;
    float weaponMaxDmg = 0.0f;
    float weaponDmgScale = 1.0f;
    float weaponAspd = 0.0f;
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
    WeaponType weaponType = WeaponType::None;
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
    float healPctOnUse = 0.0f;
    float manaPctOnUse = 0.0f;
    float useCooldownSec = 0.0f;
    int32_t addRuneSocket = 0;
    int32_t runeSockets = 0;
    std::array<std::string, kRuneSocketCap> runes{};
    int32_t charges = 0;
    int32_t goldCost = 0;
    std::string setId;
    std::string setName;
    std::string bindType; // "" = 无绑定, "bop" = 拾取绑定, "boe" = 装备绑定
    bool bound = false;
    std::string enchantId;
    std::string enchantName;
    Color4 enchantGlow{1.0f, 0.55f, 0.2f, 1.0f};
    std::vector<RolledAffix> affixes;

    float weaponDps() const noexcept {
        if (weaponMaxDmg <= 0.01f || weaponAspd <= 0.01f) return 0.0f;
        return 0.5f * (weaponMinDmg + weaponMaxDmg) / weaponAspd;
    }
};

UnifiedItemCard FromItemSlot(const ItemSlotView& s) {
    UnifiedItemCard c;
    c.itemId = s.itemId;
    c.displayName = s.displayName;
    c.rarity = s.rarity;
    c.itemLevel = s.itemLevel;
    c.reqHeroLevel = s.reqHeroLevel;
    c.equipSlot = s.equipSlot;
    c.armorClass = s.armorClass;
    c.handedness = s.handedness;
    c.weaponType = s.weaponType;
    c.weaponMinDmg = s.weaponMinDmg;
    c.weaponMaxDmg = s.weaponMaxDmg;
    c.weaponDmgScale = s.weaponDmgScale;
    c.weaponAspd = s.weaponAspd;
    c.weaponRangeBonus = s.weaponRangeBonus;
    c.blockChance = s.blockChance;
    c.blockValue = s.blockValue;
    c.bonusHp = s.bonusHp;
    c.bonusMana = s.bonusMana;
    c.bonusStr = s.bonusStr;
    c.bonusAgi = s.bonusAgi;
    c.bonusInt = s.bonusInt;
    c.bonusSta = s.bonusSta;
    c.bonusSpi = s.bonusSpi;
    c.bonusDamage = s.bonusDamage;
    c.bonusAttackPower = s.bonusAttackPower;
    c.bonusSpellDamage = s.bonusSpellDamage;
    c.bonusArmor = s.bonusArmor;
    c.bonusSpeedPct = s.bonusSpeedPct;
    c.bonusAspdPct = s.bonusAspdPct;
    c.bonusSpellHaste = s.bonusSpellHaste;
    c.bonusMeleeHaste = s.bonusMeleeHaste;
    c.bonusRangedHaste = s.bonusRangedHaste;
    c.bonusHaste = s.bonusHaste;
    c.bonusWeaponSkillType = s.bonusWeaponSkillType;
    c.bonusWeaponSkill = s.bonusWeaponSkill;
    c.grantAbilityId = s.grantAbilityId;
    c.grantAbilityName = s.grantAbilityName;
    c.bonusCrit = s.bonusCrit;
    c.bonusCritDamage = s.bonusCritDamage;
    c.bonusHit = s.bonusHit;
    c.bonusSpellHit = s.bonusSpellHit;
    c.bonusDodge = s.bonusDodge;
    c.bonusMagicResist = s.bonusMagicResist;
    c.bonusResilience = s.bonusResilience;
    c.healOnUse = s.healOnUse;
    c.manaOnUse = s.manaOnUse;
    c.healPctOnUse = s.healPctOnUse;
    c.manaPctOnUse = s.manaPctOnUse;
    c.useCooldownSec = s.useCooldownSec;
    c.addRuneSocket = s.addRuneSocket;
    c.runeSockets = s.runeSockets;
    c.runes = s.runes;
    c.charges = s.charges;
    c.goldCost = s.goldCost;
    c.setId = s.setId;
    c.setName = s.setName;
    c.bindType = s.bindType;
    c.bound = s.bound;
    c.affixes = s.affixes;
    return c;
}

UnifiedItemCard FromEquipSlot(const EquipSlotView& e) {
    UnifiedItemCard c;
    c.itemId = e.itemId;
    c.displayName = e.displayName;
    c.rarity = e.rarity;
    c.itemLevel = e.itemLevel;
    c.reqHeroLevel = e.reqHeroLevel;
    c.equipSlot = e.slot;
    c.armorClass = e.armorClass;
    c.handedness = e.handedness;
    c.weaponType = e.weaponType;
    c.weaponMinDmg = e.weaponMinDmg;
    c.weaponMaxDmg = e.weaponMaxDmg;
    c.weaponDmgScale = e.weaponDmgScale;
    c.weaponAspd = e.weaponAspd;
    c.weaponRangeBonus = e.weaponRangeBonus;
    c.blockChance = e.blockChance;
    c.blockValue = e.blockValue;
    c.bonusHp = e.bonusHp;
    c.bonusMana = e.bonusMana;
    c.bonusStr = e.bonusStr;
    c.bonusAgi = e.bonusAgi;
    c.bonusInt = e.bonusInt;
    c.bonusSta = e.bonusSta;
    c.bonusSpi = e.bonusSpi;
    c.bonusDamage = e.bonusDamage;
    c.bonusAttackPower = e.bonusAttackPower;
    c.bonusSpellDamage = e.bonusSpellDamage;
    c.bonusArmor = e.bonusArmor;
    c.bonusSpeedPct = e.bonusSpeedPct;
    c.bonusAspdPct = e.bonusAspdPct;
    c.bonusSpellHaste = e.bonusSpellHaste;
    c.bonusMeleeHaste = e.bonusMeleeHaste;
    c.bonusRangedHaste = e.bonusRangedHaste;
    c.bonusHaste = e.bonusHaste;
    c.bonusWeaponSkillType = e.bonusWeaponSkillType;
    c.bonusWeaponSkill = e.bonusWeaponSkill;
    c.grantAbilityId = e.grantAbilityId;
    c.grantAbilityName = e.grantAbilityName;
    c.bonusCrit = e.bonusCrit;
    c.bonusCritDamage = e.bonusCritDamage;
    c.bonusHit = e.bonusHit;
    c.bonusSpellHit = e.bonusSpellHit;
    c.bonusDodge = e.bonusDodge;
    c.bonusMagicResist = e.bonusMagicResist;
    c.bonusResilience = e.bonusResilience;
    c.goldCost = e.goldCost;
    c.setId = e.setId;
    c.setName = e.setName;
    c.bindType = e.bindType;
    c.bound = e.bound;
    c.enchantId = e.enchantId;
    c.enchantName = e.enchantName;
    c.enchantGlow = e.enchantGlow;
    c.runeSockets = e.runeSockets;
    c.runes = e.runes;
    c.affixes = e.affixes;
    return c;
}

int32_t FindEquippedSetCount(const UnitInspectorView& hero, std::string_view setId) {
    for (const auto& s : hero.activeSets) {
        if (s.setId == setId) return s.equippedCount;
    }
    return 0;
}

void DrawUnifiedItemCardBody(const UnifiedItemCard& c,
                             const UnitInspectorView& hero,
                             const BakedObjectDB& db,
                             SceneRenderer& renderer,
                             const char* headerBadge,
                             float cardWidth) {
    ImGui::BeginGroup();
    if (headerBadge && headerBadge[0] != '\0') {
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.28f, 1.0f), "%s", headerBadge);
    }

    // Header row: HD Icon + Name + Rarity & iLvl
    auto iconTex = renderer.getHdItemIconTexture(c.itemId);
    const float icSz = 34.0f;
    ImVec2 icP0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(icP0, {icP0.x + icSz, icP0.y + icSz}, IM_COL32(14, 12, 11, 245), 4.0f);
    if (iconTex) {
        dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(iconTex)),
                            {icP0.x + 2.0f, icP0.y + 2.0f}, {icP0.x + icSz - 2.0f, icP0.y + icSz - 2.0f},
                            {0, 0}, {1, 1}, IM_COL32_WHITE, 3.0f);
    }
    dl->AddRect(icP0, {icP0.x + icSz, icP0.y + icSz}, RarityU32(c.rarity, 255), 4.0f, 0, 1.8f);
    ImGui::Dummy(ImVec2(icSz, icSz));
    ImGui::SameLine(0.0f, 8.0f);

    ImGui::BeginGroup();
    ImGui::TextColored(RarityVec4(c.rarity), "%s", c.displayName.c_str());
    ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.24f, 1.0f), "物品等级 %d", c.itemLevel);
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::TextColored(RarityVec4(c.rarity), "[%s]", ItemRarityNameZh(c.rarity));
    ImGui::EndGroup();

    // Slot & ArmorClass / Handedness row
    const char* leftType = (c.equipSlot != EquipSlot::None) ? EquipSlotNameZh(c.equipSlot) : "消耗品";
    std::string rightType;
    bool armorIncompatible = false;
    if (c.handedness != WeaponHandedness::None) {
        if (c.weaponType != WeaponType::None) {
            rightType = std::format("{} · {}", HandednessNameZh(c.handedness), WeaponTypeNameZh(c.weaponType));
        } else {
            rightType = HandednessNameZh(c.handedness);
        }
    } else if (c.armorClass != ArmorClass::None) {
        rightType = ArmorClassNameZh(c.armorClass);
        armorIncompatible = !CanClassWearArmor(hero.heroClass, c.armorClass);
    }
    ImGui::TextColored(ImVec4(0.92f, 0.90f, 0.82f, 1.0f), "%s", leftType);
    if (!rightType.empty()) {
        float rtW = ImGui::CalcTextSize(rightType.c_str()).x;
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 10.0f, cardWidth - rtW - 6.0f));
        ImGui::TextColored(armorIncompatible ? ImVec4(1.0f, 0.28f, 0.24f, 1.0f) : ImVec4(0.86f, 0.84f, 0.78f, 1.0f),
                           "%s", rightType.c_str());
    }
    if (armorIncompatible) {
        ImGui::TextColored(ImVec4(1.0f, 0.30f, 0.26f, 1.0f), "需要护甲精通: %s (当前最高: %s)",
                           ArmorClassNameZh(c.armorClass), ArmorClassNameZh(HeroClassMaxArmor(hero.heroClass)));
    }
    if (c.equipSlot != EquipSlot::None && c.reqHeroLevel > 1) {
        const bool lvOk = !hero.isHero || hero.heroLevel >= c.reqHeroLevel;
        ImGui::TextColored(lvOk ? ImVec4(0.86f, 0.84f, 0.74f, 1.0f) : ImVec4(1.0f, 0.28f, 0.24f, 1.0f),
                           "需要等级 Lv.%d%s", c.reqHeroLevel,
                           lvOk ? "" : " (等级不足)");
    }
    if (!c.bindType.empty()) {
        const char* bindText = (c.bindType == "bop") ? "拾取绑定"
                             : (c.bound ? "已绑定（装备绑定）" : "装备绑定");
        ImGui::TextColored(ImVec4(0.76f, 0.76f, 0.70f, 1.0f), "%s", bindText);
    }

    // Weapon Damage & DPS
    if (c.weaponMaxDmg > 0.01f) {
        std::string dmgStr = std::format("{:.0f} - {:.0f} 伤害", c.weaponMinDmg, c.weaponMaxDmg);
        ImGui::TextColored(ImVec4(0.96f, 0.96f, 0.94f, 1.0f), "%s", dmgStr.c_str());
        if (c.weaponAspd > 0.01f) {
            std::string spdStr = std::format("攻速 {:.2f}秒/次", c.weaponAspd);
            float sw = ImGui::CalcTextSize(spdStr.c_str()).x;
            ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 10.0f, cardWidth - sw - 6.0f));
            ImGui::TextColored(ImVec4(0.88f, 0.88f, 0.84f, 1.0f), "%s", spdStr.c_str());
            ImGui::TextColored(ImVec4(0.94f, 0.84f, 0.45f, 1.0f), "(每秒伤害 %.1f)", c.weaponDps());
        }
        if (c.weaponDmgScale > 0.0f) {
            const float wq = WeaponDamageRollQuality(c.weaponDmgScale);
            ImGui::TextColored(wq >= 0.85f ? ImVec4(1.0f, 0.80f, 0.28f, 1.0f) : ImVec4(0.66f, 0.82f, 0.98f, 1.0f),
                               "武器伤害 roll: %.0f%% (85%%~115%% · 品质 %.0f%%)",
                               c.weaponDmgScale * 100.0f, wq * 100.0f);
        }
    }
    if (c.bonusArmor > 0.01f) {
        ImGui::TextColored(ImVec4(0.96f, 0.96f, 0.94f, 1.0f), "%.0f 点护甲", c.bonusArmor);
    }
    if (c.blockChance > 0.001f || c.blockValue > 0.01f) {
        ImGui::TextColored(ImVec4(0.96f, 0.96f, 0.94f, 1.0f), "格挡几率 +%.0f%%  (格挡值 %.0f)",
                           c.blockChance * 100.0f, c.blockValue);
    }

    // White primary / Green secondary stat lines (authentic WoW coloring)
    const ImVec4 whiteStat(0.95f, 0.95f, 0.92f, 1.0f);
    const ImVec4 greenStat(0.18f, 0.96f, 0.28f, 1.0f);
    if (c.bonusSta > 0.01f) ImGui::TextColored(whiteStat, "+%.0f 耐力", c.bonusSta);
    if (c.bonusStr > 0.01f) ImGui::TextColored(whiteStat, "+%.0f 力量", c.bonusStr);
    if (c.bonusAgi > 0.01f) ImGui::TextColored(whiteStat, "+%.0f 敏捷", c.bonusAgi);
    if (c.bonusInt > 0.01f) ImGui::TextColored(whiteStat, "+%.0f 智力", c.bonusInt);
    if (c.bonusSpi > 0.01f) ImGui::TextColored(whiteStat, "+%.0f 精神", c.bonusSpi);

    if (c.bonusHp > 0.01f)          ImGui::TextColored(greenStat, "装备: 最大生命值提高 %.0f 点。", c.bonusHp);
    if (c.bonusMana > 0.01f)        ImGui::TextColored(greenStat, "装备: 最大法力值提高 %.0f 点。", c.bonusMana);
    if (c.bonusDamage > 0.01f)      ImGui::TextColored(greenStat, "装备: 攻击伤害提高 %.0f 点。", c.bonusDamage);
    if (c.bonusAttackPower > 0.01f) ImGui::TextColored(greenStat, "装备: 攻击强度提高 %.0f 点。", c.bonusAttackPower);
    if (c.bonusSpellDamage > 0.01f) ImGui::TextColored(greenStat, "装备: 法术伤害提高 %.0f 点 (治疗效果 +%.0f)。", c.bonusSpellDamage, c.bonusSpellDamage * 2.0f);
    if (c.bonusCrit > 0.001f)       ImGui::TextColored(greenStat, "装备: 致命一击几率提高 %.1f%%。", c.bonusCrit * 100.0f);
    if (c.bonusCritDamage > 0.001f) ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.24f, 1.0f), "装备: 暴击伤害倍率提高 +%.0f%%。", c.bonusCritDamage * 100.0f);
    if (c.bonusHit > 0.001f)        ImGui::TextColored(greenStat, "装备: 物理命中率提高 %.1f%%。", c.bonusHit * 100.0f);
    if (c.bonusSpellHit > 0.001f)   ImGui::TextColored(greenStat, "装备: 法术命中率提高 %.1f%%。", c.bonusSpellHit * 100.0f);
    if (c.bonusDodge > 0.001f)      ImGui::TextColored(greenStat, "装备: 闪避几率提高 %.1f%%。", c.bonusDodge * 100.0f);
    if (c.bonusAspdPct > 0.001f)    ImGui::TextColored(greenStat, "装备: 攻击速度提高 %.0f%%。", c.bonusAspdPct * 100.0f);
    if (c.bonusSpellHaste > 0.001f) ImGui::TextColored(greenStat, "装备: 法术急速提高 %.0f%%。", c.bonusSpellHaste * 100.0f);
    if (c.bonusMeleeHaste > 0.001f) ImGui::TextColored(greenStat, "装备: 近战急速提高 %.0f%%。", c.bonusMeleeHaste * 100.0f);
    if (c.bonusRangedHaste > 0.001f)ImGui::TextColored(greenStat, "装备: 远程急速提高 %.0f%%。", c.bonusRangedHaste * 100.0f);
    if (c.bonusHaste > 0.001f)      ImGui::TextColored(greenStat, "装备: 全能急速提高 %.0f%%（法术/近战/远程）。", c.bonusHaste * 100.0f);
    if (c.bonusWeaponSkill > 0) {
        if (c.bonusWeaponSkillType != WeaponType::None) {
            ImGui::TextColored(greenStat, "装备: %s武器技能提高 %d 点。", WeaponTypeNameZh(c.bonusWeaponSkillType), c.bonusWeaponSkill);
        } else {
            ImGui::TextColored(greenStat, "装备: 全武器技能提高 %d 点。", c.bonusWeaponSkill);
        }
    }
    if (!c.grantAbilityId.empty()) {
        std::string abTitle = !c.grantAbilityName.empty() ? c.grantAbilityName : c.grantAbilityId;
        ImGui::TextColored(ImVec4(1.0f, 0.80f, 0.30f, 1.0f), "装备解锁武器技能: [%s]", abTitle.c_str());
    }
    if (c.bonusSpeedPct > 0.001f)   ImGui::TextColored(greenStat, "装备: 移动速度提高 %.0f%%。", c.bonusSpeedPct * 100.0f);
    if (c.bonusMagicResist > 0.001f)ImGui::TextColored(greenStat, "装备: 全魔法抗性提高 %.0f%%。", c.bonusMagicResist * 100.0f);
    if (c.bonusResilience > 0.001f) ImGui::TextColored(ImVec4(0.98f, 0.72f, 0.34f, 1.0f), "装备: PvP 韧性提高 %.1f%%（降低玩家对你造成的伤害）。", c.bonusResilience * 100.0f);
    if (c.weaponRangeBonus > 0.01f) ImGui::TextColored(greenStat, "装备: 攻击射程延长 %.1f 码。", c.weaponRangeBonus);

    // 随机词缀明细（上方主属性/绿字为模板+词缀合计，这里展示每条 roll 区间和完美度）
    if (!c.affixes.empty()) {
        ImGui::Spacing();
        const float q = ItemAffixesQuality(c.affixes);
        ImVec4 rpCol = (q >= 0.85f) ? ImVec4(1.0f, 0.78f, 0.25f, 1.0f)
                       : (q >= 0.5f) ? ImVec4(0.32f, 0.92f, 0.86f, 1.0f)
                                     : ImVec4(0.62f, 0.82f, 0.98f, 1.0f);
        ImGui::TextColored(rpCol, "◆ 随机词缀 · 完美度 %.0f%%", q * 100.0f);
        for (const auto& a : c.affixes) {
            ImGui::TextColored(ImVec4(0.24f, 0.94f, 0.88f, 1.0f), "  %s", FormatRolledAffixValue(a).c_str());
            const std::string range = FormatRolledAffixRange(a);
            const float rw = ImGui::CalcTextSize(range.c_str()).x;
            ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 6.0f, cardWidth - rw - 8.0f));
            ImGui::TextColored(ImVec4(0.66f, 0.78f, 0.92f, 0.95f), "%s", range.c_str());
        }
    }

    // Consumable use effect (flat + percentage restore, v48)
    const bool hasHealUse = c.healOnUse > 0.01f || c.healPctOnUse > 0.001f;
    const bool hasManaUse = c.manaOnUse > 0.01f || c.manaPctOnUse > 0.001f;
    if (hasHealUse || hasManaUse) {
        std::string eff = "使用: 立即恢复 ";
        if (hasHealUse && hasManaUse) {
            eff += (c.healPctOnUse > 0.001f) ? std::format("{:.0f}% 最大生命值", c.healPctOnUse * 100.0f)
                                             : std::format("{:.0f} 点生命值", c.healOnUse);
            eff += " 与 ";
            eff += (c.manaPctOnUse > 0.001f) ? std::format("{:.0f}% 最大{}", c.manaPctOnUse * 100.0f, ResourceTypeNameZh(hero.resourceType))
                                             : std::format("{:.0f} 点{}", c.manaOnUse, ResourceTypeNameZh(hero.resourceType));
        } else if (hasHealUse) {
            eff += (c.healPctOnUse > 0.001f) ? std::format("{:.0f}% 最大生命值", c.healPctOnUse * 100.0f)
                                             : std::format("{:.0f} 点生命值", c.healOnUse);
        } else {
            eff += (c.manaPctOnUse > 0.001f) ? std::format("{:.0f}% 最大{}", c.manaPctOnUse * 100.0f, ResourceTypeNameZh(hero.resourceType))
                                             : std::format("{:.0f} 点{}", c.manaOnUse, ResourceTypeNameZh(hero.resourceType));
        }
        eff += "。";
        ImGui::TextColored(greenStat, "%s", eff.c_str());
        if (c.useCooldownSec > 0.01f) {
            ImGui::TextColored(ImVec4(0.62f, 0.80f, 1.0f, 1.0f), "冷却时间: %.0f 秒（药水共享冷却）", c.useCooldownSec);
        }
        if (c.charges > 0) {
            ImGui::TextColored(ImVec4(0.86f, 0.84f, 0.72f, 1.0f), "剩余使用次数: %d", c.charges);
        }
    }

    if (c.addRuneSocket > 0) {
        ImGui::TextColored(greenStat, "使用: 给一件已穿戴的传奇或神话装备增加 %d 个宝石孔（上限 %d 孔）。", c.addRuneSocket, static_cast<int>(kRuneSocketCap));
        ImGui::TextDisabled("在背包中左键点击该物品选择目标装备，使用后消耗。");
    }
    if (c.runeSockets > 0) {
        ImGui::Spacing();
        ImDrawList* rdl = ImGui::GetWindowDrawList();
        const float lineH = ImGui::GetTextLineHeight();
        for (int32_t i = 0; i < c.runeSockets && i < static_cast<int32_t>(c.runes.size()); ++i) {
            const std::string& rid = c.runes[static_cast<std::size_t>(i)];
            const ImVec2 dotP = ImGui::GetCursorScreenPos();
            const ImVec2 ctr{dotP.x + 5.5f, dotP.y + lineH * 0.5f};
            if (rid.empty()) {
                rdl->AddCircleFilled(ctr, 4.2f, IM_COL32(20, 22, 28, 230), 12);
                rdl->AddCircle(ctr, 4.2f, IM_COL32(168, 176, 194, 235), 12, 1.3f);
                ImGui::Dummy(ImVec2(12.0f, lineH));
                ImGui::SameLine(0.0f, 4.0f);
                ImGui::TextColored(ImVec4(0.76f, 0.79f, 0.86f, 1.0f), "空宝石孔");
            } else if (const auto* rn = db.getRuneById(ProtoId(rid))) {
                const ImU32 gCol = RuneGemColorU32(rn->idStr, rn->runeType);
                rdl->AddCircleFilled(ctr, 4.6f, IM_COL32(14, 12, 18, 240), 12);
                rdl->AddCircleFilled(ctr, 3.6f, gCol, 12);
                rdl->AddCircle(ctr, 4.6f, IM_COL32(252, 236, 178, 230), 12, 1.0f);
                ImGui::Dummy(ImVec2(12.0f, lineH));
                ImGui::SameLine(0.0f, 4.0f);
                ImGui::TextColored(ImVec4(0.86f, 0.66f, 1.0f, 1.0f), "[符文] %s",
                                   db.stringTable().lookup(rn->nameKey).c_str());
                const std::string rSum = FormatRuneBonusSummary(*rn, db);
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cardWidth);
                ImGui::TextColored(greenStat, "   %s", rSum.c_str());
                ImGui::PopTextWrapPos();
            } else {
                rdl->AddCircleFilled(ctr, 4.2f, IM_COL32(198, 146, 252, 255), 12);
                ImGui::Dummy(ImVec2(12.0f, lineH));
                ImGui::SameLine(0.0f, 4.0f);
                ImGui::TextColored(ImVec4(0.86f, 0.66f, 1.0f, 1.0f), "[符文] %s", rid.c_str());
            }
        }
    }

    // Enchantment details
    if (!c.enchantId.empty()) {
        ImGui::Spacing();
        const BakedEnchantProto* en = db.getEnchantById(ProtoId(c.enchantId));
        ImVec4 eCol(std::clamp(c.enchantGlow.r * 0.7f + 0.3f, 0.25f, 1.0f),
                    std::clamp(c.enchantGlow.g * 0.7f + 0.3f, 0.45f, 1.0f),
                    std::clamp(c.enchantGlow.b * 0.7f + 0.2f, 0.20f, 1.0f), 1.0f);
        ImGui::TextColored(eCol, "[附魔] %s", c.enchantName.c_str());
        if (en) {
            std::string sum = FormatEnchantBonusSummary(*en);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cardWidth);
            ImGui::TextColored(greenStat, "   %s", sum.c_str());
            ImGui::PopTextWrapPos();
        }
    }

    // Set bonus block
    if (!c.setId.empty()) {
        if (const BakedSetProto* sp = db.getSetById(ProtoId(c.setId))) {
            ImGui::Spacing();
            int32_t eqCnt = FindEquippedSetCount(hero, c.setId);
            std::string sName = c.setName.empty() ? db.stringTable().lookup(sp->nameKey) : c.setName;
            ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.28f, 1.0f), "%s (%d/%d)", sName.c_str(), eqCnt, HasSetTier6(*sp) ? 6 : 4);
            ImVec4 t2Col = (eqCnt >= 2) ? greenStat : ImVec4(0.55f, 0.54f, 0.50f, 1.0f);
            ImVec4 t4Col = (eqCnt >= 4) ? greenStat : ImVec4(0.55f, 0.54f, 0.50f, 1.0f);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cardWidth);
            ImGui::TextColored(t2Col, "(2) 套装: %s", FormatSetTier2(*sp).c_str());
            ImGui::TextColored(t4Col, "(4) 套装: %s", FormatSetTier4(*sp).c_str());
            if (HasSetTier6(*sp)) ImGui::TextColored(eqCnt >= 6 ? greenStat : ImVec4(0.55f, 0.54f, 0.50f, 1.0f), "(6) 套装: %s", FormatSetTier6(*sp).c_str());
            ImGui::PopTextWrapPos();
        }
    }

    if (c.goldCost > 0) {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.28f, 0.92f), "出售价格: %d 金币", std::max(1, c.goldCost / 2));
    }
    ImGui::EndGroup();
}

void DrawCompareDeltas(const UnifiedItemCard& cand, const UnifiedItemCard& eq, const EquipSlotView* extraRemovedOffHand) {
    auto sumVal = [&](auto getter) -> float {
        float base = getter(eq);
        if (extraRemovedOffHand && extraRemovedOffHand->occupied) {
            UnifiedItemCard oh = FromEquipSlot(*extraRemovedOffHand);
            base += getter(oh);
        }
        return getter(cand) - base;
    };

    ImGui::Separator();
    ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.30f, 1.0f), "穿戴后属性变化:");
    if (extraRemovedOffHand && extraRemovedOffHand->occupied) {
        ImGui::TextColored(ImVec4(1.0f, 0.68f, 0.25f, 1.0f), "注: 双手武器将同时卸下副手[%s]",
                           extraRemovedOffHand->displayName.c_str());
    }

    int shown = 0;
    auto emitDelta = [&](const char* label, float delta, bool isPct = false, bool oneDec = false) {
        if (std::abs(delta) < (isPct ? 0.0005f : 0.05f)) return;
        ++shown;
        bool pos = delta > 0.0f;
        ImVec4 col = pos ? ImVec4(0.20f, 0.98f, 0.36f, 1.0f) : ImVec4(1.0f, 0.32f, 0.28f, 1.0f);
        const char* arrow = pos ? "▲" : "▼";
        if (isPct) {
            ImGui::TextColored(col, "  %+.1f%% %s %s", delta * 100.0f, label, arrow);
        } else if (oneDec) {
            ImGui::TextColored(col, "  %+.1f %s %s", delta, label, arrow);
        } else {
            ImGui::TextColored(col, "  %+.0f %s %s", delta, label, arrow);
        }
    };

    emitDelta("物品等级", static_cast<float>(cand.itemLevel - eq.itemLevel), false, false);
    emitDelta("武器秒伤", sumVal([](const UnifiedItemCard& x) { return x.weaponDps(); }), false, true);
    emitDelta("护甲",     sumVal([](const UnifiedItemCard& x) { return x.bonusArmor; }));
    emitDelta("最大生命", sumVal([](const UnifiedItemCard& x) { return x.bonusHp; }));
    emitDelta("最大法力", sumVal([](const UnifiedItemCard& x) { return x.bonusMana; }));
    emitDelta("耐力",     sumVal([](const UnifiedItemCard& x) { return x.bonusSta; }));
    emitDelta("力量",     sumVal([](const UnifiedItemCard& x) { return x.bonusStr; }));
    emitDelta("敏捷",     sumVal([](const UnifiedItemCard& x) { return x.bonusAgi; }));
    emitDelta("智力",     sumVal([](const UnifiedItemCard& x) { return x.bonusInt; }));
    emitDelta("精神",     sumVal([](const UnifiedItemCard& x) { return x.bonusSpi; }));
    emitDelta("攻击伤害", sumVal([](const UnifiedItemCard& x) { return x.bonusDamage; }));
    emitDelta("攻击强度", sumVal([](const UnifiedItemCard& x) { return x.bonusAttackPower; }));
    emitDelta("法术伤害", sumVal([](const UnifiedItemCard& x) { return x.bonusSpellDamage; }));
    emitDelta("致命一击", sumVal([](const UnifiedItemCard& x) { return x.bonusCrit; }), true);
    emitDelta("暴击伤害", sumVal([](const UnifiedItemCard& x) { return x.bonusCritDamage; }), true);
    emitDelta("物理命中", sumVal([](const UnifiedItemCard& x) { return x.bonusHit; }), true);
    emitDelta("法术命中", sumVal([](const UnifiedItemCard& x) { return x.bonusSpellHit; }), true);
    emitDelta("闪避几率", sumVal([](const UnifiedItemCard& x) { return x.bonusDodge; }), true);
    emitDelta("攻击速度", sumVal([](const UnifiedItemCard& x) { return x.bonusAspdPct; }), true);
    emitDelta("法术急速", sumVal([](const UnifiedItemCard& x) { return x.bonusSpellHaste + x.bonusHaste; }), true);
    emitDelta("近战急速", sumVal([](const UnifiedItemCard& x) { return x.bonusMeleeHaste + x.bonusHaste; }), true);
    emitDelta("远程急速", sumVal([](const UnifiedItemCard& x) { return x.bonusRangedHaste + x.bonusHaste; }), true);
    emitDelta("武器技能", sumVal([](const UnifiedItemCard& x) { return static_cast<float>(x.bonusWeaponSkill); }));
    emitDelta("移动速度", sumVal([](const UnifiedItemCard& x) { return x.bonusSpeedPct; }), true);
    emitDelta("魔法抗性", sumVal([](const UnifiedItemCard& x) { return x.bonusMagicResist; }), true);
    emitDelta("PvP 韧性", sumVal([](const UnifiedItemCard& x) { return x.bonusResilience; }), true);
    emitDelta("格挡几率", sumVal([](const UnifiedItemCard& x) { return x.blockChance; }), true);
    emitDelta("格挡值",   sumVal([](const UnifiedItemCard& x) { return x.blockValue; }));

    if (shown == 0) {
        ImGui::TextDisabled("  与当前装备数值一致");
    }
}

void DrawStatKeyValueRow(const char* label, const std::string& val, ImVec4 valCol, const char* tooltip = nullptr, bool highlightBg = false) {
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    float rowH = 21.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (highlightBg) {
        dl->AddRectFilled(p0, {p0.x + w, p0.y + rowH}, IM_COL32(62, 46, 18, 125), 3.0f);
    }
    ImGui::SetCursorScreenPos({p0.x + 6.0f, p0.y + 2.0f});
    ImGui::TextColored(highlightBg ? ImVec4(1.0f, 0.88f, 0.42f, 1.0f) : ImVec4(0.86f, 0.82f, 0.72f, 1.0f), "%s", label);
    float vw = ImGui::CalcTextSize(val.c_str()).x;
    ImGui::SetCursorScreenPos({p0.x + std::max(100.0f, w - vw - 8.0f), p0.y + 2.0f});
    ImGui::TextColored(valCol, "%s", val.c_str());

    ImGui::SetCursorScreenPos(p0);
    ImGui::InvisibleButton(std::format("##statrow_{}", label).c_str(), ImVec2(std::max(w, 40.0f), rowH));
    if (ImGui::IsItemHovered()) {
        dl->AddRectFilled(p0, {p0.x + w, p0.y + rowH}, IM_COL32(255, 224, 120, 26), 3.0f);
        if (tooltip && tooltip[0] != '\0') {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(290.0f);
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "%s", label);
            ImGui::Separator();
            ImGui::TextUnformatted(tooltip);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
}

} // namespace

void DrawWowEquipSlotTooltip(const EquipSlotView& eq,
                             const UnitInspectorView& hero,
                             const BakedObjectDB& db,
                             SceneRenderer& renderer) {
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.045f, 0.052f, 0.082f, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, eq.occupied ? RarityVec4(eq.rarity) : ImVec4(0.62f, 0.48f, 0.22f, 0.90f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.6f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 9.0f));
    ImGui::BeginTooltip();
    if (eq.lockedByTwoHand) {
        ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.32f, 1.0f), "副手槽位 [被双手武器占用]");
        const auto& mh = hero.equipment[static_cast<std::size_t>(EquipSlot::MainHand)];
        if (mh.occupied) {
            ImGui::TextDisabled("当前主手: %s (双手)", mh.displayName.c_str());
        }
        ImGui::TextDisabled("卸下主手双手武器后可装备副手盾牌或单手武器。");
    } else if (!eq.occupied) {
        ImGui::TextColored(ImVec4(0.92f, 0.84f, 0.56f, 1.0f), "%s槽位 <空>", EquipSlotNameZh(eq.slot));
        ImGui::TextDisabled("左键点击: 从背包快捷穿戴该部位装备");
    } else {
        UnifiedItemCard card = FromEquipSlot(eq);
        DrawUnifiedItemCardBody(card, hero, db, renderer, nullptr, 265.0f);
        if (eq.maxDurability > 0) {
            const float durPct = 100.0f * static_cast<float>(eq.durability) / static_cast<float>(eq.maxDurability);
            const ImVec4 durCol = eq.durability <= 0 ? ImVec4(1.0f, 0.30f, 0.24f, 1.0f)
                                : (durPct < 30.0f ? ImVec4(1.0f, 0.62f, 0.22f, 1.0f)
                                                  : ImVec4(0.72f, 0.92f, 0.72f, 1.0f));
            ImGui::TextColored(durCol, "耐久: %d / %d (%.0f%%)%s", eq.durability, eq.maxDurability, durPct,
                               eq.durability <= 0 ? " [已损坏 · 属性失效]" : "");
        }
        ImGui::Separator();
        ImGui::TextDisabled("左键: 快捷换装 / 附魔  |  右键: 卸下到背包");
    }
    ImGui::EndTooltip();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void DrawWowItemTooltip(const ItemSlotView& item,
                        const UnitInspectorView& hero,
                        const BakedObjectDB& db,
                        SceneRenderer& renderer,
                        int bagSlotIndex,
                        bool showCompare,
                        int actionBarKey) {
    UnifiedItemCard cand = FromItemSlot(item);
    bool hasEquippedCompare = false;
    const EquipSlotView* eqSlotPtr = nullptr;
    const EquipSlotView* extraOffHandPtr = nullptr;
    if (showCompare && item.equipSlot != EquipSlot::None) {
        std::size_t idx = static_cast<std::size_t>(item.equipSlot);
        if (item.equipSlot == EquipSlot::Ring1) {
            const auto& r1 = hero.equipment[static_cast<std::size_t>(EquipSlot::Ring1)];
            const auto& r2 = hero.equipment[static_cast<std::size_t>(EquipSlot::Ring2)];
            if (!r1.occupied) idx = static_cast<std::size_t>(EquipSlot::Ring1);
            else if (!r2.occupied) idx = static_cast<std::size_t>(EquipSlot::Ring2);
            else idx = (r1.itemLevel <= r2.itemLevel) ? static_cast<std::size_t>(EquipSlot::Ring1)
                                                     : static_cast<std::size_t>(EquipSlot::Ring2);
        } else if (item.equipSlot == EquipSlot::Ring2) {
            idx = static_cast<std::size_t>(EquipSlot::Ring2);
        }
        if (idx < hero.equipment.size()) {
            eqSlotPtr = &hero.equipment[idx];
            hasEquippedCompare = eqSlotPtr->occupied;
        }
        if (item.equipSlot == EquipSlot::MainHand && item.handedness == WeaponHandedness::TwoHand) {
            const auto& oh = hero.equipment[static_cast<std::size_t>(EquipSlot::OffHand)];
            if (oh.occupied) extraOffHandPtr = &oh;
        }
    }

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.045f, 0.052f, 0.082f, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, RarityVec4(item.rarity));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.6f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 9.0f));
    ImGui::BeginTooltip();

    if (hasEquippedCompare && eqSlotPtr) {
        if (ImGui::BeginTable("WowDualCompareTT", 2, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit)) {
            ImGui::TableSetupColumn("Candidate", ImGuiTableColumnFlags_WidthFixed, 265.0f);
            ImGui::TableSetupColumn("Equipped",  ImGuiTableColumnFlags_WidthFixed, 250.0f);
            ImGui::TableNextRow();

            ImGui::TableSetColumnIndex(0);
            DrawUnifiedItemCardBody(cand, hero, db, renderer, nullptr, 260.0f);
            ImGui::Separator();
            if (actionBarKey > 0) {
                ImGui::TextDisabled("左键: 穿戴装备 | 右键: 丢弃 | 快捷键 [%d]", actionBarKey);
            } else {
                ImGui::TextDisabled("背包 #%d · 左键: 穿戴装备 | 右键: 丢弃", bagSlotIndex + 1);
            }

            ImGui::TableSetColumnIndex(1);
            UnifiedItemCard eqCard = FromEquipSlot(*eqSlotPtr);
            DrawUnifiedItemCardBody(eqCard, hero, db, renderer, "【当前装备】", 245.0f);
            DrawCompareDeltas(cand, eqCard, extraOffHandPtr);

            ImGui::EndTable();
        }
    } else {
        DrawUnifiedItemCardBody(cand, hero, db, renderer, nullptr, 265.0f);
        if (showCompare && item.equipSlot != EquipSlot::None) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.26f, 0.94f, 0.42f, 1.0f), "[提示] 当前[%s]槽位为空，穿戴将获得全部属性",
                               EquipSlotNameZh(item.equipSlot));
        }
        ImGui::Separator();
        const char* act = (item.equipSlot != EquipSlot::None) ? "穿戴装备" : "使用物品";
        if (actionBarKey > 0) {
            ImGui::TextDisabled("左键: %s | 右键: 丢弃 | 快捷键 [%d]", act, actionBarKey);
        } else {
            ImGui::TextDisabled("背包 #%d · 左键: %s | 右键: 丢弃", bagSlotIndex + 1, act);
        }
    }

    ImGui::EndTooltip();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void UpdateWowCharacterPreview(WowCharacterSheetState& state,
                               const UnitInspectorView& hero,
                               SceneRenderer& renderer,
                               bool useHdArt,
                               float animTimeSec) {
    static constexpr AnimState kPreviewAnims[11] = {
        AnimState::Idle, AnimState::Move, AnimState::Attack, AnimState::AttackCrit, AnimState::Cast,
        AnimState::Jump, AnimState::Fall, AnimState::Land, AnimState::Strafe_L, AnimState::Strafe_R, AnimState::Backpedal
    };
    state.previewAnimIdx = std::clamp(state.previewAnimIdx, 0, 10);
    std::string_view clsKey = HeroClassKey(hero.heroClass);

    CharacterPreviewParams cp;
    cp.modelKind = hero.modelKind.empty() ? std::string(clsKey) : hero.modelKind;
    cp.protoId = hero.protoId;
    cp.tint = hero.tint;
    cp.anim = kPreviewAnims[state.previewAnimIdx];
    cp.animPhaseSec = animTimeSec;
    cp.yawRad = state.previewYaw;
    cp.zoom = state.previewZoom;
    cp.useHdArt = useHdArt;
    cp.isHero = hero.isHero;
    cp.weaponVisualKind = hero.weaponVisualKind;
    cp.hasEquipmentSlots = hero.hasEquipmentSlots;
    cp.mainHandWeaponType = hero.mainHandWeaponType;
    cp.mainHandHandedness = hero.mainHandHandedness;
    cp.mainHandItemId = hero.mainHandItemId;
    cp.offHandWeaponType = hero.offHandWeaponType;
    cp.offHandHandedness = hero.offHandHandedness;
    cp.offHandItemId = hero.offHandItemId;
    const bool previewCombatAnim = (cp.anim == AnimState::Attack || cp.anim == AnimState::AttackCrit || cp.anim == AnimState::Cast);
    cp.weaponsUnsheathed = (state.previewSheathMode == 1) ? true
                         : (state.previewSheathMode == 2) ? false
                         : (previewCombatAnim || hero.weaponsUnsheathed);
    cp.hasShield = hero.hasShield;
    cp.hasWeaponEnchant = hero.hasWeaponEnchant;
    cp.weaponEnchantGlow = hero.weaponEnchantGlow;
    cp.hasOffHandEnchant = hero.hasOffHandEnchant;
    cp.offHandEnchantGlow = hero.offHandEnchantGlow;
    cp.armorVisuals = hero.armorVisuals;
    cp.hideHelm = state.previewHideHelm;
    renderer.renderCharacterPreview(cp, 360, 440);
}

void DrawWowCharacterSheetWindow(bool* pOpen,
                                 WowCharacterSheetState& state,
                                 const UnitInspectorView& hero,
                                 EntityHandle heroHandle,
                                 SimWorld& sim,
                                 SceneRenderer& renderer,
                                 AudioEngine& audio,
                                 bool useHdArt,
                                 float animTimeSec) {
    if (!pOpen || !*pOpen) return;

    if (state.autoSpin) {
        state.previewYaw += ImGui::GetIO().DeltaTime * 0.85f;
    }

    ImGui::SetNextWindowSize(ImVec2(890.0f, 620.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(820.0f, 590.0f), ImVec2(1280.0f, 900.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.068f, 0.058f, 0.052f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.76f, 0.59f, 0.28f, 0.92f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.8f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));

    if (!ImGui::Begin("角色信息 — 艾泽拉斯英雄装备与属性 [C]", pOpen, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    ImDrawList* wdl = ImGui::GetWindowDrawList();
    std::string_view clsKey = HeroClassKey(hero.heroClass);
    const ImVec4 clsCol = ClassColor(hero.heroClass);

    // =========================================================================
    // 1. TOP ORNATE HERO BANNER (Class Emblem + Name/Level + Armor Mastery + Avg iLvl)
    // =========================================================================
    {
        ImVec2 hdr0 = ImGui::GetCursorScreenPos();
        float hdrW = ImGui::GetContentRegionAvail().x;
        float hdrH = 56.0f;
        ImVec2 hdr1{hdr0.x + hdrW, hdr0.y + hdrH};
        DrawOrnateFrame(wdl, hdr0, hdr1, 6.0f, true);

        // Class emblem circular medallion
        ImVec2 embCtr{hdr0.x + 30.0f, hdr0.y + hdrH * 0.5f};
        wdl->AddCircleFilled(embCtr, 22.0f, IM_COL32(16, 13, 11, 250), 28);
        auto embTex = renderer.getHdClassEmblemTexture(clsKey);
        if (!embTex) embTex = renderer.getHdPortraitTexture(hero.modelKind.empty() ? clsKey : std::string_view(hero.modelKind));
        if (embTex) {
            wdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(embTex)),
                                 {embCtr.x - 19.0f, embCtr.y - 19.0f}, {embCtr.x + 19.0f, embCtr.y + 19.0f},
                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 19.0f);
        }
        wdl->AddCircle(embCtr, 22.0f, IM_COL32(218, 176, 84, 255), 28, 2.2f);
        wdl->AddCircle(embCtr, 19.0f, IM_COL32(124, 96, 42, 220), 24, 1.0f);

        // Hero title & class subtitle
        ImGui::SetCursorScreenPos({hdr0.x + 62.0f, hdr0.y + 7.0f});
        ImGui::TextColored(clsCol, "%s", hero.displayName.c_str());
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "Lv.%d %s", hero.heroLevel, HeroClassNameZh(hero.heroClass));
        ImGui::SameLine(0.0f, 10.0f);
        Color4 resC = ResourceTypeColor(hero.resourceType);
        ImGui::TextColored(ImVec4(resC.r, resC.g, resC.b, 1.0f), "[%s]", ResourceTypeNameZh(hero.resourceType));
        if (hero.resourceType == ResourceType::Energy && hero.maxComboPoints > 0) {
            ImGui::SameLine(0.0f, 8.0f);
            ImVec4 cpHdrCol = (hero.comboPoints >= hero.maxComboPoints)
                ? ImVec4(1.0f, 0.84f, 0.28f, 1.0f)
                : (hero.comboPoints > 0 ? ImVec4(1.0f, 0.56f, 0.30f, 1.0f) : ImVec4(0.74f, 0.68f, 0.58f, 1.0f));
            ImGui::TextColored(cpHdrCol, "[连击 %d/%d ★]", hero.comboPoints, hero.maxComboPoints);
        } else if (hero.resourceType == ResourceType::Rage) {
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.34f, 1.0f), "[怒气 %.0f/100]", hero.mana);
        } else if (hero.resourceType == ResourceType::Focus) {
            ImGui::SameLine(0.0f, 8.0f);
            if (!hero.activePets.empty()) {
                ImGui::TextColored(ImVec4(0.56f, 0.96f, 0.52f, 1.0f), "[战宠 ×%zu 活跃]", hero.activePets.size());
            } else {
                ImGui::TextColored(ImVec4(0.72f, 0.70f, 0.62f, 1.0f), "[战宠未召唤]");
            }
        }

        // Second line: Armor mastery icon + Primary attribute badge
        ImGui::SetCursorScreenPos({hdr0.x + 62.0f, hdr0.y + 29.0f});
        auto armTex = renderer.getHdArmorMasteryTexture(hero.armorProficiency);
        if (armTex) {
            ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(armTex)), ImVec2(19.0f, 19.0f));
            ImGui::SameLine(0.0f, 5.0f);
        }
        ImGui::TextColored(ImVec4(0.84f, 0.78f, 0.64f, 1.0f), "护甲精通: %s  |  主属性: %s  |  期望DPS: %.1f",
                           ArmorClassNameZh(hero.armorProficiency),
                           hero.primaryAttr == "str" ? "力量" : (hero.primaryAttr == "agi" ? "敏捷" : "智力"),
                           hero.expectedDps);

        // Right-side Average Item Level ornate golden badge
        int equippedCnt = 0;
        for (const auto& eq : hero.equipment) if (eq.occupied) ++equippedCnt;
        ImVec2 il0{hdr1.x - 166.0f, hdr0.y + 7.0f};
        ImVec2 il1{hdr1.x - 10.0f, hdr1.y - 7.0f};
        wdl->AddRectFilledMultiColor(il0, il1,
                                     IM_COL32(68, 48, 16, 235), IM_COL32(48, 34, 12, 235),
                                     IM_COL32(34, 24, 10, 245), IM_COL32(26, 18, 8, 245));
        wdl->AddRect(il0, il1, IM_COL32(232, 188, 82, 245), 5.0f, 0, 1.6f);
        std::string ilTop = std::format("装等  {:.1f}", hero.averageItemLevel);
        std::string ilBot = std::format("已装备 {}/{} · 套装 {}", equippedCnt, hero.equipment.size(), hero.activeSets.size());
        ImVec2 tsTop = ImGui::CalcTextSize(ilTop.c_str());
        ImVec2 tsBot = ImGui::CalcTextSize(ilBot.c_str());
        wdl->AddText({il0.x + ((il1.x - il0.x) - tsTop.x) * 0.5f, il0.y + 4.0f}, IM_COL32(255, 224, 96, 255), ilTop.c_str());
        wdl->AddText({il0.x + ((il1.x - il0.x) - tsBot.x) * 0.5f, il0.y + 23.0f}, IM_COL32(215, 202, 170, 220), ilBot.c_str());

        ImGui::SetCursorScreenPos({hdr0.x, hdr1.y + 8.0f});
    }

    // =========================================================================
    // 2. MAIN SPLIT BODY: LEFT PAPERDOLL (434px) | RIGHT STATS DRAWER (Flex)
    // =========================================================================
    const float bodyH = std::max(500.0f, ImGui::GetContentRegionAvail().y);
    const float paperdollW = 434.0f;

    // ---- LEFT PAPERDOLL CHILD ----
    ImGui::BeginChild("WowPaperdollPane", ImVec2(paperdollW, bodyH), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImDrawList* pdl = ImGui::GetWindowDrawList();
        ImVec2 pp0 = ImGui::GetWindowPos();
        ImVec2 pp1{pp0.x + paperdollW, pp0.y + bodyH};
        DrawOrnateFrame(pdl, pp0, pp1, 6.0f, false);

        // Helper lambda to draw a single authentic WoW Equipment Socket
        auto drawEquipSocket = [&](EquipSlot slot, ImVec2 pos, float sz) {
            int slotIdx = static_cast<int>(slot);
            const auto& eq = hero.equipment[static_cast<std::size_t>(slotIdx)];
            ImGui::SetCursorScreenPos(pos);
            ImGui::PushID(4000 + slotIdx);
            bool clicked = ImGui::InvisibleButton("##eqSock", ImVec2(sz, sz));
            bool rightClicked = ImGui::IsItemClicked(ImGuiMouseButton_Right);
            bool hov = ImGui::IsItemHovered();

            ImVec2 p1{pos.x + sz, pos.y + sz};
            // Recessed metallic socket backdrop
            pdl->AddRectFilledMultiColor(pos, p1,
                                         IM_COL32(22, 18, 16, 245), IM_COL32(22, 18, 16, 245),
                                         IM_COL32(10, 9, 8, 250), IM_COL32(10, 9, 8, 250));

            if (eq.lockedByTwoHand) {
                const auto& mh = hero.equipment[static_cast<std::size_t>(EquipSlot::MainHand)];
                auto mhTex = mh.occupied ? renderer.getHdItemIconTexture(mh.itemId) : 0;
                if (mhTex) {
                    pdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(mhTex)),
                                         {pos.x + 3, pos.y + 3}, {p1.x - 3, p1.y - 3},
                                         {0, 0}, {1, 1}, IM_COL32(150, 145, 140, 88), 4.0f);
                }
                pdl->AddLine({pos.x + 5, pos.y + 5}, {p1.x - 5, p1.y - 5}, IM_COL32(165, 128, 62, 145), 1.4f);
                pdl->AddRect(pos, p1, IM_COL32(120, 98, 56, 175), 5.0f, 0, 1.4f);
                const char* lk = "双手";
                ImVec2 lts = ImGui::CalcTextSize(lk);
                pdl->AddText({pos.x + (sz - lts.x) * 0.5f, pos.y + (sz - lts.y) * 0.5f}, IM_COL32(220, 195, 130, 210), lk);
            } else if (eq.occupied) {
                auto itTex = renderer.getHdItemIconTexture(eq.itemId);
                if (itTex) {
                    pdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(itTex)),
                                         {pos.x + 2.5f, pos.y + 2.5f}, {p1.x - 2.5f, p1.y - 2.5f},
                                         {0, 0}, {1, 1}, IM_COL32_WHITE, 4.0f);
                } else {
                    Color4 rc = ItemRarityColor(eq.rarity);
                    pdl->AddRectFilled({pos.x + 3, pos.y + 3}, {p1.x - 3, p1.y - 3},
                                       IM_COL32(static_cast<int>(rc.r * 95), static_cast<int>(rc.g * 95), static_cast<int>(rc.b * 95), 220), 4.0f);
                    std::string sh = eq.displayName.substr(0, std::min<std::size_t>(eq.displayName.size(), 6));
                    pdl->AddText({pos.x + 5, pos.y + sz * 0.36f}, IM_COL32(255, 245, 220, 255), sh.c_str());
                }

                // Epic / Legendary / Mythic animated outer aura shimmer
                if (eq.rarity >= ItemRarity::Epic) {
                    float pulse = 0.55f + 0.45f * std::sin(animTimeSec * 3.2f + static_cast<float>(slotIdx));
                    pdl->AddRect({pos.x - 2.0f, pos.y - 2.0f}, {p1.x + 2.0f, p1.y + 2.0f},
                                 RarityU32(eq.rarity, static_cast<int>(70.0f + 95.0f * pulse)), 6.0f, 0, 2.2f);
                }

                // Rarity crisp border + hover gold glow
                ImU32 bdCol = hov ? IM_COL32(255, 232, 128, 255) : RarityU32(eq.rarity, 255);
                pdl->AddRect(pos, p1, bdCol, 5.0f, 0, hov ? 2.4f : 1.9f);

                // Bottom-left tiny iLvl badge
                std::string lvTxt = std::format("{}", eq.itemLevel);
                ImVec2 lvSz = ImGui::CalcTextSize(lvTxt.c_str());
                pdl->AddRectFilled({pos.x + 2.0f, p1.y - lvSz.y - 1.0f}, {pos.x + lvSz.x + 6.0f, p1.y - 2.0f},
                                   IM_COL32(8, 7, 6, 205), 2.5f);
                pdl->AddText({pos.x + 4.0f, p1.y - lvSz.y - 1.5f}, IM_COL32(255, 220, 96, 255), lvTxt.c_str());

                // Top-right glowing enchant gem indicator
                if (!eq.enchantId.empty()) {
                    ImVec2 gCtr{p1.x - 8.5f, pos.y + 8.5f};
                    ImU32 gCol = IM_COL32(static_cast<int>(eq.enchantGlow.r * 255),
                                          static_cast<int>(eq.enchantGlow.g * 255),
                                          static_cast<int>(eq.enchantGlow.b * 255), 255);
                    pdl->AddCircleFilled(gCtr, 5.5f, IM_COL32(12, 10, 8, 235), 12);
                    pdl->AddCircleFilled(gCtr, 3.8f, gCol, 12);
                    pdl->AddCircle(gCtr, 5.5f, IM_COL32(255, 235, 160, 220), 12, 1.0f);
                }

                // Bottom-right rune socket dot indicators (empty hollow ring vs colored inlaid gem dot)
                if (eq.runeSockets > 0) {
                    const int32_t sockN = std::min<int32_t>(eq.runeSockets, static_cast<int32_t>(eq.runes.size()));
                    for (int32_t si = 0; si < sockN; ++si) {
                        const float dx = p1.x - 6.5f - static_cast<float>(sockN - 1 - si) * 9.5f;
                        const float dy = p1.y - 6.5f;
                        const ImVec2 sCtr{dx, dy};
                        const std::string& rid = eq.runes[static_cast<std::size_t>(si)];
                        if (rid.empty()) {
                            pdl->AddCircleFilled(sCtr, 4.0f, IM_COL32(14, 15, 20, 225), 12);
                            pdl->AddCircle(sCtr, 4.0f, IM_COL32(172, 180, 198, 230), 12, 1.2f);
                        } else {
                            const auto* rn = sim.objectDB().getRuneById(ProtoId(rid));
                            const ImU32 rCol = RuneGemColorU32(rid, rn ? std::string_view(rn->runeType) : std::string_view{});
                            pdl->AddCircleFilled(sCtr, 4.5f, IM_COL32(10, 10, 12, 240), 12);
                            pdl->AddCircleFilled(sCtr, 3.3f, rCol, 12);
                            pdl->AddCircle(sCtr, 4.5f, IM_COL32(252, 236, 178, 235), 12, 1.0f);
                        }
                    }
                }
            } else {
                // Empty socket watermark (+ generated slot icon when available in HD art pack)
                const char* slotIconPath = nullptr;
                switch (slot) {
                    case EquipSlot::Head:      slotIconPath = "ui/icons/slots/slot_head.png"; break;
                    case EquipSlot::Chest:     slotIconPath = "ui/icons/slots/slot_chest.png"; break;
                    case EquipSlot::Legs:      slotIconPath = "ui/icons/slots/slot_legs.png"; break;
                    case EquipSlot::Feet:      slotIconPath = "ui/icons/slots/slot_feet.png"; break;
                    case EquipSlot::Hands:     slotIconPath = "ui/icons/slots/slot_hands.png"; break;
                    case EquipSlot::Accessory: slotIconPath = "ui/icons/slots/slot_accessory.png"; break;
                    case EquipSlot::MainHand:  slotIconPath = "ui/icons/slots/slot_main_hand.png"; break;
                    case EquipSlot::OffHand:   slotIconPath = "ui/icons/slots/slot_off_hand.png"; break;
                    case EquipSlot::Neck:      slotIconPath = "ui/icons/slots/slot_neck.png"; break;
                    case EquipSlot::Ring1:
                    case EquipSlot::Ring2:     slotIconPath = "ui/icons/slots/slot_ring.png"; break;
                    case EquipSlot::Shoulder:  slotIconPath = "ui/icons/slots/slot_shoulder.png"; break;
                    default: break;
                }
                pdl->AddRect(pos, p1, hov ? IM_COL32(215, 178, 92, 235) : IM_COL32(108, 86, 48, 170), 5.0f, 0, hov ? 1.8f : 1.3f);
                auto slotTex = slotIconPath ? renderer.getHdUiTexture(slotIconPath) : 0;
                if (slotTex) {
                    pdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(slotTex)),
                                         {pos.x + 4.0f, pos.y + 4.0f}, {p1.x - 4.0f, p1.y - 4.0f},
                                         {0, 0}, {1, 1}, IM_COL32(210, 195, 170, 150), 4.0f);
                }
                const char* wm = SlotWatermarkZh(slot);
                ImVec2 wts = ImGui::CalcTextSize(wm);
                pdl->AddText({pos.x + (sz - wts.x) * 0.5f, pos.y + (sz - wts.y) * 0.5f},
                             hov ? IM_COL32(225, 198, 132, 210) : IM_COL32(120, 104, 78, 135), wm);
            }

            if (hov) {
                DrawWowEquipSlotTooltip(eq, hero, sim.objectDB(), renderer);
            }
            if (clicked && !eq.lockedByTwoHand) {
                state.activeSlotPopup = slotIdx;
                ImGui::OpenPopup("WowSlotQuickAction");
                audio.playSfx("sfx.click", 0.65f);
            }
            if (rightClicked && eq.occupied) {
                SimCommand cmd;
                cmd.tick = sim.currentTick();
                cmd.kind = SimCommandKind::UnequipSlot;
                cmd.units = {heroHandle};
                cmd.slotIndex = slotIdx;
                sim.submitCommand(std::move(cmd));
                audio.playSfx("sfx.click", 0.75f);
            }
            ImGui::PopID();
        };

        // ---- 2A. LEFT COLUMN (Head / Neck / Shoulder / Chest / Legs) ----
        const float sockSz = 52.0f;
        const float leftColX = pp0.x + 14.0f;
        const float colTopY  = pp0.y + 14.0f;
        const float slotGapY = 10.0f;
        static constexpr EquipSlot kLeftSlots[5] = {
            EquipSlot::Head, EquipSlot::Neck, EquipSlot::Shoulder, EquipSlot::Chest, EquipSlot::Legs
        };
        for (int i = 0; i < 5; ++i) {
            drawEquipSocket(kLeftSlots[i], {leftColX, colTopY + i * (sockSz + slotGapY)}, sockSz);
        }

        // ---- 2B. CENTER 3D ROTATING HERO PREVIEW STAGE ----
        const float stageX = pp0.x + 82.0f;
        const float stageYFinal = colTopY;
        const float stageW = 270.0f;
        ImVec2 st0{stageX, stageYFinal};
        const float stageH = 5 * sockSz + 4 * slotGapY;
        ImVec2 st1{stageX + stageW, stageYFinal + stageH};

        static constexpr const char* kPreviewAnimNames[11] = {
            "待机", "行走", "攻击", "暴击", "施法", "起跳", "滞空", "落地", "左移", "右移", "后退"
        };
        state.previewAnimIdx = std::clamp(state.previewAnimIdx, 0, 10);

        pdl->AddRectFilled(st0, st1, IM_COL32(10, 9, 8, 255), 6.0f);
        auto previewTex = renderer.characterPreviewTextureId();
        if (previewTex) {
            const bool rtFlipV = renderer.uiRtFlipV();
            pdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(previewTex)),
                                 {st0.x + 2.0f, st0.y + 2.0f}, {st1.x - 2.0f, st1.y - 2.0f},
                                 rtFlipV ? ImVec2(0.0f, 1.0f) : ImVec2(0.0f, 0.0f),
                                 rtFlipV ? ImVec2(1.0f, 0.0f) : ImVec2(1.0f, 1.0f),
                                 IM_COL32_WHITE, 5.0f);
        }
        // Subtle vignette framing + ornate bronze-gold border
        pdl->AddRect(st0, st1, IM_COL32(198, 156, 74, 240), 6.0f, 0, 1.8f);
        pdl->AddRect({st0.x + 2.0f, st0.y + 2.0f}, {st1.x - 2.0f, st1.y - 2.0f}, IM_COL32(255, 224, 140, 45), 5.0f, 0, 1.0f);

        // Interactive 3D drag-to-rotate & scroll-to-zoom overlay (leaving 28px at bottom for buttons)
        ImGui::SetCursorScreenPos(st0);
        ImGui::InvisibleButton("##Wow3DPreviewDrag", ImVec2(stageW, std::max(80.0f, stageH - 30.0f)));
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            state.previewYaw += ImGui::GetIO().MouseDelta.x * 0.015f;
            state.autoSpin = false;
        }
        if (ImGui::IsItemHovered()) {
            float wheel = ImGui::GetIO().MouseWheel;
            if (std::abs(wheel) > 0.01f) {
                state.previewZoom = std::clamp(state.previewZoom - wheel * 0.09f, 0.65f, 1.45f);
            }
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                state.previewYaw = 0.34f;
                state.previewZoom = 1.0f;
            }
        }
        pdl->AddText({st0.x + 8.0f, st0.y + 6.0f}, IM_COL32(210, 194, 154, 185), "拖拽旋转 · 滚轮缩放");

        // Floating studio control strip at bottom of 3D stage
        ImGui::SetCursorScreenPos({st0.x + 6.0f, st1.y - 26.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5.0f, 2.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 2.0f));
        if (ImGui::SmallButton("◀##rotL")) { state.previewYaw -= 0.45f; state.autoSpin = false; }
        ImGui::SameLine();
        if (ImGui::SmallButton("▶##rotR")) { state.previewYaw += 0.45f; state.autoSpin = false; }
        ImGui::SameLine();
        if (state.autoSpin) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.48f, 0.12f, 1.0f));
        if (ImGui::SmallButton("自旋##spin")) state.autoSpin = !state.autoSpin;
        if (state.autoSpin) ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::SmallButton(std::format("动作:{}##pose", kPreviewAnimNames[state.previewAnimIdx]).c_str())) {
            state.previewAnimIdx = (state.previewAnimIdx + 1) % 11;
        }
        ImGui::SameLine();
        static constexpr const char* kSheathLabels[3] = {"自动", "拔刀", "收刀"};
        state.previewSheathMode = std::clamp(state.previewSheathMode, 0, 2);
        if (state.previewSheathMode != 0) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.54f, 0.36f, 0.14f, 1.0f));
        if (ImGui::SmallButton(std::format("{}##sheath", kSheathLabels[state.previewSheathMode]).c_str())) {
            state.previewSheathMode = (state.previewSheathMode + 1) % 3;
        }
        if (state.previewSheathMode != 0) ImGui::PopStyleColor();
        ImGui::SameLine();
        if (state.previewHideHelm) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.54f, 0.36f, 0.14f, 1.0f));
        if (ImGui::SmallButton(state.previewHideHelm ? "显盔##helm" : "隐盔##helm")) {
            state.previewHideHelm = !state.previewHideHelm;
        }
        if (state.previewHideHelm) ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::SmallButton("重置##rst3d")) {
            state.previewYaw = 0.34f;
            state.previewZoom = 1.0f;
            state.previewAnimIdx = 0;
            state.previewSheathMode = 0;
            state.previewHideHelm = false;
            state.autoSpin = false;
        }
        ImGui::PopStyleVar(2);

        // ---- 2C. RIGHT COLUMN (Feet / Hands / Accessory / Ring1 / Ring2 + Active Set Emblems) ----
        const float rightColX = pp1.x - sockSz - 14.0f;
        static constexpr EquipSlot kRightSlots[5] = {
            EquipSlot::Feet, EquipSlot::Hands, EquipSlot::Accessory, EquipSlot::Ring1, EquipSlot::Ring2
        };
        for (int i = 0; i < 5; ++i) {
            drawEquipSocket(kRightSlots[i], {rightColX, colTopY + i * (sockSz + slotGapY)}, sockSz);
        }

        // Active set emblems stacked neatly below Ring2 slot
        float setY = colTopY + 5 * (sockSz + slotGapY) + 8.0f;
        for (std::size_t si = 0; si < hero.activeSets.size() && si < 2; ++si) {
            const auto& s = hero.activeSets[si];
            ImVec2 sp0{rightColX + 4.0f, setY + static_cast<float>(si) * 58.0f};
            ImVec2 sp1{sp0.x + 44.0f, sp0.y + 44.0f};
            ImGui::SetCursorScreenPos(sp0);
            ImGui::PushID(4300 + static_cast<int>(si));
            ImGui::InvisibleButton("##setBadge", ImVec2(44.0f, 44.0f));
            bool sHov = ImGui::IsItemHovered();
            pdl->AddRectFilled(sp0, sp1, IM_COL32(18, 15, 13, 240), 5.0f);
            auto sTex = renderer.getHdSetIconTexture(s.setId);
            if (sTex) {
                pdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(sTex)),
                                     {sp0.x + 2, sp0.y + 2}, {sp1.x - 2, sp1.y - 2}, {0, 0}, {1, 1}, IM_COL32_WHITE, 4.0f);
            }
            ImU32 sCol = s.tier6Active ? IM_COL32(255, 120, 40, 255)
                       : (s.tier4Active ? IM_COL32(255, 200, 56, 255)
                       : (s.tier2Active ? IM_COL32(62, 232, 98, 255) : IM_COL32(130, 120, 102, 200)));
            pdl->AddRect(sp0, sp1, sCol, 5.0f, 0, sHov ? 2.2f : 1.6f);
            std::string cntTxt = std::format("{}", s.equippedCount);
            pdl->AddRectFilled({sp0.x + 2, sp1.y - 16}, {sp1.x - 2, sp1.y - 2}, IM_COL32(8, 7, 6, 210), 2.0f);
            pdl->AddText({sp0.x + 12, sp1.y - 16}, sCol, cntTxt.c_str());
            if (sHov) {
                ImGui::BeginTooltip();
                ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.28f, 1.0f), "套装: %s (%d件)", s.displayName.c_str(), s.equippedCount);
                if (const BakedSetProto* sp = sim.objectDB().getSetById(ProtoId(s.setId))) {
                    ImGui::TextColored(s.tier2Active ? ImVec4(0.22f, 0.96f, 0.34f, 1.0f) : ImVec4(0.55f, 0.55f, 0.55f, 1.0f),
                                       "(2) 套装: %s", FormatSetTier2(*sp).c_str());
                    ImGui::TextColored(s.tier4Active ? ImVec4(0.22f, 0.96f, 0.34f, 1.0f) : ImVec4(0.55f, 0.55f, 0.55f, 1.0f),
                                       "(4) 套装: %s", FormatSetTier4(*sp).c_str());
                    if (HasSetTier6(*sp)) {
                    ImGui::TextColored(s.tier6Active ? ImVec4(0.22f, 0.96f, 0.34f, 1.0f) : ImVec4(0.55f, 0.55f, 0.55f, 1.0f),
                                       "(6) 套装: %s", FormatSetTier6(*sp).c_str());
                    }
                }
                ImGui::EndTooltip();
            }
            ImGui::PopID();
        }

        // ---- 2D. BOTTOM WEAPON SLOTS (MainHand + OffHand centered under 3D stage) ----
        const float weapSz = 58.0f;
        const float weapY  = st1.y + 14.0f;
        const float centerMidX = stageX + stageW * 0.5f;
        drawEquipSocket(EquipSlot::MainHand, {centerMidX - weapSz - 8.0f, weapY}, weapSz);
        drawEquipSocket(EquipSlot::OffHand,  {centerMidX + 8.0f,          weapY}, weapSz);

        // Subtle labels under MainHand / OffHand
        pdl->AddText({centerMidX - weapSz + 7.0f, weapY + weapSz + 3.0f}, IM_COL32(190, 174, 136, 200), "主手");
        pdl->AddText({centerMidX + 23.0f,         weapY + weapSz + 3.0f}, IM_COL32(190, 174, 136, 200), "副手");

        // Hint line at bottom-left
        pdl->AddText({pp0.x + 12.0f, pp1.y - 20.0f}, IM_COL32(158, 146, 120, 190), "左键槽位: 换装/附魔 · 右键: 卸下");
        // Equipment durability summary + repair button
        {
            int32_t missingDur = 0, totalDur = 0;
            for (const auto& eq : hero.equipment) {
                if (!eq.occupied || eq.maxDurability <= 0) continue;
                totalDur += eq.maxDurability;
                missingDur += std::max(0, eq.maxDurability - eq.durability);
            }
            ImGui::SetCursorScreenPos({pp0.x + 12.0f, pp1.y - 48.0f});
            if (missingDur <= 0) {
                ImGui::TextColored(ImVec4(0.55f, 0.85f, 0.55f, 0.9f), "装备耐久完好");
            } else {
                ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.30f, 1.0f), "耐久 %d/%d", totalDur - missingDur, totalDur);
                ImGui::SameLine();
                const int32_t repCost = sim.repairEquipmentCost(heroHandle);
                if (ImGui::SmallButton(std::format("修理 (-{}金)##repairEq", repCost).c_str())) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::RepairEquipment;
                    cmd.units = {heroHandle};
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.click", 0.75f);
                }
            }
        }

        // ---- 2E. QUICK SWAP & ENCHANT POPOVER (Opened on left-click of any equipment socket) ----
        if (ImGui::BeginPopup("WowSlotQuickAction")) {
            int sIdx = std::clamp(state.activeSlotPopup, 0, static_cast<int>(EquipSlot::Count) - 1);
            EquipSlot slot = static_cast<EquipSlot>(sIdx);
            const auto& eq = hero.equipment[static_cast<std::size_t>(sIdx)];

            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f), "【%s】快捷换装与附魔", EquipSlotNameZh(slot));
            ImGui::Separator();

            // Section 1: Matching equipment from hero's bag
            ImGui::TextColored(ImVec4(0.68f, 0.86f, 1.0f, 1.0f), "背包内可替换装备:");
            int foundBag = 0;
            for (int bi = 0; bi < static_cast<int>(hero.inventory.size()); ++bi) {
                const auto& it = hero.inventory[static_cast<std::size_t>(bi)];
                if (!it.occupied || it.equipSlot != slot) continue;
                ++foundBag;
                bool canWear = CanClassWearArmor(hero.heroClass, it.armorClass);
                ImGui::PushID(9100 + bi);
                auto tex = renderer.getHdItemIconTexture(it.itemId);
                if (tex) {
                    ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(22, 22));
                    ImGui::SameLine(0.0f, 6.0f);
                }
                ImGui::BeginDisabled(!canWear);
                ImGui::PushStyleColor(ImGuiCol_Text, canWear ? RarityVec4(it.rarity) : ImVec4(0.85f, 0.32f, 0.28f, 0.85f));
                std::string lbl = std::format("[iLvl{}] {}{}##qeq",
                                              it.itemLevel, it.displayName,
                                              canWear ? "" : " (护甲不符)");
                if (ImGui::Selectable(lbl.c_str(), false, ImGuiSelectableFlags_None, ImVec2(240.0f, 22.0f))) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::EquipFromInv;
                    cmd.units = {heroHandle};
                    cmd.slotIndex = bi;
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.click", 0.8f);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopStyleColor();
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    DrawWowItemTooltip(it, hero, sim.objectDB(), renderer, bi, true);
                }
                ImGui::PopID();
            }
            if (foundBag == 0) {
                ImGui::TextDisabled("  (背包中暂无[%s]部位装备)", EquipSlotNameZh(slot));
            }

            // Section 2: Applicable Enchants from ObjectDB (requires Enchanter NPC + materials)
            if (eq.occupied) {
                ImGui::Separator();
                bool isWeaponSlot = (slot == EquipSlot::MainHand || slot == EquipSlot::OffHand);
                EntityHandle nearEnchanter = sim.nearestEnchanterInRange(heroHandle);
                ImGui::TextColored(ImVec4(0.42f, 0.96f, 0.56f, 1.0f), "附魔 (%s类):", isWeaponSlot ? "武器" : "护甲");
                if (!nearEnchanter.valid()) {
                    ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.34f, 1.0f),
                                       "需靠近【附魔商人】并消耗材料与金币（按 Shift+E 打开附魔商人）");
                }
                for (int ei = 0; ei < static_cast<int>(sim.objectDB().enchants().size()); ++ei) {
                    const auto& en = sim.objectDB().enchants()[static_cast<std::size_t>(ei)];
                    if (!en.allowsEquipSlot(static_cast<int32_t>(slot))) continue;
                    ImGui::PushID(9500 + ei);
                    std::string eName = sim.objectDB().stringTable().lookup(en.nameKey);
                    bool isCurr = (eq.enchantId == en.idStr);
                    bool hasRecipe = !en.materialCost.empty() || en.goldCost > 0;
                    bool canDo = nearEnchanter.valid() && hasRecipe && !isCurr &&
                                 sim.canAffordCost(heroHandle, en.materialCost, en.goldCost);
                    ImVec4 eCol(std::clamp(en.glowColor.r * 0.7f + 0.3f, 0.3f, 1.0f),
                                std::clamp(en.glowColor.g * 0.7f + 0.3f, 0.4f, 1.0f),
                                std::clamp(en.glowColor.b * 0.7f + 0.2f, 0.2f, 1.0f), 1.0f);
                    std::string costStr;
                    for (const auto& mc : en.materialCost) {
                        const auto* mip = sim.objectDB().getItemById(ProtoId(mc.itemId));
                        std::string mn = mip ? sim.objectDB().stringTable().lookup(mip->nameKey) : mc.itemId;
                        if (!costStr.empty()) costStr += "+";
                        costStr += std::format("{}×{}", mn, mc.count);
                    }
                    if (en.goldCost > 0) {
                        if (!costStr.empty()) costStr += " ";
                        costStr += std::format("{}金", en.goldCost);
                    }
                    ImGui::BeginDisabled(!canDo);
                    ImGui::PushStyleColor(ImGuiCol_Text, eCol);
                    std::string elbl = std::format("[附魔] {}{}  ({}) [{}]##qench",
                                                   eName, isCurr ? " [当前]" : "",
                                                   FormatEnchantBonusSummary(en),
                                                   costStr.empty() ? "无配方" : costStr);
                    if (ImGui::Selectable(elbl.c_str(), isCurr, ImGuiSelectableFlags_None, ImVec2(360.0f, 20.0f))) {
                        SimCommand cmd;
                        cmd.tick = sim.currentTick();
                        cmd.kind = SimCommandKind::EnchantSlot;
                        cmd.units = {heroHandle, nearEnchanter};
                        cmd.slotIndex = sIdx;
                        cmd.protoOrAbilityId = en.idStr;
                        sim.submitCommand(std::move(cmd));
                        audio.playSfx("sfx.levelup", 0.75f);
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::PopStyleColor();
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }

                ImGui::Separator();
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.45f, 0.14f, 0.12f, 0.95f));
                if (ImGui::Button("卸下当前装备", ImVec2(140.0f, 24.0f))) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::UnequipSlot;
                    cmd.units = {heroHandle};
                    cmd.slotIndex = sIdx;
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.click", 0.75f);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopStyleColor();
            }

            ImGui::EndPopup();
        }
    }
    ImGui::EndChild();

    ImGui::SameLine(0.0f, 10.0f);

    // ---- RIGHT COLLAPSIBLE STATS & 6-SCHOOL RESISTANCES DRAWER ----
    ImGui::BeginChild("WowStatsDrawer", ImVec2(0.0f, bodyH), true);
    {
        ImDrawList* sdl = ImGui::GetWindowDrawList();
        const float availW = ImGui::GetContentRegionAvail().x;

        // Compact Glossy HP & Resource bars
        {
            ImVec2 bp0 = ImGui::GetCursorScreenPos();
            ImVec2 bp1{bp0.x + availW, bp0.y + 18.0f};
            std::string hpTxt = std::format("生命值  {:.0f} / {:.0f}  (+{:.1f}/s)", hero.hp, hero.maxHp, hero.hpRegen);
            DrawMiniGlossyBar(sdl, bp0, bp1, hero.hp / std::max(hero.maxHp, 1.0f),
                              IM_COL32(52, 198, 72, 255), IM_COL32(22, 118, 38, 255), hpTxt.c_str());
            ImGui::Dummy(ImVec2(availW, 20.0f));

            if (hero.maxMana > 0.0f) {
                ImVec2 mp0 = ImGui::GetCursorScreenPos();
                ImVec2 mp1{mp0.x + availW, mp0.y + 17.0f};
                Color4 rc = ResourceTypeColor(hero.resourceType);
                ImU32 rTop = IM_COL32(static_cast<int>(rc.r * 255), static_cast<int>(rc.g * 255), static_cast<int>(rc.b * 255), 255);
                ImU32 rBot = IM_COL32(static_cast<int>(rc.r * 135), static_cast<int>(rc.g * 135), static_cast<int>(rc.b * 135), 255);
                std::string mpTxt = std::format("{}  {:.0f} / {:.0f}", ResourceTypeNameZh(hero.resourceType), hero.mana, hero.maxMana);
                if (hero.manaFsrLocked) mpTxt += std::format("  [5s锁蓝 {:.1f}s]", hero.manaFsrRemainSec);
                else if (hero.manaRegen < -0.05f) mpTxt += std::format("  ({:.1f}/s 脱战衰减)", hero.manaRegen);
                else if (hero.manaRegen > 0.05f) mpTxt += std::format("  (+{:.1f}/s{})", hero.manaRegen, hero.inCombat ? "" : " 脱战");
                else if (hero.resourceType == ResourceType::Rage) mpTxt += hero.inCombat ? "  (战时蓄怒)" : "  (普攻+14/受击+8)";
                DrawMiniGlossyBar(sdl, mp0, mp1, hero.mana / std::max(hero.maxMana, 1.0f), rTop, rBot, mpTxt.c_str());
                ImGui::Dummy(ImVec2(availW, 20.0f));
            }

            // Rogue 5-Star Combo Points Live Bar right beneath Energy bar
            if (hero.resourceType == ResourceType::Energy && hero.maxComboPoints > 0) {
                ImVec2 cp0 = ImGui::GetCursorScreenPos();
                const float cpH = 22.0f;
                ImVec2 cp1{cp0.x + availW, cp0.y + cpH};
                const int maxCp = std::min(5, hero.maxComboPoints);
                const bool fullCp = (hero.comboPoints >= hero.maxComboPoints);
                const float pulse = 0.55f + 0.45f * std::sin(animTimeSec * 7.0f);

                sdl->AddRectFilled(cp0, cp1, IM_COL32(18, 14, 12, 235), 4.0f);
                sdl->AddRect(cp0, cp1,
                             fullCp ? IM_COL32(255, 212, 76, static_cast<int>(165 + 90 * pulse))
                                    : IM_COL32(148, 118, 60, 210),
                             4.0f, 0, fullCp ? 1.6f : 1.0f);

                std::string cpTitle = std::format("连击点 {}/{}", hero.comboPoints, hero.maxComboPoints);
                sdl->AddText({cp0.x + 7.0f, cp0.y + 4.0f},
                             fullCp ? IM_COL32(255, 224, 92, 255) : IM_COL32(236, 204, 136, 245), cpTitle.c_str());

                static constexpr ImU32 kSegTop[5] = {
                    IM_COL32(255, 224,  72, 255),
                    IM_COL32(255, 186,  42, 255),
                    IM_COL32(255, 134,  32, 255),
                    IM_COL32(252,  76,  52, 255),
                    IM_COL32(255,  38,  54, 255)
                };
                static constexpr ImU32 kSegBot[5] = {
                    IM_COL32(188, 136,  14, 255),
                    IM_COL32(186,  98,  10, 255),
                    IM_COL32(178,  58,  12, 255),
                    IM_COL32(162,  24,  20, 255),
                    IM_COL32(168,  12,  26, 255)
                };
                const float segStartX = cp0.x + 84.0f;
                const float segW = 22.0f;
                const float segH = 12.0f;
                const float segGap = 4.0f;
                const float segY0 = cp0.y + (cpH - segH) * 0.5f;
                for (int ci = 0; ci < maxCp; ++ci) {
                    ImVec2 g0{segStartX + ci * (segW + segGap), segY0};
                    ImVec2 g1{g0.x + segW, g0.y + segH};
                    bool lit = (ci < hero.comboPoints);
                    sdl->AddRectFilled(g0, g1, IM_COL32(24, 18, 16, 245), 2.5f);
                    if (lit) {
                        sdl->AddRectFilledMultiColor({g0.x + 1.0f, g0.y + 1.0f}, {g1.x - 1.0f, g1.y - 1.0f},
                                                     kSegTop[ci], kSegTop[ci], kSegBot[ci], kSegBot[ci]);
                    }
                    sdl->AddRect(g0, g1, lit ? IM_COL32(252, 214, 102, 255) : IM_COL32(108, 86, 48, 195), 2.5f, 0, lit ? 1.4f : 1.0f);
                }

                std::string multTag = (hero.comboPoints > 0)
                    ? std::format("×{:.2f}", 1.0f + 0.25f * static_cast<float>(hero.comboPoints))
                    : std::string("需≥1★");
                ImVec2 msz = ImGui::CalcTextSize(multTag.c_str());
                sdl->AddText({cp1.x - msz.x - 7.0f, cp0.y + 4.0f},
                             fullCp ? IM_COL32(255, 224, 86, 255)
                                    : (hero.comboPoints > 0 ? IM_COL32(255, 152, 76, 255) : IM_COL32(168, 152, 132, 220)),
                             multTag.c_str());
                ImGui::Dummy(ImVec2(availW, cpH + 3.0f));
            }
        }

        // Section 0 (Rogue / Energy): Combo Points & 1~5 Star Finisher Multiplier Breakdown
        if (hero.resourceType == ResourceType::Energy && hero.maxComboPoints > 0 &&
            ImGui::CollapsingHeader("连击点数与终结技倍率", ImGuiTreeNodeFlags_DefaultOpen)) {
            const float curMult = (hero.comboPoints > 0) ? (1.0f + 0.25f * static_cast<float>(hero.comboPoints)) : 0.0f;
            const float curCcAdd = 0.35f * static_cast<float>(hero.comboPoints);
            DrawStatKeyValueRow("当前连击点数",
                                std::format("{} / {} ★", hero.comboPoints, hero.maxComboPoints),
                                hero.comboPoints >= hero.maxComboPoints ? ImVec4(1.0f, 0.86f, 0.30f, 1.0f)
                                                                        : ImVec4(1.0f, 0.62f, 0.32f, 1.0f),
                                "近战普攻命中 +1★、邪恶攻击/暗影步 +1★、剧毒刀扇 +2★（上限 5★）。释放终结技时消耗全部连击点。",
                                hero.comboPoints >= hero.maxComboPoints);
            DrawStatKeyValueRow("当前终结技增幅",
                                hero.comboPoints > 0
                                    ? std::format("×{:.2f} 伤 / +{:.2f}s 控制", curMult, curCcAdd)
                                    : std::string("未就绪 (0★ 无法施放终结技)"),
                                hero.comboPoints > 0 ? ImVec4(0.36f, 0.96f, 0.56f, 1.0f)
                                                     : ImVec4(0.86f, 0.52f, 0.44f, 1.0f),
                                "终结技（剔骨、肾击、宿敌毒刃等）至少需要 1 点连击才能施放；每消耗 1★ 提供 +25% 技能伤害与 +0.35s 眩晕/状态时长。");

            if (ImGui::BeginTable("WowCharComboScaleTbl", 3,
                                  ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("星级", ImGuiTableColumnFlags_WidthFixed, 68.0f);
                ImGui::TableSetupColumn("终结伤害倍率");
                ImGui::TableSetupColumn("控制/状态延长", ImGuiTableColumnFlags_WidthFixed, 92.0f);
                ImGui::TableHeadersRow();
                const int maxCp = std::min(5, hero.maxComboPoints);
                for (int s = 1; s <= maxCp; ++s) {
                    const bool isCur = (s == hero.comboPoints);
                    const float mult = 1.0f + 0.25f * static_cast<float>(s);
                    const float ccAdd = 0.35f * static_cast<float>(s);
                    ImGui::TableNextRow();
                    if (isCur) {
                        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, IM_COL32(92, 66, 18, 175));
                    }
                    ImVec4 rowCol = isCur ? ImVec4(1.0f, 0.88f, 0.32f, 1.0f)
                                          : (s == maxCp ? ImVec4(1.0f, 0.56f, 0.36f, 1.0f)
                                                        : ImVec4(0.86f, 0.82f, 0.72f, 1.0f));
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextColored(rowCol, "%s%d★%s", isCur ? "▶ " : "  ", s, s == maxCp ? " [满]" : "");
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextColored(rowCol, "×%.2f (+%d%%)", mult, s * 25);
                    ImGui::TableSetColumnIndex(2);
                    ImGui::TextColored(isCur ? ImVec4(0.42f, 0.96f, 0.62f, 1.0f) : ImVec4(0.68f, 0.84f, 0.98f, 1.0f),
                                       "+%.2fs", ccAdd);
                }
                ImGui::EndTable();
            }
            ImGui::Spacing();
        }

        // Section 0B (Warrior / Rage): Rage Economy & Execute Mechanic Breakdown
        if (hero.resourceType == ResourceType::Rage &&
            ImGui::CollapsingHeader("怒气机制与斩杀处决", ImGuiTreeNodeFlags_DefaultOpen)) {
            const bool decaying = (!hero.inCombat && hero.mana > 0.5f);
            DrawStatKeyValueRow("当前怒气状态",
                                std::format("{:.0f} / {:.0f} ({})", hero.mana, hero.maxMana,
                                            hero.inCombat ? "战斗蓄怒中" : (decaying ? "脱战 -3.0/s 衰减" : "待战")),
                                hero.inCombat ? ImVec4(1.0f, 0.42f, 0.34f, 1.0f)
                                              : (decaying ? ImVec4(1.0f, 0.68f, 0.32f, 1.0f) : ImVec4(0.84f, 0.80f, 0.72f, 1.0f)),
                                "战士怒气上限固定 100，进入战场初始 25 怒气；脱离战斗 5 秒后以每秒 -3.0 点速度衰减。",
                                hero.mana >= 80.0f);
            DrawStatKeyValueRow("怒气获取途径",
                                "普攻+14 · 受击+8 · 冲锋+25",
                                ImVec4(1.0f, 0.78f, 0.36f, 1.0f),
                                "仅物理普通攻击命中产生 +14 怒气（技能命中不再无限刷怒），承受敌方伤害产生 +8 怒气，英勇冲锋 0 消耗并瞬间产生 +25 怒气。");
            DrawStatKeyValueRow("斩杀处决阈值",
                                "目标 ≤35% HP → 伤害 ×2.00",
                                ImVec4(1.0f, 0.38f, 0.32f, 1.0f),
                                "斩杀（F）与武器系终极天赋巨人打击（Z）对生命值低于或等于 35% 的敌方目标触发双倍处决伤害。");
            ImGui::Spacing();
        }

        // Section 0C (Hunter / Focus): Focus Regen & Active Summoned Pet Status
        if (hero.resourceType == ResourceType::Focus &&
            ImGui::CollapsingHeader("集中值与战宠状态", ImGuiTreeNodeFlags_DefaultOpen)) {
            DrawStatKeyValueRow("集中值恢复",
                                std::format("+{:.1f}/s · 普攻+6 · 狂野+30", hero.manaRegen),
                                ImVec4(0.98f, 0.72f, 0.30f, 1.0f),
                                "猎人集中值上限固定 100，基础自然回复 +6.5/s（受敏捷急速加成），每次远程普攻命中额外恢复 +6 集中值，开启狂野怒火瞬间恢复 +30 集中值。");
            DrawStatKeyValueRow("狂野怒火联动",
                                "跨距同步强化自身 + 全部战宠",
                                ImVec4(1.0f, 0.84f, 0.32f, 1.0f),
                                "开启狂野怒火（F）无视距离同步强化猎人自身与全部已召唤战宠（+40%伤害/+35%攻速/+20%移速），不再误加其他友军。");
            if (hero.activePets.empty()) {
                DrawStatKeyValueRow("当前活跃战宠",
                                    "未召唤 (按 [4/R] 召唤霜刃战宠)",
                                    ImVec4(0.74f, 0.70f, 0.62f, 1.0f),
                                    "召唤霜刃战宠协战，脱战后自动跟随猎人移动；重复施放会刷新战宠状态与持续时间。");
            } else {
                for (const auto& pet : hero.activePets) {
                    std::string pVal = std::format("HP {:.0f}/{:.0f} · 攻{:.0f} · {}{}",
                                                   pet.hp, pet.maxHp, pet.attackDamage,
                                                   pet.permanent ? std::string("常驻") : std::format("{:.0f}s", pet.remainingSec),
                                                   pet.hasBestialWrath ? " [狂野]" : "");
                    DrawStatKeyValueRow(pet.displayName.c_str(), pVal,
                                        pet.hasBestialWrath ? ImVec4(1.0f, 0.74f, 0.28f, 1.0f) : ImVec4(0.42f, 0.96f, 0.56f, 1.0f),
                                        "活跃战宠会在脱战时自动跟随猎人主人，超过 14 码自动拉回身边，并享受狂野怒火远程同步加成。",
                                        pet.hasBestialWrath);
                }
            }
            ImGui::Spacing();
        }

        // Section 1: Basic Five Attributes
        if (ImGui::CollapsingHeader("基础属性 (五维)", ImGuiTreeNodeFlags_DefaultOpen)) {
            const ImVec4 whiteV(0.96f, 0.94f, 0.86f, 1.0f);
            const ImVec4 goldV(1.00f, 0.86f, 0.30f, 1.0f);
            DrawStatKeyValueRow("耐力 (STA)", std::format("{:.1f}", hero.stamina), whiteV,
                                "大幅提升最大生命值上限，并额外增强每秒生命回复速率。");
            DrawStatKeyValueRow(hero.primaryAttr == "str" ? "力量 (STR) [主]" : "力量 (STR)",
                                std::format("{:.1f}", hero.strength),
                                hero.primaryAttr == "str" ? goldV : whiteV,
                                "提高近战攻击强度与盾牌格挡值；对力量职业提供主属性伤害加成。",
                                hero.primaryAttr == "str");
            DrawStatKeyValueRow(hero.primaryAttr == "agi" ? "敏捷 (AGI) [主]" : "敏捷 (AGI)",
                                std::format("{:.1f}", hero.agility),
                                hero.primaryAttr == "agi" ? goldV : whiteV,
                                "提高护甲值、攻击速度、物理致命一击几率与闪避几率；对敏捷职业提供主属性伤害加成。",
                                hero.primaryAttr == "agi");
            DrawStatKeyValueRow(hero.primaryAttr == "int" ? "智力 (INT) [主]" : "智力 (INT)",
                                std::format("{:.1f}", hero.intelligence),
                                hero.primaryAttr == "int" ? goldV : whiteV,
                                "提高最大法力值上限、法术强度与法术致命一击几率；对智力职业提供主属性法强加成。",
                                hero.primaryAttr == "int");
            DrawStatKeyValueRow("精神 (SPI)", std::format("{:.1f}", hero.spirit), whiteV,
                                "显著加快生命值与法力值的持续回复速率。");
        }

        // Section 2: Offense & Spell
        if (ImGui::CollapsingHeader("攻击与法术", ImGuiTreeNodeFlags_DefaultOpen)) {
            DrawStatKeyValueRow("伤害范围", std::format("{:.0f} ~ {:.0f}", hero.minDamage, hero.maxDamage),
                                ImVec4(0.98f, 0.94f, 0.82f, 1.0f),
                                "当前主/副手武器与攻击强度加成计算后的单次普攻伤害区间。");
            std::string apTip = std::format(
                "提高物理武器伤害（每 14 点攻强 = +1.0 武器 DPS，当前约 +{:.1f} DPS）并直接加成物理系技能伤害（单体 +45%% / 群体 +30%% 攻强，武器技能同步按 weapon_dmg_pct 折算）。",
                hero.attackPower / 14.0f);
            DrawStatKeyValueRow("攻击强度 (AP)", std::format("{:.0f}", hero.attackPower),
                                ImVec4(1.0f, 0.76f, 0.32f, 1.0f),
                                apTip.c_str(),
                                hero.primaryAttr == "str" || hero.primaryAttr == "agi");
            std::string spDmgTip = std::format(
                "直接提高法术系技能伤害（约 +{:.0f} 点），并按 1:2 比例同步转化为治疗效果（每 50 法伤 = 100 治疗）。",
                hero.spellDamage * 0.85f * std::max(hero.spellPower, 0.1f));
            DrawStatKeyValueRow("法术伤害 (SP)", std::format("{:.0f}", hero.spellDamage),
                                ImVec4(0.56f, 0.82f, 1.0f, 1.0f),
                                spDmgTip.c_str(),
                                hero.primaryAttr == "int");
            std::string healTip = std::format(
                "由法术伤害按 2.0 倍等效转化而来（50 法术伤害 = 100 治疗效果），直接加成所有治疗法术（约 +{:.0f} 治疗量）。",
                hero.healingPower * 0.85f * std::max(hero.spellPower, 0.1f));
            DrawStatKeyValueRow("治疗效果", std::format("{:.0f} (法伤×2)", hero.healingPower),
                                ImVec4(0.36f, 0.96f, 0.56f, 1.0f),
                                healTip.c_str());
            DrawStatKeyValueRow("攻击速度", std::format("{:.2f} 次/秒  (间隔 {:.2f}s)", hero.attacksPerSec, hero.attackCooldown),
                                ImVec4(0.88f, 0.92f, 0.96f, 1.0f),
                                "每秒普通攻击次数，受武器速度、敏捷、攻速词条及近战/远程急速共同影响。");
            std::string spellHasteTip = std::format(
                "缩短法术读条时间（基础时间 ÷ {:.2f}）、加速法术 DoT 跳数频率，并缩短法系公共冷却（当前法系 GCD {:.2f}s，最低 1.00s）。其中全能急速提供 {:+.1f}%。",
                std::max(0.50f, 1.0f + hero.spellHastePct), hero.effectiveSpellGcdSec, hero.omniHastePct * 100.0f);
            DrawStatKeyValueRow("法术急速", std::format("{:+.1f}%  (GCD {:.2f}s)", hero.spellHastePct * 100.0f, hero.effectiveSpellGcdSec),
                                hero.spellHastePct > 0.001f ? ImVec4(0.46f, 0.90f, 1.0f, 1.0f) : ImVec4(0.82f, 0.86f, 0.92f, 1.0f),
                                spellHasteTip.c_str(),
                                hero.primaryAttr == "int" && hero.spellHastePct > 0.001f);
            std::string meleeHasteTip = std::format(
                "提高近战主/副手攻击频率、加速盗贼能量恢复速率，并缩短近战物理技能 GCD（当前 {:.2f}s，最低 1.00s）。其中全能急速提供 {:+.1f}%。",
                hero.effectiveMeleeGcdSec, hero.omniHastePct * 100.0f);
            DrawStatKeyValueRow("近战急速", std::format("{:+.1f}%  (GCD {:.2f}s)", hero.meleeHastePct * 100.0f, hero.effectiveMeleeGcdSec),
                                hero.meleeHastePct > 0.001f ? ImVec4(1.0f, 0.78f, 0.34f, 1.0f) : ImVec4(0.82f, 0.86f, 0.92f, 1.0f),
                                meleeHasteTip.c_str(),
                                hero.primaryAttr == "str" && hero.meleeHastePct > 0.001f);
            std::string rangedHasteTip = std::format(
                "提高弓/弩/枪械远程攻击速度、加速猎人集中值恢复速率，并缩短远程读条技能施法时间。其中全能急速提供 {:+.1f}%。",
                hero.omniHastePct * 100.0f);
            DrawStatKeyValueRow("远程急速", std::format("{:+.1f}%", hero.rangedHastePct * 100.0f),
                                hero.rangedHastePct > 0.001f ? ImVec4(0.44f, 0.96f, 0.62f, 1.0f) : ImVec4(0.82f, 0.86f, 0.92f, 1.0f),
                                rangedHasteTip.c_str(),
                                hero.primaryAttr == "agi" && hero.rangedHastePct > 0.001f);
            DrawStatKeyValueRow("期望秒伤 (DPS)", std::format("{:.1f}", hero.expectedDps),
                                ImVec4(1.0f, 0.84f, 0.28f, 1.0f),
                                "综合普攻伤害、攻速、致命一击几率与暴击倍率的平均每秒输出。");
            std::string critTip = std::format(
                "物理普攻/技能基础暴击倍率为 2.00x（当前 x{:.2f}），法术伤害/治疗基础暴击倍率为 1.50x（当前 x{:.2f}）。高级装备的「暴击伤害」词条可同步提升两者倍率。",
                hero.critMult, hero.spellCritMult);
            DrawStatKeyValueRow("致命一击", std::format("{:.1f}% (物x{:.2f}/法x{:.2f})",
                                                        hero.critChance * 100.0f, hero.critMult, hero.spellCritMult),
                                ImVec4(1.0f, 0.62f, 0.26f, 1.0f),
                                critTip.c_str());
            DrawStatKeyValueRow("暴击伤害加成", std::format("+{:.0f}%", hero.bonusCritDamage * 100.0f),
                                hero.bonusCritDamage > 0.001f ? ImVec4(1.0f, 0.78f, 0.28f, 1.0f) : ImVec4(0.72f, 0.70f, 0.65f, 1.0f),
                                "来自史诗/传奇/神话装备、套装与附魔的额外暴击伤害倍率加成，同时作用于物理与法术暴击。");
            std::string hitTip;
            if (hero.dualWielding) {
                float mhMiss = std::max(0.0f, 0.15f - hero.hitChance);
                float ohMiss = std::max(0.0f, 0.30f - hero.hitChance);
                hitTip = std::format("降低双持普攻未命中率（双持基础惩罚：主手 15%、副手 30%）。当前实际未命中率：主手 {:.1f}%，副手 {:.1f}%。", mhMiss * 100.0f, ohMiss * 100.0f);
            } else {
                hitTip = "降低物理攻击未命中率。当前未双持武器，双持主手基础 Miss 15%、副手 30%，物理命中可直接抵消。";
            }
            DrawStatKeyValueRow("物理命中", std::format("+{:.1f}%", hero.hitChance * 100.0f),
                                ImVec4(0.98f, 0.84f, 0.46f, 1.0f), hitTip.c_str());
            std::string spellHitTip = std::format("降低法术技能未命中率。对敌方英雄基础法术抵抗 5%（当前未命中 {:.1f}%），对首领基础法术抵抗 15%（当前未命中 {:.1f}%），普通野怪无法抵抗法术。", hero.spellMissVsHero * 100.0f, hero.spellMissVsBoss * 100.0f);
            DrawStatKeyValueRow("法术命中", std::format("+{:.1f}%", hero.spellHitChance * 100.0f),
                                ImVec4(0.58f, 0.86f, 1.0f, 1.0f), spellHitTip.c_str());
            DrawStatKeyValueRow("法术强度倍率", std::format("{:.0f}%", hero.spellPower * 100.0f),
                                ImVec4(0.68f, 0.72f, 1.0f, 1.0f),
                                "对法术伤害与治疗效果生效的天赋/增益法术强度倍率系数（基础 100%%，不随智力重复放大）。");
            DrawStatKeyValueRow("移动速度", std::format("{:.2f} 码/秒", hero.moveSpeed),
                                ImVec4(0.75f, 0.95f, 0.72f, 1.0f),
                                "单位在战场上的实时移动速率。");
        }

        // Section 3: Defense & Survival
        if (ImGui::CollapsingHeader("防御与生存", ImGuiTreeNodeFlags_DefaultOpen)) {
            DrawStatKeyValueRow("护甲值", std::format("{:.1f} [{}]", hero.armor, ArmorTypeNameZh(hero.armorType)),
                                ImVec4(0.82f, 0.88f, 0.96f, 1.0f),
                                "高护甲可大幅减免受到的物理普通伤害。");
            DrawStatKeyValueRow("物理伤害减免", std::format("{:.1f}%", hero.physicalReduction * 100.0f),
                                ImVec4(0.48f, 0.94f, 0.62f, 1.0f),
                                "由当前护甲值换算得到的物理伤害减免百分比（上限 75%）。");
            DrawStatKeyValueRow("闪避几率", std::format("{:.1f}%", hero.dodgeChance * 100.0f),
                                ImVec4(0.60f, 0.92f, 1.0f, 1.0f),
                                "完全闪避敌方物理普通攻击的几率（上限 75%）。");
            DrawStatKeyValueRow("格挡几率 / 格挡值",
                                std::format("{:.1f}%  (-{:.0f} 伤)", hero.blockChance * 100.0f, hero.blockValue),
                                ImVec4(0.95f, 0.82f, 0.45f, 1.0f),
                                "装备盾牌时触发格挡并直接抵消固定物理伤害。");
            DrawStatKeyValueRow("通用魔法抗性", std::format("{:.1f}%", hero.magicResist * 100.0f),
                                ImVec4(0.76f, 0.64f, 1.0f, 1.0f),
                                "对全部非物理系法术伤害生效的基础抗性减免。");
            DrawStatKeyValueRow("PvP 韧性", std::format("{:.1f}%", hero.resilience * 100.0f),
                                ImVec4(0.98f, 0.72f, 0.34f, 1.0f),
                                "直接降低在 PvP 竞技场与决斗中受到的敌对玩家伤害（受规则上限 45% 钳制）。",
                                hero.resilience > 0.005f);
        }

        // Section 4: Six-School Resistances (Classic WoW Resistance Cards)
        if (ImGui::CollapsingHeader("六系魔法与物理抗性", ImGuiTreeNodeFlags_DefaultOpen)) {
            static constexpr DamageSchool kSchools[6] = {
                DamageSchool::Physical, DamageSchool::Frost,  DamageSchool::Fire,
                DamageSchool::Nature,   DamageSchool::Shadow, DamageSchool::Arcane
            };
            static constexpr const char* kSchoolAbbr[6] = { "物", "冰", "火", "自", "暗", "奥" };
            if (ImGui::BeginTable("WowResistGrid", 2, ImGuiTableFlags_SizingStretchSame)) {
                for (int si = 0; si < 6; ++si) {
                    if (si % 2 == 0) ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(si % 2);
                    DamageSchool sch = kSchools[si];
                    Color4 sc = DamageSchoolColor(sch);
                    float resVal = hero.schoolResists[static_cast<std::size_t>(sch)];
                    float effPct = (sch == DamageSchool::Physical)
                        ? resVal
                        : std::clamp(resVal + hero.magicResist, -0.5f, 0.90f);

                    ImVec2 rp0 = ImGui::GetCursorScreenPos();
                    float cardW = std::max(120.0f, ImGui::GetContentRegionAvail().x - 4.0f);
                    float cardH = 38.0f;
                    ImVec2 rp1{rp0.x + cardW, rp0.y + cardH};

                    ImGui::PushID(4700 + si);
                    ImGui::InvisibleButton("##resCard", ImVec2(cardW, cardH));
                    bool rHov = ImGui::IsItemHovered();
                    ImGui::PopID();

                    sdl->AddRectFilled(rp0, rp1, IM_COL32(20, 17, 15, 225), 4.0f);
                    ImU32 scU32 = IM_COL32(static_cast<int>(sc.r * 255), static_cast<int>(sc.g * 255), static_cast<int>(sc.b * 255), 255);
                    ImU32 scDark = IM_COL32(static_cast<int>(sc.r * 115), static_cast<int>(sc.g * 115), static_cast<int>(sc.b * 115), 245);
                    sdl->AddRect(rp0, rp1, rHov ? scU32 : IM_COL32(102, 82, 46, 175), 4.0f, 0, rHov ? 1.5f : 1.0f);

                    // Colored school medallion orb on the left
                    ImVec2 orb{rp0.x + 17.0f, rp0.y + cardH * 0.5f};
                    sdl->AddCircleFilled(orb, 11.5f, scDark, 18);
                    sdl->AddCircle(orb, 11.5f, scU32, 18, 1.6f);
                    ImVec2 ats = ImGui::CalcTextSize(kSchoolAbbr[si]);
                    sdl->AddText({orb.x - ats.x * 0.5f, orb.y - ats.y * 0.5f - 0.5f}, IM_COL32(255, 252, 240, 255), kSchoolAbbr[si]);

                    // School name + value + glossy resistance fill bar
                    std::string schLbl = std::format("{}抗性", DamageSchoolNameZh(sch));
                    std::string valLbl = std::format("{:.0f}%", resVal * 100.0f);
                    sdl->AddText({rp0.x + 34.0f, rp0.y + 3.0f}, IM_COL32(236, 226, 202, 245), schLbl.c_str());
                    ImVec2 vts = ImGui::CalcTextSize(valLbl.c_str());
                    sdl->AddText({rp1.x - vts.x - 7.0f, rp0.y + 3.0f},
                                 resVal > 0.005f ? scU32 : IM_COL32(165, 158, 142, 220), valLbl.c_str());

                    ImVec2 bar0{rp0.x + 34.0f, rp0.y + 23.0f};
                    ImVec2 bar1{rp1.x - 7.0f, rp0.y + 31.0f};
                    float barRatio = std::clamp(resVal / 0.85f, 0.0f, 1.0f);
                    DrawMiniGlossyBar(sdl, bar0, bar1, barRatio, scU32, scDark, "");

                    if (rHov) {
                        ImGui::BeginTooltip();
                        ImGui::TextColored(ImVec4(sc.r, sc.g, sc.b, 1.0f), "%s系抗性: %.1f%%",
                                           DamageSchoolNameZh(sch), resVal * 100.0f);
                        if (sch == DamageSchool::Physical) {
                            ImGui::Text("额外物理系抗性: %.1f%% (另叠加护甲减伤 %.1f%%)",
                                        resVal * 100.0f, hero.physicalReduction * 100.0f);
                        } else {
                            ImGui::Text("单系抗性: %.1f%%  |  通用法抗: %.1f%%",
                                        resVal * 100.0f, hero.magicResist * 100.0f);
                            ImGui::TextColored(ImVec4(0.30f, 0.96f, 0.48f, 1.0f), "综合减伤估算: %.1f%%", effPct * 100.0f);
                        }
                        ImGui::EndTooltip();
                    }
                }
                ImGui::EndTable();
            }
        }

        // Section 4B: Weapon Skills Proficiency (Classic WoW Weapon Skill Bars)
        if (hero.isHero && !hero.weaponSkills.empty() &&
            ImGui::CollapsingHeader("武器技能熟练度", ImGuiTreeNodeFlags_DefaultOpen)) {
            std::string mhSummary = (hero.mainHandWeaponSkillBonus > 0)
                ? std::format("{} ({}/{} +{})", WeaponTypeNameZh(hero.mainHandWeaponType),
                              hero.mainHandWeaponSkill - hero.mainHandWeaponSkillBonus,
                              hero.mainHandWeaponSkillMax, hero.mainHandWeaponSkillBonus)
                : std::format("{} ({}/{})", WeaponTypeNameZh(hero.mainHandWeaponType),
                              hero.mainHandWeaponSkill, hero.mainHandWeaponSkillMax);
            DrawStatKeyValueRow("当前主手熟练度", mhSummary,
                                hero.mainHandWeaponSkillBonus > 0 ? ImVec4(0.32f, 0.98f, 0.50f, 1.0f)
                                                                  : ImVec4(1.0f, 0.86f, 0.36f, 1.0f),
                                "基础上限 = 英雄等级 × 5（Lv.60 为 300）。实战攻击持续提升熟练度；武器技能越高，对高防御首领的未命中、闪避、招架惩罚越低，并大幅缓解偏斜减伤（305 技能显著改善，308 接近满伤）。",
                                true);

            for (const auto& ws : hero.weaponSkills) {
                const bool activeWp = ws.equippedMain || ws.equippedOff;
                ImVec2 wp0 = ImGui::GetCursorScreenPos();
                const float rowW = std::max(140.0f, ImGui::GetContentRegionAvail().x - 2.0f);
                const float rowH = 21.0f;
                ImVec2 wp1{wp0.x + rowW, wp0.y + rowH};

                ImGui::PushID(5200 + static_cast<int>(ws.weaponType));
                ImGui::InvisibleButton("##wsRow", ImVec2(rowW, rowH));
                const bool wHov = ImGui::IsItemHovered();
                ImGui::PopID();

                const float ratio = std::clamp(static_cast<float>(ws.current) / static_cast<float>(std::max(1, ws.maxBase)), 0.0f, 1.0f);
                const ImU32 fillTop = activeWp ? IM_COL32(214, 152, 42, 235) : IM_COL32(62, 108, 168, 220);
                const ImU32 fillBot = activeWp ? IM_COL32(138, 86, 18, 235) : IM_COL32(34, 62, 106, 220);
                DrawMiniGlossyBar(sdl, wp0, wp1, ratio, fillTop, fillBot, "");
                sdl->AddRect(wp0, wp1, activeWp ? IM_COL32(252, 214, 104, 240)
                                                : (wHov ? IM_COL32(180, 198, 225, 220) : IM_COL32(96, 82, 54, 170)),
                             3.0f, 0, activeWp ? 1.4f : 1.0f);

                std::string leftLbl = ws.name;
                if (ws.equippedMain) leftLbl += " [主手]";
                else if (ws.equippedOff) leftLbl += " [副手]";
                sdl->AddText({wp0.x + 7.0f, wp0.y + 3.0f},
                             activeWp ? IM_COL32(255, 244, 200, 255) : IM_COL32(232, 228, 216, 245),
                             leftLbl.c_str());

                std::string rightLbl = (ws.bonus > 0)
                    ? std::format("{}/{} (+{})", ws.current, ws.maxBase, ws.bonus)
                    : std::format("{}/{}", ws.current, ws.maxBase);
                ImVec2 rsz = ImGui::CalcTextSize(rightLbl.c_str());
                sdl->AddText({wp1.x - rsz.x - 7.0f, wp0.y + 3.0f},
                             ws.bonus > 0 ? IM_COL32(102, 255, 138, 255) : IM_COL32(246, 238, 212, 250),
                             rightLbl.c_str());

                if (wHov) {
                    const int32_t bossDef = (hero.heroLevel + 3) * 5;
                    const float glanceMult = SimWorld::ComputeGlancingDamageMult(ws.effective, bossDef);
                    ImGui::BeginTooltip();
                    ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "%s 熟练度: %d (基础 %d/%d, 装备加成 +%d)",
                                       ws.name.c_str(), ws.effective, ws.current, ws.maxBase, ws.bonus);
                    ImGui::Text("对高 3 级首领（防御 %d）偏斜伤害系数: %.0f%%", bossDef, glanceMult * 100.0f);
                    ImGui::EndTooltip();
                }
            }
            ImGui::Spacing();
        }

        // Section 5: Active Set Bonuses
        if (ImGui::CollapsingHeader("套装效果", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (hero.activeSets.empty()) {
                ImGui::TextDisabled("尚未穿戴任何套装部件。装备 2/4/6 件同系列套装可激活强力特效。");
            } else {
                for (const auto& s : hero.activeSets) {
                    auto sTex = renderer.getHdSetIconTexture(s.setId);
                    if (sTex) {
                        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(sTex)), ImVec2(28, 28));
                        ImGui::SameLine(0.0f, 8.0f);
                    }
                    ImGui::BeginGroup();
                    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f), "%s (%d件)", s.displayName.c_str(), s.equippedCount);
                    if (const BakedSetProto* sp = sim.objectDB().getSetById(ProtoId(s.setId))) {
                        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 360.0f);
                        ImGui::TextColored(s.tier2Active ? ImVec4(0.22f, 0.96f, 0.36f, 1.0f) : ImVec4(0.55f, 0.54f, 0.50f, 1.0f),
                                           "(2) %s", FormatSetTier2(*sp).c_str());
                        ImGui::TextColored(s.tier4Active ? ImVec4(0.22f, 0.96f, 0.36f, 1.0f) : ImVec4(0.55f, 0.54f, 0.50f, 1.0f),
                                           "(4) %s", FormatSetTier4(*sp).c_str());
                        if (HasSetTier6(*sp)) {
                        ImGui::TextColored(s.tier6Active ? ImVec4(0.22f, 0.96f, 0.36f, 1.0f) : ImVec4(0.55f, 0.54f, 0.50f, 1.0f),
                                           "(6) %s", FormatSetTier6(*sp).c_str());
                        }
                        ImGui::PopTextWrapPos();
                    }
                    ImGui::EndGroup();
                    ImGui::Separator();
                }
            }
        }

        // Active Buffs & Debuffs summary: draw with real dispel borders, timers and stacks
        if (!hero.buffViews.empty() && ImGui::CollapsingHeader("当前增益与减益")) {
            WowBuffStripOptions opts;
            opts.iconSize = 26.0f;
            opts.maxPerRow = 12;
            auto drawGroup = [&](bool harmful, const char* label) {
                bool any = false;
                for (const auto& b : hero.buffViews) if (b.isHarmful == harmful) { any = true; break; }
                if (!any) return;
                ImGui::TextColored(harmful ? ImVec4(1.0f, 0.45f, 0.42f, 1.0f) : ImVec4(0.48f, 0.95f, 0.62f, 1.0f), "%s", label);
                ImGui::Spacing();
                ImDrawList* dl = ImGui::GetWindowDrawList();
                ImVec2 start = ImGui::GetCursorScreenPos();
                int idx = 0;
                std::vector<const ActiveBuffView*> items;
                for (const auto& b : hero.buffViews) if (b.isHarmful == harmful) items.push_back(&b);
                std::stable_sort(items.begin(), items.end(), [](const ActiveBuffView* a, const ActiveBuffView* b) {
                    return a->remainingSec < b->remainingSec;
                });
                for (const auto* b : items) {
                    const int col = idx % opts.maxPerRow;
                    const int row = idx / opts.maxPerRow;
                    ImVec2 p0{start.x + col * (opts.iconSize + opts.gap), start.y + row * (opts.iconSize + opts.gap)};
                    ImGui::PushID(idx + (harmful ? 1000 : 0));
                    DrawWowBuffIcon(dl, *b, p0, renderer, opts, false, false);
                    ImGui::PopID();
                    ++idx;
                }
                const int rows = (idx + opts.maxPerRow - 1) / opts.maxPerRow;
                ImGui::Dummy(ImVec2(opts.maxPerRow * (opts.iconSize + opts.gap), rows * (opts.iconSize + opts.gap) + 4.0f));
            };
            drawGroup(false, "增益效果 (Buff)");
            drawGroup(true, "减益效果 (Debuff)");
        }
    }
    ImGui::EndChild();

    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

} // namespace wce
