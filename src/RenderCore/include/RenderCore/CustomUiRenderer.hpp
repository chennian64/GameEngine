#pragma once

#include "SimCore/QuestAndCustomUi.hpp"

#include <imgui.h>

#include <functional>
#include <string>
#include <vector>

namespace wce {

// Shared WYSIWYG + runtime HUD renderer for CustomUiWidgetDef so the 16:9 canvas preview,
// 3D viewport overlay, GameClient HUD and PIE view all draw identical widgets.
// `origin` and `size` describe the screen rectangle the normalized coordinates map onto.
// `resolveIcon` maps an icon virtual/file path to an ImTextureID (return 0 when unavailable).
// `dynamicBarValue` returns an optional bound progress value (0..1) for bindTarget, or -1 to use barValue.
void DrawCustomUiWidgets(ImDrawList* drawList,
                         ImVec2 origin,
                         ImVec2 size,
                         const std::vector<CustomUiWidgetDef>& widgets,
                         const std::function<uint64_t(const std::string&)>& resolveIcon = {},
                         const std::function<float(const std::string&, const CustomUiWidgetDef&)>& dynamicBarValue = {});

// Computes widget pixel rect applying anchor offsets (normalized coordinates are the widget's top-left
// before anchor translation, matching existing maps; anchor shifts the anchor point to normX/normY).
ImVec2 ComputeCustomUiWidgetAnchorOffset(const CustomUiWidgetDef& w, ImVec2 size);

} // namespace wce
