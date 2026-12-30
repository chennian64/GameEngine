#pragma once

#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/SimWorld.hpp"

namespace wce {

struct WowShopWindowState {
    int activeShopIdx = 0;
    bool activeShopChosen = false; // 首次打开自动选离英雄最近的同类商店
    int categoryFilter = 0; // 0:全部, 1:武器, 2:防具/饰品, 3:消耗品, 4:仅可穿戴, 5:仅看升级
    int rarityFilter = -1;  // -1:全部品质, 0..5:ItemRarity
    int junkMaxRarity = 2;  // 0:白装, 1:白+绿, 2:史诗以下白+绿+蓝
    bool protectUpgradesOnSell = false;
    char searchBuf[64] = "";
};

// World of Warcraft style [B] Bronze-Gold Merchant Shop:
// HD Item Icons, Dual-Card Equipment Comparison Tooltips, Stock/Restock Timers,
// Quick Bag Sell Grid & One-Click Sell Junk (shared by GameClient and WorldEditor PIE)
void DrawWowShopWindow(bool* pOpen,
                       WowShopWindowState& state,
                       const UnitInspectorView* hero,
                       EntityHandle heroHandle,
                       SimWorld& sim,
                       SceneRenderer& renderer,
                       AudioEngine& audio,
                       float animTimeSec,
                       bool* pOpenEnchanter = nullptr);

} // namespace wce
