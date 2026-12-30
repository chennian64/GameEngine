#include "ScriptRuntime/EcaAst.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <format>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>

namespace wce {

using json = nlohmann::json;

// ---- ExprNode helpers ----
ExprNode ExprNode::Number(double v) {
    std::ostringstream oss;
    oss << std::setprecision(std::numeric_limits<double>::max_digits10) << v;
    return {ExprKind::LiteralNumber, oss.str(), {}};
}
ExprNode ExprNode::String(std::string s) { return {ExprKind::LiteralString, std::move(s), {}}; }
ExprNode ExprNode::Bool(bool b) { return {ExprKind::LiteralBool, b ? "true" : "false", {}}; }
ExprNode ExprNode::Var(std::string name) { return {ExprKind::VarRef, std::move(name), {}}; }
ExprNode ExprNode::Call(std::string apiId, std::vector<ExprNode> args) {
    return {ExprKind::ApiCall, std::move(apiId), std::move(args)};
}
ExprNode ExprNode::Binary(std::string op, ExprNode lhs, ExprNode rhs) {
    return {ExprKind::BinaryOp, std::move(op), {std::move(lhs), std::move(rhs)}};
}
ExprNode ExprNode::Raw(std::string luaExpr) { return {ExprKind::RawLua, std::move(luaExpr), {}}; }

// ---- JSON Serialization for TriggerDocument ----
namespace {

json ExprToJson(const ExprNode& e) {
    json j;
    j["kind"] = static_cast<int>(e.kind);
    j["value"] = e.value;
    json arr = json::array();
    for (const auto& a : e.args) arr.push_back(ExprToJson(a));
    j["args"] = std::move(arr);
    return j;
}

ExprNode JsonToExpr(const json& j) {
    ExprNode e;
    e.kind = static_cast<ExprKind>(j.value("kind", 0));
    e.value = j.value("value", "");
    if (j.contains("args") && j["args"].is_array()) {
        for (const auto& a : j["args"]) e.args.push_back(JsonToExpr(a));
    }
    return e;
}

json StmtToJson(const StmtNode& s) {
    json j;
    j["node_id"] = s.nodeId;
    j["kind"] = static_cast<int>(s.kind);
    j["enabled"] = s.enabled;
    j["api_or_var"] = s.apiOrVar;
    json args = json::array();
    for (const auto& a : s.args) args.push_back(ExprToJson(a));
    j["args"] = std::move(args);
    j["condition"] = ExprToJson(s.condition);
    json tb = json::array(), eb = json::array();
    for (const auto& st : s.thenBody) tb.push_back(StmtToJson(st));
    for (const auto& st : s.elseBody) eb.push_back(StmtToJson(st));
    j["then_body"] = std::move(tb);
    j["else_body"] = std::move(eb);
    return j;
}

StmtNode JsonToStmt(const json& j) {
    StmtNode s;
    s.nodeId = j.value("node_id", 0u);
    s.kind = static_cast<StmtKind>(j.value("kind", 0));
    s.enabled = j.value("enabled", true);
    s.apiOrVar = j.value("api_or_var", "");
    if (j.contains("args")) {
        for (const auto& a : j["args"]) s.args.push_back(JsonToExpr(a));
    }
    if (j.contains("condition")) s.condition = JsonToExpr(j["condition"]);
    if (j.contains("then_body")) {
        for (const auto& st : j["then_body"]) s.thenBody.push_back(JsonToStmt(st));
    }
    if (j.contains("else_body")) {
        for (const auto& st : j["else_body"]) s.elseBody.push_back(JsonToStmt(st));
    }
    return s;
}

std::string EscapeLuaString(std::string_view s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string SanitizeIdent(std::string_view s) {
    // Lua reserved words: an identifier must never collide with one.
    static const std::set<std::string_view> kKeywords = {
        "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto",
        "if", "in", "local", "nil", "not", "or", "repeat", "return", "then", "true",
        "until", "while"
    };
    std::string out;
    out.reserve(s.size());
    bool changed = false;
    for (char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
            out.push_back(c);
        } else {
            out.push_back('_');
            changed = true;
        }
    }
    if (out.empty() || (out[0] >= '0' && out[0] <= '9')) {
        out.insert(out.begin(), '_');
        changed = true;
    }
    if (kKeywords.contains(out)) changed = true;
    // Distinct originals must not collapse onto the same Lua identifier ("trig.a" vs "trig_a").
    if (changed) {
        uint32_t h = 2166136261u;
        for (unsigned char c : s) { h ^= c; h *= 16777619u; }
        out += "_" + std::format("{:08x}", h);
    }
    return out;
}

// Lua number literal: optional sign, digits, optional fraction/exponent (covers integers, floats, and
// hex floats via strtod). Rejects anything with trailing junk so a crafted JSON value can't become code.
bool ParseLuaNumberLiteral(std::string_view in, std::string& normalized) {
    std::string tmp(in);
    if (tmp.empty()) return false;
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(tmp.c_str(), &end);
    if (end != tmp.c_str() + tmp.size()) return false;
    if (errno == ERANGE || !std::isfinite(v)) return false;
    normalized = tmp;
    return true;
}

bool IsAllowedBinaryOperator(std::string_view op) {
    static const std::set<std::string_view> kOps = {
        "+", "-", "*", "/", "//", "%", "^", "..",
        "==", "~=", "<", "<=", ">", ">=", "and", "or"
    };
    return kOps.contains(op);
}

std::string EmitExpr(const ExprNode& e, const TriggerApiRegistry& reg, TranspileResult* res = nullptr) {
    switch (e.kind) {
        case ExprKind::LiteralNumber: {
            if (e.value.empty()) return "nil";
            std::string num;
            if (!ParseLuaNumberLiteral(e.value, num)) {
                if (res) {
                    res->ok = false;
                    res->errors.push_back("Invalid numeric literal: " + e.value);
                }
                return "nil";
            }
            return num;
        }
        case ExprKind::LiteralString: return EscapeLuaString(e.value);
        case ExprKind::LiteralBool: return (e.value == "true" || e.value == "1") ? "true" : "false";
        case ExprKind::VarRef: {
            std::string ident = SanitizeIdent(e.value);
            if (!e.args.empty()) ident += "[" + EmitExpr(e.args[0], reg, res) + "]";
            return ident;
        }
        case ExprKind::RawLua: return e.value.empty() ? "nil" : e.value;
        case ExprKind::BinaryOp: {
            std::string lhs = e.args.size() > 0 ? EmitExpr(e.args[0], reg, res) : "nil";
            std::string rhs = e.args.size() > 1 ? EmitExpr(e.args[1], reg, res) : "nil";
            if (!IsAllowedBinaryOperator(e.value)) {
                if (res) {
                    res->ok = false;
                    res->errors.push_back("Invalid binary operator: " + e.value);
                }
                return "nil";
            }
            return "(" + lhs + " " + e.value + " " + rhs + ")";
        }
        case ExprKind::ApiCall: {
            const auto* spec = reg.findById(e.value);
            if (!spec) {
                if (res) {
                    res->ok = false;
                    res->errors.push_back("Unknown expression API id: " + e.value);
                }
                return "nil"; // never splice an unknown id into generated Lua as code
            }
            std::string sym = spec->luaSymbol;
            if (e.args.size() > spec->params.size()) {
                if (res) {
                    res->ok = false;
                    res->errors.push_back("Too many arguments for expression '" + e.value + "': got " +
                                          std::to_string(e.args.size()) + ", max " +
                                          std::to_string(spec->params.size()));
                }
            }
            std::ostringstream oss;
            oss << sym << "(";
            for (std::size_t i = 0; i < e.args.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << EmitExpr(e.args[i], reg, res);
            }
            oss << ")";
            return oss.str();
        }
    }
    return "nil";
}

} // namespace

std::string TriggerDocument::toJson() const {
    json root;
    root["next_node_id"] = nextNodeId;
    json globs = json::array();
    for (const auto& g : globals) {
        globs.push_back({
            {"name", g.name},
            {"type", g.type},
            {"is_array", g.isArray},
            {"initial_value", ExprToJson(g.initialValue)}
        });
    }
    root["globals"] = std::move(globs);
    json arr = json::array();
    for (const auto& t : triggers) {
        json tj;
        tj["id"] = t.id;
        tj["name"] = t.name;
        tj["category"] = t.category;
        tj["enabled"] = t.enabled;
        json evs = json::array();
        for (const auto& ev : t.events) {
            json ej;
            ej["event_api_id"] = ev.eventApiId;
            json ea = json::array();
            for (const auto& a : ev.args) ea.push_back(ExprToJson(a));
            ej["args"] = std::move(ea);
            evs.push_back(std::move(ej));
        }
        tj["events"] = std::move(evs);
        json conds = json::array();
        for (const auto& c : t.conditions) conds.push_back(ExprToJson(c));
        tj["conditions"] = std::move(conds);
        json acts = json::array();
        for (const auto& a : t.actions) acts.push_back(StmtToJson(a));
        tj["actions"] = std::move(acts);
        arr.push_back(std::move(tj));
    }
    root["triggers"] = std::move(arr);
    return root.dump(2);
}

bool TriggerDocument::fromJson(std::string_view jsonText, std::string* outError) {
    try {
        auto root = json::parse(jsonText);
        nextNodeId = root.value("next_node_id", 1u);
        globals.clear();
        if (root.contains("globals") && root["globals"].is_array()) {
            for (const auto& gj : root["globals"]) {
                GlobalVarDef g;
                g.name = gj.value("name", "g_var");
                g.type = gj.value("type", "number");
                g.isArray = gj.value("is_array", false);
                if (gj.contains("initial_value")) g.initialValue = JsonToExpr(gj["initial_value"]);
                globals.push_back(std::move(g));
            }
        }
        triggers.clear();
        for (const auto& tj : root.at("triggers")) {
            TriggerDef t;
            t.id = tj.at("id").get<std::string>();
            t.name = tj.value("name", t.id);
            t.category = tj.value("category", "General");
            t.enabled = tj.value("enabled", true);
            if (tj.contains("events")) {
                for (const auto& ej : tj["events"]) {
                    TriggerEventNode ev;
                    ev.eventApiId = ej.at("event_api_id").get<std::string>();
                    if (ej.contains("args")) {
                        for (const auto& a : ej["args"]) ev.args.push_back(JsonToExpr(a));
                    }
                    t.events.push_back(std::move(ev));
                }
            }
            if (tj.contains("conditions")) {
                for (const auto& cj : tj["conditions"]) t.conditions.push_back(JsonToExpr(cj));
            }
            if (tj.contains("actions")) {
                for (const auto& aj : tj["actions"]) t.actions.push_back(JsonToStmt(aj));
            }
            triggers.push_back(std::move(t));
        }
        return true;
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }
}

// ---- SourceMap ----
void SourceMap::add(std::string luaFile, int32_t luaLine, std::string triggerId, uint32_t astNodeId) {
    entries_.push_back({std::move(luaFile), luaLine, std::move(triggerId), astNodeId});
}

std::optional<SourceMapEntry> SourceMap::findByLuaLine(std::string_view luaFile, int32_t luaLine) const {
    for (const auto& e : entries_) {
        if (e.luaLine == luaLine && (luaFile.empty() || e.luaFile == luaFile)) {
            return e;
        }
    }
    return std::nullopt;
}

std::optional<SourceMapEntry> SourceMap::findByAstNode(std::string_view triggerId, uint32_t astNodeId) const {
    for (const auto& e : entries_) {
        if (e.triggerId == triggerId && e.astNodeId == astNodeId) {
            return e;
        }
    }
    return std::nullopt;
}

std::string SourceMap::toJson() const {
    json arr = json::array();
    for (const auto& e : entries_) {
        arr.push_back({
            {"lua_file", e.luaFile},
            {"lua_line", e.luaLine},
            {"trigger_id", e.triggerId},
            {"ast_node_id", e.astNodeId}
        });
    }
    return arr.dump(2);
}

bool SourceMap::fromJson(std::string_view jsonText) {
    try {
        auto arr = json::parse(jsonText);
        entries_.clear();
        for (const auto& ej : arr) {
            entries_.push_back({
                ej.value("lua_file", ""),
                ej.value("lua_line", 0),
                ej.value("trigger_id", ""),
                ej.value("ast_node_id", 0u)
            });
        }
        return true;
    } catch (...) {
        return false;
    }
}

// ---- EcaTranspiler ----
TranspileResult EcaTranspiler::Transpile(const TriggerDocument& doc,
                                         const TriggerApiRegistry& registry,
                                         std::string_view virtualLuaFile) {
    TranspileResult res;
    std::ostringstream out;
    int32_t currentLine = 1;

    auto emitLine = [&](const std::string& line, const std::string& trigId = "", uint32_t nodeId = 0) {
        if (!trigId.empty() && nodeId != 0) {
            res.sourceMap.add(std::string(virtualLuaFile), currentLine, trigId, nodeId);
        }
        out << line << "\n";
        // One emit can contain embedded newlines (RawLua / CustomLua); advance by physical lines so
        // every later SourceMap entry keeps pointing at the right line.
        currentLine += 1 + static_cast<int32_t>(std::count(line.begin(), line.end(), '\n'));
    };

    emitLine("-- Auto-generated by CustomGameEngine ECA Transpiler");
    emitLine("local _G_Vars = {}");
    std::unordered_map<std::string, bool> globalSet;
    std::unordered_map<std::string, bool> globalIsArray;
    for (const auto& g : doc.globals) {
        std::string gIdent = SanitizeIdent(g.name);
        globalSet[gIdent] = true;
        globalIsArray[gIdent] = g.isArray;
        if (g.isArray) {
            emitLine("local " + gIdent + " = {}");
        } else {
            emitLine("local " + gIdent + " = " + EmitExpr(g.initialValue, registry, &res));
        }
    }
    emitLine("");
    emitLine("-- Trigger cross-call registry (Engine.RunTrigger / Engine.EnableTrigger)");
    emitLine("__WCE_TRIGGERS = __WCE_TRIGGERS or {}");
    emitLine("__WCE_TRIGGER_ENABLED = __WCE_TRIGGER_ENABLED or {}");
    emitLine("");

    std::set<std::string> hoistedLocals;
    std::function<void(const std::vector<StmtNode>&, const std::string&, int)> emitStmts;
    emitStmts = [&](const std::vector<StmtNode>& stmts, const std::string& trigId, int indent) {
        std::string pad(static_cast<std::size_t>(indent * 2), ' ');
        for (const auto& st : stmts) {
            if (!st.enabled) {
                emitLine(pad + "-- [disabled] statement #" + std::to_string(st.nodeId), trigId, st.nodeId);
                continue;
            }
            switch (st.kind) {
                case StmtKind::ActionCall: {
                    const auto* spec = registry.findById(st.apiOrVar);
                    if (!spec) {
                        res.ok = false;
                        res.errors.push_back("Unknown action API id: " + st.apiOrVar);
                        emitLine(pad + "-- unknown action API: " + st.apiOrVar, trigId, st.nodeId);
                        break;
                    }
                    std::string sym = spec->luaSymbol;
                    if (st.args.size() > spec->params.size()) {
                        res.ok = false;
                        res.errors.push_back("Too many arguments for action '" + st.apiOrVar + "': got " +
                                             std::to_string(st.args.size()) + ", max " +
                                             std::to_string(spec->params.size()));
                    }
                    std::ostringstream call;
                    call << pad << sym << "(";
                    for (std::size_t i = 0; i < st.args.size(); ++i) {
                        if (i > 0) call << ", ";
                        call << EmitExpr(st.args[i], registry, &res);
                    }
                    call << ")";
                    emitLine(call.str(), trigId, st.nodeId);
                    break;
                }
                case StmtKind::SetVar: {
                    std::string ident = SanitizeIdent(st.apiOrVar);
                    const bool isArrayVar = globalIsArray.contains(ident) && globalIsArray[ident];
                    if (isArrayVar && st.args.size() >= 2) {
                        std::string idx = EmitExpr(st.args[0], registry, &res);
                        std::string rhs = EmitExpr(st.args[1], registry, &res);
                        emitLine(pad + ident + "[" + idx + "] = " + rhs, trigId, st.nodeId);
                        break;
                    }
                    std::string rhs = st.args.empty() ? "nil" : EmitExpr(st.args[0], registry, &res);
                    // Locals are declared once at the top of the trigger function (see below), so
                    // assignments inside if/for bodies stay visible after the block ends.
                    emitLine(pad + ident + " = " + rhs, trigId, st.nodeId);
                    break;
                }
                case StmtKind::Wait: {
                    std::string dur = st.args.empty() ? "1.0" : EmitExpr(st.args[0], registry, &res);
                    emitLine(pad + "Engine.Wait(" + dur + ")", trigId, st.nodeId);
                    break;
                }
                case StmtKind::IfElse: {
                    emitLine(pad + "if " + EmitExpr(st.condition, registry, &res) + " then", trigId, st.nodeId);
                    emitStmts(st.thenBody, trigId, indent + 1);
                    if (!st.elseBody.empty()) {
                        emitLine(pad + "else");
                        emitStmts(st.elseBody, trigId, indent + 1);
                    }
                    emitLine(pad + "end");
                    break;
                }
                case StmtKind::ForLoop: {
                    std::string varName = st.apiOrVar.empty() ? "i" : SanitizeIdent(st.apiOrVar);
                    if (hoistedLocals.contains(varName)) {
                        res.ok = false;
                        res.errors.push_back("Loop variable '" + varName +
                                             "' collides with a SetVar local of the same name in this trigger");
                    }
                    std::string startE = st.args.size() > 0 ? EmitExpr(st.args[0], registry, &res) : "1";
                    std::string endE = st.args.size() > 1 ? EmitExpr(st.args[1], registry, &res) : "3";
                    emitLine(pad + "for " + varName + " = " + startE + ", " + endE + " do", trigId, st.nodeId);
                    emitStmts(st.thenBody, trigId, indent + 1);
                    emitLine(pad + "end");
                    break;
                }
                case StmtKind::ForEachUnit: {
                    std::string varName = st.apiOrVar.empty() ? "u" : SanitizeIdent(st.apiOrVar);
                    if (hoistedLocals.contains(varName)) {
                        res.ok = false;
                        res.errors.push_back("Loop variable '" + varName +
                                             "' collides with a SetVar local of the same name in this trigger");
                    }
                    std::string listExpr = st.args.empty() ? "{}" : EmitExpr(st.args[0], registry, &res);
                    emitLine(pad + "for _, " + varName + " in ipairs(" + listExpr + ") do", trigId, st.nodeId);
                    emitStmts(st.thenBody, trigId, indent + 1);
                    emitLine(pad + "end");
                    break;
                }
                case StmtKind::CustomLua: {
                    std::istringstream iss(st.apiOrVar);
                    std::string rawLine;
                    bool first = true;
                    while (std::getline(iss, rawLine)) {
                        emitLine(pad + rawLine, first ? trigId : "", first ? st.nodeId : 0);
                        first = false;
                    }
                    break;
                }
            }
        }
    };

    for (const auto& trig : doc.triggers) {
        std::string fnName = "Trig_" + SanitizeIdent(trig.id);
        // A newline inside the name would break out of the comment and shift every following
        // SourceMap line number.
        std::string safeName = trig.name;
        for (char& c : safeName) if (c == '\n' || c == '\r') c = ' ';
        std::string safeId = trig.id;
        for (char& c : safeId) if (c == '\n' || c == '\r') c = ' ';
        emitLine("-- Trigger: " + safeName + " [" + safeId + "]");
        emitLine("local function " + fnName + "()");
        emitLine("  if __WCE_TRIGGER_ENABLED[" + EscapeLuaString(trig.id) + "] == false then return end");

        // Hoist every non-global SetVar name so assignments inside if/for bodies persist.
        std::set<std::string> localVars;
        std::function<void(const std::vector<StmtNode>&)> collectSetVars =
            [&](const std::vector<StmtNode>& stmts) {
                for (const auto& st : stmts) {
                    if (st.kind == StmtKind::SetVar) {
                        std::string ident = SanitizeIdent(st.apiOrVar);
                        if (!globalSet.contains(ident)) localVars.insert(ident);
                    }
                    collectSetVars(st.thenBody);
                    collectSetVars(st.elseBody);
                }
            };
        collectSetVars(trig.actions);
        hoistedLocals = localVars;
        if (!localVars.empty()) {
            std::string decl = "  local ";
            bool first = true;
            for (const auto& v : localVars) {
                if (!first) decl += ", ";
                decl += v;
                first = false;
            }
            emitLine(decl);
        }

        // Conditions check
        for (const auto& cond : trig.conditions) {
            emitLine("  if not (" + EmitExpr(cond, registry, &res) + ") then return end");
        }

        // Actions
        emitStmts(trig.actions, trig.id, 1);
        emitLine("end");
        emitLine("__WCE_TRIGGERS[" + EscapeLuaString(trig.id) + "] = " + fnName);
        if (trig.enabled) {
            emitLine("if __WCE_TRIGGER_ENABLED[" + EscapeLuaString(trig.id) + "] == nil then __WCE_TRIGGER_ENABLED[" +
                     EscapeLuaString(trig.id) + "] = true end");
        } else {
            emitLine("__WCE_TRIGGER_ENABLED[" + EscapeLuaString(trig.id) + "] = false");
        }

        // Register Events
        for (const auto& ev : trig.events) {
            const auto* spec = registry.findById(ev.eventApiId);
            if (!spec) {
                res.ok = false;
                res.errors.push_back("Unknown event API id: " + ev.eventApiId);
                continue;
            }
            if (spec->luaSymbol == "OnPeriodicTimer") {
                std::string interval = ev.args.empty() ? "1.0" : EmitExpr(ev.args[0], registry, &res);
                emitLine("Engine.RegisterPeriodic(" + interval + ", " + fnName + ")");
            } else if (spec->luaSymbol == "OnUnitEnterRegion" || spec->luaSymbol == "OnUnitLeaveRegion") {
                std::string regionId = ev.args.empty() ? "\"\"" : EmitExpr(ev.args[0], registry, &res);
                emitLine("Engine.RegisterRegionEvent(" + EscapeLuaString(spec->luaSymbol) + ", " + regionId + ", " + fnName + ")");
            } else if (spec->luaSymbol == "OnAbilityCast") {
                std::string abId = ev.args.empty() ? "\"\"" : EmitExpr(ev.args[0], registry, &res);
                emitLine("Engine.RegisterAbilityEvent(" + abId + ", " + fnName + ")");
            } else {
                emitLine("Engine.RegisterEvent(" + EscapeLuaString(spec->luaSymbol) + ", " + fnName + ")");
            }
        }
        emitLine("");
    }

    res.luaSource = out.str();
    return res;
}

std::string EcaTranspiler::RenderExprSummary(const ExprNode& expr, const TriggerApiRegistry& registry) {
    switch (expr.kind) {
        case ExprKind::LiteralNumber: return expr.value;
        case ExprKind::LiteralString: return "\"" + expr.value + "\"";
        case ExprKind::LiteralBool: return expr.value;
        case ExprKind::VarRef: {
            if (expr.args.empty()) return "$" + expr.value;
            return "$" + expr.value + "[" + RenderExprSummary(expr.args[0], registry) + "]";
        }
        case ExprKind::RawLua: return expr.value;
        case ExprKind::BinaryOp: {
            std::string l = expr.args.size() > 0 ? RenderExprSummary(expr.args[0], registry) : "?";
            std::string r = expr.args.size() > 1 ? RenderExprSummary(expr.args[1], registry) : "?";
            return "(" + l + " " + expr.value + " " + r + ")";
        }
        case ExprKind::ApiCall: {
            const auto* spec = registry.findById(expr.value);
            std::vector<std::string> previews;
            for (const auto& a : expr.args) previews.push_back(RenderExprSummary(a, registry));
            return spec ? TriggerApiRegistry::FormatDisplay(*spec, previews) : expr.value;
        }
    }
    return "?";
}

std::string EcaTranspiler::RenderStmtSummary(const StmtNode& stmt, const TriggerApiRegistry& registry) {
    switch (stmt.kind) {
        case StmtKind::ActionCall: {
            const auto* spec = registry.findById(stmt.apiOrVar);
            std::vector<std::string> previews;
            for (const auto& a : stmt.args) previews.push_back(RenderExprSummary(a, registry));
            return spec ? TriggerApiRegistry::FormatDisplay(*spec, previews) : stmt.apiOrVar;
        }
        case StmtKind::SetVar: {
            if (stmt.args.size() >= 2) {
                return "设置变量 " + stmt.apiOrVar + "[" + RenderExprSummary(stmt.args[0], registry) + "] = " +
                       RenderExprSummary(stmt.args[1], registry);
            }
            std::string rhs = stmt.args.empty() ? "nil" : RenderExprSummary(stmt.args[0], registry);
            return "设置变量 " + stmt.apiOrVar + " = " + rhs;
        }
        case StmtKind::Wait: {
            std::string dur = stmt.args.empty() ? "1.0" : RenderExprSummary(stmt.args[0], registry);
            return "等待 " + dur + " 秒 (协程挂起)";
        }
        case StmtKind::IfElse:
            return "如果 (" + RenderExprSummary(stmt.condition, registry) + ") 则";
        case StmtKind::ForLoop: {
            std::string s = stmt.args.size() > 0 ? RenderExprSummary(stmt.args[0], registry) : "1";
            std::string e = stmt.args.size() > 1 ? RenderExprSummary(stmt.args[1], registry) : "3";
            return "循环 " + stmt.apiOrVar + " 从 " + s + " 到 " + e;
        }
        case StmtKind::ForEachUnit: {
            std::string lst = stmt.args.empty() ? "[]" : RenderExprSummary(stmt.args[0], registry);
            return "遍历单位组 " + lst + " 中的每个单位 " + stmt.apiOrVar;
        }
        case StmtKind::CustomLua:
            return "[Lua] " + stmt.apiOrVar;
    }
    return "Statement";
}

std::vector<ExprNode> EcaTranspiler::MakeDefaultArgs(const TriggerApiSpec& spec) {
    std::vector<ExprNode> args;
    args.reserve(spec.params.size());
    for (const auto& p : spec.params) {
        if (p.type == "number") {
            double v = 0.0;
            try { if (!p.defaultExpr.empty()) v = std::stod(p.defaultExpr); } catch (...) {}
            args.push_back(ExprNode::Number(v));
        } else if (p.type == "bool") {
            args.push_back(ExprNode::Bool(p.defaultExpr == "true" || p.defaultExpr == "1"));
        } else if (p.type == "unit") {
            args.push_back(ExprNode::Call("expr.triggering_unit"));
        } else if (p.type == "string") {
            args.push_back(ExprNode::String(p.defaultExpr));
        } else {
            args.push_back(ExprNode::Raw(p.defaultExpr.empty() ? "nil" : p.defaultExpr));
        }
    }
    return args;
}

} // namespace wce
