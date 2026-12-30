#pragma once

#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/SimWorld.hpp"

#include <string>

namespace wce {

struct WowQuestLogState {
    int filterTab = 0;       // 0: 全部, 1: 主线, 2: 支线, 3: 进行中, 4: 已完成
    std::string selectedQuestId;
    bool showHudTracker = true;
    char searchBuf[64] = "";
};

// World of Warcraft style [J] Bronze-Gold Dual-Page Quest Log Tome
// Shared by GameClient and WorldEditor PIE
void DrawWowQuestLogWindow(bool* pOpen,
                           WowQuestLogState& state,
                           const UnitInspectorView* hero,
                           SimWorld& sim,
                           SceneRenderer& renderer,
                           AudioEngine& audio,
                           float animTimeSec);

// Compact WoW-style on-screen Quest Objective Tracker (anchors cleanly beneath minimap)
void DrawWowQuestTrackerHud(const WowQuestLogState& state,
                            SimWorld& sim,
                            float anchorRightX,
                            float anchorTopY,
                            bool* outOpenQuestLog = nullptr);

} // namespace wce
