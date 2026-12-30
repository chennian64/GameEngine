#include "ScriptRuntime/TriggerApiRegistry.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <sstream>

namespace wce {

using json = nlohmann::json;

bool TriggerApiRegistry::loadFromJson(std::string_view jsonText, std::string* outError) {
    try {
        auto root = json::parse(jsonText);
        // Stage into temporaries: a malformed API table must not leave a half-populated registry behind.
        std::vector<TriggerApiSpec> specs;
        std::unordered_map<std::string, std::size_t> byId;
        for (const auto& aj : root.at("apis")) {
            TriggerApiSpec spec;
            spec.id = aj.at("id").get<std::string>();
            spec.kind = aj.at("kind").get<std::string>();
            spec.category = aj.value("category", "General");
            spec.returnType = aj.value("return_type", "void");
            spec.displayTemplate = aj.value("display_template", spec.id);
            spec.luaSymbol = aj.value("lua_symbol", "");
            if (aj.contains("params") && aj["params"].is_array()) {
                for (const auto& pj : aj["params"]) {
                    TriggerParamSpec p;
                    p.name = pj.at("name").get<std::string>();
                    p.type = pj.value("type", "number");
                    p.defaultExpr = pj.value("default", "0");
                    if (pj.contains("enum") && pj["enum"].is_array()) {
                        for (const auto& e : pj["enum"]) {
                            if (e.is_string()) p.enumOptions.push_back(e.get<std::string>());
                        }
                    }
                    p.pointXY = pj.value("point_xy", false);
                    spec.params.push_back(std::move(p));
                }
            }
            if (byId.contains(spec.id)) {
                if (outError) *outError = "Duplicate trigger API id: " + spec.id;
                return false;
            }
            byId[spec.id] = specs.size();
            specs.push_back(std::move(spec));
        }
        specs_ = std::move(specs);
        byId_ = std::move(byId);
        return true;
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }
}

bool TriggerApiRegistry::loadFromFile(const std::filesystem::path& path, std::string* outError) {
    std::ifstream ifs(path);
    if (!ifs) {
        if (outError) *outError = "Cannot open trigger API file: " + path.string();
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return loadFromJson(oss.str(), outError);
}

const TriggerApiSpec* TriggerApiRegistry::findById(const std::string& id) const {
    auto it = byId_.find(id);
    return it != byId_.end() ? &specs_[it->second] : nullptr;
}

std::vector<const TriggerApiSpec*> TriggerApiRegistry::listByKind(std::string_view kind) const {
    std::vector<const TriggerApiSpec*> out;
    for (const auto& s : specs_) {
        if (s.kind == kind) out.push_back(&s);
    }
    return out;
}

std::vector<const TriggerApiSpec*> TriggerApiRegistry::listExprByReturnType(std::string_view returnType) const {
    std::vector<const TriggerApiSpec*> out;
    for (const auto& s : specs_) {
        if (s.kind == "expr" && (returnType.empty() || s.returnType == returnType)) {
            out.push_back(&s);
        }
    }
    return out;
}

std::string TriggerApiRegistry::exportLuaTypeStubs() const {
    std::ostringstream oss;
    oss << "---@meta\n";
    oss << "---@alias UnitHandle integer\n";
    oss << "---@class Engine\n";
    oss << "Engine = {}\n\n";
    oss << "---@param seconds number\nfunction Engine.Wait(seconds) end\n\n";
    oss << "--- 注册 AI 接管回调（scope = 自定义ai_script标签 | 原型ID | \"monster\" | \"boss\" | \"hero\" | \"companion\" | \"*\"）\n";
    oss << "---@overload fun(fn: fun(unit: UnitHandle, kind: string): boolean?)\n";
    oss << "---@param scope string\n";
    oss << "---@param fn fun(unit: UnitHandle, kind: string): boolean?\n";
    oss << "function Engine.RegisterAI(scope, fn) end\n\n";
    oss << "--- 设置单位 AI 巡逻路线（坐标表 {x1,y1,x2,y2,...} 或 {{x,y},...}，nil 清除）\n";
    oss << "---@param unit UnitHandle\n";
    oss << "---@param waypoints number[]|number[][]|nil\n";
    oss << "---@return boolean\n";
    oss << "function Engine.SetAIPatrol(unit, waypoints) end\n\n";
    for (const auto& s : specs_) {
        if (s.kind == "event") continue;
        oss << "--- " << s.displayTemplate << "\n";
        for (const auto& p : s.params) {
            std::string luaType = (p.type == "unit") ? "UnitHandle"
                                : (p.type == "unit_list") ? "UnitHandle[]"
                                : p.type;
            oss << "---@param " << p.name << " " << luaType << "\n";
        }
        if (s.kind == "expr") {
            std::string retType = (s.returnType == "unit") ? "UnitHandle"
                                : (s.returnType == "unit_list") ? "UnitHandle[]"
                                : s.returnType;
            oss << "---@return " << retType << "\n";
        }
        oss << "function " << s.luaSymbol << "(";
        for (std::size_t i = 0; i < s.params.size(); ++i) {
            if (i > 0) oss << ", ";
            oss << s.params[i].name;
        }
        oss << ") end\n\n";
    }
    return oss.str();
}

std::string TriggerApiRegistry::FormatDisplay(const TriggerApiSpec& spec, const std::vector<std::string>& argPreviews) {
    std::string result = spec.displayTemplate;
    for (std::size_t i = 0; i < argPreviews.size(); ++i) {
        std::string token = "{" + std::to_string(i) + "}";
        std::size_t pos = 0;
        while ((pos = result.find(token, pos)) != std::string::npos) {
            result.replace(pos, token.size(), argPreviews[i]);
            pos += argPreviews[i].size();
        }
    }
    return result;
}

} // namespace wce
