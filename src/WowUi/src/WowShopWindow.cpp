#include "WowUi/WowShopWindow.hpp"
#include "WowUi/WowCharacterSheet.hpp"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <string>
#include <vector>

namespace wce {
namespace {

enum class ShopUpgradeStatus : uint8_t {
    None = 0,
    Upgrade,
    Equal,
    Downgrade,
    IncompatibleArmor
};

ImVec4 ShopRarityVec4(ItemRarity r) {
    Color4 c = ItemRarityColor(r);
    return ImVec4(c.r, c.g, c.b, 1.0f);
}

ImU32 ShopRarityU32(ItemRarity r, int alpha = 255) {
    Color4 c = ItemRarityColor(r);
    return IM_COL32(static_cast<int>(c.r * 255.0f),
                    static_cast<int>(c.g * 255.0f),
                    static_cast<int>(c.b * 255.0f),
                    alpha);
}

void DrawMerchantFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding = 6.0f, bool ornateGold = true) {
    dl->AddRectFilledMultiColor(p0, p1,
                                IM_COL32(28, 23, 19, 242), IM_COL32(28, 23, 19, 242),
                                IM_COL32(13, 11, 10, 248), IM_COL32(13, 11, 10, 248));
    dl->AddRect(p0, p1,
                ornateGold ? IM_COL32(204, 162, 76, 238) : IM_COL32(136, 108, 58, 210),
                rounding, 0, ornateGold ? 1.6f : 1.2f);
    dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f},
                IM_COL32(255, 226, 145, 40), std::max(0.0f, rounding - 1.0f), 0, 1.0f);
}

template <typename T>
float ComputeShopItemPowerScore(const T& x) noexcept {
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

ItemSlotView BuildItemSlotFromShop(const ShopItemView& si, const BakedObjectDB& db) {
    ItemSlotView v;
    v.slot = -1;
    v.occupied = true;
    v.itemId = si.itemId;
    v.displayName = si.displayName;
    v.rarity = si.rarity;
    v.itemLevel = si.itemLevel;
    v.reqHeroLevel = si.reqHeroLevel;
    v.goldCost = si.effectiveGoldCost > 0 ? si.effectiveGoldCost : si.goldCost;
    if (const auto* ip = db.getItemById(ProtoId(si.itemId))) {
        v.itemKind = ip->itemKind;
        v.equipSlot = ip->equipSlot;
        v.armorClass = ip->armorClass;
        v.handedness = ip->handedness;
        v.charges = ip->maxCharges;
        v.weaponMinDmg = ip->weaponMinDmg;
        v.weaponMaxDmg = ip->weaponMaxDmg;
        v.weaponAspd = ip->weaponAttackSpeed;
        v.weaponRangeBonus = ip->weaponRangeBonus;
        v.blockChance = ip->blockChance;
        v.blockValue = ip->blockValue;
        v.bonusHp = ip->bonusHp;
        v.bonusMana = ip->bonusMana;
        v.bonusStr = ip->bonusStr;
        v.bonusAgi = ip->bonusAgi;
        v.bonusInt = ip->bonusInt;
        v.bonusSta = ip->bonusSta;
        v.bonusSpi = ip->bonusSpi;
        v.bonusDamage = ip->bonusDamage;
        v.bonusAttackPower = ip->bonusAttackPower;
        v.bonusSpellDamage = ip->bonusSpellDamage;
        v.bonusArmor = ip->bonusArmor;
        v.bonusSpeedPct = ip->bonusSpeedPct;
        v.bonusAspdPct = ip->bonusAspdPct;
        v.bonusCrit = ip->bonusCrit;
        v.bonusDodge = ip->bonusDodge;
        v.bonusHit = ip->bonusHit;
        v.bonusSpellHit = ip->bonusSpellHit;
        v.bonusMagicResist = ip->bonusMagicResist;
        v.healOnUse = ip->healOnUse;
        v.manaOnUse = ip->manaOnUse;
        v.healPctOnUse = ip->healPctOnUse;
        v.manaPctOnUse = ip->manaPctOnUse;
        v.useCooldownSec = ip->useCooldownSec;
        v.setId = ip->setIdStr;
        v.classRestriction = ip->classRestriction;
        if (!ip->setIdStr.empty()) {
            if (const auto* sp = db.getSetById(ProtoId(ip->setIdStr))) {
                v.setName = db.stringTable().lookup(sp->nameKey);
            }
        }
    }
    return v;
}

// A hero only sees gear it can actually wear: its own armor class (warrior = plate only) and
// class-locked set pieces of its own class.
bool ShopItemUsableByHero(const ItemSlotView& iv, HeroClass hc) noexcept {
    if (hc == HeroClass::None) return true;
    if (iv.equipSlot == EquipSlot::None) return true; // consumables / materials
    if (!iv.classRestriction.empty() && iv.classRestriction != HeroClassKey(hc)) return false;
    return CanClassWearArmor(hc, iv.armorClass);
}

ShopUpgradeStatus EvaluateShopUpgrade(const ItemSlotView& sl, const UnitInspectorView* hero) noexcept {
    if (!hero || !hero->isHero || !sl.occupied || sl.equipSlot == EquipSlot::None) return ShopUpgradeStatus::None;
    if (!sl.classRestriction.empty() && sl.classRestriction != HeroClassKey(hero->heroClass))
        return ShopUpgradeStatus::IncompatibleArmor;
    if (!CanClassWearArmor(hero->heroClass, sl.armorClass)) return ShopUpgradeStatus::IncompatibleArmor;

    std::size_t idx = static_cast<std::size_t>(sl.equipSlot);
    if (sl.equipSlot == EquipSlot::Ring1) {
        const auto& r1 = hero->equipment[static_cast<std::size_t>(EquipSlot::Ring1)];
        const auto& r2 = hero->equipment[static_cast<std::size_t>(EquipSlot::Ring2)];
        if (!r1.occupied) idx = static_cast<std::size_t>(EquipSlot::Ring1);
        else if (!r2.occupied) idx = static_cast<std::size_t>(EquipSlot::Ring2);
        else idx = (r1.itemLevel <= r2.itemLevel) ? static_cast<std::size_t>(EquipSlot::Ring1)
                                                 : static_cast<std::size_t>(EquipSlot::Ring2);
    }
    if (idx >= hero->equipment.size()) return ShopUpgradeStatus::None;
    const auto& cur = hero->equipment[idx];
    if (!cur.occupied) {
        if (sl.equipSlot == EquipSlot::OffHand && cur.lockedByTwoHand) {
            const auto& mh = hero->equipment[static_cast<std::size_t>(EquipSlot::MainHand)];
            if (mh.occupied && sl.itemLevel <= mh.itemLevel) return ShopUpgradeStatus::Downgrade;
        }
        return ShopUpgradeStatus::Upgrade;
    }

    int32_t cmpIlvl = cur.itemLevel;
    float cmpScore = ComputeShopItemPowerScore(cur);
    if (sl.equipSlot == EquipSlot::MainHand && sl.handedness == WeaponHandedness::TwoHand) {
        const auto& oh = hero->equipment[static_cast<std::size_t>(EquipSlot::OffHand)];
        if (oh.occupied) {
            cmpIlvl = std::max(cmpIlvl, oh.itemLevel);
            cmpScore += ComputeShopItemPowerScore(oh);
        }
    }

    if (sl.itemLevel > cmpIlvl) return ShopUpgradeStatus::Upgrade;
    if (sl.itemLevel < cmpIlvl) return ShopUpgradeStatus::Downgrade;
    float candScore = ComputeShopItemPowerScore(sl);
    if (candScore > cmpScore + 1.5f) return ShopUpgradeStatus::Upgrade;
    if (candScore + 1.5f < cmpScore) return ShopUpgradeStatus::Downgrade;
    return ShopUpgradeStatus::Equal;
}

bool IsShopJunkCandidate(const ItemSlotView& sl,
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

bool CaseInsensitiveContainsShop(std::string_view haystack, std::string_view needle) {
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

bool MatchesShopFilters(const ItemSlotView& iv,
                        ShopUpgradeStatus upg,
                        const UnitInspectorView* hero,
                        const WowShopWindowState& st) {
    if (hero && hero->isHero && !ShopItemUsableByHero(iv, hero->heroClass)) return false;
    if (st.rarityFilter >= 0 && static_cast<int>(iv.rarity) != st.rarityFilter) return false;

    switch (st.categoryFilter) {
        case 0: break; // 全部
        case 1: // 武器
            if (iv.equipSlot != EquipSlot::MainHand && iv.equipSlot != EquipSlot::OffHand) return false;
            break;
        case 2: // 防具与饰品
            if (iv.equipSlot == EquipSlot::None || iv.equipSlot == EquipSlot::MainHand || iv.equipSlot == EquipSlot::OffHand)
                return false;
            break;
        case 3: // 消耗品
            if (iv.equipSlot != EquipSlot::None) return false;
            break;
        case 4: // 套装装备
            if (iv.equipSlot == EquipSlot::None || iv.setName.empty()) return false;
            break;
        case 5: // 仅看升级
            if (upg != ShopUpgradeStatus::Upgrade) return false;
            break;
        default: break;
    }

    if (st.searchBuf[0] != '\0') {
        std::string_view q(st.searchBuf);
        if (!CaseInsensitiveContainsShop(iv.displayName, q) &&
            !CaseInsensitiveContainsShop(iv.setName, q) &&
            !CaseInsensitiveContainsShop(iv.itemId, q)) {
            return false;
        }
    }
    return true;
}

void DrawShopUpgradeArrow(ImDrawList* dl, ImVec2 p0, float animTimeSec) {
    float bob = std::sin(animTimeSec * 5.2f) * 1.1f;
    ImVec2 b0{p0.x + 2.0f, p0.y + 2.0f};
    ImVec2 b1{p0.x + 16.0f, p0.y + 16.0f};
    dl->AddRectFilled(b0, b1, IM_COL32(10, 42, 16, 235), 3.0f);
    dl->AddRect(b0, b1, IM_COL32(72, 248, 108, 255), 3.0f, 0, 1.2f);
    ImVec2 tip{b0.x + 7.0f, b0.y + 2.8f + bob};
    ImVec2 bl{b0.x + 2.4f, b0.y + 9.4f + bob};
    ImVec2 br{b0.x + 11.6f, b0.y + 9.4f + bob};
    dl->AddTriangleFilled(tip, bl, br, IM_COL32(78, 255, 112, 255));
    dl->AddRectFilled({b0.x + 5.5f, b0.y + 8.6f + bob}, {b0.x + 8.5f, b0.y + 12.2f + bob}, IM_COL32(78, 255, 112, 255));
}

void DrawShopIncompatibleX(ImDrawList* dl, ImVec2 p0) {
    ImVec2 b0{p0.x + 2.0f, p0.y + 2.0f};
    ImVec2 b1{p0.x + 15.0f, p0.y + 15.0f};
    dl->AddRectFilled(b0, b1, IM_COL32(58, 12, 12, 230), 3.0f);
    dl->AddRect(b0, b1, IM_COL32(238, 72, 62, 245), 3.0f, 0, 1.1f);
    dl->AddLine({b0.x + 3.5f, b0.y + 3.5f}, {b1.x - 3.5f, b1.y - 3.5f}, IM_COL32(255, 102, 92, 255), 1.5f);
    dl->AddLine({b1.x - 3.5f, b0.y + 3.5f}, {b0.x + 3.5f, b1.y - 3.5f}, IM_COL32(255, 102, 92, 255), 1.5f);
}

} // namespace

void DrawWowShopWindow(bool* pOpen,
                       WowShopWindowState& state,
                       const UnitInspectorView* hero,
                       EntityHandle heroHandle,
                       SimWorld& sim,
                       SceneRenderer& renderer,
                       AudioEngine& audio,
                       float animTimeSec,
                       bool* pOpenEnchanter) {
    if (!pOpen || !*pOpen) return;

    ImGui::SetNextWindowSize(ImVec2(940.0f, 600.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(820.0f, 520.0f), ImVec2(1320.0f, 860.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.064f, 0.056f, 0.050f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.76f, 0.59f, 0.28f, 0.92f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.8f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));

    if (!ImGui::Begin("艾泽拉斯商行 — 中立 NPC 商店与交易行 [B]", pOpen, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    ImDrawList* wdl = ImGui::GetWindowDrawList();
    auto shops = sim.allShopNpcs();
    const int32_t shopPlayer = (hero != nullptr && hero->owner > 0) ? hero->owner : 1;
    const int32_t playerGold = sim.getGold(shopPlayer);
    const int32_t playerLumber = sim.getLumber(shopPlayer);
    const bool hasHero = (hero != nullptr && hero->isHero && heroHandle.valid());

    if (shops.empty()) {
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        DrawMerchantFrame(wdl, p0, {p0.x + w, p0.y + 112.0f}, 6.0f, true);
        ImGui::SetCursorScreenPos({p0.x + 16.0f, p0.y + 18.0f});
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.30f, 1.0f), "当前地图中暂无中立商店 NPC。");
        ImGui::SetCursorScreenPos({p0.x + 16.0f, p0.y + 44.0f});
        ImGui::TextDisabled("可在编辑器中放置地精百货商人、传奇铁匠铺或军需官 NPC，再按 [B] 开启交易。");
        if (pOpenEnchanter) {
            ImGui::SetCursorScreenPos({p0.x + 16.0f, p0.y + 72.0f});
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.42f, 0.22f, 0.62f, 0.96f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.56f, 0.32f, 0.80f, 1.0f));
            if (ImGui::SmallButton("✦ 打开附魔商人 [Shift+E]##openEnchEmpty")) {
                *pOpenEnchanter = true;
                if (pOpen) *pOpen = false;
                audio.playSfx("sfx.click", 0.75f);
            }
            ImGui::PopStyleColor(2);
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    // 同一类型的分店（多个城镇各放置了一座地精商店/铁匠铺）合并为一个标签；
    // 标签上只显示离英雄最近的那一家，避免顶部出现一长串同名重复按钮。
    struct ShopGroup {
        std::string name;
        std::vector<int> members;
    };
    std::vector<ShopGroup> shopGroups;
    shopGroups.reserve(shops.size());
    for (int si = 0; si < static_cast<int>(shops.size()); ++si) {
        auto sv = sim.inspectShop(shops[static_cast<std::size_t>(si)]);
        std::string name = sv ? sv->displayName : std::format("商店 {}", si + 1);
        auto it = std::find_if(shopGroups.begin(), shopGroups.end(),
                               [&](const ShopGroup& g) { return g.name == name; });
        if (it == shopGroups.end()) {
            shopGroups.push_back({std::move(name), {si}});
        } else {
            it->members.push_back(si);
        }
    }
    auto nearestShopInGroup = [&](const std::vector<int>& members) -> int {
        if (members.empty()) return 0;
        if (!hasHero) return members.front();
        int best = members.front();
        float bestD2 = 1e30f;
        for (int si : members) {
            auto sv = sim.inspectShop(shops[static_cast<std::size_t>(si)]);
            if (!sv) continue;
            const float d2 = Vec2::distanceSq(hero->pos, sv->pos);
            if (d2 < bestD2) {
                bestD2 = d2;
                best = si;
            }
        }
        return best;
    };

    if (!state.activeShopChosen || state.activeShopIdx < 0 ||
        state.activeShopIdx >= static_cast<int>(shops.size())) {
        // 首次打开（或原商店失效）：自动选离英雄最近的一家，而不是硬编码列表第 0 家。
        if (hasHero) {
            int bestIdx = 0;
            float bestD2 = 1e30f;
            for (int si = 0; si < static_cast<int>(shops.size()); ++si) {
                auto sv = sim.inspectShop(shops[static_cast<std::size_t>(si)]);
                if (!sv) continue;
                const float d2 = Vec2::distanceSq(hero->pos, sv->pos);
                if (d2 < bestD2) {
                    bestD2 = d2;
                    bestIdx = si;
                }
            }
            state.activeShopIdx = bestIdx;
        } else {
            state.activeShopIdx = 0;
        }
        state.activeShopChosen = true;
    }
    // 若当前选中的商店所在分组内出现了更近的分店（例如英雄已走到另一座城镇），
    // 保持选中的商店类型不变，但自动切换到该类型离英雄最近的分店。
    {
        const std::string activeName = [&]() {
            auto sv = sim.inspectShop(shops[static_cast<std::size_t>(state.activeShopIdx)]);
            return sv ? sv->displayName : std::string();
        }();
        if (hasHero && !activeName.empty()) {
            for (const auto& g : shopGroups) {
                if (g.name != activeName) continue;
                const int nearIdx = nearestShopInGroup(g.members);
                const int curIdx = state.activeShopIdx;
                auto curSv = sim.inspectShop(shops[static_cast<std::size_t>(curIdx)]);
                auto nearSv = sim.inspectShop(shops[static_cast<std::size_t>(nearIdx)]);
                if (curSv && nearSv && Vec2::distanceSq(hero->pos, nearSv->pos) + 1.0f <
                        Vec2::distanceSq(hero->pos, curSv->pos)) {
                    state.activeShopIdx = nearIdx;
                }
                break;
            }
        }
    }
    EntityHandle shopH = shops[static_cast<std::size_t>(state.activeShopIdx)];
    auto shopOpt = sim.inspectShop(shopH);
    auto shopUnitOpt = sim.inspectUnit(shopH);
    if (!shopOpt) {
        ImGui::TextDisabled("无法读取商店数据。");
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }
    const auto& sh = *shopOpt;
    const float dist = hasHero ? Vec2::distance(hero->pos, sh.pos) : 999.0f;
    const bool inRange = hasHero && (dist <= sh.interactRange);

    // =========================================================================
    // 1. TOP ORNATE MERCHANT BANNER (Portrait + Shop Tabs + Distance + Currency)
    // =========================================================================
    {
        ImVec2 h0 = ImGui::GetCursorScreenPos();
        float hw = ImGui::GetContentRegionAvail().x;
        float hh = 64.0f;
        ImVec2 h1{h0.x + hw, h0.y + hh};
        DrawMerchantFrame(wdl, h0, h1, 6.0f, true);

        // Merchant circular portrait medallion
        ImVec2 medC{h0.x + 32.0f, h0.y + hh * 0.5f};
        wdl->AddCircleFilled(medC, 23.0f, IM_COL32(16, 13, 11, 250), 28);
        std::string shopModel = (shopUnitOpt && !shopUnitOpt->modelKind.empty()) ? shopUnitOpt->modelKind : "goblin_shop";
        auto portTex = renderer.getHdPortraitTexture(shopModel);
        if (portTex) {
            wdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(portTex)),
                                 {medC.x - 20.0f, medC.y - 20.0f}, {medC.x + 20.0f, medC.y + 20.0f},
                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 20.0f);
        }
        wdl->AddCircle(medC, 23.0f, IM_COL32(224, 180, 84, 255), 28, 2.2f);

        // Shop switcher pills on row 1 (one tab per merchant type; nearest branch selected automatically)
        ImGui::SetCursorScreenPos({h0.x + 64.0f, h0.y + 7.0f});
        for (int gi = 0; gi < static_cast<int>(shopGroups.size()); ++gi) {
            if (gi > 0) ImGui::SameLine(0.0f, 6.0f);
            const auto& group = shopGroups[static_cast<std::size_t>(gi)];
            bool sel = std::find(group.members.begin(), group.members.end(), state.activeShopIdx) != group.members.end();
            std::string lbl = std::format("{}##wshopg{}", group.name, gi);
            if (sel) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.46f, 0.12f, 0.98f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.84f, 0.58f, 0.16f, 1.0f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.14f, 0.11f, 0.92f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.32f, 0.24f, 0.14f, 0.96f));
            }
            if (ImGui::SmallButton(lbl.c_str())) {
                const int pick = nearestShopInGroup(group.members);
                state.activeShopIdx = pick;
                state.activeShopChosen = true;
                audio.playSfx("sfx.click", 0.6f);
                // 点击商店标签即自动前往该类型离英雄最近的分店（之前只切页不移动，看起来像“永远到不了”）。
                if (hasHero) {
                    if (auto sv = sim.inspectShop(shops[static_cast<std::size_t>(pick)])) {
                        sim.approachMerchant(heroHandle, sv->pos, sv->interactRange);
                    }
                }
            }
            if (ImGui::IsItemHovered() && group.members.size() > 1) {
                ImGui::SetTooltip("%s\n该类型全图共有 %d 处，已自动选择离英雄最近的一处；点击可直接前往",
                                  group.name.c_str(), static_cast<int>(group.members.size()));
            }
            ImGui::PopStyleColor(2);
        }
        if (pOpenEnchanter) {
            if (!shopGroups.empty()) ImGui::SameLine(0.0f, 12.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.42f, 0.22f, 0.62f, 0.96f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.56f, 0.32f, 0.80f, 1.0f));
            if (ImGui::SmallButton("✦ 附魔商人 [Shift+E]##openEnchFromShop")) {
                *pOpenEnchanter = true;
                if (pOpen) *pOpen = false;
                audio.playSfx("sfx.click", 0.75f);
                // 点附魔商人标签时顺便自动前往离英雄最近的附魔商人（交互范围内自动停止）。
                if (hasHero) {
                    const auto enchNpcs = sim.allEnchanterNpcs();
                    EntityHandle bestEnch = kInvalidEntity;
                    Vec2 bestEnchPos{};
                    float bestD2 = 1e30f;
                    for (EntityHandle eh : enchNpcs) {
                        if (auto ev = sim.inspectUnit(eh)) {
                            const float d2 = Vec2::distanceSq(hero->pos, ev->pos);
                            if (d2 < bestD2) { bestD2 = d2; bestEnch = eh; bestEnchPos = ev->pos; }
                        }
                    }
                    if (bestEnch.valid()) sim.approachMerchant(heroHandle, bestEnchPos, 12.0f);
                }
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("打开附魔商人：装备分解 → 附魔与宝石镶嵌（Shift+E）");
            }
            ImGui::PopStyleColor(2);
        }

        // Row 2: Range indicator + Go-to-Shop button
        ImGui::SetCursorScreenPos({h0.x + 64.0f, h0.y + 34.0f});
        if (!hasHero) {
            ImGui::TextColored(ImVec4(1.0f, 0.54f, 0.30f, 1.0f), "请先在战场左键选中一名己方英雄以购买或出售物品");
        } else if (inRange) {
            ImGui::TextColored(ImVec4(0.30f, 0.96f, 0.44f, 1.0f), "✓ 已进入交易范围 (距离 %.1f / %.1f 码) · 悬停商品自动对比当前装备",
                               dist, sh.interactRange);
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.68f, 0.28f, 1.0f), "距离过远 (%.1f / %.1f 码)", dist, sh.interactRange);
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.46f, 0.72f, 0.96f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.30f, 0.60f, 0.90f, 1.0f));
            if (ImGui::SmallButton("✦ 自动前往商店##goShop")) {
                // 不直接走向 NPC 正中（常被建筑/碰撞占格，寻路为空导致原地不动），
                // 改为在交互范围内取最近可达的可行走点。
                sim.approachMerchant(heroHandle, sh.pos, sh.interactRange);
                audio.playSfx("sfx.click", 0.75f);
            }
            ImGui::PopStyleColor(2);
        }

        // Right-side Gold & Lumber Medallion
        ImVec2 cur0{h1.x - 196.0f, h0.y + 8.0f};
        ImVec2 cur1{h1.x - 10.0f, h1.y - 8.0f};
        wdl->AddRectFilledMultiColor(cur0, cur1,
                                     IM_COL32(60, 44, 16, 238), IM_COL32(42, 30, 12, 238),
                                     IM_COL32(28, 20, 9, 246),  IM_COL32(22, 16, 8, 246));
        wdl->AddRect(cur0, cur1, IM_COL32(226, 182, 78, 242), 5.0f, 0, 1.5f);
        std::string gStr = std::format("金币  {}", playerGold);
        std::string lStr = std::format("木材  {}  ·  货品 {} 件", playerLumber, sh.items.size());
        wdl->AddText({cur0.x + 10.0f, cur0.y + 5.0f}, IM_COL32(255, 222, 82, 255), gStr.c_str());
        wdl->AddText({cur0.x + 10.0f, cur0.y + 25.0f}, IM_COL32(146, 232, 152, 235), lStr.c_str());

        ImGui::SetCursorScreenPos({h0.x, h1.y + 8.0f});
    }

    // =========================================================================
    // 2. SPLIT BODY: LEFT MERCHANT SHELF (62%) | RIGHT SELL & JUNK PANEL (38%)
    // =========================================================================
    const float bodyH = std::max(380.0f, ImGui::GetContentRegionAvail().y);
    const float totalW = ImGui::GetContentRegionAvail().x;
    const float leftW = std::floor(totalW * 0.62f);
    const float rightW = std::max(260.0f, totalW - leftW - 10.0f);

    // ---- LEFT PANE: MERCHANT GOODS ----
    ImGui::BeginChild("WowShopGoodsPane", ImVec2(leftW, bodyH), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImDrawList* ldl = ImGui::GetWindowDrawList();
        ImVec2 lp0 = ImGui::GetWindowPos();
        ImVec2 lp1{lp0.x + leftW, lp0.y + bodyH};
        DrawMerchantFrame(ldl, lp0, lp1, 6.0f, false);

        // Precompute ItemSlotView + UpgradeStatus for every shop item
        std::vector<ItemSlotView> shopItemViews;
        std::vector<ShopUpgradeStatus> shopUpgrades;
        shopItemViews.reserve(sh.items.size());
        shopUpgrades.reserve(sh.items.size());
        int upgradeCnt = 0;
        for (const auto& si : sh.items) {
            ItemSlotView iv = BuildItemSlotFromShop(si, sim.objectDB());
            ShopUpgradeStatus u = EvaluateShopUpgrade(iv, hero);
            if (u == ShopUpgradeStatus::Upgrade) ++upgradeCnt;
            shopItemViews.push_back(std::move(iv));
            shopUpgrades.push_back(u);
        }

        // Filter row 1: Category + Search + Reset
        ImGui::SetCursorScreenPos({lp0.x + 10.0f, lp0.y + 9.0f});
        static constexpr const char* kShopCats[6] = {
            "全部货品", "武器/盾牌", "防具/饰品", "药水/消耗品", "套装装备", "▲ 仅看升级"
        };
        ImGui::TextColored(ImVec4(0.92f, 0.82f, 0.54f, 1.0f), "分类:");
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::SetNextItemWidth(108.0f);
        ImGui::Combo("##shopCat", &state.categoryFilter, kShopCats, 6);

        ImGui::SameLine(0.0f, 6.0f);
        ImGui::SetNextItemWidth(std::max(120.0f, leftW - 255.0f));
        ImGui::InputTextWithHint("##shopSearch", "搜索商品 / 套装...", state.searchBuf, sizeof(state.searchBuf));

        bool hasFilter = (state.categoryFilter != 0 || state.rarityFilter >= 0 || state.searchBuf[0] != '\0');
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::BeginDisabled(!hasFilter);
        if (ImGui::SmallButton("重置##rstShopFlt")) {
            state.categoryFilter = 0;
            state.rarityFilter = -1;
            state.searchBuf[0] = '\0';
        }
        ImGui::EndDisabled();

        // Filter row 2: Rarity chips + Upgrade summary
        ImGui::SetCursorScreenPos({lp0.x + 10.0f, lp0.y + 37.0f});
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
            if (ImGui::SmallButton(std::format("{}##srchip{}", label, rVal + 1).c_str())) {
                state.rarityFilter = sel ? -1 : rVal;
            }
            ImGui::PopStyleColor(3);
        };
        drawRarityChip(-1, "全部", ImVec4(0.95f, 0.92f, 0.82f, 1.0f));
        for (int r = 0; r < 6; ++r) {
            ImGui::SameLine(0.0f, 4.0f);
            ItemRarity rr = static_cast<ItemRarity>(r);
            drawRarityChip(r, ItemRarityNameZh(rr), ShopRarityVec4(rr));
        }
        if (upgradeCnt > 0) {
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::TextColored(ImVec4(0.30f, 0.96f, 0.44f, 1.0f), "▲%d升级", upgradeCnt);
        }

        ldl->AddLine({lp0.x + 10.0f, lp0.y + 64.0f}, {lp1.x - 10.0f, lp0.y + 64.0f}, IM_COL32(176, 140, 68, 150), 1.1f);

        // Scrollable 2-Column Merchant Item Cards
        ImGui::SetCursorScreenPos({lp0.x + 8.0f, lp0.y + 69.0f});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0, 0.0, 0.0, 0.0));
        ImGui::BeginChild("WowShopCardsScroll", ImVec2(leftW - 16.0f, std::max(180.0f, bodyH - 77.0f)), false);
        {
            ImDrawList* cdl = ImGui::GetWindowDrawList();
            const float scrollW = ImGui::GetContentRegionAvail().x;
            const float cardGap = 7.0f;
            const float cardW = std::floor((scrollW - cardGap) * 0.5f);
            const float cardH = 74.0f;

            int shown = 0;
            for (int ii = 0; ii < static_cast<int>(sh.items.size()); ++ii) {
                const auto& si = sh.items[static_cast<std::size_t>(ii)];
                const auto& iv = shopItemViews[static_cast<std::size_t>(ii)];
                const ShopUpgradeStatus upg = shopUpgrades[static_cast<std::size_t>(ii)];
                if (!MatchesShopFilters(iv, upg, hero, state)) continue;

                if (shown % 2 == 1) ImGui::SameLine(0.0f, cardGap);
                ++shown;

                const int32_t payGold = si.effectiveGoldCost > 0 ? si.effectiveGoldCost : si.goldCost;
                const bool repOk = si.eligibleReputation;
                const bool affordable = (playerGold >= payGold && playerLumber >= si.lumberCost);
                const bool inStock = (si.stock > 0);
                const bool canBuy = inRange && inStock && affordable && repOk;

                ImGui::PushID(8100 + ii);
                ImVec2 c0 = ImGui::GetCursorScreenPos();
                ImVec2 c1{c0.x + cardW, c0.y + cardH};

                // Invisible clickable background for the card (left-click buys when enabled)
                bool cardClicked = ImGui::InvisibleButton("##shopCardHit", ImVec2(cardW, cardH));
                bool hov = ImGui::IsItemHovered();

                ImU32 topBg = hov ? IM_COL32(44, 34, 24, 245) : IM_COL32(24, 20, 17, 238);
                ImU32 botBg = hov ? IM_COL32(28, 21, 15, 248) : IM_COL32(15, 13, 12, 245);
                cdl->AddRectFilledMultiColor(c0, c1, topBg, topBg, botBg, botBg);

                ImU32 borderCol = hov ? IM_COL32(252, 218, 110, 255)
                                      : (inStock ? IM_COL32(138, 110, 58, 205) : IM_COL32(82, 68, 56, 150));
                cdl->AddRect(c0, c1, borderCol, 5.0f, 0, hov ? 1.8f : 1.2f);

                // HD Item Icon Socket (50x50)
                const float icSz = 50.0f;
                ImVec2 ic0{c0.x + 8.0f, c0.y + (cardH - icSz) * 0.5f};
                ImVec2 ic1{ic0.x + icSz, ic0.y + icSz};
                cdl->AddRectFilled(ic0, ic1, IM_COL32(12, 10, 9, 250), 4.5f);
                auto itTex = renderer.getHdItemIconTexture(si.itemId);
                ImU32 tint = !inStock ? IM_COL32(130, 125, 120, 165)
                                      : (upg == ShopUpgradeStatus::IncompatibleArmor ? IM_COL32(200, 130, 130, 220) : IM_COL32_WHITE);
                if (itTex) {
                    cdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(itTex)),
                                         {ic0.x + 2.0f, ic0.y + 2.0f}, {ic1.x - 2.0f, ic1.y - 2.0f},
                                         {0, 0}, {1, 1}, tint, 3.5f);
                } else {
                    Color4 rc = ItemRarityColor(si.rarity);
                    cdl->AddRectFilled({ic0.x + 2, ic0.y + 2}, {ic1.x - 2, ic1.y - 2},
                                       IM_COL32(static_cast<int>(rc.r * 92), static_cast<int>(rc.g * 92), static_cast<int>(rc.b * 92), 220), 3.5f);
                }
                if (si.rarity >= ItemRarity::Epic && inStock) {
                    float pulse = 0.50f + 0.50f * std::sin(animTimeSec * 3.0f + static_cast<float>(ii) * 0.6f);
                    cdl->AddRect({ic0.x - 1.5f, ic0.y - 1.5f}, {ic1.x + 1.5f, ic1.y + 1.5f},
                                 ShopRarityU32(si.rarity, static_cast<int>(55.0f + 80.0f * pulse)), 5.5f, 0, 1.8f);
                }
                cdl->AddRect(ic0, ic1, ShopRarityU32(si.rarity, inStock ? 255 : 150), 4.5f, 0, 1.7f);

                if (upg == ShopUpgradeStatus::Upgrade) {
                    DrawShopUpgradeArrow(cdl, ic0, animTimeSec);
                } else if (upg == ShopUpgradeStatus::IncompatibleArmor) {
                    DrawShopIncompatibleX(cdl, ic0);
                }
                if (!iv.setId.empty()) {
                    ImVec2 dc{ic1.x - 7.5f, ic0.y + 7.5f};
                    cdl->AddQuadFilled({dc.x, dc.y - 4.0f}, {dc.x + 4.0f, dc.y},
                                       {dc.x, dc.y + 4.0f}, {dc.x - 4.0f, dc.y}, IM_COL32(255, 214, 72, 245));
                }
                if (iv.equipSlot != EquipSlot::None) {
                    std::string lvTxt = std::format("{}", si.itemLevel);
                    ImVec2 lsz = ImGui::CalcTextSize(lvTxt.c_str());
                    cdl->AddRectFilled({ic0.x + 2.0f, ic1.y - lsz.y - 1.0f}, {ic0.x + lsz.x + 5.0f, ic1.y - 2.0f},
                                       IM_COL32(8, 7, 6, 210), 2.5f);
                    cdl->AddText({ic0.x + 3.5f, ic1.y - lsz.y - 1.5f}, IM_COL32(255, 220, 96, 255), lvTxt.c_str());
                }

                // Text Info Column inside Card
                const float tx = ic1.x + 9.0f;
                const float maxTextW = std::max(60.0f, c1.x - tx - 8.0f);
                cdl->PushClipRect({tx, c0.y + 4.0f}, {c1.x - 6.0f, c1.y - 4.0f}, true);

                // Line 1: Rarity-colored Name
                cdl->AddText({tx, c0.y + 7.0f}, ShopRarityU32(si.rarity, inStock ? 255 : 165), si.displayName.c_str());

                // Line 2: Slot / Armor Type (or reputation / hero level requirement) + Stock / Restock timer
                std::string subStr = (iv.equipSlot != EquipSlot::None)
                    ? (iv.armorClass != ArmorClass::None
                        ? std::format("{} · {}", EquipSlotNameZh(iv.equipSlot), ArmorClassNameZh(iv.armorClass))
                        : std::string(EquipSlotNameZh(iv.equipSlot)))
                    : "消耗品";
                ImU32 subCol = IM_COL32(182, 172, 146, 215);
                if (iv.equipSlot != EquipSlot::None && si.reqHeroLevel > 1) {
                    const bool lvOk = !hero || !hero->isHero || hero->heroLevel >= si.reqHeroLevel;
                    subStr += std::format(" · 需Lv.{}", si.reqHeroLevel);
                    if (!lvOk) subCol = IM_COL32(238, 108, 92, 235);
                }
                if (!si.reqFaction.empty()) {
                    const auto rst = static_cast<ob::ReputationStanding>(
                        std::clamp(si.reqStandingMin, 0, ob::ReputationStandingCount - 1));
                    subStr = std::format("需 {} · {}", si.reqFactionName.empty() ? si.reqFaction : si.reqFactionName,
                                         ob::ReputationStandingNameZh(rst));
                    subCol = repOk ? IM_COL32(120, 216, 140, 235) : IM_COL32(238, 92, 82, 240);
                }
                cdl->AddText({tx, c0.y + 27.0f}, subCol, subStr.c_str());

                std::string stkStr = (si.stock < si.maxStock)
                    ? std::format("库存 {}/{} ({:.0f}s)", si.stock, si.maxStock, si.restockSec)
                    : std::format("库存 {}/{}", si.stock, si.maxStock);
                ImVec2 stksz = ImGui::CalcTextSize(stkStr.c_str());
                ImU32 stkCol = !inStock ? IM_COL32(235, 92, 76, 240)
                                        : (si.stock < si.maxStock ? IM_COL32(108, 212, 255, 235) : IM_COL32(168, 198, 162, 210));
                if (stksz.x < maxTextW - 60.0f) {
                    cdl->AddText({c1.x - stksz.x - 8.0f, c0.y + 27.0f}, stkCol, stkStr.c_str());
                }

                // Line 3: Price + Buy Pill
                std::string priceStr = (si.lumberCost > 0)
                    ? std::format("{}金 {}木", payGold, si.lumberCost)
                    : std::format("{}金", payGold);
                if (payGold < si.goldCost) priceStr += " (折)";
                ImU32 priceCol = affordable ? IM_COL32(255, 218, 78, 255) : IM_COL32(245, 86, 76, 245);
                cdl->AddText({tx, c0.y + 49.0f}, priceCol, priceStr.c_str());

                const char* buyTxt = !inStock ? "补货中"
                                   : (!inRange ? "需靠近"
                                   : (!repOk ? "声望不足"
                                   : (affordable ? "点击购买" : "资源不足")));
                ImVec2 bsz = ImGui::CalcTextSize(buyTxt);
                ImVec2 bp0{c1.x - bsz.x - 16.0f, c0.y + 46.0f};
                ImVec2 bp1{c1.x - 7.0f, c0.y + 66.0f};
                ImU32 pillBg = canBuy ? (hov ? IM_COL32(188, 132, 28, 245) : IM_COL32(132, 88, 20, 235))
                                      : IM_COL32(42, 36, 32, 210);
                ImU32 pillBd = canBuy ? IM_COL32(248, 208, 92, 250) : IM_COL32(96, 84, 66, 165);
                cdl->AddRectFilled(bp0, bp1, pillBg, 4.0f);
                cdl->AddRect(bp0, bp1, pillBd, 4.0f, 0, 1.1f);
                cdl->AddText({bp0.x + 4.5f, bp0.y + 2.0f}, canBuy ? IM_COL32(255, 248, 224, 255) : IM_COL32(158, 148, 134, 210), buyTxt);

                cdl->PopClipRect();

                if (cardClicked && canBuy) {
                    SimCommand cmd;
                    cmd.tick = sim.currentTick();
                    cmd.kind = SimCommandKind::BuyFromShop;
                    cmd.units = {heroHandle, shopH};
                    cmd.protoOrAbilityId = si.itemId;
                    sim.submitCommand(std::move(cmd));
                    audio.playSfx("sfx.gold", 0.8f);
                }

                if (hov) {
                    if (hasHero) {
                        DrawWowItemTooltip(iv, *hero, sim.objectDB(), renderer, -1, true, 0);
                    } else {
                        UnitInspectorView dummyHero;
                        DrawWowItemTooltip(iv, dummyHero, sim.objectDB(), renderer, -1, false, 0);
                    }
                }
                ImGui::PopID();
            }
            if (shown == 0) {
                ImGui::Spacing();
                ImGui::TextDisabled("  没有符合当前筛选条件的商品。点击“重置”查看全部货品。");
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();

    ImGui::SameLine(0.0f, 10.0f);

    // ---- RIGHT PANE: HERO BAG QUICK-SELL & ONE-CLICK SELL JUNK ----
    ImGui::BeginChild("WowShopSellPane", ImVec2(rightW, bodyH), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImDrawList* rdl = ImGui::GetWindowDrawList();
        ImVec2 rp0 = ImGui::GetWindowPos();
        ImVec2 rp1{rp0.x + rightW, rp0.y + bodyH};
        DrawMerchantFrame(rdl, rp0, rp1, 6.0f, false);

        ImGui::SetCursorScreenPos({rp0.x + 10.0f, rp0.y + 9.0f});
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f), "✦ 快捷出售与清理垃圾 (50%%返金)");

        if (!hasHero) {
            ImGui::SetCursorScreenPos({rp0.x + 12.0f, rp0.y + 42.0f});
            ImGui::TextWrapped("选中己方英雄后，可在此一键出售低品垃圾装备或点击背包物品单独出售。");
        } else {
            // Compute junk preview for hero's bag
            int junkCount = 0;
            int32_t junkGold = 0;
            int bagOccupied = 0;
            for (const auto& sl : hero->inventory) {
                if (!sl.occupied) continue;
                ++bagOccupied;
                if (IsShopJunkCandidate(sl, *hero, state.junkMaxRarity, state.protectUpgradesOnSell)) {
                    ++junkCount;
                    junkGold += std::max(10, sl.goldCost / 2) * std::max(1, sl.stackCount);
                }
            }

            // One-click Sell Junk button
            ImGui::SetCursorScreenPos({rp0.x + 10.0f, rp0.y + 34.0f});
            ImGui::BeginDisabled(junkCount <= 0);
            ImGui::PushStyleColor(ImGuiCol_Button, junkCount > 0 ? ImVec4(0.58f, 0.22f, 0.12f, 0.96f) : ImVec4(0.22f, 0.18f, 0.15f, 0.85f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.76f, 0.30f, 0.16f, 1.0f));
            std::string sellJunkLbl = junkCount > 0
                ? std::format("一键出售非史诗 ({}件 +{}金)##shopJunk", junkCount, junkGold)
                : "一键出售非史诗 (暂无可售)##shopJunk";
            if (ImGui::Button(sellJunkLbl.c_str(), ImVec2(rightW - 20.0f, 28.0f))) {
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
                ImGui::BulletText("自动保留所有消耗品 (生命/法力药水、合剂)");
                ImGui::BulletText("保护可升级装备: %s", state.protectUpgradesOnSell ? "开启" : "关闭");
                ImGui::EndTooltip();
            }

            // Junk threshold + protect upgrades controls
            ImGui::SetCursorScreenPos({rp0.x + 10.0f, rp0.y + 68.0f});
            static constexpr const char* kJunkTiers[3] = {"卖白装", "卖白/绿", "卖史诗以下"};
            ImGui::SetNextItemWidth(104.0f);
            ImGui::Combo("##shopJunkTier", &state.junkMaxRarity, kJunkTiers, 3);
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::Checkbox("保护升级装##shopProtUpg", &state.protectUpgradesOnSell);

            rdl->AddLine({rp0.x + 10.0f, rp0.y + 98.0f}, {rp1.x - 10.0f, rp0.y + 98.0f}, IM_COL32(176, 140, 68, 150), 1.1f);

            ImGui::SetCursorScreenPos({rp0.x + 10.0f, rp0.y + 104.0f});
            ImGui::TextColored(inRange ? ImVec4(0.86f, 0.82f, 0.68f, 1.0f) : ImVec4(1.0f, 0.64f, 0.30f, 1.0f),
                               inRange ? "背包物品 (%d/%d) · 点击单件出售:" : "背包物品 (%d/%d) · 靠近商店可单件出售:",
                               bagOccupied, hero->bagCapacity);

            // Scrollable Hero Bag Sell Grid (5 columns of HD icons)
            ImGui::SetCursorScreenPos({rp0.x + 8.0f, rp0.y + 126.0f});
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.075f, 0.064f, 0.055f, 0.88f));
            ImGui::BeginChild("WowShopBagSellGrid", ImVec2(rightW - 16.0f, std::max(140.0f, bodyH - 136.0f)), true);
            {
                ImDrawList* bdl = ImGui::GetWindowDrawList();
                const float gW = ImGui::GetContentRegionAvail().x;
                const int cols = 5;
                const float gap = 5.0f;
                const float cellSz = std::clamp(std::floor((gW - gap * (cols - 1) - 4.0f) / cols), 42.0f, 56.0f);

                int drawn = 0;
                for (int i = 0; i < static_cast<int>(hero->inventory.size()); ++i) {
                    const auto& sl = hero->inventory[static_cast<std::size_t>(i)];
                    if (!sl.occupied) continue;

                    if (drawn % cols != 0) ImGui::SameLine(0.0f, gap);
                    ++drawn;

                    ShopUpgradeStatus upg = EvaluateShopUpgrade(sl, hero);
                    int32_t sellPrice = std::max(10, sl.goldCost / 2);

                    ImGui::PushID(8600 + i);
                    ImVec2 p0 = ImGui::GetCursorScreenPos();
                    ImVec2 p1{p0.x + cellSz, p0.y + cellSz};
                    bool clicked = ImGui::InvisibleButton("##sellCell", ImVec2(cellSz, cellSz));
                    bool rClicked = ImGui::IsItemClicked(ImGuiMouseButton_Right);
                    bool hov = ImGui::IsItemHovered();

                    bdl->AddRectFilled(p0, p1, IM_COL32(16, 14, 13, 245), 4.0f);
                    auto itTex = renderer.getHdItemIconTexture(sl.itemId);
                    if (itTex) {
                        bdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(itTex)),
                                             {p0.x + 2, p0.y + 2}, {p1.x - 2, p1.y - 2}, {0, 0}, {1, 1}, IM_COL32_WHITE, 3.0f);
                    } else {
                        Color4 rc = ItemRarityColor(sl.rarity);
                        bdl->AddRectFilled({p0.x + 2, p0.y + 2}, {p1.x - 2, p1.y - 2},
                                           IM_COL32(static_cast<int>(rc.r * 92), static_cast<int>(rc.g * 92), static_cast<int>(rc.b * 92), 220), 3.0f);
                    }
                    bdl->AddRect(p0, p1, hov ? IM_COL32(255, 228, 120, 255) : ShopRarityU32(sl.rarity, 255), 4.0f, 0, hov ? 2.2f : 1.6f);

                    if (upg == ShopUpgradeStatus::Upgrade) {
                        DrawShopUpgradeArrow(bdl, p0, animTimeSec);
                    } else if (upg == ShopUpgradeStatus::IncompatibleArmor) {
                        DrawShopIncompatibleX(bdl, p0);
                    }

                    // Bottom gold refund tag
                    std::string sTxt = std::format("+{}金", sellPrice);
                    ImVec2 stsz = ImGui::CalcTextSize(sTxt.c_str());
                    bdl->AddRectFilled({p0.x + 1.5f, p1.y - stsz.y - 1.0f}, {p1.x - 1.5f, p1.y - 1.5f},
                                       IM_COL32(8, 7, 6, 215), 2.5f);
                    bdl->AddText({p0.x + (cellSz - stsz.x) * 0.5f, p1.y - stsz.y - 1.5f}, IM_COL32(255, 218, 78, 255), sTxt.c_str());

                    if ((clicked || rClicked) && inRange) {
                        SimCommand cmd;
                        cmd.tick = sim.currentTick();
                        cmd.kind = SimCommandKind::SellToShop;
                        cmd.units = {heroHandle, shopH};
                        cmd.slotIndex = i;
                        sim.submitCommand(std::move(cmd));
                        audio.playSfx("sfx.gold", 0.78f);
                    }

                    if (hov) {
                        DrawWowItemTooltip(sl, *hero, sim.objectDB(), renderer, i, true, 0);
                    }
                    ImGui::PopID();
                }
                if (drawn == 0) {
                    ImGui::TextDisabled("背包为空，暂无可出售物品。");
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
    }
    ImGui::EndChild();

    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

} // namespace wce
