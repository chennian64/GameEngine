#include "WowUi/WowTalentTree.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <unordered_map>
#include <vector>

namespace wce {
namespace {

struct SpecTheme {
    ImU32 topBg;
    ImU32 botBg;
    ImU32 accent;
    ImU32 glow;
    const char* tagline;
};

SpecTheme ResolveBranchTheme(std::string_view branch) {
    if (branch == "冰霜") return {IM_COL32(18, 34, 54, 232), IM_COL32(10, 16, 26, 245), IM_COL32(92, 206, 255, 255), IM_COL32(55, 168, 255, 52), "极寒控场 · 暴击碎裂"};
    if (branch == "火焰") return {IM_COL32(52, 24, 14, 232), IM_COL32(22, 11, 8, 245),  IM_COL32(255, 132, 48, 255), IM_COL32(255, 102, 32, 52), "炽热引燃 · 爆发灼烧"};
    if (branch == "神圣") return {IM_COL32(48, 40, 18, 232), IM_COL32(20, 17, 10, 245), IM_COL32(255, 224, 112, 255),IM_COL32(255, 212, 86, 48), "圣光庇护 · 群体续航"};
    if (branch == "暗影") return {IM_COL32(36, 18, 52, 232), IM_COL32(16, 9, 24, 245),  IM_COL32(196, 110, 255, 255),IM_COL32(168, 82, 255, 52), "虚空侵蚀 · 精神爆发"};
    if (branch == "武器") return {IM_COL32(52, 22, 18, 232), IM_COL32(22, 11, 10, 245), IM_COL32(236, 112, 78, 255), IM_COL32(228, 86, 56, 48),  "重刃斩杀 · 旋风摧锋"};
    if (branch == "防护") return {IM_COL32(26, 36, 48, 232), IM_COL32(13, 17, 22, 245), IM_COL32(152, 198, 242, 255),IM_COL32(118, 168, 230, 46),"坚盾壁垒 · 钢铁承伤"};
    if (branch == "刺杀") return {IM_COL32(22, 44, 24, 232), IM_COL32(11, 20, 12, 245), IM_COL32(116, 232, 92, 255), IM_COL32(82, 214, 64, 48),  "剧毒淬刃 · 致命暴击"};
    if (branch == "敏锐") return {IM_COL32(32, 22, 46, 232), IM_COL32(14, 11, 22, 245), IM_COL32(182, 132, 248, 255),IM_COL32(150, 96, 240, 48), "暗影潜行 · 灵动绝杀"};
    if (branch == "痛苦") return {IM_COL32(28, 38, 24, 232), IM_COL32(13, 18, 12, 245), IM_COL32(146, 226, 104, 255),IM_COL32(116, 205, 76, 46), "诅咒凋零 · 灵魂汲取"};
    if (branch == "毁灭") return {IM_COL32(52, 22, 24, 232), IM_COL32(22, 10, 12, 245), IM_COL32(255, 112, 74, 255), IM_COL32(255, 86, 48, 52),  "混乱邪焰 · 毁天灭地"};
    if (branch == "惩戒") return {IM_COL32(52, 38, 16, 232), IM_COL32(22, 16, 8, 245),  IM_COL32(255, 202, 74, 255), IM_COL32(255, 186, 52, 52), "圣光裁决 · 复仇风暴"};
    if (branch == "平衡") return {IM_COL32(24, 30, 54, 232), IM_COL32(12, 14, 26, 245), IM_COL32(142, 178, 255, 255),IM_COL32(110, 152, 255, 50),"日月星蚀 · 星辰坠落"};
    if (branch == "恢复") return {IM_COL32(18, 44, 28, 232), IM_COL32(9, 20, 14, 245),  IM_COL32(84, 232, 146, 255), IM_COL32(58, 214, 122, 48), "自然生机 · 宁静复苏"};
    if (branch == "元素") return {IM_COL32(18, 36, 54, 232), IM_COL32(9, 16, 26, 245),  IM_COL32(72, 198, 255, 255), IM_COL32(48, 168, 255, 52), "雷霆过载 · 熔岩裂地"};
    if (branch == "增强") return {IM_COL32(22, 32, 52, 232), IM_COL32(11, 15, 24, 245), IM_COL32(102, 176, 255, 255),IM_COL32(74, 148, 248, 48), "风暴双持 · 先祖嗜血"};
    if (branch == "射击") return {IM_COL32(26, 40, 22, 232), IM_COL32(12, 19, 10, 245), IM_COL32(158, 226, 98, 255), IM_COL32(124, 204, 72, 48), "百步穿杨 · 致命齐射"};
    if (branch == "野兽控制") return {IM_COL32(46, 30, 16, 232), IM_COL32(20, 14, 8, 245), IM_COL32(246, 168, 72, 255), IM_COL32(236, 144, 48, 50), "兽王羁绊 · 狂野怒火"};
    if (branch == "生存") return {IM_COL32(22, 40, 26, 232), IM_COL32(10, 18, 12, 245), IM_COL32(104, 224, 122, 255),IM_COL32(76, 196, 94, 42),  "坚韧体魄 · 铁壁生存"};
    if (branch == "战斗") return {IM_COL32(46, 24, 18, 232), IM_COL32(20, 11, 9, 245),  IM_COL32(242, 132, 76, 255), IM_COL32(226, 104, 52, 44), "凌厉攻势 · 暴击精通"};
    if (branch == "奥术") return {IM_COL32(28, 24, 52, 232), IM_COL32(13, 11, 24, 245), IM_COL32(168, 146, 255, 255),IM_COL32(138, 114, 255, 46),"秘法智慧 · 法力涌动"};
    if (branch == "戒律") return {IM_COL32(30, 36, 50, 232), IM_COL32(14, 17, 24, 245), IM_COL32(196, 220, 255, 255),IM_COL32(150, 186, 250, 46),"真言庇护 · 群体吸收"};
    if (branch == "狂怒") return {IM_COL32(56, 20, 18, 232), IM_COL32(24, 10, 9, 245),  IM_COL32(255, 96, 72, 255),  IM_COL32(240, 72, 52, 50),  "双刃狂怒 · 浴血爆发"};
    if (branch == "恶魔学识") return {IM_COL32(34, 20, 48, 232), IM_COL32(15, 9, 22, 245), IM_COL32(180, 108, 255, 255),IM_COL32(140, 74, 236, 48),"恶魔召唤 · 邪能统御"};
    if (branch == "野性") return {IM_COL32(24, 40, 30, 232), IM_COL32(11, 18, 13, 245), IM_COL32(120, 226, 152, 255),IM_COL32(84, 198, 118, 44),"原始野性 · 撕咬绞杀"};
    if (branch == "坚韧") return {IM_COL32(22, 40, 26, 232), IM_COL32(10, 18, 12, 245), IM_COL32(104, 224, 122, 255),IM_COL32(76, 196, 94, 42),  "坚韧体魄 · 铁壁生存"};
    if (branch == "战技") return {IM_COL32(46, 24, 18, 232), IM_COL32(20, 11, 9, 245),  IM_COL32(242, 132, 76, 255), IM_COL32(226, 104, 52, 44), "凌厉攻势 · 暴击精通"};
    if (branch == "秘法") return {IM_COL32(28, 24, 52, 232), IM_COL32(13, 11, 24, 245), IM_COL32(168, 146, 255, 255),IM_COL32(138, 114, 255, 46),"秘法智慧 · 法力涌动"};
    return {IM_COL32(34, 28, 20, 232), IM_COL32(16, 13, 10, 245), IM_COL32(228, 186, 86, 255), IM_COL32(212, 168, 68, 42), "英雄成长专精"};
}

ImVec4 ClassTitleColor(HeroClass hc) {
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

void DrawOrnateTalentBox(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float r = 6.0f) {
    dl->AddRectFilledMultiColor(p0, p1,
                                IM_COL32(26, 22, 19, 242), IM_COL32(26, 22, 19, 242),
                                IM_COL32(13, 11, 10, 248), IM_COL32(13, 11, 10, 248));
    dl->AddRect(p0, p1, IM_COL32(198, 156, 74, 235), r, 0, 1.6f);
    dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f}, IM_COL32(255, 224, 140, 38), std::max(0.0f, r - 1.0f), 0, 1.0f);
}

void EmitRankBonusLines(const TalentNodeView& tn, int32_t rank, ImVec4 col) {
    float mult = static_cast<float>(rank);
    if (tn.staPerRank > 0.01f)      ImGui::TextColored(col, "  • 耐力 +%.0f", tn.staPerRank * mult);
    if (tn.strPerRank > 0.01f)      ImGui::TextColored(col, "  • 力量 +%.0f", tn.strPerRank * mult);
    if (tn.agiPerRank > 0.01f)      ImGui::TextColored(col, "  • 敏捷 +%.0f", tn.agiPerRank * mult);
    if (tn.intPerRank > 0.01f)      ImGui::TextColored(col, "  • 智力 +%.0f", tn.intPerRank * mult);
    if (tn.spiPerRank > 0.01f)      ImGui::TextColored(col, "  • 精神 +%.0f", tn.spiPerRank * mult);
    if (tn.hpPerRank > 0.01f)       ImGui::TextColored(col, "  • 最大生命值 +%.0f", tn.hpPerRank * mult);
    if (tn.armorPerRank > 0.01f)    ImGui::TextColored(col, "  • 护甲值 +%.1f", tn.armorPerRank * mult);
    if (tn.dmgPctPerRank > 0.001f)  ImGui::TextColored(col, "  • 攻击伤害 +%.0f%%", tn.dmgPctPerRank * mult * 100.0f);
    if (tn.attackPowerPerRank > 0.01f) ImGui::TextColored(col, "  • 攻击强度 +%.0f", tn.attackPowerPerRank * mult);
    if (tn.spellDamagePerRank > 0.01f) ImGui::TextColored(col, "  • 法术强度 +%.0f", tn.spellDamagePerRank * mult);
    if (tn.spellPwrPerRank > 0.001f)ImGui::TextColored(col, "  • 法术强度倍率 +%.1f%%", tn.spellPwrPerRank * mult * 100.0f);
    if (tn.hitPerRank > 0.001f)     ImGui::TextColored(col, "  • 物理命中 +%.1f%%", tn.hitPerRank * mult * 100.0f);
    if (tn.spellHitPerRank > 0.001f)ImGui::TextColored(col, "  • 法术命中 +%.1f%%", tn.spellHitPerRank * mult * 100.0f);
    if (tn.critPerRank > 0.001f)    ImGui::TextColored(col, "  • 致命一击几率 +%.1f%%", tn.critPerRank * mult * 100.0f);
    if (tn.dodgePerRank > 0.001f)   ImGui::TextColored(col, "  • 闪避几率 +%.1f%%", tn.dodgePerRank * mult * 100.0f);
    if (tn.parryPerRank > 0.001f)   ImGui::TextColored(col, "  • 招架几率 +%.1f%%", tn.parryPerRank * mult * 100.0f);
    if (tn.blockChancePerRank > 0.001f) ImGui::TextColored(col, "  • 格挡几率 +%.1f%%", tn.blockChancePerRank * mult * 100.0f);
    if (tn.blockValuePerRank > 0.01f)   ImGui::TextColored(col, "  • 格挡值 +%.0f", tn.blockValuePerRank * mult);
    if (tn.healPctPerRank > 0.001f)     ImGui::TextColored(col, "  • 治疗效果 +%.0f%%", tn.healPctPerRank * mult * 100.0f);
    if (tn.spellDurationPctPerRank > 0.001f) ImGui::TextColored(col, "  • 法术持续时间 +%.0f%%", tn.spellDurationPctPerRank * mult * 100.0f);
    if (tn.mp5PerRank > 0.01f)          ImGui::TextColored(col, "  • 每 5 秒回复法力 +%.0f", tn.mp5PerRank * mult);
    if (tn.threatPctPerRank > 0.0001f)  ImGui::TextColored(col, "  • 造成的仇恨 +%.1f%%", tn.threatPctPerRank * mult * 100.0f);
    if (tn.spellHastePerRank > 0.001f)  ImGui::TextColored(col, "  • 法术急速 +%.1f%%", tn.spellHastePerRank * mult * 100.0f);
    if (tn.meleeHastePerRank > 0.001f)  ImGui::TextColored(col, "  • 近战急速 +%.1f%%", tn.meleeHastePerRank * mult * 100.0f);
    if (tn.rangedHastePerRank > 0.001f) ImGui::TextColored(col, "  • 远程急速 +%.1f%%", tn.rangedHastePerRank * mult * 100.0f);
    if (tn.hastePerRank > 0.001f)       ImGui::TextColored(col, "  • 急速 +%.1f%%", tn.hastePerRank * mult * 100.0f);
    if (tn.weaponSkillPerRank > 0)      ImGui::TextColored(col, "  • 武器技能 +%d", tn.weaponSkillPerRank * rank);

    if (!tn.enhanceAbilityIds.empty()) {
        ImVec4 skillCol(0.42f, 0.88f, 1.0f, 1.0f);
        ImGui::TextColored(skillCol, "  ✦ 强化技能 [%s]:",
                           tn.enhanceAbilityNames.empty() ? tn.enhanceAbilityIds.c_str() : tn.enhanceAbilityNames.c_str());
        if (tn.abilityDmgPctPerRank > 0.001f) {
            ImGui::TextColored(skillCol, "      伤害 / 治疗 +%.0f%%", tn.abilityDmgPctPerRank * mult * 100.0f);
        }
        if (tn.abilityCdPctPerRank > 0.001f) {
            ImGui::TextColored(skillCol, "      冷却时间 -%.0f%%", tn.abilityCdPctPerRank * mult * 100.0f);
        }
        if (tn.abilityManaPctPerRank > 0.001f) {
            ImGui::TextColored(skillCol, "      资源消耗 -%.0f%%", tn.abilityManaPctPerRank * mult * 100.0f);
        }
        if (tn.abilityCritPerRank > 0.001f) {
            ImGui::TextColored(skillCol, "      该技能暴击率 +%.1f%%", tn.abilityCritPerRank * mult * 100.0f);
        }
        if (tn.abilityRadiusPctPerRank > 0.001f) {
            ImGui::TextColored(skillCol, "      范围半径 +%.0f%%", tn.abilityRadiusPctPerRank * mult * 100.0f);
        }
        if (tn.abilityRangePctPerRank > 0.001f) {
            ImGui::TextColored(skillCol, "      施法距离 +%.0f%%", tn.abilityRangePctPerRank * mult * 100.0f);
        }
        if (tn.abilityCastTimePctPerRank > 0.001f) {
            ImGui::TextColored(skillCol, "      吟唱时间 -%.0f%%", tn.abilityCastTimePctPerRank * mult * 100.0f);
        }
    }
}

void DrawWowTalentTooltip(const TalentNodeView& tn,
                          const UnitInspectorView& hero,
                          const BakedObjectDB& db,
                          SceneRenderer& renderer,
                          bool prereqMet) {
    bool maxed = (tn.currentRank >= tn.maxRank);
    bool isUnlock = !tn.unlockAbilityId.empty();
    bool isSkillEnh = !tn.enhanceAbilityIds.empty();
    bool keystone = (tn.tier >= 7 || isUnlock);
    ImVec4 bdCol = maxed ? ImVec4(1.0f, 0.82f, 0.24f, 1.0f)
                 : (tn.canLearn ? ImVec4(0.32f, 0.96f, 0.42f, 1.0f) : ImVec4(0.58f, 0.48f, 0.28f, 0.92f));

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.045f, 0.052f, 0.082f, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, bdCol);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.6f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 9.0f));
    ImGui::BeginTooltip();

    // Header: HD Icon + Title + Tier / Rank
    auto icTex = renderer.getHdTalentIconTexture(tn.talentId);
    const float icSz = 36.0f;
    ImVec2 ip0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ip0, {ip0.x + icSz, ip0.y + icSz}, IM_COL32(14, 12, 10, 245), 4.0f);
    if (icTex) {
        dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(icTex)),
                            {ip0.x + 2, ip0.y + 2}, {ip0.x + icSz - 2, ip0.y + icSz - 2},
                            {0, 0}, {1, 1}, IM_COL32_WHITE, 3.0f);
    }
    dl->AddRect(ip0, {ip0.x + icSz, ip0.y + icSz}, ImGui::ColorConvertFloat4ToU32(bdCol), 4.0f, 0, 1.6f);
    ImGui::Dummy(ImVec2(icSz, icSz));
    ImGui::SameLine(0.0f, 8.0f);

    const char* stageTag = isUnlock ? " (顶点解锁新技能)"
                         : (isSkillEnh ? " (纯技能强化)" : " (单项属性专精)");
    ImGui::BeginGroup();
    ImGui::TextColored(keystone ? ImVec4(1.0f, 0.82f, 0.28f, 1.0f) : ImVec4(0.98f, 0.96f, 0.88f, 1.0f),
                       "%s%s", keystone ? "★ " : "", tn.displayName.c_str());
    ImGui::TextColored(ImVec4(0.86f, 0.78f, 0.56f, 1.0f), "%s系 · 第 %d 层%s  |  等级 %d / %d",
                       tn.branch.c_str(), tn.tier, stageTag, tn.currentRank, tn.maxRank);
    ImGui::EndGroup();

    ImGui::Separator();

    // Dual-Stage WoW Rank Effect Display
    if (tn.currentRank > 0) {
        ImGui::TextColored(ImVec4(0.24f, 0.96f, 0.36f, 1.0f), "当前等级效果 (%d/%d):", tn.currentRank, tn.maxRank);
        EmitRankBonusLines(tn, tn.currentRank, ImVec4(0.24f, 0.96f, 0.36f, 1.0f));
    }
    if (!maxed) {
        if (tn.currentRank > 0) ImGui::Spacing();
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.32f, 1.0f),
                           tn.currentRank == 0 ? "第 1 级效果:" : "下一等级效果 (%d/%d):",
                           tn.currentRank + 1, tn.maxRank);
        EmitRankBonusLines(tn, tn.currentRank + 1, ImVec4(0.96f, 0.88f, 0.58f, 1.0f));
    }

    // Keystone New Ability Unlock Preview
    if (isUnlock) {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(1.0f, 0.80f, 0.22f, 1.0f), "★ 习得解锁全新技能: %s",
                           tn.unlockAbilityName.empty() ? tn.unlockAbilityId.c_str() : tn.unlockAbilityName.c_str());
        if (const auto* abp = db.getAbilityById(ProtoId(tn.unlockAbilityId))) {
            if (abp->damageAtLevel(1) > 0.01f) {
                ImGui::TextColored(ImVec4(0.92f, 0.86f, 0.68f, 1.0f),
                                   "  [%s] %s系 · 基础伤害 %.0f · 冷却 %.1fs · 消耗 %.0f",
                                   abp->hotkey.c_str(), DamageSchoolNameZh(abp->damageSchool),
                                   abp->damageAtLevel(1), abp->cooldownAtLevel(1), abp->manaCostAtLevel(1));
            } else if (abp->healAtLevel(1) > 0.01f) {
                ImGui::TextColored(ImVec4(0.54f, 0.96f, 0.66f, 1.0f),
                                   "  [%s] %s系 · 基础治疗 %.0f · 冷却 %.1fs · 消耗 %.0f",
                                   abp->hotkey.c_str(), DamageSchoolNameZh(abp->damageSchool),
                                   abp->healAtLevel(1), abp->cooldownAtLevel(1), abp->manaCostAtLevel(1));
            } else {
                ImGui::TextColored(ImVec4(0.76f, 0.88f, 1.0f, 1.0f),
                                   "  [%s] %s系 · 冷却 %.1fs · 消耗 %.0f",
                                   abp->hotkey.c_str(), DamageSchoolNameZh(abp->damageSchool),
                                   abp->cooldownAtLevel(1), abp->manaCostAtLevel(1));
            }
            ImGui::TextDisabled("  (学习后自动加入法术书与底部天赋技能栏，洗点重置自动回收)");
        }
    }

    // Unlock requirement diagnostics
    bool hasWarn = false;
    if (!maxed) {
        if (hero.heroLevel < tn.reqHeroLevel) {
            if (!hasWarn) { ImGui::Spacing(); hasWarn = true; }
            ImGui::TextColored(ImVec4(1.0f, 0.32f, 0.28f, 1.0f), "需要英雄等级: Lv.%d (当前 Lv.%d)", tn.reqHeroLevel, hero.heroLevel);
        }
        if (tn.reqBranchPoints > 0 && tn.branchPointsSpent < tn.reqBranchPoints) {
            if (!hasWarn) { ImGui::Spacing(); hasWarn = true; }
            ImGui::TextColored(ImVec4(1.0f, 0.32f, 0.28f, 1.0f), "需要本系已投入点数: %d 点 (当前 %d 点)",
                               tn.reqBranchPoints, tn.branchPointsSpent);
        } else if (tn.reqBranchPoints > 0) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.45f, 0.88f, 0.52f, 0.92f), "✓ 本系点数已满足: %d / %d",
                               tn.branchPointsSpent, tn.reqBranchPoints);
        }
        if (!tn.prereqId.empty() && !prereqMet) {
            if (!hasWarn) { ImGui::Spacing(); hasWarn = true; }
            ImGui::TextColored(ImVec4(1.0f, 0.32f, 0.28f, 1.0f), "需要前置天赋: %s (至少 1 级)",
                               tn.prereqName.empty() ? tn.prereqId.c_str() : tn.prereqName.c_str());
        } else if (!tn.prereqId.empty()) {
            ImGui::TextColored(ImVec4(0.45f, 0.88f, 0.52f, 0.92f), "✓ 前置天赋已满足: %s",
                               tn.prereqName.empty() ? tn.prereqId.c_str() : tn.prereqName.c_str());
        }
    }

    ImGui::Separator();
    if (maxed) {
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.28f, 1.0f), "✦ 该天赋已达最高等级");
    } else if (tn.canLearn) {
        ImGui::TextColored(ImVec4(0.28f, 0.98f, 0.42f, 1.0f), "左键点击学习此天赋 (+1 级)");
    } else if (hero.talentPoints <= 0) {
        ImGui::TextColored(ImVec4(0.96f, 0.64f, 0.28f, 1.0f), "可用天赋点不足 (英雄升级获取天赋点)");
    } else {
        ImGui::TextDisabled("尚未满足解锁条件");
    }

    ImGui::EndTooltip();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

std::string TrimShortLabel(const std::string& s) {
    // Remove trailing "（XX专属）" suffix so the node caption beneath the icon stays super crisp
    if (auto pos = s.find("（"); pos != std::string::npos && pos > 0) {
        return s.substr(0, pos);
    }
    return s;
}

} // namespace

void DrawWowTalentTreeWindow(bool* pOpen,
                             WowTalentTreeState& state,
                             const UnitInspectorView& hero,
                             EntityHandle heroHandle,
                             SimWorld& sim,
                             SceneRenderer& renderer,
                             AudioEngine& audio,
                             float animTimeSec) {
    if (!pOpen || !*pOpen) return;

    ImGui::SetNextWindowSize(ImVec2(1100.0f, 660.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(980.0f, 560.0f), ImVec2(1460.0f, 880.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.064f, 0.056f, 0.050f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.76f, 0.59f, 0.28f, 0.92f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.8f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));

    if (!ImGui::Begin("英雄专精与天赋树 [T]", pOpen, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    ImDrawList* wdl = ImGui::GetWindowDrawList();
    std::string_view clsKey = HeroClassKey(hero.heroClass);

    // Build rank lookup & branch point tallies
    std::unordered_map<std::string, int32_t> rankById;
    std::vector<std::string> classBranches;
    std::vector<std::string> univBranches;
    std::unordered_map<std::string, int32_t> branchSpent;
    std::unordered_map<std::string, std::string> branchRootTalentId;
    int32_t totalClassSpent = 0;
    int32_t totalUnivSpent = 0;

    for (const auto& tn : hero.talents) {
        rankById[tn.talentId] = tn.currentRank;
        branchSpent[tn.branch] += tn.currentRank;
        if (tn.tier == 1 && !branchRootTalentId.contains(tn.branch)) {
            branchRootTalentId[tn.branch] = tn.talentId;
        }
        if (tn.isClassTalent) {
            totalClassSpent += tn.currentRank;
            if (std::find(classBranches.begin(), classBranches.end(), tn.branch) == classBranches.end()) {
                classBranches.push_back(tn.branch);
            }
        } else {
            totalUnivSpent += tn.currentRank;
            if (std::find(univBranches.begin(), univBranches.end(), tn.branch) == univBranches.end()) {
                univBranches.push_back(tn.branch);
            }
        }
    }
    if (classBranches.empty()) state.activeTab = 1;

    // =========================================================================
    // 1. TOP ORNATE WOW TALENT HEADER BANNER
    // =========================================================================
    {
        ImVec2 h0 = ImGui::GetCursorScreenPos();
        float hw = ImGui::GetContentRegionAvail().x;
        float hh = 60.0f;
        ImVec2 h1{h0.x + hw, h0.y + hh};
        DrawOrnateTalentBox(wdl, h0, h1, 6.0f);

        // Class Emblem Medallion
        ImVec2 embCtr{h0.x + 31.0f, h0.y + hh * 0.5f};
        wdl->AddCircleFilled(embCtr, 22.0f, IM_COL32(16, 13, 11, 250), 28);
        auto embTex = renderer.getHdClassEmblemTexture(clsKey);
        if (!embTex) embTex = renderer.getHdPortraitTexture(hero.modelKind.empty() ? clsKey : std::string_view(hero.modelKind));
        if (embTex) {
            wdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(embTex)),
                                 {embCtr.x - 19, embCtr.y - 19}, {embCtr.x + 19, embCtr.y + 19},
                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 19.0f);
        }
        wdl->AddCircle(embCtr, 22.0f, IM_COL32(218, 176, 84, 255), 28, 2.2f);

        // Hero title & Spec point breakdown (classic WoW "冰霜 3 / 火焰 2 · 通用 1" summary)
        ImGui::SetCursorScreenPos({h0.x + 64.0f, h0.y + 8.0f});
        ImGui::TextColored(ClassTitleColor(hero.heroClass), "%s · %s专精天赋",
                           hero.displayName.c_str(), HeroClassNameZh(hero.heroClass));
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "Lv.%d", hero.heroLevel);

        std::string distStr;
        for (std::size_t i = 0; i < classBranches.size(); ++i) {
            if (i > 0) distStr += " / ";
            distStr += std::format("{} {}", classBranches[i], branchSpent[classBranches[i]]);
        }
        if (!univBranches.empty()) {
            if (!distStr.empty()) distStr += "   ·   ";
            distStr += std::format("通用 {}", totalUnivSpent);
        }
        ImGui::SetCursorScreenPos({h0.x + 64.0f, h0.y + 32.0f});
        ImGui::TextColored(ImVec4(0.86f, 0.80f, 0.65f, 1.0f), "已投入点数: %s", distStr.c_str());

        // Right-side Available Talent Points Badge + Reset Button
        ImVec2 pt0{h1.x - 252.0f, h0.y + 9.0f};
        ImVec2 pt1{h1.x - 116.0f, h1.y - 9.0f};
        bool hasPts = hero.talentPoints > 0;
        wdl->AddRectFilledMultiColor(pt0, pt1,
                                     hasPts ? IM_COL32(82, 58, 16, 240) : IM_COL32(30, 26, 22, 235),
                                     hasPts ? IM_COL32(58, 40, 12, 240) : IM_COL32(22, 19, 16, 235),
                                     hasPts ? IM_COL32(42, 28, 8, 248)  : IM_COL32(16, 14, 12, 245),
                                     hasPts ? IM_COL32(34, 22, 8, 248)  : IM_COL32(14, 12, 10, 245));
        wdl->AddRect(pt0, pt1, hasPts ? IM_COL32(252, 212, 92, 255) : IM_COL32(118, 96, 56, 200), 5.0f, 0, hasPts ? 1.8f : 1.2f);
        std::string ptTop = std::format("可用点数: {}", hero.talentPoints);
        std::string ptBot = std::format("总计已投: {}", totalClassSpent + totalUnivSpent);
        ImVec2 ts1 = ImGui::CalcTextSize(ptTop.c_str());
        ImVec2 ts2 = ImGui::CalcTextSize(ptBot.c_str());
        wdl->AddText({pt0.x + ((pt1.x - pt0.x) - ts1.x) * 0.5f, pt0.y + 4.0f},
                     hasPts ? IM_COL32(255, 228, 98, 255) : IM_COL32(180, 172, 152, 220), ptTop.c_str());
        wdl->AddText({pt0.x + ((pt1.x - pt0.x) - ts2.x) * 0.5f, pt0.y + 23.0f},
                     IM_COL32(198, 188, 162, 210), ptBot.c_str());

        ImGui::SetCursorScreenPos({h1.x - 108.0f, h0.y + 15.0f});
        bool canReset = (totalClassSpent + totalUnivSpent) > 0;
        ImGui::BeginDisabled(!canReset);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.46f, 0.16f, 0.12f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.64f, 0.22f, 0.16f, 1.0f));
        if (ImGui::Button("洗点重置##wowTalRst", ImVec2(96.0f, 30.0f))) {
            SimCommand cmd;
            cmd.tick = sim.currentTick();
            cmd.kind = SimCommandKind::ResetTalents;
            cmd.units = {heroHandle};
            sim.submitCommand(std::move(cmd));
            audio.playSfx("sfx.click", 0.85f);
        }
        ImGui::PopStyleColor(2);
        ImGui::EndDisabled();

        ImGui::SetCursorScreenPos({h0.x, h1.y + 8.0f});
    }

    // =========================================================================
    // 2. TAB SWITCHER: [职业专精天赋] vs [通用英雄天赋]
    // =========================================================================
    {
        auto drawTabBtn = [&](int idx, const std::string& label, bool enabled) {
            bool active = (state.activeTab == idx);
            ImGui::BeginDisabled(!enabled);
            if (active) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.66f, 0.46f, 0.12f, 0.98f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.56f, 0.16f, 1.0f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.14f, 0.11f, 0.92f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.32f, 0.24f, 0.14f, 0.96f));
            }
            if (ImGui::Button(label.c_str(), ImVec2(210.0f, 28.0f))) {
                state.activeTab = idx;
                audio.playSfx("sfx.click", 0.6f);
            }
            ImGui::PopStyleColor(2);
            ImGui::EndDisabled();
        };

        std::string clsTabLbl = std::format("✦ {}职业专精 ({}点)##talTab0", HeroClassNameZh(hero.heroClass), totalClassSpent);
        std::string uniTabLbl = std::format("❖ 通用英雄成长 ({}点)##talTab1", totalUnivSpent);
        drawTabBtn(0, clsTabLbl, !classBranches.empty());
        ImGui::SameLine(0.0f, 8.0f);
        drawTabBtn(1, uniTabLbl, !univBranches.empty());
        ImGui::SameLine(0.0f, 16.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("左键点击高亮天赋图标投入点数 · 悬停查看当前/下级详细数值");
    }

    ImGui::Spacing();

    // =========================================================================
    // 3. SPECIALIZATION COLUMNS CANVAS (2 Spec Columns or 3 Universal Columns)
    // =========================================================================
    const auto& activeBranches = (state.activeTab == 0 && !classBranches.empty()) ? classBranches : univBranches;
    const bool showClassOnly = (state.activeTab == 0 && !classBranches.empty());
    const float canvasH = std::max(360.0f, ImGui::GetContentRegionAvail().y);
    const float canvasW = ImGui::GetContentRegionAvail().x;
    const int numCols = std::max(1, static_cast<int>(activeBranches.size()));
    const float colGap = 12.0f;
    const float colW = (canvasW - colGap * static_cast<float>(numCols - 1)) / static_cast<float>(numCols);

    for (int bi = 0; bi < numCols; ++bi) {
        if (bi > 0) ImGui::SameLine(0.0f, colGap);
        const std::string& branchName = activeBranches[static_cast<std::size_t>(bi)];
        const SpecTheme theme = ResolveBranchTheme(branchName);

        ImGui::PushID(7100 + bi);
        ImGui::BeginChild("WowSpecCol", ImVec2(colW, canvasH), false, ImGuiWindowFlags_NoScrollbar);
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImVec2 c0 = ImGui::GetWindowPos();
            ImVec2 c1{c0.x + colW, c0.y + canvasH};

            // Themed gradient backdrop + subtle center-top radial glow + double bronze-gold frame
            dl->AddRectFilledMultiColor(c0, c1, theme.topBg, theme.topBg, theme.botBg, theme.botBg);
            dl->AddCircleFilled({c0.x + colW * 0.5f, c0.y + 92.0f}, colW * 0.42f, theme.glow, 32);
            dl->AddRect(c0, c1, IM_COL32(182, 144, 68, 225), 7.0f, 0, 1.6f);
            dl->AddRect({c0.x + 2, c0.y + 2}, {c1.x - 2, c1.y - 2}, IM_COL32(255, 224, 140, 32), 6.0f, 0, 1.0f);

            // Spec Header Bar inside each column
            const float specHdrH = 50.0f;
            ImVec2 sh0{c0.x + 6.0f, c0.y + 6.0f};
            ImVec2 sh1{c1.x - 6.0f, c0.y + 6.0f + specHdrH};
            dl->AddRectFilledMultiColor(sh0, sh1,
                                        IM_COL32(24, 20, 17, 232), IM_COL32(24, 20, 17, 232),
                                        IM_COL32(14, 12, 10, 240), IM_COL32(14, 12, 10, 240));
            dl->AddRect(sh0, sh1, theme.accent, 5.0f, 0, 1.4f);

            // Spec icon in column header
            uint64_t specTex = 0;
            if (auto rit = branchRootTalentId.find(branchName); rit != branchRootTalentId.end()) {
                specTex = renderer.getHdTalentIconTexture(rit->second);
            }
            ImVec2 sic0{sh0.x + 7.0f, sh0.y + 7.0f};
            ImVec2 sic1{sic0.x + 36.0f, sic0.y + 36.0f};
            dl->AddRectFilled(sic0, sic1, IM_COL32(10, 9, 8, 245), 4.0f);
            if (specTex) {
                dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(specTex)),
                                    {sic0.x + 1.5f, sic0.y + 1.5f}, {sic1.x - 1.5f, sic1.y - 1.5f},
                                    {0, 0}, {1, 1}, IM_COL32_WHITE, 3.0f);
            }
            dl->AddRect(sic0, sic1, theme.accent, 4.0f, 0, 1.5f);

            std::string bTitle = std::format("【{}专精】", branchName);
            dl->AddText({sic1.x + 9.0f, sh0.y + 6.0f}, theme.accent, bTitle.c_str());
            dl->AddText({sic1.x + 9.0f, sh0.y + 27.0f}, IM_COL32(196, 186, 160, 215), theme.tagline);

            std::string spStr = std::format("{} 点", branchSpent[branchName]);
            ImVec2 spts = ImGui::CalcTextSize(spStr.c_str());
            ImVec2 sp0{sh1.x - spts.x - 18.0f, sh0.y + 13.0f};
            ImVec2 sp1{sh1.x - 8.0f, sh0.y + 37.0f};
            dl->AddRectFilled(sp0, sp1, IM_COL32(34, 26, 14, 235), 4.0f);
            dl->AddRect(sp0, sp1, theme.accent, 4.0f, 0, 1.1f);
            dl->AddText({sp0.x + 5.0f, sp0.y + 4.0f}, IM_COL32(255, 232, 130, 255), spStr.c_str());

            // Gather nodes belonging to this branch, grouped by Tier
            std::vector<const TalentNodeView*> branchNodes;
            int maxTier = 1;
            std::unordered_map<int, std::vector<const TalentNodeView*>> byTier;
            for (const auto& tn : hero.talents) {
                if (tn.isClassTalent != showClassOnly) continue;
                if (tn.branch != branchName) continue;
                branchNodes.push_back(&tn);
                byTier[tn.tier].push_back(&tn);
                maxTier = std::max(maxTier, tn.tier);
            }

            // Scrollable T1-T7 Talent Graph Canvas below the fixed spec header bar
            const float scrollTopY = sh1.y + 6.0f;
            const float scrollH = std::max(240.0f, c1.y - scrollTopY - 6.0f);
            ImGui::SetCursorScreenPos({c0.x + 4.0f, scrollTopY});
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
            ImGui::BeginChild("WowSpecTreeScroll", ImVec2(colW - 8.0f, scrollH), false);
            {
                ImDrawList* gdl = ImGui::GetWindowDrawList();
                ImVec2 s0 = ImGui::GetCursorScreenPos();
                const float gW = ImGui::GetContentRegionAvail().x;
                const float rowStep = std::max(102.0f, (scrollH - 18.0f) / static_cast<float>(std::max(1, maxTier)));
                const float totalH = 16.0f + rowStep * static_cast<float>(std::max(1, maxTier));

                // Compute clean symmetrical coordinates for every tier (T1..T7)
                struct PlacedNode {
                    const TalentNodeView* tn = nullptr;
                    ImVec2 pos;
                    float size = 54.0f;
                };
                std::vector<PlacedNode> placed;
                std::unordered_map<std::string, ImVec2> centerMap;
                std::unordered_map<std::string, float> sizeMap;

                for (int t = 1; t <= maxTier; ++t) {
                    auto it = byTier.find(t);
                    if (it == byTier.end() || it->second.empty()) continue;
                    const auto& row = it->second;
                    int cnt = static_cast<int>(row.size());
                    float nodeSz = (t >= 7) ? 54.0f : ((cnt >= 3) ? 44.0f : 50.0f);
                    float rowY = s0.y + 8.0f + (static_cast<float>(t - 1) + 0.40f) * rowStep - nodeSz * 0.5f;

                    if (t > 1) {
                        float sepY = s0.y + 6.0f + static_cast<float>(t - 1) * rowStep - 6.0f;
                        gdl->AddLine({s0.x + 10.0f, sepY}, {s0.x + gW - 10.0f, sepY}, IM_COL32(180, 146, 76, 48), 1.0f);
                    }
                    const char* tierHint = (t <= 2) ? "属性"
                                         : (t == 3 ? "强技" : (t == 4 ? "精通"
                                         : (t == 5 ? "深化" : (t == 6 ? "宗师" : "新技"))));
                    ImU32 tierCol = (t >= 7) ? IM_COL32(255, 214, 78, 215)
                                  : (t >= 3 ? IM_COL32(108, 214, 255, 195) : IM_COL32(178, 162, 128, 165));
                    std::string tierNum = std::format("T{}", t);
                    gdl->AddText({s0.x + 5.0f, rowY + nodeSz * 0.5f - 14.0f}, tierCol, tierNum.c_str());
                    gdl->AddText({s0.x + 4.0f, rowY + nodeSz * 0.5f + 1.0f}, tierCol, tierHint);

                    const float gutterW = 34.0f;
                    const float usableW = std::max(120.0f, gW - gutterW - 6.0f);
                    for (int ri = 0; ri < cnt; ++ri) {
                        float frac = (cnt == 1) ? 0.5f : ((static_cast<float>(ri) + 0.5f) / static_cast<float>(cnt));
                        float cx = s0.x + gutterW + usableW * frac;
                        ImVec2 npos{cx - nodeSz * 0.5f, rowY};
                        placed.push_back({row[static_cast<std::size_t>(ri)], npos, nodeSz});
                        centerMap[row[static_cast<std::size_t>(ri)]->talentId] = {cx, rowY + nodeSz * 0.5f};
                        sizeMap[row[static_cast<std::size_t>(ri)]->talentId] = nodeSz;
                    }
                }

                // Pass 1: Draw glowing WoW stepped prerequisite connector lines + arrowheads
                for (const auto& pn : placed) {
                    const auto* tn = pn.tn;
                    if (tn->prereqId.empty() || !centerMap.contains(tn->prereqId)) continue;
                    ImVec2 aCtr = centerMap[tn->prereqId];
                    ImVec2 bCtr = centerMap[tn->talentId];
                    float aHalf = sizeMap[tn->prereqId] * 0.5f;
                    float bHalf = pn.size * 0.5f;
                    ImVec2 a{aCtr.x, aCtr.y + aHalf + 18.0f};
                    ImVec2 b{bCtr.x, bCtr.y - bHalf - 3.0f};

                    bool prereqMet = (rankById[tn->prereqId] > 0);
                    bool activeLink = (tn->currentRank > 0 || tn->canLearn || prereqMet);
                    bool maxedLink = (tn->currentRank >= tn->maxRank);
                    ImU32 lineCol = maxedLink ? IM_COL32(255, 214, 78, 245)
                                  : (activeLink ? IM_COL32(104, 232, 122, 230) : IM_COL32(104, 92, 72, 150));
                    ImU32 glowCol = maxedLink ? IM_COL32(255, 208, 64, 65)
                                  : (activeLink ? IM_COL32(82, 224, 108, 55) : IM_COL32(0, 0, 0, 0));

                    float midY = a.y + (b.y - a.y) * 0.52f;
                    auto drawSeg = [&](ImVec2 pA, ImVec2 pB) {
                        if (activeLink) gdl->AddLine(pA, pB, glowCol, 6.0f);
                        gdl->AddLine(pA, pB, lineCol, activeLink ? 2.4f : 1.7f);
                    };
                    if (std::abs(a.x - b.x) < 2.0f) {
                        drawSeg(a, b);
                    } else {
                        drawSeg(a, {a.x, midY});
                        drawSeg({a.x, midY}, {b.x, midY});
                        drawSeg({b.x, midY}, b);
                    }
                    gdl->AddTriangleFilled({b.x, b.y + 1.0f}, {b.x - 5.0f, b.y - 7.0f}, {b.x + 5.0f, b.y - 7.0f}, lineCol);
                }

                // Pass 2: Draw Iconified Talent Sockets + Rank Badges + Labels + Click/Tooltip Interaction
                for (const auto& pn : placed) {
                    const auto* tn = pn.tn;
                    const float sz = pn.size;
                    const ImVec2 p0 = pn.pos;
                    const ImVec2 p1{p0.x + sz, p0.y + sz};
                    const bool maxed = (tn->currentRank >= tn->maxRank);
                    const bool invested = (tn->currentRank > 0);
                    const bool isUnlock = !tn->unlockAbilityId.empty();
                    const bool isSkillEnh = !tn->enhanceAbilityIds.empty();
                    const bool keystone = (tn->tier >= 7 || isUnlock);
                    const bool prereqMet = tn->prereqId.empty() || (rankById[tn->prereqId] > 0);

                    ImGui::SetCursorScreenPos(p0);
                    ImGui::PushID(tn->talentId.c_str());
                    if (ImGui::InvisibleButton("##wowTalNode", ImVec2(sz, sz)) && tn->canLearn) {
                        SimCommand cmd;
                        cmd.tick = sim.currentTick();
                        cmd.kind = SimCommandKind::LearnTalent;
                        cmd.units = {heroHandle};
                        cmd.protoOrAbilityId = tn->talentId;
                        sim.submitCommand(std::move(cmd));
                        audio.playSfx("sfx.levelup", 0.8f);
                    }
                    bool hov = ImGui::IsItemHovered();

                    if (maxed) {
                        float pulse = 0.55f + 0.45f * std::sin(animTimeSec * 2.8f + p0.x * 0.02f);
                        gdl->AddRect({p0.x - 3.0f, p0.y - 3.0f}, {p1.x + 3.0f, p1.y + 3.0f},
                                     IM_COL32(255, 208, 64, static_cast<int>(85.0f + 95.0f * pulse)), 8.0f, 0, 2.5f);
                    } else if (tn->canLearn) {
                        float pulse = 0.50f + 0.50f * std::sin(animTimeSec * 4.2f + p0.y * 0.03f);
                        gdl->AddRect({p0.x - 2.5f, p0.y - 2.5f}, {p1.x + 2.5f, p1.y + 2.5f},
                                     IM_COL32(96, 245, 118, static_cast<int>(75.0f + 120.0f * pulse)), 7.5f, 0, 2.1f);
                    }

                    gdl->AddRectFilled(p0, p1, IM_COL32(14, 12, 11, 248), 6.0f);

                    auto icTex = renderer.getHdTalentIconTexture(tn->talentId);
                    ImU32 imgTint = (maxed || invested || tn->canLearn)
                                    ? IM_COL32(255, 255, 255, 255)
                                    : IM_COL32(120, 116, 110, 165);
                    if (icTex) {
                        gdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(icTex)),
                                             {p0.x + 3.0f, p0.y + 3.0f}, {p1.x - 3.0f, p1.y - 3.0f},
                                             {0, 0}, {1, 1}, imgTint, 4.5f);
                    } else {
                        gdl->AddRectFilled({p0.x + 3, p0.y + 3}, {p1.x - 3, p1.y - 3},
                                           invested ? IM_COL32(52, 74, 42, 230) : IM_COL32(34, 30, 26, 225), 4.5f);
                    }
                    if (!maxed && !invested && !tn->canLearn) {
                        gdl->AddRectFilled({p0.x + 3, p0.y + 3}, {p1.x - 3, p1.y - 3}, IM_COL32(8, 8, 12, 115), 4.5f);
                    }

                    ImU32 bdCol = maxed ? IM_COL32(255, 214, 72, 255)
                                : (tn->canLearn ? (hov ? IM_COL32(255, 236, 128, 255) : IM_COL32(82, 238, 108, 255))
                                                : (invested ? IM_COL32(96, 214, 112, 240)
                                                            : (isUnlock ? IM_COL32(178, 140, 58, 225) : IM_COL32(102, 92, 74, 195))));
                    gdl->AddRect(p0, p1, bdCol, 6.0f, 0, (hov || maxed || keystone) ? 2.3f : 1.6f);

                    if (keystone) {
                        ImVec2 topC{p0.x + sz * 0.5f, p0.y - 1.0f};
                        gdl->AddQuadFilled({topC.x, topC.y - 6.0f}, {topC.x + 6.0f, topC.y},
                                           {topC.x, topC.y + 6.0f}, {topC.x - 6.0f, topC.y},
                                           maxed ? IM_COL32(255, 216, 72, 255) : IM_COL32(236, 184, 72, 240));
                    } else if (isSkillEnh) {
                        ImVec2 topC{p0.x + sz * 0.5f, p0.y - 1.0f};
                        gdl->AddQuadFilled({topC.x, topC.y - 4.5f}, {topC.x + 4.5f, topC.y},
                                           {topC.x, topC.y + 4.5f}, {topC.x - 4.5f, topC.y},
                                           invested ? IM_COL32(92, 218, 255, 255) : IM_COL32(88, 148, 196, 215));
                    }

                    std::string rkTxt = std::format("{}/{}", tn->currentRank, tn->maxRank);
                    ImVec2 rts = ImGui::CalcTextSize(rkTxt.c_str());
                    ImVec2 rb0{p1.x - rts.x - 7.0f, p1.y - rts.y - 2.0f};
                    ImVec2 rb1{p1.x + 2.0f, p1.y + 2.0f};
                    gdl->AddRectFilled(rb0, rb1, IM_COL32(10, 9, 8, 240), 4.0f);
                    gdl->AddRect(rb0, rb1, bdCol, 4.0f, 0, 1.2f);
                    ImU32 rkCol = maxed ? IM_COL32(255, 218, 78, 255)
                                : ((tn->canLearn || invested) ? IM_COL32(78, 245, 106, 255) : IM_COL32(158, 152, 138, 220));
                    gdl->AddText({rb0.x + 4.0f, rb0.y + 1.0f}, rkCol, rkTxt.c_str());

                    std::string shortNm = TrimShortLabel(tn->displayName);
                    if (isUnlock) shortNm = "★" + shortNm;
                    ImVec2 nts = ImGui::CalcTextSize(shortNm.c_str());
                    float lblX = p0.x + (sz - nts.x) * 0.5f;
                    float lblY = p1.y + 4.0f;
                    gdl->AddRectFilled({lblX - 4.0f, lblY - 1.0f}, {lblX + nts.x + 4.0f, lblY + nts.y + 1.0f},
                                       IM_COL32(10, 9, 8, 195), 3.0f);
                    gdl->AddText({lblX, lblY},
                                 (maxed || isUnlock) ? IM_COL32(255, 224, 102, 255)
                                                     : ((tn->canLearn || invested) ? IM_COL32(246, 240, 222, 255) : IM_COL32(162, 154, 138, 210)),
                                 shortNm.c_str());

                    if (hov) {
                        DrawWowTalentTooltip(*tn, hero, sim.objectDB(), renderer, prereqMet);
                    }
                    ImGui::PopID();
                }

                // Ensure scrollable content spans all 7 tiers comfortably
                ImGui::SetCursorScreenPos({s0.x, s0.y + totalH});
                ImGui::Dummy(ImVec2(1.0f, 4.0f));
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
        ImGui::EndChild();
        ImGui::PopID();
    }

    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

} // namespace wce
