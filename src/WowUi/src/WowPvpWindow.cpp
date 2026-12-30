#include "WowUi/WowPvpWindow.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <string>

namespace wce {
namespace {

struct ArenaMapCardMeta {
    PvpArenaMap map;
    const char* titleZh;
    const char* subtitleZh;
    const char* descZh;
    ImU32 accentU32;
    ImU32 topBg;
    ImU32 botBg;
};

constexpr ArenaMapCardMeta kArenaMapCards[3] = {
    {PvpArenaMap::FourPillars,
     "试炼竞技场 · 四柱对称",
     "经典 4 柱视线掩体",
     "4 根对称阻挡 LoS 与弹道的石柱，适合绕柱卡视角、规避爆发与转火博弈。",
     IM_COL32(236, 178, 72, 255), IM_COL32(52, 38, 18, 238), IM_COL32(20, 15, 10, 246)},
    {PvpArenaMap::TwinBridges,
     "双桥高台竞技场",
     "立体高地 + 双坡道",
     "中央 1.6m 高台配双对称坡道与侧翼通道，强化远程制高点与击退位移战术。",
     IM_COL32(94, 196, 252, 255), IM_COL32(18, 38, 56, 238), IM_COL32(10, 18, 28, 246)},
    {PvpArenaMap::CentralAltar,
     "裂隙祭坛遗迹",
     "中央大型祭坛 + 四角断壁",
     "中场大型遮挡祭坛与四座断壁形成紧凑回廊，节奏极快、近战压制力强。",
     IM_COL32(198, 114, 255, 255), IM_COL32(42, 20, 58, 238), IM_COL32(18, 10, 26, 246)},
};

const char* PvpModeLabelZh(PvpMode mode) noexcept {
    switch (mode) {
        case PvpMode::Arena1v1: return "1v1 单挑赛";
        case PvpMode::Arena2v2: return "2v2 双人赛";
        case PvpMode::Arena3v3: return "3v3 战队赛";
        case PvpMode::Duel1v1:  return "野外 1v1 决斗";
        default:                return "PvP";
    }
}

const char* HeroClassLabelZh(std::string_view clsKey) noexcept {
    if (clsKey == "warrior") return "战士";
    if (clsKey == "paladin") return "圣骑士";
    if (clsKey == "rogue")   return "盗贼";
    if (clsKey == "hunter")  return "猎人";
    if (clsKey == "mage")    return "法师";
    if (clsKey == "warlock") return "术士";
    if (clsKey == "priest")  return "牧师";
    if (clsKey == "druid")   return "德鲁伊";
    if (clsKey == "shaman")  return "萨满";
    return "英雄";
}

void DrawPvpBevelBox(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 topCol, ImU32 botCol, ImU32 borderCol, float rounding = 6.0f) {
    dl->AddRectFilledMultiColor(p0, p1, topCol, topCol, botCol, botCol);
    dl->AddRect(p0, p1, borderCol, rounding, 0, 1.8f);
    dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f}, IM_COL32(255, 224, 148, 36), rounding, 0, 1.0f);
}

void DrawPvpBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float ratio, ImU32 fillTop, ImU32 fillBot, const char* text) {
    const float r = std::clamp(ratio, 0.0f, 1.0f);
    dl->AddRectFilled(p0, p1, IM_COL32(16, 13, 12, 232), 3.0f);
    if (r > 0.001f) {
        ImVec2 fp1{p0.x + (p1.x - p0.x) * r, p1.y};
        dl->AddRectFilledMultiColor(p0, fp1, fillTop, fillTop, fillBot, fillBot);
    }
    dl->AddRect(p0, p1, IM_COL32(166, 132, 68, 210), 3.0f, 0, 1.0f);
    if (text && text[0] != '\0') {
        const ImVec2 ts = ImGui::CalcTextSize(text);
        const ImVec2 tp{p0.x + ((p1.x - p0.x) - ts.x) * 0.5f, p0.y + ((p1.y - p0.y) - ts.y) * 0.5f - 0.5f};
        dl->AddText({tp.x + 1.0f, tp.y + 1.0f}, IM_COL32(0, 0, 0, 230), text);
        dl->AddText(tp, IM_COL32(252, 248, 236, 255), text);
    }
}

void SubmitStartArena(SimWorld& sim, int32_t localPlayerId, PvpMode mode, PvpArenaMap map, bool normalizeGear, uint64_t seed, uint64_t tickOffset = 0) {
    SimCommand cmd;
    cmd.tick = sim.currentTick() + tickOffset;
    cmd.player = localPlayerId;
    cmd.kind = SimCommandKind::StartPvpMatch;
    cmd.slotIndex = (static_cast<int32_t>(mode) << 8) | static_cast<int32_t>(map);
    cmd.level = normalizeGear ? 1 : 0;
    cmd.protoOrAbilityId = std::to_string(seed);
    sim.submitCommand(std::move(cmd));
}

void SubmitLeaveArena(SimWorld& sim, int32_t localPlayerId) {
    SimCommand cmd;
    cmd.tick = sim.currentTick();
    cmd.player = localPlayerId;
    cmd.kind = SimCommandKind::LeavePvpMatch;
    sim.submitCommand(std::move(cmd));
}

void SubmitReadyArena(SimWorld& sim, int32_t localPlayerId) {
    SimCommand cmd;
    cmd.tick = sim.currentTick();
    cmd.player = localPlayerId;
    cmd.kind = SimCommandKind::ReadyPvpMatch;
    sim.submitCommand(std::move(cmd));
}

void SubmitCastTrinket(SimWorld& sim, int32_t localPlayerId, EntityHandle hero) {
    SimCommand cmd;
    cmd.tick = sim.currentTick();
    cmd.player = localPlayerId;
    cmd.kind = SimCommandKind::CastPvpTrinket;
    if (hero.valid()) cmd.units = {hero};
    sim.submitCommand(std::move(cmd));
}

void SubmitClaimPvpReward(SimWorld& sim, int32_t localPlayerId, std::string_view itemId) {
    SimCommand cmd;
    cmd.tick = sim.currentTick();
    cmd.player = localPlayerId;
    cmd.kind = SimCommandKind::ClaimPvpReward;
    cmd.slotIndex = 0;
    cmd.protoOrAbilityId = std::string(itemId);
    sim.submitCommand(std::move(cmd));
}

void SubmitClaimPvpMilestone(SimWorld& sim, int32_t localPlayerId, std::string_view milestoneId) {
    SimCommand cmd;
    cmd.tick = sim.currentTick();
    cmd.player = localPlayerId;
    cmd.kind = SimCommandKind::ClaimPvpReward;
    cmd.slotIndex = 1;
    cmd.protoOrAbilityId = std::string(milestoneId);
    sim.submitCommand(std::move(cmd));
}

ImU32 PvpRarityU32(ItemRarity r, int alpha = 255) noexcept {
    const Color4 c = ItemRarityColor(r);
    return IM_COL32(static_cast<int>(c.r * 255.0f),
                    static_cast<int>(c.g * 255.0f),
                    static_cast<int>(c.b * 255.0f), alpha);
}

ImVec4 PvpRarityVec4(ItemRarity r) noexcept {
    const Color4 c = ItemRarityColor(r);
    return ImVec4(c.r, c.g, c.b, 1.0f);
}

std::string FormatPvpItemSummary(const BakedItemProto& ip) {
    std::vector<std::string> parts;
    if (ip.weaponMaxDmg > 0.5f && ip.weaponAttackSpeed > 0.05f) {
        parts.push_back(std::format("{:.0f}-{:.0f} ({:.1f} DPS)",
                                    ip.weaponMinDmg, ip.weaponMaxDmg, ip.weaponBaseDps()));
    }
    if (ip.bonusResilience > 0.001f) parts.push_back(std::format("韧性+{:.1f}%", ip.bonusResilience * 100.0f));
    if (ip.bonusAttackPower > 0.5f)  parts.push_back(std::format("攻强+{:.0f}", ip.bonusAttackPower));
    if (ip.bonusSpellDamage > 0.5f)  parts.push_back(std::format("法伤+{:.0f}", ip.bonusSpellDamage));
    if (ip.bonusArmor > 0.5f)        parts.push_back(std::format("护甲+{:.0f}", ip.bonusArmor));
    if (ip.bonusHp > 0.5f)           parts.push_back(std::format("生命+{:.0f}", ip.bonusHp));
    std::string out;
    for (std::size_t i = 0; i < parts.size() && i < 4; ++i) {
        if (i > 0) out += " · ";
        out += parts[i];
    }
    return out;
}

void DrawPvpRewardItemTooltip(const BakedItemProto& ip,
                              const PvpRewardEntry& entry,
                              const BakedObjectDB& db,
                              bool canAfford,
                              const std::string& blockReason) {
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(360.0f);
    const std::string name = db.stringTable().lookup(ip.nameKey);
    ImGui::TextColored(PvpRarityVec4(ip.rarity), "%s", name.c_str());
    ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.34f, 1.0f),
                       "物品等级 %d · 需要等级 %d · 拾取绑定",
                       ip.itemLevel, ip.effectiveReqHeroLevel());
    if (ip.equipSlot != EquipSlot::None) {
        std::string slotLine = EquipSlotNameZh(ip.equipSlot);
        if (ip.armorClass != ArmorClass::None) {
            slotLine += std::string(" · ") + ArmorClassNameZh(ip.armorClass);
        } else if (ip.weaponType != WeaponType::None) {
            slotLine += std::string(" · ") + WeaponTypeNameZh(ip.weaponType);
        } else if (ip.handedness == WeaponHandedness::OffHandShield) {
            slotLine += " · 盾牌";
        }
        ImGui::TextDisabled("%s", slotLine.c_str());
    }
    if (ip.weaponMaxDmg > 0.5f && ip.weaponAttackSpeed > 0.05f) {
        ImGui::Text("%.0f - %.0f 伤害（速度 %.2f · 每秒伤害 %.1f）",
                    ip.weaponMinDmg, ip.weaponMaxDmg, ip.weaponAttackSpeed, ip.weaponBaseDps());
    }
    if (ip.blockChance > 0.001f) {
        ImGui::Text("格挡几率 +%.1f%% · 格挡值 %.0f", ip.blockChance * 100.0f, ip.blockValue);
    }
    if (ip.bonusArmor > 0.5f) ImGui::Text("%.0f 点护甲", ip.bonusArmor);
    if (ip.bonusSta > 0.5f)   ImGui::Text("+%.0f 耐力", ip.bonusSta);
    if (ip.bonusStr > 0.5f)   ImGui::Text("+%.0f 力量", ip.bonusStr);
    if (ip.bonusAgi > 0.5f)   ImGui::Text("+%.0f 敏捷", ip.bonusAgi);
    if (ip.bonusInt > 0.5f)   ImGui::Text("+%.0f 智力", ip.bonusInt);
    if (ip.bonusSpi > 0.5f)   ImGui::Text("+%.0f 精神", ip.bonusSpi);

    const ImVec4 green(0.20f, 0.96f, 0.34f, 1.0f);
    if (ip.bonusResilience > 0.001f) {
        ImGui::TextColored(ImVec4(1.0f, 0.74f, 0.32f, 1.0f),
                           "装备: PvP 韧性提高 %.1f%%（降低玩家造成的伤害）。", ip.bonusResilience * 100.0f);
    }
    if (ip.bonusHp > 0.5f)            ImGui::TextColored(green, "装备: 最大生命值提高 %.0f 点。", ip.bonusHp);
    if (ip.bonusMana > 0.5f)          ImGui::TextColored(green, "装备: 最大法力值提高 %.0f 点。", ip.bonusMana);
    if (ip.bonusAttackPower > 0.5f)   ImGui::TextColored(green, "装备: 攻击强度提高 %.0f 点。", ip.bonusAttackPower);
    if (ip.bonusSpellDamage > 0.5f)   ImGui::TextColored(green, "装备: 法术伤害提高 %.0f 点。", ip.bonusSpellDamage);
    if (ip.bonusCrit > 0.001f)        ImGui::TextColored(green, "装备: 致命一击几率提高 %.1f%%。", ip.bonusCrit * 100.0f);
    if (ip.bonusCritDamage > 0.001f)  ImGui::TextColored(green, "装备: 暴击伤害倍率提高 +%.0f%%。", ip.bonusCritDamage * 100.0f);
    if (ip.bonusHit > 0.001f)         ImGui::TextColored(green, "装备: 物理命中率提高 %.1f%%。", ip.bonusHit * 100.0f);
    if (ip.bonusSpellHit > 0.001f)    ImGui::TextColored(green, "装备: 法术命中率提高 %.1f%%。", ip.bonusSpellHit * 100.0f);
    if (ip.bonusHaste > 0.001f)       ImGui::TextColored(green, "装备: 全能急速提高 %.0f%%。", ip.bonusHaste * 100.0f);
    if (ip.bonusMeleeHaste > 0.001f)  ImGui::TextColored(green, "装备: 近战急速提高 %.0f%%。", ip.bonusMeleeHaste * 100.0f);
    if (ip.bonusRangedHaste > 0.001f) ImGui::TextColored(green, "装备: 远程急速提高 %.0f%%。", ip.bonusRangedHaste * 100.0f);
    if (ip.bonusSpellHaste > 0.001f)  ImGui::TextColored(green, "装备: 法术急速提高 %.0f%%。", ip.bonusSpellHaste * 100.0f);
    if (ip.bonusMagicResist > 0.001f) ImGui::TextColored(green, "装备: 全魔法抗性提高 %.0f%%。", ip.bonusMagicResist * 100.0f);
    if (ip.bonusWeaponSkill > 0)      ImGui::TextColored(green, "装备: 武器技能提高 %d 点。", ip.bonusWeaponSkill);
    if (ip.weaponRangeBonus > 0.1f)   ImGui::TextColored(green, "装备: 攻击射程延长 %.1f 码。", ip.weaponRangeBonus);
    if (ip.runeSockets > 0)           ImGui::TextColored(ImVec4(0.56f, 0.84f, 1.0f, 1.0f), "符文插槽: %d 孔", ip.runeSockets);

    if (const auto* sp = db.getSetById(ProtoId(ip.setIdStr))) {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.38f, 1.0f), "套装：%s（武器计入套装件数）",
                           db.stringTable().lookup(sp->nameKey).c_str());
        ImGui::TextColored(ImVec4(0.76f, 0.90f, 0.78f, 1.0f),
                           "  (2) 生命+%.0f · 韧性+%.1f%% · 攻强/法伤与急速提升",
                           sp->pieces2Hp, sp->pieces2Resilience * 100.0f);
        ImGui::TextColored(ImVec4(0.76f, 0.90f, 0.78f, 1.0f),
                           "  (4) 全伤害+%.0f%% · 韧性+%.1f%% · 暴伤与魔抗提升",
                           sp->pieces4DmgPct * 100.0f, sp->pieces4Resilience * 100.0f);
        ImGui::TextColored(ImVec4(0.76f, 0.90f, 0.78f, 1.0f),
                           "  (6) 生命+%.0f · 韧性+%.1f%% · 主属性与爆发全面觉醒",
                           sp->pieces6Hp, sp->pieces6Resilience * 100.0f);
    }

    ImGui::Separator();
    ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.42f, 1.0f), "兑换消耗：%d 荣誉点数", entry.honorCost);
    if (entry.minRating > 0) {
        ImGui::TextColored(ImVec4(0.84f, 0.68f, 1.0f, 1.0f),
                           "解锁门槛：历史最高评分 ≥ %d（或累计 %d 场竞技场胜场）",
                           entry.minRating, entry.minWinsUnlock);
    }
    if (!canAfford && !blockReason.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.36f, 1.0f), "暂不可兑换：%s", blockReason.c_str());
    }
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

int32_t CountActiveShadowCrystals(const SimWorld& sim) {
    int32_t cnt = 0;
    for (const auto& inter : sim.interactables()) {
        if (inter.kind == InteractableKind::ShadowSightCrystal && !inter.destroyed && inter.active) ++cnt;
    }
    return cnt;
}

} // namespace

// ============================================================================
// [Shift+H] PvP Arena & Duel Hall Window
// ============================================================================

void DrawWowPvpWindow(bool* pOpen,
                      WowPvpWindowState& state,
                      int32_t localPlayerId,
                      EntityHandle localHero,
                      EntityHandle lockedTarget,
                      SimWorld& sim,
                      SceneRenderer& renderer,
                      AudioEngine& audio,
                      float animTimeSec) {
    if (!pOpen || !*pOpen) return;

    const bool hasCustomArena = sim.customPvpArenaConfig().enabled;
    const int maxArenaIdx = hasCustomArena ? 3 : 2;
    state.modeIdx = std::clamp(state.modeIdx, 0, 2);
    state.arenaMapIdx = std::clamp(state.arenaMapIdx, 0, maxArenaIdx);

    ImGui::SetNextWindowSize(ImVec2(820.0f, 560.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(720.0f, 480.0f), ImVec2(1120.0f, 820.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.064f, 0.054f, 0.050f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.78f, 0.56f, 0.26f, 0.94f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.8f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));

    if (!ImGui::Begin("艾泽拉斯竞技场 — PvP 对战与决斗大厅 [Shift+H]", pOpen, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    ImDrawList* wdl = ImGui::GetWindowDrawList();
    const auto& match = sim.pvpMatchState();
    const auto& duel = sim.pvpDuelState();
    const auto& prof = sim.pvpProfile(localPlayerId);
    const auto& pendingRew = sim.pendingPvpRewardItems(localPlayerId);

    // 1. Top Ornate Banner
    {
        const ImVec2 h0 = ImGui::GetCursorScreenPos();
        const float hw = ImGui::GetContentRegionAvail().x;
        const float hh = 56.0f;
        const ImVec2 h1{h0.x + hw, h0.y + hh};
        DrawPvpBevelBox(wdl, h0, h1, IM_COL32(62, 26, 20, 240), IM_COL32(22, 12, 12, 246), IM_COL32(204, 154, 68, 235));
        wdl->AddText({h0.x + 14.0f, h0.y + 10.0f}, IM_COL32(255, 224, 130, 255),
                     "⚔ 艾泽拉斯竞技场与决斗大厅 · 确定性 30Hz 锁步 PvP");
        std::string subStatus = "当前状态：主世界自由探索（单人自动 AI 补位，联机按阵营分队）";
        if (match.active) {
            subStatus = std::format("当前对局：{} · {} · {}",
                                    match.displayName, PvpModeLabelZh(match.mode),
                                    match.gearNormalized ? "公平属性模板" : "自由装备");
        } else if (duel.active) {
            subStatus = "当前状态：1v1 野外决斗进行中";
        } else if (sim.dungeonState().active) {
            subStatus = "当前状态：副本进行中（请先退出副本再进入竞技场）";
        }
        wdl->AddText({h0.x + 14.0f, h0.y + 32.0f}, IM_COL32(204, 194, 174, 240), subStatus.c_str());

        // Right-aligned live PvP Honor / Arena Rating / Wins badge
        std::string statLine1 = std::format("荣誉: {}   评分: {} (最高 {})",
                                            prof.honorPoints, prof.arenaRating, prof.peakArenaRating);
        std::string statLine2 = pendingRew.empty()
            ? std::format("竞技场胜场: {}/{}   决斗胜场: {}", prof.arenaWins, prof.arenaMatches, prof.duelWins)
            : std::format("竞技场胜场: {}/{}   待发奖励: {} 件", prof.arenaWins, prof.arenaMatches, pendingRew.size());
        const ImVec2 s1 = ImGui::CalcTextSize(statLine1.c_str());
        const ImVec2 s2 = ImGui::CalcTextSize(statLine2.c_str());
        wdl->AddText({h1.x - s1.x - 14.0f, h0.y + 10.0f}, IM_COL32(255, 212, 92, 255), statLine1.c_str());
        wdl->AddText({h1.x - s2.x - 14.0f, h0.y + 32.0f}, IM_COL32(158, 224, 172, 240), statLine2.c_str());
        ImGui::Dummy(ImVec2(hw, hh + 6.0f));
    }

    // 2. Tabs
    if (ImGui::BeginTabBar("##WowPvpTabs")) {
        // ---- Tab 0: Arena & Duel ----
        if (ImGui::BeginTabItem("⚔ 竞技场与决斗")) {
            state.activeTab = 0;

            // Mode selector row
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.48f, 1.0f), "对战模式（人数不足自动以多职业战术 AI 补位）：");
            static constexpr const char* kModeLabels[3] = {"1v1 单挑竞技场", "2v2 双人竞技场", "3v3 战队竞技场"};
            static constexpr PvpMode kModes[3] = {PvpMode::Arena1v1, PvpMode::Arena2v2, PvpMode::Arena3v3};
            const float availW = ImGui::GetContentRegionAvail().x;
            const float modeBtnW = (availW - 16.0f) / 3.0f;
            for (int mi = 0; mi < 3; ++mi) {
                if (mi > 0) ImGui::SameLine(0.0f, 8.0f);
                const bool sel = (state.modeIdx == mi);
                ImGui::PushStyleColor(ImGuiCol_Button, sel ? ImVec4(0.68f, 0.36f, 0.10f, 0.98f) : ImVec4(0.16f, 0.14f, 0.13f, 0.95f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, sel ? ImVec4(0.84f, 0.48f, 0.16f, 1.0f) : ImVec4(0.28f, 0.22f, 0.18f, 0.98f));
                if (ImGui::Button(kModeLabels[mi], ImVec2(modeBtnW, 30.0f))) {
                    state.modeIdx = mi;
                    audio.playSfx("sfx.click", 0.55f);
                }
                ImGui::PopStyleColor(2);
            }

            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.48f, 1.0f),
                               hasCustomArena ? "竞技场地图（内置 3 套对称地图 + 当前自定义竞技场）："
                                              : "对称竞技场地图（56×44 · 双准备室锁门）：");
            const int cardCount = hasCustomArena ? 4 : 3;
            const float cardW = (availW - 8.0f * static_cast<float>(cardCount - 1)) / static_cast<float>(cardCount);
            const float cardH = 112.0f;
            const std::string customTitle = sim.customPvpArenaConfig().displayName.empty()
                                                ? "自定义竞技场"
                                                : sim.customPvpArenaConfig().displayName;
            for (int ci = 0; ci < cardCount; ++ci) {
                if (ci > 0) ImGui::SameLine(0.0f, 8.0f);
                const bool isCustom = (ci == 3);
                const ArenaMapCardMeta customMeta{
                    PvpArenaMap::Custom,
                    customTitle.c_str(),
                    "地图作者自定义布局",
                    "使用当前地图地形、掩体、准备室大门与蓝红队出生点开战。",
                    IM_COL32(102, 242, 174, 255), IM_COL32(18, 48, 36, 238), IM_COL32(10, 22, 18, 246)
                };
                const auto& meta = isCustom ? customMeta : kArenaMapCards[ci];
                const bool selected = (state.arenaMapIdx == ci);
                const ImVec2 p0 = ImGui::GetCursorScreenPos();
                const ImVec2 p1{p0.x + cardW, p0.y + cardH};
                ImGui::PushID(ci);
                if (ImGui::InvisibleButton("##arenaCard", ImVec2(cardW, cardH))) {
                    state.arenaMapIdx = ci;
                    audio.playSfx("sfx.click", 0.55f);
                }
                const bool hovered = ImGui::IsItemHovered();
                ImU32 borderCol = selected ? meta.accentU32 : (hovered ? IM_COL32(215, 180, 108, 220) : IM_COL32(96, 80, 56, 190));
                DrawPvpBevelBox(wdl, p0, p1, meta.topBg, meta.botBg, borderCol, 6.0f);
                if (selected) {
                    const float glow = 0.65f + 0.35f * std::sin(animTimeSec * 4.5f);
                    wdl->AddRect({p0.x - 1.5f, p0.y - 1.5f}, {p1.x + 1.5f, p1.y + 1.5f},
                                 IM_COL32(255, 212, 96, static_cast<int>(180.0f * glow)), 7.0f, 0, 2.0f);
                }
                wdl->AddText({p0.x + 10.0f, p0.y + 10.0f}, meta.accentU32, meta.titleZh);
                wdl->AddText({p0.x + 10.0f, p0.y + 30.0f}, IM_COL32(236, 224, 196, 235), meta.subtitleZh);
                // Wrapped description inside card
                ImGui::SetCursorScreenPos({p0.x + 10.0f, p0.y + 50.0f});
                ImGui::PushTextWrapPos(p1.x - 10.0f);
                ImGui::TextColored(ImVec4(0.76f, 0.74f, 0.70f, 1.0f), "%s", meta.descZh);
                ImGui::PopTextWrapPos();
                ImGui::SetCursorScreenPos({p0.x, p0.y});
                ImGui::Dummy(ImVec2(cardW, cardH));
                ImGui::PopID();
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            // Gear normalization & seed controls
            ImGui::Checkbox("启用公平属性模板（推荐：统一 Lv.60 + 86 装等职业 6 件套 + 25% 韧性，离场无损还原原装）",
                            &state.normalizeGear);
            ImGui::TextDisabled("  • 准备室 30s 可点击「提前就绪」缩短至 3s 开门 · 90s 刷新暗影之眼反隐 · 180s 起每 10s 叠加 2%% 抑制");
            ImGui::SetNextItemWidth(160.0f);
            ImGui::InputInt("战场种子", &state.seed);
            ImGui::SameLine();
            if (ImGui::Button("随机种子")) {
                state.seed = static_cast<int>((sim.currentTick() * 2654435761ULL + 13579ULL) & 0x7FFFFFFFu);
                audio.playSfx("sfx.click", 0.5f);
            }

            ImGui::Spacing();
            const bool canEnter = !match.active && !duel.active && !sim.dungeonState().active;
            if (!match.active) {
                ImGui::BeginDisabled(!canEnter);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.34f, 0.10f, 0.98f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.46f, 0.16f, 1.0f));
                if (ImGui::Button("⚔ 进入竞技场开战", ImVec2(240.0f, 36.0f))) {
                    const PvpArenaMap pickedMap = (state.arenaMapIdx == 3 && hasCustomArena)
                                                      ? PvpArenaMap::Custom
                                                      : kArenaMapCards[std::clamp(state.arenaMapIdx, 0, 2)].map;
                    SubmitStartArena(sim, localPlayerId, kModes[state.modeIdx],
                                     pickedMap,
                                     state.normalizeGear,
                                     static_cast<uint64_t>(std::max(1, state.seed)));
                    audio.playSfx("sfx.click", 0.7f);
                    *pOpen = false;
                }
                ImGui::PopStyleColor(2);
                ImGui::EndDisabled();
                if (!canEnter) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(1.0f, 0.52f, 0.38f, 1.0f),
                                       sim.dungeonState().active ? "请先离开当前副本" : "当前已有决斗正在进行");
                }
            } else {
                if (match.phase == PvpMatchPhase::Preparing) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.58f, 0.24f, 0.98f));
                    if (ImGui::Button("✔ 准备室提前就绪", ImVec2(180.0f, 36.0f))) {
                        SubmitReadyArena(sim, localPlayerId);
                        audio.playSfx("sfx.click", 0.65f);
                    }
                    ImGui::PopStyleColor();
                    ImGui::SameLine();
                }
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.58f, 0.18f, 0.16f, 0.96f));
                if (ImGui::Button("离开竞技场（返回大世界）", ImVec2(220.0f, 36.0f))) {
                    SubmitLeaveArena(sim, localPlayerId);
                    audio.playSfx("sfx.click", 0.65f);
                }
                ImGui::PopStyleColor();
            }

            // Open-world 1v1 Duel quick bar
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.48f, 1.0f), "大世界 1v1 决斗与解控快捷操作（聊天指令：-duel / -accept / -decline / -forfeit / -trinket）：");
            const bool canDuel = !match.active && !sim.dungeonState().active && !duel.active && localHero.valid();
            ImGui::BeginDisabled(!canDuel);
            if (ImGui::Button("发起决斗 (-duel)", ImVec2(138.0f, 28.0f))) {
                bool directSent = false;
                if (lockedTarget.valid() && lockedTarget != localHero) {
                    if (auto tiv = sim.inspectUnit(lockedTarget);
                        tiv && tiv->isHero && tiv->owner != localPlayerId && sim.isParticipantOwner(tiv->owner)) {
                        SimCommand cmd;
                        cmd.tick = sim.currentTick();
                        cmd.player = localPlayerId;
                        cmd.kind = SimCommandKind::RequestDuel;
                        cmd.units = {localHero, lockedTarget};
                        sim.submitCommand(std::move(cmd));
                        directSent = true;
                    }
                }
                if (!directSent) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::PlayerChat;
                    cmd.protoOrAbilityId = "-duel";
                    sim.submitCommand(std::move(cmd));
                }
                audio.playSfx("sfx.click", 0.6f);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            const bool pendingForMe = duel.active && duel.phase == PvpMatchPhase::DuelPending && duel.targetOwner == localPlayerId;
            ImGui::BeginDisabled(!pendingForMe);
            if (ImGui::Button("接受决斗", ImVec2(96.0f, 28.0f))) {
                SimCommand cmd;
                cmd.tick = sim.currentTick();
                cmd.player = localPlayerId;
                cmd.kind = SimCommandKind::RespondDuel;
                cmd.slotIndex = 1;
                sim.submitCommand(std::move(cmd));
                audio.playSfx("sfx.click", 0.6f);
            }
            ImGui::SameLine();
            if (ImGui::Button("拒绝决斗", ImVec2(96.0f, 28.0f))) {
                SimCommand cmd;
                cmd.tick = sim.currentTick();
                cmd.player = localPlayerId;
                cmd.kind = SimCommandKind::RespondDuel;
                cmd.slotIndex = 0;
                sim.submitCommand(std::move(cmd));
                audio.playSfx("sfx.click", 0.6f);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            const bool inDuelForMe = duel.active && (duel.challengerOwner == localPlayerId || duel.targetOwner == localPlayerId);
            ImGui::BeginDisabled(!inDuelForMe);
            if (ImGui::Button("决斗认输", ImVec2(96.0f, 28.0f))) {
                SimCommand cmd;
                cmd.tick = sim.currentTick();
                cmd.player = localPlayerId;
                cmd.kind = SimCommandKind::ForfeitDuel;
                sim.submitCommand(std::move(cmd));
                audio.playSfx("sfx.click", 0.6f);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            const float trkCd = localHero.valid() ? sim.getPvpTrinketCooldownSec(localHero) : 0.0f;
            std::string trkLbl = (trkCd > 0.05f) ? std::format("徽章 ({:.0f}s)", trkCd) : std::string("角斗士徽章");
            ImGui::BeginDisabled(!localHero.valid() || trkCd > 0.05f);
            if (ImGui::Button(trkLbl.c_str(), ImVec2(120.0f, 28.0f))) {
                SubmitCastTrinket(sim, localPlayerId, localHero);
                audio.playSfx("sfx.click", 0.65f);
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("无视昏迷/变形/定身/沉默/缴械立即解控，并获得 0.5s 短暂免控（冷却 120s，不触发 GCD）");
            }

            ImGui::EndTabItem();
        }

        // ---- Tab 1: T4 & T5 PvP Set & Weapon Rewards ----
        if (ImGui::BeginTabItem("🏆 PvP 套装奖励 (T4 / T5)")) {
            state.activeTab = 1;
            const auto& db = sim.objectDB();
            HeroClass localClass = HeroClass::Warrior;
            if (localHero.valid()) {
                if (auto iv = sim.inspectUnit(localHero)) localClass = iv->heroClass;
            }
            const ArmorClass localArmor = HeroClassMaxArmor(localClass);

            // Section A: Season Milestone Free Rewards (T4/T5 Weapons & Core Armor)
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.44f, 1.0f),
                               "赛季里程碑直发奖励（自动匹配当前职业「%s · %s」专属 PvP 武器与防具）：",
                               HeroClassNameZh(localClass), ArmorClassNameZh(localArmor));
            const auto& milestones = sim.activePvpMilestones();
            const float availW = ImGui::GetContentRegionAvail().x;
            if (!milestones.empty()) {
            const float mCardW = (availW - 8.0f * static_cast<float>(milestones.size() - 1)) / static_cast<float>(milestones.size());
            const float mCardH = 92.0f;
            for (std::size_t mi = 0; mi < milestones.size(); ++mi) {
                if (mi > 0) ImGui::SameLine(0.0f, 8.0f);
                const auto& ms = milestones[mi];
                const bool unlocked = sim.isPvpMilestoneUnlocked(localPlayerId, ms.id);
                const bool claimed = sim.isPvpMilestoneClaimed(localPlayerId, ms.id);
                const ImVec2 c0 = ImGui::GetCursorScreenPos();
                const ImVec2 c1{c0.x + mCardW, c0.y + mCardH};
                const ImU32 topC = (ms.tier == 5) ? IM_COL32(46, 22, 64, 238) : IM_COL32(58, 28, 20, 238);
                const ImU32 botC = IM_COL32(18, 13, 15, 246);
                const ImU32 brdC = claimed ? IM_COL32(96, 132, 102, 190)
                                 : (unlocked ? IM_COL32(102, 246, 132, 255) : IM_COL32(142, 114, 72, 185));
                DrawPvpBevelBox(wdl, c0, c1, topC, botC, brdC, 5.0f);

                ImGui::PushID(static_cast<int>(800 + mi));
                ImGui::BeginGroup();
                ImGui::SetCursorScreenPos({c0.x + 8.0f, c0.y + 6.0f});
                ImGui::TextColored(ms.tier == 5 ? ImVec4(0.86f, 0.56f, 1.0f, 1.0f) : ImVec4(1.0f, 0.72f, 0.30f, 1.0f),
                                   "%s %s", ms.tier == 5 ? "[T5]" : "[T4]",
                                   !ms.customItemIds.empty() ? "专属奖励" : (ms.grantsWeapon ? "PvP 武器" : "2件核心防具"));
                ImGui::SetCursorScreenPos({c0.x + 8.0f, c0.y + 24.0f});
                std::string condTxt = (ms.reqRating > 0)
                    ? std::format("胜场 {}/{} 或分≥{}", prof.arenaWins, ms.reqWins, ms.reqRating)
                    : std::format("竞技场胜场 {}/{}", prof.arenaWins, ms.reqWins);
                ImGui::TextDisabled("%s", condTxt.c_str());
                ImGui::SetCursorScreenPos({c0.x + 8.0f, c0.y + 56.0f});
                ImGui::BeginDisabled(claimed || !unlocked);
                ImGui::PushStyleColor(ImGuiCol_Button,
                                      claimed ? ImVec4(0.18f, 0.28f, 0.20f, 0.9f)
                                              : (unlocked ? ImVec4(0.18f, 0.58f, 0.26f, 0.98f)
                                                          : ImVec4(0.22f, 0.20f, 0.20f, 0.9f)));
                if (ImGui::Button(claimed ? "✔ 已领取" : (unlocked ? "🎁 立即领取" : "未达成"),
                                  ImVec2(mCardW - 16.0f, 26.0f))) {
                    SubmitClaimPvpMilestone(sim, localPlayerId, ms.id);
                    audio.playSfx("sfx.click", 0.7f);
                }
                ImGui::PopStyleColor();
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::BeginTooltip();
                    ImGui::PushTextWrapPos(320.0f);
                    ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.48f, 1.0f), "%s", ms.titleZh.c_str());
                    ImGui::TextWrapped("%s", ms.descZh.c_str());
                    const auto previewIds = sim.resolveMilestoneItemsForHero(ms.id, localClass);
                    if (!previewIds.empty()) {
                        ImGui::Separator();
                        ImGui::TextColored(ImVec4(0.54f, 0.92f, 0.64f, 1.0f), "本职业发放清单：");
                        for (const auto& pid : previewIds) {
                            const auto* pip = db.getItemById(ProtoId(pid));
                            ImGui::BulletText("%s", pip ? db.stringTable().lookup(pip->nameKey).c_str() : pid.c_str());
                        }
                    }
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
                ImGui::EndGroup();
                ImGui::SetCursorScreenPos({c0.x, c0.y});
                ImGui::Dummy(ImVec2(mCardW, mCardH));
                ImGui::PopID();
            }
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            // Section B: Honor Quartermaster Catalog (T4 Gladiator & T5 Merciless Gladiator)
            state.rewardTierIdx = std::clamp(state.rewardTierIdx, 0, 1);
            state.rewardKindFilter = std::clamp(state.rewardKindFilter, 0, 2);
            state.rewardArmorFilter = std::clamp(state.rewardArmorFilter, 0, 5);

            // Tier selector buttons
            {
                const bool t4Sel = (state.rewardTierIdx == 0);
                ImGui::PushStyleColor(ImGuiCol_Button, t4Sel ? ImVec4(0.76f, 0.36f, 0.12f, 0.98f) : ImVec4(0.18f, 0.15f, 0.14f, 0.95f));
                if (ImGui::Button("🔥 T4 角斗士套装（装等 94 · 传奇 · 无评分门槛）", ImVec2((availW - 8.0f) * 0.5f, 28.0f))) {
                    state.rewardTierIdx = 0;
                    audio.playSfx("sfx.click", 0.55f);
                }
                ImGui::PopStyleColor();
                ImGui::SameLine(0.0f, 8.0f);
                const bool t5Sel = (state.rewardTierIdx == 1);
                ImGui::PushStyleColor(ImGuiCol_Button, t5Sel ? ImVec4(0.52f, 0.22f, 0.78f, 0.98f) : ImVec4(0.18f, 0.15f, 0.14f, 0.95f));
                if (ImGui::Button("⚡ T5 残酷角斗士套装（装等 99 · 神话 · 1600/1700分或胜场解锁）", ImVec2((availW - 8.0f) * 0.5f, 28.0f))) {
                    state.rewardTierIdx = 1;
                    audio.playSfx("sfx.click", 0.55f);
                }
                ImGui::PopStyleColor();
            }

            // Kind & armor filters
            static constexpr const char* kKindLabels[3] = {"全部部位", "⚔ PvP 武器/副手", "🛡 PvP 防具 6 件套"};
            for (int ki = 0; ki < 3; ++ki) {
                if (ki > 0) ImGui::SameLine(0.0f, 6.0f);
                const bool sel = (state.rewardKindFilter == ki);
                ImGui::PushStyleColor(ImGuiCol_Button, sel ? ImVec4(0.54f, 0.36f, 0.14f, 0.96f) : ImVec4(0.16f, 0.15f, 0.15f, 0.92f));
                if (ImGui::SmallButton(kKindLabels[ki])) {
                    state.rewardKindFilter = ki;
                    audio.playSfx("sfx.click", 0.5f);
                }
                ImGui::PopStyleColor();
            }
            ImGui::SameLine(0.0f, 16.0f);
            static constexpr const char* kArmorLabels[6] = {"本职业甲系", "全甲系", "板甲", "锁甲", "皮甲", "布甲"};
            for (int ai = 0; ai < 6; ++ai) {
                if (ai > 0) ImGui::SameLine(0.0f, 4.0f);
                const bool sel = (state.rewardArmorFilter == ai);
                ImGui::PushStyleColor(ImGuiCol_Button, sel ? ImVec4(0.32f, 0.44f, 0.64f, 0.96f) : ImVec4(0.16f, 0.15f, 0.15f, 0.92f));
                if (ImGui::SmallButton(kArmorLabels[ai])) {
                    state.rewardArmorFilter = ai;
                    audio.playSfx("sfx.click", 0.5f);
                }
                ImGui::PopStyleColor();
            }

            ImGui::Spacing();
            const int32_t targetTier = (state.rewardTierIdx == 0) ? 4 : 5;
            if (ImGui::BeginChild("##PvpRewardsScroll", ImVec2(0.0f, 0.0f), true)) {
                const auto& catalog = sim.activePvpRewardCatalog();
                int rowIdx = 0;
                for (const auto& entry : catalog) {
                    if (entry.tier != targetTier) continue;
                    if (state.rewardKindFilter == 1 && !entry.isWeapon) continue;
                    if (state.rewardKindFilter == 2 && entry.isWeapon) continue;
                    if (state.rewardArmorFilter == 0 && entry.armorClass != localArmor) continue;
                    if (state.rewardArmorFilter == 2 && entry.armorClass != ArmorClass::Plate) continue;
                    if (state.rewardArmorFilter == 3 && entry.armorClass != ArmorClass::Mail) continue;
                    if (state.rewardArmorFilter == 4 && entry.armorClass != ArmorClass::Leather) continue;
                    if (state.rewardArmorFilter == 5 && entry.armorClass != ArmorClass::Cloth) continue;

                    const auto* ip = db.getItemById(ProtoId(entry.itemId));
                    if (!ip) continue;

                    std::string blockReason;
                    const bool canBuy = sim.canClaimPvpReward(localPlayerId, entry.itemId, &blockReason);
                    const std::string itemName = db.stringTable().lookup(ip->nameKey);
                    const std::string statSummary = FormatPvpItemSummary(*ip);

                    const float rowH = 54.0f;
                    const float rowW = ImGui::GetContentRegionAvail().x;
                    const ImVec2 r0 = ImGui::GetCursorScreenPos();
                    const ImVec2 r1{r0.x + rowW, r0.y + rowH};
                    ImDrawList* rdl = ImGui::GetWindowDrawList();

                    ImGui::PushID(1200 + rowIdx++);
                    const ImU32 bgTop = (entry.isWeapon) ? IM_COL32(46, 26, 24, 230) : IM_COL32(28, 24, 28, 230);
                    const ImU32 bgBot = IM_COL32(15, 13, 15, 240);
                    const ImU32 bCol = canBuy ? PvpRarityU32(ip->rarity, 220) : IM_COL32(84, 76, 70, 175);
                    DrawPvpBevelBox(rdl, r0, r1, bgTop, bgBot, bCol, 4.5f);

                    // 42x42 HD Icon
                    const float icSz = 42.0f;
                    const ImVec2 ic0{r0.x + 6.0f, r0.y + (rowH - icSz) * 0.5f};
                    const ImVec2 ic1{ic0.x + icSz, ic0.y + icSz};
                    rdl->AddRectFilled(ic0, ic1, IM_COL32(10, 10, 12, 245), 3.5f);
                    if (auto tex = renderer.getHdItemIconTexture(entry.itemId)) {
                        rdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                                             {ic0.x + 1.5f, ic0.y + 1.5f}, {ic1.x - 1.5f, ic1.y - 1.5f},
                                             {0, 0}, {1, 1}, IM_COL32_WHITE, 3.0f);
                    }
                    rdl->AddRect(ic0, ic1, PvpRarityU32(ip->rarity, 240), 3.5f, 0, 1.5f);

                    // Hover area for full item tooltip
                    ImGui::SetCursorScreenPos(r0);
                    ImGui::InvisibleButton("##pvpItemHover", ImVec2(std::max(100.0f, rowW - 148.0f), rowH));
                    if (ImGui::IsItemHovered()) {
                        DrawPvpRewardItemTooltip(*ip, entry, db, canBuy, blockReason);
                    }

                    // Item title + tag + summary
                    const float tx = ic1.x + 10.0f;
                    std::string tag = entry.isWeapon ? "[武器]" : std::format("[{}]", ArmorClassNameZh(entry.armorClass));
                    rdl->AddText({tx, r0.y + 8.0f}, PvpRarityU32(ip->rarity, 255),
                                 std::format("{} {}  (ilvl {})", tag, itemName, ip->itemLevel).c_str());
                    rdl->AddText({tx, r0.y + 29.0f}, IM_COL32(214, 206, 186, 235), statSummary.c_str());

                    // Right-side Exchange button + Honor cost
                    const float btnW = 132.0f;
                    ImGui::SetCursorScreenPos({r1.x - btnW - 8.0f, r0.y + 11.0f});
                    ImGui::BeginDisabled(!canBuy);
                    ImGui::PushStyleColor(ImGuiCol_Button, canBuy ? ImVec4(0.68f, 0.40f, 0.12f, 0.98f) : ImVec4(0.22f, 0.20f, 0.20f, 0.90f));
                    std::string buyLbl = std::format("兑换 · {} 荣誉", entry.honorCost);
                    if (ImGui::Button(buyLbl.c_str(), ImVec2(btnW, 32.0f))) {
                        SubmitClaimPvpReward(sim, localPlayerId, entry.itemId);
                        audio.playSfx("sfx.click", 0.7f);
                    }
                    ImGui::PopStyleColor();
                    ImGui::EndDisabled();
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                        DrawPvpRewardItemTooltip(*ip, entry, db, canBuy, blockReason);
                    }

                    ImGui::SetCursorScreenPos({r0.x, r1.y + 4.0f});
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }

        // ---- Tab 2: PvP Balance Tuning ----
        if (ImGui::BeginTabItem("⚙ PvP 平衡调参")) {
            state.activeTab = 2;
            auto& cfg = sim.pvpBalanceConfig();

            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.48f, 1.0f), "核心伤害、治疗与韧性规则（实时生效）：");
            ImGui::SliderFloat("PvP 伤害倍率", &cfg.pvpDamageMult, 0.20f, 1.20f, "%.2fx");
            ImGui::SliderFloat("PvP 治疗/护盾倍率", &cfg.pvpHealMult, 0.30f, 1.20f, "%.2fx");
            ImGui::SliderFloat("PvP 暴击额外系数", &cfg.pvpCritDamageMult, 0.50f, 1.20f, "%.2fx");
            ImGui::SliderFloat("韧性减伤上限", &cfg.maxResilienceMitigation, 0.10f, 0.70f, "%.0f%%", ImGuiSliderFlags_None);
            ImGui::SliderFloat("公平模板基础韧性", &cfg.normalizedArenaResilience, 0.0f, 0.45f, "%.2f");

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.48f, 1.0f), "控制上限、潜行与竞技场节奏：");
            ImGui::SliderFloat("单次硬控基础上限 (秒)", &cfg.maxHardCcSec, 2.0f, 10.0f, "%.1fs");
            ImGui::SliderFloat("变羊/软控伤害破控阈值 (MaxHP)", &cfg.breakOnDamageHpPct, 0.01f, 0.25f, "%.2f");
            ImGui::SliderFloat("暗影之眼首次刷新 (秒)", &cfg.shadowSightSpawnSec, 10.0f, 240.0f, "%.0fs");
            ImGui::SliderFloat("暗影之眼刷新间隔 (秒)", &cfg.shadowSightIntervalSec, 15.0f, 180.0f, "%.0fs");
            ImGui::SliderFloat("暗影之眼反隐半径 (米)", &cfg.shadowSightDetectRadius, 8.0f, 32.0f, "%.1fm");
            ImGui::SliderFloat("抑制起始时间 (秒)", &cfg.dampeningStartSec, 30.0f, 360.0f, "%.0fs");
            ImGui::SliderFloat("抑制递增间隔 (秒)", &cfg.dampeningStepSec, 3.0f, 30.0f, "%.0fs");
            ImGui::SliderFloat("每次抑制增幅", &cfg.dampeningStepPct, 0.01f, 0.15f, "%.2f");
            float prepSec = static_cast<float>(cfg.arenaPrepTicks) * kFixedDt;
            if (ImGui::SliderFloat("准备室倒计时 (秒)", &prepSec, 5.0f, 60.0f, "%.0fs")) {
                cfg.arenaPrepTicks = std::max(30, static_cast<int32_t>(std::lround(prepSec * kFixedTickHz)));
            }

            ImGui::Spacing();
            if (ImGui::Button("恢复默认 PvP 平衡参数", ImVec2(200.0f, 28.0f))) {
                cfg = PvpBalanceConfig{};
                audio.playSfx("sfx.click", 0.55f);
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

// ============================================================================
// In-Match PvP HUD (Duel Banner + Arena Top Bar + Enemy Frames + Scoreboard)
// ============================================================================

void DrawWowPvpMatchHud(int32_t localPlayerId,
                        EntityHandle localHero,
                        EntityHandle* inOutLockedTarget,
                        SimWorld& sim,
                        SceneRenderer& /*renderer*/,
                        AudioEngine& audio,
                        float animTimeSec,
                        float viewportW,
                        float viewportH) {
    const auto& duel = sim.pvpDuelState();
    const auto& match = sim.pvpMatchState();

    // ------------------------------------------------------------------------
    // A. Open-World 1v1 Duel Top Banner
    // ------------------------------------------------------------------------
    if (duel.active && !match.active) {
        const float w = 440.0f;
        ImGui::SetNextWindowPos({(viewportW - w) * 0.5f, 14.0f}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({w, 0.0f}, ImGuiCond_Always);
        ImGui::Begin("##WowPvpDuelHud", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p0 = ImGui::GetWindowPos();
        const ImVec2 p1{p0.x + ImGui::GetWindowWidth(), p0.y + ImGui::GetWindowHeight()};
        DrawPvpBevelBox(dl, p0, p1, IM_COL32(58, 22, 18, 238), IM_COL32(20, 11, 10, 246), IM_COL32(228, 168, 72, 240));

        if (duel.phase == PvpMatchPhase::DuelPending) {
            const float rem = static_cast<float>(duel.phaseRemainTicks) * kFixedDt;
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.40f, 1.0f),
                               "⚔ 1v1 决斗邀请（玩家 %d → 玩家 %d）剩余 %.0fs",
                               duel.challengerOwner, duel.targetOwner, rem);
            if (duel.targetOwner == localPlayerId) {
                if (ImGui::SmallButton("接受决斗")) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::RespondDuel;
                    cmd.slotIndex = 1;
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.click", 0.6f);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("拒绝")) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::RespondDuel;
                    cmd.slotIndex = 0;
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.click", 0.6f);
                }
            }
        } else if (duel.phase == PvpMatchPhase::DuelCountdown) {
            const float rem = static_cast<float>(duel.phaseRemainTicks) * kFixedDt;
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.24f, 1.0f),
                               "⚔ 决斗即将开始！倒计时 %.1f 秒（决斗圈半径 %.0fm）", rem, duel.radius);
        } else if (duel.phase == PvpMatchPhase::Active) {
            ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.34f, 1.0f),
                               "⚔ 1v1 决斗交战中 · 1HP 非致死 · 出圈 10s 判负");
            if (duel.challengerOwner == localPlayerId || duel.targetOwner == localPlayerId) {
                const int idx = (duel.challengerOwner == localPlayerId) ? 0 : 1;
                if (duel.outOfBoundsTicks[static_cast<std::size_t>(idx)] > 0) {
                    const float remOob = static_cast<float>(std::max(0, sim.pvpBalanceConfig().duelOutOfBoundsTicks -
                                                                         duel.outOfBoundsTicks[static_cast<std::size_t>(idx)])) * kFixedDt;
                    ImGui::TextColored(ImVec4(1.0f, 0.24f, 0.20f, 1.0f), "警告：已离开决斗圈！%.1f 秒后判负！", remOob);
                }
                const float trkCd = localHero.valid() ? sim.getPvpTrinketCooldownSec(localHero) : 0.0f;
                std::string trkLbl = (trkCd > 0.05f) ? std::format("徽章 {:.0f}s", trkCd) : std::string("角斗士徽章");
                ImGui::BeginDisabled(!localHero.valid() || trkCd > 0.05f);
                if (ImGui::SmallButton(trkLbl.c_str())) {
                    SubmitCastTrinket(sim, localPlayerId, localHero);
                    audio.playSfx("sfx.click", 0.65f);
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("认输 (-forfeit)")) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = localPlayerId;
                    cmd.kind = SimCommandKind::ForfeitDuel;
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.click", 0.6f);
                }
            }
        }
        ImGui::End();
        return;
    }

    if (!match.active) return;

    // Resolve local team and team tallies
    int32_t localTeam = 1;
    int32_t team1Alive = 0, team1Total = 0;
    int32_t team2Alive = 0, team2Total = 0;
    int32_t readyCount = 0;
    bool localReady = false;
    for (const auto& pr : match.players) {
        if (pr.playerId == localPlayerId) {
            localTeam = pr.teamId;
            localReady = pr.ready;
        }
        if (pr.ready) ++readyCount;
        if (pr.teamId == 1) {
            ++team1Total;
            if (pr.alive) ++team1Alive;
        } else if (pr.teamId == 2) {
            ++team2Total;
            if (pr.alive) ++team2Alive;
        }
    }

    // ------------------------------------------------------------------------
    // B. Top-Center Arena Match Bar (Prep / Active Timers, Dampening & Shadow Sight)
    // ------------------------------------------------------------------------
    {
        const float topW = 510.0f;
        ImGui::SetNextWindowPos({(viewportW - topW) * 0.5f, 12.0f}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({topW, 0.0f}, ImGuiCond_Always);
        ImGui::Begin("##WowPvpArenaTopHud", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p0 = ImGui::GetWindowPos();
        const ImVec2 p1{p0.x + ImGui::GetWindowWidth(), p0.y + ImGui::GetWindowHeight()};
        DrawPvpBevelBox(dl, p0, p1, IM_COL32(34, 24, 22, 238), IM_COL32(14, 11, 12, 246), IM_COL32(204, 158, 74, 240));

        // Header line: Blue Alive vs Map/Mode vs Red Alive
        ImGui::TextColored(ImVec4(0.36f, 0.72f, 1.0f, 1.0f), "蓝队 %d/%d", team1Alive, team1Total);
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.44f, 1.0f), "%s · %s [%s]",
                           match.displayName.c_str(), PvpModeLabelZh(match.mode),
                           match.gearNormalized ? "公平模板" : "自由装备");
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.36f, 1.0f), "红队 %d/%d", team2Alive, team2Total);

        const auto& cfg = sim.pvpBalanceConfig();
        if (match.phase == PvpMatchPhase::Preparing) {
            const float prepRem = static_cast<float>(std::max(0, match.phaseRemainTicks)) * kFixedDt;
            const float prepTotal = std::max(1.0f, static_cast<float>(cfg.arenaPrepTicks) * kFixedDt);
            const ImVec2 b0 = ImGui::GetCursorScreenPos();
            const float bw = ImGui::GetContentRegionAvail().x;
            const ImVec2 b1{b0.x + bw, b0.y + 20.0f};
            std::string barTxt = std::format("准备室大门开启倒计时：{:.1f}s · 已就绪 {}/{}",
                                             prepRem, readyCount, static_cast<int>(match.players.size()));
            DrawPvpBar(dl, b0, b1, std::clamp(prepRem / prepTotal, 0.0f, 1.0f),
                       IM_COL32(218, 162, 48, 240), IM_COL32(138, 88, 22, 240), barTxt.c_str());
            ImGui::Dummy(ImVec2(bw, 24.0f));

            ImGui::BeginDisabled(localReady);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.24f, 0.98f));
            if (ImGui::Button(localReady ? "✔ 已就绪（等待开战）" : "✔ 提前就绪（缩短至 3s 开门）", ImVec2(236.0f, 26.0f))) {
                SubmitReadyArena(sim, localPlayerId);
                audio.playSfx("sfx.click", 0.65f);
            }
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.52f, 0.18f, 0.16f, 0.94f));
            if (ImGui::Button("离开竞技场", ImVec2(120.0f, 26.0f))) {
                SubmitLeaveArena(sim, localPlayerId);
                audio.playSfx("sfx.click", 0.6f);
            }
            ImGui::PopStyleColor();
        } else if (match.phase == PvpMatchPhase::Active) {
            const float elapsedSec = static_cast<float>(match.matchElapsedTicks) * kFixedDt;
            const float remainSec = std::max(0.0f, static_cast<float>(match.maxMatchTicks - match.matchElapsedTicks) * kFixedDt);
            const int remMin = static_cast<int>(remainSec) / 60;
            const int remSec = static_cast<int>(remainSec) % 60;

            const float halfW = (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f;

            // Left bar: Dampening meter
            {
                const ImVec2 b0 = ImGui::GetCursorScreenPos();
                const ImVec2 b1{b0.x + halfW, b0.y + 18.0f};
                if (match.dampeningRatio > 0.005f) {
                    std::string dt = std::format("抑制 -{:.0f}% (治疗/护盾衰减)", match.dampeningRatio * 100.0f);
                    DrawPvpBar(dl, b0, b1, match.dampeningRatio / 0.80f,
                               IM_COL32(228, 76, 46, 240), IM_COL32(142, 28, 22, 240), dt.c_str());
                } else {
                    const float untilDamp = std::max(0.0f, cfg.dampeningStartSec - elapsedSec);
                    const float prog = std::clamp(elapsedSec / std::max(1.0f, cfg.dampeningStartSec), 0.0f, 1.0f);
                    std::string dt = std::format("剩余 {:02d}:{:02d} · 抑制倒计时 {:.0f}s", remMin, remSec, untilDamp);
                    DrawPvpBar(dl, b0, b1, prog,
                               IM_COL32(182, 134, 48, 220), IM_COL32(104, 72, 22, 220), dt.c_str());
                }
                ImGui::Dummy(ImVec2(halfW, 18.0f));
            }
            ImGui::SameLine(0.0f, 8.0f);

            // Right bar: Shadow Sight anti-stealth crystal timer / active status
            {
                const ImVec2 b0 = ImGui::GetCursorScreenPos();
                const ImVec2 b1{b0.x + halfW, b0.y + 18.0f};
                const float selfSsRem = localHero.valid() ? sim.getShadowSightRemainSec(localHero) : 0.0f;
                const int32_t activeCrystals = CountActiveShadowCrystals(sim);
                if (selfSsRem > 0.05f) {
                    std::string st = std::format("👁 暗影之眼反隐中 {:.1f}s (18m)", selfSsRem);
                    DrawPvpBar(dl, b0, b1, std::clamp(selfSsRem / std::max(1.0f, cfg.shadowSightDurationSec), 0.0f, 1.0f),
                               IM_COL32(188, 92, 255, 245), IM_COL32(108, 38, 178, 245), st.c_str());
                } else if (activeCrystals > 0) {
                    const float pulse = 0.72f + 0.28f * std::sin(animTimeSec * 5.0f);
                    std::string st = std::format("👁 暗影之眼已刷新 ({} 颗) · 中场拾取", activeCrystals);
                    DrawPvpBar(dl, b0, b1, 1.0f,
                               IM_COL32(static_cast<int>(184 * pulse), 72, static_cast<int>(248 * pulse), 245),
                               IM_COL32(94, 34, 152, 240), st.c_str());
                } else {
                    const float nextRem = std::max(0.0f, static_cast<float>(match.nextShadowSightTick - match.matchElapsedTicks) * kFixedDt);
                    const float denom = std::max(1.0f, match.shadowSightSpawnsCount == 0 ? cfg.shadowSightSpawnSec : cfg.shadowSightIntervalSec);
                    std::string st = std::format("暗影之眼刷新倒计时：{:.0f}s", nextRem);
                    DrawPvpBar(dl, b0, b1, 1.0f - std::clamp(nextRem / denom, 0.0f, 1.0f),
                               IM_COL32(128, 72, 198, 225), IM_COL32(68, 34, 118, 225), st.c_str());
                }
                ImGui::Dummy(ImVec2(halfW, 18.0f));
            }

            // Bottom quick action strip: Gladiator Medallion + Leave
            const float trkCd = localHero.valid() ? sim.getPvpTrinketCooldownSec(localHero) : 0.0f;
            std::string trkLbl = (trkCd > 0.05f) ? std::format("角斗士徽章 ({:.0f}s)", trkCd) : std::string("✦ 施放角斗士徽章 (解控)");
            ImGui::BeginDisabled(!localHero.valid() || trkCd > 0.05f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.44f, 0.14f, 0.96f));
            if (ImGui::SmallButton(trkLbl.c_str())) {
                SubmitCastTrinket(sim, localPlayerId, localHero);
                audio.playSfx("sfx.click", 0.65f);
            }
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::SmallButton("放弃并离开竞技场")) {
                SubmitLeaveArena(sim, localPlayerId);
                audio.playSfx("sfx.click", 0.6f);
            }
        } else if (match.phase == PvpMatchPhase::Settling) {
            const char* winZh = (match.winnerTeam == 1) ? "蓝队获胜" : (match.winnerTeam == 2 ? "红队获胜" : "平局");
            ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.28f, 1.0f), "竞技场已结算：%s（%s）", winZh, match.endReason.c_str());
        }
        ImGui::End();
    }

    // ------------------------------------------------------------------------
    // C. Right-Side Arena Enemy Frames (Click card to lock target)
    // ------------------------------------------------------------------------
    if (match.phase == PvpMatchPhase::Preparing || match.phase == PvpMatchPhase::Active) {
        const float efW = 210.0f;
        const float efX = std::max(12.0f, viewportW - efW - 14.0f);
        const float efY = std::min(viewportH - 260.0f, 304.0f);
        ImGui::SetNextWindowPos({efX, efY}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({efW, 0.0f}, ImGuiCond_Always);
        ImGui::Begin("##WowPvpEnemyFrames", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 w0 = ImGui::GetCursorScreenPos();
        ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.42f, 1.0f), "敌方竞技场框体（点击锁敌）");
        (void)w0;

        int enemyIdx = 0;
        for (const auto& pr : match.players) {
            if (pr.teamId == localTeam) continue;
            ++enemyIdx;
            const auto iv = (pr.alive && pr.heroHandle.valid()) ? sim.inspectUnit(pr.heroHandle) : std::nullopt;
            const bool visible = !pr.alive || !pr.heroHandle.valid() || sim.canPlayerSeeUnit(localPlayerId, pr.heroHandle);
            const bool isLocked = inOutLockedTarget && inOutLockedTarget->valid() && *inOutLockedTarget == pr.heroHandle;

            const float cardH = (iv && iv->isCasting && visible) ? 76.0f : 60.0f;
            const ImVec2 c0 = ImGui::GetCursorScreenPos();
            const ImVec2 c1{c0.x + efW - 16.0f, c0.y + cardH};
            ImGui::PushID(enemyIdx);
            if (ImGui::InvisibleButton("##enemyCard", ImVec2(efW - 16.0f, cardH))) {
                if (inOutLockedTarget && pr.alive && pr.heroHandle.valid() && visible) {
                    *inOutLockedTarget = pr.heroHandle;
                    audio.playSfx("sfx.click", 0.55f);
                }
            }
            const ImU32 bCol = isLocked ? IM_COL32(255, 214, 72, 255)
                             : (!pr.alive ? IM_COL32(90, 82, 82, 180) : IM_COL32(198, 72, 62, 225));
            DrawPvpBevelBox(dl, c0, c1,
                            pr.alive ? IM_COL32(46, 20, 20, 232) : IM_COL32(26, 24, 24, 205),
                            IM_COL32(16, 12, 12, 240), bCol, 5.0f);

            std::string title = std::format("P{} · {}{}", pr.playerId, HeroClassLabelZh(pr.heroClass), pr.isBot ? " [AI]" : "");
            dl->AddText({c0.x + 8.0f, c0.y + 6.0f},
                        pr.alive ? IM_COL32(255, 226, 180, 255) : IM_COL32(140, 134, 134, 220), title.c_str());

            // Trinket CD badge on top-right
            if (pr.alive && pr.heroHandle.valid() && visible) {
                const float eTrk = sim.getPvpTrinketCooldownSec(pr.heroHandle);
                std::string trkTag = (eTrk > 0.05f) ? std::format("章:{:.0f}s", eTrk) : std::string("章:就绪");
                const ImVec2 ts = ImGui::CalcTextSize(trkTag.c_str());
                dl->AddText({c1.x - ts.x - 7.0f, c0.y + 6.0f},
                            (eTrk > 0.05f) ? IM_COL32(160, 152, 146, 220) : IM_COL32(126, 236, 148, 255), trkTag.c_str());
            } else if (!pr.alive) {
                dl->AddText({c1.x - 42.0f, c0.y + 6.0f}, IM_COL32(210, 74, 68, 240), "已淘汰");
            } else {
                dl->AddText({c1.x - 42.0f, c0.y + 6.0f}, IM_COL32(178, 128, 248, 240), "潜行中");
            }

            if (iv && visible) {
                const float hpFrac = iv->hp / std::max(1.0f, iv->maxHp);
                std::string hpTxt = std::format("{:.0f}/{:.0f} ({:.0f}%)", iv->hp, iv->maxHp, hpFrac * 100.0f);
                DrawPvpBar(dl, {c0.x + 8.0f, c0.y + 24.0f}, {c1.x - 8.0f, c0.y + 39.0f}, hpFrac,
                           IM_COL32(204, 54, 48, 240), IM_COL32(124, 24, 22, 240), hpTxt.c_str());

                const float mpFrac = iv->maxMana > 1.0f ? (iv->mana / iv->maxMana) : 0.0f;
                ImU32 mpTop = IM_COL32(48, 118, 232, 235);
                ImU32 mpBot = IM_COL32(26, 66, 154, 235);
                if (iv->resourceType == ResourceType::Rage) { mpTop = IM_COL32(216, 64, 48, 235); mpBot = IM_COL32(128, 26, 20, 235); }
                else if (iv->resourceType == ResourceType::Energy) { mpTop = IM_COL32(236, 202, 52, 235); mpBot = IM_COL32(148, 118, 20, 235); }
                else if (iv->resourceType == ResourceType::Focus) { mpTop = IM_COL32(236, 134, 48, 235); mpBot = IM_COL32(148, 72, 18, 235); }
                DrawPvpBar(dl, {c0.x + 8.0f, c0.y + 42.0f}, {c1.x - 8.0f, c0.y + 52.0f}, mpFrac, mpTop, mpBot, "");

                if (iv->isCasting && iv->castTotalSec > 0.01f) {
                    const float cf = std::clamp(iv->castElapsedSec / iv->castTotalSec, 0.0f, 1.0f);
                    std::string castTxt = iv->castInterruptible
                        ? std::format("⚡ {}", iv->castAbilityName)
                        : std::format("🔒 {}", iv->castAbilityName);
                    DrawPvpBar(dl, {c0.x + 8.0f, c0.y + 56.0f}, {c1.x - 8.0f, c0.y + 71.0f}, cf,
                               iv->castInterruptible ? IM_COL32(246, 194, 42, 245) : IM_COL32(138, 138, 148, 235),
                               iv->castInterruptible ? IM_COL32(168, 114, 16, 245) : IM_COL32(84, 84, 92, 235),
                               castTxt.c_str());
                }
            } else {
                DrawPvpBar(dl, {c0.x + 8.0f, c0.y + 24.0f}, {c1.x - 8.0f, c0.y + 39.0f}, 0.0f,
                           IM_COL32(90, 90, 90, 200), IM_COL32(50, 50, 50, 200),
                           pr.alive ? "视野不可见" : "已阵亡");
            }
            ImGui::PopID();
            ImGui::Spacing();
        }
        ImGui::End();
    }

    // ------------------------------------------------------------------------
    // D. Settling Phase Scoreboard Modal
    // ------------------------------------------------------------------------
    if (match.phase == PvpMatchPhase::Settling) {
        const float sw = std::min(760.0f, viewportW - 40.0f);
        const float sh = std::min(430.0f, viewportH - 40.0f);
        ImGui::SetNextWindowPos({(viewportW - sw) * 0.5f, (viewportH - sh) * 0.5f}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({sw, sh}, ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.05f, 0.05f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.84f, 0.64f, 0.28f, 0.96f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f);

        if (ImGui::Begin("竞技场战报结算##WowPvpScoreboard", nullptr,
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse)) {
            const bool localWon = (match.winnerTeam != 0 && match.winnerTeam == localTeam);
            const char* bannerTitle = (match.winnerTeam == 0) ? "⚔ 竞技场平局"
                                    : (localWon ? "🏆 胜利！光荣属于你的小队" : "💀 败北 · 再接再厉");
            ImVec4 titleCol = (match.winnerTeam == 0) ? ImVec4(0.92f, 0.84f, 0.44f, 1.0f)
                            : (localWon ? ImVec4(0.38f, 0.96f, 0.52f, 1.0f) : ImVec4(1.0f, 0.42f, 0.36f, 1.0f));
            ImGui::TextColored(titleCol, "%s — %s（%s）", bannerTitle, match.displayName.c_str(), match.endReason.c_str());
            const float elapsed = static_cast<float>(match.matchElapsedTicks) * kFixedDt;
            ImGui::TextDisabled("对局时长 %02d:%02d · 最终抑制 -%.0f%% · 规则：%s",
                                static_cast<int>(elapsed) / 60, static_cast<int>(elapsed) % 60,
                                match.dampeningRatio * 100.0f,
                                match.gearNormalized ? "公平属性模板（离开后自动还原原装）" : "自由装备");
            ImGui::Separator();
            ImGui::Spacing();

            if (ImGui::BeginTable("##PvpScoreTable", 9,
                                  ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("阵营", ImGuiTableColumnFlags_WidthFixed, 54.0f);
                ImGui::TableSetupColumn("选手", ImGuiTableColumnFlags_WidthStretch, 1.2f);
                ImGui::TableSetupColumn("职业", ImGuiTableColumnFlags_WidthFixed, 64.0f);
                ImGui::TableSetupColumn("状态", ImGuiTableColumnFlags_WidthFixed, 56.0f);
                ImGui::TableSetupColumn("击杀", ImGuiTableColumnFlags_WidthFixed, 48.0f);
                ImGui::TableSetupColumn("阵亡", ImGuiTableColumnFlags_WidthFixed, 48.0f);
                ImGui::TableSetupColumn("水晶", ImGuiTableColumnFlags_WidthFixed, 48.0f);
                ImGui::TableSetupColumn("总伤害", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("评分 / 荣誉", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableHeadersRow();

                for (const auto& pr : match.players) {
                    ImGui::TableNextRow();
                    const ImVec4 teamCol = (pr.teamId == 1) ? ImVec4(0.40f, 0.76f, 1.0f, 1.0f)
                                                            : ImVec4(1.0f, 0.44f, 0.38f, 1.0f);
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextColored(teamCol, pr.teamId == 1 ? "蓝队" : "红队");
                    ImGui::TableSetColumnIndex(1);
                    if (pr.playerId == localPlayerId && !pr.isBot) {
                        ImGui::TextColored(ImVec4(1.0f, 0.90f, 0.42f, 1.0f), "玩家 %d (你)", pr.playerId);
                    } else {
                        ImGui::Text("玩家 %d%s", pr.playerId, pr.isBot ? " [AI]" : "");
                    }
                    ImGui::TableSetColumnIndex(2);
                    ImGui::Text("%s", HeroClassLabelZh(pr.heroClass));
                    ImGui::TableSetColumnIndex(3);
                    ImGui::TextColored(pr.alive ? ImVec4(0.42f, 0.92f, 0.52f, 1.0f) : ImVec4(0.75f, 0.42f, 0.40f, 1.0f),
                                       pr.alive ? "存活" : "淘汰");
                    ImGui::TableSetColumnIndex(4);
                    ImGui::Text("%d", pr.kills);
                    ImGui::TableSetColumnIndex(5);
                    ImGui::Text("%d", pr.deaths);
                    ImGui::TableSetColumnIndex(6);
                    ImGui::Text("%d", pr.objectiveScore);
                    ImGui::TableSetColumnIndex(7);
                    ImGui::Text("%.0f", pr.damageDealt);
                    ImGui::TableSetColumnIndex(8);
                    ImGui::TextColored(pr.ratingDelta >= 0 ? ImVec4(0.45f, 0.96f, 0.56f, 1.0f) : ImVec4(1.0f, 0.48f, 0.42f, 1.0f),
                                       "%+d / +%d荣誉", pr.ratingDelta, pr.honorGained);
                }
                ImGui::EndTable();
            }

            ImGui::Spacing();
            const auto& localProf = sim.pvpProfile(localPlayerId);
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.44f, 1.0f),
                               "当前累计荣誉：%d   竞技场评分：%d（历史最高 %d）   总胜场：%d   — 可按 [Shift+H] 在「PvP 套装奖励」页兑换 T4/T5 套装与 PvP 武器！",
                               localProf.honorPoints, localProf.arenaRating, localProf.peakArenaRating, localProf.arenaWins);
            ImGui::Separator();
            ImGui::Spacing();

            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.54f, 0.28f, 0.98f));
            if (ImGui::Button("⚔ 再来一局", ImVec2(180.0f, 34.0f))) {
                const PvpMode replayMode = match.mode;
                const PvpArenaMap replayMap = match.arenaMap;
                const bool replayNorm = match.gearNormalized;
                const uint64_t nextSeed = match.seed + 1ULL;
                SubmitLeaveArena(sim, localPlayerId);
                SubmitStartArena(sim, localPlayerId, replayMode, replayMap, replayNorm, nextSeed, 1ULL);
                audio.playSfx("sfx.click", 0.7f);
            }
            ImGui::PopStyleColor();
            ImGui::SameLine(0.0f, 14.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.42f, 0.14f, 0.98f));
            if (ImGui::Button("返回大世界（还原原装）", ImVec2(220.0f, 34.0f))) {
                SubmitLeaveArena(sim, localPlayerId);
                audio.playSfx("sfx.click", 0.7f);
            }
            ImGui::PopStyleColor();
        }
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
    }
}

} // namespace wce
