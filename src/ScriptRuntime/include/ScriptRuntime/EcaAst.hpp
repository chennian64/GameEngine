#pragma once

#include "ScriptRuntime/TriggerApiRegistry.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wce {

enum class ExprKind : uint8_t {
    LiteralNumber = 0,
    LiteralString,
    LiteralBool,
    VarRef,
    ApiCall,
    BinaryOp,
    RawLua
};

struct ExprNode {
    ExprKind kind = ExprKind::LiteralNumber;
    std::string value;           // literal text, variable name, apiId, or operator ("+", "-", "==", ">", "<=", "and", "or")
    std::vector<ExprNode> args;  // for ApiCall or BinaryOp (2 args)

    static ExprNode Number(double v);
    static ExprNode String(std::string s);
    static ExprNode Bool(bool b);
    static ExprNode Var(std::string name);
    static ExprNode Call(std::string apiId, std::vector<ExprNode> args = {});
    static ExprNode Binary(std::string op, ExprNode lhs, ExprNode rhs);
    static ExprNode Raw(std::string luaExpr);
};

enum class StmtKind : uint8_t {
    ActionCall = 0,
    SetVar,
    Wait,
    IfElse,
    ForLoop,
    ForEachUnit,
    CustomLua
};

struct StmtNode {
    uint32_t nodeId = 0;        // Unique AST node ID for SourceMap & ECA breakpoints!
    StmtKind kind = StmtKind::ActionCall;
    bool enabled = true;        // false = skipped by the transpiler (editor shows it greyed out)
    std::string apiOrVar;       // action apiId, var name, or custom Lua code
    std::vector<ExprNode> args; // action params, wait duration, SetVar RHS, or ForLoop [start, end]
    ExprNode condition;         // for IfElse
    std::vector<StmtNode> thenBody;
    std::vector<StmtNode> elseBody;
};

struct TriggerEventNode {
    std::string eventApiId;
    std::vector<ExprNode> args;
};

struct TriggerDef {
    std::string id;
    std::string name;
    std::string category = "General";
    bool enabled = true;
    std::vector<TriggerEventNode> events;
    std::vector<ExprNode> conditions;
    std::vector<StmtNode> actions;
};

struct GlobalVarDef {
    std::string name;
    std::string type = "number"; // "number", "string", "bool", "unit", "item", "region", "player", "unit_group"
    bool isArray = false;        // true = Lua table; VarRef args[0] is the 1-based index
    ExprNode initialValue = ExprNode::Number(0.0);
};

struct TriggerDocument {
    std::vector<GlobalVarDef> globals;
    std::vector<TriggerDef> triggers;
    uint32_t nextNodeId = 1;

    uint32_t allocateNodeId() noexcept { return nextNodeId++; }
    std::string toJson() const;
    bool fromJson(std::string_view jsonText, std::string* outError = nullptr);
};

// Bidirectional SourceMap: (luaFile, luaLine) <-> (triggerId, astNodeId)
struct SourceMapEntry {
    std::string luaFile;
    int32_t luaLine = 0;
    std::string triggerId;
    uint32_t astNodeId = 0;
};

class SourceMap {
public:
    void add(std::string luaFile, int32_t luaLine, std::string triggerId, uint32_t astNodeId);
    std::optional<SourceMapEntry> findByLuaLine(std::string_view luaFile, int32_t luaLine) const;
    std::optional<SourceMapEntry> findByAstNode(std::string_view triggerId, uint32_t astNodeId) const;
    const std::vector<SourceMapEntry>& entries() const noexcept { return entries_; }
    void clear() { entries_.clear(); }

    std::string toJson() const;
    bool fromJson(std::string_view jsonText);

private:
    std::vector<SourceMapEntry> entries_;
};

struct TranspileResult {
    bool ok = true;
    std::string luaSource;
    SourceMap sourceMap;
    std::vector<std::string> errors;
};

class EcaTranspiler {
public:
    static TranspileResult Transpile(const TriggerDocument& doc,
                                     const TriggerApiRegistry& registry,
                                     std::string_view virtualLuaFile = "triggers_gen.lua");
    static std::string RenderExprSummary(const ExprNode& expr, const TriggerApiRegistry& registry);
    static std::string RenderStmtSummary(const StmtNode& stmt, const TriggerApiRegistry& registry);
    static std::vector<ExprNode> MakeDefaultArgs(const TriggerApiSpec& spec);
};

} // namespace wce
