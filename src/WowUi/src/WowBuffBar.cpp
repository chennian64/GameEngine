#include "WowUi/WowBuffBar.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace wce {
namespace {

std::string FormatRemainingSec(float sec) {
    const float clamped = std::max(0.0f, sec);
    if (clamped >= 60.0f) {
        const int totalMin = static_cast<int>(std::ceil(clamped / 60.0f));
        return std::to_string(totalMin) + "m";
    }
    return std::to_string(std::max(1, static_cast<int>(std::ceil(clamped))));
}

std::vector<const ActiveBuffView*> GroupedSorted(const std::vector<ActiveBuffView>& buffs, bool harmful) {
    std::vector<const ActiveBuffView*> out;
    for (const auto& b : buffs) {
        if (b.isHarmful == harmful) out.push_back(&b);
    }
    // Timed effects first (earliest-expiring first); permanent effects sink to the end of their group.
    std::stable_sort(out.begin(), out.end(), [](const ActiveBuffView* a, const ActiveBuffView* b) {
        if (a->permanent != b->permanent) return !a->permanent;
        if (a->permanent && b->permanent) return false;
        return a->remainingSec < b->remainingSec;
    });
    return out;
}

} // namespace

ImU32 WowBuffBorderColor(const ActiveBuffView& b, bool& outHasBorder) {
    if (!b.isHarmful) {
        outHasBorder = (b.dispelType != 0);
        return IM_COL32(214, 172, 78, 255); // beneficial magic gold; non-magic aura no border
    }
    outHasBorder = true;
    switch (b.dispelType) {
        case 1: return IM_COL32(72, 146, 255, 255);
        case 2: return IM_COL32(178, 82, 236, 255);
        case 3: return IM_COL32(196, 136, 66, 255);
        case 4: return IM_COL32(98, 214, 96, 255);
        default: return IM_COL32(168, 168, 176, 255); // physical/undispellable debuff: neutral silver
    }
}

bool DrawWowBuffIcon(ImDrawList* dl, const ActiveBuffView& b, ImVec2 p0,
                     SceneRenderer& renderer, const WowBuffStripOptions& opts,
                     bool allowRightClickCancel, bool /*isPlayerOwner*/) {
    const float sz = opts.iconSize;
    ImVec2 p1{p0.x + sz, p0.y + sz};
    bool hasBorder = true;
    const ImU32 border = WowBuffBorderColor(b, hasBorder);

    dl->AddRectFilled(p0, p1, IM_COL32(14, 11, 10, 235), 3.0f);
    const auto tex = b.icon.empty() ? 0u : renderer.getHdUiTexture(b.icon);
    if (tex) {
        dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                            {p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f},
                            {0.0f, 0.0f}, {1.0f, 1.0f}, IM_COL32_WHITE, 2.5f);
    }
    if (!b.isHarmful && b.dispelType == 0) {
        // Non-dispellable beneficial aura/stance: subtle desaturated tint so gold is not implied.
        dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, 45), 3.0f);
    }
    if (hasBorder) dl->AddRect(p0, p1, border, 3.0f, 0, 1.6f);
    else dl->AddRect(p0, p1, IM_COL32(70, 62, 50, 180), 3.0f, 0, 1.0f);

    // WoW radial clock sweep: dark wedge covers elapsed fraction (clockwise from 12 o'clock).
    const float total = std::max(0.05f, b.totalSec);
    const float elapsedFrac = b.permanent ? 0.0f : (1.0f - std::clamp(b.remainingSec / total, 0.0f, 1.0f));
    if (elapsedFrac > 0.004f) {
        constexpr float kTwoPi = 6.28318530718f;
        const float startA = -1.57079632679f; // 12 o'clock
        const float endA = startA + kTwoPi * elapsedFrac;
        const ImVec2 c{p0.x + sz * 0.5f, p0.y + sz * 0.5f};
        const float r = sz * 0.72f;
        dl->PathClear();
        dl->PathLineTo(c);
        const int steps = std::max(3, static_cast<int>(elapsedFrac * 32.0f));
        for (int i = 0; i <= steps; ++i) {
            const float a = startA + (endA - startA) * static_cast<float>(i) / static_cast<float>(steps);
            dl->PathLineTo({c.x + std::cos(a) * r, c.y + std::sin(a) * r});
        }
        dl->PathFillConvex(IM_COL32(0, 0, 0, 155));
    }

    // Remaining time: bottom-right (WoW OmniCC style), turns red under 5 seconds. Permanent buffs show no timer.
    if (!b.permanent && b.remainingSec > 0.0f && b.totalSec > 0.0f) {
        const std::string rt = b.remainingSec < 10.0f
            ? std::format("{:.1f}", std::max(0.1f, std::floor(b.remainingSec * 10.0f) / 10.0f))
            : FormatRemainingSec(b.remainingSec);
        const ImU32 col = (b.remainingSec <= 5.0f) ? IM_COL32(255, 88, 72, 255)
                         : (b.remainingSec <= 30.0f) ? IM_COL32(255, 224, 120, 255)
                                                    : IM_COL32(240, 238, 228, 245);
        const ImVec2 ts = ImGui::CalcTextSize(rt.c_str());
        dl->AddText({p1.x - ts.x - 2.0f + 1.0f, p1.y - ts.y - 1.0f + 1.0f}, IM_COL32(0, 0, 0, 235), rt.c_str());
        dl->AddText({p1.x - ts.x - 2.0f, p1.y - ts.y - 1.0f}, col, rt.c_str());
    }

    // Stacks: top-left with shadow so it never collides with bottom-right timer.
    if (b.stacks > 1) {
        const std::string st = std::to_string(b.stacks);
        dl->AddText({p0.x + 3.0f, p0.y + 1.0f}, IM_COL32(0, 0, 0, 235), st.c_str());
        dl->AddText({p0.x + 2.0f, p0.y}, IM_COL32(255, 248, 220, 255), st.c_str());
    }

    ImGui::SetCursorScreenPos(p0);
    ImGui::InvisibleButton("##wowbufficon", ImVec2(sz, sz));
    const bool canCancel = allowRightClickCancel && b.canCancel;
    if (ImGui::IsItemHovered()) {
        std::string tip = b.permanent
            ? std::format("{}  (永久)", b.name)
            : std::format("{}  {}s", b.name, std::max(0.0f, b.remainingSec));
        if (b.stacks > 1) tip += std::format("  ×{}", b.stacks);
        tip += b.isHarmful ? "\n减益效果 (Debuff)" : "\n增益效果 (Buff)";
        if (b.dispelType == 1) tip += "\n类型: 魔法";
        else if (b.dispelType == 2) tip += "\n类型: 诅咒";
        else if (b.dispelType == 3) tip += "\n类型: 疾病";
        else if (b.dispelType == 4) tip += "\n类型: 中毒";
        else tip += "\n类型: 不可驱散";
        if (!b.tip.empty()) tip += "\n" + b.tip;
        if (canCancel) tip += "\n右键取消此增益";
        ImGui::SetTooltip("%s", tip.c_str());
        return ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    }
    return false;
}

float DrawWowBuffRow(const char* winId, ImVec2 pos, const std::vector<ActiveBuffView>& buffs,
                     bool harmfulGroup, SceneRenderer& renderer,
                     const WowBuffStripOptions& opts, bool allowRightClickCancel,
                     std::vector<uint64_t>& outCancelInstanceIds) {
    const auto items = GroupedSorted(buffs, harmfulGroup);
    const int n = static_cast<int>(items.size());
    if (n == 0) return 0.0f;

    const int cols = std::min(std::max(1, opts.maxPerRow), n);
    const int rows = (n + cols - 1) / cols;
    const float step = opts.iconSize + opts.gap;
    const float winW = static_cast<float>(cols) * step + 2.0f;
    const float winH = static_cast<float>(rows) * step + 2.0f;

    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize({winW, winH}, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin(winId, nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = ImGui::GetWindowPos();
    for (int i = 0; i < n; ++i) {
        ImGui::PushID(i);
        const int col = i % cols;
        const int row = i / cols;
        ImVec2 p0{o.x + static_cast<float>(col) * step, o.y + static_cast<float>(row) * step};
        const bool clicked = DrawWowBuffIcon(dl, *items[static_cast<std::size_t>(i)], p0,
                                             renderer, opts, allowRightClickCancel, true);
        if (clicked) outCancelInstanceIds.push_back(items[static_cast<std::size_t>(i)]->instanceId);
        ImGui::PopID();
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    return static_cast<float>(rows) * step;
}

float DrawWowBuffGroups(const char* winId, ImVec2 pos, const std::vector<ActiveBuffView>& buffs,
                        SceneRenderer& renderer, const WowBuffStripOptions& opts,
                        bool allowRightClickCancel, std::vector<uint64_t>& outCancelInstanceIds) {
    const float debuffH = DrawWowBuffRow((std::string(winId) + "_D").c_str(), pos, buffs, true,
                                         renderer, opts, false, outCancelInstanceIds);
    float y = pos.y + debuffH;
    if (debuffH > 0.0f) {
        bool anyBuff = false;
        for (const auto& b : buffs) if (!b.isHarmful) { anyBuff = true; break; }
        if (anyBuff) y += 4.0f;
    }
    const float buffH = DrawWowBuffRow((std::string(winId) + "_B").c_str(), {pos.x, y}, buffs, false,
                                       renderer, opts, allowRightClickCancel, outCancelInstanceIds);
    return (y - pos.y) + buffH;
}

void DrawWowNameplateBuffIcons(ImDrawList* dl, const std::vector<NameplateBuffIcon>& buffs,
                               float centerX, float topY, SceneRenderer& renderer, int maxIcons) {
    if (buffs.empty() || maxIcons <= 0) return;
    constexpr float kSz = 14.0f;
    constexpr float kGap = 2.0f;
    const int n = std::min(static_cast<int>(buffs.size()), maxIcons);
    const float totalW = static_cast<float>(n) * kSz + static_cast<float>(n - 1) * kGap;
    const float x0 = centerX - totalW * 0.5f;

    for (int i = 0; i < n; ++i) {
        const auto& b = buffs[static_cast<std::size_t>(i)];
        const ImVec2 p0{x0 + static_cast<float>(i) * (kSz + kGap), topY};
        const ImVec2 p1{p0.x + kSz, p0.y + kSz};
        ImU32 border = IM_COL32(214, 172, 78, 255);
        if (b.isHarmful) {
            switch (b.dispelType) {
                case 1: border = IM_COL32(72, 146, 255, 255); break;
                case 2: border = IM_COL32(178, 82, 236, 255); break;
                case 3: border = IM_COL32(196, 136, 66, 255); break;
                case 4: border = IM_COL32(98, 214, 96, 255); break;
                default: border = IM_COL32(170, 170, 178, 255); break;
            }
        } else if (b.dispelType == 0) {
            border = IM_COL32(140, 130, 110, 220);
        }
        dl->AddRectFilled(p0, p1, IM_COL32(12, 10, 8, 235), 2.0f);
        const auto tex = renderer.getHdUiTexture(b.icon);
        if (tex) {
            dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                                {p0.x + 1.0f, p0.y + 1.0f}, {p1.x - 1.0f, p1.y - 1.0f},
                                {0, 0}, {1, 1}, IM_COL32_WHITE, 1.5f);
        }
        if (b.stacks > 1) {
            const std::string st = std::to_string(b.stacks);
            dl->AddText({p0.x + 1.0f, p0.y - 1.0f}, IM_COL32(0, 0, 0, 240), st.c_str());
            dl->AddText({p0.x, p0.y - 2.0f}, IM_COL32(255, 248, 210, 255), st.c_str());
        }
        dl->AddRect(p0, p1, border, 2.0f, 0, 1.2f);
    }
}

} // namespace wce
