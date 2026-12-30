#pragma once

#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/SimWorld.hpp"

namespace wce {

struct WowBagWindowState {
    int pageIdx = 0;
    int slotFilter = 0;      // 0:全部, 1:主手, 2:副手, 3:头部, 4:胸甲, 5:腿甲, 6:脚部, 7:手部, 8:饰品, 9:颈部, 10:指环, 11:肩部, 12:消耗品, 13:套装
    int rarityFilter = -1;   // -1:全部品质, 0..5:ItemRarity
    bool onlyUpgrades = false;
    int junkMaxRarity = 2;   // 0:仅白装(Common), 1:白+绿(Uncommon), 2:史诗以下白+绿+蓝(Rare)
    bool protectUpgradesOnSell = false;
    bool protectMainOnDistribute = true;
    char searchBuf[64] = "";
    int pendingPunchBagSlot = -1; // >=0 表示正在给该背包格中的打孔道具挑选目标装备
};

// World of Warcraft style [I] Bronze-Gold Collector's 60-Slot Expandable Bag:
// Slot & Rarity Filters, Search, One-Click Sell Junk, and Green Equipment Upgrade Indicator Arrows
void DrawWowBagWindow(bool* pOpen,
                      WowBagWindowState& state,
                      const UnitInspectorView& hero,
                      EntityHandle heroHandle,
                      SimWorld& sim,
                      SceneRenderer& renderer,
                      AudioEngine& audio,
                      float animTimeSec);

} // namespace wce
