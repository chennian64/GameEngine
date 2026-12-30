#pragma once

#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/SimWorld.hpp"

namespace wce {

struct WowCharacterSheetState {
    float previewYaw = 0.34f;
    float previewZoom = 1.0f;
    int previewAnimIdx = 0; // 0:Idle, 1:Move, 2:Attack, 3:Cast
    int previewSheathMode = 0; // 0:Auto(follow combat/attack), 1:Unsheathed(in hand), 2:Sheathed(back/hips)
    bool previewHideHelm = false;
    bool autoSpin = false;
    int activeSlotPopup = -1;
};

// Authentic World of Warcraft style hover tooltips (reusable by [C] Paperdoll, [I] Bag, and Action Bar)
void DrawWowEquipSlotTooltip(const EquipSlotView& eq,
                             const UnitInspectorView& hero,
                             const BakedObjectDB& db,
                             SceneRenderer& renderer);

void DrawWowItemTooltip(const ItemSlotView& item,
                        const UnitInspectorView& hero,
                        const BakedObjectDB& db,
                        SceneRenderer& renderer,
                        int bagSlotIndex,
                        bool showCompare = true,
                        int actionBarKey = 0);

// Pre-renders the offscreen 3D character preview texture outside the ImGui pass so render targets stay clean.
void UpdateWowCharacterPreview(WowCharacterSheetState& state,
                               const UnitInspectorView& hero,
                               SceneRenderer& renderer,
                               bool useHdArt,
                               float animTimeSec);

// World of Warcraft style [C] Character Paperdoll, 3D Hero Preview, Collapsible Stats & 6-School Resistances
void DrawWowCharacterSheetWindow(bool* pOpen,
                                 WowCharacterSheetState& state,
                                 const UnitInspectorView& hero,
                                 EntityHandle heroHandle,
                                 SimWorld& sim,
                                 SceneRenderer& renderer,
                                 AudioEngine& audio,
                                 bool useHdArt,
                                 float animTimeSec);

} // namespace wce
