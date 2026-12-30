#include "WowUi/WowQuestLog.hpp"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <string>
#include <vector>

namespace wce {
namespace {

ImVec4 QuestClassColor(HeroClass hc) {
    switch (hc) {
        case HeroClass::Warrior: return ImVec4(0.78f, 0.61f, 0.43f, 1.0f);
        case HeroClass::Paladin: return ImVec4(0.96f, 0.55f, 0.73f, 1.0f);
        case HeroClass::Hunter:  return ImVec4(0.67f, 0.83f, 0.45f, 1.0f);
        case HeroClass::Rogue:   return ImVec4(1.00f, 0.96f, 0.41f, 1.0f);
        case HeroClass::Priest:  return ImVec4(0.97f, 0.97f, 1.00f, 1.0f);
        case HeroClass::Shaman:  return ImVec4(0.14f, 0.58f, 0.98f, 1.0f);
        case HeroClass::Mage:    return ImVec4(0.41f, 0.80f, 0.94f, 1.0f);
        case HeroClass::Warlock: return ImVec4(0.62f, 0.52f, 0.86f, 1.0f);
        case HeroClass::Druid:   return ImVec4(1.00f, 0.49f, 0.04f, 1.0f);
        default:                 return ImVec4(0.96f, 0.84f, 0.40f, 1.0f);
    }
}

void DrawQuestBannerFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float r = 6.0f) {
    dl->AddRectFilledMultiColor(p0, p1,
                                IM_COL32(28, 22, 18, 244), IM_COL32(28, 22, 18, 244),
                                IM_COL32(14, 11, 10, 248), IM_COL32(14, 11, 10, 248));
    dl->AddRect(p0, p1, IM_COL32(204, 162, 76, 238), r, 0, 1.6f);
    dl->AddRect({p0.x + 1.5f, p0.y + 1.5f}, {p1.x - 1.5f, p1.y - 1.5f},
                IM_COL32(255, 226, 145, 40), std::max(0.0f, r - 1.0f), 0, 1.0f);
}

void DrawQuestParchmentPage(ImDrawList* dl, ImVec2 p0, ImVec2 p1, bool leftPage) {
    ImU32 outerCol = IM_COL32(34, 27, 20, 242);
    ImU32 innerCol = IM_COL32(20, 16, 12, 248);
    if (leftPage) {
        dl->AddRectFilledMultiColor(p0, p1, outerCol, innerCol, outerCol, innerCol);
    } else {
        dl->AddRectFilledMultiColor(p0, p1, innerCol, outerCol, innerCol, outerCol);
    }
    dl->AddRect(p0, p1, IM_COL32(174, 138, 66, 222), 6.0f, 0, 1.5f);
    dl->AddRect({p0.x + 3.0f, p0.y + 3.0f}, {p1.x - 3.0f, p1.y - 3.0f},
                IM_COL32(238, 198, 106, 44), 4.0f, 0, 1.0f);
}

void DrawQuestGlossyBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float ratio, ImU32 topCol, ImU32 botCol, const char* text) {
    ratio = std::clamp(ratio, 0.0f, 1.0f);
    dl->AddRectFilled(p0, p1, IM_COL32(12, 11, 10, 238), 3.0f);
    if (ratio > 0.002f) {
        float fx = p0.x + (p1.x - p0.x) * ratio;
        dl->AddRectFilledMultiColor(p0, {fx, p1.y}, topCol, topCol, botCol, botCol);
        float midY = p0.y + (p1.y - p0.y) * 0.42f;
        dl->AddRectFilled({p0.x + 1.0f, p0.y + 1.0f}, {fx - 1.0f, midY}, IM_COL32(255, 255, 255, 42), 2.0f);
    }
    dl->AddRect(p0, p1, IM_COL32(154, 122, 60, 215), 3.0f, 0, 1.0f);
    if (text && text[0] != '\0') {
        ImVec2 ts = ImGui::CalcTextSize(text);
        ImVec2 tp{p0.x + ((p1.x - p0.x) - ts.x) * 0.5f, p0.y + ((p1.y - p0.y) - ts.y) * 0.5f - 0.5f};
        dl->AddText({tp.x + 1.0f, tp.y + 1.0f}, IM_COL32(0, 0, 0, 235), text);
        dl->AddText(tp, IM_COL32(252, 248, 235, 255), text);
    }
}

bool CaseInsensitiveContainsQuest(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    auto toLower = [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); };
    std::string h;
    h.reserve(haystack.size());
    for (unsigned char c : haystack) h.push_back(toLower(c));
    std::string n;
    n.reserve(needle.size());
    for (unsigned char c : needle) n.push_back(toLower(c));
    return h.find(n) != std::string::npos;
}

float ComputeQuestProgress(const QuestDef& q, int& outDoneObj, int& outTotalObj) {
    outDoneObj = 0;
    outTotalObj = static_cast<int>(q.objectives.size());
    if (q.completed) {
        outDoneObj = outTotalObj;
        return 1.0f;
    }
    if (q.objectives.empty()) return 0.0f;
    float sum = 0.0f;
    for (const auto& o : q.objectives) {
        int32_t tgt = std::max(1, o.target);
        float r = o.completed ? 1.0f : std::clamp(static_cast<float>(o.current) / static_cast<float>(tgt), 0.0f, 1.0f);
        if (o.completed || o.current >= tgt) ++outDoneObj;
        sum += r;
    }
    return sum / static_cast<float>(q.objectives.size());
}

bool MatchesQuestFilter(const QuestDef& q, const WowQuestLogState& st) {
    if (!q.discovered) return false;
    switch (st.filterTab) {
        case 1: if (!q.primary) return false; break;
        case 2: if (q.primary) return false; break;
        case 3: if (q.completed || q.failed) return false; break;
        case 4: if (!q.completed) return false; break;
        default: break;
    }
    if (st.searchBuf[0] != '\0') {
        std::string_view needle(st.searchBuf);
        bool match = CaseInsensitiveContainsQuest(q.title, needle) ||
                     CaseInsensitiveContainsQuest(q.description, needle) ||
                     CaseInsensitiveContainsQuest(q.id, needle);
        if (!match) {
            for (const auto& o : q.objectives) {
                if (CaseInsensitiveContainsQuest(o.description, needle)) {
                    match = true;
                    break;
                }
            }
        }
        if (!match) return false;
    }
    return true;
}

void DrawQuestStatusEmblem(ImDrawList* dl, ImVec2 ctr, float rad, const QuestDef& q, bool tracked, float animTimeSec) {
    ImU32 fillCol = q.completed ? IM_COL32(28, 72, 34, 245)
                  : (q.failed ? IM_COL32(78, 22, 22, 245)
                              : (q.primary ? IM_COL32(72, 50, 14, 245) : IM_COL32(24, 48, 76, 245)));
    ImU32 ringCol = q.completed ? IM_COL32(92, 240, 112, 255)
                  : (q.failed ? IM_COL32(242, 82, 72, 255)
                              : (q.primary ? IM_COL32(252, 212, 76, 255) : IM_COL32(92, 186, 255, 255)));

    if (tracked && !q.completed && !q.failed) {
        float pulse = 0.50f + 0.50f * std::sin(animTimeSec * 4.0f);
        dl->AddCircle(ctr, rad + 2.5f, IM_COL32(255, 218, 78, static_cast<int>(80.0f + 115.0f * pulse)), 20, 2.0f);
    }

    dl->AddCircleFilled(ctr, rad, fillCol, 20);
    dl->AddCircle(ctr, rad, ringCol, 20, 1.7f);

    const char* glyph = q.completed ? "✓" : (q.failed ? "✕" : (tracked ? "!" : (q.primary ? "!" : "?")));
    ImVec2 gsz = ImGui::CalcTextSize(glyph);
    dl->AddText({ctr.x - gsz.x * 0.5f, ctr.y - gsz.y * 0.5f - 0.5f}, ringCol, glyph);
}

} // namespace

void DrawWowQuestLogWindow(bool* pOpen,
                           WowQuestLogState& state,
                           const UnitInspectorView* hero,
                           SimWorld& sim,
                           SceneRenderer& renderer,
                           AudioEngine& audio,
                           float animTimeSec) {
    if (!pOpen || !*pOpen) return;

    ImGui::SetNextWindowSize(ImVec2(880.0f, 575.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(780.0f, 500.0f), ImVec2(1240.0f, 820.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.064f, 0.056f, 0.050f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.76f, 0.59f, 0.28f, 0.92f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.8f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));

    if (!ImGui::Begin("艾泽拉斯任务典籍 — 主线与支线日志 [J]", pOpen, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        return;
    }

    ImDrawList* wdl = ImGui::GetWindowDrawList();
    const auto& allQuests = sim.quests();
    const std::string& trackedId = sim.trackedQuestId();

    int totalDiscovered = 0;
    int primaryCnt = 0;
    int sideCnt = 0;
    int activeCnt = 0;
    int completedCnt = 0;
    std::string trackedTitle;
    for (const auto& q : allQuests) {
        if (!q.discovered) continue;
        ++totalDiscovered;
        if (q.primary) ++primaryCnt; else ++sideCnt;
        if (q.completed) ++completedCnt;
        else if (!q.failed) ++activeCnt;
        if (q.id == trackedId) trackedTitle = q.title;
    }

    // =========================================================================
    // 1. TOP ORNATE QUEST TOME BANNER
    // =========================================================================
    {
        ImVec2 h0 = ImGui::GetCursorScreenPos();
        float hw = ImGui::GetContentRegionAvail().x;
        float hh = 60.0f;
        ImVec2 h1{h0.x + hw, h0.y + hh};
        DrawQuestBannerFrame(wdl, h0, h1, 6.0f);

        // Left circular medallion (hero class emblem or golden '!' quest crest)
        ImVec2 embC{h0.x + 31.0f, h0.y + hh * 0.5f};
        wdl->AddCircleFilled(embC, 22.0f, IM_COL32(18, 14, 11, 250), 28);
        uint64_t embTex = 0;
        if (hero && hero->isHero) {
            std::string_view clsKey = HeroClassKey(hero->heroClass);
            embTex = renderer.getHdClassEmblemTexture(clsKey);
            if (!embTex) embTex = renderer.getHdPortraitTexture(hero->modelKind.empty() ? clsKey : std::string_view(hero->modelKind));
        }
        if (embTex) {
            wdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(embTex)),
                                 {embC.x - 19.0f, embC.y - 19.0f}, {embC.x + 19.0f, embC.y + 19.0f},
                                 {0, 0}, {1, 1}, IM_COL32_WHITE, 19.0f);
        } else {
            wdl->AddCircleFilled(embC, 16.0f, IM_COL32(72, 50, 14, 240), 20);
            ImVec2 exSz = ImGui::CalcTextSize("!");
            wdl->AddText({embC.x - exSz.x * 0.5f, embC.y - exSz.y * 0.5f}, IM_COL32(255, 224, 78, 255), "!");
        }
        wdl->AddCircle(embC, 22.0f, IM_COL32(224, 180, 84, 255), 28, 2.2f);

        // Title & Counters
        ImGui::SetCursorScreenPos({h0.x + 64.0f, h0.y + 7.0f});
        if (hero && hero->isHero) {
            ImGui::TextColored(QuestClassColor(hero->heroClass), "%s · 任务日志典籍", hero->displayName.c_str());
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "艾泽拉斯任务日志典籍");
        }
        ImGui::SameLine(0.0f, 12.0f);
        ImGui::TextColored(ImVec4(0.32f, 0.96f, 0.44f, 1.0f), "已完成 %d", completedCnt);
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.30f, 1.0f), "· 进行中 %d", activeCnt);
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::TextDisabled("· 总计 %d", totalDiscovered);

        ImGui::SetCursorScreenPos({h0.x + 64.0f, h0.y + 31.0f});
        if (!trackedTitle.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.38f, 1.0f), "★ 当前追踪: %s", trackedTitle.c_str());
        } else {
            ImGui::TextDisabled("当前未追踪活跃任务 (可在右侧详情页设为追踪)");
        }

        // Right-side HUD Tracker toggle & progress badge
        ImGui::SetCursorScreenPos({h1.x - 196.0f, h0.y + 18.0f});
        ImGui::Checkbox("屏幕右侧追踪浮窗##hudTrackChk", &state.showHudTracker);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("在游戏视口右侧（小地图下方）常驻显示当前追踪任务的实时目标进度");
        }

        ImGui::SetCursorScreenPos({h0.x, h1.y + 8.0f});
    }

    // =========================================================================
    // 2. FILTER TABS & SEARCH BAR
    // =========================================================================
    {
        auto drawTab = [&](int idx, const std::string& label) {
            bool active = (state.filterTab == idx);
            if (active) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.66f, 0.46f, 0.12f, 0.98f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.80f, 0.56f, 0.16f, 1.0f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.14f, 0.11f, 0.92f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.32f, 0.24f, 0.14f, 0.96f));
            }
            if (ImGui::SmallButton(label.c_str())) {
                state.filterTab = idx;
                audio.playSfx("sfx.click", 0.55f);
            }
            ImGui::PopStyleColor(2);
        };

        drawTab(0, std::format("全部 ({})##qtab0", totalDiscovered));
        ImGui::SameLine(0.0f, 5.0f);
        drawTab(1, std::format("主线 ({})##qtab1", primaryCnt));
        ImGui::SameLine(0.0f, 5.0f);
        drawTab(2, std::format("支线 ({})##qtab2", sideCnt));
        ImGui::SameLine(0.0f, 5.0f);
        drawTab(3, std::format("进行中 ({})##qtab3", activeCnt));
        ImGui::SameLine(0.0f, 5.0f);
        drawTab(4, std::format("已完成 ({})##qtab4", completedCnt));

        ImGui::SameLine(0.0f, 12.0f);
        float remW = ImGui::GetContentRegionAvail().x;
        ImGui::SetNextItemWidth(std::max(120.0f, remW - 56.0f));
        ImGui::InputTextWithHint("##questSearch", "搜索任务名称 / 目标...", state.searchBuf, sizeof(state.searchBuf));
        ImGui::SameLine(0.0f, 5.0f);
        bool hasFilter = (state.filterTab != 0 || state.searchBuf[0] != '\0');
        ImGui::BeginDisabled(!hasFilter);
        if (ImGui::SmallButton("重置##qrst")) {
            state.filterTab = 0;
            state.searchBuf[0] = '\0';
        }
        ImGui::EndDisabled();
    }

    ImGui::Spacing();

    // Filter quest list and ensure valid selection
    std::vector<const QuestDef*> filtered;
    for (const auto& q : allQuests) {
        if (MatchesQuestFilter(q, state)) filtered.push_back(&q);
    }
    const QuestDef* selectedQuest = nullptr;
    for (const QuestDef* q : filtered) {
        if (q->id == state.selectedQuestId) { selectedQuest = q; break; }
    }
    if (!selectedQuest && !filtered.empty()) {
        // Default to tracked quest if present in filtered list, else first item
        for (const QuestDef* q : filtered) {
            if (q->id == trackedId) { selectedQuest = q; break; }
        }
        if (!selectedQuest) selectedQuest = filtered.front();
        state.selectedQuestId = selectedQuest->id;
    }

    // =========================================================================
    // 3. DUAL-PAGE OPEN PARCHMENT TOME (LEFT DIRECTORY | GOLDEN SPINE | RIGHT SCROLL)
    // =========================================================================
    const float bookH = std::max(360.0f, ImGui::GetContentRegionAvail().y);
    const float bookW = ImGui::GetContentRegionAvail().x;
    const float spineW = 12.0f;
    const float leftW = std::floor((bookW - spineW) * 0.45f);
    const float rightW = std::max(280.0f, bookW - leftW - spineW);

    // ---- LEFT PAGE: QUEST INDEX ----
    ImGui::BeginChild("WowQuestLeftPage", ImVec2(leftW, bookH), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImDrawList* ldl = ImGui::GetWindowDrawList();
        ImVec2 lp0 = ImGui::GetWindowPos();
        ImVec2 lp1{lp0.x + leftW, lp0.y + bookH};
        DrawQuestParchmentPage(ldl, lp0, lp1, true);

        ImGui::SetCursorScreenPos({lp0.x + 12.0f, lp0.y + 10.0f});
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.34f, 1.0f), "任务目录 (%zu)", filtered.size());
        ldl->AddLine({lp0.x + 10.0f, lp0.y + 32.0f}, {lp1.x - 10.0f, lp0.y + 32.0f}, IM_COL32(174, 138, 66, 145), 1.1f);

        ImGui::SetCursorScreenPos({lp0.x + 8.0f, lp0.y + 38.0f});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::BeginChild("WowQuestListScroll", ImVec2(leftW - 16.0f, std::max(160.0f, bookH - 46.0f)), false);
        {
            if (filtered.empty()) {
                ImGui::Spacing();
                ImGui::TextDisabled("  当前筛选条件下没有任务记录。");
            } else {
                ImDrawList* cdl = ImGui::GetWindowDrawList();
                const float cardW = ImGui::GetContentRegionAvail().x;
                const float cardH = 62.0f;
                for (int qi = 0; qi < static_cast<int>(filtered.size()); ++qi) {
                    const QuestDef& q = *filtered[static_cast<std::size_t>(qi)];
                    const bool isSel = (selectedQuest && selectedQuest->id == q.id);
                    const bool isTracked = (q.id == trackedId && !q.completed && !q.failed);
                    int doneObj = 0, totalObj = 0;
                    float prog = ComputeQuestProgress(q, doneObj, totalObj);

                    ImGui::PushID(9200 + qi);
                    ImVec2 c0 = ImGui::GetCursorScreenPos();
                    ImVec2 c1{c0.x + cardW, c0.y + cardH};
                    bool clicked = ImGui::InvisibleButton("##qCard", ImVec2(cardW, cardH));
                    bool dblClicked = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                    bool hov = ImGui::IsItemHovered();

                    ImU32 bgTop = isSel ? IM_COL32(62, 46, 22, 238) : (hov ? IM_COL32(42, 34, 24, 232) : IM_COL32(22, 18, 15, 225));
                    ImU32 bgBot = isSel ? IM_COL32(38, 28, 14, 245) : (hov ? IM_COL32(26, 21, 16, 240) : IM_COL32(15, 13, 11, 238));
                    cdl->AddRectFilledMultiColor(c0, c1, bgTop, bgTop, bgBot, bgBot);

                    ImU32 bdCol = isSel ? IM_COL32(252, 214, 92, 255)
                                : (hov ? IM_COL32(218, 180, 88, 235) : IM_COL32(118, 94, 52, 175));
                    cdl->AddRect(c0, c1, bdCol, 5.0f, 0, isSel ? 1.8f : 1.15f);

                    DrawQuestStatusEmblem(cdl, {c0.x + 24.0f, c0.y + cardH * 0.5f}, 14.5f, q, isTracked, animTimeSec);

                    const float tx = c0.x + 48.0f;
                    cdl->PushClipRect({tx, c0.y + 4.0f}, {c1.x - 8.0f, c1.y - 4.0f}, true);

                    // Line 1: [主线/支线] + Quest Title
                    const char* kindTag = q.primary ? "[主线]" : "[支线]";
                    ImU32 kindCol = q.primary ? IM_COL32(255, 206, 72, 255) : IM_COL32(98, 192, 255, 255);
                    cdl->AddText({tx, c0.y + 7.0f}, kindCol, kindTag);
                    float kw = ImGui::CalcTextSize(kindTag).x + 6.0f;
                    ImU32 titleCol = q.completed ? IM_COL32(96, 240, 120, 255)
                                   : (q.failed ? IM_COL32(238, 92, 82, 255) : IM_COL32(250, 242, 220, 255));
                    cdl->AddText({tx + kw, c0.y + 7.0f}, titleCol, q.title.c_str());

                    // Line 2: Status / Tracked tag + Reward preview
                    const bool readyTurnIn = q.requireTurnIn && q.readyToTurnIn();
                    std::string metaTxt = q.completed ? "✓ 已完成"
                                        : (q.failed ? "✕ 已失败"
                                                    : (readyTurnIn ? "? 可交付" : (isTracked ? "★ 追踪中" : "进行中")));
                    ImU32 metaCol = q.completed ? IM_COL32(96, 240, 120, 240)
                                  : (q.failed ? IM_COL32(238, 92, 82, 240)
                                              : (readyTurnIn ? IM_COL32(112, 246, 138, 255)
                                                             : (isTracked ? IM_COL32(255, 224, 92, 255) : IM_COL32(190, 178, 150, 210))));
                    cdl->AddText({tx, c0.y + 26.0f}, metaCol, metaTxt.c_str());
                    std::string rewMini = std::format("{}金 · {}经验", q.rewardGold, q.rewardExp);
                    if (!q.rewardItems.empty()) rewMini += std::format(" · {}物品", q.rewardItems.size());
                    ImVec2 rwSz = ImGui::CalcTextSize(rewMini.c_str());
                    cdl->AddText({c1.x - rwSz.x - 10.0f, c0.y + 26.0f}, IM_COL32(215, 194, 134, 210), rewMini.c_str());

                    // Line 3: Mini objective progress bar
                    ImVec2 pb0{tx, c0.y + 46.0f};
                    ImVec2 pb1{c1.x - 10.0f, c0.y + 55.0f};
                    ImU32 pTop = q.completed ? IM_COL32(62, 212, 88, 255) : IM_COL32(224, 174, 58, 255);
                    ImU32 pBot = q.completed ? IM_COL32(28, 128, 46, 255) : IM_COL32(142, 98, 22, 255);
                    DrawQuestGlossyBar(cdl, pb0, pb1, prog, pTop, pBot, "");

                    cdl->PopClipRect();

                    if (clicked) {
                        state.selectedQuestId = q.id;
                        audio.playSfx("sfx.click", 0.55f);
                    }
                    if (dblClicked && !q.completed && !q.failed) {
                        sim.setTrackedQuest(q.id);
                        audio.playSfx("sfx.click", 0.75f);
                    }
                    ImGui::PopID();
                    ImGui::Dummy(ImVec2(0.0f, 3.0f));
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();

    // ---- CENTER GILDED BOOK SPINE ----
    ImGui::SameLine(0.0f, 0.0f);
    {
        ImVec2 sp0 = ImGui::GetCursorScreenPos();
        ImVec2 sp1{sp0.x + spineW, sp0.y + bookH};
        wdl->AddRectFilledMultiColor(sp0, sp1,
                                     IM_COL32(14, 11, 9, 255), IM_COL32(38, 28, 16, 255),
                                     IM_COL32(14, 11, 9, 255), IM_COL32(38, 28, 16, 255));
        float cx = sp0.x + spineW * 0.5f;
        wdl->AddLine({cx, sp0.y + 10.0f}, {cx, sp1.y - 10.0f}, IM_COL32(204, 162, 74, 185), 1.6f);
        for (int b = 0; b < 4; ++b) {
            float by = sp0.y + bookH * (0.20f + b * 0.20f);
            wdl->AddCircleFilled({cx, by}, 3.2f, IM_COL32(218, 176, 82, 235), 10);
        }
        ImGui::Dummy(ImVec2(spineW, bookH));
    }

    // ---- RIGHT PAGE: SELECTED QUEST DETAIL SCROLL ----
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::BeginChild("WowQuestRightPage", ImVec2(rightW, bookH), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImDrawList* rdl = ImGui::GetWindowDrawList();
        ImVec2 rp0 = ImGui::GetWindowPos();
        ImVec2 rp1{rp0.x + rightW, rp0.y + bookH};
        DrawQuestParchmentPage(rdl, rp0, rp1, false);

        if (!selectedQuest) {
            ImGui::SetCursorScreenPos({rp0.x + 20.0f, rp0.y + 24.0f});
            ImGui::TextDisabled("请从左侧目录选择一个任务查看详情、目标进度与奖励。");
        } else {
            const QuestDef& q = *selectedQuest;
            const bool isTracked = (q.id == trackedId && !q.completed && !q.failed);
            int doneObj = 0, totalObj = 0;
            float prog = ComputeQuestProgress(q, doneObj, totalObj);

            // Header Block
            DrawQuestStatusEmblem(rdl, {rp0.x + 34.0f, rp0.y + 34.0f}, 18.0f, q, isTracked, animTimeSec);
            ImGui::SetCursorScreenPos({rp0.x + 62.0f, rp0.y + 14.0f});
            ImGui::TextColored(q.completed ? ImVec4(0.35f, 0.98f, 0.45f, 1.0f) : ImVec4(1.0f, 0.86f, 0.34f, 1.0f),
                               "%s", q.title.c_str());

            ImGui::SetCursorScreenPos({rp0.x + 62.0f, rp0.y + 36.0f});
            ImGui::TextColored(q.primary ? ImVec4(1.0f, 0.80f, 0.30f, 1.0f) : ImVec4(0.45f, 0.78f, 1.0f, 1.0f),
                               "[%s任务]", q.primary ? "主线" : "支线");
            ImGui::SameLine(0.0f, 10.0f);
            const bool readyTurnIn = q.requireTurnIn && q.readyToTurnIn();
            ImGui::TextColored(q.completed ? ImVec4(0.32f, 0.96f, 0.44f, 1.0f)
                                           : (q.failed ? ImVec4(1.0f, 0.35f, 0.30f, 1.0f)
                                                       : (readyTurnIn ? ImVec4(0.42f, 0.98f, 0.54f, 1.0f)
                                                                      : (isTracked ? ImVec4(1.0f, 0.88f, 0.36f, 1.0f)
                                                                                   : ImVec4(0.84f, 0.80f, 0.68f, 1.0f)))),
                               "%s  ·  目标完成 %d/%d",
                               q.completed ? "✓ 已完成" : (q.failed ? "✕ 已失败"
                                                                    : (readyTurnIn ? "? 可交付"
                                                                                   : (isTracked ? "★ 正在追踪" : "进行中"))),
                               doneObj, totalObj);

            rdl->AddLine({rp0.x + 12.0f, rp0.y + 62.0f}, {rp1.x - 12.0f, rp0.y + 62.0f}, IM_COL32(178, 142, 68, 155), 1.2f);

            // Scrollable Detail Body
            ImGui::SetCursorScreenPos({rp0.x + 12.0f, rp0.y + 68.0f});
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
            ImGui::BeginChild("WowQuestDetailScroll", ImVec2(rightW - 24.0f, std::max(160.0f, bookH - 126.0f)), false);
            {
                ImDrawList* ddl = ImGui::GetWindowDrawList();
                const float innerW = ImGui::GetContentRegionAvail().x;

                // 3A. Quest Lore / Description Card
                ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.36f, 1.0f), "✦ 任务概述");
                ImVec2 d0 = ImGui::GetCursorScreenPos();
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.11f, 0.09f, 0.07f, 0.72f));
                ImGui::BeginChild("QuestDescCard", ImVec2(innerW, 74.0f), true);
                ImGui::TextColored(ImVec4(0.94f, 0.90f, 0.78f, 1.0f), "");
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::TextWrapped("%s", q.description.empty() ? "暂无详细背景描述。" : q.description.c_str());
                ImGui::EndChild();
                ImGui::PopStyleColor();
                (void)d0;

                // 3A2. Requirements (level / prerequisite quest)
                if (q.reqLevel > 0 || !q.prereqQuestId.empty()) {
                    ImGui::Spacing();
                    if (q.reqLevel > 0) {
                        ImGui::TextColored(ImVec4(0.86f, 0.76f, 0.52f, 1.0f), "接取等级: Lv.%d", q.reqLevel);
                        if (!q.prereqQuestId.empty()) ImGui::SameLine(0.0f, 14.0f);
                    }
                    if (!q.prereqQuestId.empty()) {
                        std::string preTitle = q.prereqQuestId;
                        for (const auto& oq : allQuests) {
                            if (oq.id == q.prereqQuestId) { preTitle = oq.title; break; }
                        }
                        ImGui::TextColored(ImVec4(0.86f, 0.76f, 0.52f, 1.0f), "前置任务: %s", preTitle.c_str());
                    }
                }

                // 3B. Objectives Section with Individual Glossy Progress Bars
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.55f, 0.88f, 1.0f, 1.0f), "❖ 任务目标 (%d / %d)", doneObj, totalObj);
                if (q.objectives.empty()) {
                    ImGui::TextDisabled("  (无细分子目标，满足触发条件即完成)");
                } else {
                    for (int oi = 0; oi < static_cast<int>(q.objectives.size()); ++oi) {
                        const auto& o = q.objectives[static_cast<std::size_t>(oi)];
                        int32_t tgt = std::max(1, o.target);
                        bool oDone = q.completed || o.completed || (o.current >= tgt);
                        float oRatio = oDone ? 1.0f : std::clamp(static_cast<float>(o.current) / static_cast<float>(tgt), 0.0f, 1.0f);

                        ImVec2 op0 = ImGui::GetCursorScreenPos();
                        float oh = 42.0f;
                        ImVec2 op1{op0.x + innerW, op0.y + oh};
                        ddl->AddRectFilled(op0, op1, IM_COL32(20, 17, 14, 215), 4.0f);
                        ddl->AddRect(op0, op1, oDone ? IM_COL32(72, 212, 92, 200) : IM_COL32(126, 102, 56, 165), 4.0f, 0, 1.1f);

                        std::string objLine = std::format("{} {}", oDone ? "✓" : "•", o.description);
                        ddl->AddText({op0.x + 8.0f, op0.y + 4.0f},
                                     oDone ? IM_COL32(96, 245, 118, 255) : IM_COL32(246, 238, 216, 255),
                                     objLine.c_str());
                        std::string cntTxt = std::format("{} / {}", oDone ? tgt : o.current, tgt);
                        ImVec2 cts = ImGui::CalcTextSize(cntTxt.c_str());
                        ddl->AddText({op1.x - cts.x - 8.0f, op0.y + 4.0f},
                                     oDone ? IM_COL32(96, 245, 118, 255) : IM_COL32(255, 218, 92, 255),
                                     cntTxt.c_str());

                        ImVec2 ob0{op0.x + 8.0f, op0.y + 26.0f};
                        ImVec2 ob1{op1.x - 8.0f, op0.y + 35.0f};
                        DrawQuestGlossyBar(ddl, ob0, ob1, oRatio,
                                           oDone ? IM_COL32(58, 212, 84, 255) : IM_COL32(62, 168, 236, 255),
                                           oDone ? IM_COL32(26, 126, 42, 255) : IM_COL32(28, 92, 152, 255),
                                           "");
                        ImGui::Dummy(ImVec2(innerW, oh + 4.0f));
                    }
                }

                // 3C. Rewards Section (Gilded Gold & Experience Medallion Cards)
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f), "★ 任务奖励");
                const float rGap = 10.0f;
                const float rCardW = std::floor((innerW - rGap) * 0.5f);
                const float rCardH = 48.0f;
                ImVec2 rw0 = ImGui::GetCursorScreenPos();

                // Gold Reward Card
                ImVec2 g1{rw0.x + rCardW, rw0.y + rCardH};
                ddl->AddRectFilledMultiColor(rw0, g1,
                                             IM_COL32(62, 46, 16, 235), IM_COL32(42, 30, 12, 235),
                                             IM_COL32(28, 20, 9, 245),  IM_COL32(20, 15, 8, 245));
                ddl->AddRect(rw0, g1, IM_COL32(236, 192, 82, 240), 5.0f, 0, 1.4f);
                ddl->AddCircleFilled({rw0.x + 24.0f, rw0.y + rCardH * 0.5f}, 12.0f, IM_COL32(246, 198, 48, 255), 18);
                ddl->AddCircle({rw0.x + 24.0f, rw0.y + rCardH * 0.5f}, 12.0f, IM_COL32(255, 240, 168, 255), 18, 1.5f);
                ddl->AddText({rw0.x + 17.5f, rw0.y + rCardH * 0.5f - 8.0f}, IM_COL32(42, 24, 4, 255), "金");
                ddl->AddText({rw0.x + 44.0f, rw0.y + 6.0f}, IM_COL32(215, 198, 154, 225), "金币赏金");
                std::string gAmt = std::format("+{} 金币", q.rewardGold);
                ddl->AddText({rw0.x + 44.0f, rw0.y + 24.0f}, IM_COL32(255, 222, 82, 255), gAmt.c_str());

                // Experience Reward Card
                ImVec2 e0{g1.x + rGap, rw0.y};
                ImVec2 e1{e0.x + rCardW, rw0.y + rCardH};
                ddl->AddRectFilledMultiColor(e0, e1,
                                             IM_COL32(48, 24, 68, 235), IM_COL32(34, 18, 48, 235),
                                             IM_COL32(22, 12, 32, 245), IM_COL32(16, 10, 24, 245));
                ddl->AddRect(e0, e1, IM_COL32(182, 102, 242, 240), 5.0f, 0, 1.4f);
                ddl->AddCircleFilled({e0.x + 24.0f, e0.y + rCardH * 0.5f}, 12.0f, IM_COL32(158, 62, 226, 255), 18);
                ddl->AddCircle({e0.x + 24.0f, e0.y + rCardH * 0.5f}, 12.0f, IM_COL32(230, 186, 255, 255), 18, 1.5f);
                ddl->AddText({e0.x + 17.5f, e0.y + rCardH * 0.5f - 8.0f}, IM_COL32(252, 244, 255, 255), "经");
                ddl->AddText({e0.x + 44.0f, e0.y + 6.0f}, IM_COL32(216, 196, 238, 225), "英雄经验");
                std::string eAmt = std::format("+{} 经验", q.rewardExp);
                ddl->AddText({e0.x + 44.0f, e0.y + 24.0f}, IM_COL32(212, 146, 255, 255), eAmt.c_str());

                ImGui::Dummy(ImVec2(innerW, rCardH + 6.0f));
                if (q.rewardSkillPoints > 0) {
                    ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.40f, 1.0f), "✦ 技能点奖励: +%d", q.rewardSkillPoints);
                }
                if (q.rewardTalentPoints > 0) {
                    ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.40f, 1.0f), "✦ 天赋点奖励: +%d", q.rewardTalentPoints);
                }
                if (!q.rewardRepFaction.empty() && q.rewardRepAmount > 0) {
                    const auto* fp = sim.objectDB().getFactionById(ProtoId(q.rewardRepFaction));
                    std::string fn = fp ? sim.objectDB().stringTable().lookup(fp->nameKey) : q.rewardRepFaction;
                    ImGui::TextColored(ImVec4(0.56f, 0.86f, 0.98f, 1.0f), "✦ 声望奖励: %s +%d", fn.c_str(), q.rewardRepAmount);
                }
                for (const auto& ri : q.rewardItems) {
                    if (ri.itemId.empty()) continue;
                    const auto* ip = sim.objectDB().getItemById(ProtoId(ri.itemId));
                    std::string nm = ip ? sim.objectDB().stringTable().lookup(ip->nameKey) : ri.itemId;
                    Color4 rc = ItemRarityColor(ip ? ip->rarity : ItemRarity::Uncommon);
                    ImGui::TextColored(ImVec4(rc.r, rc.g, rc.b, 1.0f), "  ◆ 物品奖励: %s ×%d", nm.c_str(), ri.count);
                }
                (void)prog;
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();

            // 3D. Right Page Footer Action Bar
            ImGui::SetCursorScreenPos({rp0.x + 14.0f, rp1.y - 46.0f});
            rdl->AddLine({rp0.x + 12.0f, rp1.y - 52.0f}, {rp1.x - 12.0f, rp1.y - 52.0f}, IM_COL32(178, 142, 68, 145), 1.2f);

            const bool canTrack = (!q.completed && !q.failed && !isTracked);
            ImGui::BeginDisabled(!canTrack);
            if (canTrack) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.74f, 0.52f, 0.12f, 0.98f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.66f, 0.18f, 1.0f));
            }
            const char* trackLbl = q.completed ? "✓ 任务已完成##qTrackBtn"
                                 : (q.failed ? "✕ 任务已失败##qTrackBtn"
                                             : (isTracked ? "★ 当前正在追踪##qTrackBtn" : "★ 设为当前追踪任务##qTrackBtn"));
            if (ImGui::Button(trackLbl, ImVec2(210.0f, 34.0f))) {
                if (sim.setTrackedQuest(q.id)) {
                    audio.playSfx("sfx.click", 0.8f);
                }
            }
            if (canTrack) ImGui::PopStyleColor(2);
            ImGui::EndDisabled();

            ImGui::SameLine(0.0f, 10.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("任务 ID: %s", q.id.c_str());
        }
    }
    ImGui::EndChild();

    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void DrawWowQuestTrackerHud(const WowQuestLogState& state,
                            SimWorld& sim,
                            float anchorRightX,
                            float anchorTopY,
                            bool* outOpenQuestLog) {
    if (!state.showHudTracker) return;
    const std::string& trackedId = sim.trackedQuestId();
    if (trackedId.empty()) return;

    const QuestDef* tracked = nullptr;
    for (const auto& q : sim.quests()) {
        if (q.id == trackedId && !q.completed && !q.failed && q.discovered) {
            tracked = &q;
            break;
        }
    }
    if (!tracked) return;

    const float hudW = 228.0f;
    ImGui::SetNextWindowPos({anchorRightX - hudW, anchorTopY}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({hudW, 0.0f}, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(9.0f, 7.0f));
    ImGui::Begin("##WowQuestTrackerHud", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoFocusOnAppearing);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p0 = ImGui::GetWindowPos();
    ImVec2 p1{p0.x + ImGui::GetWindowWidth(), p0.y + ImGui::GetWindowHeight()};
    dl->AddRectFilledMultiColor(p0, p1,
                                IM_COL32(22, 18, 15, 205), IM_COL32(22, 18, 15, 205),
                                IM_COL32(12, 10, 9, 218),  IM_COL32(12, 10, 9, 218));
    dl->AddRect(p0, p1, IM_COL32(188, 148, 68, 210), 5.0f, 0, 1.3f);

    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f), "★ %s", tracked->title.c_str());
    if (outOpenQuestLog && ImGui::IsItemClicked()) {
        *outOpenQuestLog = !(*outOpenQuestLog);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("点击打开完整任务日志 [J]");
    }
    ImGui::Separator();
    for (const auto& o : tracked->objectives) {
        int32_t tgt = std::max(1, o.target);
        bool done = o.completed || (o.current >= tgt);
        ImGui::TextColored(done ? ImVec4(0.32f, 0.96f, 0.44f, 1.0f) : ImVec4(0.92f, 0.88f, 0.78f, 1.0f),
                           "%s %s (%d/%d)", done ? "✓" : "•", o.description.c_str(),
                           done ? tgt : o.current, tgt);
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

} // namespace wce
