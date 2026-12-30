#pragma once

#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/SimWorld.hpp"

namespace wce {

struct WowTalentTreeState {
    int activeTab = 0; // 0: 职业专精天赋 (Class Specs), 1: 通用英雄天赋 (Universal)
};

// World of Warcraft style [T] Talent Tree Viewer:
// Class specialization columns + HD talent icons + glowing prerequisite connectors + dual-stage rank tooltips
void DrawWowTalentTreeWindow(bool* pOpen,
                             WowTalentTreeState& state,
                             const UnitInspectorView& hero,
                             EntityHandle heroHandle,
                             SimWorld& sim,
                             SceneRenderer& renderer,
                             AudioEngine& audio,
                             float animTimeSec);

} // namespace wce
