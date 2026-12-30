#include "WowUi/WowRtsCommandWindow.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <vector>

namespace wce {
namespace {

void DrawRtsOrnateFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding = 6.0f, bool ornateGold = true) {
    dl->AddRectFilledMultiColor(p0, p1,
                                IM_COL32(28, 23, 19, 244), IM_COL32(28, 23, 19, 244),
                                IM_COL32(13, 11, 10, 248), IM_COL32(13, 11, 10, 248));
    dl->AddRect(p0, p1,
                ornateGold ? IM_COL32(204, 162, 76, 238) : IM_COL32(136, 108, 58, 210),
                rounding, 0, ornateGold ? 1.6f : 1.2f);
    dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f},
                IM_COL32(255, 226, 145, 40), std::max(0.0f, rounding - 1.0f), 0, 1.0f);
}

void DrawRtsGlossyBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float ratio, ImU32 topCol, ImU32 botCol, const char* text) {
    ratio = std::clamp(ratio, 0.0f, 1.0f);
    dl->AddRectFilled(p0, p1, IM_COL32(12, 11, 10, 238), 3.0f);
    if (ratio > 0.002f) {
        float fx = p0.x + (p1.x - p0.x) * ratio;
        dl->AddRectFilledMultiColor(p0, {fx, p1.y}, topCol, topCol, botCol, botCol);
        float midY = p0.y + (p1.y - p0.y) * 0.42f;
        dl->AddRectFilled({p0.x + 1.0f, p0.y + 1.0f}, {fx - 1.0f, midY}, IM_COL32(255, 255, 255, 42), 2.0f);
    }
    dl->AddRect(p0, p1, IM_COL32(158, 124, 60, 215), 3.0f, 0, 1.0f);
    if (text && text[0] != '\0') {
        ImVec2 ts = ImGui::CalcTextSize(text);
        ImVec2 tp{p0.x + ((p1.x - p0.x) - ts.x) * 0.5f, p0.y + ((p1.y - p0.y) - ts.y) * 0.5f - 0.5f};
        dl->AddText({tp.x + 1.0f, tp.y + 1.0f}, IM_COL32(0, 0, 0, 235), text);
        dl->AddText(tp, IM_COL32(252, 248, 235, 255), text);
    }
}

int StructureSortPriority(std::string_view id) noexcept {
    if (id == "unit.base.farm") return 0;
    if (id == "unit.base.barracks") return 1;
    if (id == "unit.base.tower") return 2;
    if (id == "unit.custom.frost_tower") return 3;
    if (id == "unit.base.town_hall") return 4;
    return 10;
}

std::string StructureRoleSummary(const BakedUnitProto& bp, const BakedObjectDB& db) {
    if (bp.isTownHall) {
        return std::format("主城核心 · +{} 人口 · 可训农民", bp.foodProvided);
    }
    if (bp.foodProvided > 0 && bp.trainUnits.empty() && bp.attackDamage <= 0.01f) {
        return std::format("补给民居 · 人口上限 +{}", bp.foodProvided);
    }
    if (!bp.trainUnits.empty()) {
        std::string list;
        for (std::size_t i = 0; i < bp.trainUnits.size() && i < 2; ++i) {
            if (i > 0) list += "/";
            if (const auto* tp = db.getUnitById(ProtoId(bp.trainUnits[i]))) {
                list += db.stringTable().lookup(tp->nameKey);
            }
        }
        return std::format("军团建筑 · 训练 {}", list.empty() ? "部队" : list);
    }
    if (bp.attackDamage > 0.01f) {
        return std::format("防御工事 · 攻 {:.0f} · 射程 {:.1f}", bp.attackDamage, bp.attackRange);
    }
    return std::format("要塞建筑 · 生命 {:.0f} · 护甲 {:.0f}", bp.maxHp, bp.armor);
}

const char* UpgradeIconPath(const BakedUpgradeProto& up) noexcept {
    if (up.spellPwrPerLevel > 0.001f) return "ui/icons/class_skills/arcane_intellect.png";
    if (up.armorPerLevel > 0.001f)    return "ui/icons/wow_skills/wow_shield_wall.png";
    if (up.damagePerLevel > 0.001f)   return "ui/icons/wow_skills/mortal_strike.png";
    return "ui/icons/class_skills/devotion_aura.png";
}

ImU32 UpgradeAccentColor(const BakedUpgradeProto& up) noexcept {
    if (up.spellPwrPerLevel > 0.001f) return IM_COL32(132, 198, 255, 255);
    if (up.armorPerLevel > 0.001f)    return IM_COL32(142, 232, 168, 255);
    if (up.damagePerLevel > 0.001f)   return IM_COL32(255, 186, 74, 255);
    return IM_COL32(226, 184, 86, 255);
}

std::string FormatUpgradeBonus(const BakedUpgradeProto& up, int32_t level) {
    if (level <= 0) return "未研习";
    std::vector<std::string> parts;
    if (up.damagePerLevel > 0.001f) {
        parts.push_back(std::format("全军攻击 +{:.0f}", up.damagePerLevel * level));
    }
    if (up.armorPerLevel > 0.001f) {
        parts.push_back(std::format("全军护甲 +{:.1f}", up.armorPerLevel * level));
    }
    if (up.spellPwrPerLevel > 0.001f) {
        parts.push_back(std::format("全军法强 +{:.0f}%", up.spellPwrPerLevel * level * 100.0f));
    }
    if (parts.empty()) return std::format("等级 {}", level);
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out += " · ";
        out += parts[i];
    }
    return out;
}

} // namespace

void DrawWowRtsCommandWindow(bool* pOpen,
                             WowRtsCommandState& state,
                             std::string& inOutPendingBuildProto,
                             SimWorld& sim,
                             SceneRenderer& renderer,
                             AudioEngine& audio,
                             float animTimeSec) {
    if (!pOpen || !*pOpen) return;

    const int32_t pid = std::clamp(state.playerId, 1, 7);
    const int32_t gold = sim.getGold(pid);
    const int32_t lumber = sim.getLumber(pid);
    const int32_t foodUsed = sim.getFoodUsed(pid);
    const int32_t foodCap = sim.getFoodCap(pid);

    auto workers = sim.allPlayerWorkers(pid);
    auto buildings = sim.allPlayerBuildings(pid);
    auto mines = sim.allGoldMines();
    const auto& upgrades = sim.objectDB().upgrades();

    // Collect production buildings & research statistics
    std::vector<EntityHandle> prodBuildings;
    for (EntityHandle bh : buildings) {
        auto bv = sim.inspectUnit(bh);
        if (!bv) continue;
        const auto* bp = sim.objectDB().getUnitById(ProtoId(bv->protoId));
        if (bp && !bp->trainUnits.empty()) prodBuildings.push_back(bh);
    }

    int32_t totalUpgCur = 0, totalUpgMax = 0, researchableCnt = 0;
    for (const auto& up : upgrades) {
        int32_t lv = sim.getUpgradeLevel(pid, up.idStr);
        totalUpgCur += lv;
        totalUpgMax += up.maxLevel;
        int32_t gc = up.goldCost + lv * 60;
        int32_t lc = up.lumberCost + lv * 30;
        if (lv < up.maxLevel && gold >= gc && lumber >= lc &&
            sim.upgradeRequirementsMet(pid, up.idStr)) ++researchableCnt;
    }

    // Collect buildable structure blueprints from BakedObjectDB
    std::vector<const BakedUnitProto*> blueprints;
    for (const auto& u : sim.objectDB().units()) {
        if (!u.isStructure || u.isShop || u.isGoldMine) continue;
        if (u.idStr.starts_with("unit.npc.")) continue;
        blueprints.push_back(&u);
    }
    std::stable_sort(blueprints.begin(), blueprints.end(), [](const BakedUnitProto* a, const BakedUnitProto* b) {
        int pa = StructureSortPriority(a->idStr);
        int pb = StructureSortPriority(b->idStr);
        if (pa != pb) return pa < pb;
        return a->goldCost < b->goldCost;
    });

    ImGui::SetNextWindowSize(ImVec2(920.0f, 595.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(800.0f, 510.0f), ImVec2(1300.0f, 860.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.064f, 0.056f, 0.050f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.76f, 0.59f, 0.28f, 0.92f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.8f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));

    if (!ImGui::Begin("艾泽拉斯要塞指挥厅 — 基地建造、训练与科技树 [N]", pOpen, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    ImDrawList* wdl = ImGui::GetWindowDrawList();

    // =========================================================================
    // 1. TOP ORNATE STRONGHOLD BANNER (Crest + Food Bar + Build Status + Treasury)
    // =========================================================================
    {
        ImVec2 h0 = ImGui::GetCursorScreenPos();
        float hw = ImGui::GetContentRegionAvail().x;
        float hh = 64.0f;
        ImVec2 h1{h0.x + hw, h0.y + hh};
        DrawRtsOrnateFrame(wdl, h0, h1, 6.0f, true);

        // Circular Fortress Medallion
        ImVec2 medC{h0.x + 32.0f, h0.y + hh * 0.5f};
        wdl->AddCircleFilled(medC, 23.0f, IM_COL32(16, 13, 11, 250), 28);
        auto crestTex = renderer.getHdPortraitTexture("town_hall");
        if (!crestTex) crestTex = renderer.getHdPortraitTexture("footman");
        if (crestTex) {
            wdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(crestTex)),
                                 {medC.x - 20.0f, medC.y - 20.0f}, {medC.x + 20.0f, medC.y + 20.0f},
                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 20.0f);
        }
        wdl->AddCircle(medC, 23.0f, IM_COL32(224, 180, 84, 255), 28, 2.2f);

        // Row 1: Title & Force Overview
        ImGui::SetCursorScreenPos({h0.x + 66.0f, h0.y + 8.0f});
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "要塞总指挥厅");
        ImGui::SameLine(0.0f, 12.0f);
        ImGui::TextColored(ImVec4(0.86f, 0.82f, 0.70f, 1.0f),
                           "农民: %zu 名  ·  己方建筑: %zu 座  ·  金矿: %zu 座  ·  科技: %d/%d",
                           workers.size(), buildings.size(), mines.size(), totalUpgCur, totalUpgMax);

        // Row 2: Population Glossy Bar + Pending Build Indicator
        const float foodBarW = 210.0f;
        ImVec2 fb0{h0.x + 66.0f, h0.y + 34.0f};
        ImVec2 fb1{fb0.x + foodBarW, h0.y + 52.0f};
        float foodRatio = (foodCap > 0) ? (static_cast<float>(foodUsed) / static_cast<float>(foodCap)) : 1.0f;
        ImU32 fTop = (foodUsed >= foodCap) ? IM_COL32(218, 62, 52, 255)
                   : (foodRatio >= 0.80f ? IM_COL32(236, 166, 42, 255) : IM_COL32(58, 168, 236, 255));
        ImU32 fBot = (foodUsed >= foodCap) ? IM_COL32(128, 28, 22, 255)
                   : (foodRatio >= 0.80f ? IM_COL32(146, 94, 18, 255) : IM_COL32(26, 92, 154, 255));
        std::string foodTxt = std::format("人口供给  {} / {}", foodUsed, foodCap);
        DrawRtsGlossyBar(wdl, fb0, fb1, foodRatio, fTop, fBot, foodTxt.c_str());

        if (!inOutPendingBuildProto.empty()) {
            const auto* pbp = sim.objectDB().getUnitById(ProtoId(inOutPendingBuildProto));
            std::string bName = pbp ? sim.objectDB().stringTable().lookup(pbp->nameKey) : inOutPendingBuildProto;
            ImGui::SetCursorScreenPos({fb1.x + 12.0f, h0.y + 34.0f});
            ImGui::TextColored(ImVec4(0.32f, 0.94f, 1.0f, 1.0f), "✦ 选址中: %s (左键放置)", bName.c_str());
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::SmallButton("取消##cancelBuild")) {
                inOutPendingBuildProto.clear();
                audio.playSfx("sfx.click", 0.55f);
            }
        }

        // Right-side Treasury Medallion (Gold + Lumber)
        ImVec2 tr0{h1.x - 196.0f, h0.y + 8.0f};
        ImVec2 tr1{h1.x - 10.0f, h1.y - 8.0f};
        wdl->AddRectFilledMultiColor(tr0, tr1,
                                     IM_COL32(60, 44, 16, 238), IM_COL32(42, 30, 12, 238),
                                     IM_COL32(28, 20, 9, 246),  IM_COL32(22, 16, 8, 246));
        wdl->AddRect(tr0, tr1, IM_COL32(226, 182, 78, 242), 5.0f, 0, 1.5f);
        std::string gStr = std::format("金币  {}", gold);
        std::string lStr = std::format("木材  {}  ·  人口 {}/{}", lumber, foodUsed, foodCap);
        wdl->AddText({tr0.x + 10.0f, tr0.y + 5.0f}, IM_COL32(255, 222, 82, 255), gStr.c_str());
        wdl->AddText({tr0.x + 10.0f, tr0.y + 25.0f}, IM_COL32(146, 232, 152, 235), lStr.c_str());

        ImGui::SetCursorScreenPos({h0.x, h1.y + 8.0f});
    }

    // =========================================================================
    // 2. THREE COMMAND HALL TABS
    // =========================================================================
    {
        auto drawTab = [&](int idx, const std::string& label, bool pulseGold = false) {
            bool active = (state.activeTab == idx);
            if (active) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.66f, 0.46f, 0.12f, 0.98f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.82f, 0.58f, 0.16f, 1.0f));
            } else if (pulseGold) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.42f, 0.28f, 0.09f, 0.96f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.62f, 0.42f, 0.14f, 1.0f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.14f, 0.11f, 0.92f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.32f, 0.24f, 0.14f, 0.96f));
            }
            if (ImGui::Button(label.c_str(), ImVec2(226.0f, 28.0f))) {
                state.activeTab = idx;
                audio.playSfx("sfx.click", 0.6f);
            }
            ImGui::PopStyleColor(2);
        };

        drawTab(0, std::format("✦ 基地建造与农民 ({}农)##rtstab0", workers.size()));
        ImGui::SameLine(0.0f, 8.0f);
        drawTab(1, std::format("⚔ 兵营与军团训练 ({}营)##rtstab1", prodBuildings.size()));
        ImGui::SameLine(0.0f, 8.0f);
        std::string techLbl = researchableCnt > 0
            ? std::format("❖ 帝国科技树* ({}可升)##rtstab2", researchableCnt)
            : std::format("❖ 帝国科技树 ({}/{})##rtstab2", totalUpgCur, totalUpgMax);
        drawTab(2, techLbl, researchableCnt > 0);
    }

    ImGui::Spacing();
    const float bodyH = std::max(360.0f, ImGui::GetContentRegionAvail().y);
    const float bodyW = ImGui::GetContentRegionAvail().x;

    // =========================================================================
    // TAB 0: BASE CONSTRUCTION & WORKER DISPATCH
    // =========================================================================
    if (state.activeTab == 0) {
        const float leftW = std::floor(bodyW * 0.41f);
        const float rightW = std::max(340.0f, bodyW - leftW - 10.0f);

        // ---- LEFT PANE: WORKER DISPATCH & EXISTING STRUCTURES ----
        ImGui::BeginChild("WowRtsWorkerPane", ImVec2(leftW, bodyH), false, ImGuiWindowFlags_NoScrollbar);
        {
            ImDrawList* ldl = ImGui::GetWindowDrawList();
            ImVec2 lp0 = ImGui::GetWindowPos();
            ImVec2 lp1{lp0.x + leftW, lp0.y + bodyH};
            DrawRtsOrnateFrame(ldl, lp0, lp1, 6.0f, false);

            ImGui::SetCursorScreenPos({lp0.x + 12.0f, lp0.y + 9.0f});
            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.34f, 1.0f), "✦ 农民采集与工程调度 (%zu 名)", workers.size());

            ImGui::SetCursorScreenPos({lp0.x + 10.0f, lp0.y + 34.0f});
            const float btnHalfW = std::floor((leftW - 26.0f) * 0.5f);
            bool hasWorker = !workers.empty();
            bool hasMine = !mines.empty();

            ImGui::BeginDisabled(!hasWorker || !hasMine);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.56f, 0.40f, 0.10f, 0.96f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.74f, 0.54f, 0.14f, 1.0f));
            if (ImGui::Button("派农民采金##wGold", ImVec2(btnHalfW, 28.0f))) {
                SimCommand cmd;
                cmd.tick = sim.currentTick();
                cmd.kind = SimCommandKind::OrderHarvest;
                cmd.units = {workers.front(), mines.front()};
                sim.submitCommand(std::move(cmd));
                audio.playSfx("sfx.gold", 0.72f);
            }
            ImGui::PopStyleColor(2);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip(hasWorker && hasMine ? "派遣 1 名农民前往最近金矿持续采金" : "需要至少 1 名己方农民与 1 座金矿");
            }

            ImGui::SameLine(0.0f, 6.0f);
            ImGui::BeginDisabled(!hasWorker);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.44f, 0.22f, 0.96f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.60f, 0.30f, 1.0f));
            if (ImGui::Button("派农民伐木##wLumber", ImVec2(btnHalfW, 28.0f))) {
                SimCommand cmd;
                cmd.tick = sim.currentTick();
                cmd.kind = SimCommandKind::OrderHarvest;
                cmd.units = {workers.front()};
                cmd.targetPos = {23.0f, 8.2f};
                sim.submitCommand(std::move(cmd));
                audio.playSfx("sfx.click", 0.72f);
            }
            ImGui::PopStyleColor(2);
            ImGui::EndDisabled();

            ImGui::SetCursorScreenPos({lp0.x + 10.0f, lp0.y + 68.0f});
            ImGui::BeginDisabled(!hasWorker || !hasMine);
            if (ImGui::Button(std::format("全体农民采金 ({} 名)##wAllGold", workers.size()).c_str(), ImVec2(leftW - 20.0f, 25.0f))) {
                for (EntityHandle wh : workers) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::OrderHarvest;
                    cmd.units = {wh, mines.front()};
                    sim.submitCommand(std::move(cmd));
                }
                audio.playSfx("sfx.gold", 0.8f);
            }
            ImGui::EndDisabled();

            ldl->AddLine({lp0.x + 10.0f, lp0.y + 102.0f}, {lp1.x - 10.0f, lp0.y + 102.0f}, IM_COL32(174, 138, 66, 145), 1.1f);

            ImGui::SetCursorScreenPos({lp0.x + 12.0f, lp0.y + 109.0f});
            ImGui::TextColored(ImVec4(0.55f, 0.88f, 1.0f, 1.0f), "❖ 己方要塞建筑一览 (%zu 座)", buildings.size());

            ImGui::SetCursorScreenPos({lp0.x + 8.0f, lp0.y + 132.0f});
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
            ImGui::BeginChild("WowRtsBldListScroll", ImVec2(leftW - 16.0f, std::max(140.0f, bodyH - 140.0f)), false);
            {
                if (buildings.empty()) {
                    ImGui::Spacing();
                    ImGui::TextDisabled("  当前地图暂无己方已建成建筑，请从右侧蓝图选址建造。");
                } else {
                    ImDrawList* bdl = ImGui::GetWindowDrawList();
                    const float cw = ImGui::GetContentRegionAvail().x;
                    const float ch = 56.0f;
                    for (int bi = 0; bi < static_cast<int>(buildings.size()); ++bi) {
                        EntityHandle bh = buildings[static_cast<std::size_t>(bi)];
                        auto bv = sim.inspectUnit(bh);
                        if (!bv) continue;
                        const auto* bp = sim.objectDB().getUnitById(ProtoId(bv->protoId));
                        bool canTrain = (bp && !bp->trainUnits.empty());

                        ImGui::PushID(6100 + bi);
                        ImVec2 c0 = ImGui::GetCursorScreenPos();
                        ImVec2 c1{c0.x + cw, c0.y + ch};
                        bool clicked = ImGui::InvisibleButton("##rtsBldCard", ImVec2(cw, ch));
                        bool hov = ImGui::IsItemHovered();
                        ImGui::PopID();

                        bdl->AddRectFilled(c0, c1, hov ? IM_COL32(42, 34, 24, 236) : IM_COL32(22, 18, 16, 230), 5.0f);
                        bdl->AddRect(c0, c1, hov ? IM_COL32(236, 194, 88, 240) : IM_COL32(114, 92, 52, 175), 5.0f, 0, 1.2f);

                        const float icSz = 40.0f;
                        ImVec2 ic0{c0.x + 7.0f, c0.y + (ch - icSz) * 0.5f};
                        ImVec2 ic1{ic0.x + icSz, ic0.y + icSz};
                        bdl->AddRectFilled(ic0, ic1, IM_COL32(12, 10, 9, 248), 4.0f);
                        uint64_t pt = 0;
                        if (bp && !bp->artIcon.empty()) pt = renderer.getHdUiTexture(bp->artIcon);
                        if (!pt) pt = renderer.getHdPortraitTexture(bp && !bp->modelKind.empty() ? std::string_view(bp->modelKind) : std::string_view("tower"));
                        if (pt) {
                            bdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(pt)),
                                                 {ic0.x + 1.5f, ic0.y + 1.5f}, {ic1.x - 1.5f, ic1.y - 1.5f},
                                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 3.0f);
                        }
                        bdl->AddRect(ic0, ic1, IM_COL32(198, 158, 74, 235), 4.0f, 0, 1.4f);

                        const float tx = ic1.x + 8.0f;
                        bdl->AddText({tx, c0.y + 6.0f}, IM_COL32(250, 240, 212, 255), bv->displayName.c_str());
                        if (canTrain) {
                            const char* tag = "[可训练 · 点击前往]";
                            ImVec2 tsz = ImGui::CalcTextSize(tag);
                            bdl->AddText({c1.x - tsz.x - 8.0f, c0.y + 6.0f}, IM_COL32(98, 208, 255, 235), tag);
                        } else if (bp && bp->foodProvided > 0) {
                            std::string ftag = std::format("+{} 人口", bp->foodProvided);
                            ImVec2 tsz = ImGui::CalcTextSize(ftag.c_str());
                            bdl->AddText({c1.x - tsz.x - 8.0f, c0.y + 6.0f}, IM_COL32(118, 238, 146, 235), ftag.c_str());
                        }

                        // Structure HP bar
                        ImVec2 hb0{tx, c0.y + 30.0f};
                        ImVec2 hb1{c1.x - 8.0f, c0.y + 46.0f};
                        std::string hpTxt = std::format("耐久 {:.0f} / {:.0f}", bv->hp, bv->maxHp);
                        DrawRtsGlossyBar(bdl, hb0, hb1, bv->hp / std::max(1.0f, bv->maxHp),
                                         IM_COL32(52, 198, 76, 255), IM_COL32(24, 118, 38, 255), hpTxt.c_str());

                        if (clicked && canTrain) {
                            for (int pi = 0; pi < static_cast<int>(prodBuildings.size()); ++pi) {
                                if (prodBuildings[static_cast<std::size_t>(pi)] == bh) {
                                    state.selectedBuildingIdx = pi;
                                    break;
                                }
                            }
                            state.activeTab = 1;
                            audio.playSfx("sfx.click", 0.65f);
                        }
                        ImGui::Dummy(ImVec2(0.0f, 3.0f));
                    }
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
        ImGui::EndChild();

        ImGui::SameLine(0.0f, 10.0f);

        // ---- RIGHT PANE: BUILDABLE STRUCTURE BLUEPRINTS (2-Column Cards) ----
        ImGui::BeginChild("WowRtsBlueprintPane", ImVec2(rightW, bodyH), false, ImGuiWindowFlags_NoScrollbar);
        {
            ImDrawList* rdl = ImGui::GetWindowDrawList();
            ImVec2 rp0 = ImGui::GetWindowPos();
            ImVec2 rp1{rp0.x + rightW, rp0.y + bodyH};
            DrawRtsOrnateFrame(rdl, rp0, rp1, 6.0f, false);

            ImGui::SetCursorScreenPos({rp0.x + 12.0f, rp0.y + 9.0f});
            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.34f, 1.0f), "★ 建筑蓝图库 (点击选址后左键战场放置)");
            if (workers.empty()) {
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::TextColored(ImVec4(1.0f, 0.50f, 0.34f, 1.0f), "提示: 需先在城镇大厅训练农民");
            }
            rdl->AddLine({rp0.x + 10.0f, rp0.y + 32.0f}, {rp1.x - 10.0f, rp0.y + 32.0f}, IM_COL32(174, 138, 66, 145), 1.1f);

            ImGui::SetCursorScreenPos({rp0.x + 8.0f, rp0.y + 38.0f});
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
            ImGui::BeginChild("WowRtsBlueprintScroll", ImVec2(rightW - 16.0f, std::max(180.0f, bodyH - 46.0f)), false);
            {
                ImDrawList* cdl = ImGui::GetWindowDrawList();
                const float scrollW = ImGui::GetContentRegionAvail().x;
                const float gap = 7.0f;
                const float cardW = std::floor((scrollW - gap) * 0.5f);
                const float cardH = 78.0f;

                for (int bi = 0; bi < static_cast<int>(blueprints.size()); ++bi) {
                    const BakedUnitProto& bp = *blueprints[static_cast<std::size_t>(bi)];
                    if (bi % 2 == 1) ImGui::SameLine(0.0f, gap);

                    const bool isSelected = (inOutPendingBuildProto == bp.idStr);
                    const bool affordable = (gold >= bp.goldCost && lumber >= bp.lumberCost);
                    const bool prereqMet = sim.unitRequirementsMet(pid, bp.idStr);
                    const bool canBuild = affordable && !workers.empty() && prereqMet;
                    std::string dispName = sim.objectDB().stringTable().lookup(bp.nameKey);
                    std::string roleDesc = StructureRoleSummary(bp, sim.objectDB());

                    ImGui::PushID(6400 + bi);
                    ImVec2 c0 = ImGui::GetCursorScreenPos();
                    ImVec2 c1{c0.x + cardW, c0.y + cardH};
                    bool clicked = ImGui::InvisibleButton("##bpCard", ImVec2(cardW, cardH));
                    bool hov = ImGui::IsItemHovered();
                    ImGui::PopID();

                    ImU32 topBg = isSelected ? IM_COL32(20, 48, 62, 245) : (hov ? IM_COL32(44, 34, 24, 244) : IM_COL32(24, 20, 17, 238));
                    ImU32 botBg = isSelected ? IM_COL32(12, 28, 38, 248) : (hov ? IM_COL32(28, 21, 15, 248) : IM_COL32(15, 13, 12, 245));
                    cdl->AddRectFilledMultiColor(c0, c1, topBg, topBg, botBg, botBg);

                    ImU32 bdCol = isSelected ? IM_COL32(72, 236, 255, 255)
                                : (hov ? IM_COL32(252, 218, 110, 255) : IM_COL32(138, 110, 58, 205));
                    cdl->AddRect(c0, c1, bdCol, 5.5f, 0, (isSelected || hov) ? 1.8f : 1.2f);

                    const float icSz = 50.0f;
                    ImVec2 ic0{c0.x + 8.0f, c0.y + (cardH - icSz) * 0.5f};
                    ImVec2 ic1{ic0.x + icSz, ic0.y + icSz};
                    cdl->AddRectFilled(ic0, ic1, IM_COL32(12, 10, 9, 250), 4.5f);
                    uint64_t pt = 0;
                    if (!bp.artIcon.empty()) pt = renderer.getHdUiTexture(bp.artIcon);
                    if (!pt) pt = renderer.getHdPortraitTexture(bp.modelKind.empty() ? std::string_view("tower") : std::string_view(bp.modelKind));
                    if (pt) {
                        cdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(pt)),
                                             {ic0.x + 2.0f, ic0.y + 2.0f}, {ic1.x - 2.0f, ic1.y - 2.0f},
                                             {0, 0}, {1, 1}, canBuild ? IM_COL32_WHITE : IM_COL32(155, 150, 145, 185), 3.5f);
                    }
                    cdl->AddRect(ic0, ic1, isSelected ? IM_COL32(72, 236, 255, 255) : IM_COL32(204, 162, 76, 235), 4.5f, 0, 1.6f);

                    const float tx = ic1.x + 9.0f;
                    cdl->PushClipRect({tx, c0.y + 4.0f}, {c1.x - 6.0f, c1.y - 4.0f}, true);
                    cdl->AddText({tx, c0.y + 7.0f}, isSelected ? IM_COL32(108, 242, 255, 255) : IM_COL32(255, 224, 118, 255), dispName.c_str());
                    cdl->AddText({tx, c0.y + 28.0f}, IM_COL32(194, 184, 158, 220), roleDesc.c_str());

                    std::string costStr = (bp.lumberCost > 0)
                        ? std::format("{}金 {}木", bp.goldCost, bp.lumberCost)
                        : std::format("{}金", bp.goldCost);
                    cdl->AddText({tx, c0.y + 52.0f}, affordable ? IM_COL32(255, 218, 78, 255) : IM_COL32(245, 86, 76, 245), costStr.c_str());

                    const char* pillTxt = isSelected ? "选址中" : (!prereqMet ? "科技未解锁" : (workers.empty() ? "缺农民" : (affordable ? "选址建造" : "资源不足")));
                    ImVec2 psz = ImGui::CalcTextSize(pillTxt);
                    ImVec2 pp0{c1.x - psz.x - 16.0f, c0.y + 49.0f};
                    ImVec2 pp1{c1.x - 7.0f, c0.y + 69.0f};
                    ImU32 pBg = isSelected ? IM_COL32(26, 128, 156, 245)
                              : (canBuild ? (hov ? IM_COL32(188, 132, 28, 245) : IM_COL32(132, 88, 20, 235))
                                          : IM_COL32(42, 36, 32, 210));
                    ImU32 pBd = isSelected ? IM_COL32(102, 242, 255, 255)
                              : (canBuild ? IM_COL32(248, 208, 92, 250) : IM_COL32(96, 84, 66, 165));
                    cdl->AddRectFilled(pp0, pp1, pBg, 4.0f);
                    cdl->AddRect(pp0, pp1, pBd, 4.0f, 0, 1.1f);
                    cdl->AddText({pp0.x + 4.5f, pp0.y + 2.0f},
                                 (isSelected || canBuild) ? IM_COL32(255, 248, 224, 255) : IM_COL32(158, 148, 134, 210), pillTxt);
                    cdl->PopClipRect();

                    if (clicked && canBuild) {
                        inOutPendingBuildProto = isSelected ? std::string{} : bp.idStr;
                        audio.playSfx("sfx.click", 0.78f);
                    }
                    if (hov) {
                        ImGui::BeginTooltip();
                        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "%s", dispName.c_str());
                        ImGui::Separator();
                        ImGui::BulletText("耐久生命: %.0f  |  护甲: %.0f  |  建造耗时: %.1fs", bp.maxHp, bp.armor, bp.buildTimeSec);
                        if (bp.foodProvided > 0) ImGui::BulletText("提供人口上限: +%d", bp.foodProvided);
                        if (bp.attackDamage > 0.01f) {
                            ImGui::BulletText("防御攻击: %.0f  |  射程: %.1f 码  |  冷却: %.2fs", bp.attackDamage, bp.attackRange, bp.attackCooldown);
                        }
                        ImGui::BulletText("造价: %d 金币 / %d 木材", bp.goldCost, bp.lumberCost);
                        if (!bp.requiresBuildings.empty()) {
                            ImGui::BulletText("前置建筑: %s", [&] {
                                std::string s;
                                for (const auto& r : bp.requiresBuildings) s += (s.empty() ? "" : ", ") + r;
                                return s;
                            }().c_str());
                        }
                        if (!bp.requiresUpgrades.empty()) {
                            ImGui::BulletText("前置科技: %s", [&] {
                                std::string s;
                                for (const auto& r : bp.requiresUpgrades) s += (s.empty() ? "" : ", ") + r;
                                return s;
                            }().c_str());
                        }
                        if (!prereqMet) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.32f, 1.0f), "科技树条件未满足，暂不可建造");
                        ImGui::EndTooltip();
                    }
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
        ImGui::EndChild();
    }
    // =========================================================================
    // TAB 1: BARRACKS & ARMY PRODUCTION
    // =========================================================================
    else if (state.activeTab == 1) {
        if (prodBuildings.empty()) {
            ImVec2 p0 = ImGui::GetCursorScreenPos();
            DrawRtsOrnateFrame(wdl, p0, {p0.x + bodyW, p0.y + 92.0f}, 6.0f, false);
            ImGui::SetCursorScreenPos({p0.x + 18.0f, p0.y + 20.0f});
            ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.32f, 1.0f), "当前基地中暂无可训练单位的兵营或城镇大厅。");
            ImGui::SetCursorScreenPos({p0.x + 18.0f, p0.y + 46.0f});
            ImGui::TextDisabled("请先在「基地建造与农民」页签中建造兵营或主城，再返回此处征召军团。");
        } else {
            if (state.selectedBuildingIdx < 0 || state.selectedBuildingIdx >= static_cast<int>(prodBuildings.size())) {
                state.selectedBuildingIdx = 0;
            }
            const float leftW = std::floor(bodyW * 0.34f);
            const float rightW = std::max(360.0f, bodyW - leftW - 10.0f);

            // Left: Production Building Selector
            ImGui::BeginChild("WowRtsProdBlds", ImVec2(leftW, bodyH), false, ImGuiWindowFlags_NoScrollbar);
            {
                ImDrawList* ldl = ImGui::GetWindowDrawList();
                ImVec2 lp0 = ImGui::GetWindowPos();
                ImVec2 lp1{lp0.x + leftW, lp0.y + bodyH};
                DrawRtsOrnateFrame(ldl, lp0, lp1, 6.0f, false);

                ImGui::SetCursorScreenPos({lp0.x + 12.0f, lp0.y + 9.0f});
                ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.34f, 1.0f), "军事与生产建筑 (%zu)", prodBuildings.size());
                ldl->AddLine({lp0.x + 10.0f, lp0.y + 32.0f}, {lp1.x - 10.0f, lp0.y + 32.0f}, IM_COL32(174, 138, 66, 145), 1.1f);

                ImGui::SetCursorScreenPos({lp0.x + 8.0f, lp0.y + 38.0f});
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
                ImGui::BeginChild("WowRtsProdBldsScroll", ImVec2(leftW - 16.0f, std::max(180.0f, bodyH - 46.0f)), false);
                {
                    ImDrawList* cdl = ImGui::GetWindowDrawList();
                    const float cw = ImGui::GetContentRegionAvail().x;
                    const float ch = 60.0f;
                    for (int pi = 0; pi < static_cast<int>(prodBuildings.size()); ++pi) {
                        EntityHandle bh = prodBuildings[static_cast<std::size_t>(pi)];
                        auto bv = sim.inspectUnit(bh);
                        if (!bv) continue;
                        const auto* bp = sim.objectDB().getUnitById(ProtoId(bv->protoId));
                        bool sel = (pi == state.selectedBuildingIdx);

                        ImGui::PushID(6700 + pi);
                        ImVec2 c0 = ImGui::GetCursorScreenPos();
                        ImVec2 c1{c0.x + cw, c0.y + ch};
                        if (ImGui::InvisibleButton("##prodSel", ImVec2(cw, ch))) {
                            state.selectedBuildingIdx = pi;
                            audio.playSfx("sfx.click", 0.6f);
                        }
                        bool hov = ImGui::IsItemHovered();
                        ImGui::PopID();

                        cdl->AddRectFilledMultiColor(c0, c1,
                                                     sel ? IM_COL32(62, 46, 20, 240) : (hov ? IM_COL32(42, 34, 24, 236) : IM_COL32(22, 18, 16, 230)),
                                                     sel ? IM_COL32(62, 46, 20, 240) : (hov ? IM_COL32(42, 34, 24, 236) : IM_COL32(22, 18, 16, 230)),
                                                     sel ? IM_COL32(36, 26, 12, 248) : IM_COL32(14, 12, 11, 242),
                                                     sel ? IM_COL32(36, 26, 12, 248) : IM_COL32(14, 12, 11, 242));
                        cdl->AddRect(c0, c1, sel ? IM_COL32(252, 214, 92, 255) : IM_COL32(118, 94, 52, 180), 5.0f, 0, sel ? 1.8f : 1.15f);

                        const float icSz = 42.0f;
                        ImVec2 ic0{c0.x + 8.0f, c0.y + (ch - icSz) * 0.5f};
                        ImVec2 ic1{ic0.x + icSz, ic0.y + icSz};
                        uint64_t pt = 0;
                        if (bp && !bp->artIcon.empty()) pt = renderer.getHdUiTexture(bp->artIcon);
                        if (!pt) pt = renderer.getHdPortraitTexture(bp && !bp->modelKind.empty() ? std::string_view(bp->modelKind) : std::string_view("barracks"));
                        cdl->AddRectFilled(ic0, ic1, IM_COL32(12, 10, 9, 248), 4.0f);
                        if (pt) {
                            cdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(pt)),
                                                 {ic0.x + 1.5f, ic0.y + 1.5f}, {ic1.x - 1.5f, ic1.y - 1.5f},
                                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 3.0f);
                        }
                        cdl->AddRect(ic0, ic1, IM_COL32(204, 162, 76, 240), 4.0f, 0, 1.4f);

                        const float tx = ic1.x + 9.0f;
                        cdl->AddText({tx, c0.y + 8.0f}, sel ? IM_COL32(255, 224, 96, 255) : IM_COL32(246, 238, 216, 255), bv->displayName.c_str());
                        std::string sub = std::format("可征召 {} 类兵种 · 耐久 {:.0f}/{:.0f}",
                                                      bp ? bp->trainUnits.size() : std::size_t{0}, bv->hp, bv->maxHp);
                        cdl->AddText({tx, c0.y + 31.0f}, IM_COL32(188, 178, 152, 215), sub.c_str());
                        ImGui::Dummy(ImVec2(0.0f, 3.0f));
                    }
                }
                ImGui::EndChild();
                ImGui::PopStyleColor();
            }
            ImGui::EndChild();

            ImGui::SameLine(0.0f, 10.0f);

            // Right: Trainable Units Grid for Selected Building
            EntityHandle activeBldH = prodBuildings[static_cast<std::size_t>(state.selectedBuildingIdx)];
            auto activeBv = sim.inspectUnit(activeBldH);
            const BakedUnitProto* activeBp = activeBv ? sim.objectDB().getUnitById(ProtoId(activeBv->protoId)) : nullptr;

            ImGui::BeginChild("WowRtsTrainPane", ImVec2(rightW, bodyH), false, ImGuiWindowFlags_NoScrollbar);
            {
                ImDrawList* rdl = ImGui::GetWindowDrawList();
                ImVec2 rp0 = ImGui::GetWindowPos();
                ImVec2 rp1{rp0.x + rightW, rp0.y + bodyH};
                DrawRtsOrnateFrame(rdl, rp0, rp1, 6.0f, false);

                ImGui::SetCursorScreenPos({rp0.x + 12.0f, rp0.y + 9.0f});
                ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.34f, 1.0f), "⚔ %s · 部队征召名单",
                                   activeBv ? activeBv->displayName.c_str() : "兵营");
                rdl->AddLine({rp0.x + 10.0f, rp0.y + 32.0f}, {rp1.x - 10.0f, rp0.y + 32.0f}, IM_COL32(174, 138, 66, 145), 1.1f);

                ImGui::SetCursorScreenPos({rp0.x + 10.0f, rp0.y + 40.0f});
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
                ImGui::BeginChild("WowRtsTrainCardsScroll", ImVec2(rightW - 20.0f, std::max(180.0f, bodyH - 50.0f)), false);
                {
                    if (activeBp) {
                        ImDrawList* cdl = ImGui::GetWindowDrawList();
                        const float cw = ImGui::GetContentRegionAvail().x;
                        const float ch = 82.0f;
                        for (int ti = 0; ti < static_cast<int>(activeBp->trainUnits.size()); ++ti) {
                            const auto* tp = sim.objectDB().getUnitById(ProtoId(activeBp->trainUnits[static_cast<std::size_t>(ti)]));
                            if (!tp) continue;
                            std::string uName = sim.objectDB().stringTable().lookup(tp->nameKey);
                            bool hasRes = (gold >= tp->goldCost && lumber >= tp->lumberCost);
                            bool hasFood = (foodUsed + tp->foodCost <= foodCap);
                            bool prereqMet = sim.unitRequirementsMet(pid, tp->idStr);
                            bool canTrain = hasRes && hasFood && prereqMet;

                            ImGui::PushID(6900 + ti);
                            ImVec2 c0 = ImGui::GetCursorScreenPos();
                            ImVec2 c1{c0.x + cw, c0.y + ch};
                            bool clicked = ImGui::InvisibleButton("##trainCard", ImVec2(cw, ch));
                            bool hov = ImGui::IsItemHovered();
                            ImGui::PopID();

                            cdl->AddRectFilledMultiColor(c0, c1,
                                                         hov ? IM_COL32(44, 34, 24, 244) : IM_COL32(24, 20, 17, 238),
                                                         hov ? IM_COL32(44, 34, 24, 244) : IM_COL32(24, 20, 17, 238),
                                                         hov ? IM_COL32(28, 21, 15, 248) : IM_COL32(15, 13, 12, 245),
                                                         hov ? IM_COL32(28, 21, 15, 248) : IM_COL32(15, 13, 12, 245));
                            cdl->AddRect(c0, c1, hov ? IM_COL32(252, 218, 110, 255) : IM_COL32(138, 110, 58, 205), 5.5f, 0, hov ? 1.8f : 1.2f);

                            const float icSz = 56.0f;
                            ImVec2 ic0{c0.x + 10.0f, c0.y + (ch - icSz) * 0.5f};
                            ImVec2 ic1{ic0.x + icSz, ic0.y + icSz};
                            cdl->AddRectFilled(ic0, ic1, IM_COL32(12, 10, 9, 250), 5.0f);
                            uint64_t pt = 0;
                            if (!tp->artIcon.empty()) pt = renderer.getHdUiTexture(tp->artIcon);
                            if (!pt) pt = renderer.getHdPortraitTexture(tp->modelKind.empty() ? std::string_view("footman") : std::string_view(tp->modelKind));
                            if (pt) {
                                cdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(pt)),
                                                     {ic0.x + 2.0f, ic0.y + 2.0f}, {ic1.x - 2.0f, ic1.y - 2.0f},
                                                     {0, 0}, {1, 1}, canTrain ? IM_COL32_WHITE : IM_COL32(155, 150, 145, 190), 4.0f);
                            }
                            cdl->AddRect(ic0, ic1, IM_COL32(214, 172, 78, 245), 5.0f, 0, 1.6f);

                            const float tx = ic1.x + 12.0f;
                            cdl->AddText({tx, c0.y + 9.0f}, IM_COL32(255, 224, 118, 255), uName.c_str());
                            std::string statLine = std::format("生命 {:.0f} · 攻击 {:.0f} · 护甲 {:.0f} · 耗时 {:.1f}s",
                                                               tp->maxHp, tp->attackDamage, tp->armor, tp->buildTimeSec);
                            cdl->AddText({tx, c0.y + 31.0f}, IM_COL32(198, 188, 162, 225), statLine.c_str());

                            std::string costLine = std::format("造价: {}金  {}木  ·  占人口 {}",
                                                               tp->goldCost, tp->lumberCost, tp->foodCost);
                            cdl->AddText({tx, c0.y + 54.0f},
                                         canTrain ? IM_COL32(255, 218, 82, 255) : IM_COL32(245, 92, 78, 245),
                                         costLine.c_str());

                            const char* btnTxt = !prereqMet ? "科技未解锁" : (!hasFood ? "人口已满" : (!hasRes ? "资源不足" : "✦ 加入训练队列"));
                            ImVec2 bsz = ImGui::CalcTextSize(btnTxt);
                            ImVec2 bp0{c1.x - bsz.x - 24.0f, c0.y + (ch - 30.0f) * 0.5f};
                            ImVec2 bp1{c1.x - 10.0f, bp0.y + 30.0f};
                            cdl->AddRectFilled(bp0, bp1,
                                               canTrain ? (hov ? IM_COL32(192, 136, 28, 248) : IM_COL32(138, 92, 20, 238))
                                                        : IM_COL32(44, 38, 34, 215), 4.5f);
                            cdl->AddRect(bp0, bp1,
                                         canTrain ? IM_COL32(252, 212, 92, 255) : IM_COL32(96, 84, 66, 170), 4.5f, 0, 1.3f);
                            cdl->AddText({bp0.x + 10.0f, bp0.y + 6.0f},
                                         canTrain ? IM_COL32(255, 248, 224, 255) : IM_COL32(158, 148, 134, 210), btnTxt);

                            if (clicked && canTrain) {
                                SimCommand cmd;
                                cmd.tick = sim.currentTick();
                                cmd.kind = SimCommandKind::TrainUnit;
                                cmd.units = {activeBldH};
                                cmd.protoOrAbilityId = tp->idStr;
                                sim.submitCommand(std::move(cmd));
                                audio.playSfx("sfx.click", 0.8f);
                            }
                            ImGui::Dummy(ImVec2(0.0f, 5.0f));
                        }
                    }
                }
                ImGui::EndChild();
                ImGui::PopStyleColor();
            }
            ImGui::EndChild();
        }
    }
    // =========================================================================
    // TAB 2: IMPERIAL TECH TREE UPGRADES
    // =========================================================================
    else {
        ImGui::BeginChild("WowRtsTechPane", ImVec2(bodyW, bodyH), false, ImGuiWindowFlags_NoScrollbar);
        {
            ImDrawList* tdl = ImGui::GetWindowDrawList();
            ImVec2 tp0 = ImGui::GetWindowPos();
            ImVec2 tp1{tp0.x + bodyW, tp0.y + bodyH};
            DrawRtsOrnateFrame(tdl, tp0, tp1, 6.0f, false);

            ImGui::SetCursorScreenPos({tp0.x + 14.0f, tp0.y + 10.0f});
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "❖ 帝国军械与奥术科技树 (研习后立即永久强化全军存活与后续部队)");
            tdl->AddLine({tp0.x + 12.0f, tp0.y + 34.0f}, {tp1.x - 12.0f, tp0.y + 34.0f}, IM_COL32(174, 138, 66, 150), 1.1f);

            ImGui::SetCursorScreenPos({tp0.x + 12.0f, tp0.y + 42.0f});
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
            ImGui::BeginChild("WowRtsTechCardsScroll", ImVec2(bodyW - 24.0f, std::max(200.0f, bodyH - 52.0f)), false);
            {
                if (upgrades.empty()) {
                    ImGui::TextDisabled("当前地图未配置可研习科技原型。");
                } else {
                    ImDrawList* cdl = ImGui::GetWindowDrawList();
                    const float availW = ImGui::GetContentRegionAvail().x;
                    const int cols = (upgrades.size() >= 3) ? 3 : std::max<int>(1, static_cast<int>(upgrades.size()));
                    const float gap = 10.0f;
                    const float cardW = std::floor((availW - gap * (cols - 1)) / cols);
                    const float cardH = 224.0f;

                    for (int ui = 0; ui < static_cast<int>(upgrades.size()); ++ui) {
                        const BakedUpgradeProto& up = upgrades[static_cast<std::size_t>(ui)];
                        if (ui % cols != 0) ImGui::SameLine(0.0f, gap);

                        const int32_t lv = sim.getUpgradeLevel(pid, up.idStr);
                        const int32_t maxLv = std::max(1, up.maxLevel);
                        const bool isMax = (lv >= maxLv);
                        const bool prereqMet = sim.upgradeRequirementsMet(pid, up.idStr);
                        const int32_t gc = up.goldCost + lv * 60;
                        const int32_t lc = up.lumberCost + lv * 30;
                        const bool affordable = (!isMax && prereqMet && gold >= gc && lumber >= lc);
                        const ImU32 accent = UpgradeAccentColor(up);
                        std::string uName = sim.objectDB().stringTable().lookup(up.nameKey);

                        ImGui::PushID(7100 + ui);
                        ImVec2 c0 = ImGui::GetCursorScreenPos();
                        ImVec2 c1{c0.x + cardW, c0.y + cardH};
                        bool clicked = ImGui::InvisibleButton("##techCard", ImVec2(cardW, cardH));
                        bool hov = ImGui::IsItemHovered();
                        ImGui::PopID();

                        if (affordable) {
                            float pulse = 0.50f + 0.50f * std::sin(animTimeSec * 3.6f + static_cast<float>(ui));
                            cdl->AddRect({c0.x - 1.5f, c0.y - 1.5f}, {c1.x + 1.5f, c1.y + 1.5f},
                                         IM_COL32(255, 212, 74, static_cast<int>(60.0f + 95.0f * pulse)), 7.0f, 0, 2.0f);
                        }
                        cdl->AddRectFilledMultiColor(c0, c1,
                                                     isMax ? IM_COL32(26, 42, 24, 242) : (hov ? IM_COL32(44, 34, 22, 244) : IM_COL32(25, 20, 17, 240)),
                                                     isMax ? IM_COL32(26, 42, 24, 242) : (hov ? IM_COL32(44, 34, 22, 244) : IM_COL32(25, 20, 17, 240)),
                                                     isMax ? IM_COL32(15, 24, 14, 248) : IM_COL32(14, 12, 11, 246),
                                                     isMax ? IM_COL32(15, 24, 14, 248) : IM_COL32(14, 12, 11, 246));
                        cdl->AddRect(c0, c1,
                                     isMax ? IM_COL32(92, 232, 112, 245) : (hov ? IM_COL32(252, 218, 110, 255) : accent),
                                     6.0f, 0, (hov || isMax) ? 1.8f : 1.3f);

                        // Top Centered Medallion Icon (52x52)
                        const float icSz = 52.0f;
                        ImVec2 ic0{c0.x + (cardW - icSz) * 0.5f, c0.y + 14.0f};
                        ImVec2 ic1{ic0.x + icSz, ic0.y + icSz};
                        cdl->AddRectFilled(ic0, ic1, IM_COL32(12, 10, 9, 250), 6.0f);
                        auto tex = renderer.getHdUiTexture(UpgradeIconPath(up));
                        if (tex) {
                            cdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                                                 {ic0.x + 2.0f, ic0.y + 2.0f}, {ic1.x - 2.0f, ic1.y - 2.0f},
                                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 5.0f);
                        }
                        cdl->AddRect(ic0, ic1, isMax ? IM_COL32(92, 238, 112, 255) : accent, 6.0f, 0, 1.8f);

                        // Title
                        ImVec2 nsz = ImGui::CalcTextSize(uName.c_str());
                        cdl->AddText({c0.x + (cardW - nsz.x) * 0.5f, ic1.y + 8.0f},
                                     isMax ? IM_COL32(118, 248, 134, 255) : IM_COL32(255, 232, 136, 255), uName.c_str());

                        // Tier Pips Progress Bar
                        const float pipY = ic1.y + 32.0f;
                        const float pipW = cardW - 28.0f;
                        std::string lvTxt = std::format("研习阶级  Lv.{} / {}", lv, maxLv);
                        DrawRtsGlossyBar(cdl, {c0.x + 14.0f, pipY}, {c0.x + 14.0f + pipW, pipY + 18.0f},
                                         static_cast<float>(lv) / static_cast<float>(maxLv),
                                         isMax ? IM_COL32(62, 214, 88, 255) : IM_COL32(226, 172, 52, 255),
                                         isMax ? IM_COL32(28, 128, 46, 255) : IM_COL32(142, 96, 20, 255),
                                         lvTxt.c_str());

                        // Current & Next Level Effect Lines
                        std::string curBonus = std::format("当前: {}", FormatUpgradeBonus(up, lv));
                        std::string nxtBonus = isMax ? "已达帝国最高科技阶位"
                                                     : std::format("下级: {}", FormatUpgradeBonus(up, lv + 1));
                        cdl->PushClipRect({c0.x + 10.0f, pipY + 22.0f}, {c1.x - 10.0f, c1.y - 44.0f}, true);
                        cdl->AddText({c0.x + 14.0f, pipY + 26.0f}, IM_COL32(218, 210, 186, 235), curBonus.c_str());
                        cdl->AddText({c0.x + 14.0f, pipY + 46.0f},
                                     isMax ? IM_COL32(102, 236, 124, 235) : IM_COL32(108, 218, 255, 245), nxtBonus.c_str());
                        cdl->PopClipRect();

                        // Bottom Action Button Pill
                        ImVec2 bp0{c0.x + 14.0f, c1.y - 40.0f};
                        ImVec2 bp1{c1.x - 14.0f, c1.y - 11.0f};
                        std::string btnTxt = isMax ? "✓ 已达满级"
                                                   : (!prereqMet ? "前置科技/建筑未满足"
                                                                 : (affordable ? std::format("✦ 研习 ({}金 {}木)", gc, lc)
                                                                               : std::format("需 {}金 {}木", gc, lc)));
                        ImU32 pBg = isMax ? IM_COL32(28, 78, 36, 230)
                                  : (affordable ? (hov ? IM_COL32(194, 138, 28, 248) : IM_COL32(142, 96, 20, 240))
                                                : IM_COL32(44, 38, 34, 220));
                        ImU32 pBd = isMax ? IM_COL32(92, 232, 112, 240)
                                  : (affordable ? IM_COL32(252, 212, 92, 255) : IM_COL32(104, 88, 68, 175));
                        cdl->AddRectFilled(bp0, bp1, pBg, 5.0f);
                        cdl->AddRect(bp0, bp1, pBd, 5.0f, 0, 1.3f);
                        ImVec2 bsz = ImGui::CalcTextSize(btnTxt.c_str());
                        cdl->AddText({bp0.x + ((bp1.x - bp0.x) - bsz.x) * 0.5f, bp0.y + ((bp1.y - bp0.y) - bsz.y) * 0.5f},
                                     (isMax || affordable) ? IM_COL32(255, 248, 224, 255) : IM_COL32(168, 152, 134, 215),
                                     btnTxt.c_str());

                        if (clicked && affordable) {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            cmd.player = pid;
                            cmd.kind = SimCommandKind::ResearchUpgrade;
                            cmd.protoOrAbilityId = up.idStr;
                            sim.submitCommand(std::move(cmd));
                            audio.playSfx("sfx.levelup", 0.82f);
                        }
                    }
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
        ImGui::EndChild();
    }

    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

} // namespace wce
