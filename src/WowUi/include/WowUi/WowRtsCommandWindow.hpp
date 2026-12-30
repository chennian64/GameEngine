#pragma once

#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/SimWorld.hpp"

#include <string>

namespace wce {

struct WowRtsCommandState {
    int activeTab = 0;           // 0: 基地建造与农民调度, 1: 兵营与部队训练, 2: 帝国科技树
    int selectedBuildingIdx = 0; // Active production building index in Tab 1
    int playerId = 1;            // Controlled player slot (default 1)
};

// World of Warcraft / Warcraft III style [N] Bronze-Gold Base Construction, Worker Dispatch,
// Army Production & Tech Tree Command Hall (shared by GameClient and WorldEditor PIE)
void DrawWowRtsCommandWindow(bool* pOpen,
                             WowRtsCommandState& state,
                             std::string& inOutPendingBuildProto,
                             SimWorld& sim,
                             SceneRenderer& renderer,
                             AudioEngine& audio,
                             float animTimeSec);

} // namespace wce
