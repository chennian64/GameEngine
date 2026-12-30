#include "WowUi/WowBagWindow.hpp"
#include "WowUi/WowCharacterSheet.hpp"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <format>
#include <string>
#include <vector>

namespace wce {
namespace {

enum class BagUpgradeStatus : uint8_t {
    None = 0,          // Consumable / non-equipment
    Upgrade,           // Wearable & better than currently equipped slot
    Equal,             // Wearable & roughly equal
    Downgrade,         // Wearable & lower than currently equipped
    IncompatibleArmor  // Class lacks armor proficiency
};

ImVec4 BagClassColor(HeroClass hc) {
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

ImVec4 BagRarityVec4(ItemRarity r) {
    Color4 c = ItemRarityColor(r);
    return ImVec4(c.r, c.g, c.b, 1.0f);
}

ImU32 BagRarityU32(ItemRarity r, int alpha = 255) {
    Color4 c = ItemRarityColor(r);
    return IM_COL32(static_cast<int>(c.r * 255.0f),
                    static_cast<int>(c.g * 255.0f),
                    static_cast<int>(c.b * 255.0f),
                    alpha);
}

void DrawCollectorFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding = 6.0f, bool ornateGold = true) {
    dl->AddRectFilledMultiColor(p0, p1,
                                IM_COL32(28, 23, 19, 242), IM_COL32(28, 23, 19, 242),
                                IM_COL32(13, 11, 10, 248), IM_COL32(13, 11, 10, 248));
    dl->AddRect(p0, p1,
                ornateGold ? IM_COL32(204, 162, 76, 238) : IM_COL32(136, 108, 58, 210),
                rounding, 0, ornateGold ? 1.6f : 1.2f);
    dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f},
                IM_COL32(255, 226, 145, 40), std::max(0.0f, rounding - 1.0f), 0, 1.0f);
}

void DrawCollectorGlossyBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float ratio, ImU32 topCol, ImU32 botCol, const char* text) {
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

template <typename T>
float ComputeEquipPowerScore(const T& x) noexcept {
    float dps = (x.weaponMaxDmg > 0.01f && x.weaponAspd > 0.01f)
                ? (0.5f * (x.weaponMinDmg + x.weaponMaxDmg) / x.weaponAspd)
                : 0.0f;
    return dps * 1.4f
         + x.bonusDamage * 1.2f
         + x.bonusAttackPower * 0.55f
         + x.bonusSpellDamage * 0.95f
         + (x.bonusStr + x.bonusAgi + x.bonusInt + x.bonusSta + x.bonusSpi) * 2.2f
         + x.bonusArmor * 2.0f
         + x.bonusHp * 0.06f
         + x.bonusMana * 0.05f
         + x.bonusCrit * 160.0f
         + x.bonusDodge * 130.0f
         + x.bonusAspdPct * 110.0f
         + x.bonusSpeedPct * 75.0f
         + x.bonusMagicResist * 120.0f
         + x.blockChance * 95.0f
         + x.blockValue * 0.8f;
}

BagUpgradeStatus EvaluateBagUpgrade(const ItemSlotView& sl, const UnitInspectorView& hero) noexcept {
    if (!sl.occupied || sl.equipSlot == EquipSlot::None) return BagUpgradeStatus::None;
    if (!CanClassWearArmor(hero.heroClass, sl.armorClass)) return BagUpgradeStatus::IncompatibleArmor;
    if (!sl.classRestriction.empty() && hero.heroClass != HeroClass::None &&
        sl.classRestriction != HeroClassKey(hero.heroClass)) {
        return BagUpgradeStatus::IncompatibleArmor;
    }

    std::size_t idx = static_cast<std::size_t>(sl.equipSlot);
    if (sl.equipSlot == EquipSlot::Ring1) {
        const auto& r1 = hero.equipment[static_cast<std::size_t>(EquipSlot::Ring1)];
        const auto& r2 = hero.equipment[static_cast<std::size_t>(EquipSlot::Ring2)];
        if (!r1.occupied) idx = static_cast<std::size_t>(EquipSlot::Ring1);
        else if (!r2.occupied) idx = static_cast<std::size_t>(EquipSlot::Ring2);
        else idx = (r1.itemLevel <= r2.itemLevel) ? static_cast<std::size_t>(EquipSlot::Ring1)
                                                 : static_cast<std::size_t>(EquipSlot::Ring2);
    }
    if (idx >= hero.equipment.size()) return BagUpgradeStatus::None;
    const auto& cur = hero.equipment[idx];

    if (!cur.occupied) {
        if (sl.equipSlot == EquipSlot::OffHand && cur.lockedByTwoHand) {
            const auto& mh = hero.equipment[static_cast<std::size_t>(EquipSlot::MainHand)];
            if (mh.occupied && sl.itemLevel <= mh.itemLevel) return BagUpgradeStatus::Downgrade;
        }
        return BagUpgradeStatus::Upgrade;
    }

    int32_t cmpIlvl = cur.itemLevel;
    float cmpScore = ComputeEquipPowerScore(cur);
    if (sl.equipSlot == EquipSlot::MainHand && sl.handedness == WeaponHandedness::TwoHand) {
        const auto& oh = hero.equipment[static_cast<std::size_t>(EquipSlot::OffHand)];
        if (oh.occupied) {
            cmpIlvl = std::max(cmpIlvl, oh.itemLevel);
            cmpScore += ComputeEquipPowerScore(oh);
        }
    }

    if (sl.itemLevel > cmpIlvl) return BagUpgradeStatus::Upgrade;
    if (sl.itemLevel < cmpIlvl) return BagUpgradeStatus::Downgrade;

    float candScore = ComputeEquipPowerScore(sl);
    if (candScore > cmpScore + 1.5f) return BagUpgradeStatus::Upgrade;
    if (candScore + 1.5f < cmpScore) return BagUpgradeStatus::Downgrade;
    return BagUpgradeStatus::Equal;
}

bool IsJunkCandidate(const ItemSlotView& sl,
                     const UnitInspectorView& hero,
                     int junkMaxRarity,
                     bool protectUpgrades) noexcept {
    if (!sl.occupied || sl.equipSlot == EquipSlot::None) return false;
    if (static_cast<int>(sl.rarity) > junkMaxRarity) return false;
    if (protectUpgrades && CanClassWearArmor(hero.heroClass, sl.armorClass)) {
        std::size_t eqIdx = static_cast<std::size_t>(sl.equipSlot);
        if (sl.equipSlot == EquipSlot::Ring1) {
            const auto& r1 = hero.equipment[static_cast<std::size_t>(EquipSlot::Ring1)];
            const auto& r2 = hero.equipment[static_cast<std::size_t>(EquipSlot::Ring2)];
            if (!r1.occupied || !r2.occupied) return false;
            eqIdx = (r1.itemLevel <= r2.itemLevel) ? static_cast<std::size_t>(EquipSlot::Ring1)
                                                  : static_cast<std::size_t>(EquipSlot::Ring2);
        }
        if (eqIdx < hero.equipment.size()) {
            const auto& cur = hero.equipment[eqIdx];
            if (!cur.occupied && !(sl.equipSlot == EquipSlot::OffHand && cur.lockedByTwoHand)) {
                return false;
            }
            if (cur.occupied) {
                int32_t curIlvl = cur.itemLevel;
                if (sl.equipSlot == EquipSlot::MainHand && sl.handedness == WeaponHandedness::TwoHand) {
                    const auto& oh = hero.equipment[static_cast<std::size_t>(EquipSlot::OffHand)];
                    if (oh.occupied) curIlvl = std::max(curIlvl, oh.itemLevel);
                }
                if (sl.itemLevel > curIlvl) return false;
            }
        }
    }
    return true;
}

bool CaseInsensitiveContains(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    auto toLower = [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); };
    std::string h;
    h.reserve(haystack.size());
    for (unsigned char c : haystack) h.push_back(toLower(c));
    std::string n;
    n.reserve(needle.size());
    for (unsigned char c : needle) n.push_back(toLower(c));
    return h.find(n) != std::string::npos;
}

bool MatchesBagFilters(const ItemSlotView& sl,
                       BagUpgradeStatus upg,
                       const WowBagWindowState& st) {
    if (!sl.occupied) return false;
    if (st.onlyUpgrades && upg != BagUpgradeStatus::Upgrade) return false;
    if (st.rarityFilter >= 0 && static_cast<int>(sl.rarity) != st.rarityFilter) return false;

    switch (st.slotFilter) {
        case 0: break; // 全部
        case 1: if (sl.equipSlot != EquipSlot::MainHand) return false; break;
        case 2: if (sl.equipSlot != EquipSlot::OffHand) return false; break;
        case 3: if (sl.equipSlot != EquipSlot::Head) return false; break;
        case 4: if (sl.equipSlot != EquipSlot::Chest) return false; break;
        case 5: if (sl.equipSlot != EquipSlot::Legs) return false; break;
        case 6: if (sl.equipSlot != EquipSlot::Feet) return false; break;
        case 7: if (sl.equipSlot != EquipSlot::Hands) return false; break;
        case 8: if (sl.equipSlot != EquipSlot::Accessory) return false; break;
        case 9: if (sl.equipSlot != EquipSlot::Neck) return false; break;
        case 10: if (sl.equipSlot != EquipSlot::Ring1 && sl.equipSlot != EquipSlot::Ring2) return false; break;
        case 11: if (sl.equipSlot != EquipSlot::Shoulder) return false; break;
        case 12: if (sl.equipSlot != EquipSlot::None) return false; break; // 消耗品
        case 13: if (sl.setId.empty()) return false; break; // 套装
        default: break;
    }

    if (st.searchBuf[0] != '\0') {
        std::string_view q(st.searchBuf);
        if (!CaseInsensitiveContains(sl.displayName, q) &&
            !CaseInsensitiveContains(sl.setName, q) &&
            !CaseInsensitiveContains(sl.itemId, q)) {
            return false;
        }
    }
    return true;
}

void DrawUpgradeArrowBadge(ImDrawList* dl, ImVec2 p0, float animTimeSec) {
    float bob = std::sin(animTimeSec * 5.2f) * 1.1f;
    ImVec2 b0{p0.x + 2.0f, p0.y + 2.0f};
    ImVec2 b1{p0.x + 17.0f, p0.y + 17.0f};
    dl->AddRectFilled(b0, b1, IM_COL32(10, 42, 16, 235), 3.0f);
    dl->AddRect(b0, b1, IM_COL32(72, 248, 108, 255), 3.0f, 0, 1.2f);
    ImVec2 tip{b0.x + 7.5f, b0.y + 3.0f + bob};
    ImVec2 bl{b0.x + 2.5f, b0.y + 10.0f + bob};
    ImVec2 br{b0.x + 12.5f, b0.y + 10.0f + bob};
    dl->AddTriangleFilled(tip, bl, br, IM_COL32(78, 255, 112, 255));
    dl->AddRectFilled({b0.x + 5.8f, b0.y + 9.2f + bob}, {b0.x + 9.2f, b0.y + 13.0f + bob}, IM_COL32(78, 255, 112, 255));
}

void DrawIncompatibleBadge(ImDrawList* dl, ImVec2 p0) {
    ImVec2 b0{p0.x + 2.0f, p0.y + 2.0f};
    ImVec2 b1{p0.x + 16.0f, p0.y + 16.0f};
    dl->AddRectFilled(b0, b1, IM_COL32(58, 12, 12, 230), 3.0f);
    dl->AddRect(b0, b1, IM_COL32(238, 72, 62, 245), 3.0f, 0, 1.1f);
    dl->AddLine({b0.x + 4.0f, b0.y + 4.0f}, {b1.x - 4.0f, b1.y - 4.0f}, IM_COL32(255, 102, 92, 255), 1.6f);
    dl->AddLine({b1.x - 4.0f, b0.y + 4.0f}, {b0.x + 4.0f, b1.y - 4.0f}, IM_COL32(255, 102, 92, 255), 1.6f);
}

void DrawCompanionUpgradeBadge(ImDrawList* dl, ImVec2 p0, float animTimeSec) {
    float bob = std::sin(animTimeSec * 4.8f) * 1.0f;
    ImVec2 b0{p0.x + 2.0f, p0.y + 2.0f};
    ImVec2 b1{p0.x + 17.0f, p0.y + 17.0f};
    dl->AddRectFilled(b0, b1, IM_COL32(10, 36, 48, 238), 3.0f);
    dl->AddRect(b0, b1, IM_COL32(82, 224, 255, 255), 3.0f, 0, 1.2f);
    ImVec2 tip{b0.x + 7.5f, b0.y + 3.0f + bob};
    ImVec2 bl{b0.x + 2.5f, b0.y + 10.0f + bob};
    ImVec2 br{b0.x + 12.5f, b0.y + 10.0f + bob};
    dl->AddTriangleFilled(tip, bl, br, IM_COL32(96, 232, 255, 255));
    dl->AddRectFilled({b0.x + 5.8f, b0.y + 9.2f + bob}, {b0.x + 9.2f, b0.y + 13.0f + bob}, IM_COL32(96, 232, 255, 255));
}

} // namespace

void DrawWowBagWindow(bool* pOpen,
                      WowBagWindowState& state,
                      const UnitInspectorView& hero,
                      EntityHandle heroHandle,
                      SimWorld& sim,
                      SceneRenderer& renderer,
                      AudioEngine& audio,
                      float animTimeSec) {
    if (!pOpen || !*pOpen) return;

    ImGui::SetNextWindowSize(ImVec2(648.0f, 610.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(600.0f, 520.0f), ImVec2(920.0f, 840.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.064f, 0.056f, 0.050f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.76f, 0.59f, 0.28f, 0.92f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.8f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));

    if (!ImGui::Begin("艾泽拉斯典藏行囊 — 60格可扩展大背包 [I]", pOpen, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    ImDrawList* wdl = ImGui::GetWindowDrawList();
    std::string_view clsKey = HeroClassKey(hero.heroClass);

    // Precompute upgrade status, companion-upgrade preview, junk preview, and total bag sell value
    const int totalSlots = static_cast<int>(hero.inventory.size());
    struct PartyCompanionEntry {
        EntityHandle handle;
        UnitInspectorView view;
    };
    std::vector<PartyCompanionEntry> partyCompanions;
    for (EntityHandle ph : sim.getPartyHeroes(hero.owner)) {
        if (ph == heroHandle || !sim.isCompanionHero(ph)) continue;
        if (auto piv = sim.inspectUnit(ph); piv && piv->isHero && piv->isCompanion) {
            partyCompanions.push_back({ph, std::move(*piv)});
        }
    }
    const bool hasCompanions = (!hero.isCompanion && !partyCompanions.empty());
    const bool hasTransferTargets = !partyCompanions.empty();
    std::vector<BagUpgradeStatus> upgCache(static_cast<std::size_t>(totalSlots), BagUpgradeStatus::None);
    std::vector<SimWorld::CompanionUpgradePreview> compCache(static_cast<std::size_t>(totalSlots));
    int totalUpgrades = 0;
    int totalCompanionDist = 0;
    int junkCount = 0;
    int32_t junkGold = 0;
    int32_t totalBagSellGold = 0;
    for (int i = 0; i < totalSlots; ++i) {
        const auto& sl = hero.inventory[static_cast<std::size_t>(i)];
        if (!sl.occupied) continue;
        BagUpgradeStatus u = EvaluateBagUpgrade(sl, hero);
        upgCache[static_cast<std::size_t>(i)] = u;
        if (u == BagUpgradeStatus::Upgrade) ++totalUpgrades;
        if (hasCompanions) {
            compCache[static_cast<std::size_t>(i)] = sim.previewCompanionUpgradeForSlot(heroHandle, i);
            const auto& cp = compCache[static_cast<std::size_t>(i)];
            if (cp.companion.valid() && (!state.protectMainOnDistribute || !cp.isSourceHeroUpgrade)) {
                ++totalCompanionDist;
            }
        }
        int32_t sellVal = std::max(10, sl.goldCost / 2) * std::max(1, sl.stackCount);
        totalBagSellGold += sellVal;
        if (IsJunkCandidate(sl, hero, state.junkMaxRarity, state.protectUpgradesOnSell)) {
            ++junkCount;
            junkGold += sellVal;
        }
    }

    // =========================================================================
    // 1. TOP ORNATE COLLECTOR'S BANNER (Class Medallion + Bag Level/Fill Bar + Currency)
    // =========================================================================
    {
        ImVec2 h0 = ImGui::GetCursorScreenPos();
        float hw = ImGui::GetContentRegionAvail().x;
        float hh = 62.0f;
        ImVec2 h1{h0.x + hw, h0.y + hh};
        DrawCollectorFrame(wdl, h0, h1, 6.0f, true);

        ImVec2 embC{h0.x + 31.0f, h0.y + hh * 0.5f};
        wdl->AddCircleFilled(embC, 22.0f, IM_COL32(16, 13, 11, 250), 28);
        auto embTex = renderer.getHdClassEmblemTexture(clsKey);
        if (!embTex) embTex = renderer.getHdPortraitTexture(hero.modelKind.empty() ? clsKey : std::string_view(hero.modelKind));
        if (embTex) {
            wdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(embTex)),
                                 {embC.x - 19.0f, embC.y - 19.0f}, {embC.x + 19.0f, embC.y + 19.0f},
                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 19.0f);
        }
        wdl->AddCircle(embC, 22.0f, IM_COL32(218, 176, 84, 255), 28, 2.2f);

        // Title + Bag level + Glossy capacity bar
        ImGui::SetCursorScreenPos({h0.x + 62.0f, h0.y + 7.0f});
        ImGui::TextColored(BagClassColor(hero.heroClass), "%s · 典藏行囊", hero.displayName.c_str());
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "Lv.%d / %d", hero.bagLevel, hero.maxBagLevel);
        if (totalUpgrades > 0) {
            ImGui::SameLine(0.0f, 10.0f);
            ImGui::TextColored(ImVec4(0.28f, 0.98f, 0.44f, 1.0f), "▲ 可升级 %d 件", totalUpgrades);
        }

        ImVec2 cap0{h0.x + 62.0f, h0.y + 33.0f};
        ImVec2 cap1{h1.x - 196.0f, h0.y + 51.0f};
        float fillRatio = static_cast<float>(hero.bagUsed) / static_cast<float>(std::max(1, hero.bagCapacity));
        ImU32 barTop = (fillRatio > 0.88f) ? IM_COL32(226, 86, 48, 255) : IM_COL32(218, 166, 52, 255);
        ImU32 barBot = (fillRatio > 0.88f) ? IM_COL32(142, 36, 22, 255) : IM_COL32(138, 96, 24, 255);
        std::string capTxt = std::format("行囊容量  {} / {} 格 ({:.0f}%)", hero.bagUsed, hero.bagCapacity, fillRatio * 100.0f);
        DrawCollectorGlossyBar(wdl, cap0, cap1, fillRatio, barTop, barBot, capTxt.c_str());

        // Right-side Currency Medallion Box (Gold & Lumber)
        ImVec2 cur0{h1.x - 186.0f, h0.y + 8.0f};
        ImVec2 cur1{h1.x - 10.0f, h1.y - 8.0f};
        wdl->AddRectFilledMultiColor(cur0, cur1,
                                     IM_COL32(58, 42, 16, 235), IM_COL32(42, 30, 12, 235),
                                     IM_COL32(28, 20, 9, 245),  IM_COL32(22, 16, 8, 245));
        wdl->AddRect(cur0, cur1, IM_COL32(226, 182, 78, 240), 5.0f, 0, 1.5f);
        std::string gStr = std::format("金币  {}", sim.getGold(hero.owner));
        std::string lStr = std::format("木材  {}  ·  估价 {}金", sim.getLumber(hero.owner), totalBagSellGold);
        wdl->AddText({cur0.x + 10.0f, cur0.y + 5.0f}, IM_COL32(255, 220, 82, 255), gStr.c_str());
        wdl->AddText({cur0.x + 10.0f, cur0.y + 24.0f}, IM_COL32(146, 232, 152, 235), lStr.c_str());

        ImGui::SetCursorScreenPos({h0.x, h1.y + 8.0f});
    }

    // =========================================================================
    // 2. ACTION BAR: UPGRADE BAG + SORT + ONE-CLICK SELL JUNK + THRESHOLD
    // =========================================================================
    {
        bool canUpBag = (hero.bagLevel < hero.maxBagLevel && sim.getGold(hero.owner) >= hero.nextBagUpgradeCost);
        ImGui::BeginDisabled(!canUpBag);
        if (canUpBag) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.46f, 0.10f, 0.96f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.84f, 0.58f, 0.14f, 1.0f));
        }
        std::string upLbl = (hero.bagLevel >= hero.maxBagLevel)
                            ? "背包已满级##bagUp"
                            : std::format("▲ 扩容 +60格 ({}金)##bagUp", hero.nextBagUpgradeCost);
        if (ImGui::Button(upLbl.c_str(), ImVec2(148.0f, 26.0f))) {
            SimCommand cmd;
            cmd.tick = sim.currentTick();
            cmd.kind = SimCommandKind::UpgradeInventory;
            cmd.units = {heroHandle};
            sim.submitCommand(std::move(cmd));
            audio.playSfx("sfx.levelup", 0.8f);
        }
        if (canUpBag) ImGui::PopStyleColor(2);
        ImGui::EndDisabled();

        ImGui::SameLine(0.0f, 6.0f);
        if (ImGui::Button("✦ 一键整理##bagSort", ImVec2(86.0f, 26.0f))) {
            SimCommand cmd;
            cmd.tick = sim.currentTick();
            cmd.kind = SimCommandKind::SortInventory;
            cmd.units = {heroHandle};
            sim.submitCommand(std::move(cmd));
            audio.playSfx("sfx.click", 0.7f);
        }

        ImGui::SameLine(0.0f, 6.0f);
        ImGui::BeginDisabled(junkCount <= 0);
        ImGui::PushStyleColor(ImGuiCol_Button, junkCount > 0 ? ImVec4(0.56f, 0.22f, 0.12f, 0.96f) : ImVec4(0.24f, 0.18f, 0.15f, 0.85f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.74f, 0.30f, 0.16f, 1.0f));
        std::string sellLbl = junkCount > 0
            ? std::format("出售非史诗 ({}件 +{}金)##bagSellJunk", junkCount, junkGold)
            : "出售非史诗 (无)##bagSellJunk";
        if (ImGui::Button(sellLbl.c_str(), ImVec2(168.0f, 26.0f))) {
            SimCommand cmd;
            cmd.tick = sim.currentTick();
            cmd.kind = SimCommandKind::SellJunk;
            cmd.units = {heroHandle};
            cmd.slotIndex = state.junkMaxRarity;
            cmd.level = state.protectUpgradesOnSell ? 1 : 0;
            sim.submitCommand(std::move(cmd));
            audio.playSfx("sfx.gold", 0.85f);
        }
        ImGui::PopStyleColor(2);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::BeginTooltip();
            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f), "一键出售史诗以下装备 (按 50%% 返金，史诗及以上保留)");
            ImGui::BulletText("自动保护全部消耗品 (生命/法力药水、合剂等)");
            ImGui::BulletText("当前阈值: %s及以下装备",
                              state.junkMaxRarity == 0 ? "普通(白)" : (state.junkMaxRarity == 1 ? "优秀(绿)" : "史诗以下 (普通/优秀/稀有)"));
            ImGui::BulletText("保护可升级装备: %s", state.protectUpgradesOnSell ? "已开启 (不会误卖升级装)" : "已关闭");
            if (junkCount > 0) {
                ImGui::TextColored(ImVec4(0.32f, 0.96f, 0.44f, 1.0f), "本次将出售 %d 件，获得 +%d 金币", junkCount, junkGold);
            }
            ImGui::EndTooltip();
        }

        ImGui::SameLine(0.0f, 6.0f);
        static constexpr const char* kJunkTiers[3] = {"卖白装", "卖白/绿", "卖史诗以下"};
        ImGui::SetNextItemWidth(92.0f);
        ImGui::Combo("##junkTier", &state.junkMaxRarity, kJunkTiers, 3);
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::Checkbox("保升级##protUpg", &state.protectUpgradesOnSell);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("开启后，一键出售垃圾时自动保留比身上更强的可穿戴装备");
        }

        // Multi-hero party companion gear distribution bar
        if (hasCompanions) {
            ImGui::BeginDisabled(totalCompanionDist <= 0);
            ImGui::PushStyleColor(ImGuiCol_Button, totalCompanionDist > 0
                                      ? ImVec4(0.12f, 0.44f, 0.58f, 0.98f)
                                      : ImVec4(0.16f, 0.20f, 0.22f, 0.85f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.18f, 0.58f, 0.76f, 1.0f));
            std::string distLbl = totalCompanionDist > 0
                ? std::format("✦ 一键给辅助配装 ({}件)##bagDistComp", totalCompanionDist)
                : "✦ 一键给辅助配装 (暂无)##bagDistComp";
            if (ImGui::Button(distLbl.c_str(), ImVec2(210.0f, 24.0f))) {
                SimCommand cmd;
                cmd.tick = sim.currentTick();
                cmd.player = hero.owner;
                cmd.kind = SimCommandKind::DistributeGearToCompanions;
                cmd.units = {heroHandle};
                cmd.slotIndex = state.protectMainOnDistribute ? 0 : 1;
                sim.submitCommand(std::move(cmd));
                audio.playSfx("sfx.levelup", 0.78f);
            }
            ImGui::PopStyleColor(2);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::BeginTooltip();
                ImGui::TextColored(ImVec4(0.45f, 0.92f, 1.0f, 1.0f), "一键将背包中适用装备转交给 AI 辅助英雄并自动穿戴");
                ImGui::BulletText("按职业护甲、武器类型与主属性自动匹配收益最高的辅助队友");
                ImGui::BulletText("替换下来的辅助旧装备保留在辅助背包中，不会丢失");
                ImGui::BulletText("单件转交：Shift+左键 自动分配 · 右键菜单手动指定某位辅助英雄");
                ImGui::EndTooltip();
            }
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::Checkbox("保留主英雄可升级装备##protMainDist", &state.protectMainOnDistribute);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("勾选时，一键分发会跳过主英雄自己也能穿戴升级的装备，避免误转交");
            }
        }
    }

    // =========================================================================
    // 3. FILTER & SEARCH BAR (Slot / Category + Rarity Chips + Upgrade Filter)
    // =========================================================================
    {
        ImVec2 f0 = ImGui::GetCursorScreenPos();
        float fw = ImGui::GetContentRegionAvail().x;
        float fh = 64.0f;
        DrawCollectorFrame(wdl, f0, {f0.x + fw, f0.y + fh}, 5.0f, false);

        // Row 1 inside filter frame: Exact Slot Combo + Quick Category Pills + Search
        ImGui::SetCursorScreenPos({f0.x + 8.0f, f0.y + 6.0f});
        static constexpr const char* kSlotNames[14] = {
            "全部部位", "主手武器", "副手/盾牌", "头部", "胸甲", "腿甲", "脚部", "手部", "饰品", "颈部", "指环", "肩部", "消耗品", "套装件"
        };
        ImGui::TextColored(ImVec4(0.92f, 0.82f, 0.54f, 1.0f), "部位:");
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::SetNextItemWidth(104.0f);
        ImGui::Combo("##bagSlotFilter", &state.slotFilter, kSlotNames, 14);

        ImGui::SameLine(0.0f, 6.0f);
        if (state.onlyUpgrades) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.56f, 0.24f, 0.98f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.70f, 0.30f, 1.0f));
        }
        std::string upgBtnLbl = std::format("▲ 仅看升级 ({})##onlyUpg", totalUpgrades);
        if (ImGui::Button(upgBtnLbl.c_str(), ImVec2(118.0f, 22.0f))) {
            state.onlyUpgrades = !state.onlyUpgrades;
        }
        if (state.onlyUpgrades) ImGui::PopStyleColor(2);

        ImGui::SameLine(0.0f, 6.0f);
        ImGui::SetNextItemWidth(std::max(120.0f, fw - 384.0f));
        ImGui::InputTextWithHint("##bagSearch", "搜索物品 / 套装名...", state.searchBuf, sizeof(state.searchBuf));

        bool hasFilter = (state.slotFilter != 0 || state.rarityFilter >= 0 || state.onlyUpgrades || state.searchBuf[0] != '\0');
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::BeginDisabled(!hasFilter);
        if (ImGui::SmallButton("重置##rstBagFlt")) {
            state.slotFilter = 0;
            state.rarityFilter = -1;
            state.onlyUpgrades = false;
            state.searchBuf[0] = '\0';
        }
        ImGui::EndDisabled();

        // Row 2 inside filter frame: Colored WoW Rarity Chips
        ImGui::SetCursorScreenPos({f0.x + 8.0f, f0.y + 34.0f});
        ImGui::TextColored(ImVec4(0.92f, 0.82f, 0.54f, 1.0f), "品质:");
        ImGui::SameLine(0.0f, 5.0f);
        auto drawRarityChip = [&](int rVal, const char* label, ImVec4 txtCol) {
            bool sel = (state.rarityFilter == rVal);
            if (sel) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.58f, 0.42f, 0.14f, 0.98f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.72f, 0.52f, 0.18f, 1.0f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.13f, 0.11f, 0.92f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.28f, 0.22f, 0.14f, 0.96f));
            }
            ImGui::PushStyleColor(ImGuiCol_Text, txtCol);
            if (ImGui::SmallButton(std::format("{}##rchip{}", label, rVal + 1).c_str())) {
                state.rarityFilter = sel ? -1 : rVal;
            }
            ImGui::PopStyleColor(3);
        };
        drawRarityChip(-1, "全部", ImVec4(0.95f, 0.92f, 0.82f, 1.0f));
        for (int r = 0; r < 6; ++r) {
            ImGui::SameLine(0.0f, 4.0f);
            ItemRarity rr = static_cast<ItemRarity>(r);
            drawRarityChip(r, ItemRarityNameZh(rr), BagRarityVec4(rr));
        }

        ImGui::SetCursorScreenPos({f0.x, f0.y + fh + 6.0f});
    }

    // =========================================================================
    // 4. BAG PAGE TABS (Or Cross-Bag Filtered Banner)
    // =========================================================================
    const bool filterActive = (state.slotFilter != 0 || state.rarityFilter >= 0 || state.onlyUpgrades || state.searchBuf[0] != '\0');
    const int totalPages = std::max(1, hero.bagCapacity / 60);
    state.pageIdx = std::clamp(state.pageIdx, 0, totalPages - 1);

    std::vector<int> filteredIndices;
    if (filterActive) {
        for (int i = 0; i < totalSlots; ++i) {
            if (MatchesBagFilters(hero.inventory[static_cast<std::size_t>(i)], upgCache[static_cast<std::size_t>(i)], state)) {
                filteredIndices.push_back(i);
            }
        }
        ImGui::TextColored(ImVec4(0.36f, 0.92f, 1.0f, 1.0f),
                           "✦ 跨全背包筛选结果: 共找到 %zu 件匹配物品 (共 %d 格)",
                           filteredIndices.size(), hero.bagCapacity);
    } else {
        for (int p = 0; p < totalPages; ++p) {
            if (p > 0) ImGui::SameLine(0.0f, 4.0f);
            int s0 = p * 60;
            int s1 = std::min(s0 + 60, totalSlots);
            int pageUsed = 0;
            int pageUpg = 0;
            for (int k = s0; k < s1; ++k) {
                if (hero.inventory[static_cast<std::size_t>(k)].occupied) {
                    ++pageUsed;
                    if (upgCache[static_cast<std::size_t>(k)] == BagUpgradeStatus::Upgrade) ++pageUpg;
                }
            }
            bool sel = (p == state.pageIdx);
            if (sel) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.46f, 0.12f, 0.98f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.82f, 0.56f, 0.16f, 1.0f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.14f, 0.11f, 0.92f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.32f, 0.24f, 0.14f, 0.96f));
            }
            std::string pLbl = pageUpg > 0
                ? std::format("包{} ({}/60 ▲{})##bagpg{}", p + 1, pageUsed, pageUpg, p)
                : std::format("包{} ({}/60)##bagpg{}", p + 1, pageUsed, p);
            if (ImGui::SmallButton(pLbl.c_str())) {
                state.pageIdx = p;
                audio.playSfx("sfx.click", 0.55f);
            }
            ImGui::PopStyleColor(2);
        }
    }

    // =========================================================================
    // 5. BRONZE-GOLD COLLECTOR 10x6 ITEM GRID
    // =========================================================================
    const float footerH = 26.0f;
    const float gridH = std::max(260.0f, ImGui::GetContentRegionAvail().y - footerH - 4.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.078f, 0.066f, 0.056f, 0.92f));
    ImGui::BeginChild("WowCollectorBagGrid", ImVec2(0.0f, gridH), true);
    {
        ImDrawList* bdl = ImGui::GetWindowDrawList();
        const float availW = ImGui::GetContentRegionAvail().x;
        const int cols = 10;
        const float gap = 5.0f;
        const float cellSz = std::clamp(std::floor((availW - gap * (cols - 1) - 4.0f) / cols), 44.0f, 58.0f);

        auto renderBagCell = [&](int slotIdx, int visualIdx) {
            if (visualIdx % cols != 0) ImGui::SameLine(0.0f, gap);
            const auto& sl = hero.inventory[static_cast<std::size_t>(slotIdx)];
            const BagUpgradeStatus upg = upgCache[static_cast<std::size_t>(slotIdx)];
            const auto& compPrev = compCache[static_cast<std::size_t>(slotIdx)];

            ImGui::PushID(6400 + slotIdx);
            ImVec2 p0 = ImGui::GetCursorScreenPos();
            ImVec2 p1{p0.x + cellSz, p0.y + cellSz};

            if (ImGui::InvisibleButton("##cbagSock", ImVec2(cellSz, cellSz)) && sl.occupied) {
                if (sl.addRuneSocket > 0) {
                    state.pendingPunchBagSlot = slotIdx;
                    audio.playSfx("sfx.click", 0.7f);
                } else if (hasCompanions && ImGui::GetIO().KeyShift && sl.equipSlot != EquipSlot::None) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.player = hero.owner;
                    cmd.kind = SimCommandKind::TransferItemToCompanion;
                    cmd.units = {heroHandle};
                    cmd.slotIndex = slotIdx;
                    cmd.level = 0; // only equip when upgrade for a suitable companion
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.levelup", 0.72f);
                } else {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = (sl.equipSlot != EquipSlot::None) ? SimCommandKind::EquipFromInv : SimCommandKind::UseItemSlot;
                    cmd.units = {heroHandle};
                    cmd.slotIndex = slotIdx;
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.click", 0.7f);
                }
            }
            bool hov = ImGui::IsItemHovered();
            if (sl.occupied) {
                ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.08f, 0.07f, 0.06f, 0.97f));
                ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.76f, 0.59f, 0.28f, 0.92f));
                if (ImGui::BeginPopupContextItem("##bagSlotCtx", ImGuiPopupFlags_MouseButtonRight)) {
                    ImGui::TextColored(BagRarityVec4(sl.rarity), "%s", sl.displayName.c_str());
                    if (sl.equipSlot != EquipSlot::None) {
                        ImGui::SameLine(0.0f, 6.0f);
                        ImGui::TextDisabled("iLvl %d", sl.itemLevel);
                    }
                    ImGui::Separator();

                    if (ImGui::MenuItem(sl.equipSlot != EquipSlot::None ? "⚔ 穿戴到当前英雄" : "✦ 使用物品")) {
                        if (sl.addRuneSocket > 0) {
                            state.pendingPunchBagSlot = slotIdx;
                        } else {
                            SimCommand cmd;
                            cmd.tick = sim.currentTick();
                            cmd.kind = (sl.equipSlot != EquipSlot::None) ? SimCommandKind::EquipFromInv : SimCommandKind::UseItemSlot;
                            cmd.units = {heroHandle};
                            cmd.slotIndex = slotIdx;
                            sim.submitCommand(std::move(cmd));
                        }
                        audio.playSfx("sfx.click", 0.7f);
                    }

                    if (hasTransferTargets && sl.equipSlot != EquipSlot::None) {
                        ImGui::Separator();
                        if (hasCompanions && compPrev.companion.valid()) {
                            std::string autoLbl = std::format("✦ 自动转交推荐辅助 [{}] 并穿戴",
                                                              HeroClassNameZh(compPrev.companionClass));
                            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.42f, 0.94f, 1.0f, 1.0f));
                            if (ImGui::MenuItem(autoLbl.c_str())) {
                                SimCommand cmd;
                                cmd.tick = sim.currentTick();
                                cmd.player = hero.owner;
                                cmd.kind = SimCommandKind::TransferItemToCompanion;
                                cmd.units = {heroHandle, compPrev.companion};
                                cmd.slotIndex = slotIdx;
                                cmd.level = 0;
                                sim.submitCommand(std::move(cmd));
                                audio.playSfx("sfx.levelup", 0.72f);
                            }
                            ImGui::PopStyleColor();
                        }
                        ImGui::TextDisabled("手动指定转交给辅助并穿戴:");
                        for (std::size_t ci = 0; ci < partyCompanions.size(); ++ci) {
                            const auto& ce = partyCompanions[ci];
                            const bool armorOk = (sl.armorClass == ArmorClass::None ||
                                                  CanClassWearArmor(ce.view.heroClass, sl.armorClass));
                            const bool classOk = (sl.classRestriction.empty() ||
                                                  ce.view.heroClass == HeroClass::None ||
                                                  sl.classRestriction == HeroClassKey(ce.view.heroClass));
                            const bool canWear = armorOk && classOk;
                            const BagUpgradeStatus cUpg = EvaluateBagUpgrade(sl, ce.view);
                            const CompanionRole cRole = CompanionRoleForClass(ce.view.heroClass);
                            const char* statusTag = !armorOk ? " [护甲不符]"
                                                  : (!classOk ? " [职业不符]"
                                                  : (cUpg == BagUpgradeStatus::Upgrade ? "  ▲升级"
                                                  : (cUpg == BagUpgradeStatus::Equal ? "  =持平" : "  ▼较低")));
                            std::string miLbl = std::format("  -> [{}] {} Lv.{}{}##trc{}",
                                                            CompanionRoleTagZh(cRole),
                                                            HeroClassNameZh(ce.view.heroClass),
                                                            ce.view.heroLevel,
                                                            statusTag, ci);
                            ImVec4 txtCol = !canWear ? ImVec4(0.55f, 0.45f, 0.45f, 0.75f)
                                          : (cUpg == BagUpgradeStatus::Upgrade
                                             ? ImVec4(0.36f, 0.96f, 0.56f, 1.0f)
                                             : BagClassColor(ce.view.heroClass));
                            ImGui::PushStyleColor(ImGuiCol_Text, txtCol);
                            if (ImGui::MenuItem(miLbl.c_str(), nullptr, false, canWear)) {
                                SimCommand cmd;
                                cmd.tick = sim.currentTick();
                                cmd.player = hero.owner;
                                cmd.kind = SimCommandKind::TransferItemToCompanion;
                                cmd.units = {heroHandle, ce.handle};
                                cmd.slotIndex = slotIdx;
                                cmd.level = 1; // allowNonUpgrade = true (explicit manual transfer)
                                sim.submitCommand(std::move(cmd));
                                audio.playSfx("sfx.levelup", 0.72f);
                            }
                            ImGui::PopStyleColor();
                        }
                    } else if (hasTransferTargets && sl.equipSlot == EquipSlot::None && sl.itemKind == "consumable") {
                        ImGui::Separator();
                        ImGui::TextDisabled("转交消耗品给辅助:");
                        for (std::size_t ci = 0; ci < partyCompanions.size(); ++ci) {
                            const auto& ce = partyCompanions[ci];
                            const CompanionRole cRole = CompanionRoleForClass(ce.view.heroClass);
                            std::string miLbl = std::format("  -> [{}] {} Lv.{}##trcons{}",
                                                            CompanionRoleTagZh(cRole),
                                                            HeroClassNameZh(ce.view.heroClass),
                                                            ce.view.heroLevel, ci);
                            ImGui::PushStyleColor(ImGuiCol_Text, BagClassColor(ce.view.heroClass));
                            if (ImGui::MenuItem(miLbl.c_str())) {
                                SimCommand cmd;
                                cmd.tick = sim.currentTick();
                                cmd.player = hero.owner;
                                cmd.kind = SimCommandKind::TransferItemToCompanion;
                                cmd.units = {heroHandle, ce.handle};
                                cmd.slotIndex = slotIdx;
                                cmd.level = 1;
                                sim.submitCommand(std::move(cmd));
                                audio.playSfx("sfx.click", 0.7f);
                            }
                            ImGui::PopStyleColor();
                        }
                    }

                    ImGui::Separator();
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.40f, 1.0f));
                    if (ImGui::MenuItem("✕ 丢弃到地面")) {
                        SimCommand cmd;
                        cmd.tick = sim.currentTick();
                        cmd.kind = SimCommandKind::DropItemSlot;
                        cmd.units = {heroHandle};
                        cmd.slotIndex = slotIdx;
                        sim.submitCommand(std::move(cmd));
                        audio.playSfx("sfx.click", 0.65f);
                    }
                    ImGui::PopStyleColor();
                    ImGui::EndPopup();
                }
                ImGui::PopStyleColor(2);
            }

            // Recessed bronze-obsidian slot socket
            bdl->AddRectFilledMultiColor(p0, p1,
                                         IM_COL32(22, 18, 16, 245), IM_COL32(22, 18, 16, 245),
                                         IM_COL32(11, 10, 9, 250),  IM_COL32(11, 10, 9, 250));

            if (sl.occupied) {
                Color4 rc = ItemRarityColor(sl.rarity);
                ImU32 rCol = BagRarityU32(sl.rarity, 255);
                auto itTex = renderer.getHdItemIconTexture(sl.itemId);
                ImU32 imgTint = (upg == BagUpgradeStatus::IncompatibleArmor)
                                ? IM_COL32(195, 130, 130, 215)
                                : IM_COL32_WHITE;
                if (itTex) {
                    bdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(itTex)),
                                         {p0.x + 2.5f, p0.y + 2.5f}, {p1.x - 2.5f, p1.y - 2.5f},
                                         {0, 0}, {1, 1}, imgTint, 4.0f);
                } else {
                    bdl->AddRectFilled({p0.x + 2.5f, p0.y + 2.5f}, {p1.x - 2.5f, p1.y - 2.5f},
                                       IM_COL32(static_cast<int>(rc.r * 92), static_cast<int>(rc.g * 92), static_cast<int>(rc.b * 92), 220), 4.0f);
                    std::string sh = sl.displayName.substr(0, std::min<std::size_t>(sl.displayName.size(), 6));
                    bdl->AddText({p0.x + 4.0f, p0.y + cellSz * 0.34f}, IM_COL32(255, 245, 220, 255), sh.c_str());
                }

                // Epic / Legendary / Mythic shimmer aura
                if (sl.rarity >= ItemRarity::Epic) {
                    float pulse = 0.50f + 0.50f * std::sin(animTimeSec * 3.0f + static_cast<float>(slotIdx) * 0.4f);
                    bdl->AddRect({p0.x - 1.5f, p0.y - 1.5f}, {p1.x + 1.5f, p1.y + 1.5f},
                                 BagRarityU32(sl.rarity, static_cast<int>(55.0f + 80.0f * pulse)), 5.5f, 0, 1.8f);
                }

                // Subtle emerald shimmer for wearable upgrades (or cyan shimmer for companion upgrades)
                const bool showCompUpg = (hasCompanions && compPrev.companion.valid() && upg != BagUpgradeStatus::Upgrade);
                if (upg == BagUpgradeStatus::Upgrade) {
                    float upPulse = 0.45f + 0.55f * std::sin(animTimeSec * 4.4f + static_cast<float>(slotIdx));
                    bdl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f},
                                 IM_COL32(72, 248, 108, static_cast<int>(90.0f + 120.0f * upPulse)), 4.0f, 0, 1.5f);
                } else if (showCompUpg) {
                    float cPulse = 0.45f + 0.55f * std::sin(animTimeSec * 4.0f + static_cast<float>(slotIdx));
                    bdl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f},
                                 IM_COL32(82, 224, 255, static_cast<int>(85.0f + 115.0f * cPulse)), 4.0f, 0, 1.5f);
                }

                // Rarity crisp border (hover highlights bright gold)
                bdl->AddRect(p0, p1, hov ? IM_COL32(255, 232, 128, 255) : rCol, 4.5f, 0, hov ? 2.3f : 1.7f);

                // v48: shared consumable-use cooldown overlay (potions / magic potions share one cooldown)
                if (sl.useCooldownSec > 0.01f && hero.itemUseCooldownRemainSec > 0.01f) {
                    bdl->AddRectFilled({p0.x + 2.5f, p0.y + 2.5f}, {p1.x - 2.5f, p1.y - 2.5f}, IM_COL32(8, 8, 12, 168), 4.0f);
                    std::string cdStr = std::format("{:.1f}s", hero.itemUseCooldownRemainSec);
                    ImVec2 csz = ImGui::CalcTextSize(cdStr.c_str());
                    bdl->AddText({p0.x + (cellSz - csz.x) * 0.5f, p0.y + (cellSz - csz.y) * 0.5f},
                                 IM_COL32(255, 214, 120, 255), cdStr.c_str());
                }

                // Top-left indicator: Green Up-Arrow (Main Upgrade) -> Cyan Up-Arrow (Companion Upgrade) -> Red X (Incompatible)
                if (upg == BagUpgradeStatus::Upgrade) {
                    DrawUpgradeArrowBadge(bdl, p0, animTimeSec);
                } else if (showCompUpg) {
                    DrawCompanionUpgradeBadge(bdl, p0, animTimeSec);
                } else if (upg == BagUpgradeStatus::IncompatibleArmor) {
                    DrawIncompatibleBadge(bdl, p0);
                }

                // Top-right golden set diamond pip
                if (!sl.setId.empty()) {
                    ImVec2 dc{p1.x - 8.0f, p0.y + 8.0f};
                    bdl->AddQuadFilled({dc.x, dc.y - 4.5f}, {dc.x + 4.5f, dc.y},
                                       {dc.x, dc.y + 4.5f}, {dc.x - 4.5f, dc.y}, IM_COL32(255, 214, 72, 245));
                    bdl->AddQuad({dc.x, dc.y - 4.5f}, {dc.x + 4.5f, dc.y},
                                 {dc.x, dc.y + 4.5f}, {dc.x - 4.5f, dc.y}, IM_COL32(24, 18, 8, 240), 1.0f);
                }

                // Bottom-left tiny iLvl badge for equipment
                if (sl.equipSlot != EquipSlot::None) {
                    std::string lvStr = std::format("{}", sl.itemLevel);
                    ImVec2 lvSz = ImGui::CalcTextSize(lvStr.c_str());
                    bdl->AddRectFilled({p0.x + 2.0f, p1.y - lvSz.y - 1.0f}, {p0.x + lvSz.x + 5.0f, p1.y - 2.0f},
                                       IM_COL32(8, 7, 6, 205), 2.5f);
                    bdl->AddText({p0.x + 3.5f, p1.y - lvSz.y - 1.5f}, IM_COL32(255, 220, 96, 255), lvStr.c_str());
                }

                // Bottom-right charges or stack count
                int badgeNum = (sl.charges > 0) ? sl.charges : ((sl.stackCount > 1) ? sl.stackCount : 0);
                if (badgeNum > 0) {
                    std::string numStr = std::format("{}", badgeNum);
                    ImVec2 nts = ImGui::CalcTextSize(numStr.c_str());
                    bdl->AddRectFilled({p1.x - nts.x - 5.0f, p1.y - nts.y - 1.0f}, {p1.x - 2.0f, p1.y - 2.0f},
                                       IM_COL32(8, 7, 6, 215), 2.5f);
                    bdl->AddText({p1.x - nts.x - 3.5f, p1.y - nts.y - 1.5f}, IM_COL32(255, 255, 255, 255), numStr.c_str());
                }

                if (hov && !ImGui::IsPopupOpen("##bagSlotCtx")) {
                    DrawWowItemTooltip(sl, hero, sim.objectDB(), renderer, slotIdx, true, 0);
                    if (hasTransferTargets && (sl.equipSlot != EquipSlot::None || sl.itemKind == "consumable")) {
                        ImGui::BeginTooltip();
                        ImGui::Separator();
                        if (hasCompanions && compPrev.companion.valid()) {
                            ImGui::TextColored(ImVec4(0.42f, 0.92f, 1.0f, 1.0f),
                                               "✦ 辅助升级推荐: 适合 [%s] (Shift+左键 自动转交 · 右键 指定队友)",
                                               HeroClassNameZh(compPrev.companionClass));
                        } else {
                            ImGui::TextColored(ImVec4(0.58f, 0.86f, 0.98f, 1.0f),
                                               "✦ 右键菜单可手动指定转交给小队辅助英雄%s",
                                               sl.equipSlot != EquipSlot::None ? "并穿戴" : "");
                        }
                        ImGui::EndTooltip();
                    }
                }
            } else {
                // Empty bronze-etched socket
                bdl->AddRect(p0, p1, hov ? IM_COL32(196, 160, 88, 215) : IM_COL32(94, 76, 46, 165), 4.5f, 0, 1.15f);
                bdl->AddRect({p0.x + 3.0f, p0.y + 3.0f}, {p1.x - 3.0f, p1.y - 3.0f}, IM_COL32(48, 38, 24, 95), 3.0f, 0, 1.0f);
                bdl->AddText({p0.x + 4.0f, p0.y + 2.0f}, IM_COL32(118, 104, 82, 130), std::to_string(slotIdx + 1).c_str());
            }

            ImGui::PopID();
        };

        if (filterActive) {
            if (filteredIndices.empty()) {
                ImGui::Spacing();
                ImGui::TextDisabled("  没有符合当前部位 / 品质 / 搜索条件的物品。点击“重置”可查看全部行囊。");
            } else {
                for (int fi = 0; fi < static_cast<int>(filteredIndices.size()); ++fi) {
                    renderBagCell(filteredIndices[static_cast<std::size_t>(fi)], fi);
                }
            }
        } else {
            int startSlot = state.pageIdx * 60;
            int endSlot = std::min(startSlot + 60, totalSlots);
            for (int i = startSlot; i < endSlot; ++i) {
                renderBagCell(i, i - startSlot);
            }
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // 打孔道具：选择目标装备面板（仅限传奇/神话品质）
    if (state.pendingPunchBagSlot >= 0) {
        const int ps = state.pendingPunchBagSlot;
        const bool valid = ps < static_cast<int>(hero.inventory.size()) &&
                           hero.inventory[static_cast<std::size_t>(ps)].occupied &&
                           hero.inventory[static_cast<std::size_t>(ps)].addRuneSocket > 0;
        if (!valid) {
            state.pendingPunchBagSlot = -1;
        } else {
            ImGui::BeginChild("##socketPunchPicker", ImVec2(0.0f, 185.0f), true);
            ImGui::TextColored(ImVec4(1.0f, 0.80f, 0.28f, 1.0f), "选择要打孔的已穿戴装备（仅限传奇/神话品质，最多 %d 孔）:", static_cast<int>(kRuneSocketCap));
            ImGui::SameLine(0.0f, 12.0f);
            if (ImGui::SmallButton("取消##cancelPunch")) state.pendingPunchBagSlot = -1;
            ImGui::Separator();
            int eligible = 0;
            for (const auto& es : hero.equipment) {
                if (!es.occupied || es.rarity < ItemRarity::Legendary) continue;
                ++eligible;
                int32_t filled = 0;
                for (int32_t k = 0; k < es.runeSockets && k < static_cast<int32_t>(es.runes.size()); ++k) {
                    if (!es.runes[static_cast<std::size_t>(k)].empty()) ++filled;
                }
                const bool full = (es.runeSockets >= static_cast<int32_t>(kRuneSocketCap));
                ImGui::BeginDisabled(full);
                ImGui::PushID(9000 + static_cast<int32_t>(es.slot));
                std::string lbl = std::format("{} · {}（已镶 {}/{} 孔）##btn",
                                              es.displayName.c_str(), ItemRarityNameZh(es.rarity), filled, es.runeSockets);
                if (ImGui::Button(lbl.c_str(), ImVec2(330.0f, 24.0f))) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::UseItemSlot;
                    cmd.units = {heroHandle};
                    cmd.slotIndex = ps;
                    cmd.level = static_cast<int32_t>(es.slot);
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.levelup", 0.75f);
                    state.pendingPunchBagSlot = -1;
                }
                ImGui::PopID();
                ImGui::EndDisabled();
                ImGui::SameLine(0.0f, 10.0f);
                if (full) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.35f, 1.0f), "孔已满");
                else ImGui::TextDisabled("孔位: %d/%d", es.runeSockets - filled, es.runeSockets);
            }
            if (eligible == 0) ImGui::TextDisabled("当前未穿戴任何传奇或神话品质的装备。");
            ImGui::EndChild();
        }
    }

    // =========================================================================
    // 6. FOOTER LEGEND STRIP
    // =========================================================================
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.32f, 0.96f, 0.44f, 1.0f), "▲ 绿标=主升级");
    if (hasCompanions) {
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextColored(ImVec4(0.40f, 0.92f, 1.0f, 1.0f), "▲ 青标=辅助升级");
    }
    ImGui::SameLine(0.0f, 10.0f);
    ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.38f, 1.0f), "✕ 红叉=护甲不符");
    ImGui::SameLine(0.0f, 10.0f);
    ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.30f, 1.0f), "◆ 金菱=套装");
    ImGui::SameLine(0.0f, 10.0f);
    ImGui::TextDisabled(hasTransferTargets
                            ? "左键:穿戴/使用 · Shift+左键:自动转交 · 右键:指定辅助/丢弃"
                            : "左键:穿戴/使用 · 右键:操作菜单");

    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

} // namespace wce
