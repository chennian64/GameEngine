#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace wce {

struct TriggerParamSpec {
    std::string name;
    std::string type;       // "unit", "number", "string", "bool", "unit_list"
    std::string defaultExpr;
    std::vector<std::string> enumOptions; // optional allowed string choices (non-empty => dropdown in ECA editor)
    bool pointXY = false;   // hint for ECA editor: numeric coordinate can be picked from 3D viewport
};

struct TriggerApiSpec {
    std::string id;
    std::string kind;            // "event", "action", "expr"
    std::string category;
    std::string returnType;      // for "expr"
    std::string displayTemplate; // e.g. "令 {0} 对 {1} 造成 {2} 点伤害"
    std::string luaSymbol;       // e.g. "Engine.DealDamage"
    std::vector<TriggerParamSpec> params;
};

class TriggerApiRegistry {
public:
    bool loadFromJson(std::string_view jsonText, std::string* outError = nullptr);
    bool loadFromFile(const std::filesystem::path& path, std::string* outError = nullptr);

    const TriggerApiSpec* findById(const std::string& id) const;
    std::vector<const TriggerApiSpec*> listByKind(std::string_view kind) const;
    std::vector<const TriggerApiSpec*> listExprByReturnType(std::string_view returnType) const;

    // Generates LuaLS / Luau type stub annotations for embedded script editors
    std::string exportLuaTypeStubs() const;

    // Formats display template with given argument preview strings
    static std::string FormatDisplay(const TriggerApiSpec& spec, const std::vector<std::string>& argPreviews);

private:
    std::vector<TriggerApiSpec> specs_;
    std::unordered_map<std::string, std::size_t> byId_;
};

} // namespace wce
