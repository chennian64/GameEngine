#pragma once

#include "ScriptRuntime/EcaAst.hpp"

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace wce {

enum class LuaTokenKind : uint8_t {
    Plain = 0,
    Keyword,
    Literal,
    Builtin,
    Function,
    Number,
    String,
    Comment,
    Operator
};

struct LuaToken {
    std::size_t start = 0;
    std::size_t length = 0;
    LuaTokenKind kind = LuaTokenKind::Plain;
};

struct LuaHighlightedLine {
    std::string text;
    std::vector<LuaToken> tokens;
};

struct LuaEditorRenderParams {
    std::string sourceFile = "custom.lua";
    int32_t pausedLine = -1;
    int32_t errorLine = -1;
    std::string errorMessage;
    const SourceMap* sourceMap = nullptr;
    const std::set<int32_t>* breakpoints = nullptr;
    const std::unordered_map<int32_t, std::string>* breakpointConditions = nullptr;
    std::function<void(int32_t line)> onToggleBreakpoint;
    std::function<void(int32_t line, const std::string& cond)> onSetBreakpointCondition;
};

// Pure Lua 5.4 lexical tokenizer supporting multi-line --[[...]] comments & [[...]] strings
std::vector<LuaHighlightedLine> TokenizeLuaDocument(std::string_view source);

// Renders a VS-Code-style syntax-highlighted Lua view with line numbers, breakpoint gutter & debug markers
void RenderHighlightedLuaView(const char* widgetId,
                              std::string_view source,
                              float height,
                              const LuaEditorRenderParams& params);

// Renders an integrated editable Lua script pane with live syntax highlighting & clickable breakpoint gutter
bool RenderSplitLuaCodeEditor(const char* widgetId,
                              char* textBuf,
                              std::size_t bufSize,
                              float height,
                              int& viewMode, // 0 = Split (Edit + Highlight/Breakpoints), 1 = Highlight Only, 2 = Edit Only
                              const LuaEditorRenderParams& params);

} // namespace wce
