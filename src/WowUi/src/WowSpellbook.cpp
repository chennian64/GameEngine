#include "WowUi/WowSpellbook.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <vector>

namespace wce {
namespace {

ImVec4 SpellClassColor(HeroClass hc) {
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

ImU32 SchoolU32(DamageSchool s, int alpha = 255) {
    Color4 c = DamageSchoolColor(s);
    return IM_COL32(static_cast<int>(c.r * 255.0f),
                    static_cast<int>(c.g * 255.0f),
                    static_cast<int>(c.b * 255.0f),
                    alpha);
}

const char* TargetTypeNameZh(const AbilityView& ab) noexcept {
    if (ab.isPassive) return "被动效果";
    switch (ClassifyAbilityTarget(ab)) {
        case AbilityTargetMode::UnitTarget:  return "指向性技能（点击目标）";
        case AbilityTargetMode::GroundArea:  return "范围技能（选择范围）";
        case AbilityTargetMode::GroundPoint: return "非指向性技能（选择目标区域）";
        default: return "瞬发 / 自身施放";
    }
}

const char* SpellEffectNameZh(std::string_view e) noexcept {
    if (e == "aoe_damage")   return "范围爆发伤害";
    if (e == "blink")        return "空间闪现位移";
    if (e == "polymorph")    return "变形控制 (变羊)";
    if (e == "shadow_bolt")  return "暗影弹道打击";
    if (e == "entangle")     return "自然缠绕定身";
    if (e == "charge")       return "冲锋突进";
    if (e == "summon")       return "召唤助战单位";
    if (e == "chain")        return "连锁弹射法术";
    if (e == "interrupt")    return "打断施法并锁定学派";
    if (e == "taunt")        return "嘲讽强制拉仇恨";
    return "";
}

void DrawBookBannerFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float r = 6.0f) {
    dl->AddRectFilledMultiColor(p0, p1,
                                IM_COL32(28, 22, 18, 244), IM_COL32(28, 22, 18, 244),
                                IM_COL32(14, 11, 10, 248), IM_COL32(14, 11, 10, 248));
    dl->AddRect(p0, p1, IM_COL32(204, 162, 76, 238), r, 0, 1.6f);
    dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f},
                IM_COL32(255, 226, 145, 40), std::max(0.0f, r - 1.0f), 0, 1.0f);
}

void DrawParchmentPageFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, bool leftPage) {
    // Rich dark aged-parchment / gilded-tome page gradient (darker near inner spine)
    ImU32 outerCol = IM_COL32(34, 27, 20, 242);
    ImU32 innerCol = IM_COL32(20, 16, 12, 248);
    if (leftPage) {
        dl->AddRectFilledMultiColor(p0, p1, outerCol, innerCol, outerCol, innerCol);
    } else {
        dl->AddRectFilledMultiColor(p0, p1, innerCol, outerCol, innerCol, outerCol);
    }
    dl->AddRect(p0, p1, IM_COL32(174, 138, 66, 220), 6.0f, 0, 1.5f);
    dl->AddRect({p0.x + 3.0f, p0.y + 3.0f}, {p1.x - 3.0f, p1.y - 3.0f},
                IM_COL32(238, 198, 106, 44), 4.0f, 0, 1.0f);
}

void DrawSpellIconSocket(ImDrawList* dl,
                         ImVec2 p0,
                         float sz,
                         const AbilityView& ab,
                         std::string_view clsKey,
                         SceneRenderer& renderer,
                         bool highlighted,
                         float animTimeSec,
                         bool showUpgradePip) {
    ImVec2 p1{p0.x + sz, p0.y + sz};
    Color4 sc = DamageSchoolColor(ab.damageSchool);
    ImU32 scU32 = SchoolU32(ab.damageSchool, 255);

    if (ab.canUpgrade && showUpgradePip) {
        float pulse = 0.50f + 0.50f * std::sin(animTimeSec * 4.0f + p0.y * 0.03f);
        dl->AddRect({p0.x - 2.0f, p0.y - 2.0f}, {p1.x + 2.0f, p1.y + 2.0f},
                    IM_COL32(255, 212, 72, static_cast<int>(75.0f + 115.0f * pulse)), 6.5f, 0, 2.2f);
    }

    dl->AddRectFilled(p0, p1, IM_COL32(14, 12, 11, 248), 5.0f);
    auto tex = renderer.getHdAbilityIconTexture(ab.abilityId, clsKey);
    if (tex) {
        dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                            {p0.x + 2.5f, p0.y + 2.5f}, {p1.x - 2.5f, p1.y - 2.5f},
                            {0, 0}, {1, 1}, IM_COL32_WHITE, 4.0f);
    } else {
        ImU32 topC = IM_COL32(static_cast<int>(sc.r * 165), static_cast<int>(sc.g * 165), static_cast<int>(sc.b * 165), 235);
        ImU32 botC = IM_COL32(static_cast<int>(sc.r * 68),  static_cast<int>(sc.g * 68),  static_cast<int>(sc.b * 68),  245);
        dl->AddRectFilledMultiColor({p0.x + 2.5f, p0.y + 2.5f}, {p1.x - 2.5f, p1.y - 2.5f}, topC, topC, botC, botC);
    }

    // Cooldown radial/vertical sweep shade
    if (ab.cooldownSec > 0.05f) {
        float cdR = std::clamp(ab.cooldownSec / std::max(ab.maxCooldownSec, 0.1f), 0.0f, 1.0f);
        float cutY = p0.y + 2.5f + (sz - 5.0f) * (1.0f - cdR);
        dl->AddRectFilled({p0.x + 2.5f, cutY}, {p1.x - 2.5f, p1.y - 2.5f}, IM_COL32(6, 6, 10, 175), 3.0f);
        std::string cdTxt = std::format("{:.1f}", ab.cooldownSec);
        ImVec2 cts = ImGui::CalcTextSize(cdTxt.c_str());
        dl->AddText({p0.x + (sz - cts.x) * 0.5f, p0.y + (sz - cts.y) * 0.5f}, IM_COL32(255, 224, 78, 255), cdTxt.c_str());
    }

    ImU32 bdCol = highlighted ? IM_COL32(255, 228, 118, 255)
                : (ab.level >= ab.maxLevel ? IM_COL32(246, 200, 74, 245) : scU32);
    dl->AddRect(p0, p1, bdCol, 5.0f, 0, highlighted ? 2.2f : 1.6f);

    // Top-right hotkey badge
    if (!ab.hotkey.empty() && !ab.isPassive) {
        ImVec2 hts = ImGui::CalcTextSize(ab.hotkey.c_str());
        dl->AddRectFilled({p1.x - hts.x - 6.0f, p0.y + 2.0f}, {p1.x - 2.0f, p0.y + hts.y + 2.0f}, IM_COL32(10, 8, 7, 215), 2.5f);
        dl->AddText({p1.x - hts.x - 4.0f, p0.y + 1.5f}, IM_COL32(255, 236, 165, 255), ab.hotkey.c_str());
    }

    // Top-left '+' badge when upgradeable
    if (ab.canUpgrade && showUpgradePip) {
        dl->AddRectFilled({p0.x + 2.0f, p0.y + 2.0f}, {p0.x + 16.0f, p0.y + 16.0f}, IM_COL32(242, 184, 30, 248), 3.0f);
        dl->AddText({p0.x + 5.0f, p0.y + 0.5f}, IM_COL32(16, 11, 5, 255), "+");
    }

    // Bottom-right rank pill
    std::string rkTxt = std::format("{}/{}", ab.level, ab.maxLevel);
    ImVec2 rts = ImGui::CalcTextSize(rkTxt.c_str());
    dl->AddRectFilled({p1.x - rts.x - 6.0f, p1.y - rts.y - 1.0f}, {p1.x - 1.5f, p1.y - 1.5f}, IM_COL32(10, 8, 7, 220), 2.5f);
    ImU32 rkCol = (ab.level >= ab.maxLevel) ? IM_COL32(255, 222, 82, 255) : IM_COL32(118, 242, 134, 255);
    dl->AddText({p1.x - rts.x - 4.0f, p1.y - rts.y - 1.5f}, rkCol, rkTxt.c_str());
}

void EmitCompareMetricRow(const char* label,
                          const std::string& currVal,
                          const std::string& nextVal,
                          const std::string& deltaStr,
                          ImVec4 deltaCol) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextColored(ImVec4(0.84f, 0.80f, 0.68f, 1.0f), "%s", label);
    ImGui::TableSetColumnIndex(1);
    ImGui::TextColored(ImVec4(0.95f, 0.94f, 0.88f, 1.0f), "%s", currVal.c_str());
    ImGui::TableSetColumnIndex(2);
    ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.42f, 1.0f), "%s", nextVal.c_str());
    ImGui::TableSetColumnIndex(3);
    ImGui::TextColored(deltaCol, "%s", deltaStr.c_str());
}

} // namespace

void DrawWowAbilityTooltip(const AbilityView& ab,
                           const UnitInspectorView& hero,
                           const BakedObjectDB& db,
                           SceneRenderer& renderer,
                           std::string_view fallbackHotkey,
                           bool showActionBarHint) {
    const BakedAbilityProto* proto = db.getAbilityById(ProtoId(ab.abilityId));
    Color4 sc = DamageSchoolColor(ab.damageSchool);
    std::string_view clsKey = HeroClassKey(hero.heroClass);
    std::string hk = !ab.hotkey.empty() ? ab.hotkey : std::string(fallbackHotkey);

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.045f, 0.052f, 0.082f, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(sc.r, sc.g, sc.b, 0.95f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.6f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 9.0f));
    ImGui::BeginTooltip();

    // Header: HD Icon + Spell Name + School & Rank
    auto tex = renderer.getHdAbilityIconTexture(ab.abilityId, clsKey);
    const float icSz = 34.0f;
    ImVec2 ip0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ip0, {ip0.x + icSz, ip0.y + icSz}, IM_COL32(14, 12, 10, 245), 4.0f);
    if (tex) {
        dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                            {ip0.x + 2, ip0.y + 2}, {ip0.x + icSz - 2, ip0.y + icSz - 2},
                            {0, 0}, {1, 1}, IM_COL32_WHITE, 3.0f);
    }
    dl->AddRect(ip0, {ip0.x + icSz, ip0.y + icSz}, SchoolU32(ab.damageSchool, 255), 4.0f, 0, 1.6f);
    ImGui::Dummy(ImVec2(icSz, icSz));
    ImGui::SameLine(0.0f, 8.0f);

    ImGui::BeginGroup();
    if (!hk.empty() && !ab.isPassive) {
        ImGui::TextColored(ImVec4(sc.r, sc.g, sc.b, 1.0f), "%s  [%s]", ab.displayName.c_str(), hk.c_str());
    } else {
        ImGui::TextColored(ImVec4(sc.r, sc.g, sc.b, 1.0f), "%s", ab.displayName.c_str());
    }
    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f), "等级 %d / %d  ·  %s系  ·  %s",
                       ab.level, ab.maxLevel, DamageSchoolNameZh(ab.damageSchool),
                       ab.isPassive ? (proto && proto->isAura ? "光环" : "被动") : "主动");
    ImGui::EndGroup();

    ImGui::Separator();

    // Cost / Range / Cooldown / Cast Time
    const char* resName = ResourceTypeNameZh(hero.resourceType);
    if (ab.isPassive) {
        ImGui::TextColored(ImVec4(0.75f, 0.88f, 0.72f, 1.0f), "被动生效 (无需消耗%s)", resName);
    } else {
        if (ab.manaCost > 0.01f) {
            ImGui::TextColored(ImVec4(0.62f, 0.84f, 1.0f, 1.0f), "%.0f 点%s", ab.manaCost, resName);
        } else if (proto && proto->resourceGenerate > 0.01f) {
            ImGui::TextColored(ImVec4(0.32f, 0.96f, 0.48f, 1.0f), "恢复 +%.0f 点%s", proto->resourceGenerate, resName);
        } else {
            ImGui::TextColored(ImVec4(0.75f, 0.86f, 0.75f, 1.0f), "无资源消耗");
        }
        ImGui::SameLine(145.0f);
        ImGui::TextColored(ImVec4(0.92f, 0.88f, 0.76f, 1.0f), "射程 %.1f 码", ab.castRange);

        const float castSecBase = ab.baseCastTimeSec > 0.001f ? ab.baseCastTimeSec
                                                              : (proto ? proto->castTimeSec * ab.talentCastTimeMult : 0.0f);
        const float castSecEff = ab.effectiveCastTimeSec > 0.001f ? ab.effectiveCastTimeSec : castSecBase;
        if (proto && castSecEff > 0.05f) {
            if (castSecBase > castSecEff + 0.02f) {
                ImGui::TextColored(ImVec4(0.46f, 0.92f, 1.0f, 1.0f), "%.2f 秒施法 (原 %.2fs，急速加速)", castSecEff, castSecBase);
            } else {
                ImGui::TextColored(ImVec4(0.94f, 0.84f, 0.52f, 1.0f), "%.2f 秒施法时间", castSecEff);
            }
        } else {
            ImGui::TextColored(ImVec4(0.94f, 0.92f, 0.84f, 1.0f), "瞬发法术");
        }
        ImGui::SameLine(145.0f);
        ImGui::TextColored(ImVec4(0.86f, 0.84f, 0.78f, 1.0f), "%.1f 秒冷却", ab.maxCooldownSec);
    }

    ImGui::Spacing();

    // Core damage / heal numbers + attack power / spell damage effective value
    const float sp = std::max(hero.spellPower, 0.1f);
    const bool isPhys = (ab.damageSchool == DamageSchool::Physical);
    const bool isChain = (ab.spellEffect == "chain" || ab.spellEffect == "chain_bounce");
    const bool isAoe = !isChain && (ab.spellEffect.empty() || ab.spellEffect == "aoe_damage" ||
                                    ab.spellEffect == "zone_dot" || ab.spellEffect == "dash_knockback" ||
                                    ab.spellEffect == "entangle" || ab.spellEffect == "blink" ||
                                    ab.spellEffect == "meteor_summon");
    const float coeffMult = isChain ? 0.8f : (isAoe ? (1.0f / 3.0f) : 1.0f);
    const float physCoeff = isAoe ? 0.30f : 0.45f;
    const float apAdd = std::max(0.0f, hero.attackPower) * (isPhys ? physCoeff : 0.35f * coeffMult);
    const float spAdd = std::max(0.0f, hero.spellDamage) * 0.85f * coeffMult;
    const float healAdd = std::max(0.0f, hero.healingPower) * 0.85f;
    const float dmgMult = isPhys ? 1.0f : sp;
    // 魔兽世界式武器伤害技能：武器基础挥击均伤（去除攻速折算攻强）+ 标准化攻强系数，再乘以 weapon_dmg_pct
    const float weaponAvg = 0.5f * (hero.minDamage + hero.maxDamage);
    const float swingApEst = (hero.attackPower > 0.001f && hero.attackCooldown > 0.05f)
                             ? (hero.attackPower / 14.0f) * hero.attackCooldown : 0.0f;
    const float weaponNoAp = std::max(0.0f, weaponAvg - swingApEst);
    const float dmgAdd = (ab.weaponDmgPct > 0.01f) ? ((weaponNoAp + apAdd) * ab.weaponDmgPct)
                                                   : (isPhys ? apAdd : spAdd);
    if (ab.weaponDmgPct > 0.01f) {
        float effDmg = (ab.damage + dmgAdd) * dmgMult;
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.34f, 1.0f), "武器伤害 %.0f%% (基础均伤 %.0f + 攻强 %.0f) + 附加 %.0f  (≈ %.0f 伤)",
                           ab.weaponDmgPct * 100.0f, weaponNoAp, apAdd, ab.damage, effDmg);
    } else if (ab.damage > 0.01f) {
        float effDmg = (ab.damage + dmgAdd) * dmgMult;
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.34f, 1.0f), "基础伤害: %.0f  (受%s加成 ≈ %.0f)",
                           ab.damage, isPhys ? "攻强" : "法伤", effDmg);
    }
    if (ab.heal > 0.01f) {
        float effHeal = (ab.heal + healAdd) * sp;
        ImGui::TextColored(ImVec4(0.28f, 0.98f, 0.44f, 1.0f), "基础治疗: %.0f  (受治疗效果加成 ≈ %.0f)",
                           ab.heal, effHeal);
    }
    if (ab.aoeRadius > 0.1f && (ab.targetType == "point_ground" || ab.targetType == "self" ||
                                ab.targetType == "cone")) {
        ImGui::TextColored(ImVec4(0.82f, 0.88f, 0.96f, 1.0f), "影响范围半径: %.1f 码", ab.aoeRadius);
    }

    if (proto) {
        if (!proto->applyBuffStr.empty()) {
            std::string bName = proto->applyBuffStr;
            if (const auto* bp = db.getBuffById(ProtoId(proto->applyBuffStr))) {
                bName = db.stringTable().lookup(bp->nameKey);
            }
            ImGui::TextColored(ImVec4(0.76f, 0.68f, 1.0f, 1.0f), "附加状态: %s (持续 %.1f 秒)", bName.c_str(), proto->buffDuration);
        }
        if (proto->shieldAmount > 0.01f) {
            ImGui::TextColored(ImVec4(0.55f, 0.92f, 1.0f, 1.0f), "吸收护盾: %.0f 点伤害", proto->shieldAmount);
        }
        if (proto->chainBounces > 0) {
            ImGui::TextColored(ImVec4(0.55f, 0.86f, 1.0f, 1.0f), "连锁弹射: 最多 %d 个目标", proto->chainBounces);
        }
        if (proto->knockbackDist > 0.01f) {
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.38f, 1.0f), "击退效果: %.1f 码", proto->knockbackDist);
        }
        if (!proto->summonProtoId.empty()) {
            std::string sName = proto->summonProtoId;
            if (const auto* up = db.getUnitById(ProtoId(proto->summonProtoId))) {
                sName = db.stringTable().lookup(up->nameKey);
            }
            if (proto->summonDurationSec > 0.01f) {
                ImGui::TextColored(ImVec4(0.56f, 0.95f, 0.62f, 1.0f), "召唤单位: %s ×%d (存在 %.0f 秒)",
                                   sName.c_str(), proto->summonCount, proto->summonDurationSec);
            } else {
                ImGui::TextColored(ImVec4(0.56f, 0.95f, 0.62f, 1.0f), "召唤单位: %s ×%d (常驻，直到死亡或再次施放刷新)",
                                   sName.c_str(), proto->summonCount);
            }
        }
        if (ab.spellEffect == "execute" || ab.spellEffect == "execute_strike") {
            const float effDmg = (ab.damage > 0.01f || ab.weaponDmgPct > 0.01f) ? (ab.damage + dmgAdd) * dmgMult : 0.0f;
            if (effDmg > 0.01f) {
                ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.34f, 1.0f),
                                   "斩杀处决: 目标 ≤35%% 生命时触发 ×2.00 (≈ %.0f 伤)", effDmg * 2.0f);
            } else {
                ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.34f, 1.0f), "斩杀处决: 目标 ≤35%% 生命时造成双倍伤害");
            }
        }
        if (ab.spellEffect == "interrupt") {
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.32f, 1.0f),
                               "主动打断: 打断目标咏唱并锁定该学派 %.1f 秒 (可打断首领)", proto->lockoutSec);
        }
        if (!ab.triggersGcd && !ab.isPassive) {
            ImGui::TextColored(ImVec4(0.55f, 0.88f, 1.0f, 1.0f), "公共冷却: 不占 GCD (可瞬间穿插施放)");
        }
        if (ab.abilityId == "ability.hunter.bestial_wrath") {
            ImGui::TextColored(ImVec4(0.56f, 0.96f, 0.52f, 1.0f),
                               "战宠联动: 无视距离同步强化自身与全部战宠 (当前 %zu 只)", hero.activePets.size());
        }
        if (ab.spellEffect == "totem") {
            ImGui::TextColored(ImVec4(0.52f, 0.92f, 1.0f, 1.0f),
                               "图腾: 在身前放置一座常驻脉冲图腾 (%.0f 秒，同元素新图腾会替换旧图腾)\n每 1.5 秒脉冲 1 次，影响周围 %.0f 码内的友方/敌方目标",
                               proto ? proto->summonDurationSec : 45.0f, ab.aoeRadius);
        }
        if (ab.abilityId == "ability.paladin.seal_righteousness") {
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.36f, 1.0f), "圣印: 持续 30 秒。普通攻击命中附加 35%% 神圣伤害；\n审判会消耗此圣印，使审判伤害提高 60%% (正义审判!)");
        } else if (ab.abilityId == "ability.paladin.seal_wisdom") {
            ImGui::TextColored(ImVec4(0.56f, 0.86f, 1.0f, 1.0f), "圣印: 持续 30 秒。普通攻击命中恢复 4%% 最大法力；\n审判会消耗此圣印，使命中的敌人附带 12 秒智慧审判 (攻击者回蓝 2%%/次)");
        } else if (ab.abilityId == "ability.paladin.seal_light") {
            ImGui::TextColored(ImVec4(1.0f, 0.92f, 0.62f, 1.0f), "圣印: 持续 30 秒。普通攻击命中恢复 3%% 最大生命；\n审判会消耗此圣印，使命中的敌人附带 12 秒光明审判 (攻击者回血 2%%/次)");
        }
        if (ab.abilityId == "ability.hunter.aspect_monkey") {
            ImGui::TextColored(ImVec4(0.62f, 0.96f, 0.66f, 1.0f), "守护: 与其它猎豹/毒蛇/雄鹰守护互斥。闪避几率 +8%%");
        } else if (ab.abilityId == "ability.hunter.aspect_cheetah") {
            ImGui::TextColored(ImVec4(0.62f, 0.96f, 0.66f, 1.0f), "守护: 与其它雄鹰/灵猴/毒蛇守护互斥。移动速度 +30%%");
        } else if (ab.abilityId == "ability.hunter.aspect_viper") {
            ImGui::TextColored(ImVec4(0.62f, 0.96f, 0.66f, 1.0f), "守护: 与其它雄鹰/灵猴/猎豹守护互斥。普通攻击命中恢复 +6 集中值");
        }
        if (ab.spellEffect == "drain_soul") {
            ImGui::TextColored(ImVec4(0.74f, 0.56f, 1.0f, 1.0f),
                               "对目标施加 12 秒吸取灵魂并造成暗影伤害；\n目标在 debuff 期间死亡时，施法者获得 1 枚灵魂碎片 (上限 %d，当前 %d/%d)",
                               hero.maxSoulShards, hero.soulShards, hero.maxSoulShards);
        } else if (ab.spellEffect == "soul_fire") {
            ImGui::TextColored(ImVec4(0.84f, 0.56f, 1.0f, 1.0f),
                               "消耗 1 枚灵魂碎片，造成高额单体火焰伤害 (当前灵魂碎片 %d/%d)",
                               hero.soulShards, hero.maxSoulShards);
        }
        if (proto->comboDelta > 0) {
            ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.28f, 1.0f), "连击点: 生成 +%d★ (当前 %d/%d ★)",
                               proto->comboDelta, hero.comboPoints, hero.maxComboPoints);
        } else if (proto->comboDelta < 0) {
            const bool isEnergy = (hero.resourceType == ResourceType::Energy && hero.maxComboPoints > 0);
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f),
                               "终结技: 消耗全部连击点 (每★ +25%% 伤害, +0.35s 控时)");
            if (isEnergy) {
                if (hero.comboPoints > 0) {
                    const float curMult = 1.0f + 0.25f * static_cast<float>(hero.comboPoints);
                    ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.30f, 1.0f),
                                       "当前连击 %d/%d ★ → 立即施放触发 ×%.2f",
                                       hero.comboPoints, hero.maxComboPoints, curMult);
                } else {
                    ImGui::TextColored(ImVec4(0.95f, 0.46f, 0.38f, 1.0f),
                                       "当前连击 0/%d ★ (至少需要 1★ 才可施放)", hero.maxComboPoints);
                }
                const float effBase = (ab.damage > 0.01f || ab.weaponDmgPct > 0.01f) ? (ab.damage + dmgAdd) * dmgMult : 0.0f;
                const bool hasBuff = (!proto->applyBuffStr.empty() && proto->buffDuration > 0.01f);
                const int maxCp = std::min(5, hero.maxComboPoints);
                for (int s = 1; s <= maxCp; ++s) {
                    const float mult = 1.0f + 0.25f * static_cast<float>(s);
                    const bool isCur = (s == hero.comboPoints);
                    ImVec4 col = isCur ? ImVec4(1.0f, 0.88f, 0.30f, 1.0f) : ImVec4(0.84f, 0.80f, 0.70f, 1.0f);
                    std::string line = std::format("{} {}★: ×{:.2f}", isCur ? "▶" : "·", s, mult);
                    if (effBase > 0.01f) line += std::format(" (≈{:.0f}伤)", effBase * mult);
                    if (hasBuff)         line += std::format(" · {:.2f}s", proto->buffDuration + 0.35f * static_cast<float>(s));
                    ImGui::TextColored(col, "%s", line.c_str());
                }
            }
        }
    }

    // Next rank preview summary
    if (ab.level < ab.maxLevel) {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(0.32f, 0.98f, 0.42f, 1.0f), "下一等级 (Lv.%d) 提升:", ab.level + 1);
        if (ab.nextDamage > ab.damage + 0.05f) {
            ImGui::TextColored(ImVec4(0.32f, 0.98f, 0.42f, 1.0f), "  ▲ 伤害 %.0f -> %.0f (+%.0f)",
                               ab.damage, ab.nextDamage, ab.nextDamage - ab.damage);
        }
        if (ab.nextHeal > ab.heal + 0.05f) {
            ImGui::TextColored(ImVec4(0.32f, 0.98f, 0.42f, 1.0f), "  ▲ 治疗 %.0f -> %.0f (+%.0f)",
                               ab.heal, ab.nextHeal, ab.nextHeal - ab.heal);
        }
        if (ab.nextCooldownSec < ab.maxCooldownSec - 0.02f) {
            ImGui::TextColored(ImVec4(0.45f, 0.92f, 1.0f, 1.0f), "  ▼ 冷却 %.1fs -> %.1fs (-%.1fs)",
                               ab.maxCooldownSec, ab.nextCooldownSec, ab.maxCooldownSec - ab.nextCooldownSec);
        }
    } else {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.28f, 1.0f), "✦ 已修炼至最高等级");
    }

    if (ab.fromTalent) {
        ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.28f, 1.0f), "★ 天赋顶点解锁技能");
    }
    if (ab.fromEquipment) {
        ImGui::TextColored(ImVec4(1.0f, 0.66f, 0.24f, 1.0f), "⚔ 武器专属技能 (装备当前武器解锁)");
    }
    if (ab.talentDmgMult > 1.001f || ab.talentCdMult < 0.999f ||
        ab.talentManaMult < 0.999f || ab.talentCritBonus > 0.001f ||
        ab.talentRangeMult > 1.001f || ab.talentRadiusMult > 1.001f || ab.talentCastTimeMult < 0.999f) {
        std::string tLine = "✦ 天赋强化:";
        if (ab.talentDmgMult > 1.001f)   tLine += std::format(" 威力+{:.0f}%", (ab.talentDmgMult - 1.0f) * 100.0f);
        if (ab.talentCdMult < 0.999f)    tLine += std::format(" 冷却-{:.0f}%", (1.0f - ab.talentCdMult) * 100.0f);
        if (ab.talentManaMult < 0.999f)  tLine += std::format(" 消耗-{:.0f}%", (1.0f - ab.talentManaMult) * 100.0f);
        if (ab.talentCritBonus > 0.001f) tLine += std::format(" 技能暴击+{:.1f}%", ab.talentCritBonus * 100.0f);
        if (ab.talentRangeMult > 1.001f)   tLine += std::format(" 射程+{:.0f}%", (ab.talentRangeMult - 1.0f) * 100.0f);
        if (ab.talentRadiusMult > 1.001f)  tLine += std::format(" 范围+{:.0f}%", (ab.talentRadiusMult - 1.0f) * 100.0f);
        if (ab.talentCastTimeMult < 0.999f) tLine += std::format(" 吟唱-{:.0f}%", (1.0f - ab.talentCastTimeMult) * 100.0f);
        ImGui::TextColored(ImVec4(0.42f, 0.90f, 1.0f, 1.0f), "%s", tLine.c_str());
    }

    if (ab.cooldownSec > 0.05f) {
        ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.34f, 1.0f), "剩余冷却: %.1f 秒", ab.cooldownSec);
    }

    ImGui::Separator();
    ImGui::TextDisabled("施放方式: %s", TargetTypeNameZh(ab));
    if (showActionBarHint && ab.canUpgrade) {
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.25f, 1.0f), "右键点击此图标或按 [K] 打开法术书升级!");
    }

    ImGui::EndTooltip();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void DrawWowSpellbookWindow(bool* pOpen,
                            WowSpellbookState& state,
                            const UnitInspectorView& hero,
                            EntityHandle heroHandle,
                            int& pendingCastSlot,
                            SimWorld& sim,
                            SceneRenderer& renderer,
                            AudioEngine& audio,
                            float animTimeSec) {
    if (!pOpen || !*pOpen) return;

    ImGui::SetNextWindowSize(ImVec2(880.0f, 575.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(780.0f, 510.0f), ImVec2(1240.0f, 820.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.064f, 0.054f, 0.048f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.76f, 0.59f, 0.28f, 0.92f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.8f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));

    if (!ImGui::Begin("法术书与技能典籍 [K]", pOpen, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    ImDrawList* wdl = ImGui::GetWindowDrawList();
    std::string_view clsKey = HeroClassKey(hero.heroClass);

    int activeCnt = 0, passiveCnt = 0, upgradableCnt = 0;
    for (const auto& ab : hero.abilities) {
        if (ab.isPassive) ++passiveCnt;
        else ++activeCnt;
        if (ab.canUpgrade) ++upgradableCnt;
    }

    // =========================================================================
    // 1. TOP ORNATE SPELLBOOK BANNER
    // =========================================================================
    {
        ImVec2 h0 = ImGui::GetCursorScreenPos();
        float hw = ImGui::GetContentRegionAvail().x;
        float hh = 58.0f;
        ImVec2 h1{h0.x + hw, h0.y + hh};
        DrawBookBannerFrame(wdl, h0, h1, 6.0f);

        // Class Emblem
        ImVec2 embCtr{h0.x + 30.0f, h0.y + hh * 0.5f};
        wdl->AddCircleFilled(embCtr, 21.5f, IM_COL32(16, 13, 11, 250), 28);
        auto embTex = renderer.getHdClassEmblemTexture(clsKey);
        if (!embTex) embTex = renderer.getHdPortraitTexture(hero.modelKind.empty() ? clsKey : std::string_view(hero.modelKind));
        if (embTex) {
            wdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(embTex)),
                                 {embCtr.x - 18.5f, embCtr.y - 18.5f}, {embCtr.x + 18.5f, embCtr.y + 18.5f},
                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 18.5f);
        }
        wdl->AddCircle(embCtr, 21.5f, IM_COL32(218, 176, 84, 255), 28, 2.2f);

        // Title & Summary
        ImGui::SetCursorScreenPos({h0.x + 62.0f, h0.y + 7.0f});
        ImGui::TextColored(SpellClassColor(hero.heroClass), "%s · %s法术典籍",
                           hero.displayName.c_str(), HeroClassNameZh(hero.heroClass));
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "Lv.%d", hero.heroLevel);

        // Live Rogue Combo Points Pill inside Spellbook Banner
        if (hero.resourceType == ResourceType::Energy && hero.maxComboPoints > 0) {
            ImGui::SameLine(0.0f, 14.0f);
            ImVec2 cpCur = ImGui::GetCursorScreenPos();
            const int maxCp = std::min(5, hero.maxComboPoints);
            const bool fullCp = (hero.comboPoints >= hero.maxComboPoints);
            const float curMult = (hero.comboPoints > 0) ? (1.0f + 0.25f * static_cast<float>(hero.comboPoints)) : 0.0f;
            static constexpr ImU32 kBannerCpCol[5] = {
                IM_COL32(250, 204, 21, 255),
                IM_COL32(245, 158, 11, 255),
                IM_COL32(249, 115, 22, 255),
                IM_COL32(239,  68, 68, 255),
                IM_COL32(255,  36, 52, 255)
            };
            std::string cpBannerTxt = (hero.comboPoints > 0)
                ? std::format("连击 {}/{} ★ (终结 ×{:.2f})", hero.comboPoints, hero.maxComboPoints, curMult)
                : std::format("连击 0/{} ★ (需攒星)", hero.maxComboPoints);
            ImVec2 bsz = ImGui::CalcTextSize(cpBannerTxt.c_str());
            const float orbAreaW = static_cast<float>(maxCp) * 14.0f + 6.0f;
            ImVec2 pill0{cpCur.x - 4.0f, cpCur.y - 2.0f};
            ImVec2 pill1{cpCur.x + orbAreaW + bsz.x + 12.0f, cpCur.y + 18.0f};
            wdl->AddRectFilled(pill0, pill1, IM_COL32(22, 16, 13, 235), 4.0f);
            wdl->AddRect(pill0, pill1,
                         fullCp ? IM_COL32(255, 212, 72, 255) : IM_COL32(168, 132, 62, 210), 4.0f, 0, fullCp ? 1.5f : 1.0f);
            for (int ci = 0; ci < maxCp; ++ci) {
                ImVec2 oc{cpCur.x + 6.0f + static_cast<float>(ci) * 14.0f, cpCur.y + 8.0f};
                bool lit = (ci < hero.comboPoints);
                wdl->AddCircleFilled(oc, 4.8f, lit ? kBannerCpCol[ci] : IM_COL32(36, 28, 24, 235), 14);
                wdl->AddCircle(oc, 4.8f, lit ? IM_COL32(255, 224, 118, 255) : IM_COL32(120, 96, 52, 195), 14, 1.1f);
            }
            wdl->AddText({cpCur.x + orbAreaW + 4.0f, cpCur.y + 1.0f},
                         fullCp ? IM_COL32(255, 224, 86, 255)
                                : (hero.comboPoints > 0 ? IM_COL32(255, 162, 86, 255) : IM_COL32(186, 174, 152, 225)),
                         cpBannerTxt.c_str());
        } else if (hero.resourceType == ResourceType::Rage) {
            ImGui::SameLine(0.0f, 14.0f);
            ImVec2 rCur = ImGui::GetCursorScreenPos();
            std::string rTxt = (!hero.inCombat && hero.mana > 0.5f)
                ? std::format("怒气 {:.0f}/100 · 脱战 -3/s · 普攻+14/受击+8", hero.mana)
                : std::format("怒气 {:.0f}/100 · 普攻+14 / 受击+8 / 冲锋+25", hero.mana);
            ImVec2 rsz = ImGui::CalcTextSize(rTxt.c_str());
            ImVec2 rp0{rCur.x - 4.0f, rCur.y - 2.0f};
            ImVec2 rp1{rCur.x + rsz.x + 12.0f, rCur.y + 18.0f};
            wdl->AddRectFilled(rp0, rp1, IM_COL32(36, 14, 14, 235), 4.0f);
            wdl->AddRect(rp0, rp1, IM_COL32(215, 76, 62, 225), 4.0f, 0, 1.2f);
            wdl->AddText({rCur.x + 4.0f, rCur.y + 1.0f}, IM_COL32(255, 178, 148, 255), rTxt.c_str());
        } else if (hero.resourceType == ResourceType::Focus) {
            ImGui::SameLine(0.0f, 14.0f);
            ImVec2 fCur = ImGui::GetCursorScreenPos();
            const std::string petTimeTxt = hero.activePets.front().permanent
                ? std::string("常驻")
                : std::format("{:.0f}s", hero.activePets.front().remainingSec);
            std::string fTxt = hero.activePets.empty()
                ? std::format("集中 {:.0f}/100 (+{:.1f}/s) · 战宠: 未召唤", hero.mana, hero.manaRegen)
                : std::format("集中 {:.0f}/100 (+{:.1f}/s) · 战宠: {} ({})",
                              hero.mana, hero.manaRegen,
                              hero.activePets.front().displayName, petTimeTxt);
            ImVec2 fsz = ImGui::CalcTextSize(fTxt.c_str());
            ImVec2 fp0{fCur.x - 4.0f, fCur.y - 2.0f};
            ImVec2 fp1{fCur.x + fsz.x + 12.0f, fCur.y + 18.0f};
            wdl->AddRectFilled(fp0, fp1, IM_COL32(24, 22, 12, 235), 4.0f);
            wdl->AddRect(fp0, fp1, IM_COL32(198, 152, 58, 225), 4.0f, 0, 1.2f);
            wdl->AddText({fCur.x + 4.0f, fCur.y + 1.0f}, IM_COL32(246, 212, 124, 255), fTxt.c_str());
        }

        ImGui::SetCursorScreenPos({h0.x + 62.0f, h0.y + 30.0f});
        ImGui::TextColored(ImVec4(0.84f, 0.78f, 0.64f, 1.0f),
                           "已掌握 %zu 项 (主动%d·被动%d) | 攻强: %.0f | 法伤: %.0f | 法强: %.0f%%",
                           hero.abilities.size(), activeCnt, passiveCnt,
                           hero.attackPower, hero.spellDamage, hero.spellPower * 100.0f);

        // Right-side Skill Points Medallion
        ImVec2 sp0{h1.x - 178.0f, h0.y + 8.0f};
        ImVec2 sp1{h1.x - 10.0f, h1.y - 8.0f};
        bool hasPts = hero.skillPoints > 0;
        wdl->AddRectFilledMultiColor(sp0, sp1,
                                     hasPts ? IM_COL32(84, 58, 16, 240) : IM_COL32(28, 24, 20, 235),
                                     hasPts ? IM_COL32(58, 40, 12, 240) : IM_COL32(20, 17, 15, 235),
                                     hasPts ? IM_COL32(42, 28, 8, 248)  : IM_COL32(15, 13, 12, 245),
                                     hasPts ? IM_COL32(34, 22, 8, 248)  : IM_COL32(13, 11, 10, 245));
        wdl->AddRect(sp0, sp1, hasPts ? IM_COL32(252, 212, 92, 255) : IM_COL32(118, 96, 56, 200), 5.0f, 0, hasPts ? 1.8f : 1.2f);
        std::string spTop = std::format("剩余技能点: {}", hero.skillPoints);
        std::string spBot = hasPts ? std::format("可升级法术: {} 项", upgradableCnt) : "每升 1 级获得 +1 点";
        ImVec2 ts1 = ImGui::CalcTextSize(spTop.c_str());
        ImVec2 ts2 = ImGui::CalcTextSize(spBot.c_str());
        wdl->AddText({sp0.x + ((sp1.x - sp0.x) - ts1.x) * 0.5f, sp0.y + 4.0f},
                     hasPts ? IM_COL32(255, 228, 98, 255) : IM_COL32(182, 174, 154, 220), spTop.c_str());
        wdl->AddText({sp0.x + ((sp1.x - sp0.x) - ts2.x) * 0.5f, sp0.y + 23.0f},
                     hasPts ? IM_COL32(118, 244, 136, 235) : IM_COL32(172, 162, 140, 200), spBot.c_str());

        ImGui::SetCursorScreenPos({h0.x, h1.y + 8.0f});
    }

    // =========================================================================
    // 2. BOOKMARK FILTER TABS
    // =========================================================================
    {
        auto drawBookmark = [&](int idx, const std::string& lbl, bool highlightGold = false) {
            bool sel = (state.filterTab == idx);
            if (sel) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.66f, 0.46f, 0.12f, 0.98f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.56f, 0.16f, 1.0f));
            } else if (highlightGold) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.38f, 0.27f, 0.10f, 0.94f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.54f, 0.38f, 0.14f, 0.98f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.14f, 0.11f, 0.92f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.32f, 0.24f, 0.14f, 0.96f));
            }
            if (ImGui::Button(lbl.c_str(), ImVec2(126.0f, 26.0f))) {
                state.filterTab = idx;
                audio.playSfx("sfx.click", 0.6f);
            }
            ImGui::PopStyleColor(2);
        };

        drawBookmark(0, std::format("全部 ({})##sbTab0", hero.abilities.size()));
        ImGui::SameLine(0.0f, 6.0f);
        drawBookmark(1, std::format("主动 ({})##sbTab1", activeCnt));
        ImGui::SameLine(0.0f, 6.0f);
        drawBookmark(2, std::format("被动 ({})##sbTab2", passiveCnt));
        ImGui::SameLine(0.0f, 6.0f);
        drawBookmark(3, std::format("可升级 ({})##sbTab3", upgradableCnt), upgradableCnt > 0);
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("左键选定法术查看右侧升级对比 · 右键卡片快速升级");
    }

    ImGui::Spacing();

    // Build filtered index list
    std::vector<int> filtered;
    for (int i = 0; i < static_cast<int>(hero.abilities.size()); ++i) {
        const auto& ab = hero.abilities[static_cast<std::size_t>(i)];
        if (state.filterTab == 1 && ab.isPassive) continue;
        if (state.filterTab == 2 && !ab.isPassive) continue;
        if (state.filterTab == 3 && !ab.canUpgrade) continue;
        filtered.push_back(i);
    }
    if (!filtered.empty()) {
        if (std::find(filtered.begin(), filtered.end(), state.selectedSlotIdx) == filtered.end()) {
            state.selectedSlotIdx = filtered.front();
        }
    } else if (!hero.abilities.empty()) {
        state.selectedSlotIdx = std::clamp(state.selectedSlotIdx, 0, static_cast<int>(hero.abilities.size()) - 1);
    }

    // =========================================================================
    // 3. DUAL-PAGE OPEN GRIMOIRE: [LEFT SPELL CARDS] | [SPINE] | [RIGHT DETAILS & UPGRADE COMPARE]
    // =========================================================================
    const float bodyH = std::max(380.0f, ImGui::GetContentRegionAvail().y);
    const float totalW = ImGui::GetContentRegionAvail().x;
    const float spineW = 14.0f;
    const float leftW = std::floor((totalW - spineW) * 0.51f);
    const float rightW = totalW - spineW - leftW;

    // ---- LEFT PAGE: SPELLBOOK DUAL-COLUMN CARDS ----
    ImGui::BeginChild("WowSpellbookLeftPage", ImVec2(leftW, bodyH), false);
    {
        ImDrawList* ldl = ImGui::GetWindowDrawList();
        ImVec2 lp0 = ImGui::GetWindowPos();
        ImVec2 lp1{lp0.x + leftW, lp0.y + bodyH};
        DrawParchmentPageFrame(ldl, lp0, lp1, true);

        // Page Header
        ImGui::SetCursorScreenPos({lp0.x + 14.0f, lp0.y + 10.0f});
        ImGui::TextColored(ImVec4(0.96f, 0.84f, 0.48f, 1.0f), "Ⅰ · 职业法术目录");
        ldl->AddLine({lp0.x + 12.0f, lp0.y + 32.0f}, {lp1.x - 12.0f, lp0.y + 32.0f}, IM_COL32(178, 142, 68, 145), 1.2f);

        ImGui::SetCursorScreenPos({lp0.x + 10.0f, lp0.y + 38.0f});
        ImGui::BeginChild("WowSpellCardsScroll", ImVec2(leftW - 20.0f, bodyH - 48.0f), false);
        {
            ImDrawList* cdl = ImGui::GetWindowDrawList();
            if (filtered.empty()) {
                ImGui::Spacing();
                ImGui::TextDisabled("当前筛选页签下暂无符合条件的法术。");
            } else {
                const float scrollAvail = ImGui::GetContentRegionAvail().x;
                const float gapX = 8.0f;
                const float cardW = std::max(175.0f, (scrollAvail - gapX) * 0.5f);
                const float cardH = 74.0f;
                const float icSz = 50.0f;

                for (int fi = 0; fi < static_cast<int>(filtered.size()); ++fi) {
                    int abIdx = filtered[static_cast<std::size_t>(fi)];
                    const auto& ab = hero.abilities[static_cast<std::size_t>(abIdx)];
                    bool isSel = (abIdx == state.selectedSlotIdx);

                    if (fi % 2 == 1) ImGui::SameLine(0.0f, gapX);
                    ImGui::PushID(8100 + abIdx);
                    ImVec2 cp0 = ImGui::GetCursorScreenPos();
                    ImVec2 cp1{cp0.x + cardW, cp0.y + cardH};

                    if (ImGui::InvisibleButton("##sbCard", ImVec2(cardW, cardH))) {
                        state.selectedSlotIdx = abIdx;
                        audio.playSfx("sfx.click", 0.55f);
                    }
                    bool hov = ImGui::IsItemHovered();
                    // 拖到主动作条槽位（main.cpp 的动作条接收 WCE_ABILITY 负载）
                    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                        ImGui::SetDragDropPayload("WCE_ABILITY", ab.abilityId.c_str(), ab.abilityId.size());
                        ImGui::Text("拖到动作条：%s", ab.displayName.c_str());
                        ImGui::EndDragDropSource();
                    }
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && ab.canUpgrade) {
                        SimCommand cmd;
                        cmd.tick = sim.currentTick();
                        cmd.kind = SimCommandKind::UpgradeAbility;
                        cmd.units = {heroHandle};
                        cmd.protoOrAbilityId = ab.abilityId;
                        sim.submitCommand(std::move(cmd));
                        audio.playSfx("sfx.levelup", 0.8f);
                    }

                    // Card backdrop
                    ImU32 bgTop = isSel ? IM_COL32(64, 48, 22, 238) : (hov ? IM_COL32(46, 36, 22, 228) : IM_COL32(24, 19, 15, 225));
                    ImU32 bgBot = isSel ? IM_COL32(38, 28, 14, 245) : (hov ? IM_COL32(28, 22, 15, 238) : IM_COL32(15, 12, 10, 238));
                    cdl->AddRectFilledMultiColor(cp0, cp1, bgTop, bgTop, bgBot, bgBot);
                    ImU32 cardBd = isSel ? IM_COL32(252, 212, 92, 255)
                                 : (hov ? IM_COL32(212, 174, 86, 235) : IM_COL32(114, 92, 52, 175));
                    cdl->AddRect(cp0, cp1, cardBd, 5.0f, 0, isSel ? 1.9f : 1.2f);

                    // Left 50x50 HD Ability Icon
                    ImVec2 icP0{cp0.x + 8.0f, cp0.y + (cardH - icSz) * 0.5f};
                    DrawSpellIconSocket(cdl, icP0, icSz, ab, clsKey, renderer, isSel || hov, animTimeSec, true);

                    // Right text info inside card (clipped cleanly to card bounds)
                    float tx = icP0.x + icSz + 9.0f;
                    cdl->PushClipRect({tx - 1.0f, cp0.y + 4.0f}, {cp1.x - 6.0f, cp1.y - 4.0f}, true);
                    std::string dispTitle = ab.fromTalent ? ("★" + ab.displayName)
                        : (ab.fromEquipment ? ("⚔" + ab.displayName)
                        : ((ab.talentDmgMult > 1.001f || ab.talentCdMult < 0.999f || ab.talentManaMult < 0.999f || ab.talentCritBonus > 0.001f ||
                            ab.talentRangeMult > 1.001f || ab.talentRadiusMult > 1.001f || ab.talentCastTimeMult < 0.999f)
                           ? ("✦" + ab.displayName) : ab.displayName));
                    cdl->AddText({tx, cp0.y + 8.0f},
                                 ab.fromTalent ? IM_COL32(255, 224, 96, 255)
                                               : (ab.fromEquipment ? IM_COL32(255, 178, 76, 255) : SchoolU32(ab.damageSchool, 255)),
                                 dispTitle.c_str());

                    std::string metaLine = ab.isPassive
                        ? std::format("被动 · {}系", DamageSchoolNameZh(ab.damageSchool))
                        : std::format("{}系 · 耗{:.0f} · {:.1f}s", DamageSchoolNameZh(ab.damageSchool), ab.manaCost, ab.maxCooldownSec);
                    if (hero.resourceType == ResourceType::Energy && ab.comboDelta != 0) {
                        metaLine += (ab.comboDelta > 0) ? std::format(" · +{}★", ab.comboDelta) : std::string(" · 终结技");
                    } else if (ab.resourceGenerate > 0.01f) {
                        metaLine += std::format(" · +{:.0f}{}", ab.resourceGenerate, ResourceTypeNameZh(hero.resourceType));
                    } else if (ab.spellEffect == "execute" || ab.spellEffect == "execute_strike") {
                        metaLine += " · 斩杀×2";
                    } else if (ab.spellEffect == "interrupt") {
                        metaLine += " · 打断锁系";
                    }
                    cdl->AddText({tx, cp0.y + 29.0f}, IM_COL32(200, 190, 165, 225), metaLine.c_str());

                    std::string valLine;
                    ImU32 valCol = IM_COL32(168, 228, 176, 230);
                    if (ab.level >= ab.maxLevel) {
                        valLine = "✦ 已满级";
                        valCol = IM_COL32(255, 218, 78, 255);
                    } else if (ab.damage > 0.01f) {
                        valLine = std::format("伤 {:.0f} -> {:.0f}", ab.damage, ab.nextDamage);
                        valCol = ab.canUpgrade ? IM_COL32(112, 246, 130, 255) : IM_COL32(188, 180, 156, 215);
                    } else if (ab.heal > 0.01f) {
                        valLine = std::format("疗 {:.0f} -> {:.0f}", ab.heal, ab.nextHeal);
                        valCol = ab.canUpgrade ? IM_COL32(112, 246, 130, 255) : IM_COL32(188, 180, 156, 215);
                    } else {
                        valLine = std::format("Lv.{} -> Lv.{}", ab.level, ab.level + 1);
                        valCol = ab.canUpgrade ? IM_COL32(112, 246, 130, 255) : IM_COL32(188, 180, 156, 215);
                    }
                    cdl->AddText({tx, cp0.y + 49.0f}, valCol, valLine.c_str());
                    cdl->PopClipRect();

                    if (hov) {
                        DrawWowAbilityTooltip(ab, hero, sim.objectDB(), renderer);
                    }
                    ImGui::PopID();
                }
            }

            // Learnable class tactical abilities (e.g. Warrior Pummel, Rogue Kick, Mage Counterspell/Evocation, Shaman Wind Shear)
            {
                std::vector<const BakedAbilityProto*> learnable;
                const std::string clsPrefix = !clsKey.empty() ? std::format("ability.{}.", clsKey) : std::string{};
                if (!clsPrefix.empty()) {
                    for (const auto& proto : sim.objectDB().abilities()) {
                        if (!proto.idStr.starts_with(clsPrefix)) continue;
                        bool alreadyKnown = false;
                        for (const auto& owned : hero.abilities) {
                            if (owned.abilityId == proto.idStr) { alreadyKnown = true; break; }
                        }
                        if (!alreadyKnown) learnable.push_back(&proto);
                    }
                }
                if (!learnable.empty()) {
                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::TextColored(ImVec4(0.98f, 0.84f, 0.44f, 1.0f), "✦ 可习得职业战术技（习得后自动填入 12 格主动作条空位，可拖拽排版）");
                    const float rowW = std::max(200.0f, ImGui::GetContentRegionAvail().x);
                    const float rowH = 54.0f;
                    const float icSz = 42.0f;
                    for (int li = 0; li < static_cast<int>(learnable.size()); ++li) {
                        const auto& lp = *learnable[static_cast<std::size_t>(li)];
                        ImGui::PushID(8800 + li);
                        ImVec2 lp0 = ImGui::GetCursorScreenPos();
                        ImVec2 lp1{lp0.x + rowW, lp0.y + rowH};
                        cdl->AddRectFilledMultiColor(lp0, lp1,
                                                     IM_COL32(30, 24, 16, 232), IM_COL32(30, 24, 16, 232),
                                                     IM_COL32(18, 14, 10, 242), IM_COL32(18, 14, 10, 242));
                        cdl->AddRect(lp0, lp1, IM_COL32(186, 146, 66, 215), 4.0f, 0, 1.3f);

                        ImVec2 ic0{lp0.x + 6.0f, lp0.y + (rowH - icSz) * 0.5f};
                        ImVec2 ic1{ic0.x + icSz, ic0.y + icSz};
                        cdl->AddRectFilled(ic0, ic1, IM_COL32(16, 13, 11, 245), 3.0f);
                        auto tex = renderer.getHdAbilityIconTexture(lp.idStr, clsKey);
                        if (tex) {
                            cdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                                                 {ic0.x + 1.5f, ic0.y + 1.5f}, {ic1.x - 1.5f, ic1.y - 1.5f},
                                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 2.5f);
                        }
                        cdl->AddRect(ic0, ic1, SchoolU32(lp.damageSchool, 245), 3.0f, 0, 1.5f);

                        const std::string dispName = sim.objectDB().stringTable().lookup(lp.nameKey);
                        const float textX = ic1.x + 9.0f;
                        const float btnW = 72.0f;
                        cdl->PushClipRect({textX, lp0.y + 4.0f}, {lp1.x - btnW - 12.0f, lp1.y - 4.0f}, true);
                        cdl->AddText({textX, lp0.y + 7.0f}, SchoolU32(lp.damageSchool, 255), dispName.c_str());
                        std::string subLine = (lp.spellEffect == "interrupt")
                            ? std::format("打断锁系 {:.0f}s · 不占GCD · 耗{:.0f} · {:.0f}sCD",
                                          lp.lockoutSec, lp.manaCostAtLevel(1), lp.cooldownAtLevel(1))
                            : std::format("{}系 · 耗{:.0f} · {:.0f}sCD",
                                          DamageSchoolNameZh(lp.damageSchool), lp.manaCostAtLevel(1), lp.cooldownAtLevel(1));
                        cdl->AddText({textX, lp0.y + 28.0f}, IM_COL32(204, 194, 168, 228), subLine.c_str());
                        cdl->PopClipRect();

                        ImGui::SetCursorScreenPos({lp0.x, lp0.y});
                        ImGui::InvisibleButton("##learnHover", ImVec2(rowW - btnW - 12.0f, rowH));
                        if (ImGui::IsItemHovered()) {
                            AbilityView av;
                            av.abilityId = lp.idStr;
                            av.displayName = dispName;
                            av.hotkey = lp.hotkey;
                            av.targetType = lp.targetType;
                            av.spellEffect = lp.spellEffect;
                            av.damageSchool = lp.damageSchool;
                            av.level = 1;
                            av.maxLevel = lp.maxLevel;
                            av.damage = lp.damageAtLevel(1);
                            av.nextDamage = lp.damageAtLevel(std::min(lp.maxLevel, 2));
                            av.heal = lp.healAtLevel(1);
                            av.nextHeal = lp.healAtLevel(std::min(lp.maxLevel, 2));
                            av.manaCost = lp.manaCostAtLevel(1);
                            av.nextManaCost = lp.manaCostAtLevel(std::min(lp.maxLevel, 2));
                            av.maxCooldownSec = lp.cooldownAtLevel(1);
                            av.nextCooldownSec = lp.cooldownAtLevel(std::min(lp.maxLevel, 2));
                            av.castRange = lp.castRange;
                            av.aoeRadius = lp.aoeRadius;
                            av.isPassive = lp.isPassive;
                            av.triggersGcd = lp.triggersGcd;
                            DrawWowAbilityTooltip(av, hero, sim.objectDB(), renderer);
                        }

                        ImGui::SetCursorScreenPos({lp1.x - btnW - 8.0f, lp0.y + 12.0f});
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.50f, 0.24f, 0.96f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.64f, 0.32f, 1.0f));
                        if (ImGui::Button("学习##learnBtn", ImVec2(btnW, 30.0f))) {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            cmd.kind = SimCommandKind::LearnExtraAbility;
                            cmd.units = {heroHandle};
                            cmd.protoOrAbilityId = lp.idStr;
                            sim.submitCommand(std::move(cmd));
                            audio.playSfx("sfx.levelup", 0.8f);
                        }
                        ImGui::PopStyleColor(2);
                        ImGui::SetCursorScreenPos({lp0.x, lp1.y + 6.0f});
                        ImGui::PopID();
                    }
                }
            }
        }
        ImGui::EndChild();
    }
    ImGui::EndChild();

    // ---- CENTER ORNATE LEATHER & GOLD BOOK SPINE ----
    ImGui::SameLine(0.0f, 0.0f);
    {
        ImVec2 sp0 = ImGui::GetCursorScreenPos();
        ImVec2 sp1{sp0.x + spineW, sp0.y + bodyH};
        ImGui::Dummy(ImVec2(spineW, bodyH));
        wdl->AddRectFilledMultiColor(sp0, sp1,
                                     IM_COL32(16, 12, 9, 250), IM_COL32(8, 6, 5, 255),
                                     IM_COL32(16, 12, 9, 250), IM_COL32(8, 6, 5, 255));
        float midX = sp0.x + spineW * 0.5f;
        wdl->AddLine({midX, sp0.y + 4.0f}, {midX, sp1.y - 4.0f}, IM_COL32(186, 146, 68, 190), 1.5f);
        for (int band = 1; band <= 5; ++band) {
            float by = sp0.y + bodyH * (static_cast<float>(band) / 6.0f);
            wdl->AddRectFilled({sp0.x + 2.0f, by - 3.0f}, {sp1.x - 2.0f, by + 3.0f}, IM_COL32(158, 122, 54, 215), 2.0f);
        }
    }

    // ---- RIGHT PAGE: SPELL DETAIL, RANK UPGRADE COMPARISON & FULL LEVEL MATRIX ----
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::BeginChild("WowSpellbookRightPage", ImVec2(rightW, bodyH), false);
    {
        ImDrawList* rdl = ImGui::GetWindowDrawList();
        ImVec2 rp0 = ImGui::GetWindowPos();
        ImVec2 rp1{rp0.x + rightW, rp0.y + bodyH};
        DrawParchmentPageFrame(rdl, rp0, rp1, false);

        ImGui::SetCursorScreenPos({rp0.x + 14.0f, rp0.y + 10.0f});
        ImGui::TextColored(ImVec4(0.96f, 0.84f, 0.48f, 1.0f), "Ⅱ · 法术详览与升级对比");
        rdl->AddLine({rp0.x + 12.0f, rp0.y + 32.0f}, {rp1.x - 12.0f, rp0.y + 32.0f}, IM_COL32(178, 142, 68, 145), 1.2f);

        if (hero.abilities.empty() || state.selectedSlotIdx < 0 ||
            state.selectedSlotIdx >= static_cast<int>(hero.abilities.size())) {
            ImGui::SetCursorScreenPos({rp0.x + 16.0f, rp0.y + 48.0f});
            ImGui::TextDisabled("英雄尚未习得任何技能。");
        } else {
            const auto& ab = hero.abilities[static_cast<std::size_t>(state.selectedSlotIdx)];
            const BakedAbilityProto* proto = sim.objectDB().getAbilityById(ProtoId(ab.abilityId));
            Color4 sc = DamageSchoolColor(ab.damageSchool);

            ImGui::SetCursorScreenPos({rp0.x + 14.0f, rp0.y + 40.0f});
            ImGui::BeginChild("WowSpellDetailInner", ImVec2(rightW - 28.0f, bodyH - 96.0f), false);
            {
                ImDrawList* idl = ImGui::GetWindowDrawList();

                // 3A. Large 64x64 Icon + Spell Header + Rank Pips
                ImVec2 ic0 = ImGui::GetCursorScreenPos();
                DrawSpellIconSocket(idl, ic0, 62.0f, ab, clsKey, renderer, true, animTimeSec, false);
                ImGui::Dummy(ImVec2(62.0f, 62.0f));
                ImGui::SameLine(0.0f, 12.0f);

                ImGui::BeginGroup();
                ImGui::TextColored(ImVec4(sc.r, sc.g, sc.b, 1.0f), "%s", ab.displayName.c_str());
                if (!ab.hotkey.empty() && !ab.isPassive) {
                    ImGui::SameLine(0.0f, 8.0f);
                    ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "[%s]", ab.hotkey.c_str());
                }
                if (ab.fromTalent) {
                    ImGui::SameLine(0.0f, 8.0f);
                    ImGui::TextColored(ImVec4(1.0f, 0.80f, 0.24f, 1.0f), "★ 天赋解锁");
                }
                if (ab.fromEquipment) {
                    ImGui::SameLine(0.0f, 8.0f);
                    ImGui::TextColored(ImVec4(1.0f, 0.66f, 0.24f, 1.0f), "⚔ 武器技能");
                }
                ImGui::TextColored(ImVec4(0.86f, 0.82f, 0.70f, 1.0f), "%s系  ·  %s",
                                   DamageSchoolNameZh(ab.damageSchool),
                                   TargetTypeNameZh(ab));

                // Rank progression golden orbs (● ● ○ ○)
                ImVec2 pipStart = ImGui::GetCursorScreenPos();
                for (int r = 1; r <= ab.maxLevel; ++r) {
                    ImVec2 pc{pipStart.x + 7.0f + static_cast<float>(r - 1) * 18.0f, pipStart.y + 9.0f};
                    bool filled = (r <= ab.level);
                    bool isNext = (r == ab.level + 1 && ab.canUpgrade);
                    idl->AddCircleFilled(pc, 5.5f,
                                         filled ? IM_COL32(252, 206, 68, 255)
                                                : (isNext ? IM_COL32(72, 212, 96, 180) : IM_COL32(34, 28, 22, 230)), 14);
                    idl->AddCircle(pc, 5.5f,
                                   filled ? IM_COL32(255, 236, 150, 255)
                                          : (isNext ? IM_COL32(106, 252, 128, 240) : IM_COL32(138, 114, 66, 210)), 14, 1.3f);
                }
                ImGui::Dummy(ImVec2(static_cast<float>(ab.maxLevel) * 18.0f + 4.0f, 18.0f));
                ImGui::SameLine(0.0f, 6.0f);
                ImGui::TextColored(ab.level >= ab.maxLevel ? ImVec4(1.0f, 0.84f, 0.28f, 1.0f) : ImVec4(0.86f, 0.84f, 0.74f, 1.0f),
                                   "Lv.%d / %d%s", ab.level, ab.maxLevel, ab.level >= ab.maxLevel ? " (满级)" : "");
                ImGui::EndGroup();

                ImGui::Spacing();
                ImGui::Separator();

                if (ab.talentDmgMult > 1.001f || ab.talentCdMult < 0.999f ||
                    ab.talentManaMult < 0.999f || ab.talentCritBonus > 0.001f ||
                    ab.talentRangeMult > 1.001f || ab.talentRadiusMult > 1.001f || ab.talentCastTimeMult < 0.999f) {
                    std::string tLine = "✦ 已受天赋强化:";
                    if (ab.talentDmgMult > 1.001f)   tLine += std::format(" 威力+{:.0f}%", (ab.talentDmgMult - 1.0f) * 100.0f);
                    if (ab.talentCdMult < 0.999f)    tLine += std::format(" 冷却-{:.0f}%", (1.0f - ab.talentCdMult) * 100.0f);
                    if (ab.talentManaMult < 0.999f)  tLine += std::format(" 消耗-{:.0f}%", (1.0f - ab.talentManaMult) * 100.0f);
                    if (ab.talentCritBonus > 0.001f) tLine += std::format(" 暴击+{:.1f}%", ab.talentCritBonus * 100.0f);
                    if (ab.talentRangeMult > 1.001f)   tLine += std::format(" 射程+{:.0f}%", (ab.talentRangeMult - 1.0f) * 100.0f);
                    if (ab.talentRadiusMult > 1.001f)  tLine += std::format(" 范围+{:.0f}%", (ab.talentRadiusMult - 1.0f) * 100.0f);
                    if (ab.talentCastTimeMult < 0.999f) tLine += std::format(" 吟唱-{:.0f}%", (1.0f - ab.talentCastTimeMult) * 100.0f);
                    ImGui::TextColored(ImVec4(0.42f, 0.90f, 1.0f, 1.0f), "%s", tLine.c_str());
                }

                // 3B. Current Rank vs Next Rank Upgrade Comparison Table
                const float sp = std::max(hero.spellPower, 0.1f);
                const bool isPhys = (ab.damageSchool == DamageSchool::Physical);
                const bool isChain = (ab.spellEffect == "chain" || ab.spellEffect == "chain_bounce");
                const bool isAoe = !isChain && (ab.spellEffect.empty() || ab.spellEffect == "aoe_damage" ||
                                                ab.spellEffect == "zone_dot" || ab.spellEffect == "dash_knockback" ||
                                                ab.spellEffect == "entangle" || ab.spellEffect == "blink" ||
                                                ab.spellEffect == "meteor_summon");
                const float coeffMult = isChain ? 0.8f : (isAoe ? (1.0f / 3.0f) : 1.0f);
                const float physCoeff = isAoe ? 0.30f : 0.45f;
                const float apAdd = std::max(0.0f, hero.attackPower) * (isPhys ? physCoeff : 0.35f * coeffMult);
                const float spAdd = std::max(0.0f, hero.spellDamage) * 0.85f * coeffMult;
                const float healAdd = std::max(0.0f, hero.healingPower) * 0.85f;
                const float dmgMult = isPhys ? 1.0f : sp;
                const float weaponAvg = 0.5f * (hero.minDamage + hero.maxDamage);
                const float swingApEst = (hero.attackPower > 0.001f && hero.attackCooldown > 0.05f)
                                         ? (hero.attackPower / 14.0f) * hero.attackCooldown : 0.0f;
                const float weaponNoAp = std::max(0.0f, weaponAvg - swingApEst);
                const float dmgAdd = (ab.weaponDmgPct > 0.01f) ? ((weaponNoAp + apAdd) * ab.weaponDmgPct)
                                                               : (isPhys ? apAdd : spAdd);
                if (ab.level < ab.maxLevel) {
                    ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.32f, 1.0f), "✦ 升级数值对比 (Lv.%d -> Lv.%d)", ab.level, ab.level + 1);
                    if (ImGui::BeginTable("WowSpellCmpTbl", 4,
                                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                        ImGui::TableSetupColumn("属性项", ImGuiTableColumnFlags_WidthFixed, 92.0f);
                        ImGui::TableSetupColumn("当前等级");
                        ImGui::TableSetupColumn("下一等级");
                        ImGui::TableSetupColumn("变化", ImGuiTableColumnFlags_WidthFixed, 76.0f);
                        ImGui::TableHeadersRow();

                        const ImVec4 posGreen(0.24f, 0.98f, 0.38f, 1.0f);
                        const ImVec4 negAmber(1.0f, 0.64f, 0.28f, 1.0f);
                        const ImVec4 neutral(0.66f, 0.64f, 0.58f, 1.0f);

                        if (ab.damage > 0.01f || ab.nextDamage > 0.01f) {
                            float d = ab.nextDamage - ab.damage;
                            EmitCompareMetricRow(ab.weaponDmgPct > 0.01f ? "附加伤害" : "基础伤害",
                                                 std::format("{:.0f}", ab.damage),
                                                 std::format("{:.0f}", ab.nextDamage),
                                                 d > 0.05f ? std::format("+{:.0f} ▲", d) : "-",
                                                 d > 0.05f ? posGreen : neutral);
                            float curEff = (ab.damage > 0.01f || ab.weaponDmgPct > 0.01f) ? (ab.damage + dmgAdd) * dmgMult : 0.0f;
                            float nxtEff = (ab.nextDamage > 0.01f || ab.weaponDmgPct > 0.01f) ? (ab.nextDamage + dmgAdd) * dmgMult : 0.0f;
                            float ed = nxtEff - curEff;
                            EmitCompareMetricRow(ab.weaponDmgPct > 0.01f ? "武器伤害后" : (isPhys ? "攻强后伤害" : "法伤后伤害"),
                                                 std::format("{:.0f}", curEff),
                                                 std::format("{:.0f}", nxtEff),
                                                 ed > 0.05f ? std::format("+{:.0f} ▲", ed) : "-",
                                                 ed > 0.05f ? posGreen : neutral);
                        }
                        if (ab.heal > 0.01f || ab.nextHeal > 0.01f) {
                            float dh = ab.nextHeal - ab.heal;
                            EmitCompareMetricRow("基础治疗",
                                                 std::format("{:.0f}", ab.heal),
                                                 std::format("{:.0f}", ab.nextHeal),
                                                 dh > 0.05f ? std::format("+{:.0f} ▲", dh) : "-",
                                                 dh > 0.05f ? posGreen : neutral);
                            float curH = (ab.heal > 0.01f) ? (ab.heal + healAdd) * sp : 0.0f;
                            float nxtH = (ab.nextHeal > 0.01f) ? (ab.nextHeal + healAdd) * sp : 0.0f;
                            float eh = nxtH - curH;
                            EmitCompareMetricRow("法伤后治疗",
                                                 std::format("{:.0f}", curH),
                                                 std::format("{:.0f}", nxtH),
                                                 eh > 0.05f ? std::format("+{:.0f} ▲", eh) : "-",
                                                 eh > 0.05f ? posGreen : neutral);
                        }
                        if (!ab.isPassive) {
                            float dm = ab.nextManaCost - ab.manaCost;
                            std::string dmStr = std::abs(dm) < 0.05f ? "不变" : std::format("{:+.0f}", dm);
                            EmitCompareMetricRow(std::format("{}消耗", ResourceTypeNameZh(hero.resourceType)).c_str(),
                                                 std::format("{:.0f}", ab.manaCost),
                                                 std::format("{:.0f}", ab.nextManaCost),
                                                 dmStr,
                                                 dm < -0.05f ? posGreen : (dm > 0.05f ? negAmber : neutral));

                            float dc = ab.nextCooldownSec - ab.maxCooldownSec;
                            std::string dcStr = std::abs(dc) < 0.02f ? "不变" : std::format("{:+.1f}s", dc);
                            EmitCompareMetricRow("冷却时间",
                                                 std::format("{:.1f}s", ab.maxCooldownSec),
                                                 std::format("{:.1f}s", ab.nextCooldownSec),
                                                 dcStr,
                                                 dc < -0.02f ? ImVec4(0.42f, 0.94f, 1.0f, 1.0f) : (dc > 0.02f ? negAmber : neutral));
                        }
                        ImGui::EndTable();
                    }
                } else {
                    ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.28f, 1.0f), "✦ 该法术已达满级 (Lv.%d/%d)", ab.level, ab.maxLevel);
                    if (ab.damage > 0.01f || ab.weaponDmgPct > 0.01f) {
                        if (ab.weaponDmgPct > 0.01f) {
                            ImGui::BulletText("武器伤害 %.0f%% (基础均伤 %.0f + 攻强 %.0f) + 附加 %.0f  (≈ %.0f 伤)",
                                              ab.weaponDmgPct * 100.0f, weaponNoAp, apAdd, ab.damage, (ab.damage + dmgAdd) * dmgMult);
                        } else {
                            ImGui::BulletText("基础伤害: %.0f  (计入%s ≈ %.0f)",
                                              ab.damage, isPhys ? "攻强" : "法伤与法强", (ab.damage + dmgAdd) * dmgMult);
                        }
                    }
                    if (ab.heal > 0.01f) {
                        ImGui::BulletText("基础治疗: %.0f  (计入治疗效果与法强 ≈ %.0f)",
                                          ab.heal, (ab.heal + healAdd) * sp);
                    }
                    if (!ab.isPassive) {
                        ImGui::BulletText("%s消耗: %.0f  |  冷却时间: %.1f 秒",
                                          ResourceTypeNameZh(hero.resourceType), ab.manaCost, ab.maxCooldownSec);
                    }
                }

                // 3C. Full Level Progression Matrix (from BakedAbilityProto)
                if (proto && ab.maxLevel > 1) {
                    ImGui::Spacing();
                    ImGui::TextColored(ImVec4(0.76f, 0.88f, 1.0f, 1.0f), "全等级成长一览:");
                    int cols = std::min(ab.maxLevel, 5) + 1;
                    if (ImGui::BeginTable("WowSpellFullScale", cols,
                                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame)) {
                        ImGui::TableSetupColumn("项目");
                        for (int lv = 1; lv < cols; ++lv) {
                            ImGui::TableSetupColumn(std::format("Lv.{}", lv).c_str());
                        }
                        ImGui::TableHeadersRow();

                        auto emitScaleRow = [&](const char* name, auto fn, const char* fmt) {
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            ImGui::TextDisabled("%s", name);
                            for (int lv = 1; lv < cols; ++lv) {
                                ImGui::TableSetColumnIndex(lv);
                                ImVec4 col = (lv == ab.level) ? ImVec4(1.0f, 0.86f, 0.30f, 1.0f)
                                           : ((lv == ab.level + 1 && ab.canUpgrade) ? ImVec4(0.32f, 0.98f, 0.44f, 1.0f)
                                                                                    : ImVec4(0.76f, 0.74f, 0.68f, 1.0f));
                                ImGui::TextColored(col, fmt, fn(lv));
                            }
                        };
                        if (!proto->damage.empty() && proto->damageAtLevel(ab.maxLevel) > 0.01f) {
                            emitScaleRow("伤害", [&](int lv) { return proto->damageAtLevel(lv); }, "%.0f");
                        }
                        if (!proto->heal.empty() && proto->healAtLevel(ab.maxLevel) > 0.01f) {
                            emitScaleRow("治疗", [&](int lv) { return proto->healAtLevel(lv); }, "%.0f");
                        }
                        if (!ab.isPassive) {
                            emitScaleRow("消耗", [&](int lv) { return proto->manaCostAtLevel(lv); }, "%.0f");
                            emitScaleRow("冷却", [&](int lv) { return proto->cooldownAtLevel(lv); }, "%.1fs");
                        }
                        ImGui::EndTable();
                    }
                }

                // 3C-2. Rogue 1~5 Star Finisher Multiplier & Damage/Duration Breakdown Table
                if (hero.resourceType == ResourceType::Energy && hero.maxComboPoints > 0 && proto && proto->comboDelta < 0) {
                    ImGui::Spacing();
                    const int maxCp = std::min(5, hero.maxComboPoints);
                    const bool hasDmg = (ab.damage > 0.01f);
                    const float effBase = hasDmg ? (ab.damage + dmgAdd) * sp : 0.0f;
                    const bool hasBuffDur = (!proto->applyBuffStr.empty() && proto->buffDuration > 0.01f);
                    const bool isExec = (ab.spellEffect == "execute" || ab.spellEffect == "execute_strike");

                    if (hero.comboPoints > 0) {
                        const float curMult = 1.0f + 0.25f * static_cast<float>(hero.comboPoints);
                        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.30f, 1.0f),
                                           "★ 1~%d星终结技倍率明细 (当前 %d/%d ★ → 触发 ×%.2f):",
                                           maxCp, hero.comboPoints, hero.maxComboPoints, curMult);
                    } else {
                        ImGui::TextColored(ImVec4(1.0f, 0.54f, 0.40f, 1.0f),
                                           "★ 1~%d星终结技倍率明细 (当前 0/%d ★ · 需至少 1★ 施放):",
                                           maxCp, hero.maxComboPoints);
                    }

                    const int colCount = hasBuffDur ? 4 : (isExec ? 4 : 3);
                    if (ImGui::BeginTable("WowSpellComboTbl", colCount,
                                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                        ImGui::TableSetupColumn("连击星级", ImGuiTableColumnFlags_WidthFixed, 76.0f);
                        ImGui::TableSetupColumn("终结倍率");
                        if (hasDmg) ImGui::TableSetupColumn("预估伤害");
                        else        ImGui::TableSetupColumn("伤害增幅");
                        if (hasBuffDur)      ImGui::TableSetupColumn("状态时长");
                        else if (isExec)     ImGui::TableSetupColumn("斩杀(≤35%HP)");
                        ImGui::TableHeadersRow();

                        for (int s = 1; s <= maxCp; ++s) {
                            const bool isCur = (s == hero.comboPoints);
                            const float mult = 1.0f + 0.25f * static_cast<float>(s);
                            ImGui::TableNextRow();
                            if (isCur) {
                                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, IM_COL32(92, 66, 18, 175));
                            }
                            ImVec4 rowCol = isCur ? ImVec4(1.0f, 0.88f, 0.32f, 1.0f)
                                                  : (s == maxCp ? ImVec4(1.0f, 0.58f, 0.36f, 1.0f)
                                                                : ImVec4(0.86f, 0.82f, 0.72f, 1.0f));
                            ImGui::TableSetColumnIndex(0);
                            ImGui::TextColored(rowCol, "%s%d★%s", isCur ? "▶ " : "  ", s, s == maxCp ? " [满]" : "");
                            ImGui::TableSetColumnIndex(1);
                            ImGui::TextColored(rowCol, "×%.2f (+%d%%)", mult, s * 25);
                            ImGui::TableSetColumnIndex(2);
                            if (hasDmg) {
                                ImGui::TextColored(isCur ? ImVec4(1.0f, 0.90f, 0.36f, 1.0f) : ImVec4(0.98f, 0.82f, 0.44f, 1.0f),
                                                   "≈ %.0f", effBase * mult);
                            } else {
                                ImGui::TextColored(rowCol, "+%d%%", s * 25);
                            }
                            if (hasBuffDur) {
                                ImGui::TableSetColumnIndex(3);
                                const float totalDur = proto->buffDuration + 0.35f * static_cast<float>(s);
                                ImGui::TextColored(isCur ? ImVec4(0.42f, 0.96f, 0.62f, 1.0f) : ImVec4(0.72f, 0.84f, 1.0f, 1.0f),
                                                   "%.2fs (+%.2fs)", totalDur, 0.35f * static_cast<float>(s));
                            } else if (isExec) {
                                ImGui::TableSetColumnIndex(3);
                                ImGui::TextColored(isCur ? ImVec4(1.0f, 0.48f, 0.38f, 1.0f) : ImVec4(0.96f, 0.62f, 0.48f, 1.0f),
                                                   "≈ %.0f (×2)", effBase * mult * 2.0f);
                            }
                        }
                        ImGui::EndTable();
                    }
                }

                // 3C-3. Warrior / Executioner <=35% HP Execute x2 Breakdown (for non-combo execute/execute_strike skills)
                if ((ab.spellEffect == "execute" || ab.spellEffect == "execute_strike") &&
                    !(hero.resourceType == ResourceType::Energy && proto && proto->comboDelta < 0) &&
                    ab.damage > 0.01f) {
                    ImGui::Spacing();
                    const float effNormal = (ab.damage + dmgAdd) * sp;
                    ImGui::TextColored(ImVec4(1.0f, 0.46f, 0.36f, 1.0f),
                                       "⚔ 斩杀处决明细 (目标生命 ≤35%% 时触发 ×2.00):");
                    if (ImGui::BeginTable("WowSpellExecTbl", 3,
                                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                        ImGui::TableSetupColumn("触发阶段");
                        ImGui::TableSetupColumn("伤害倍率", ImGuiTableColumnFlags_WidthFixed, 86.0f);
                        ImGui::TableSetupColumn("预估伤害");
                        ImGui::TableHeadersRow();
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0); ImGui::TextColored(ImVec4(0.86f, 0.82f, 0.72f, 1.0f), "常规目标 (>35%% HP)");
                        ImGui::TableSetColumnIndex(1); ImGui::TextColored(ImVec4(0.86f, 0.82f, 0.72f, 1.0f), "×1.00");
                        ImGui::TableSetColumnIndex(2); ImGui::TextColored(ImVec4(0.98f, 0.84f, 0.46f, 1.0f), "≈ %.0f", effNormal);
                        ImGui::TableNextRow();
                        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, IM_COL32(92, 28, 22, 165));
                        ImGui::TableSetColumnIndex(0); ImGui::TextColored(ImVec4(1.0f, 0.48f, 0.38f, 1.0f), "▶ 斩杀线 (≤35%% HP)");
                        ImGui::TableSetColumnIndex(1); ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.30f, 1.0f), "×2.00 (+100%%)");
                        ImGui::TableSetColumnIndex(2); ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.32f, 1.0f), "≈ %.0f", effNormal * 2.0f);
                        ImGui::EndTable();
                    }
                }

                // 3C-4. Hunter Bestial Wrath / Pet Summon Live Synergy Box
                if (hero.resourceType == ResourceType::Focus &&
                    (ab.abilityId == "ability.hunter.bestial_wrath" || ab.abilityId == "ability.hunter.call_pet" ||
                     ab.abilityId == "ability.talent.stampede")) {
                    ImGui::Spacing();
                    ImGui::TextColored(ImVec4(0.56f, 0.96f, 0.52f, 1.0f), "★ 猎人战宠协战实时状态:");
                    if (hero.activePets.empty()) {
                        ImGui::BulletText("当前无活跃战宠；召唤后脱战自动跟随主人，重复施放刷新状态。");
                    } else {
                        for (const auto& pet : hero.activePets) {
                            const std::string petTimeTxt = pet.permanent ? std::string("常驻") : std::format("{:.0f}s", pet.remainingSec);
                            ImGui::BulletText("%s: 生命 %.0f/%.0f · 攻击 %.0f · %s%s",
                                              pet.displayName.c_str(), pet.hp, pet.maxHp, pet.attackDamage, petTimeTxt.c_str(),
                                              pet.hasBestialWrath ? " [狂野怒火激活中]" : "");
                        }
                    }
                    if (ab.abilityId == "ability.hunter.bestial_wrath") {
                        ImGui::BulletText("无视距离精准同步强化猎人自身 + 全部活跃战宠 (+40%%伤/+35%%攻速/+20%%移速) 并恢复 +30 集中值。");
                    }
                }

                // 3D. Spell Mechanics & Special Effects Details
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.92f, 0.84f, 0.54f, 1.0f), "法术机制与附加效果:");
                if (!ab.isPassive) {
                    const char* effZh = SpellEffectNameZh(ab.spellEffect);
                    if (effZh[0] != '\0') ImGui::BulletText("法术类型: %s (%s)", effZh, TargetTypeNameZh(ab));
                    else ImGui::BulletText("施放方式: %s", TargetTypeNameZh(ab));
                    ImGui::BulletText("施法射程: %.1f 码  |  范围半径: %.1f 码", ab.castRange, ab.aoeRadius);
                    const float castSecBase2 = ab.baseCastTimeSec > 0.001f ? ab.baseCastTimeSec
                                                                           : (proto ? proto->castTimeSec * ab.talentCastTimeMult : 0.0f);
                    const float castSecEff2 = ab.effectiveCastTimeSec > 0.001f ? ab.effectiveCastTimeSec : castSecBase2;
                    if (proto && castSecEff2 > 0.05f) {
                        if (castSecBase2 > castSecEff2 + 0.02f) {
                            ImGui::BulletText("施法时间: %.2f 秒 (原 %.2f 秒，受急速加速)", castSecEff2, castSecBase2);
                        } else {
                            ImGui::BulletText("施法时间: %.2f 秒 (吟唱引导)", castSecEff2);
                        }
                    } else {
                        ImGui::BulletText("施法时间: 瞬发");
                    }
                } else {
                    ImGui::BulletText("效果模式: %s (常驻触发)", (proto && proto->isAura) ? "范围光环" : "常驻被动");
                }
                if (proto) {
                    if (!proto->applyBuffStr.empty()) {
                        std::string bName = proto->applyBuffStr;
                        if (const auto* bp = sim.objectDB().getBuffById(ProtoId(proto->applyBuffStr))) {
                            bName = sim.objectDB().stringTable().lookup(bp->nameKey);
                        }
                        ImGui::BulletText("附带状态: %s (持续 %.1f 秒)", bName.c_str(), proto->buffDuration);
                    }
                    if (proto->shieldAmount > 0.01f) ImGui::BulletText("护盾吸收: %.0f 点伤害", proto->shieldAmount);
                    if (proto->chainBounces > 0)     ImGui::BulletText("连锁弹射: %d 次弹跳", proto->chainBounces);
                    if (proto->knockbackDist > 0.01f)ImGui::BulletText("强制击退: %.1f 码", proto->knockbackDist);
                    if (proto->resourceGenerate > 0.01f) {
                        ImGui::BulletText("资源生成: +%.0f 点%s", proto->resourceGenerate, ResourceTypeNameZh(hero.resourceType));
                    }
                    if (proto->comboDelta > 0) {
                        ImGui::BulletText("连击机制: 生成 +%d★ 连击点 (当前 %d/%d ★)",
                                          proto->comboDelta, hero.comboPoints, hero.maxComboPoints);
                    } else if (proto->comboDelta < 0) {
                        ImGui::BulletText("终结机制: 至少消耗 1★ 施放；每消耗 1★ 额外 +25%% 伤害与 +0.35s 控时 (当前 %d/%d ★)",
                                          hero.comboPoints, hero.maxComboPoints);
                    }
                    if (!proto->summonProtoId.empty()) {
                        std::string sName = proto->summonProtoId;
                        if (const auto* up = sim.objectDB().getUnitById(ProtoId(proto->summonProtoId))) {
                            sName = sim.objectDB().stringTable().lookup(up->nameKey);
                        }
                        ImGui::BulletText("召唤生物: %s ×%d (存在 %.0f 秒)",
                                          sName.c_str(), proto->summonCount, proto->summonDurationSec);
                    }
                }
            }
            ImGui::EndChild();

            // 3E. Right Page Footer Action Bar (Upgrade + Cast)
            ImGui::SetCursorScreenPos({rp0.x + 14.0f, rp1.y - 46.0f});
            rdl->AddLine({rp0.x + 12.0f, rp1.y - 52.0f}, {rp1.x - 12.0f, rp1.y - 52.0f}, IM_COL32(178, 142, 68, 145), 1.2f);

            const float btnW = (rightW - 38.0f) * 0.56f;
            const float castBtnW = (rightW - 38.0f) - btnW - 8.0f;

            ImGui::BeginDisabled(!ab.canUpgrade);
            if (ab.canUpgrade) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.76f, 0.52f, 0.10f, 0.98f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.92f, 0.66f, 0.16f, 1.0f));
            }
            std::string upgLbl = (ab.level >= ab.maxLevel)
                ? "✦ 已达最高等级##sbUpg"
                : (ab.canUpgrade ? std::format("▲ 升级至 Lv.{} (消耗 1 技能点)##sbUpg", ab.level + 1)
                                 : "技能点不足 (升级解锁)##sbUpg");
            if (ImGui::Button(upgLbl.c_str(), ImVec2(btnW, 34.0f))) {
                SimCommand cmd;
                cmd.tick = sim.currentTick();
                cmd.kind = SimCommandKind::UpgradeAbility;
                cmd.units = {heroHandle};
                cmd.protoOrAbilityId = ab.abilityId;
                sim.submitCommand(std::move(cmd));
                audio.playSfx("sfx.levelup", 0.85f);
            }
            if (ab.canUpgrade) ImGui::PopStyleColor(2);
            ImGui::EndDisabled();

            ImGui::SameLine(0.0f, 8.0f);
            const bool finisherNeedsCp = (hero.resourceType == ResourceType::Energy &&
                                          ab.comboDelta < 0 && hero.comboPoints <= 0);
            bool canCastNow = !ab.isPassive && !finisherNeedsCp && ab.cooldownSec <= 0.05f &&
                              (hero.maxMana <= 0.0f || ab.manaCost <= hero.mana + 0.1f);
            ImGui::BeginDisabled(!canCastNow);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.36f, 0.52f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.30f, 0.48f, 0.70f, 1.0f));
            const AbilityTargetMode cmode = ClassifyAbilityTarget(ab);
            const char* castLbl = ab.isPassive ? "被动法术##sbCast"
                                : (finisherNeedsCp ? "需连击点##sbCast"
                                : (cmode == AbilityTargetMode::UnitTarget ? "选择目标##sbCast"
                                : (cmode == AbilityTargetMode::GroundArea ? "选择范围##sbCast"
                                : (cmode == AbilityTargetMode::GroundPoint ? "选择区域##sbCast" : "立即施放##sbCast"))));
            if (ImGui::Button(castLbl, ImVec2(castBtnW, 34.0f))) {
                if (cmode != AbilityTargetMode::SelfCast) {
                    pendingCastSlot = (pendingCastSlot == state.selectedSlotIdx) ? -1 : state.selectedSlotIdx;
                    audio.playSfx("sfx.click", 0.75f);
                } else {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::CastAbilitySlot;
                    cmd.units = {heroHandle};
                    cmd.slotIndex = state.selectedSlotIdx;
                    cmd.targetPos = hero.pos;
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.click", 0.75f);
                }
            }
            ImGui::PopStyleColor(2);
            ImGui::EndDisabled();
        }
    }
    ImGui::EndChild();

    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

} // namespace wce
