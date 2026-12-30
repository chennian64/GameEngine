#include "WowUi/WowEnchanterWindow.hpp"
#include "WowUi/WowCharacterSheet.hpp"
#include "SimCore/ItemAffixes.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string>
#include <vector>

namespace wce {
namespace {

constexpr float kEnchanterInteractRange = 12.0f;

constexpr std::array<const char*, 7> kMaterialIds = {
    "item.mat.arcane_dust",
    "item.mat.magic_essence",
    "item.mat.void_crystal",
    "item.mat.nexus_core",
    "item.mat.gem_shard",
    "item.mat.radiant_gem",
    "item.mat.prismatic_gem"
};

ImVec4 RarityVec4(ItemRarity r) {
    const Color4 c = ItemRarityColor(r);
    return ImVec4(c.r, c.g, c.b, 1.0f);
}

ImU32 RarityU32(ItemRarity r, int alpha = 255) {
    const Color4 c = ItemRarityColor(r);
    return IM_COL32(static_cast<int>(c.r * 255.0f),
                    static_cast<int>(c.g * 255.0f),
                    static_cast<int>(c.b * 255.0f),
                    alpha);
}

std::string LookupStr(const BakedObjectDB& db, const std::string& key, const std::string& fallback) {
    if (key.empty()) return fallback;
    std::string s = db.stringTable().lookup(key);
    return (s.empty() || s == key) ? fallback : s;
}

const char* RuneTypeZh(const std::string& rt) {
    if (rt == "offense") return "进攻";
    if (rt == "defense") return "防御";
    if (rt == "utility") return "通用";
    if (rt == "prismatic") return "棱彩";
    return "宝石";
}

void DrawArcaneFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding = 6.0f, bool highlight = true) {
    dl->AddRectFilledMultiColor(p0, p1,
                                IM_COL32(28, 22, 34, 244), IM_COL32(28, 22, 34, 244),
                                IM_COL32(14, 11, 18, 250), IM_COL32(14, 11, 18, 250));
    dl->AddRect(p0, p1,
                highlight ? IM_COL32(186, 134, 232, 235) : IM_COL32(146, 114, 68, 210),
                rounding, 0, highlight ? 1.6f : 1.2f);
    dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f},
                IM_COL32(230, 198, 255, 42), std::max(0.0f, rounding - 1.0f), 0, 1.0f);
}

template <typename ProtoT>
std::string FormatStatSummary(const ProtoT& p) {
    std::string s;
    auto add = [&](const std::string& tok) {
        if (!s.empty()) s += "  ";
        s += tok;
    };
    if (p.bonusDamage > 0.01f) add(std::format("+{:.0f}伤害", p.bonusDamage));
    if (p.bonusAttackPower > 0.01f) add(std::format("+{:.0f}攻强", p.bonusAttackPower));
    if (p.bonusSpellDamage > 0.01f) add(std::format("+{:.0f}法强", p.bonusSpellDamage));
    if (p.bonusStr > 0.01f) add(std::format("+{:.0f}力量", p.bonusStr));
    if (p.bonusAgi > 0.01f) add(std::format("+{:.0f}敏捷", p.bonusAgi));
    if (p.bonusSta > 0.01f) add(std::format("+{:.0f}耐力", p.bonusSta));
    if (p.bonusSpi > 0.01f) add(std::format("+{:.0f}精神", p.bonusSpi));
    if (p.bonusHp > 0.01f) add(std::format("+{:.0f}生命", p.bonusHp));
    if (p.bonusArmor > 0.01f) add(std::format("+{:.0f}护甲", p.bonusArmor));
    if (p.bonusMagicResist > 0.001f) add(std::format("+{:.0f}%魔抗", p.bonusMagicResist * 100.0f));
    if (p.bonusAspdPct > 0.001f) add(std::format("+{:.0f}%攻速", p.bonusAspdPct * 100.0f));
    if (p.bonusHaste > 0.001f) add(std::format("+{:.0f}%全急速", p.bonusHaste * 100.0f));
    if (p.bonusMeleeHaste > 0.001f) add(std::format("+{:.0f}%近战急速", p.bonusMeleeHaste * 100.0f));
    if (p.bonusRangedHaste > 0.001f) add(std::format("+{:.0f}%远程急速", p.bonusRangedHaste * 100.0f));
    if (p.bonusSpellHaste > 0.001f) add(std::format("+{:.0f}%施法急速", p.bonusSpellHaste * 100.0f));
    if (p.bonusCrit > 0.001f) add(std::format("+{:.0f}%暴击", p.bonusCrit * 100.0f));
    if (p.bonusCritDamage > 0.001f) add(std::format("+{:.0f}%暴伤", p.bonusCritDamage * 100.0f));
    if (p.bonusDodge > 0.001f) add(std::format("+{:.0f}%闪避", p.bonusDodge * 100.0f));
    if (p.bonusHit > 0.001f) add(std::format("+{:.0f}%命中", p.bonusHit * 100.0f));
    if (p.bonusSpellHit > 0.001f) add(std::format("+{:.0f}%法术命中", p.bonusSpellHit * 100.0f));
    if (p.bonusWeaponSkill > 0) add(std::format("+{}武器技能", p.bonusWeaponSkill));
    if (p.onHitLifesteal > 0.01f) add(std::format("命中吸血+{:.0f}", p.onHitLifesteal));
    if (!p.onHitBuffStr.empty()) add("命中触发特效");
    if (!p.procSelfBuffStr.empty()) add(std::format("{:.0f}%触发强化", (p.procChance > 0.0f ? p.procChance : 1.0f) * 100.0f));
    return s;
}

void DrawMaterialCostInline(const SimWorld& sim,
                            EntityHandle heroHandle,
                            int32_t playerGold,
                            const std::vector<MaterialCostEntry>& mats,
                            int32_t goldCost) {
    const auto& db = sim.objectDB();
    bool first = true;
    for (const auto& m : mats) {
        if (!first) ImGui::SameLine(0.0f, 10.0f);
        first = false;
        const auto* ip = db.getItemById(ProtoId(m.itemId));
        const std::string name = ip ? LookupStr(db, ip->nameKey, ip->idStr) : m.itemId;
        const int32_t have = heroHandle.valid() ? sim.countItem(heroHandle, m.itemId) : 0;
        const bool ok = have >= m.count;
        ImGui::TextColored(ok ? ImVec4(0.42f, 0.94f, 0.52f, 1.0f) : ImVec4(1.0f, 0.36f, 0.32f, 1.0f),
                           "%s %d/%d", name.c_str(), have, m.count);
    }
    if (goldCost > 0) {
        if (!first) ImGui::SameLine(0.0f, 10.0f);
        const bool okGold = playerGold >= goldCost;
        ImGui::TextColored(okGold ? ImVec4(1.0f, 0.85f, 0.30f, 1.0f) : ImVec4(1.0f, 0.36f, 0.32f, 1.0f),
                           "%d 金币", goldCost);
    }
}

} // namespace

void DrawWowEnchanterWindow(bool* pOpen,
                            WowEnchanterWindowState& state,
                            const UnitInspectorView* hero,
                            EntityHandle heroHandle,
                            SimWorld& sim,
                            SceneRenderer& renderer,
                            AudioEngine& audio,
                            float animTimeSec) {
    if (!pOpen || !*pOpen) return;
    (void)animTimeSec;

    ImGui::SetNextWindowSize(ImVec2(920.0f, 620.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(780.0f, 520.0f), ImVec2(1280.0f, 860.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.062f, 0.052f, 0.075f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.72f, 0.50f, 0.90f, 0.92f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.8f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));

    if (!ImGui::Begin("✦ 附魔商人 — 装备分解 · 附魔工坊 · 宝石镶嵌 · 词缀洗练 [Shift+E]", pOpen, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    ImDrawList* wdl = ImGui::GetWindowDrawList();
    const auto npcs = sim.allEnchanterNpcs();
    const bool hasHero = (hero != nullptr && hero->isHero && heroHandle.valid());
    const int32_t ownerPlayer = (hero != nullptr && hero->owner > 0) ? hero->owner : 1;
    const int32_t playerGold = sim.getGold(ownerPlayer);

    if (npcs.empty()) {
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        DrawArcaneFrame(wdl, p0, {p0.x + w, p0.y + 84.0f}, 6.0f, true);
        ImGui::SetCursorScreenPos({p0.x + 16.0f, p0.y + 18.0f});
        ImGui::TextColored(ImVec4(0.84f, 0.66f, 1.0f, 1.0f), "当前地图中暂无附魔商人 NPC。");
        ImGui::SetCursorScreenPos({p0.x + 16.0f, p0.y + 44.0f});
        ImGui::TextDisabled("可在编辑器中放置 unit.npc.enchanter（附魔商人），即可分解装备并消耗材料附魔或镶嵌宝石。");
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    if (!state.activeNpcChosen || state.activeNpcIdx < 0 || state.activeNpcIdx >= static_cast<int>(npcs.size())) {
        // 首次打开：自动选择离英雄最近的附魔商人（而不是固定列表第 0 个，避免跨半张地图跑错柜台）。
        int bestIdx = 0;
        if (hasHero) {
            float bestD2 = 1e30f;
            for (int ni = 0; ni < static_cast<int>(npcs.size()); ++ni) {
                auto nv = sim.inspectUnit(npcs[static_cast<std::size_t>(ni)]);
                if (!nv) continue;
                const float d2 = Vec2::distanceSq(hero->pos, nv->pos);
                if (d2 < bestD2) { bestD2 = d2; bestIdx = ni; }
            }
        }
        state.activeNpcIdx = bestIdx;
        state.activeNpcChosen = true;
    }
    // 同名附魔商人按名字合并为一个标签（多个城镇的附魔商人不再重复刷一排）；
    // 选中标签时自动取离英雄最近的一位。
    struct EnchGroup {
        std::string name;
        std::vector<int> members;
    };
    std::vector<EnchGroup> enchGroups;
    for (int ni = 0; ni < static_cast<int>(npcs.size()); ++ni) {
        auto nv = sim.inspectUnit(npcs[static_cast<std::size_t>(ni)]);
        std::string name = nv ? nv->displayName : std::string("附魔商人");
        auto it = std::find_if(enchGroups.begin(), enchGroups.end(),
                               [&](const EnchGroup& g) { return g.name == name; });
        if (it == enchGroups.end()) enchGroups.push_back({std::move(name), {ni}});
        else it->members.push_back(ni);
    }
    auto nearestEnchInGroup = [&](const std::vector<int>& members) -> int {
        if (members.empty()) return 0;
        if (!hasHero) return members.front();
        int best = members.front();
        float bestD2 = 1e30f;
        for (int ni : members) {
            auto nv = sim.inspectUnit(npcs[static_cast<std::size_t>(ni)]);
            if (!nv) continue;
            const float d2 = Vec2::distanceSq(hero->pos, nv->pos);
            if (d2 < bestD2) { bestD2 = d2; best = ni; }
        }
        return best;
    };
    // Prefer nearest enchanter when current selection is stale
    EntityHandle npcH = npcs[static_cast<std::size_t>(state.activeNpcIdx)];
    auto npcView = sim.inspectUnit(npcH);
    if (!npcView) {
        ImGui::TextDisabled("无法读取附魔商人信息。");
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    const float dist = hasHero ? Vec2::distance(hero->pos, npcView->pos) : 999.0f;
    const bool inRange = hasHero && (dist <= kEnchanterInteractRange);

    // =========================================================================
    // 1. TOP BANNER: Portrait + NPC Selector + Distance / Auto-Walk + Gold
    // =========================================================================
    {
        ImVec2 h0 = ImGui::GetCursorScreenPos();
        float hw = ImGui::GetContentRegionAvail().x;
        float hh = 64.0f;
        ImVec2 h1{h0.x + hw, h0.y + hh};
        DrawArcaneFrame(wdl, h0, h1, 6.0f, true);

        ImVec2 medC{h0.x + 32.0f, h0.y + hh * 0.5f};
        wdl->AddCircleFilled(medC, 23.0f, IM_COL32(20, 14, 28, 250), 28);
        std::string npcModel = !npcView->modelKind.empty() ? npcView->modelKind : "quest_elder";
        if (auto portTex = renderer.getHdPortraitTexture(npcModel)) {
            wdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(portTex)),
                                 {medC.x - 20.0f, medC.y - 20.0f}, {medC.x + 20.0f, medC.y + 20.0f},
                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 20.0f);
        }
        wdl->AddCircle(medC, 23.0f, IM_COL32(198, 138, 252, 255), 28, 2.2f);

        // NPC switcher pills (one pill per enchanter name; nearest branch selected automatically)
        ImGui::SetCursorScreenPos({h0.x + 64.0f, h0.y + 8.0f});
        for (int gi = 0; gi < static_cast<int>(enchGroups.size()); ++gi) {
            if (gi > 0) ImGui::SameLine(0.0f, 6.0f);
            const auto& group = enchGroups[static_cast<std::size_t>(gi)];
            bool sel = std::find(group.members.begin(), group.members.end(), state.activeNpcIdx) != group.members.end();
            std::string lbl = std::format("✦ {}##wenchg{}", group.name, gi);
            ImGui::PushStyleColor(ImGuiCol_Button, sel ? ImVec4(0.48f, 0.22f, 0.68f, 0.98f) : ImVec4(0.18f, 0.14f, 0.22f, 0.92f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, sel ? ImVec4(0.60f, 0.30f, 0.82f, 1.0f) : ImVec4(0.30f, 0.20f, 0.40f, 0.96f));
            if (ImGui::SmallButton(lbl.c_str())) {
                const int pick = nearestEnchInGroup(group.members);
                state.activeNpcIdx = pick;
                state.activeNpcChosen = true;
                audio.playSfx("sfx.click", 0.6f);
                if (hasHero) {
                    if (auto pv = sim.inspectUnit(npcs[static_cast<std::size_t>(pick)])) {
                        sim.approachMerchant(heroHandle, pv->pos, kEnchanterInteractRange);
                    }
                }
            }
            if (ImGui::IsItemHovered() && group.members.size() > 1) {
                ImGui::SetTooltip("%s\n当前地图共有 %d 位，已自动选择离英雄最近的一位；点击可直接前往",
                                  group.name.c_str(), static_cast<int>(group.members.size()));
            }
            ImGui::PopStyleColor(2);
        }

        // Gold badge on top-right
        std::string goldText = std::format("金币: {}", playerGold);
        ImVec2 gts = ImGui::CalcTextSize(goldText.c_str());
        wdl->AddText({h1.x - gts.x - 14.0f, h0.y + 10.0f}, IM_COL32(255, 218, 86, 255), goldText.c_str());

        // Range status + auto-walk
        ImGui::SetCursorScreenPos({h0.x + 64.0f, h0.y + 35.0f});
        if (!hasHero) {
            ImGui::TextColored(ImVec4(1.0f, 0.54f, 0.30f, 1.0f), "请先在战场左键选中一名己方英雄以使用附魔商人服务");
        } else if (inRange) {
            ImGui::TextColored(ImVec4(0.34f, 0.96f, 0.52f, 1.0f),
                               "✓ 已进入交互范围 (%.1f / %.1f 码) · 分解装备获取材料后即可附魔或镶嵌宝石",
                               dist, kEnchanterInteractRange);
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.66f, 0.28f, 1.0f), "距离过远 (%.1f / %.1f 码)", dist, kEnchanterInteractRange);
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.40f, 0.24f, 0.66f, 0.96f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.54f, 0.34f, 0.84f, 1.0f));
            if (ImGui::SmallButton("✦ 前往附魔商人##goEnch")) {
                // 走向交互范围内的最近可行走点，避免目标点位于 NPC 碰撞体内导致寻路为空、原地不动。
                sim.approachMerchant(heroHandle, npcView->pos, kEnchanterInteractRange);
                audio.playSfx("sfx.click", 0.75f);
            }
            ImGui::PopStyleColor(2);
        }

        ImGui::SetCursorScreenPos({h0.x, h1.y + 6.0f});
    }

    // =========================================================================
    // 2. MATERIAL POUCH STRIP (Current counts of all 7 enchant & gem materials)
    // =========================================================================
    {
        ImVec2 m0 = ImGui::GetCursorScreenPos();
        float mw = ImGui::GetContentRegionAvail().x;
        float mh = 34.0f;
        ImVec2 m1{m0.x + mw, m0.y + mh};
        DrawArcaneFrame(wdl, m0, m1, 5.0f, false);

        ImGui::SetCursorScreenPos({m0.x + 10.0f, m0.y + 8.0f});
        ImGui::TextColored(ImVec4(0.84f, 0.74f, 0.98f, 1.0f), "材料库:");
        for (const char* matId : kMaterialIds) {
            ImGui::SameLine(0.0f, 10.0f);
            const auto* ip = sim.objectDB().getItemById(ProtoId(matId));
            const std::string name = ip ? LookupStr(sim.objectDB(), ip->nameKey, ip->idStr) : std::string(matId);
            const int32_t cnt = hasHero ? sim.countItem(heroHandle, matId) : 0;
            ImVec4 col = ip ? RarityVec4(ip->rarity) : ImVec4(0.85f, 0.85f, 0.85f, 1.0f);
            if (cnt == 0) col.w = 0.45f;
            ImGui::TextColored(col, "%s×%d", name.c_str(), cnt);
        }
        ImGui::SetCursorScreenPos({m0.x, m1.y + 8.0f});
    }

    if (!hasHero) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    // =========================================================================
    // 3. THREE SERVICE TABS: 装备分解 | 装备附魔 | 宝石镶嵌
    // =========================================================================
    if (ImGui::BeginTabBar("WowEnchanterTabs")) {

        // ---------------------------------------------------------------------
        // TAB 0: 装备分解 (Gear -> Enchant + Gem Materials)
        // ---------------------------------------------------------------------
        if (ImGui::BeginTabItem("✦ 装备分解 (产出附魔与宝石材料)##tab_salvage")) {
            state.activeTab = 0;

            // Batch salvage toolbar
            ImGui::TextColored(ImVec4(0.84f, 0.76f, 0.98f, 1.0f), "快捷批量分解:");
            ImGui::SameLine(0.0f, 8.0f);
            static constexpr const char* kBatchLabels[3] = {"普通 (白装)", "优秀以下 (白+绿)", "稀有以下 (白+绿+蓝)"};
            ImGui::SetNextItemWidth(175.0f);
            ImGui::Combo("##batchRarity", &state.batchMaxRarity, kBatchLabels, 3);
            ImGui::SameLine(0.0f, 8.0f);

            int batchEligible = 0;
            for (int bi = 0; bi < static_cast<int>(hero->inventory.size()); ++bi) {
                const auto& it = hero->inventory[static_cast<std::size_t>(bi)];
                if (!it.occupied || static_cast<int>(it.rarity) > state.batchMaxRarity) continue;
                if (sim.previewSalvage(heroHandle, bi).ok) ++batchEligible;
            }
            ImGui::BeginDisabled(!inRange || batchEligible <= 0);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.56f, 0.24f, 0.68f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.70f, 0.34f, 0.84f, 1.0f));
            std::string batchLbl = std::format("一键批量分解 ({} 件)##batchSalvage", batchEligible);
            if (ImGui::Button(batchLbl.c_str())) {
                SimCommand cmd;
                cmd.tick = sim.currentTick();
                cmd.kind = SimCommandKind::SalvageItem;
                cmd.units = {heroHandle, npcH};
                cmd.slotIndex = -1;
                cmd.level = state.batchMaxRarity;
                sim.submitCommand(std::move(cmd));
                audio.playSfx("sfx.levelup", 0.65f);
            }
            ImGui::PopStyleColor(2);
            ImGui::EndDisabled();
            ImGui::SameLine(0.0f, 12.0f);
            ImGui::TextDisabled("饰品/指环/项链分解时宝石材料产出翻倍");
            ImGui::Separator();

            ImGui::BeginChild("SalvageList", ImVec2(0, 0), true);
            int equipShown = 0;
            for (int bi = 0; bi < static_cast<int>(hero->inventory.size()); ++bi) {
                const auto& it = hero->inventory[static_cast<std::size_t>(bi)];
                if (!it.occupied || it.equipSlot == EquipSlot::None) continue;
                ++equipShown;

                const SalvagePreview pv = sim.previewSalvage(heroHandle, bi);
                ImGui::PushID(4000 + bi);

                // Row card
                ImVec2 r0 = ImGui::GetCursorScreenPos();
                float rw = ImGui::GetContentRegionAvail().x;
                float rh = 44.0f;
                ImDrawList* rdl = ImGui::GetWindowDrawList();
                rdl->AddRectFilled(r0, {r0.x + rw, r0.y + rh}, IM_COL32(22, 18, 28, 220), 4.0f);
                rdl->AddRect(r0, {r0.x + rw, r0.y + rh}, RarityU32(it.rarity, 165), 4.0f, 0, 1.1f);

                // Icon
                ImGui::SetCursorScreenPos({r0.x + 6.0f, r0.y + 5.0f});
                if (auto tex = renderer.getHdItemIconTexture(it.itemId)) {
                    ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(34.0f, 34.0f));
                } else {
                    rdl->AddRectFilled({r0.x + 6.0f, r0.y + 5.0f}, {r0.x + 40.0f, r0.y + 39.0f},
                                       RarityU32(it.rarity, 90), 3.0f);
                    ImGui::Dummy(ImVec2(34.0f, 34.0f));
                }
                if (ImGui::IsItemHovered()) {
                    DrawWowItemTooltip(it, *hero, sim.objectDB(), renderer, bi, true);
                }

                // Item name + slot + preview yield
                ImGui::SetCursorScreenPos({r0.x + 48.0f, r0.y + 4.0f});
                ImGui::TextColored(RarityVec4(it.rarity), "[iLvl %d] %s", it.itemLevel, it.displayName.c_str());
                ImGui::SameLine(0.0f, 8.0f);
                ImGui::TextDisabled("(%s · %s)", EquipSlotNameZh(it.equipSlot), ItemRarityNameZh(it.rarity));

                ImGui::SetCursorScreenPos({r0.x + 48.0f, r0.y + 23.0f});
                if (pv.ok) {
                    ImGui::TextDisabled("分解可得:");
                    for (const auto& m : pv.yield) {
                        ImGui::SameLine(0.0f, 8.0f);
                        const auto* mp = sim.objectDB().getItemById(ProtoId(m.itemId));
                        const std::string mn = mp ? LookupStr(sim.objectDB(), mp->nameKey, mp->idStr) : m.itemId;
                        ImGui::TextColored(mp ? RarityVec4(mp->rarity) : ImVec4(0.8f, 0.8f, 0.8f, 1.0f),
                                           "%s×%d", mn.c_str(), m.count);
                    }
                } else {
                    ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "%s", pv.reason.c_str());
                }

                // Action button on right
                ImGui::SetCursorScreenPos({r0.x + rw - 88.0f, r0.y + 9.0f});
                ImGui::BeginDisabled(!inRange || !pv.ok);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.46f, 0.20f, 0.62f, 0.95f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.62f, 0.30f, 0.82f, 1.0f));
                if (ImGui::Button("分解装备##btn", ImVec2(78.0f, 26.0f))) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::SalvageItem;
                    cmd.units = {heroHandle, npcH};
                    cmd.slotIndex = bi;
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.levelup", 0.6f);
                }
                ImGui::PopStyleColor(2);
                ImGui::EndDisabled();

                ImGui::SetCursorScreenPos({r0.x, r0.y + rh + 5.0f});
                ImGui::PopID();
            }
            if (equipShown == 0) {
                ImGui::TextDisabled("背包中暂无可分解的装备。击败怪物、开启宝箱或在商店购买装备后再来分解吧。");
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }

        // ---------------------------------------------------------------------
        // TAB 1: 装备附魔 (Spend Materials + Gold to Enchant Equipped Slot)
        // ---------------------------------------------------------------------
        if (ImGui::BeginTabItem("✦ 装备附魔 (消耗材料)##tab_enchant")) {
            state.activeTab = 1;

            // Ensure selectedEquipSlot points to an occupied slot if possible
            if (state.selectedEquipSlot < 0 ||
                state.selectedEquipSlot >= static_cast<int>(EquipSlot::Count) ||
                !hero->equipment[static_cast<std::size_t>(state.selectedEquipSlot)].occupied) {
                for (int si = 0; si < static_cast<int>(EquipSlot::Count); ++si) {
                    if (hero->equipment[static_cast<std::size_t>(si)].occupied) {
                        state.selectedEquipSlot = si;
                        break;
                    }
                }
            }

            float leftW = 300.0f;
            ImGui::BeginChild("EnchLeftSlots", ImVec2(leftW, 0), true);
            ImGui::TextColored(ImVec4(0.88f, 0.78f, 1.0f, 1.0f), "选择要附魔的已穿戴装备:");
            ImGui::Separator();
            int equippedCount = 0;
            for (int si = 0; si < static_cast<int>(EquipSlot::Count); ++si) {
                const auto& eq = hero->equipment[static_cast<std::size_t>(si)];
                if (!eq.occupied) continue;
                ++equippedCount;
                const bool sel = (state.selectedEquipSlot == si);
                ImGui::PushID(5000 + si);
                if (auto tex = renderer.getHdItemIconTexture(eq.itemId)) {
                    ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(24.0f, 24.0f));
                    ImGui::SameLine(0.0f, 6.0f);
                }
                std::string lbl = std::format("[{}] {}##eqslot", EquipSlotNameZh(static_cast<EquipSlot>(si)), eq.displayName);
                ImGui::PushStyleColor(ImGuiCol_Text, RarityVec4(eq.rarity));
                if (ImGui::Selectable(lbl.c_str(), sel, ImGuiSelectableFlags_None, ImVec2(0, 24.0f))) {
                    state.selectedEquipSlot = si;
                    audio.playSfx("sfx.click", 0.55f);
                }
                ImGui::PopStyleColor();
                if (!eq.enchantId.empty()) {
                    ImGui::Indent(30.0f);
                    ImVec4 gCol(std::clamp(eq.enchantGlow.r * 0.7f + 0.3f, 0.3f, 1.0f),
                                std::clamp(eq.enchantGlow.g * 0.7f + 0.3f, 0.4f, 1.0f),
                                std::clamp(eq.enchantGlow.b * 0.7f + 0.2f, 0.2f, 1.0f), 1.0f);
                    ImGui::TextColored(gCol, "✦ 当前: %s", eq.enchantName.c_str());
                    ImGui::Unindent(30.0f);
                }
                ImGui::PopID();
            }
            if (equippedCount == 0) {
                ImGui::TextDisabled("英雄当前未穿戴任何装备。");
            }
            ImGui::EndChild();

            ImGui::SameLine(0.0f, 10.0f);

            ImGui::BeginChild("EnchRightRecipes", ImVec2(0, 0), true);
            if (equippedCount > 0 &&
                state.selectedEquipSlot >= 0 &&
                state.selectedEquipSlot < static_cast<int>(EquipSlot::Count) &&
                hero->equipment[static_cast<std::size_t>(state.selectedEquipSlot)].occupied) {
                const auto& eq = hero->equipment[static_cast<std::size_t>(state.selectedEquipSlot)];
                const bool isWeaponSlot = (state.selectedEquipSlot == static_cast<int>(EquipSlot::MainHand) ||
                                           state.selectedEquipSlot == static_cast<int>(EquipSlot::OffHand));

                ImGui::TextColored(RarityVec4(eq.rarity), "目标装备: [%s] %s",
                                   EquipSlotNameZh(static_cast<EquipSlot>(state.selectedEquipSlot)),
                                   eq.displayName.c_str());
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::TextDisabled("(%s类附魔配方)", isWeaponSlot ? "武器" : "护甲");
                ImGui::Separator();

                for (int ei = 0; ei < static_cast<int>(sim.objectDB().enchants().size()); ++ei) {
                    const auto& en = sim.objectDB().enchants()[static_cast<std::size_t>(ei)];
                    if (!en.allowsEquipSlot(state.selectedEquipSlot)) continue;
                    const bool hasRecipe = !en.materialCost.empty() || en.goldCost > 0;
                    if (!hasRecipe) continue;

                    ImGui::PushID(6000 + ei);
                    const std::string eName = LookupStr(sim.objectDB(), en.nameKey, en.idStr);
                    const bool isCurr = (eq.enchantId == en.idStr);
                    const bool afford = sim.canAffordCost(heroHandle, en.materialCost, en.goldCost);

                    ImVec2 r0 = ImGui::GetCursorScreenPos();
                    float rw = ImGui::GetContentRegionAvail().x;
                    float rh = 58.0f;
                    ImDrawList* rdl = ImGui::GetWindowDrawList();
                    ImU32 glowU32 = IM_COL32(static_cast<int>(std::clamp(en.glowColor.r, 0.2f, 1.0f) * 255),
                                             static_cast<int>(std::clamp(en.glowColor.g, 0.2f, 1.0f) * 255),
                                             static_cast<int>(std::clamp(en.glowColor.b, 0.2f, 1.0f) * 255), 210);
                    rdl->AddRectFilled(r0, {r0.x + rw, r0.y + rh}, IM_COL32(22, 18, 30, 225), 5.0f);
                    rdl->AddRect(r0, {r0.x + rw, r0.y + rh}, isCurr ? IM_COL32(90, 230, 120, 230) : glowU32, 5.0f, 0, isCurr ? 1.6f : 1.1f);

                    ImVec4 eCol(std::clamp(en.glowColor.r * 0.7f + 0.3f, 0.3f, 1.0f),
                                std::clamp(en.glowColor.g * 0.7f + 0.3f, 0.4f, 1.0f),
                                std::clamp(en.glowColor.b * 0.7f + 0.2f, 0.2f, 1.0f), 1.0f);
                    ImGui::SetCursorScreenPos({r0.x + 10.0f, r0.y + 6.0f});
                    ImGui::TextColored(eCol, "✦ %s", eName.c_str());
                    ImGui::SameLine(0.0f, 10.0f);
                    ImGui::TextColored(ImVec4(0.76f, 0.92f, 0.80f, 1.0f), "%s", FormatStatSummary(en).c_str());

                    ImGui::SetCursorScreenPos({r0.x + 10.0f, r0.y + 30.0f});
                    ImGui::TextDisabled("需要:");
                    ImGui::SameLine(0.0f, 6.0f);
                    DrawMaterialCostInline(sim, heroHandle, playerGold, en.materialCost, en.goldCost);

                    ImGui::SetCursorScreenPos({r0.x + rw - 92.0f, r0.y + 15.0f});
                    if (isCurr) {
                        ImGui::TextColored(ImVec4(0.42f, 0.96f, 0.52f, 1.0f), "✓ 已附魔");
                    } else {
                        ImGui::BeginDisabled(!inRange || !afford);
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.42f, 0.22f, 0.64f, 0.96f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.58f, 0.32f, 0.84f, 1.0f));
                        if (ImGui::Button("施加附魔##doEnch", ImVec2(82.0f, 28.0f))) {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            cmd.kind = SimCommandKind::EnchantSlot;
                            cmd.units = {heroHandle, npcH};
                            cmd.slotIndex = state.selectedEquipSlot;
                            cmd.protoOrAbilityId = en.idStr;
                            sim.submitCommand(std::move(cmd));
                            audio.playSfx("sfx.levelup", 0.75f);
                        }
                        ImGui::PopStyleColor(2);
                        ImGui::EndDisabled();
                    }

                    ImGui::SetCursorScreenPos({r0.x, r0.y + rh + 6.0f});
                    ImGui::PopID();
                }
            } else {
                ImGui::TextDisabled("请先在左侧选择一件已穿戴装备。");
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }

        // ---------------------------------------------------------------------
        // TAB 2: 宝石镶嵌 (Craft & Socket Gems via Materials + Gold, or Bag Gems)
        // ---------------------------------------------------------------------
        if (ImGui::BeginTabItem("◆ 宝石镶嵌 (材料雕琢与镶嵌)##tab_gems")) {
            state.activeTab = 2;

            const RuneView rv = sim.inspectRunes(heroHandle);

            // Validate selectedEquipSlot has sockets
            bool selValid = false;
            const RuneEquipSlotView* selSlotView = nullptr;
            for (const auto& es : rv.equipSlots) {
                if (es.occupied && es.socketCount > 0 && es.equipSlotIdx == state.selectedEquipSlot) {
                    selValid = true;
                    selSlotView = &es;
                    break;
                }
            }
            if (!selValid) {
                for (const auto& es : rv.equipSlots) {
                    if (es.occupied && es.socketCount > 0) {
                        state.selectedEquipSlot = es.equipSlotIdx;
                        selSlotView = &es;
                        break;
                    }
                }
            }

            float leftW = 310.0f;
            ImGui::BeginChild("GemLeftSlots", ImVec2(leftW, 0), true);
            ImGui::TextColored(ImVec4(0.88f, 0.78f, 1.0f, 1.0f), "选择带孔装备与当前宝石:");
            ImGui::Separator();
            int socketedGearCount = 0;
            for (const auto& es : rv.equipSlots) {
                if (!es.occupied || es.socketCount <= 0) continue;
                ++socketedGearCount;
                const bool sel = (es.equipSlotIdx == state.selectedEquipSlot);
                ImGui::PushID(7000 + es.equipSlotIdx);
                if (auto tex = renderer.getHdItemIconTexture(es.itemId)) {
                    ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(24.0f, 24.0f));
                    ImGui::SameLine(0.0f, 6.0f);
                }
                std::string lbl = std::format("[{}] {} ({}孔)##gsel", es.slotLabel, es.itemName, es.socketCount);
                if (ImGui::Selectable(lbl.c_str(), sel, ImGuiSelectableFlags_None, ImVec2(0, 24.0f))) {
                    state.selectedEquipSlot = es.equipSlotIdx;
                    selSlotView = &es;
                    audio.playSfx("sfx.click", 0.55f);
                }
                ImGui::Indent(28.0f);
                for (int32_t k = 0; k < es.socketCount && k < static_cast<int32_t>(es.sockets.size()); ++k) {
                    const auto& sk = es.sockets[static_cast<std::size_t>(k)];
                    ImGui::PushID(k + 90);
                    if (sk.runeId.empty()) {
                        ImGui::TextDisabled("◇ 孔%d: 空闲", k + 1);
                    } else {
                        ImGui::TextColored(ImVec4(0.78f, 0.64f, 1.0f, 1.0f), "◆ 孔%d: %s", k + 1, sk.displayName.c_str());
                        ImGui::SameLine(0.0f, 8.0f);
                        if (ImGui::SmallButton("取下##rmGem")) {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            cmd.kind = SimCommandKind::RemoveRune;
                            cmd.units = {heroHandle};
                            cmd.slotIndex = es.equipSlotIdx;
                            cmd.level = k;
                            sim.submitCommand(std::move(cmd));
                            audio.playSfx("sfx.click", 0.65f);
                        }
                    }
                    ImGui::PopID();
                }
                ImGui::Unindent(28.0f);
                ImGui::PopID();
            }
            if (socketedGearCount == 0) {
                ImGui::TextDisabled("当前未穿戴任何带宝石孔的装备。");
            }
            ImGui::EndChild();

            ImGui::SameLine(0.0f, 10.0f);

            ImGui::BeginChild("GemRightCatalog", ImVec2(0, 0), true);
            bool hasFreeSocket = false;
            if (selSlotView) {
                for (int32_t k = 0; k < selSlotView->socketCount && k < static_cast<int32_t>(selSlotView->sockets.size()); ++k) {
                    if (selSlotView->sockets[static_cast<std::size_t>(k)].runeId.empty()) {
                        hasFreeSocket = true;
                        break;
                    }
                }
                ImGui::TextColored(ImVec4(0.92f, 0.84f, 1.0f, 1.0f), "目标装备: [%s] %s",
                                   selSlotView->slotLabel.c_str(), selSlotView->itemName.c_str());
                ImGui::SameLine(0.0f, 10.0f);
                if (hasFreeSocket) ImGui::TextColored(ImVec4(0.42f, 0.96f, 0.52f, 1.0f), "有空孔可镶嵌");
                else ImGui::TextColored(ImVec4(1.0f, 0.56f, 0.30f, 1.0f), "宝石孔已满（请先取下已有宝石）");
            } else {
                ImGui::TextDisabled("请先在左侧选择一件带孔装备。");
            }
            ImGui::Separator();

            const auto& allRunes = sim.objectDB().runes();
            for (int ri = 0; ri < static_cast<int>(allRunes.size()); ++ri) {
                const auto& rn = allRunes[static_cast<std::size_t>(ri)];
                const bool hasBagGem = std::any_of(rv.bagRunes.begin(), rv.bagRunes.end(),
                                                   [&](const RuneBagEntryView& b) { return b.runeId == rn.idStr; });
                const bool hasRecipe = !rn.materialCost.empty() || rn.goldCost > 0;
                const bool canCraft = hasRecipe && sim.canAffordCost(heroHandle, rn.materialCost, rn.goldCost);
                const bool classOk = rn.classRestriction.empty() ||
                                     (hero->heroClass != HeroClass::None && rn.classRestriction == HeroClassKey(hero->heroClass));

                ImGui::PushID(8000 + ri);
                ImVec2 r0 = ImGui::GetCursorScreenPos();
                float rw = ImGui::GetContentRegionAvail().x;
                float rh = 62.0f;
                ImDrawList* rdl = ImGui::GetWindowDrawList();
                rdl->AddRectFilled(r0, {r0.x + rw, r0.y + rh}, IM_COL32(22, 18, 30, 225), 5.0f);
                rdl->AddRect(r0, {r0.x + rw, r0.y + rh},
                             (rn.tier >= 2) ? IM_COL32(204, 120, 255, 220) : IM_COL32(126, 156, 220, 185),
                             5.0f, 0, 1.2f);

                // Gem icon
                ImGui::SetCursorScreenPos({r0.x + 8.0f, r0.y + 11.0f});
                uint64_t iconTex = !rn.icon.empty() ? renderer.getHdUiTexture(rn.icon) : 0;
                if (iconTex) {
                    ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(iconTex)), ImVec2(40.0f, 40.0f));
                } else {
                    rdl->AddRectFilled({r0.x + 8.0f, r0.y + 11.0f}, {r0.x + 48.0f, r0.y + 51.0f},
                                       IM_COL32(120, 74, 185, 160), 4.0f);
                    ImGui::Dummy(ImVec2(40.0f, 40.0f));
                }

                // Name + stats
                const std::string rName = LookupStr(sim.objectDB(), rn.nameKey, rn.idStr);
                ImGui::SetCursorScreenPos({r0.x + 56.0f, r0.y + 6.0f});
                ImGui::TextColored((rn.tier >= 2) ? ImVec4(0.84f, 0.52f, 1.0f, 1.0f) : ImVec4(0.48f, 0.82f, 1.0f, 1.0f),
                                   "◆ %s", rName.c_str());
                ImGui::SameLine(0.0f, 8.0f);
                ImGui::TextDisabled("[%s · T%d]", RuneTypeZh(rn.runeType), rn.tier);
                ImGui::SameLine(0.0f, 8.0f);
                ImGui::TextColored(ImVec4(0.76f, 0.92f, 0.80f, 1.0f), "%s", FormatStatSummary(rn).c_str());

                // Cost line
                ImGui::SetCursorScreenPos({r0.x + 56.0f, r0.y + 32.0f});
                if (!classOk) {
                    ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.36f, 1.0f), "职业不符（限定 %s）", rn.classRestriction.c_str());
                } else if (hasBagGem) {
                    ImGui::TextColored(ImVec4(0.42f, 0.96f, 0.56f, 1.0f), "背包已有现成宝石（直接镶嵌，免材料）");
                } else if (hasRecipe) {
                    ImGui::TextDisabled("雕琢需要:");
                    ImGui::SameLine(0.0f, 6.0f);
                    DrawMaterialCostInline(sim, heroHandle, playerGold, rn.materialCost, rn.goldCost);
                } else {
                    ImGui::TextDisabled("需自备背包宝石原石");
                }

                // Socket button
                ImGui::SetCursorScreenPos({r0.x + rw - 94.0f, r0.y + 16.0f});
                const bool canSocket = inRange && selSlotView != nullptr && hasFreeSocket && classOk && (hasBagGem || canCraft);
                ImGui::BeginDisabled(!canSocket);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.32f, 0.38f, 0.72f, 0.96f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.44f, 0.52f, 0.90f, 1.0f));
                if (ImGui::Button("镶嵌宝石##sockGem", ImVec2(84.0f, 28.0f))) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::SocketGemAtNpc;
                    cmd.units = {heroHandle, npcH};
                    cmd.slotIndex = state.selectedEquipSlot;
                    cmd.protoOrAbilityId = rn.idStr;
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.levelup", 0.7f);
                }
                ImGui::PopStyleColor(2);
                ImGui::EndDisabled();

                ImGui::SetCursorScreenPos({r0.x, r0.y + rh + 6.0f});
                ImGui::PopID();
            }
            if (allRunes.empty()) {
                ImGui::TextDisabled("当前对象库中未配置宝石/符文原型。");
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }

        // ---------------------------------------------------------------------
        // TAB 3: 词缀洗练 (Diablo-style random affix reroll on equipped non-set gear)
        // ---------------------------------------------------------------------
        if (ImGui::BeginTabItem("✦ 词缀洗练 (赌RP)##tab_reforge")) {
            state.activeTab = 3;

            if (state.selectedReforgeSlot < 0 ||
                state.selectedReforgeSlot >= static_cast<int>(EquipSlot::Count) ||
                !hero->equipment[static_cast<std::size_t>(state.selectedReforgeSlot)].occupied) {
                for (int si = 0; si < static_cast<int>(EquipSlot::Count); ++si) {
                    if (hero->equipment[static_cast<std::size_t>(si)].occupied) {
                        state.selectedReforgeSlot = si;
                        break;
                    }
                }
            }

            ImGui::TextDisabled("掉落装备自带随机词缀（套装保留固定底子与套装效果，额外 roll 少量随机词缀）；洗练只重 roll 随机词缀，不动原属性、附魔和宝石。");
            ImGui::Separator();

            ImGui::BeginChild("ReforgeLeftSlots", ImVec2(300.0f, 0), true);
            ImGui::TextColored(ImVec4(0.88f, 0.78f, 1.0f, 1.0f), "选择要洗练的已穿戴装备:");
            int refEquipCount = 0;
            for (int si = 0; si < static_cast<int>(EquipSlot::Count); ++si) {
                const auto& eq = hero->equipment[static_cast<std::size_t>(si)];
                if (!eq.occupied) continue;
                ++refEquipCount;
                const bool sel = (state.selectedReforgeSlot == si);
                const ReforgePreview rp = sim.previewReforgeAffixes(heroHandle, si);
                ImGui::PushID(7000 + si);
                if (auto tex = renderer.getHdItemIconTexture(eq.itemId)) {
                    ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(24.0f, 24.0f));
                    ImGui::SameLine(0.0f, 6.0f);
                }
                std::string lbl = std::format("[{}] {}##refslot", EquipSlotNameZh(static_cast<EquipSlot>(si)), eq.displayName);
                ImGui::PushStyleColor(ImGuiCol_Text, RarityVec4(eq.rarity));
                if (ImGui::Selectable(lbl.c_str(), sel, ImGuiSelectableFlags_None, ImVec2(0, 24.0f))) {
                    state.selectedReforgeSlot = si;
                    audio.playSfx("sfx.click", 0.55f);
                }
                ImGui::PopStyleColor();
                ImGui::Indent(8.0f);
                if (rp.ok) {
                    ImGui::TextColored(ImVec4(0.32f, 0.92f, 0.86f, 1.0f), "当前 %d 条 · 完美度 %.0f%%",
                                       rp.affixCount, rp.quality * 100.0f);
                } else {
                    ImGui::TextDisabled("%s", rp.reason.c_str());
                }
                ImGui::Unindent(8.0f);
                ImGui::PopID();
            }
            if (refEquipCount == 0) ImGui::TextDisabled("英雄当前未穿戴任何装备。");
            ImGui::EndChild();

            ImGui::SameLine(0.0f, 10.0f);
            ImGui::BeginChild("ReforgeRightDetail", ImVec2(0, 0), true);
            const int rs = state.selectedReforgeSlot;
            if (refEquipCount > 0 && rs >= 0 && rs < static_cast<int>(EquipSlot::Count) &&
                hero->equipment[static_cast<std::size_t>(rs)].occupied) {
                const auto& eq = hero->equipment[static_cast<std::size_t>(rs)];
                const ReforgePreview rp = sim.previewReforgeAffixes(heroHandle, rs);
                ImGui::TextColored(RarityVec4(eq.rarity), "目标装备: [%s] %s",
                                   EquipSlotNameZh(static_cast<EquipSlot>(rs)), eq.displayName.c_str());
                ImGui::TextDisabled("物品等级 %d · %s", eq.itemLevel, ItemRarityNameZh(eq.rarity));
                ImGui::Separator();

                if (!eq.affixes.empty()) {
                    ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.28f, 1.0f), "当前随机词缀 (平均完美度 %.0f%%):",
                                       ItemAffixesQuality(eq.affixes) * 100.0f);
                    for (const auto& a : eq.affixes) {
                        ImGui::TextColored(ImVec4(0.24f, 0.94f, 0.88f, 1.0f), "  %s", FormatRolledAffixValue(a).c_str());
                        ImGui::SameLine(220.0f);
                        ImGui::TextDisabled("区间 %s · 单条完美度 %.0f%%",
                                            FormatRolledAffixRange(a).c_str(), RolledAffixQuality(a) * 100.0f);
                    }
                } else if (rp.ok) {
                    ImGui::TextColored(ImVec4(0.8f, 0.85f, 0.95f, 1.0f), "当前没有随机词缀（例如商店购入的非套装装备）。");
                    ImGui::TextDisabled("点击下方按钮洗练一次，即可为它 roll 出全新随机词缀！");
                }

                ImGui::Separator();
                if (!rp.ok) {
                    ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "%s", rp.reason.c_str());
                } else {
                    ImGui::TextColored(ImVec4(0.88f, 0.82f, 1.0f, 1.0f), "本次洗练消耗:");
                    DrawMaterialCostInline(sim, heroHandle, playerGold, rp.cost, rp.gold);
                    const bool afford = sim.canAffordCost(heroHandle, rp.cost, rp.gold);
                    ImGui::Spacing();
                    ImGui::BeginDisabled(!inRange || !afford);
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.58f, 0.30f, 0.82f, 0.96f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.72f, 0.40f, 0.96f, 1.0f));
                    if (ImGui::Button("✦ 重 roll 词缀 (看RP)##doReforge", ImVec2(210.0f, 34.0f))) {
                        SimCommand cmd;
                        cmd.tick = sim.currentTick();
                        cmd.kind = SimCommandKind::ReforgeItemAffixes;
                        cmd.units = {heroHandle, npcH};
                        cmd.slotIndex = rs;
                        sim.submitCommand(std::move(cmd));
                        audio.playSfx("sfx.levelup", 0.75f);
                    }
                    ImGui::PopStyleColor(2);
                    ImGui::EndDisabled();
                    if (!inRange) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "需要靠近附魔商人才能洗练。");
                    else if (!afford) ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.4f, 1.0f), "材料或金币不足（可先分解多余装备获取材料）。");
                }
            } else {
                ImGui::TextDisabled("请先选择一件已穿戴的装备（套装也可以洗练额外随机词缀）。");
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

} // namespace wce
