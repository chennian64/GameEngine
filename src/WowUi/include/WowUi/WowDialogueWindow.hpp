#pragma once

#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/SimWorld.hpp"

#include <string>

namespace wce {

struct WowDialogueWindowState {
    std::string lastDialogueId;
    std::string lastNodeId;
    int focusedChoiceIdx = 0;
};

// World of Warcraft style Bronze-Gold & Parchment Multi-Branch NPC Dialogue Scroll:
// - Circular HD NPC Portrait Medallion + Quest Status Crest (! / ?)
// - Parchment Dialogue Lore Box + Interactive Multi-Branch Choice Cards
// - Live Condition Highlight Badges (Hero Level, Required Item, Quest Prereq)
// - Right-Page Quest Accept / Turn-In & Item/Gold Gift Preview (with WoW Item Tooltip)
// Shared by GameClient and WorldEditor PIE.
void DrawWowDialogueWindow(WowDialogueWindowState& state,
                           SimWorld& sim,
                           SceneRenderer& renderer,
                           AudioEngine& audio,
                           float animTimeSec);

} // namespace wce
