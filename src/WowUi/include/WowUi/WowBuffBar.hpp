#pragma once

#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/SimWorld.hpp"

#include <imgui.h>

#include <string>
#include <vector>

namespace wce {

struct WowBuffStripOptions {
    float iconSize = 30.0f;
    float gap = 4.0f;
    int maxPerRow = 10;
};

// WoW-style border: beneficial magic = gold, non-magic/undispellable beneficial = none,
// harmful = dispel-school color (undispellable physical/other stays dark rather than fake magic red).
ImU32 WowBuffBorderColor(const ActiveBuffView& b, bool& outHasBorder);

// Draws one buff/debuff icon at screen position p0. Returns true if right-clicked.
bool DrawWowBuffIcon(ImDrawList* dl, const ActiveBuffView& b, ImVec2 p0,
                     SceneRenderer& renderer, const WowBuffStripOptions& opts,
                     bool allowRightClickCancel, bool isPlayerOwner);

// Draws a row of homogeneous (all beneficial or all harmful) icons, wrapping at maxPerRow.
// Returns height occupied in pixels (0 when buffs is empty).
float DrawWowBuffRow(const char* winId, ImVec2 pos, const std::vector<ActiveBuffView>& buffs,
                     bool harmfulGroup, SceneRenderer& renderer,
                     const WowBuffStripOptions& opts, bool allowRightClickCancel,
                     std::vector<uint64_t>& outCancelInstanceIds);

// Draws harmful debuffs on top and beneficial buffs below in separate groups (WoW-style).
// Returns total height occupied (0 when buffs is empty).
float DrawWowBuffGroups(const char* winId, ImVec2 pos, const std::vector<ActiveBuffView>& buffs,
                        SceneRenderer& renderer, const WowBuffStripOptions& opts,
                        bool allowRightClickCancel, std::vector<uint64_t>& outCancelInstanceIds);

// Draws a compact row of nameplate aura icons (14px, dispel borders, stack count, mini radial sweep)
// centered horizontally at centerX with its top edge at topY. Does not create ImGui windows.
void DrawWowNameplateBuffIcons(ImDrawList* dl, const std::vector<NameplateBuffIcon>& buffs,
                               float centerX, float topY, SceneRenderer& renderer, int maxIcons = 5);

} // namespace wce
