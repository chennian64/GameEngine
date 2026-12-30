#include "RenderCore/CustomUiRenderer.hpp"

#include <algorithm>
#include <cmath>

namespace wce {

ImVec2 ComputeCustomUiWidgetAnchorOffset(const CustomUiWidgetDef& w, ImVec2 size) {
    // Anchor shifts so the named point of the widget sits at (normX, normY).
    // "top_left" is the identity transform, preserving legacy widget positions.
    const std::string& a = w.anchor;
    float ox = 0.0f, oy = 0.0f;
    if (a == "top_center" || a == "center" || a == "bottom_center") ox = -w.normW * 0.5f;
    else if (a == "top_right" || a == "bottom_right") ox = -w.normW;
    if (a == "center" || a == "bottom_left" || a == "bottom_center" || a == "bottom_right") oy = -w.normH * 0.5f;
    if (a == "bottom_left" || a == "bottom_center" || a == "bottom_right") oy = -w.normH;
    return {ox * size.x, oy * size.y};
}

void DrawCustomUiWidgets(ImDrawList* drawList,
                         ImVec2 origin,
                         ImVec2 size,
                         const std::vector<CustomUiWidgetDef>& widgets,
                         const std::function<uint64_t(const std::string&)>& resolveIcon,
                         const std::function<float(const std::string&, const CustomUiWidgetDef&)>& dynamicBarValue) {
    if (!drawList) return;
    for (const auto& w : widgets) {
        if (!w.visible) continue;
        const ImVec2 off = ComputeCustomUiWidgetAnchorOffset(w, size);
        const float x0 = origin.x + w.normX * size.x + off.x;
        const float y0 = origin.y + w.normY * size.y + off.y;
        const float wPx = std::max(2.0f, w.normW * size.x);
        const float hPx = std::max(2.0f, w.normH * size.y);
        const ImVec2 p0{x0, y0};
        const ImVec2 p1{x0 + wPx, y0 + hPx};

        auto toU32 = [](const Color4& c) {
            return IM_COL32(static_cast<int>(std::clamp(c.r, 0.0f, 1.0f) * 255.0f),
                            static_cast<int>(std::clamp(c.g, 0.0f, 1.0f) * 255.0f),
                            static_cast<int>(std::clamp(c.b, 0.0f, 1.0f) * 255.0f),
                            static_cast<int>(std::clamp(c.a, 0.0f, 1.0f) * 255.0f));
        };
        const ImU32 bg = toU32(w.color);
        const float fontSz = w.fontSize > 0.5f ? w.fontSize : ImGui::GetFontSize();

        if (w.kind == "button") {
            drawList->AddRectFilled(p0, p1, bg, 5.0f);
            drawList->AddRect(p0, p1, IM_COL32(230, 195, 95, 235), 5.0f, 0, 1.5f);
            const ImVec2 ts = ImGui::CalcTextSize(w.text.c_str());
            ImVec2 tp{(p0.x + p1.x - ts.x) * 0.5f, (p0.y + p1.y - ts.y) * 0.5f};
            drawList->AddText(ImGui::GetFont(), fontSz, tp, IM_COL32(255, 242, 205, 255), w.text.c_str());
            continue;
        }

        drawList->AddRectFilled(p0, p1, bg, 5.0f);
        drawList->AddRect(p0, p1, IM_COL32(140, 195, 255, 190), 5.0f, 0, 1.0f);

        if (w.kind == "bar") {
            float v = w.barValue;
            if (dynamicBarValue) {
                const float dyn = dynamicBarValue(w.bindTarget, w);
                if (dyn >= 0.0f) v = dyn;
            }
            v = std::clamp(v, 0.0f, 1.0f);
            if (v > 0.001f) {
                const ImVec2 b0{x0 + 2.0f, y0 + 2.0f};
                const ImVec2 b1{x0 + 2.0f + (wPx - 4.0f) * v, y0 + hPx - 2.0f};
                drawList->AddRectFilled(b0, b1, toU32(w.barColor), 3.0f);
            }
            if (!w.text.empty()) {
                const ImVec2 ts = ImGui::CalcTextSize(w.text.c_str());
                drawList->AddText(ImGui::GetFont(), fontSz,
                                  {(p0.x + p1.x - ts.x * (fontSz / std::max(1.0f, ImGui::GetFontSize()))) * 0.5f,
                                   (p0.y + p1.y - fontSz) * 0.5f},
                                  IM_COL32(255, 250, 230, 255), w.text.c_str());
            }
            continue;
        }

        if (w.kind == "icon" && resolveIcon && !w.iconPath.empty()) {
            const uint64_t tex = resolveIcon(w.iconPath);
            if (tex != 0) {
                drawList->AddImage(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), p0, p1);
                continue;
            }
        }

        if (!w.text.empty()) {
            drawList->AddText(ImGui::GetFont(), fontSz, {x0 + 8.0f, y0 + std::max(3.0f, (hPx - fontSz) * 0.5f)},
                              IM_COL32(255, 240, 185, 255), w.text.c_str());
        }
    }
}

} // namespace wce
