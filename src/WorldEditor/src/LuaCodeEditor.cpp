#include "WorldEditor/LuaCodeEditor.hpp"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <format>
#include <unordered_map>
#include <unordered_set>

namespace wce {

namespace {

const std::unordered_set<std::string_view>& LuaKeywords() {
    static const std::unordered_set<std::string_view> kKw = {
        "and", "break", "do", "else", "elseif", "end", "for", "function",
        "goto", "if", "in", "local", "not", "or", "repeat", "return",
        "then", "until", "while"
    };
    return kKw;
}

const std::unordered_set<std::string_view>& LuaLiterals() {
    static const std::unordered_set<std::string_view> kLit = {
        "nil", "true", "false"
    };
    return kLit;
}

const std::unordered_set<std::string_view>& LuaBuiltins() {
    static const std::unordered_set<std::string_view> kBi = {
        "Engine", "math", "string", "table", "utf8", "coroutine",
        "pairs", "ipairs", "next", "tonumber", "tostring", "type",
        "assert", "error", "pcall", "xpcall", "select", "print",
        "setmetatable", "getmetatable", "rawget", "rawset", "rawequal",
        "Wait", "_G", "_VERSION"
    };
    return kBi;
}

bool IsIdentStart(unsigned char c) noexcept {
    return std::isalpha(c) || c == '_' || c >= 0x80;
}

bool IsIdentChar(unsigned char c) noexcept {
    return std::isalnum(c) || c == '_' || c >= 0x80;
}

ImU32 TokenColor(LuaTokenKind kind) noexcept {
    switch (kind) {
        case LuaTokenKind::Keyword:  return IM_COL32(197, 134, 192, 255); // Violet-Pink
        case LuaTokenKind::Literal:  return IM_COL32(86,  156, 214, 255); // Sky Blue
        case LuaTokenKind::Builtin:  return IM_COL32(78,  201, 176, 255); // Teal-Cyan
        case LuaTokenKind::Function: return IM_COL32(220, 220, 170, 255); // Warm Yellow
        case LuaTokenKind::Number:   return IM_COL32(181, 206, 168, 255); // Mint Green
        case LuaTokenKind::String:   return IM_COL32(206, 145, 120, 255); // Coral Orange
        case LuaTokenKind::Comment:  return IM_COL32(106, 153, 85,  255); // Forest Green
        case LuaTokenKind::Operator: return IM_COL32(190, 200, 212, 255); // Cool Silver
        case LuaTokenKind::Plain:
        default:                     return IM_COL32(226, 232, 240, 255); // Bright Text
    }
}

} // namespace

std::vector<LuaHighlightedLine> TokenizeLuaDocument(std::string_view source) {
    std::vector<LuaHighlightedLine> lines;
    std::size_t pos = 0;
    bool inLongComment = false;
    bool inLongString = false;

    while (pos <= source.size()) {
        std::size_t nl = source.find('\n', pos);
        std::string_view rawLine = (nl == std::string_view::npos)
            ? source.substr(pos)
            : source.substr(pos, nl - pos);
        if (!rawLine.empty() && rawLine.back() == '\r') rawLine.remove_suffix(1);

        LuaHighlightedLine hl;
        hl.text = std::string(rawLine);
        const std::size_t n = rawLine.size();
        std::size_t i = 0;

        auto pushTok = [&](std::size_t start, std::size_t len, LuaTokenKind kind) {
            if (len == 0) return;
            if (!hl.tokens.empty() && hl.tokens.back().kind == kind &&
                hl.tokens.back().start + hl.tokens.back().length == start) {
                hl.tokens.back().length += len;
            } else {
                hl.tokens.push_back({start, len, kind});
            }
        };

        while (i < n) {
            if (inLongComment) {
                std::size_t endPos = rawLine.find("]]", i);
                if (endPos == std::string_view::npos) {
                    pushTok(i, n - i, LuaTokenKind::Comment);
                    i = n;
                } else {
                    pushTok(i, (endPos + 2) - i, LuaTokenKind::Comment);
                    i = endPos + 2;
                    inLongComment = false;
                }
                continue;
            }
            if (inLongString) {
                std::size_t endPos = rawLine.find("]]", i);
                if (endPos == std::string_view::npos) {
                    pushTok(i, n - i, LuaTokenKind::String);
                    i = n;
                } else {
                    pushTok(i, (endPos + 2) - i, LuaTokenKind::String);
                    i = endPos + 2;
                    inLongString = false;
                }
                continue;
            }

            char c = rawLine[i];
            if (c == ' ' || c == '\t') {
                std::size_t s = i;
                while (i < n && (rawLine[i] == ' ' || rawLine[i] == '\t')) ++i;
                pushTok(s, i - s, LuaTokenKind::Plain);
                continue;
            }

            // Comments: -- or --[[
            if (c == '-' && i + 1 < n && rawLine[i + 1] == '-') {
                if (i + 3 < n && rawLine[i + 2] == '[' && rawLine[i + 3] == '[') {
                    std::size_t endPos = rawLine.find("]]", i + 4);
                    if (endPos == std::string_view::npos) {
                        pushTok(i, n - i, LuaTokenKind::Comment);
                        inLongComment = true;
                        i = n;
                    } else {
                        pushTok(i, (endPos + 2) - i, LuaTokenKind::Comment);
                        i = endPos + 2;
                    }
                } else {
                    pushTok(i, n - i, LuaTokenKind::Comment);
                    i = n;
                }
                continue;
            }

            // Long bracket string [[...]]
            if (c == '[' && i + 1 < n && rawLine[i + 1] == '[') {
                std::size_t endPos = rawLine.find("]]", i + 2);
                if (endPos == std::string_view::npos) {
                    pushTok(i, n - i, LuaTokenKind::String);
                    inLongString = true;
                    i = n;
                } else {
                    pushTok(i, (endPos + 2) - i, LuaTokenKind::String);
                    i = endPos + 2;
                }
                continue;
            }

            // Quoted strings "..." or '...'
            if (c == '"' || c == '\'') {
                char quote = c;
                std::size_t s = i++;
                while (i < n) {
                    if (rawLine[i] == '\\' && i + 1 < n) {
                        i += 2;
                        continue;
                    }
                    if (rawLine[i] == quote) {
                        ++i;
                        break;
                    }
                    ++i;
                }
                pushTok(s, i - s, LuaTokenKind::String);
                continue;
            }

            // Numbers (decimal, float, hex 0x...)
            if (std::isdigit(static_cast<unsigned char>(c)) ||
                (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(rawLine[i + 1])))) {
                std::size_t s = i;
                if (c == '0' && i + 1 < n && (rawLine[i + 1] == 'x' || rawLine[i + 1] == 'X')) {
                    i += 2;
                    while (i < n && std::isxdigit(static_cast<unsigned char>(rawLine[i]))) ++i;
                } else {
                    while (i < n && (std::isdigit(static_cast<unsigned char>(rawLine[i])) || rawLine[i] == '.')) ++i;
                    if (i < n && (rawLine[i] == 'e' || rawLine[i] == 'E')) {
                        ++i;
                        if (i < n && (rawLine[i] == '+' || rawLine[i] == '-')) ++i;
                        while (i < n && std::isdigit(static_cast<unsigned char>(rawLine[i]))) ++i;
                    }
                }
                pushTok(s, i - s, LuaTokenKind::Number);
                continue;
            }

            // Identifiers, keywords, builtins, function calls
            if (IsIdentStart(static_cast<unsigned char>(c))) {
                std::size_t s = i++;
                while (i < n && IsIdentChar(static_cast<unsigned char>(rawLine[i]))) ++i;
                std::string_view word = rawLine.substr(s, i - s);
                LuaTokenKind kind = LuaTokenKind::Plain;
                if (LuaKeywords().contains(word)) {
                    kind = LuaTokenKind::Keyword;
                } else if (LuaLiterals().contains(word)) {
                    kind = LuaTokenKind::Literal;
                } else if (LuaBuiltins().contains(word)) {
                    kind = LuaTokenKind::Builtin;
                } else {
                    std::size_t peek = i;
                    while (peek < n && rawLine[peek] == ' ') ++peek;
                    if (peek < n && (rawLine[peek] == '(' || rawLine[peek] == '{' || rawLine[peek] == '"')) {
                        kind = LuaTokenKind::Function;
                    }
                }
                pushTok(s, i - s, kind);
                continue;
            }

            // Operators & punctuation
            pushTok(i, 1, LuaTokenKind::Operator);
            ++i;
        }

        lines.push_back(std::move(hl));
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }

    if (lines.empty()) lines.push_back({});
    return lines;
}

void RenderHighlightedLuaView(const char* widgetId,
                              std::string_view source,
                              float height,
                              const LuaEditorRenderParams& params) {
    struct CachedTokens {
        uint64_t hash = 0;
        std::size_t len = 0;
        std::vector<LuaHighlightedLine> lines;
    };
    static std::unordered_map<std::string, CachedTokens> sTokenCache;
    uint64_t srcHash = 14695981039346656037ULL;
    for (unsigned char c : source) {
        srcHash ^= static_cast<uint64_t>(c);
        srcHash *= 1099511628211ULL;
    }
    auto& cache = sTokenCache[widgetId ? std::string(widgetId) : std::string()];
    if (cache.hash != srcHash || cache.len != source.size() || (cache.lines.empty() && !source.empty())) {
        cache.lines = TokenizeLuaDocument(source);
        cache.hash = srcHash;
        cache.len = source.size();
    }
    const auto& lines = cache.lines;

    // Condition editor popup state keyed per-render
    static std::string sCondPopupKey;
    static int32_t sCondEditLine = -1;
    static char sCondBuf[256] = "";

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.07f, 0.08f, 0.11f, 1.0f));
    ImGui::BeginChild(widgetId, ImVec2(0.0f, height), true, ImGuiWindowFlags_HorizontalScrollbar);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float lineH = ImGui::GetTextLineHeight() + 3.0f;
    const float gutterW = 54.0f;
    const float contentStartX = ImGui::GetCursorScreenPos().x;
    const float availW = std::max(ImGui::GetContentRegionAvail().x, 420.0f);

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(lines.size()), lineH);
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const std::size_t idx = static_cast<std::size_t>(row);
            const int32_t lineNo = static_cast<int32_t>(idx + 1);
            const auto& hl = lines[idx];
            ImVec2 rowMin = ImGui::GetCursorScreenPos();
            ImVec2 rowMax{rowMin.x + std::max(availW, 900.0f), rowMin.y + lineH};

            const bool isPaused = (lineNo == params.pausedLine);
            const bool isError = (lineNo == params.errorLine);
            const bool hasBp = params.breakpoints && params.breakpoints->contains(lineNo);
            std::string bpCond;
            if (params.breakpointConditions) {
                if (auto it = params.breakpointConditions->find(lineNo); it != params.breakpointConditions->end()) {
                    bpCond = it->second;
                }
            }

            // Row background highlight (paused execution line > error line > subtle zebra)
            if (isPaused) {
                dl->AddRectFilled(rowMin, rowMax, IM_COL32(128, 102, 18, 130));
            } else if (isError) {
                dl->AddRectFilled(rowMin, rowMax, IM_COL32(148, 28, 32, 115));
            } else if (hasBp) {
                dl->AddRectFilled(rowMin, rowMax, IM_COL32(110, 24, 34, 58));
            }

            // Gutter background & separator
            dl->AddRectFilled(rowMin, {rowMin.x + gutterW, rowMax.y}, IM_COL32(14, 16, 22, 230));
            dl->AddLine({rowMin.x + gutterW, rowMin.y}, {rowMin.x + gutterW, rowMax.y}, IM_COL32(48, 54, 68, 200), 1.0f);

            // Clickable gutter hit area for toggling / editing line breakpoints
            ImGui::PushID(lineNo);
            if (ImGui::InvisibleButton("##bpGutter", ImVec2(gutterW, lineH))) {
                if (params.onToggleBreakpoint) params.onToggleBreakpoint(lineNo);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && params.onSetBreakpointCondition) {
                sCondPopupKey = std::string(widgetId) + "_cond";
                sCondEditLine = lineNo;
                std::strncpy(sCondBuf, bpCond.c_str(), sizeof(sCondBuf) - 1);
                sCondBuf[sizeof(sCondBuf) - 1] = '\0';
                ImGui::OpenPopup(sCondPopupKey.c_str());
            }
            if (ImGui::IsItemHovered()) {
                ImGui::BeginTooltip();
                ImGui::Text("第 %d 行 (%s)", lineNo, params.sourceFile.c_str());
                ImGui::TextDisabled("左键: 切换断点 | 右键: 设置条件断点");
                if (hasBp && !bpCond.empty()) {
                    ImGui::TextColored({1.0f, 0.78f, 0.25f, 1.0f}, "断点条件: %s", bpCond.c_str());
                }
                if (isError && !params.errorMessage.empty()) {
                    ImGui::TextColored({1.0f, 0.35f, 0.35f, 1.0f}, "错误: %s", params.errorMessage.c_str());
                }
                ImGui::EndTooltip();
            }
            ImGui::PopID();

            // Breakpoint dot / Paused arrow / Error indicator in gutter
            ImVec2 dotC{rowMin.x + 11.0f, rowMin.y + lineH * 0.5f};
            if (hasBp) {
                dl->AddCircleFilled(dotC, 5.2f, bpCond.empty() ? IM_COL32(235, 62, 62, 255) : IM_COL32(248, 152, 32, 255), 14);
                dl->AddCircle(dotC, 5.2f, IM_COL32(255, 220, 200, 220), 14, 1.1f);
            }
            if (isPaused) {
                dl->AddTriangleFilled({rowMin.x + 7.0f, rowMin.y + 3.0f},
                                      {rowMin.x + 17.0f, rowMin.y + lineH * 0.5f},
                                      {rowMin.x + 7.0f, rowMax.y - 3.0f},
                                      IM_COL32(255, 224, 52, 255));
            } else if (isError && !hasBp) {
                dl->AddText({rowMin.x + 7.0f, rowMin.y + 1.0f}, IM_COL32(255, 78, 78, 255), "!");
            }

            // Line number
            std::string numStr = std::format("{:3d}", lineNo);
            dl->AddText({rowMin.x + 21.0f, rowMin.y + 1.5f},
                        isPaused ? IM_COL32(255, 232, 110, 255) : IM_COL32(118, 128, 148, 255),
                        numStr.c_str());

            // Syntax-highlighted tokens
            float curX = contentStartX + gutterW + 8.0f;
            float textY = rowMin.y + 1.5f;
            for (const auto& tok : hl.tokens) {
                const char* tBegin = hl.text.data() + tok.start;
                const char* tEnd = tBegin + tok.length;
                dl->AddText({curX, textY}, TokenColor(tok.kind), tBegin, tEnd);
                curX += ImGui::CalcTextSize(tBegin, tEnd).x;
            }

            // Optional SourceMap annotation badge
            if (params.sourceMap) {
                if (auto mapped = params.sourceMap->findByLuaLine(params.sourceFile, lineNo)) {
                    std::string badge = std::format("  -- [{}:#{}]", mapped->triggerId, mapped->astNodeId);
                    dl->AddText({curX + 6.0f, textY}, IM_COL32(115, 165, 210, 175), badge.c_str());
                    curX += ImGui::CalcTextSize(badge.c_str()).x + 6.0f;
                }
            }

            // Expand horizontal scroll width if needed
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::Dummy(ImVec2(std::max(10.0f, curX - (contentStartX + gutterW) + 24.0f), lineH));
        }
    }

    // Conditional breakpoint modal popup
    if (!sCondPopupKey.empty() && ImGui::BeginPopup(sCondPopupKey.c_str())) {
        ImGui::TextColored({1.0f, 0.85f, 0.35f, 1.0f}, "条件断点 (%s : 第 %d 行)", params.sourceFile.c_str(), sCondEditLine);
        ImGui::SetNextItemWidth(260.0f);
        ImGui::InputTextWithHint("##bpCondInput", "Lua 布尔表达式, 如 x > 10 (留空为无条件)", sCondBuf, sizeof(sCondBuf));
        if (ImGui::Button("确定")) {
            if (params.onSetBreakpointCondition && sCondEditLine > 0) {
                params.onSetBreakpointCondition(sCondEditLine, sCondBuf);
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("取消")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
}

bool RenderSplitLuaCodeEditor(const char* widgetId,
                              char* textBuf,
                              std::size_t bufSize,
                              float height,
                              int& viewMode,
                              const LuaEditorRenderParams& params) {
    bool modified = false;

    ImGui::TextDisabled("视图:");
    ImGui::SameLine();
    if (ImGui::RadioButton(("分栏高亮##" + std::string(widgetId)).c_str(), viewMode == 0)) viewMode = 0;
    ImGui::SameLine();
    if (ImGui::RadioButton(("高亮与断点##" + std::string(widgetId)).c_str(), viewMode == 1)) viewMode = 1;
    ImGui::SameLine();
    if (ImGui::RadioButton(("纯文本编辑##" + std::string(widgetId)).c_str(), viewMode == 2)) viewMode = 2;

    if (viewMode == 0) {
        float availW = ImGui::GetContentRegionAvail().x;
        float halfW = std::max(180.0f, (availW - 8.0f) * 0.48f);
        ImGui::BeginChild((std::string(widgetId) + "_EditCol").c_str(), ImVec2(halfW, height), false);
        if (ImGui::InputTextMultiline((std::string("##Edit_") + widgetId).c_str(), textBuf, bufSize,
                                      ImVec2(-1.0f, height), ImGuiInputTextFlags_AllowTabInput)) {
            modified = true;
        }
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild((std::string(widgetId) + "_HlCol").c_str(), ImVec2(0.0f, height), false);
        RenderHighlightedLuaView((std::string(widgetId) + "_HlView").c_str(), textBuf, height, params);
        ImGui::EndChild();
    } else if (viewMode == 1) {
        RenderHighlightedLuaView((std::string(widgetId) + "_HlOnly").c_str(), textBuf, height, params);
    } else {
        if (ImGui::InputTextMultiline((std::string("##EditOnly_") + widgetId).c_str(), textBuf, bufSize,
                                      ImVec2(-1.0f, height), ImGuiInputTextFlags_AllowTabInput)) {
            modified = true;
        }
    }
    return modified;
}

} // namespace wce
