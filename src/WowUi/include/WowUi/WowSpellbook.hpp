#pragma once

#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/SimWorld.hpp"

namespace wce {

struct WowSpellbookState {
    int filterTab = 0;       // 0: 全部, 1: 主动, 2: 被动/光环, 3: 可升级
    int selectedSlotIdx = 0; // Index into hero.abilities
};

// Authentic World of Warcraft style spell hover tooltip (reusable by [K] Spellbook & Main Action Bar)
void DrawWowAbilityTooltip(const AbilityView& ab,
                           const UnitInspectorView& hero,
                           const BakedObjectDB& db,
                           SceneRenderer& renderer,
                           std::string_view fallbackHotkey = "",
                           bool showActionBarHint = false);

// World of Warcraft style [K] Dual-Page Grimoire Spellbook & Rank Upgrade Comparison View
void DrawWowSpellbookWindow(bool* pOpen,
                            WowSpellbookState& state,
                            const UnitInspectorView& hero,
                            EntityHandle heroHandle,
                            int& pendingCastSlot,
                            SimWorld& sim,
                            SceneRenderer& renderer,
                            AudioEngine& audio,
                            float animTimeSec);

} // namespace wce
