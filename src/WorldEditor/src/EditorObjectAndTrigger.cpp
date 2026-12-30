#include "WorldEditor/EditorState.hpp"
#include "ScriptRuntime/AiScriptTemplates.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <type_traits>
#include <unordered_map>
#include <variant>

namespace wce::editor {

namespace {

std::string FormatHexColor(const float rgb[3]) {
    int r = std::clamp(static_cast<int>(std::round(rgb[0] * 255.0f)), 0, 255);
    int g = std::clamp(static_cast<int>(std::round(rgb[1] * 255.0f)), 0, 255);
    int b = std::clamp(static_cast<int>(std::round(rgb[2] * 255.0f)), 0, 255);
    return std::format("#{:02x}{:02x}{:02x}", r, g, b);
}

std::string FieldValueToRawString(const FieldValue& value) {
    return std::visit([](const auto& v) -> std::string {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, int64_t>) return std::to_string(v);
        else if constexpr (std::is_same_v<T, double>) return std::format("{:.6g}", v);
        else if constexpr (std::is_same_v<T, bool>) return v ? "true" : "false";
        else if constexpr (std::is_same_v<T, std::string>) return v;
        else {
            std::string out = "[";
            for (std::size_t i = 0; i < v.size(); ++i) {
                if (i) out += ", ";
                out += std::format("{:.6g}", v[i]);
            }
            out += "]";
            return out;
        }
    }, value);
}

std::string MakeUniqueObjectCopyId(ObjectDatabase& db, const std::string& sourceId) {
    for (int n = 1; n < 10000; ++n) {
        std::string candidate = sourceId + "_clone_" + std::to_string(n);
        if (!db.find(candidate)) return candidate;
    }
    return sourceId + "_clone";
}

// Enum-like string fields get a dropdown in the object editor instead of a free-text box.
const std::vector<std::string>* StringEnumOptions(const std::string& key) {
    static const std::vector<std::string> kTargetTypes = {"unit_enemy", "unit_ally", "point_ground", "self", "cone"};
    static const std::vector<std::string> kSpellEffects = {
        "aoe_damage", "self_aoe", "projectile", "shadow_bolt", "blink", "polymorph", "entangle",
        "meteor_summon", "summon", "infernal", "shield", "dispel", "cloak_dispel", "taunt", "interrupt",
        "chain", "chain_bounce", "dash_knockback", "execute", "execute_strike",
        "zone_dot", "zone_hot", "self_heal", "self_buff", "hearthstone", "aura"
    };
    static const std::vector<std::string> kDamageSchools = {"physical", "fire", "frost", "arcane", "shadow", "nature"};
    static const std::vector<std::string> kRarities = {"common", "uncommon", "rare", "epic", "legendary", "mythic"};
    static const std::vector<std::string> kArmorClasses = {"none", "cloth", "leather", "mail", "plate"};
    static const std::vector<std::string> kHandedness = {"none", "one_hand", "two_hand", "off_hand_shield"};
    static const std::vector<std::string> kWeaponTypes = {
        "", "sword_1h", "sword_2h", "axe_1h", "axe_2h", "mace_1h", "mace_2h",
        "dagger", "staff", "polearm", "fist", "bow", "crossbow", "gun", "wand"
    };
    static const std::vector<std::string> kItemKinds = {"equipment", "consumable", "material"};
    static const std::vector<std::string> kDispelTypes = {"none", "magic", "curse", "disease", "poison"};
    static const std::vector<std::string> kDispelMasks = {
        "all", "magic", "curse", "disease", "poison", "magic,curse", "disease,poison", "magic,disease,poison"
    };
    static const std::vector<std::string> kStackRules = {"refresh", "stack", "independent"};
    static const std::vector<std::string> kEquipSlots = {
        "none", "main_hand", "off_hand", "head", "neck", "shoulder", "chest",
        "legs", "feet", "hands", "accessory", "ring", "ring1", "ring2"
    };
    static const std::vector<std::string> kUnitRanks = {"normal", "elite", "rare", "rare_elite", "boss"};
    static const std::vector<std::string> kMovementTypes = {"ground", "amphibious", "air"};
    static const std::vector<std::string> kAiProfiles = {
        "player_controlled", "static_turret", "lane_attacker", "guard_leash", "boss_caster", "skirmisher_flee"
    };
    static const std::vector<std::string> kPrimaryAttrs = {"str", "agi", "int"};
    static const std::vector<std::string> kArmorTypes = {"unarmored", "light", "medium", "heavy", "fortified"};
    static const std::vector<std::string> kDamageTypes = {"normal", "pierce", "siege", "magic", "chaos"};
    static const std::vector<std::string> kHeroClasses = {
        "", "mage", "priest", "warrior", "rogue", "warlock", "paladin", "druid", "shaman", "hunter"
    };
    static const std::vector<std::string> kResourceTypes = {"mana", "rage", "energy", "focus"};
    static const std::vector<std::string> kGlyphTypes = {"major", "minor"};
    static const std::vector<std::string> kRuneTypes = {"offense", "defense", "utility", "prismatic"};
    static const std::vector<std::string> kRepStandings = {
        "", "hated", "hostile", "unfriendly", "neutral", "friendly", "honored", "revered", "exalted"
    };
    static const std::vector<std::string> kVfxKinds = {
        "", "frost_nova", "frostbolt", "blizzard", "fireball", "flamestrike", "pyroblast", "meteor",
        "arcane_explosion", "arcane_missiles", "blink", "polymorph", "ice_block", "ice_barrier",
        "holy_light", "holy_nova", "holy_shield", "consecration", "divine_shield", "hammer_of_justice",
        "lay_on_hands", "power_word_shield", "shadow_word_pain", "mind_blast", "psychic_scream",
        "shadow_bolt", "corruption", "curse_of_agony", "fear", "rain_of_fire", "hellfire", "infernal",
        "drain_life", "soul_fire", "death_coil", "whirlwind", "charge", "execute", "mortal_strike",
        "thunder_clap", "battle_shout", "shield_wall", "war_stomp", "eviscerate", "sinister_strike",
        "backstab", "fan_of_knives", "vanish", "cloak_of_shadows", "blade_flurry", "kidney_shot",
        "moonfire", "wrath", "starfall", "rejuvenation", "tranquility", "entangling_roots", "hurricane",
        "lightning_bolt", "chain_lightning", "earth_shock", "flame_shock", "frost_shock", "healing_wave",
        "bloodlust", "totem_nova", "hunter_aimed_shot", "hunter_multi_shot", "hunter_arcane_shot",
        "hunter_explosive_trap", "hunter_freezing_trap", "hunter_bestial_wrath", "hunter_volley",
        "boss_cleave", "boss_breath", "boss_nova", "cthun_eye_beam", "cthun_gaze", "kael_phoenix",
        "onyxia_breath", "vashj_nova", "heal_burst", "blood_hit", "impact_spark", "war_drums", "enchant"
    };
    if (key == "target_type") return &kTargetTypes;
    if (key == "spell_effect") return &kSpellEffects;
    if (key == "damage_school" || key == "dot_school") return &kDamageSchools;
    if (key == "rarity") return &kRarities;
    if (key == "armor_class") return &kArmorClasses;
    if (key == "weapon_handedness") return &kHandedness;
    if (key == "weapon_type" || key == "bonus_weapon_skill_type") return &kWeaponTypes;
    if (key == "item_kind") return &kItemKinds;
    if (key == "dispel_type") return &kDispelTypes;
    if (key == "dispel_mask") return &kDispelMasks;
    if (key == "stack_rule") return &kStackRules;
    if (key == "equip_slot") return &kEquipSlots;
    if (key == "unit_rank") return &kUnitRanks;
    if (key == "movement_type") return &kMovementTypes;
    if (key == "ai_profile") return &kAiProfiles;
    if (key == "primary_attr") return &kPrimaryAttrs;
    if (key == "armor_type" || key == "armor_type_grant") return &kArmorTypes;
    if (key == "damage_type") return &kDamageTypes;
    if (key == "hero_class" || key == "class_restriction") return &kHeroClasses;
    if (key == "resource_type") return &kResourceTypes;
    if (key == "glyph_type") return &kGlyphTypes;
    if (key == "rune_type") return &kRuneTypes;
    if (key == "req_standing_min" || key == "shop_req_standing_min") return &kRepStandings;
    if (key == "vfx_kind") return &kVfxKinds;
    return nullptr;
}

// ObjectDatabase::renameObject only rewrites references stored inside the object DB.
// Map-level authoring data keeps its own raw proto-id strings, so rename must cascade here too.
void RenameMapObjectReferences(EditorState& st, const std::string& oldId, const std::string& newId) {
    auto fix = [&](std::string& value) {
        if (oldId.empty() || oldId == newId) return;
        auto isIdent = [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '_' || c == '.';
        };
        std::string out;
        out.reserve(value.size() + 8);
        std::size_t pos = 0;
        bool changed = false;
        while (pos < value.size()) {
            const std::size_t hit = value.find(oldId, pos);
            if (hit == std::string::npos) {
                out.append(value, pos, std::string::npos);
                break;
            }
            const bool leftBounded = (hit == 0) || !isIdent(value[hit - 1]);
            const std::size_t after = hit + oldId.size();
            const bool rightBounded = (after >= value.size()) || !isIdent(value[after]);
            if (!leftBounded || !rightBounded) {
                out.append(value, pos, hit + 1 - pos);
                pos = hit + 1;
                continue;
            }
            out.append(value, pos, hit - pos);
            out += newId;
            pos = after;
            changed = true;
        }
        if (changed) value = std::move(out);
    };
    for (auto& u : st.project.terrain.unitPlacements()) fix(u.protoId);
    for (auto& w : st.project.waves) fix(w.protoId);
    for (auto& c : st.project.creepCamps) fix(c.protoId);
    for (auto& it : st.project.interactables) {
        fix(it.destructibleProtoId);
        fix(it.lootTableId);
    }
    for (auto& ai : st.project.aiPlayers) {
        for (auto& id : ai.trainOrder) fix(id);
        for (auto& id : ai.buildOrder) fix(id);
        for (auto& rule : ai.rules) fix(rule.param);
    }

    // Trigger string literals are raw API parameters; rewrite only exact ids / id:level tokens
    // so display text and unrelated strings are left untouched.
    std::function<void(ExprNode&)> fixExpr = [&](ExprNode& expr) {
        if (expr.kind == ExprKind::LiteralString) fix(expr.value);
        for (auto& arg : expr.args) fixExpr(arg);
    };
    std::function<void(StmtNode&)> fixStmt = [&](StmtNode& stmt) {
        for (auto& arg : stmt.args) fixExpr(arg);
        fixExpr(stmt.condition);
        for (auto& child : stmt.thenBody) fixStmt(child);
        for (auto& child : stmt.elseBody) fixStmt(child);
    };
    for (auto& g : st.project.triggers.globals) fixExpr(g.initialValue);
    for (auto& trigger : st.project.triggers.triggers) {
        for (auto& ev : trigger.events) for (auto& arg : ev.args) fixExpr(arg);
        for (auto& cond : trigger.conditions) fixExpr(cond);
        for (auto& action : trigger.actions) fixStmt(action);
    }
}

std::string FirstMapObjectReference(EditorState& st, const std::string& id) {
    for (const auto& u : st.project.terrain.unitPlacements()) if (u.protoId == id) return "场景单位摆放";
    for (const auto& w : st.project.waves) if (w.protoId == id) return "刷怪波次";
    for (const auto& c : st.project.creepCamps) if (c.protoId == id) return "野怪营地";
    for (const auto& it : st.project.interactables) {
        if (it.destructibleProtoId == id) return "可破坏物/交互物实例";
        if (it.lootTableId == id) return "可破坏物掉落表";
    }
    for (const auto& ai : st.project.aiPlayers) {
        for (const auto& u : ai.trainOrder) if (u == id) return "电脑 AI 训练顺序";
        for (const auto& u : ai.buildOrder) if (u == id) return "电脑 AI 建造顺序";
        for (const auto& r : ai.rules) if (r.param == id) return "电脑 AI 可视化规则";
    }
    bool triggerHit = false;
    std::function<void(const ExprNode&)> scanExpr = [&](const ExprNode& expr) {
        if (expr.kind == ExprKind::LiteralString && expr.value == id) triggerHit = true;
        for (const auto& arg : expr.args) scanExpr(arg);
    };
    std::function<void(const StmtNode&)> scanStmt = [&](const StmtNode& stmt) {
        for (const auto& arg : stmt.args) scanExpr(arg);
        scanExpr(stmt.condition);
        for (const auto& child : stmt.thenBody) scanStmt(child);
        for (const auto& child : stmt.elseBody) scanStmt(child);
    };
    for (const auto& g : st.project.triggers.globals) scanExpr(g.initialValue);
    for (const auto& trigger : st.project.triggers.triggers) {
        for (const auto& ev : trigger.events) for (const auto& arg : ev.args) scanExpr(arg);
        for (const auto& cond : trigger.conditions) scanExpr(cond);
        for (const auto& action : trigger.actions) scanStmt(action);
    }
    if (triggerHit) return "触发器参数";
    return {};
}

// WE-style "who uses this object" summary, browsable without trying to delete it.
std::vector<std::pair<std::string, int>> CollectMapObjectReferences(EditorState& st, const std::string& id) {
    std::vector<std::pair<std::string, int>> out;
    auto add = [&](std::string label, int n = 1) {
        if (n <= 0) return;
        for (auto& [k, v] : out) {
            if (k == label) { v += n; return; }
        }
        out.emplace_back(std::move(label), n);
    };
    int units = 0, waves = 0, camps = 0, interProtos = 0, interLoot = 0;
    for (const auto& u : st.project.terrain.unitPlacements()) if (u.protoId == id) ++units;
    for (const auto& w : st.project.waves) if (w.protoId == id) ++waves;
    for (const auto& c : st.project.creepCamps) if (c.protoId == id) ++camps;
    for (const auto& it : st.project.interactables) {
        if (it.destructibleProtoId == id) ++interProtos;
        if (it.lootTableId == id) ++interLoot;
    }
    add("场景单位摆放", units);
    add("刷怪波次", waves);
    add("野怪营地", camps);
    add("可破坏物/交互物实例", interProtos);
    add("可破坏物掉落表", interLoot);
    int aiTrain = 0, aiBuild = 0, aiRules = 0;
    for (const auto& ai : st.project.aiPlayers) {
        for (const auto& u : ai.trainOrder) if (u == id) ++aiTrain;
        for (const auto& u : ai.buildOrder) if (u == id) ++aiBuild;
        for (const auto& r : ai.rules) if (r.param == id) ++aiRules;
    }
    add("电脑 AI 训练顺序", aiTrain);
    add("电脑 AI 建造顺序", aiBuild);
    add("电脑 AI 可视化规则", aiRules);

    int triggerHits = 0;
    std::function<void(const ExprNode&)> scanExpr = [&](const ExprNode& expr) {
        if (expr.kind == ExprKind::LiteralString && expr.value == id) ++triggerHits;
        for (const auto& arg : expr.args) scanExpr(arg);
    };
    std::function<void(const StmtNode&)> scanStmt = [&](const StmtNode& stmt) {
        for (const auto& arg : stmt.args) scanExpr(arg);
        scanExpr(stmt.condition);
        for (const auto& child : stmt.thenBody) scanStmt(child);
        for (const auto& child : stmt.elseBody) scanStmt(child);
    };
    for (const auto& g : st.project.triggers.globals) scanExpr(g.initialValue);
    for (const auto& trigger : st.project.triggers.triggers) {
        for (const auto& ev : trigger.events) for (const auto& arg : ev.args) scanExpr(arg);
        for (const auto& cond : trigger.conditions) scanExpr(cond);
        for (const auto& action : trigger.actions) scanStmt(action);
    }
    add("触发器参数", triggerHits);

    const auto objRefs = st.project.objectDb.findReferencesTo(id);
    add("其他物编对象字段", static_cast<int>(objRefs.size()));
    return out;
}

std::vector<std::string> CollectRefCandidates(const EditorState& st, const std::string& refType) {
    std::vector<std::string> out;
    if (refType == "unit" || refType == "ability" || refType == "buff" ||
        refType == "item" || refType == "set" || refType == "enchant" ||
        refType == "talent" || refType == "loot_table" || refType == "upgrade" ||
        refType == "doodad" || refType == "destructible" || refType == "projectile" ||
        refType == "sound" || refType == "mount" || refType == "faction" ||
        refType == "glyph" || refType == "rune") {
        for (const auto* r : st.project.objectDb.listByKind(refType)) out.push_back(r->id);
    } else if (refType == "region") {
        for (const auto& r : st.project.terrain.regions()) if (!r.id.empty()) out.push_back(r.id);
    } else if (refType == "camera") {
        for (const auto& cp : st.project.terrain.cameraPresets()) if (!cp.id.empty()) out.push_back(cp.id);
    } else if (refType == "model") {
        for (const auto& [k, _] : st.renderer.hdArtPack().models()) out.push_back(k);
        for (const auto& [k, _] : st.assets.meshes()) out.push_back(k);
        if (out.empty()) {
            out = {"footman", "archer", "tower", "frost_tower", "hero", "ghoul", "ogre",
                   "mage", "priest", "warrior", "rogue", "warlock", "paladin", "druid", "shaman", "hunter",
                   "pine_tree", "oak_tree", "rock", "pillar"};
        }
        out.push_back("gate");
        out.push_back("chest");
        out.push_back("barrel");
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    } else if (refType == "string_key") {
        const auto& raw = st.project.objectDb.stringTable().raw();
        if (auto it = raw.find(st.project.objectDb.stringTable().activeLocale()); it != raw.end()) {
            for (const auto& [k, _] : it->second) out.push_back(k);
        }
        std::sort(out.begin(), out.end());
    }
    return out;
}

bool InputTextStdString(const char* label, std::string& value, ImGuiInputTextFlags flags = 0);

void CommitTriggerEdit(EditorState& st, const std::string& label, const std::string& beforeJson) {
    std::string afterJson = st.project.triggers.toJson();
    st.recompileEcaPreview();
    st.projectDirty = true;
    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
        label,
        [&st, afterJson]() { st.editingExprSlot = nullptr; st.project.triggers.fromJson(afterJson); st.recompileEcaPreview(); st.projectDirty = true; },
        [&st, beforeJson]() { st.editingExprSlot = nullptr; st.project.triggers.fromJson(beforeJson); st.recompileEcaPreview(); st.projectDirty = true; }
    ));
}

struct SlotPickerMeta {
    std::string apiId;
    int paramIndex = -1;
    const void* slotAddr = nullptr;
};
SlotPickerMeta g_slotMeta;
std::string g_slotLitStr;

void FillSlotBuffers(EditorState& st, const std::string& text) {
    g_slotLitStr = text;
    std::strncpy(st.slotLitBuf, text.c_str(), sizeof(st.slotLitBuf) - 1);
    st.slotLitBuf[sizeof(st.slotLitBuf) - 1] = '\0';
}

void SyncSlotLitBufOnly(EditorState& st, const std::string& text) {
    std::strncpy(st.slotLitBuf, text.c_str(), sizeof(st.slotLitBuf) - 1);
    st.slotLitBuf[sizeof(st.slotLitBuf) - 1] = '\0';
}

// Compare integer address values only: NEVER dereferences the (possibly stale) saved pointer.
ExprNode* FindExprNodeByAddressInExpr(ExprNode& cur, std::uintptr_t targetAddr) {
    if (reinterpret_cast<std::uintptr_t>(&cur) == targetAddr) return &cur;
    for (auto& a : cur.args) {
        if (ExprNode* hit = FindExprNodeByAddressInExpr(a, targetAddr)) return hit;
    }
    return nullptr;
}

ExprNode* FindExprNodeByAddressInStmt(StmtNode& s, std::uintptr_t targetAddr) {
    for (auto& a : s.args) if (ExprNode* hit = FindExprNodeByAddressInExpr(a, targetAddr)) return hit;
    if (ExprNode* hit = FindExprNodeByAddressInExpr(s.condition, targetAddr)) return hit;
    for (auto& c : s.thenBody) if (ExprNode* hit = FindExprNodeByAddressInStmt(c, targetAddr)) return hit;
    for (auto& c : s.elseBody) if (ExprNode* hit = FindExprNodeByAddressInStmt(c, targetAddr)) return hit;
    return nullptr;
}

ExprNode* FindExprNodeByAddressInDoc(TriggerDocument& doc, std::uintptr_t targetAddr) {
    for (auto& g : doc.globals) if (ExprNode* hit = FindExprNodeByAddressInExpr(g.initialValue, targetAddr)) return hit;
    for (auto& t : doc.triggers) {
        for (auto& ev : t.events) for (auto& a : ev.args) if (ExprNode* hit = FindExprNodeByAddressInExpr(a, targetAddr)) return hit;
        for (auto& c : t.conditions) if (ExprNode* hit = FindExprNodeByAddressInExpr(c, targetAddr)) return hit;
        for (auto& s : t.actions) if (ExprNode* hit = FindExprNodeByAddressInStmt(s, targetAddr)) return hit;
    }
    return nullptr;
}

bool FindDirectStmtArgsByAddress(StmtNode& s, std::uintptr_t targetAddr, std::vector<ExprNode>*& outArgs, int& outIdx) {
    for (std::size_t i = 0; i < s.args.size(); ++i) {
        if (reinterpret_cast<std::uintptr_t>(&s.args[i]) == targetAddr) {
            outArgs = &s.args;
            outIdx = static_cast<int>(i);
            return true;
        }
    }
    for (auto& c : s.thenBody) if (FindDirectStmtArgsByAddress(c, targetAddr, outArgs, outIdx)) return true;
    for (auto& c : s.elseBody) if (FindDirectStmtArgsByAddress(c, targetAddr, outArgs, outIdx)) return true;
    return false;
}

bool FindStmtContainerByAddressInDoc(TriggerDocument& doc, std::uintptr_t targetAddr, std::vector<ExprNode>*& outArgs, int& outIdx) {
    for (auto& t : doc.triggers) {
        for (auto& s : t.actions) if (FindDirectStmtArgsByAddress(s, targetAddr, outArgs, outIdx)) return true;
    }
    return false;
}

bool IsYCoordParamName(const std::string& name) {
    return name == "y" || name.ends_with("_y") || name.find("pos_y") != std::string::npos ||
           name.find("target_y") != std::string::npos || name.find("point_y") != std::string::npos;
}

struct EcaStmtDragPayload {
    const void* vecAddr;
    int srcIdx;
};

void DrawNestedConditionNode(EditorState& st, ExprNode& node, int depth, bool& mutated) {
    ImGui::PushID(&node);
    if (depth > 0) ImGui::Indent(14.0f);

    bool isLogic = (node.kind == ExprKind::BinaryOp && (node.value == "and" || node.value == "or"));
    if (isLogic && node.args.size() >= 2) {
        ImGui::TextColored({1.0f, 0.85f, 0.35f, 1.0f}, "逻辑组合 (%s):", node.value == "and" ? "且 AND" : "或 OR");
        ImGui::SameLine();
        if (ImGui::SmallButton(node.value == "and" ? "切为 OR" : "切为 AND")) {
            node.value = (node.value == "and") ? "or" : "and";
            mutated = true;
        }
        DrawNestedConditionNode(st, node.args[0], depth + 1, mutated);
        DrawNestedConditionNode(st, node.args[1], depth + 1, mutated);
    } else {
        std::string summ = EcaTranspiler::RenderExprSummary(node, st.project.apiRegistry);
        ImGui::BulletText("%s", summ.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("改表达式")) {
            st.editingExprSlot = &node;
            st.editingSlotExpectedType = "bool";
            std::strncpy(st.slotLitBuf, node.value.c_str(), sizeof(st.slotLitBuf) - 1);
            g_slotMeta = {};
            st.openSlotModal = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("+ 包装为 AND")) {
            ExprNode old = node;
            node = ExprNode::Binary("and", std::move(old), ExprNode::Call("expr.is_night"));
            mutated = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("+ 包装为 OR")) {
            ExprNode old = node;
            node = ExprNode::Binary("or", std::move(old), ExprNode::Bool(true));
            mutated = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("设为数值比较")) {
            node = ExprNode::Binary("==", ExprNode::Call("expr.unit_owner", {ExprNode::Call("expr.triggering_unit")}), ExprNode::Number(1));
            mutated = true;
        }
        if (node.kind == ExprKind::BinaryOp && node.args.size() >= 2 && node.value != "and" && node.value != "or") {
            static const char* kOps[] = {"==", "~=", "<", "<=", ">", ">="};
            int opIdx = 0;
            for (int i = 0; i < 6; ++i) if (node.value == kOps[i]) opIdx = i;
            ImGui::Indent(16.0f);
            ImGui::SetNextItemWidth(65);
            if (ImGui::Combo("运算符", &opIdx, kOps, 6)) { node.value = kOps[opIdx]; mutated = true; }
            ImGui::SameLine();
            if (ImGui::SmallButton(std::format("左值:{}", EcaTranspiler::RenderExprSummary(node.args[0], st.project.apiRegistry)).c_str())) {
                st.editingExprSlot = &node.args[0];
                st.editingSlotExpectedType = "number";
                std::strncpy(st.slotLitBuf, node.args[0].value.c_str(), sizeof(st.slotLitBuf) - 1);
                g_slotMeta = {};
                st.openSlotModal = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(std::format("右值:{}", EcaTranspiler::RenderExprSummary(node.args[1], st.project.apiRegistry)).c_str())) {
                st.editingExprSlot = &node.args[1];
                st.editingSlotExpectedType = "number";
                std::strncpy(st.slotLitBuf, node.args[1].value.c_str(), sizeof(st.slotLitBuf) - 1);
                g_slotMeta = {};
                st.openSlotModal = true;
            }
            ImGui::Unindent(16.0f);
        }
    }

    if (depth > 0) ImGui::Unindent(14.0f);
    ImGui::PopID();
}

void DrawEcaStmtList(EditorState& st, const std::string& trigId, std::vector<StmtNode>& stmts, int depth) {
    const auto* pauseInfo = (st.pieSim && st.pieSim->scriptVM().isPaused())
                            ? (st.pieSim->scriptVM().pauseInfo() ? &(*st.pieSim->scriptVM().pauseInfo()) : nullptr)
                            : nullptr;

    int moveUpIdx = -1, moveDownIdx = -1, deleteIdx = -1;
    int dragSrcIdx = -1, dragDestIdx = -1;

    for (std::size_t i = 0; i < stmts.size(); ++i) {
        auto& s = stmts[i];
        ImGui::PushID(static_cast<int>(s.nodeId));
        if (depth > 0) ImGui::Indent(16.0f);

        if (ImGui::SmallButton("≡")) {}
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            EcaStmtDragPayload payload{&stmts, static_cast<int>(i)};
            ImGui::SetDragDropPayload("WCE_ECA_STMT", &payload, sizeof(payload));
            ImGui::Text("移动语句到其它位置");
            ImGui::EndDragDropSource();
        }
        HelpTooltip("拖拽手柄：按住拖到另一条语句上松开以调整顺序");
        ImGui::SameLine();

        bool hasBp = st.astBreakpoints.contains({trigId, s.nodeId});
        bool isHit = pauseInfo && pauseInfo->triggerId == trigId && pauseInfo->astNodeId == s.nodeId;

        ImGui::PushStyleColor(ImGuiCol_Button, hasBp ? ImVec4(0.85f, 0.15f, 0.15f, 1.0f) : ImVec4(0.22f, 0.24f, 0.28f, 1.0f));
        if (ImGui::SmallButton(hasBp ? "●" : "○")) {
            auto key = std::make_pair(trigId, s.nodeId);
            if (hasBp) st.astBreakpoints.erase(key);
            else st.astBreakpoints.insert(key);
            st.syncBreakpointsToPie();
            st.saveDebugState();
        }
        ImGui::PopStyleColor();
        HelpTooltip("切换该 ECA 积木节点的非阻塞断点");
        ImGui::SameLine();

        if (ImGui::SmallButton("↑") && i > 0) moveUpIdx = static_cast<int>(i);
        ImGui::SameLine();
        if (ImGui::SmallButton("↓") && i + 1 < stmts.size()) moveDownIdx = static_cast<int>(i);
        ImGui::SameLine();
        if (ImGui::SmallButton("×")) deleteIdx = static_cast<int>(i);
        ImGui::SameLine();
        if (ImGui::SmallButton(s.enabled ? "✓" : "✗")) {
            std::string before = st.project.triggers.toJson();
            s.enabled = !s.enabled;
            CommitTriggerEdit(st, s.enabled ? "启用 ECA 语句" : "禁用 ECA 语句", before);
        }
        HelpTooltip("启用/禁用该语句（禁用后转译器会跳过它）");
        ImGui::SameLine();
        if (ImGui::SmallButton("⧉")) {
            st.stmtClipboard = s;
            st.statusBanner = "已复制 ECA 语句";
        }
        HelpTooltip("复制该语句（含嵌套体）");
        ImGui::SameLine();

        std::string summary = EcaTranspiler::RenderStmtSummary(s, st.project.apiRegistry);
        bool isComment = (s.kind == StmtKind::CustomLua && s.apiOrVar.starts_with("--"));
        if (isHit) {
            ImGui::TextColored({1.0f, 0.92f, 0.15f, 1.0f}, "▶ [断点暂停 #%u] %s", s.nodeId, summary.c_str());
        } else if (isComment) {
            ImGui::TextColored({0.45f, 0.78f, 0.50f, 1.0f}, "[注释] %s", s.apiOrVar.c_str());
        } else if (!s.enabled) {
            ImGui::TextDisabled("[#%u] (已禁用) %s", s.nodeId, summary.c_str());
        } else {
            ImGui::Text("[#%u] %s", s.nodeId, summary.c_str());
        }
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("WCE_ECA_STMT")) {
                if (pl->DataSize == sizeof(EcaStmtDragPayload)) {
                    EcaStmtDragPayload payload{};
                    std::memcpy(&payload, pl->Data, sizeof(payload));
                    if (payload.vecAddr == &stmts && payload.srcIdx >= 0 &&
                        payload.srcIdx < static_cast<int>(stmts.size()) &&
                        payload.srcIdx != static_cast<int>(i)) {
                        dragSrcIdx = payload.srcIdx;
                        dragDestIdx = static_cast<int>(i);
                        ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                            IM_COL32(90, 180, 255, 255), 3.0f, 0, 2.0f);
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (s.kind == StmtKind::ActionCall) {
            const auto* spec = st.project.apiRegistry.findById(s.apiOrVar);
            ImGui::SameLine();
            if (ImGui::SmallButton("换API##actswap")) ImGui::OpenPopup(("actswap" + std::to_string(s.nodeId)).c_str());
            if (ImGui::BeginPopup(("actswap" + std::to_string(s.nodeId)).c_str())) {
                for (const auto* as : st.project.apiRegistry.listByKind("action")) {
                    if (ImGui::Selectable(as->id.c_str(), as->id == s.apiOrVar)) {
                        if (as->id != s.apiOrVar) {
                            std::string before = st.project.triggers.toJson();
                            s.apiOrVar = as->id;
                            s.args = EcaTranspiler::MakeDefaultArgs(*as);
                            CommitTriggerEdit(st, "切换动作 API " + as->id, before);
                        }
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::EndPopup();
            }
            if (spec && !s.args.empty()) {
                ImGui::Indent(26.0f);
                for (std::size_t ai = 0; ai < s.args.size(); ++ai) {
                    if (ai > 0) ImGui::SameLine();
                    std::string pName = (ai < spec->params.size()) ? spec->params[ai].name : ("arg" + std::to_string(ai));
                    std::string pType = (ai < spec->params.size()) ? spec->params[ai].type : "number";
                    std::string valPrev = EcaTranspiler::RenderExprSummary(s.args[ai], st.project.apiRegistry);
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.34f, 0.52f, 1.0f));
                    if (ImGui::SmallButton(std::format("{}:{}={}##slot{}", pName, pType, valPrev, ai).c_str())) {
                        st.editingExprSlot = &s.args[ai];
                        st.editingSlotExpectedType = pType;
                        std::strncpy(st.slotLitBuf, s.args[ai].value.c_str(), sizeof(st.slotLitBuf) - 1);
                        g_slotMeta = {s.apiOrVar, static_cast<int>(ai), st.editingExprSlot};
                        st.openSlotModal = true;
                    }
                    ImGui::PopStyleColor();
                    HelpTooltip("点击编辑该强类型参数槽（支持字面量、全局变量或匹配 API 表达式）");
                }
                ImGui::Unindent(26.0f);
            }
        } else if (s.kind == StmtKind::Wait && !s.args.empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton(std::format("[改时长:{}s]", s.args[0].value).c_str())) {
                st.editingExprSlot = &s.args[0];
                st.editingSlotExpectedType = "number";
                std::strncpy(st.slotLitBuf, s.args[0].value.c_str(), sizeof(st.slotLitBuf) - 1);
                g_slotMeta = {};
                st.openSlotModal = true;
            }
        } else if (s.kind == StmtKind::IfElse) {
            ImGui::SameLine();
            if (ImGui::SmallButton("[编辑条件]")) {
                st.editingExprSlot = &s.condition;
                st.editingSlotExpectedType = "bool";
                std::strncpy(st.slotLitBuf, s.condition.value.c_str(), sizeof(st.slotLitBuf) - 1);
                g_slotMeta = {};
                st.openSlotModal = true;
            }
        } else if (s.kind == StmtKind::SetVar) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(120);
            InputTextStdString("##setVarName", s.apiOrVar);
            HelpTooltip("被赋值的变量名：与全局变量同名时写入全局变量，否则为触发器内局部变量");
            const GlobalVarDef* setVarGlobal = nullptr;
            for (const auto& g : st.project.triggers.globals) if (g.name == s.apiOrVar) { setVarGlobal = &g; break; }
            const bool isArrayVar = setVarGlobal && setVarGlobal->isArray;
            std::string expect = setVarGlobal ? setVarGlobal->type : "number";
            if (expect == "unit_group") expect = "unit_list";
            if (isArrayVar) {
                if (s.args.size() < 2) {
                    // Scalar -> array target: old args[0] was the value; make it args[1] and add an index.
                    ExprNode oldVal = s.args.empty() ? ExprNode::Number(0) : s.args[0];
                    s.args.clear();
                    s.args.push_back(ExprNode::Number(1));
                    s.args.push_back(oldVal);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton(std::format("[下标:{}]", EcaTranspiler::RenderExprSummary(s.args[0], st.project.apiRegistry)).c_str())) {
                    st.editingExprSlot = &s.args[0];
                    st.editingSlotExpectedType = "number";
                    std::strncpy(st.slotLitBuf, s.args[0].value.c_str(), sizeof(st.slotLitBuf) - 1);
                    g_slotMeta = {};
                    st.openSlotModal = true;
                }
                HelpTooltip("数组下标（从 1 开始）");
                ImGui::SameLine();
                if (ImGui::SmallButton(std::format("[= {}]", EcaTranspiler::RenderExprSummary(s.args[1], st.project.apiRegistry)).c_str())) {
                    st.editingExprSlot = &s.args[1];
                    st.editingSlotExpectedType = expect;
                    std::strncpy(st.slotLitBuf, s.args[1].value.c_str(), sizeof(st.slotLitBuf) - 1);
                    g_slotMeta = {};
                    st.openSlotModal = true;
                }
                HelpTooltip("编辑数组元素赋值表达式");
            } else {
                ImGui::SameLine();
                std::string rhsPrev = s.args.empty() ? "nil" : EcaTranspiler::RenderExprSummary(s.args[0], st.project.apiRegistry);
                if (ImGui::SmallButton(std::format("[= {}]", rhsPrev).c_str())) {
                    if (s.args.empty()) s.args.push_back(ExprNode::Number(0));
                    st.editingExprSlot = &s.args[0];
                    st.editingSlotExpectedType = expect;
                    std::strncpy(st.slotLitBuf, s.args[0].value.c_str(), sizeof(st.slotLitBuf) - 1);
                    g_slotMeta = {};
                    st.openSlotModal = true;
                }
                HelpTooltip("编辑赋值右侧表达式");
            }
        } else if (s.kind == StmtKind::ForEachUnit) {
            if (!s.args.empty()) {
                ImGui::SameLine();
                if (ImGui::SmallButton("[编辑单位组]")) {
                    st.editingExprSlot = &s.args[0];
                    st.editingSlotExpectedType = "unit_list";
                    std::strncpy(st.slotLitBuf, s.args[0].value.c_str(), sizeof(st.slotLitBuf) - 1);
                    g_slotMeta = {};
                    st.openSlotModal = true;
                }
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80);
            InputTextStdString("##unitIterName", s.apiOrVar);
            HelpTooltip("循环变量名，例如 u；循环体内可用该变量代表当前单位");
        } else if (s.kind == StmtKind::ForLoop) {
            if (s.args.size() < 2) s.args.resize(2, ExprNode::Number(1));
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80);
            InputTextStdString("##forVarName", s.apiOrVar);
            HelpTooltip("循环变量名，例如 i");
            ImGui::SameLine();
            if (ImGui::SmallButton(std::format("[起:{}]", EcaTranspiler::RenderExprSummary(s.args[0], st.project.apiRegistry)).c_str())) {
                st.editingExprSlot = &s.args[0];
                st.editingSlotExpectedType = "number";
                std::strncpy(st.slotLitBuf, s.args[0].value.c_str(), sizeof(st.slotLitBuf) - 1);
                g_slotMeta = {};
                st.openSlotModal = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(std::format("[止:{}]", EcaTranspiler::RenderExprSummary(s.args[1], st.project.apiRegistry)).c_str())) {
                st.editingExprSlot = &s.args[1];
                st.editingSlotExpectedType = "number";
                std::strncpy(st.slotLitBuf, s.args[1].value.c_str(), sizeof(st.slotLitBuf) - 1);
                g_slotMeta = {};
                st.openSlotModal = true;
            }
        }

        if (!s.thenBody.empty()) DrawEcaStmtList(st, trigId, s.thenBody, depth + 1);
        if (!s.elseBody.empty()) {
            ImGui::TextDisabled("否则 (Else):");
            DrawEcaStmtList(st, trigId, s.elseBody, depth + 1);
        }

        if (depth > 0) ImGui::Unindent(16.0f);
        ImGui::PopID();
    }

    if (dragSrcIdx >= 0 && dragDestIdx >= 0 &&
        dragSrcIdx < static_cast<int>(stmts.size()) && dragDestIdx < static_cast<int>(stmts.size())) {
        std::string before = st.project.triggers.toJson();
        auto moved = std::move(stmts[static_cast<std::size_t>(dragSrcIdx)]);
        stmts.erase(stmts.begin() + dragSrcIdx);
        int adjustedDest = (dragSrcIdx < dragDestIdx) ? dragDestIdx - 1 : dragDestIdx;
        adjustedDest = std::clamp(adjustedDest, 0, static_cast<int>(stmts.size()));
        stmts.insert(stmts.begin() + adjustedDest, std::move(moved));
        st.editingExprSlot = nullptr;
        st.openSlotModal = false;
        CommitTriggerEdit(st, "拖拽排序 ECA 语句", before);
    } else if (moveUpIdx > 0) {
        std::string before = st.project.triggers.toJson();
        std::swap(stmts[static_cast<std::size_t>(moveUpIdx)], stmts[static_cast<std::size_t>(moveUpIdx - 1)]);
        CommitTriggerEdit(st, "上移 ECA 动作", before);
    } else if (moveDownIdx >= 0 && static_cast<std::size_t>(moveDownIdx + 1) < stmts.size()) {
        std::string before = st.project.triggers.toJson();
        std::swap(stmts[static_cast<std::size_t>(moveDownIdx)], stmts[static_cast<std::size_t>(moveDownIdx + 1)]);
        CommitTriggerEdit(st, "下移 ECA 动作", before);
    } else if (deleteIdx >= 0 && static_cast<std::size_t>(deleteIdx) < stmts.size()) {
        std::string before = st.project.triggers.toJson();
        stmts.erase(stmts.begin() + deleteIdx);
        CommitTriggerEdit(st, "删除 ECA 动作", before);
    }
}

} // namespace

namespace {

std::string_view AbilityEffectLabel(std::string_view e) {
    if (e == "aoe_damage") return "范围伤害";
    if (e == "self_aoe") return "自身范围爆发";
    if (e == "projectile") return "投射物";
    if (e == "shadow_bolt") return "暗影箭";
    if (e == "self_heal") return "自我治疗";
    if (e == "self_buff") return "自我增益";
    if (e == "polymorph") return "变形术";
    if (e == "entangle") return "缠绕";
    if (e == "meteor_summon") return "陨石+召唤";
    if (e == "summon") return "召唤";
    if (e == "shield") return "护盾";
    if (e == "dispel") return "驱散";
    if (e == "cloak_dispel") return "隐身驱散";
    if (e == "taunt") return "嘲讽";
    if (e == "interrupt") return "打断";
    if (e == "chain") return "连锁";
    if (e == "chain_bounce") return "连锁弹射";
    if (e == "hearthstone") return "炉石传送";
    if (e == "aura") return "被动光环";
    if (e == "dash_knockback") return "冲锋击退";
    if (e == "execute" || e == "execute_strike") return "处决";
    if (e == "zone_dot") return "持续伤害区域";
    if (e == "zone_hot") return "持续治疗区域";
    if (e == "blink") return "闪现";
    return e.empty() ? "未设置" : e;
}

std::string_view AbilityEffectHelp(std::string_view e) {
    if (e == "aoe_damage") return "在目标点半径内结算伤害；Data 只需要伤害与范围。";
    if (e == "self_aoe") return "以施法者为中心结算范围伤害；Data 只需要伤害与范围。";
    if (e == "projectile" || e == "shadow_bolt") return "生成投射物并在命中点结算；Data 只需要伤害、范围与投射物表现。";
    if (e == "self_heal") return "治疗施法者自身；Data 只需要治疗量。";
    if (e == "self_buff" || e == "polymorph" || e == "entangle") return "施加状态；Data 需要 buff、持续时间，部分机制附带伤害。";
    if (e == "meteor_summon" || e == "summon") return "召唤单位；Data 需要召唤原型、数量与持续时间。";
    if (e == "shield") return "给施法者护盾；Data 需要护盾量，可选附带 buff。";
    if (e == "dispel" || e == "cloak_dispel") return "驱散区域/自身状态；Data 主要使用范围。";
    if (e == "taunt") return "范围嘲讽；Data 主要使用范围与 buff。";
    if (e == "chain" || e == "chain_bounce") return "连锁跳跃；Data 需要伤害、跳数与弹射半径。";
    if (e == "interrupt") return "打断目标施法并封锁法术学派；Data 使用范围、附带伤害、锁定秒数与可选 buff。";
    if (e == "hearthstone") return "炉石传送：读条完成后传回主城（副本内先出本）；Data 只需要施法时间与冷却。";
    if (e == "aura") return "被动光环：对范围内友方/敌方持续施加 buff；Data 需要 is_aura、范围、buff 与敌我开关。";
    if (e == "dash_knockback") return "冲锋并击退；Data 需要伤害与击退距离。";
    if (e == "execute" || e == "execute_strike") return "对低血量目标翻倍；Data 主要使用伤害与范围。";
    if (e == "zone_dot" || e == "zone_hot") return "持续区域；Data 需要每跳数值、范围、持续时间与间隔。";
    if (e == "blink") return "位移；Data 主要使用施法距离。";
    return "自定义机制：不隐藏任何字段，按脚本/运行时自行读取。";
}

struct AbilityFieldSpec {
    const char* key;
    const char* label;
};

std::vector<AbilityFieldSpec> AbilityMechanicFields(std::string_view effect) {
    if (effect == "aoe_damage" || effect == "self_aoe") return {{"damage", "伤害"}, {"aoe_radius", "作用半径"}};
    if (effect == "projectile" || effect == "shadow_bolt") return {{"damage", "命中伤害"}, {"aoe_radius", "爆炸半径"}};
    if (effect == "self_heal") return {{"heal", "治疗量"}};
    if (effect == "self_buff" || effect == "polymorph" || effect == "entangle")
        return {{"apply_buff", "施加 Buff"}, {"buff_duration", "持续时间"}, {"damage", "附带伤害"}};
    if (effect == "meteor_summon")
        return {{"damage", "陨石伤害"}, {"aoe_radius", "陨石半径"}, {"summon_proto", "召唤原型"},
                {"summon_count", "召唤数量"}, {"summon_duration", "召唤持续"}};
    if (effect == "summon")
        return {{"summon_proto", "召唤原型"}, {"summon_count", "召唤数量"}, {"summon_duration", "召唤持续"}};
    if (effect == "shield")
        return {{"shield_amount", "护盾量"}, {"apply_buff", "附带 Buff"}, {"buff_duration", "Buff 持续"}};
    if (effect == "dispel" || effect == "cloak_dispel") return {{"aoe_radius", "驱散半径"}};
    if (effect == "taunt") return {{"aoe_radius", "嘲讽半径"}, {"apply_buff", "嘲讽 Buff"}};
    if (effect == "chain" || effect == "chain_bounce")
        return {{"damage", "每跳伤害"}, {"chain_bounces", "跳跃次数"}, {"aoe_radius", "弹射半径"}};
    if (effect == "interrupt")
        return {{"aoe_radius", "打断半径"}, {"damage", "附带伤害"}, {"apply_buff", "附带 Buff"},
                {"buff_duration", "Buff 持续"}, {"lockout_sec", "法术锁定秒数"}};
    if (effect == "hearthstone") return {{"cast_time", "读条时间"}, {"cooldown", "冷却"}};
    if (effect == "aura")
        return {{"aoe_radius", "光环半径"}, {"apply_buff", "光环 Buff"}, {"aura_enemies", "作用于敌人"}};
    if (effect == "dash_knockback") return {{"damage", "冲锋伤害"}, {"knockback_dist", "击退距离"}};
    if (effect == "execute" || effect == "execute_strike")
        return {{"damage", "基础伤害"}, {"aoe_radius", "作用半径"}};
    if (effect == "zone_dot")
        return {{"damage", "每跳伤害"}, {"aoe_radius", "区域半径"}, {"zone_duration", "持续时间"},
                {"zone_interval", "结算间隔"}};
    if (effect == "zone_hot")
        return {{"heal", "每跳治疗"}, {"aoe_radius", "区域半径"}, {"zone_duration", "持续时间"},
                {"zone_interval", "结算间隔"}};
    if (effect == "blink") return {{"cast_range", "闪现距离"}};
    return {};
}

const SchemaField* FindSchemaField(const ObjectDatabase& db, std::string_view kind, std::string_view key) {
    const auto* schema = db.schemaForKind(std::string(kind));
    if (!schema) return nullptr;
    for (const auto& sf : *schema) if (sf.key == key) return &sf;
    return nullptr;
}

void DrawAbilityMechanicPanel(EditorState& st, const ObjectRecord& rec, std::string_view effect) {
    const auto fields = AbilityMechanicFields(effect);
    if (fields.empty()) {
        ImGui::TextDisabled("自定义/未知法术机制：没有专属参数映射，请在下方完整字段表中按脚本需要填写。");
        return;
    }
    ImGui::TextColored({0.55f, 0.87f, 1.0f, 1.0f}, "%s (%s)",
                       std::string(AbilityEffectLabel(effect)).c_str(), std::string(effect).c_str());
    ImGui::TextDisabled("%s", std::string(AbilityEffectHelp(effect)).c_str());
    if (ImGui::BeginTable("AbilityMechanicTable", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable)) {
        ImGui::TableSetupColumn("机制参数", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("值", ImGuiTableColumnFlags_WidthFixed, 180.0f);
        ImGui::TableSetupColumn("说明");
        ImGui::TableHeadersRow();
        static std::unordered_map<std::string, std::array<char, 160>> textBufs;
        for (const auto& spec : fields) {
            const auto* sf = FindSchemaField(st.project.objectDb, rec.kind, spec.key);
            FieldValue val = st.project.objectDb.resolveField(rec.id, spec.key);
            const bool overridden = st.project.objectDb.isFieldOverridden(rec.id, spec.key);
            ImGui::TableNextRow();
            ImGui::PushID(spec.key);
            ImGui::TableSetColumnIndex(0);
            if (overridden) ImGui::TextColored({1.0f, 0.85f, 0.25f, 1.0f}, "%s *", spec.label);
            else ImGui::TextUnformatted(spec.label);
            HelpTooltip(sf ? std::format("字段: {}\n分类: {}\n类型: {}", sf->key, sf->category,
                                         static_cast<int>(sf->type)).c_str()
                           : std::format("字段: {}", spec.key).c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::BeginDisabled(rec.readOnly);
            auto commit = [&](FieldValue newVal) {
                FieldValue oldVal = val;
                const std::string oid = rec.id;
                const std::string fk = spec.key;
                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                    std::format("修改机制参数 {}", fk),
                    [&st, oid, fk, newVal]() { st.project.objectDb.setField(oid, fk, newVal); st.projectDirty = true; },
                    [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }));
            };
            if (auto* d = std::get_if<double>(&val)) {
                float f = static_cast<float>(*d);
                ImGui::SetNextItemWidth(150.0f);
                if (ImGui::InputFloat("##num", &f, 0.0f, 0.0f, "%.3f")) {
                    if (sf && sf->minVal) f = std::max(f, static_cast<float>(*sf->minVal));
                    if (sf && sf->maxVal) f = std::min(f, static_cast<float>(*sf->maxVal));
                    commit(static_cast<double>(f));
                }
            } else if (auto* i = std::get_if<int64_t>(&val)) {
                int v = static_cast<int>(*i);
                ImGui::SetNextItemWidth(150.0f);
                if (ImGui::InputInt("##int", &v, 0, 0)) {
                    if (sf && sf->minVal) v = std::max(v, static_cast<int>(*sf->minVal));
                    if (sf && sf->maxVal) v = std::min(v, static_cast<int>(*sf->maxVal));
                    commit(static_cast<int64_t>(v));
                }
            } else if (auto* b = std::get_if<bool>(&val)) {
                bool v = *b;
                if (ImGui::Checkbox("##bool", &v)) commit(v);
            } else if (auto* s = std::get_if<std::string>(&val)) {
                const std::string bufKey = rec.id + "|" + spec.key;
                auto& buf = textBufs[bufKey];
                if (buf[0] == '\0' && !s->empty()) {
                    std::snprintf(buf.data(), buf.size(), "%s", s->c_str());
                }
                ImGui::SetNextItemWidth(240.0f);
                if (ImGui::InputText("##text", buf.data(), buf.size(), ImGuiInputTextFlags_EnterReturnsTrue)) {
                    commit(std::string(buf.data()));
                }
            } else {
                ImGui::TextDisabled("<多级字段>");
            }
            if (sf && overridden) {
                ImGui::SameLine();
                if (ImGui::SmallButton("↺")) commit(sf->defaultValue);
            }
            ImGui::EndDisabled();
            ImGui::TableSetColumnIndex(2);
            ImGui::TextDisabled("%s", sf ? sf->key.c_str() : spec.key);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

// WE-style per-spell "Data" filter: hide ability fields that the selected spell_effect never reads.
bool AbilityFieldRelevant(std::string_view effect, std::string_view key) {
    static constexpr std::string_view kCommon[] = {
        "name_key", "target_type", "spell_effect", "damage_school", "vfx_kind", "hotkey",
        "max_level", "mana_cost", "cooldown", "cast_range", "cast_time", "is_passive",
        "is_aura", "aura_enemies", "sfx_cast", "resource_generate", "combo_delta",
        "weapon_dmg_pct", "min_range", "cone_angle_deg", "max_targets", "hits_allies",
        "triggers_gcd", "interruptible", "dispel_mask", "lifesteal_ratio"
    };
    for (auto k : kCommon) if (key == k) return true;
    auto isOneOf = [&](std::initializer_list<std::string_view> keys) {
        for (auto k : keys) if (key == k) return true;
        return false;
    };
    if (effect == "aoe_damage" || effect == "self_aoe") return isOneOf({"damage", "aoe_radius"});
    if (effect == "projectile" || effect == "shadow_bolt") return isOneOf({"damage", "aoe_radius"});
    if (effect == "self_heal") return isOneOf({"heal"});
    if (effect == "self_buff" || effect == "polymorph" || effect == "entangle")
        return isOneOf({"apply_buff", "buff_duration", "damage"});
    if (effect == "meteor_summon")
        return isOneOf({"damage", "aoe_radius", "summon_proto", "summon_count", "summon_duration"});
    if (effect == "summon") return isOneOf({"summon_proto", "summon_count", "summon_duration"});
    if (effect == "shield") return isOneOf({"shield_amount", "apply_buff", "buff_duration"});
    if (effect == "dispel" || effect == "cloak_dispel") return isOneOf({"aoe_radius"});
    if (effect == "taunt") return isOneOf({"aoe_radius"});
    if (effect == "chain" || effect == "chain_bounce")
        return isOneOf({"damage", "chain_bounces", "aoe_radius"});
    if (effect == "interrupt")
        return isOneOf({"damage", "aoe_radius", "apply_buff", "buff_duration", "lockout_sec"});
    if (effect == "hearthstone") return isOneOf({"cast_time", "cooldown"});
    if (effect == "aura") return isOneOf({"aoe_radius", "apply_buff"});
    if (effect == "dash_knockback") return isOneOf({"damage", "knockback_dist"});
    if (effect == "execute" || effect == "execute_strike") return isOneOf({"damage"});
    if (effect == "zone_dot") return isOneOf({"damage", "aoe_radius", "zone_duration", "zone_interval"});
    if (effect == "zone_hot") return isOneOf({"heal", "aoe_radius", "zone_duration", "zone_interval"});
    if (effect == "blink") return isOneOf({"cast_range"});
    return true; // unknown/custom effects: don't hide anything
}

bool StmtTreeMatchesSearch(const StmtNode& stmt, const char* needle, const TriggerApiRegistry& reg) {
    if (ContainsCaseInsensitive(EcaTranspiler::RenderStmtSummary(stmt, reg), needle)) return true;
    for (const auto& s : stmt.thenBody) if (StmtTreeMatchesSearch(s, needle, reg)) return true;
    for (const auto& s : stmt.elseBody) if (StmtTreeMatchesSearch(s, needle, reg)) return true;
    return false;
}

// Full-text trigger search: name/group plus rendered events, conditions and action parameters.
bool TriggerMatchesSearch(const TriggerDef& t, const char* needle, const TriggerApiRegistry& reg) {
    if (needle == nullptr || needle[0] == '\0') return true;
    if (ContainsCaseInsensitive(t.name, needle) || ContainsCaseInsensitive(t.id, needle)) return true;
    for (const auto& ev : t.events) {
        std::vector<std::string> prevs;
        for (const auto& a : ev.args) prevs.push_back(EcaTranspiler::RenderExprSummary(a, reg));
        std::string line = ev.eventApiId;
        if (const auto* spec = reg.findById(ev.eventApiId)) line = TriggerApiRegistry::FormatDisplay(*spec, prevs);
        if (ContainsCaseInsensitive(line, needle)) return true;
    }
    for (const auto& cond : t.conditions) {
        if (ContainsCaseInsensitive(EcaTranspiler::RenderExprSummary(cond, reg), needle)) return true;
    }
    for (const auto& act : t.actions) {
        if (StmtTreeMatchesSearch(act, needle, reg)) return true;
    }
    return false;
}

// ---- CSV 列表字段编辑器（unit.ability_list / unit.shop_items / unit.train_units /
//      item.recipe_inputs / loot_table.entries）----
const char* CsvRefTypeForField(const std::string& kind, const std::string& field) {
    if (kind == "unit" && field == "ability_list") return "ability";
    if (kind == "unit" && field == "shop_items") return "item";
    if (kind == "unit" && field == "train_units") return "unit";
    if (kind == "unit" && field == "requires_buildings") return "unit";
    if (kind == "unit" && field == "requires_upgrades") return "upgrade";
    if (kind == "upgrade" && field == "requires_buildings") return "unit";
    if (kind == "upgrade" && field == "requires_upgrades") return "upgrade";
    if (kind == "item" && field == "recipe_inputs") return "item";
    if (kind == "loot_table" && field == "entries") return "item";
    return nullptr;
}

std::vector<std::string> SplitCsvTokens(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == ',') {
            while (!cur.empty() && (cur.front() == ' ' || cur.front() == '\t')) cur.erase(cur.begin());
            while (!cur.empty() && (cur.back() == ' ' || cur.back() == '\t')) cur.pop_back();
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else if (c != '\n' && c != '\r') {
            cur.push_back(c);
        }
    }
    while (!cur.empty() && (cur.front() == ' ' || cur.front() == '\t')) cur.erase(cur.begin());
    while (!cur.empty() && (cur.back() == ' ' || cur.back() == '\t')) cur.pop_back();
    if (!cur.empty()) out.push_back(cur);
    return out;
}

std::string JoinCsvTokens(const std::vector<std::string>& tokens) {
    std::string out;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (i) out += ",";
        out += tokens[i];
    }
    return out;
}

struct CsvListEditorState {
    bool active = false;
    std::string objId;
    std::string field;
    std::string refType;
    std::vector<std::string> tokens;
    std::string newToken;
    std::string originalValue;
};
CsvListEditorState g_csvListEditor;

void BeginCsvListEditor(const std::string& objId, const std::string& field, const std::string& refType, const std::string& current) {
    g_csvListEditor.active = true;
    g_csvListEditor.objId = objId;
    g_csvListEditor.field = field;
    g_csvListEditor.refType = refType;
    g_csvListEditor.originalValue = current;
    g_csvListEditor.tokens = SplitCsvTokens(current);
    g_csvListEditor.newToken.clear();
}

void DrawCsvListEditor(EditorState& st) {
    if (!g_csvListEditor.active) return;
    ImGui::SetNextWindowSize(ImVec2(480, 360), ImGuiCond_FirstUseEver);
    std::string title = "列表字段: " + g_csvListEditor.field + " (" + g_csvListEditor.objId + ")###CsvListEditor";
    if (!ImGui::Begin(title.c_str(), &g_csvListEditor.active)) {
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("引用类型: %s，按顺序保存为逗号分隔列表", g_csvListEditor.refType.c_str());
    ImGui::Separator();
    ImGui::BeginChild("CsvTokens", ImVec2(0, 190), true);
    int removeIdx = -1;
    for (int i = 0; i < static_cast<int>(g_csvListEditor.tokens.size()); ++i) {
        ImGui::PushID(i);
        ImGui::Text("%2d.", i + 1);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(280);
        auto& tok = g_csvListEditor.tokens[static_cast<std::size_t>(i)];
        EditorInputStdString("##tok", tok);
        if (!g_csvListEditor.refType.empty() && !tok.empty()) {
            std::size_t cut = tok.find_first_of(":@");
            std::string refId = (cut == std::string::npos) ? tok : tok.substr(0, cut);
            if (refId.empty() || !st.project.objectDb.find(refId)) {
                ImGui::SameLine();
                ImGui::TextColored({1.0f, 0.32f, 0.32f, 1.0f}, "×");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("原型不存在：%s", tok.c_str());
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("↑") && i > 0) std::swap(g_csvListEditor.tokens[static_cast<std::size_t>(i)], g_csvListEditor.tokens[static_cast<std::size_t>(i - 1)]);
        ImGui::SameLine();
        if (ImGui::SmallButton("↓") && i + 1 < static_cast<int>(g_csvListEditor.tokens.size())) std::swap(g_csvListEditor.tokens[static_cast<std::size_t>(i)], g_csvListEditor.tokens[static_cast<std::size_t>(i + 1)]);
        ImGui::SameLine();
        if (ImGui::SmallButton("移除")) removeIdx = i;
        ImGui::PopID();
    }
    if (removeIdx >= 0) g_csvListEditor.tokens.erase(g_csvListEditor.tokens.begin() + removeIdx);
    ImGui::EndChild();

    if (ImGui::Button("+ 添加空行")) g_csvListEditor.tokens.emplace_back();

    // 从物编数据库候选中挑选
    std::vector<const ObjectRecord*> cands = st.project.objectDb.listByKind(g_csvListEditor.refType);
    if (!cands.empty()) {
        static int candIdx = 0;
        if (candIdx >= static_cast<int>(cands.size())) candIdx = 0;
        ImGui::SetNextItemWidth(300);
        if (ImGui::BeginCombo("##csvCand", cands[static_cast<std::size_t>(candIdx)]->id.c_str())) {
            for (int i = 0; i < static_cast<int>(cands.size()); ++i) {
                if (ImGui::Selectable(cands[static_cast<std::size_t>(i)]->id.c_str(), i == candIdx)) candIdx = i;
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("添加候选")) g_csvListEditor.tokens.push_back(cands[static_cast<std::size_t>(candIdx)]->id);
    }
    ImGui::SetNextItemWidth(300);
    bool enterNew = EditorInputStdString("自定义 token（掉落表可用 item:chance）##csvNew", g_csvListEditor.newToken, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if ((ImGui::Button("添加") || enterNew) && !g_csvListEditor.newToken.empty()) {
        g_csvListEditor.tokens.push_back(g_csvListEditor.newToken);
        g_csvListEditor.newToken.clear();
    }

    ImGui::Separator();
    std::string joined = JoinCsvTokens(g_csvListEditor.tokens);
    ImGui::TextWrapped("结果: %s", joined.empty() ? "(空)" : joined.c_str());
    if (ImGui::Button("应用", ImVec2(90, 0))) {
        const std::string objId = g_csvListEditor.objId;
        const std::string field = g_csvListEditor.field;
        const std::string nv = joined;
        const std::string oldVal = g_csvListEditor.originalValue;
        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
            "编辑列表字段 " + field,
            [&st, objId, field, nv]() { st.project.objectDb.setField(objId, field, nv); st.projectDirty = true; },
            [&st, objId, field, oldVal]() { st.project.objectDb.setField(objId, field, oldVal); st.projectDirty = true; }
        ));
        g_csvListEditor.active = false;
    }
    ImGui::SameLine();
    if (ImGui::Button("取消", ImVec2(90, 0))) g_csvListEditor.active = false;
    ImGui::End();
}

// ---- 内联掉落表编辑器（unit/destructible.inline_drops: item:chance, ...）----
std::vector<std::pair<std::string, float>> ParseInlineDropTokens(const std::string& s) {
    std::vector<std::pair<std::string, float>> out;
    for (const auto& token : SplitCsvTokens(s)) {
        const auto colon = token.find(':');
        std::string id = (colon == std::string::npos) ? token : token.substr(0, colon);
        float chance = 1.0f;
        if (colon != std::string::npos) {
            try { chance = std::stof(token.substr(colon + 1)); } catch (...) {}
        }
        if (!id.empty()) out.emplace_back(id, std::clamp(chance, 0.0f, 1.0f));
    }
    return out;
}

std::string FormatInlineDropTokens(const std::vector<std::pair<std::string, float>>& drops) {
    std::string out;
    for (std::size_t i = 0; i < drops.size(); ++i) {
        if (i) out += ",";
        out += drops[i].first;
        out += ":";
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%.3f", drops[i].second);
        out += buf;
    }
    return out;
}

struct InlineDropEditorState {
    bool active = false;
    std::string objId;
    std::string field;
    std::string originalValue;
    std::vector<std::pair<std::string, float>> rows;
    std::string newItemId;
};
InlineDropEditorState g_inlineDropEditor;

void BeginInlineDropEditor(const std::string& objId, const std::string& field, const std::string& current) {
    g_inlineDropEditor.active = true;
    g_inlineDropEditor.objId = objId;
    g_inlineDropEditor.field = field;
    g_inlineDropEditor.originalValue = current;
    g_inlineDropEditor.rows = ParseInlineDropTokens(current);
    g_inlineDropEditor.newItemId.clear();
}

void DrawInlineDropEditor(EditorState& st) {
    if (!g_inlineDropEditor.active) return;
    ImGui::SetNextWindowSize(ImVec2(520, 380), ImGuiCond_FirstUseEver);
    std::string title = "内联掉落: " + g_inlineDropEditor.field + " (" + g_inlineDropEditor.objId + ")###InlineDropEditor";
    if (!ImGui::Begin(title.c_str(), &g_inlineDropEditor.active)) {
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("每条独立掷骰（0~1），互不影响；非空时优先于掉落表 ID");
    ImGui::Separator();
    ImGui::BeginChild("InlineDropRows", ImVec2(0, 220), true);
    int removeIdx = -1;
    auto itemCands = st.project.objectDb.listByKind("item");
    for (int i = 0; i < static_cast<int>(g_inlineDropEditor.rows.size()); ++i) {
        auto& row = g_inlineDropEditor.rows[static_cast<std::size_t>(i)];
        ImGui::PushID(i);
        ImGui::Text("%2d.", i + 1);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(250);
        std::string preview = row.first.empty() ? "<选择物品>" : row.first;
        if (ImGui::BeginCombo("##dropItem", preview.c_str())) {
            for (const auto* cand : itemCands) {
                if (ImGui::Selectable(cand->id.c_str(), cand->id == row.first)) row.first = cand->id;
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90);
        ImGui::DragFloat("##dropChance", &row.second, 0.01f, 0.0f, 1.0f, "%.2f");
        ImGui::SameLine();
        ImGui::TextDisabled("%.0f%%", row.second * 100.0f);
        ImGui::SameLine();
        if (ImGui::SmallButton("移除")) removeIdx = i;
        ImGui::PopID();
    }
    if (removeIdx >= 0) g_inlineDropEditor.rows.erase(g_inlineDropEditor.rows.begin() + removeIdx);
    ImGui::EndChild();

    if (ImGui::Button("+ 添加空行")) g_inlineDropEditor.rows.emplace_back("", 0.25f);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220);
    if (InputTextStdString("##newDropId", g_inlineDropEditor.newItemId, ImGuiInputTextFlags_EnterReturnsTrue) &&
        !g_inlineDropEditor.newItemId.empty()) {
        g_inlineDropEditor.rows.emplace_back(g_inlineDropEditor.newItemId, 1.0f);
        g_inlineDropEditor.newItemId.clear();
    }
    ImGui::SameLine();
    if (ImGui::Button("添加 ID") && !g_inlineDropEditor.newItemId.empty()) {
        g_inlineDropEditor.rows.emplace_back(g_inlineDropEditor.newItemId, 1.0f);
        g_inlineDropEditor.newItemId.clear();
    }

    ImGui::Separator();
    std::string joined = FormatInlineDropTokens(g_inlineDropEditor.rows);
    ImGui::TextWrapped("结果: %s", joined.empty() ? "(空)" : joined.c_str());
    if (ImGui::Button("应用", ImVec2(90, 0))) {
        const std::string objId = g_inlineDropEditor.objId;
        const std::string field = g_inlineDropEditor.field;
        const std::string nv = joined;
        const std::string oldVal = g_inlineDropEditor.originalValue;
        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
            "编辑内联掉落 " + field,
            [&st, objId, field, nv]() { st.project.objectDb.setField(objId, field, nv); st.projectDirty = true; },
            [&st, objId, field, oldVal]() { st.project.objectDb.setField(objId, field, oldVal); st.projectDirty = true; }
        ));
        g_inlineDropEditor.active = false;
    }
    ImGui::SameLine();
    if (ImGui::Button("取消", ImVec2(90, 0))) g_inlineDropEditor.active = false;
    ImGui::End();
}

// Structured editor for unit.boss_phases ("hp|abilityId|banner;...")
struct BossPhaseRow {
    float hpThreshold = 0.6f;
    std::string abilityId;
    std::string banner;
};

std::vector<BossPhaseRow> ParseBossPhaseTokens(const std::string& raw) {
    std::vector<BossPhaseRow> out;
    std::size_t pos = 0;
    while (pos < raw.size()) {
        std::size_t semi = raw.find(';', pos);
        std::string seg = (semi == std::string::npos) ? raw.substr(pos) : raw.substr(pos, semi - pos);
        if (!seg.empty()) {
            BossPhaseRow r;
            std::size_t p1 = seg.find('|');
            std::size_t p2 = (p1 == std::string::npos) ? std::string::npos : seg.find('|', p1 + 1);
            try {
                r.hpThreshold = std::clamp(std::stof(p1 == std::string::npos ? seg : seg.substr(0, p1)), 0.01f, 0.99f);
            } catch (...) { r.hpThreshold = 0.5f; }
            if (p1 != std::string::npos) {
                r.abilityId = (p2 == std::string::npos) ? seg.substr(p1 + 1) : seg.substr(p1 + 1, p2 - p1 - 1);
            }
            if (p2 != std::string::npos) {
                r.banner = seg.substr(p2 + 1);
            }
            out.push_back(std::move(r));
        }
        if (semi == std::string::npos) break;
        pos = semi + 1;
    }
    return out;
}

std::string FormatBossPhaseTokens(const std::vector<BossPhaseRow>& rows) {
    std::string out;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (i) out += ";";
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%.2f", std::clamp(rows[i].hpThreshold, 0.01f, 0.99f));
        out += buf;
        out += "|";
        out += rows[i].abilityId;
        out += "|";
        out += rows[i].banner;
    }
    return out;
}

struct BossPhaseEditorState {
    bool active = false;
    std::string objId;
    std::string field;
    std::string originalValue;
    std::vector<BossPhaseRow> rows;
};
BossPhaseEditorState g_bossPhaseEditor;

void BeginBossPhaseEditor(const std::string& objId, const std::string& field, const std::string& current) {
    g_bossPhaseEditor.active = true;
    g_bossPhaseEditor.objId = objId;
    g_bossPhaseEditor.field = field;
    g_bossPhaseEditor.originalValue = current;
    g_bossPhaseEditor.rows = ParseBossPhaseTokens(current);
}

void DrawBossPhaseEditor(EditorState& st) {
    if (!g_bossPhaseEditor.active) return;
    ImGui::SetNextWindowSize(ImVec2(640, 390), ImGuiCond_FirstUseEver);
    std::string title = "Boss 阶段表: " + g_bossPhaseEditor.objId + "###BossPhaseEditor";
    if (!ImGui::Begin(title.c_str(), &g_bossPhaseEditor.active)) {
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("当 Boss 血量降至阈值以下时触发对应阶段技能与屏幕横幅（按阈值从高到低触发）");
    ImGui::Separator();
    ImGui::BeginChild("BossPhaseRows", ImVec2(0, 230), true);
    int removeIdx = -1;
    auto abCands = st.project.objectDb.listByKind("ability");
    for (int i = 0; i < static_cast<int>(g_bossPhaseEditor.rows.size()); ++i) {
        auto& row = g_bossPhaseEditor.rows[static_cast<std::size_t>(i)];
        ImGui::PushID(i + 500);
        ImGui::Text("P%d", i + 1);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(85);
        ImGui::SliderFloat("##hpth", &row.hpThreshold, 0.05f, 0.95f, "%.0f%%");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(200);
        std::string preview = row.abilityId.empty() ? "<无技能>" : row.abilityId;
        if (ImGui::BeginCombo("##phab", preview.c_str())) {
            if (ImGui::Selectable("<无技能>", row.abilityId.empty())) row.abilityId.clear();
            for (const auto* cand : abCands) {
                if (ImGui::Selectable(cand->id.c_str(), cand->id == row.abilityId)) row.abilityId = cand->id;
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(210);
        InputTextStdString("##phban", row.banner);
        ImGui::SameLine();
        if (ImGui::SmallButton("删")) removeIdx = i;
        ImGui::PopID();
    }
    if (removeIdx >= 0) g_bossPhaseEditor.rows.erase(g_bossPhaseEditor.rows.begin() + removeIdx);
    ImGui::EndChild();

    if (ImGui::Button("+ 添加阶段")) {
        float nextHp = g_bossPhaseEditor.rows.empty() ? 0.65f
            : std::max(0.10f, g_bossPhaseEditor.rows.back().hpThreshold - 0.25f);
        g_bossPhaseEditor.rows.push_back({nextHp, "", "Boss 进入新阶段！"});
    }
    ImGui::Separator();
    std::string joined = FormatBossPhaseTokens(g_bossPhaseEditor.rows);
    ImGui::TextWrapped("预览: %s", joined.empty() ? "(空)" : joined.c_str());
    if (ImGui::Button("应用", ImVec2(90, 0))) {
        const std::string objId = g_bossPhaseEditor.objId;
        const std::string field = g_bossPhaseEditor.field;
        const std::string nv = joined;
        const std::string oldVal = g_bossPhaseEditor.originalValue;
        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
            "编辑 Boss 阶段表 " + objId,
            [&st, objId, field, nv]() { st.project.objectDb.setField(objId, field, nv); st.projectDirty = true; },
            [&st, objId, field, oldVal]() { st.project.objectDb.setField(objId, field, oldVal); st.projectDirty = true; }
        ));
        g_bossPhaseEditor.active = false;
    }
    ImGui::SameLine();
    if (ImGui::Button("取消", ImVec2(90, 0))) g_bossPhaseEditor.active = false;
    ImGui::End();
}

int ImGuiResizeCallback(ImGuiInputTextCallbackData* data) {
    auto* str = static_cast<std::string*>(data->UserData);
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        str->resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = str->data();
    }
    return 0;
}

bool InputTextStdString(const char* label, std::string& value, ImGuiInputTextFlags flags) {
    flags |= ImGuiInputTextFlags_CallbackResize;
    return ImGui::InputText(label, value.data(), value.capacity() + 1, flags, ImGuiResizeCallback, &value);
}

bool g_showObjAbilityPreview = false;

DamageSchool DamageSchoolFromString(const std::string& s) {
    if (s == "frost") return DamageSchool::Frost;
    if (s == "nature") return DamageSchool::Nature;
    if (s == "shadow") return DamageSchool::Shadow;
    if (s == "arcane") return DamageSchool::Arcane;
    if (s == "physical") return DamageSchool::Physical;
    return DamageSchool::Fire;
}

Color4 SchoolReticleColor(DamageSchool school) {
    switch (school) {
        case DamageSchool::Fire:     return {1.0f, 0.42f, 0.16f, 1.0f};
        case DamageSchool::Frost:    return {0.35f, 0.80f, 1.0f, 1.0f};
        case DamageSchool::Nature:   return {0.35f, 0.90f, 0.40f, 1.0f};
        case DamageSchool::Arcane:   return {0.72f, 0.45f, 1.0f, 1.0f};
        case DamageSchool::Shadow:   return {0.62f, 0.50f, 0.78f, 1.0f};
        default:                     return {0.95f, 0.95f, 0.95f, 1.0f};
    }
}

float ResolveNumericField(ObjectDatabase& db, const std::string& objId, const char* key, float fallback) {
    auto v = db.resolveField(objId, key);
    if (const auto* d = std::get_if<double>(&v)) return static_cast<float>(*d);
    if (const auto* i = std::get_if<int64_t>(&v)) return static_cast<float>(*i);
    return fallback;
}

void PlayAbilityPreviewAt(EditorState& st, const std::string& objId, Vec2 pos) {
    ObjectDatabase& db = st.project.objectDb;
    auto vv = db.resolveField(objId, "vfx_kind");
    const std::string vfx = (std::get_if<std::string>(&vv)) ? *std::get_if<std::string>(&vv) : "";
    if (vfx.empty()) {
        st.statusBanner = "请先选择 vfx_kind";
        return;
    }
    auto sv = db.resolveField(objId, "damage_school");
    const std::string schoolStr = (std::get_if<std::string>(&sv)) ? *std::get_if<std::string>(&sv) : "fire";
    float radius = std::max(0.5f, ResolveNumericField(db, objId, "aoe_radius", 3.0f));
    const float h = st.project.terrain.sampleHeight(pos.x, pos.y);
    st.renderer.playPreviewVfx(vfx, {pos.x, h + 0.5f, pos.y}, DamageSchoolFromString(schoolStr), radius);
    st.statusBanner = "已试放技能特效: " + vfx;
}

void DrawObjAbilityReticleOverlay(EditorState& st, const std::string& objId) {
    if (!g_showObjAbilityPreview) return;
    auto effV = st.project.objectDb.resolveField(objId, "spell_effect");
    const std::string eff = (std::get_if<std::string>(&effV)) ? *std::get_if<std::string>(&effV) : "";
    float castRange = std::max(0.0f, ResolveNumericField(st.project.objectDb, objId, "cast_range", 10.0f));
    float radius = ResolveNumericField(st.project.objectDb, objId, "aoe_radius", 0.0f);
    if (radius <= 0.05f) {
        radius = (eff == "cone") ? std::max(2.0f, castRange * 0.5f) : std::max(1.5f, castRange * 0.3f);
    }
    const Vec2 caster{st.camera.target.x, st.camera.target.z};
    const Vec2 pos = st.lastCursorHit ? st.lastCursorWorld : caster;
    auto sv = st.project.objectDb.resolveField(objId, "damage_school");
    const std::string schoolStr = (std::get_if<std::string>(&sv)) ? *std::get_if<std::string>(&sv) : "fire";
    const float dx = pos.x - caster.x, dy = pos.y - caster.y;
    const float distSq = dx * dx + dy * dy;

    st.renderOpts.showAbilityReticle = true;
    st.renderOpts.abilityReticlePos = pos;
    st.renderOpts.abilityReticleRadius = radius;
    st.renderOpts.abilityCasterPos = caster;
    st.renderOpts.abilityCastRange = castRange;
    st.renderOpts.abilityInRange = (castRange <= 0.05f) || (distSq <= castRange * castRange);
    st.renderOpts.abilityReticleColor = SchoolReticleColor(DamageSchoolFromString(schoolStr));
}

void DrawObjAppearancePreviewCard(EditorState& st, const ObjectRecord& rec) {
    const bool isUnit = (rec.kind == "unit");
    const bool isAbility = (rec.kind == "ability");
    const bool isModel = isUnit || rec.kind == "doodad" || rec.kind == "destructible" ||
                         rec.kind == "projectile" || rec.kind == "mount" || rec.kind == "item";
    if (!isModel && !isAbility) return;

    if (ImGui::CollapsingHeader("外观与范围实时预览##ObjLivePreview", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto mkV = st.project.objectDb.resolveField(rec.id, "model_kind");
        std::string mk = (std::get_if<std::string>(&mkV)) ? *std::get_if<std::string>(&mkV) : "";
        if (mk.empty()) {
            auto wmk = st.project.objectDb.resolveField(rec.id, "weapon_model");
            if (std::get_if<std::string>(&wmk)) mk = *std::get_if<std::string>(&wmk);
        }

        if (isModel) {
            if (mk.empty()) {
                ImGui::TextDisabled("该对象未配置 model_kind / weapon_model，无 3D 模型可预览。");
            } else {
                const float dt = ImGui::GetIO().DeltaTime;
                static int s_prevAnimIdx = 0;
                static AnimState s_animStates[] = {AnimState::Idle, AnimState::Move, AnimState::Attack, AnimState::AttackCrit, AnimState::Cast};
                static const char* s_animNames[] = {"Idle", "Move", "Attack", "AttackCrit", "Cast"};
                if (st.modelPreviewAutoRotate && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) st.modelPreviewYaw += dt * 0.6f;
                st.modelPreviewPhase += dt;
                st.modelPreviewZoom = std::clamp(st.modelPreviewZoom <= 0.0f ? 1.0f : st.modelPreviewZoom, 0.7f, 1.6f);

                auto colV = st.project.objectDb.resolveField(rec.id, "color_hex");
                const std::string hex = (std::get_if<std::string>(&colV)) ? *std::get_if<std::string>(&colV) : "";
                Color4 tint = hex.empty() ? Color4{1.0f, 1.0f, 1.0f, 1.0f} : ObjectDatabase::ParseHexColor(hex);

                uint64_t tex = 0;
                if (isUnit) {
                    CharacterPreviewParams cp;
                    cp.modelKind = mk;
                    cp.tint = tint;
                    auto heroV = st.project.objectDb.resolveField(rec.id, "is_hero");
                    cp.isHero = std::get_if<bool>(&heroV) ? *std::get_if<bool>(&heroV) : false;
                    cp.anim = s_animStates[std::clamp(s_prevAnimIdx, 0, 4)];
                    cp.animPhaseSec = st.modelPreviewPhase;
                    cp.yawRad = st.modelPreviewYaw;
                    cp.zoom = st.modelPreviewZoom;
                    cp.useHdArt = true;
                    st.renderer.renderCharacterPreview(cp, 240, 240);
                    tex = st.renderer.characterPreviewTextureId();
                } else {
                    st.renderer.renderModelPreview(mk, st.modelPreviewYaw, st.modelPreviewPitch, st.modelPreviewZoom, tint, 240, 240);
                    tex = st.renderer.modelPreviewTextureId();
                }

                ImGui::BeginGroup();
                ImGui::InvisibleButton("##objPrevDragArea", ImVec2(240, 240), ImGuiButtonFlags_MouseButtonLeft);
                const ImVec2 p0 = ImGui::GetItemRectMin();
                const ImVec2 p1 = ImGui::GetItemRectMax();
                if (tex) ImGui::GetWindowDrawList()->AddImage(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), p0, p1);
                ImGui::GetWindowDrawList()->AddRect(p0, p1, IM_COL32(90, 110, 140, 200), 4.0f);
                if (ImGui::IsItemHovered()) {
                    if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
                        st.modelPreviewYaw += ImGui::GetIO().MouseDelta.x * 0.012f;
                        st.modelPreviewPitch = std::clamp(st.modelPreviewPitch + ImGui::GetIO().MouseDelta.y * 0.006f, -0.8f, 0.8f);
                    }
                    if (ImGui::GetIO().MouseWheel != 0.0f) {
                        st.modelPreviewZoom = std::clamp(st.modelPreviewZoom + ImGui::GetIO().MouseWheel * 0.08f, 0.7f, 1.6f);
                    }
                    ImGui::SetTooltip("按住左键拖拽旋转 | 滚轮缩放\n模型: %s", mk.c_str());
                }
                ImGui::EndGroup();

                ImGui::SameLine();
                ImGui::BeginGroup();
                ImGui::TextDisabled("模型: %s", mk.c_str());
                if (isUnit) {
                    ImGui::SetNextItemWidth(120);
                    ImGui::Combo("动画动作", &s_prevAnimIdx, s_animNames, 5);
                }
                ImGui::Checkbox("自动旋转", &st.modelPreviewAutoRotate);
                ImGui::SetNextItemWidth(120);
                ImGui::SliderFloat("缩放", &st.modelPreviewZoom, 0.7f, 1.6f, "%.2f");
                if (!hex.empty()) ImGui::TextDisabled("染色: %s", hex.c_str());
                ImGui::EndGroup();
            }
        }

        if (isAbility) {
            ImGui::TextWrapped("在 3D 视口中实时预览该技能的作用范围圈、最大射程环与技能特效（白色/彩色圈为 AoE 范围，镜头中心大圈为最大射程环，超出射程时变红）。");
            ImGui::Checkbox("在 3D 视口显示技能范围圈与射程预览", &g_showObjAbilityPreview);
            auto vv = st.project.objectDb.resolveField(rec.id, "vfx_kind");
            const std::string vfx = (std::get_if<std::string>(&vv)) ? *std::get_if<std::string>(&vv) : "";
            ImGui::TextDisabled("当前特效 vfx_kind: %s", vfx.empty() ? "(未选择)" : vfx.c_str());
            if (ImGui::Button("▶ 在光标处试放特效")) {
                Vec2 pos = st.lastCursorHit ? st.lastCursorWorld : Vec2{st.camera.target.x, st.camera.target.z};
                PlayAbilityPreviewAt(st, rec.id, pos);
            }
            ImGui::SameLine();
            if (ImGui::Button("在选中单位处试放")) {
                const auto& ups = st.project.terrain.unitPlacements();
                if (st.selectedPlacedUnitIdx >= 0 && st.selectedPlacedUnitIdx < static_cast<int>(ups.size())) {
                    const auto& up = ups[static_cast<std::size_t>(st.selectedPlacedUnitIdx)];
                    PlayAbilityPreviewAt(st, rec.id, Vec2{up.x, up.y});
                } else {
                    st.statusBanner = "请先在 3D 视口选中一个预摆场景单位";
                }
            }
        }
        ImGui::Separator();
    }
}

} // namespace

void DrawObjectEditorWindow(EditorState& st) {
    // Reset every frame first so closing/collapsing the window or switching tabs never leaks the reticle.
    st.renderOpts.showAbilityReticle = false;
    if (!ImGui::Begin(kWinObjectDB)) {
        ImGui::End();
        return;
    }

    struct KindTab { const char* key; const char* label; };
    const KindTab tabs[] = {
        {"unit", "单位"}, {"ability", "技能"}, {"buff", "状态"},
        {"item", "物品"}, {"set", "套装"}, {"enchant", "附魔"},
        {"talent", "天赋"}, {"loot_table", "掉落表"}, {"upgrade", "科技"},
        {"doodad", "装饰物"}, {"destructible", "可破坏物"},
        {"projectile", "投射物"}, {"sound", "音效"},
        {"mount", "坐骑"}, {"faction", "声望阵营"}, {"glyph", "雕文"}, {"rune", "符文"},
        {"region", "区域"}, {"camera", "镜头"}
    };
    constexpr int kTabCount = 19;
    for (int i = 0; i < kTabCount; ++i) {
        if (i > 0 && i != 7 && i != 13) ImGui::SameLine();
        bool active = (st.objFilterKind == tabs[i].key);
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.52f, 0.85f, 1.0f));
        if (ImGui::Button(tabs[i].label)) {
            st.objFilterKind = tabs[i].key;
            auto list = st.project.objectDb.listByKind(st.objFilterKind);
            if (!list.empty()) {
                st.selectedObjId = list.front()->id;
                std::strncpy(st.objRenameBuf, st.selectedObjId.c_str(), sizeof(st.objRenameBuf) - 1);
            }
        }
        if (active) ImGui::PopStyleColor();
    }
    ImGui::SameLine(0.0f, 10.0f);
    std::string loc = st.project.objectDb.stringTable().activeLocale();
    if (ImGui::Button((std::string("语言: ") + (loc == "zh-CN" ? "中文" : "English")).c_str())) {
        st.project.objectDb.stringTable().setLocale(loc == "zh-CN" ? "en-US" : "zh-CN");
    }
    ImGui::SameLine();
    ImGui::Checkbox("原始数据 (Ctrl+Shift+D)", &st.showObjRawData);
    HelpTooltip("以表格查看该对象全部字段的最终解析值、覆盖标记与类型；只读排查视图");
    if (st.objFilterKind == "unit" || st.objFilterKind == "buff" || st.objFilterKind == "talent" || st.objFilterKind == "item" ||
        st.objFilterKind == "set" || st.objFilterKind == "enchant" || st.objFilterKind == "loot_table" ||
        st.objFilterKind == "mount" || st.objFilterKind == "faction" ||
        st.objFilterKind == "glyph" || st.objFilterKind == "rune") {
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.48f, 0.34f, 1.0f));
        if (ImGui::SmallButton("🎨 在可视化编辑器中打开")) {
            st.showVisualSystemsWindow = true;
            if (st.objFilterKind == "unit") {
                st.visAiSelectedUnitId = st.selectedObjId;
                st.requestedVisualSystemTab = 8;
            } else if (st.objFilterKind == "buff") {
                st.visSelectedBuffId = st.selectedObjId;
                st.requestedVisualSystemTab = 9;
            } else if (st.objFilterKind == "talent") {
                st.visSelectedTalentId = st.selectedObjId;
                st.requestedVisualSystemTab = 0;
            } else if (st.objFilterKind == "item") {
                st.visSelectedItemId = st.selectedObjId;
                st.requestedVisualSystemTab = 1;
            } else if (st.objFilterKind == "set") {
                st.visSelectedSetId = st.selectedObjId;
                st.requestedVisualSystemTab = 2;
            } else if (st.objFilterKind == "enchant") {
                st.visSelectedEnchantId = st.selectedObjId;
                st.requestedVisualSystemTab = 2;
            } else if (st.objFilterKind == "loot_table") {
                st.visSelectedLootId = st.selectedObjId;
                st.requestedVisualSystemTab = 3;
            } else if (st.objFilterKind == "mount") {
                st.visSelectedMountId = st.selectedObjId;
                st.requestedVisualSystemTab = 4;
            } else if (st.objFilterKind == "faction") {
                st.visSelectedFactionId = st.selectedObjId;
                st.requestedVisualSystemTab = 5;
            } else if (st.objFilterKind == "glyph") {
                st.visSelectedGlyphId = st.selectedObjId;
                st.requestedVisualSystemTab = 6;
            } else if (st.objFilterKind == "rune") {
                st.visSelectedRuneId = st.selectedObjId;
                st.requestedVisualSystemTab = 7;
            }
            ImGui::SetWindowFocus(kWinVisualSystems);
        }
        ImGui::PopStyleColor();
        HelpTooltip("切换到图形化/卡片化可视化编辑视图，并自动定位到当前选中的对象");
    }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
        ImGui::GetIO().KeyCtrl && ImGui::GetIO().KeyShift && ImGui::IsKeyPressed(ImGuiKey_D)) {
        st.showObjRawData = !st.showObjRawData;
    }
    ImGui::Separator();

    // Left Pane: Searchable Object Tree + Context Menu + Drag-Drop Source
    ImGui::BeginChild("ObjTree", ImVec2(225, 0), true);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##ObjSearch", "搜索名称或 ID...", st.objSearchBuf, sizeof(st.objSearchBuf));
    HelpTooltip("实时过滤当前页签下的原型与自定义物体");
    ImGui::Separator();

    auto objs = st.project.objectDb.listByKind(st.objFilterKind);
    auto editorSortKey = [&](const ObjectRecord* rec) {
        if (auto it = rec->deltas.find("sort_key"); it != rec->deltas.end()) {
            if (const auto* s = std::get_if<std::string>(&it->second)) return *s;
        }
        return std::string{};
    };
    // Non-empty sort keys come first (ascending); objects without a key keep database order.
    std::stable_sort(objs.begin(), objs.end(), [&](const ObjectRecord* a, const ObjectRecord* b) {
        const std::string ka = editorSortKey(a), kb = editorSortKey(b);
        if (ka.empty() != kb.empty()) return !ka.empty(); // keyed objects first
        if (ka.empty()) return false;                      // both unkeyed: keep stable order
        return ka < kb;
    });
    int visibleCount = 0;
    for (const auto* rec : objs) {
        std::string nameKey;
        auto nv = st.project.objectDb.resolveField(rec->id, "name_key");
        if (auto* s = std::get_if<std::string>(&nv)) nameKey = *s;
        std::string disp = st.project.objectDb.stringTable().lookup(nameKey);
        if (!ContainsCaseInsensitive(disp, st.objSearchBuf) && !ContainsCaseInsensitive(rec->id, st.objSearchBuf)) continue;
        ++visibleCount;

        std::string suffix;
        if (auto sit = rec->deltas.find("editor_suffix"); sit != rec->deltas.end()) {
            if (const auto* s = std::get_if<std::string>(&sit->second)) suffix = *s;
        }
        bool selected = (rec->id == st.selectedObjId);
        std::string kindPrefix = rec->readOnly ? "[原型] " : "[自定义] ";
        if (rec->kind == "buff") {
            const auto hv = st.project.objectDb.resolveField(rec->id, "is_harmful");
            const bool harm = std::get_if<bool>(&hv) ? *std::get_if<bool>(&hv) : true;
            kindPrefix += harm ? "[减益] " : "[增益] ";
        }
        std::string label = kindPrefix + disp +
                            (suffix.empty() ? "" : (" " + suffix)) + "##" + rec->id;
        if (ImGui::Selectable(label.c_str(), selected)) {
            st.selectedObjId = rec->id;
            std::strncpy(st.objRenameBuf, rec->id.c_str(), sizeof(st.objRenameBuf) - 1);
        }
        HelpTooltip(("ID: " + rec->id + (rec->baseId.empty() ? "" : ("\n基类: " + rec->baseId))).c_str());
        const std::string recId = rec->id;
        const std::string recKind = rec->kind;

        // Drag unit or doodad from ObjectDB straight onto 3D viewport!
        if (rec->kind == "unit" && ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload("WCE_UNIT_PROTO", rec->id.c_str(), rec->id.size() + 1);
            ImGui::Text("拖放到视口摆放单位: %s", disp.c_str());
            ImGui::EndDragDropSource();
        } else if (rec->kind == "doodad" && ImGui::BeginDragDropSource()) {
            // Send the full ObjectDB record id so viewport placement can resolve prototype defaults.
            ImGui::SetDragDropPayload("WCE_ASSET_DOODAD", rec->id.c_str(), rec->id.size() + 1);
            auto mkV = st.project.objectDb.resolveField(rec->id, "model_kind");
            std::string mk = std::get_if<std::string>(&mkV) ? *std::get_if<std::string>(&mkV) : "pine_tree";
            ImGui::Text("拖放到视口摆放装饰物: %s (%s)", disp.c_str(), mk.c_str());
            ImGui::EndDragDropSource();
        } else if (rec->kind == "destructible" && ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload("WCE_DESTRUCTIBLE_PROTO", rec->id.c_str(), rec->id.size() + 1);
            ImGui::Text("拖放到视口摆放可破坏物: %s", disp.c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginPopupContextItem()) {
            if (ImGui::MenuItem("以此项为基类快速派生")) {
                std::string baseId = rec->id;
                std::string newId = MakeUniqueObjectCopyId(st.project.objectDb, baseId);
                std::string err;
                if (st.project.objectDb.createDerived(newId, baseId, &err)) {
                    st.selectedObjId = newId;
                    std::strncpy(st.objRenameBuf, newId.c_str(), sizeof(st.objRenameBuf) - 1);
                    st.objStatusMsg = "已派生新物体: " + newId;
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "派生新物体 " + newId,
                        [&st, newId, baseId]() { st.project.objectDb.createDerived(newId, baseId); st.selectedObjId = newId; st.projectDirty = true; },
                        [&st, newId]() { st.project.objectDb.deleteObject(newId, true); st.projectDirty = true; }
                    ));
                    st.projectDirty = true;
                } else {
                    st.objStatusMsg = "派生失败: " + err;
                }
            }
            if (recKind == "unit" && ImGui::MenuItem("设为当前摆放单位笔刷")) {
                st.placeUnitProto = recId;
                st.activeTool = ViewportTool::PlaceUnit;
            }
            if (recKind == "doodad" && ImGui::MenuItem("设为当前摆放装饰物笔刷")) {
                auto mkV = st.project.objectDb.resolveField(recId, "model_kind");
                auto scDef = st.project.objectDb.resolveField(recId, "default_scale");
                auto scMin = st.project.objectDb.resolveField(recId, "min_scale");
                auto scMax = st.project.objectDb.resolveField(recId, "max_scale");
                auto rYaw  = st.project.objectDb.resolveField(recId, "random_yaw");
                st.placeDoodadProto = recId;
                st.placeDoodadKind = std::get_if<std::string>(&mkV) ? *std::get_if<std::string>(&mkV) : "pine_tree";
                if (auto* d = std::get_if<double>(&scDef)) st.doodadDefaultScale = static_cast<float>(*d);
                if (auto* d = std::get_if<double>(&scMin)) st.doodadScaleMin = static_cast<float>(*d);
                if (auto* d = std::get_if<double>(&scMax)) st.doodadScaleMax = static_cast<float>(*d);
                if (auto* b = std::get_if<bool>(&rYaw)) st.doodadRandomYaw = *b;
                st.activeTool = ViewportTool::PlaceDoodad;
            }
            if (recKind == "destructible" && ImGui::MenuItem("设为当前摆放可破坏物笔刷")) {
                st.placeDestructibleProto = recId;
                st.activeTool = ViewportTool::PlaceDestructible;
            }
            if (recKind == "sound" && ImGui::MenuItem("▶ 试听音效")) {
                auto clipV = st.project.objectDb.resolveField(recId, "clip_id");
                auto volV = st.project.objectDb.resolveField(recId, "volume");
                std::string clip = std::get_if<std::string>(&clipV) ? *std::get_if<std::string>(&clipV) : "sfx.click";
                float vol = std::get_if<double>(&volV) ? static_cast<float>(*std::get_if<double>(&volV)) : 0.85f;
                st.audio.playSfx(clip, std::clamp(vol, 0.05f, 1.5f));
            }
            // Keep the mutating copy action last: inserting into the object map may invalidate rec.
            if (ImGui::MenuItem("精确复制为独立对象（烘焙全部字段）")) {
                const std::string sourceId = rec->id;
                std::string newId = MakeUniqueObjectCopyId(st.project.objectDb, sourceId);
                if (st.project.objectDb.createCopy(newId, sourceId)) {
                    st.selectedObjId = newId;
                    st.objStatusMsg = "已精确复制: " + newId;
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "精确复制物体 " + newId,
                        [&st, newId, sourceId]() { st.project.objectDb.createCopy(newId, sourceId); st.selectedObjId = newId; st.projectDirty = true; },
                        [&st, newId]() { st.project.objectDb.deleteObject(newId, true); st.projectDirty = true; }
                    ));
                    st.projectDirty = true;
                } else {
                    st.objStatusMsg = "复制失败: ID 已存在";
                }
            }
            ImGui::EndPopup();
        }
    }
    if (visibleCount == 0) ImGui::TextDisabled("无匹配物体");

    ImGui::Separator();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##NewDerived", "新派生 ID...", st.newDerivedIdBuf, sizeof(st.newDerivedIdBuf));
    if (ImGui::Button("+ 基于选中项派生", ImVec2(-1, 0))) {
        std::string err;
        std::string newId = st.newDerivedIdBuf;
        std::string baseId = st.selectedObjId;
        if (st.project.objectDb.createDerived(newId, baseId, &err)) {
            st.selectedObjId = newId;
            st.objStatusMsg = "已派生新物体: " + newId;
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                "派生新物体 " + newId,
                [&st, newId, baseId]() { st.project.objectDb.createDerived(newId, baseId); st.selectedObjId = newId; st.projectDirty = true; },
                [&st, newId]() { st.project.objectDb.deleteObject(newId, true); st.projectDirty = true; }
            ));
            st.projectDirty = true;
        } else {
            st.objStatusMsg = "创建失败: " + err;
        }
    }
    if (ImGui::Button("精确复制选中项（独立对象）", ImVec2(-1, 0))) {
        std::string sourceId = st.selectedObjId;
        std::string newId = MakeUniqueObjectCopyId(st.project.objectDb, sourceId);
        std::string err;
        if (st.project.objectDb.createCopy(newId, sourceId, &err)) {
            st.selectedObjId = newId;
            st.objStatusMsg = "已精确复制为独立对象: " + newId;
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                "精确复制物体 " + newId,
                [&st, newId, sourceId]() { st.project.objectDb.createCopy(newId, sourceId); st.selectedObjId = newId; st.projectDirty = true; },
                [&st, newId]() { st.project.objectDb.deleteObject(newId, true); st.projectDirty = true; }
            ));
            st.projectDirty = true;
        } else {
            st.objStatusMsg = "精确复制失败: " + err;
        }
    }
    if (ImGui::Button("删除选中项（含引用校验）", ImVec2(-1, 0))) {
        std::vector<ReferenceHit> refs;
        std::string targetId = st.selectedObjId;
        if (const auto* existing = st.project.objectDb.find(targetId); existing && !existing->readOnly) {
            refs = st.project.objectDb.findReferencesTo(targetId);
            const std::string mapRef = FirstMapObjectReference(st, targetId);
            if (!refs.empty()) {
                st.objStatusMsg = std::format("禁止删除！被 {} 的字段 {} 引用", refs.front().sourceObjectId, refs.front().fieldKey);
            } else if (!mapRef.empty()) {
                st.objStatusMsg = "禁止删除！仍被地图数据引用: " + mapRef;
            } else {
                ObjectRecord backup = *existing;
                std::vector<std::string> childIds;
                for (const auto* child : st.project.objectDb.childrenOf(targetId)) {
                    if (child) childIds.push_back(child->id);
                }
                st.requestConfirm("删除物编对象确认", "确认删除自定义对象 " + targetId + "？（支持 Ctrl+Z 撤销）", [&st, targetId, backup, childIds]() {
                    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                        "删除物编对象 " + targetId,
                        [&st, targetId]() {
                            if (!st.project.objectDb.deleteObject(targetId, true)) {
                                st.objStatusMsg = "删除失败: 对象不存在或为只读原型";
                                return;
                            }
                            auto rem = st.project.objectDb.listByKind(st.objFilterKind);
                            st.selectedObjId = rem.empty() ? "" : rem.front()->id;
                            st.projectDirty = true;
                        },
                        [&st, backup, childIds]() {
                            std::string err;
                            if (!st.project.objectDb.restoreRecord(backup, &err)) {
                                st.objStatusMsg = "撤销删除失败: " + err;
                                return;
                            }
                            for (const auto& cid : childIds) {
                                if (ObjectRecord* child = st.project.objectDb.find(cid)) child->baseId = backup.id;
                            }
                            st.selectedObjId = backup.id;
                            std::strncpy(st.objRenameBuf, backup.id.c_str(), sizeof(st.objRenameBuf) - 1);
                            st.projectDirty = true;
                        }
                    ));
                });
            }
        } else {
            st.objStatusMsg = "内置只读原型不可删除。";
        }
    }
    if (!st.objStatusMsg.empty()) ImGui::TextWrapped("%s", st.objStatusMsg.c_str());
    ImGui::EndChild();

    ImGui::SameLine();

    // Right Pane: Icon/Model Preview + Toolbar + Category-Grouped Schema Table
    ImGui::BeginChild("ObjProps", ImVec2(0, 0), true);
    if (const auto* rec = st.project.objectDb.find(st.selectedObjId)) {
        // Icon / Portrait Preview Header
        uint64_t previewTex = 0;
        if (rec->kind == "unit") {
            auto iconV = st.project.objectDb.resolveField(rec->id, "art_icon");
            std::string icon = std::get_if<std::string>(&iconV) ? *std::get_if<std::string>(&iconV) : "";
            if (!icon.empty()) previewTex = st.renderer.getHdUiTexture(icon);
            if (!previewTex) {
                auto mkV = st.project.objectDb.resolveField(rec->id, "model_kind");
                std::string mk = std::get_if<std::string>(&mkV) ? *std::get_if<std::string>(&mkV) : "footman";
                previewTex = st.renderer.getHdPortraitTexture(mk);
            }
        } else if (rec->kind == "ability") {
            previewTex = st.renderer.getHdAbilityIconTexture(rec->id);
        } else if (rec->kind == "buff") {
            auto iconV = st.project.objectDb.resolveField(rec->id, "art_icon");
            std::string icon = std::get_if<std::string>(&iconV) ? *std::get_if<std::string>(&iconV) : "";
            if (!icon.empty()) previewTex = st.renderer.getHdUiTexture(icon);
        } else if (rec->kind == "item") {
            previewTex = st.renderer.getHdItemIconTexture(rec->id);
        } else if (rec->kind == "doodad" || rec->kind == "destructible" || rec->kind == "projectile") {
            auto mkV = st.project.objectDb.resolveField(rec->id, "model_kind");
            std::string mk = std::get_if<std::string>(&mkV) ? *std::get_if<std::string>(&mkV) : "";
            if (!mk.empty()) {
                previewTex = st.renderer.getHdUiTexture("previews/thumbs/" + mk + ".png");
                if (!previewTex) previewTex = st.renderer.getHdPortraitTexture(mk);
            }
        }
        if (previewTex) {
            const ImVec2 ip0 = ImGui::GetCursorScreenPos();
            ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(previewTex)), ImVec2(46, 46));
            if (rec->kind == "buff") {
                const auto hv = st.project.objectDb.resolveField(rec->id, "is_harmful");
                const bool harm = std::get_if<bool>(&hv) ? *std::get_if<bool>(&hv) : true;
                const auto dv = st.project.objectDb.resolveField(rec->id, "dispel_type");
                const std::string dispel = std::get_if<std::string>(&dv) ? *std::get_if<std::string>(&dv) : "magic";
                ImU32 bCol = harm
                    ? (dispel == "magic" ? IM_COL32(72, 146, 255, 255) : dispel == "curse" ? IM_COL32(178, 82, 236, 255)
                       : dispel == "disease" ? IM_COL32(196, 136, 66, 255) : dispel == "poison" ? IM_COL32(98, 214, 96, 255)
                       : IM_COL32(168, 168, 176, 255))
                    : IM_COL32(214, 172, 78, 255);
                ImGui::GetWindowDrawList()->AddRect(ip0, {ip0.x + 46.0f, ip0.y + 46.0f}, bCol, 3.0f, 0, 2.0f);
            }
            ImGui::SameLine();
        }
        ImGui::BeginGroup();
        ImGui::Text("键名: %s | 基类: %s | %s",
                    rec->id.c_str(),
                    rec->baseId.empty() ? "<根原型>" : rec->baseId.c_str(),
                    rec->readOnly ? "只读内置原型" : "可编辑差分");
        const auto mapRefs = CollectMapObjectReferences(st, rec->id);
        int refTotal = 0;
        for (const auto& [label, n] : mapRefs) refTotal += n;
        if (ImGui::TreeNodeEx(std::format("地图引用 ({} 处)##ObjRefs", refTotal).c_str())) {
            if (mapRefs.empty()) {
                ImGui::TextDisabled("当前地图没有引用此对象");
            } else {
                for (const auto& [label, n] : mapRefs) {
                    ImGui::TextDisabled("• %s ×%d", label.c_str(), n);
                }
            }
            ImGui::TreePop();
        }
        ImGui::Checkbox("仅显示已修改字段", &st.objOnlyModified);
        HelpTooltip("只显示相对于基类发生覆写 (Delta) 的字段");
        if (rec->kind == "ability") {
            ImGui::SameLine();
            ImGui::Checkbox("按法术机制筛选 Data 字段", &st.objAbilityDataFilter);
            HelpTooltip("只显示当前 spell_effect 实际会读取的字段（自定义机制不隐藏）");
            if (st.objAbilityDataFilter) {
                auto effVal = st.project.objectDb.resolveField(rec->id, "spell_effect");
                std::string eff = std::get_if<std::string>(&effVal) ? *std::get_if<std::string>(&effVal) : "";
                ImGui::TextColored({0.55f, 0.80f, 1.0f, 1.0f}, "法术机制: %s (%s)",
                                   std::string(AbilityEffectLabel(eff)).c_str(), eff.c_str());
                ImGui::TextDisabled("%s", std::string(AbilityEffectHelp(eff)).c_str());
            }
        }
        if (rec->kind == "doodad") {
            ImGui::SameLine();
            if (ImGui::SmallButton("设为装饰物笔刷")) {
                auto mkV = st.project.objectDb.resolveField(rec->id, "model_kind");
                auto scDef = st.project.objectDb.resolveField(rec->id, "default_scale");
                auto scMin = st.project.objectDb.resolveField(rec->id, "min_scale");
                auto scMax = st.project.objectDb.resolveField(rec->id, "max_scale");
                auto rYaw  = st.project.objectDb.resolveField(rec->id, "random_yaw");
                st.placeDoodadProto = rec->id;
                st.placeDoodadKind = std::get_if<std::string>(&mkV) ? *std::get_if<std::string>(&mkV) : "pine_tree";
                if (auto* d = std::get_if<double>(&scDef)) st.doodadDefaultScale = static_cast<float>(*d);
                if (auto* d = std::get_if<double>(&scMin)) st.doodadScaleMin = static_cast<float>(*d);
                if (auto* d = std::get_if<double>(&scMax)) st.doodadScaleMax = static_cast<float>(*d);
                if (auto* b = std::get_if<bool>(&rYaw)) st.doodadRandomYaw = *b;
                st.activeTool = ViewportTool::PlaceDoodad;
            }
            HelpTooltip("将此装饰物原型的模型、缩放范围和随机朝向同步到场景摆放笔刷");
        } else if (rec->kind == "destructible") {
            ImGui::SameLine();
            if (ImGui::SmallButton("设为可破坏物笔刷")) {
                st.placeDestructibleProto = rec->id;
                st.activeTool = ViewportTool::PlaceDestructible;
            }
            HelpTooltip("切换到[摆放可破坏物]工具并选中此原型，可在 3D 视口直接点击摆放城门/宝箱/古树");
        } else if (rec->kind == "sound") {
            ImGui::SameLine();
            if (ImGui::SmallButton("▶ 试听音效")) {
                auto clipV = st.project.objectDb.resolveField(rec->id, "clip_id");
                auto volV = st.project.objectDb.resolveField(rec->id, "volume");
                std::string clip = std::get_if<std::string>(&clipV) ? *std::get_if<std::string>(&clipV) : "sfx.click";
                float vol = std::get_if<double>(&volV) ? static_cast<float>(*std::get_if<double>(&volV)) : 0.85f;
                st.audio.playSfx(clip, std::clamp(vol, 0.05f, 1.5f));
            }
            HelpTooltip("按当前配置的 clip_id 与 volume 立即在编辑器内试听");
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("复制字段")) {
            st.objFieldClipboard = rec->deltas;
            st.objFieldClipboardKind = rec->kind;
            st.objStatusMsg = std::format("已复制 {} 个覆写字段", rec->deltas.size());
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(rec->readOnly || st.objFieldClipboard.empty() || st.objFieldClipboardKind != rec->kind);
        if (ImGui::SmallButton("粘贴字段")) {
            auto oldDeltas = rec->deltas;
            auto newDeltas = st.objFieldClipboard;
            std::string oid = rec->id;
            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                "粘贴物编字段 " + oid,
                [&st, oid, newDeltas]() { for (const auto& [k, v] : newDeltas) st.project.objectDb.setField(oid, k, v); st.projectDirty = true; },
                [&st, oid, oldDeltas]() { st.project.objectDb.resetAllFields(oid); for (const auto& [k, v] : oldDeltas) st.project.objectDb.setField(oid, k, v); st.projectDirty = true; }
            ));
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(rec->readOnly || rec->deltas.empty());
        if (ImGui::SmallButton("重置全部字段")) {
            auto oldDeltas = rec->deltas;
            std::string oid = rec->id;
            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                "重置物体全部字段 " + oid,
                [&st, oid]() { st.project.objectDb.resetAllFields(oid); st.projectDirty = true; },
                [&st, oid, oldDeltas]() { for (const auto& [k, v] : oldDeltas) st.project.objectDb.setField(oid, k, v); st.projectDirty = true; }
            ));
        }
        ImGui::EndDisabled();
        ImGui::EndGroup();

        // Rename ID bar for custom objects
        if (!rec->readOnly) {
            ImGui::SetNextItemWidth(220);
            ImGui::InputText("##RenameObjId", st.objRenameBuf, sizeof(st.objRenameBuf));
            ImGui::SameLine();
            if (ImGui::SmallButton("重命名 ID (联动更新引用)")) {
                std::string oldId = rec->id;
                std::string newId = st.objRenameBuf;
                std::string err;
                if (st.project.objectDb.renameObject(oldId, newId, &err)) {
                    RenameMapObjectReferences(st, oldId, newId);
                    st.selectedObjId = newId;
                    rec = st.project.objectDb.find(newId);
                    st.objStatusMsg = "已重命名并联动更新引用: " + newId;
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "重命名物编 ID " + oldId + " -> " + newId,
                        [&st, oldId, newId]() { st.project.objectDb.renameObject(oldId, newId); RenameMapObjectReferences(st, oldId, newId); st.selectedObjId = newId; st.projectDirty = true; },
                        [&st, oldId, newId]() { st.project.objectDb.renameObject(newId, oldId); RenameMapObjectReferences(st, newId, oldId); st.selectedObjId = oldId; st.projectDirty = true; }
                    ));
                    st.projectDirty = true;
                } else {
                    st.objStatusMsg = "重命名失败: " + err;
                }
            }
            HelpTooltip("修改自定义对象 ID，并自动同步更新所有子类基类、物编引用与场景摆放单位");
        }
        ImGui::Separator();

        DrawObjAppearancePreviewCard(st, *rec);

        // WE-style editor metadata: suffix / sort key / hotkey. Stored as ordinary deltas
        // (unknown to the schema) so they travel with the object through export/import.
        if (ImGui::CollapsingHeader("编辑器元数据（后缀 / 排序 / 热键）##ObjMeta")) {
            auto metaField = [&](const char* label, const char* key, const char* hint) {
                std::string current;
                if (auto it = rec->deltas.find(key); it != rec->deltas.end()) {
                    if (const auto* s = std::get_if<std::string>(&it->second)) current = *s;
                }
                std::string buf = current;
                ImGui::SetNextItemWidth(240.0f);
                ImGui::BeginDisabled(rec->readOnly);
                if (InputTextStdString((std::string("##meta_") + key).c_str(), buf, ImGuiInputTextFlags_EnterReturnsTrue)) {
                    auto oldVal = rec->deltas.contains(key) ? rec->deltas.at(key) : FieldValue{std::string{}};
                    std::string oid = rec->id, fk = key, nv = buf;
                    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                        std::string("修改编辑器元数据 ") + key,
                        [&st, oid, fk, nv]() { st.project.objectDb.setField(oid, fk, nv); st.projectDirty = true; },
                        [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                    ));
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::TextDisabled("%s", label);
                HelpTooltip(hint);
            };
            metaField("编辑器后缀", "editor_suffix", "同原型多版本时显示在对象树中的后缀，例如“（冰霜）”");
            metaField("排序键", "sort_key", "对象树按此键排序；留空保持原始顺序");
            metaField("编辑器热键", "editor_hotkey", "仅编辑器内使用的快捷键提示，例如 Q/W/E");
        }
        ImGui::Separator();

        // Category-Grouped Schema Properties
        if (st.showObjRawData) {
            if (const auto* schema = st.project.objectDb.schemaForKind(rec->kind)) {
                ImGui::TextDisabled("原始数据视图：显示每个字段的最终解析值（含继承）。只读，按 Ctrl+Shift+D 返回可视化编辑。");
                if (ImGui::BeginTable("ObjRawData", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                                       ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY)) {
                    ImGui::TableSetupColumn("字段键", ImGuiTableColumnFlags_WidthFixed, 150.0f);
                    ImGui::TableSetupColumn("类型", ImGuiTableColumnFlags_WidthFixed, 64.0f);
                    ImGui::TableSetupColumn("分类", ImGuiTableColumnFlags_WidthFixed, 96.0f);
                    ImGui::TableSetupColumn("最终值");
                    ImGui::TableSetupColumn("覆盖", ImGuiTableColumnFlags_WidthFixed, 48.0f);
                    ImGui::TableHeadersRow();
                    for (const auto& sf : *schema) {
                        const bool overridden = st.project.objectDb.isFieldOverridden(rec->id, sf.key);
                        const FieldValue value = st.project.objectDb.resolveField(rec->id, sf.key);
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextUnformatted(sf.key.c_str());
                        ImGui::TableSetColumnIndex(1);
                        const char* typeName = sf.type == FieldType::Int ? "int" :
                                               sf.type == FieldType::Float ? (sf.isLeveled ? "float[]" : "float") :
                                               sf.type == FieldType::Bool ? "bool" : "string";
                        ImGui::TextDisabled("%s", typeName);
                        ImGui::TableSetColumnIndex(2);
                        ImGui::TextDisabled("%s", sf.category.c_str());
                        ImGui::TableSetColumnIndex(3);
                        ImGui::TextWrapped("%s", FieldValueToRawString(value).c_str());
                        ImGui::TableSetColumnIndex(4);
                        if (overridden) ImGui::TextColored({1.0f, 0.85f, 0.25f, 1.0f}, "是");
                        else ImGui::TextDisabled("-");
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::Spacing();
            if (ImGui::CollapsingHeader(std::format("本对象原始覆盖项 ({} 个)", rec->deltas.size()).c_str())) {
                if (ImGui::BeginTable("ObjRawDeltas", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
                    ImGui::TableSetupColumn("键", ImGuiTableColumnFlags_WidthFixed, 180.0f);
                    ImGui::TableSetupColumn("原始值");
                    ImGui::TableHeadersRow();
                    for (const auto& [key, value] : rec->deltas) {
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextUnformatted(key.c_str());
                        ImGui::TableSetColumnIndex(1);
                        ImGui::TextWrapped("%s", FieldValueToRawString(value).c_str());
                    }
                    ImGui::EndTable();
                }
            }
        } else if (const auto* schema = st.project.objectDb.schemaForKind(rec->kind)) {
            if (rec->kind == "ability") {
                auto effVal = st.project.objectDb.resolveField(rec->id, "spell_effect");
                std::string eff = std::get_if<std::string>(&effVal) ? *std::get_if<std::string>(&effVal) : "";
                if (ImGui::CollapsingHeader("法术机制参数 (专属)", ImGuiTreeNodeFlags_DefaultOpen)) {
                    DrawAbilityMechanicPanel(st, *rec, eff);
                    ImGui::Spacing();
                }
            }
            ImGui::SetNextItemWidth(300);
            ImGui::InputTextWithHint("##objFieldSearch", "搜索字段键 / 分类...", st.objFieldSearchBuf, sizeof(st.objFieldSearchBuf));
            ImGui::SameLine();
            ImGui::TextDisabled("共 %zu 个字段", schema->size());
            std::vector<std::string> catOrder;
            std::unordered_map<std::string, std::vector<const SchemaField*>> byCat;
            std::string abilityEffect;
            if (rec->kind == "ability" && st.objAbilityDataFilter) {
                auto effVal = st.project.objectDb.resolveField(rec->id, "spell_effect");
                abilityEffect = std::get_if<std::string>(&effVal) ? *std::get_if<std::string>(&effVal) : "";
            }
            for (const auto& sf : *schema) {
                bool overridden = st.project.objectDb.isFieldOverridden(rec->id, sf.key);
                if (st.objOnlyModified && !overridden) continue;
                if (!abilityEffect.empty() && !AbilityFieldRelevant(abilityEffect, sf.key)) continue;
                if (st.objFieldSearchBuf[0] != '\0' &&
                    !ContainsCaseInsensitive(sf.key, st.objFieldSearchBuf) &&
                    !ContainsCaseInsensitive(sf.category, st.objFieldSearchBuf)) continue;
                if (!byCat.contains(sf.category)) catOrder.push_back(sf.category);
                byCat[sf.category].push_back(&sf);
            }

            ImGui::BeginChild("ObjFieldsScroll", ImVec2(0, rec->kind == "ability" ? -34.0f : 0.0f), false);
            if (catOrder.empty()) {
                ImGui::TextDisabled("当前筛选条件下没有可显示的字段（检查字段搜索词，或取消“仅显示已修改字段”）");
            }
            for (const auto& cat : catOrder) {
                if (!ImGui::CollapsingHeader(std::format("{} ({})##cat", cat, byCat[cat].size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) continue;
                if (ImGui::BeginTable(("Tbl_" + cat).c_str(), 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable)) {
                    ImGui::TableSetupColumn("字段键", ImGuiTableColumnFlags_WidthFixed, 138.0f);
                    ImGui::TableSetupColumn("数值 / 引用选择器");
                    ImGui::TableSetupColumn("状态", ImGuiTableColumnFlags_WidthFixed, 66.0f);

                    for (const auto* sfPtr : byCat[cat]) {
                        const auto& sf = *sfPtr;
                        bool overridden = st.project.objectDb.isFieldOverridden(rec->id, sf.key);
                        FieldValue val = st.project.objectDb.resolveField(rec->id, sf.key);

                        ImGui::TableNextRow();
                        ImGui::PushID(sf.key.c_str());
                        ImGui::TableSetColumnIndex(0);
                        if (overridden && !rec->readOnly) ImGui::TextColored({1.0f, 0.85f, 0.25f, 1.0f}, "%s*", sf.key.c_str());
                        else ImGui::TextDisabled("%s", sf.key.c_str());
                        std::string tip = std::format("分类: {}\n字段: {}\n引用类型: {}",
                                                      sf.category, sf.key, sf.refType.empty() ? "无" : sf.refType);
                        if (sf.minVal || sf.maxVal) {
                            tip += std::format("\n允许范围: [{}, {}]",
                                               sf.minVal ? std::format("{:.2f}", *sf.minVal) : "-inf",
                                               sf.maxVal ? std::format("{:.2f}", *sf.maxVal) : "+inf");
                        }
                        HelpTooltip(tip.c_str());

                        ImGui::TableSetColumnIndex(1);
                        ImGui::BeginDisabled(rec->readOnly);
                        if (sf.isLeveled) {
                            auto arr = std::get_if<std::vector<double>>(&val) ? *std::get_if<std::vector<double>>(&val) : std::vector<double>{};
                            if (arr.empty()) arr.push_back(0.0);
                            for (std::size_t li = 0; li < arr.size(); ++li) {
                                if (li % 4 != 0) ImGui::SameLine();
                                float lv = static_cast<float>(arr[li]);
                                ImGui::PushID(static_cast<int>(li));
                                ImGui::SetNextItemWidth(84.0f);
                                if (ImGui::InputFloat(std::format("L{}##lv", li + 1).c_str(), &lv, 0.0f, 0.0f, "%.2f",
                                                      ImGuiInputTextFlags_EnterReturnsTrue)) {
                                    double nv = static_cast<double>(lv);
                                    if (sf.minVal) nv = std::max(nv, *sf.minVal);
                                    if (sf.maxVal) nv = std::min(nv, *sf.maxVal);
                                    auto newArr = arr;
                                    newArr[li] = nv;
                                    auto oldVal = val; std::string oid = rec->id, fk = sf.key;
                                    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                        std::format("修改 {} 第{}级", fk, li + 1),
                                        [&st, oid, fk, newArr]() { st.project.objectDb.setField(oid, fk, newArr); st.projectDirty = true; },
                                        [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                    ));
                                }
                                ImGui::PopID();
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("等差")) {
                                auto filled = ObjectDatabase::FillArithmetic(st.batchStartVal, st.batchStepOrFactor, st.batchLevels);
                                auto oldVal = val; std::string oid = rec->id, fk = sf.key;
                                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                    "等差填充 " + fk,
                                    [&st, oid, fk, filled]() { st.project.objectDb.setField(oid, fk, filled); st.projectDirty = true; },
                                    [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                ));
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("等比")) {
                                auto filled = ObjectDatabase::FillGeometric(st.batchStartVal, std::max(0.1f, st.batchStepOrFactor), st.batchLevels);
                                auto oldVal = val; std::string oid = rec->id, fk = sf.key;
                                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                    "等比填充 " + fk,
                                    [&st, oid, fk, filled]() { st.project.objectDb.setField(oid, fk, filled); st.projectDirty = true; },
                                    [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                ));
                            }
                        } else if (sf.type == FieldType::Float) {
                            float fv = static_cast<float>(std::get_if<double>(&val) ? *std::get_if<double>(&val) : 0.0);
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::InputFloat("##fv", &fv, 0.0f, 0.0f, "%.2f")) {
                                double nv = static_cast<double>(fv);
                                if (sf.minVal) nv = std::max(nv, *sf.minVal);
                                if (sf.maxVal) nv = std::min(nv, *sf.maxVal);
                                auto oldVal = val; std::string oid = rec->id, fk = sf.key;
                                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                    "修改字段 " + fk,
                                    [&st, oid, fk, nv]() { st.project.objectDb.setField(oid, fk, nv); st.projectDirty = true; },
                                    [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                ));
                            }
                        } else if (sf.type == FieldType::Int) {
                            int iv = static_cast<int>(std::get_if<int64_t>(&val) ? *std::get_if<int64_t>(&val) : 0);
                            ImGui::SetNextItemWidth(-1);
                            if (ImGui::InputInt("##iv", &iv, 1, 10)) {
                                int64_t nv = static_cast<int64_t>(iv);
                                if (sf.minVal) nv = std::max(nv, static_cast<int64_t>(std::ceil(*sf.minVal)));
                                if (sf.maxVal) nv = std::min(nv, static_cast<int64_t>(std::floor(*sf.maxVal)));
                                auto oldVal = val; std::string oid = rec->id, fk = sf.key;
                                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                    "修改字段 " + fk,
                                    [&st, oid, fk, nv]() { st.project.objectDb.setField(oid, fk, nv); st.projectDirty = true; },
                                    [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                ));
                            }
                        } else if (sf.type == FieldType::Bool) {
                            bool bv = std::get_if<bool>(&val) ? *std::get_if<bool>(&val) : false;
                            if (ImGui::Checkbox("##bv", &bv)) {
                                auto oldVal = val; std::string oid = rec->id, fk = sf.key;
                                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                    "切换字段 " + fk,
                                    [&st, oid, fk, bv]() { st.project.objectDb.setField(oid, fk, bv); st.projectDirty = true; },
                                    [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                ));
                            }
                        } else if (sf.type == FieldType::String) {
                            std::string sv = std::get_if<std::string>(&val) ? *std::get_if<std::string>(&val) : "";
                            if (sf.key == "color_hex") {
                                Color4 cc = ObjectDatabase::ParseHexColor(sv);
                                float rgb[3] = {cc.r, cc.g, cc.b};
                                const std::string editKey = rec->id + "|" + sf.key;
                                ImGui::SetNextItemWidth(-1);
                                const bool colChanged = ImGui::ColorEdit3("##colhex", rgb);
                                if (ImGui::IsItemActivated() && !st.objColorEditActive) {
                                    st.objColorEditActive = true;
                                    st.objColorEditKey = editKey;
                                    st.objColorEditBefore = sv;
                                }
                                if (colChanged) {
                                    std::string nv = FormatHexColor(rgb);
                                    st.project.objectDb.setField(rec->id, sf.key, nv);
                                    st.projectDirty = true;
                                }
                                if (ImGui::IsItemDeactivatedAfterEdit() && st.objColorEditActive && st.objColorEditKey == editKey) {
                                    st.objColorEditActive = false;
                                    const std::string afterHex = FormatHexColor(rgb);
                                    const std::string beforeHex = st.objColorEditBefore;
                                    if (afterHex != beforeHex) {
                                        std::string oid = rec->id, fk = sf.key;
                                        st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                                            "修改颜色字段 " + fk,
                                            [&st, oid, fk, afterHex]() { st.project.objectDb.setField(oid, fk, afterHex); st.projectDirty = true; },
                                            [&st, oid, fk, beforeHex]() { st.project.objectDb.setField(oid, fk, beforeHex); st.projectDirty = true; }
                                        ));
                                    }
                                }
                            } else if (sf.key == "art_icon") {
                                DrawIconVisualPicker(st, rec->id, "obj_art_icon", sf.key.c_str());
                            } else if (const auto* options = StringEnumOptions(sf.key); options && sf.refType.empty()) {
                                ImGui::SetNextItemWidth(-1);
                                std::string preview = sv.empty() ? "<未设置>" : sv;
                                if (ImGui::BeginCombo("##enumpick", preview.c_str())) {
                                    std::vector<std::string> opts = *options;
                                    // Data-driven extension: surface values already used by records of this kind
                                    // so new enum values authored in data files stay selectable without a code edit.
                                    for (const auto* other : st.project.objectDb.listByKind(rec->kind)) {
                                        auto ov = st.project.objectDb.resolveField(other->id, sf.key);
                                        if (const auto* os = std::get_if<std::string>(&ov)) {
                                            if (!os->empty() && std::find(opts.begin(), opts.end(), *os) == opts.end()) {
                                                opts.push_back(*os);
                                            }
                                        }
                                    }
                                    for (const auto& option : opts) {
                                        if (ImGui::Selectable(option.c_str(), option == sv)) {
                                            auto oldVal = val; std::string oid = rec->id, fk = sf.key, nv = option;
                                            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                                "修改枚举字段 " + fk,
                                                [&st, oid, fk, nv]() { st.project.objectDb.setField(oid, fk, nv); st.projectDirty = true; },
                                                [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                            ));
                                        }
                                    }
                                    ImGui::EndCombo();
                                }
                            } else if (!sf.refType.empty() || (rec->kind == "talent" && sf.key == "enhance_ability_id")) {
                                // Reference Selector Combo + Missing-Ref Highlight!
                                const std::string effRefType = (sf.refType.empty() && rec->kind == "talent" && sf.key == "enhance_ability_id") ? "ability" : sf.refType;
                                auto cands = CollectRefCandidates(st, effRefType);
                                bool isObjRef = (effRefType != "model" && effRefType != "string_key");
                                if (effRefType == "ability") {
                                    bool invalidRef = isObjRef && !sv.empty() && !st.project.objectDb.find(sv);
                                    if (invalidRef) ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.55f, 0.14f, 0.14f, 0.85f));
                                    std::string refVal = sv;
                                    if (DrawRefCombo(st, "##refpick", refVal, cands, -1.0f, "<无引用>") && refVal != sv) {
                                        auto oldVal = val; std::string oid = rec->id, fk = sf.key, nv = refVal;
                                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                            "修改引用 " + fk,
                                            [&st, oid, fk, nv]() { st.project.objectDb.setField(oid, fk, nv); st.projectDirty = true; },
                                            [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                        ));
                                    }
                                    if (invalidRef) {
                                        ImGui::PopStyleColor();
                                        HelpTooltip("警告：该引用目标在物编数据库中不存在！");
                                    }
                                } else {
                                bool invalidRef = isObjRef && !sv.empty() && !st.project.objectDb.find(sv);
                                if (invalidRef) ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.55f, 0.14f, 0.14f, 0.85f));
                                ImGui::SetNextItemWidth(-1);
                                std::string preview = sv.empty() ? "<无引用>" : sv;
                                if (sf.refType == "string_key" && !sv.empty()) {
                                    preview = sv + " (" + st.project.objectDb.stringTable().lookup(sv) + ")";
                                }
                                if (ImGui::BeginCombo("##refpick", preview.c_str())) {
                                    if (ImGui::Selectable("<清空引用>", sv.empty())) {
                                        auto oldVal = val; std::string oid = rec->id, fk = sf.key;
                                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                            "清空引用 " + fk,
                                            [&st, oid, fk]() { st.project.objectDb.setField(oid, fk, std::string("")); st.projectDirty = true; },
                                            [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                        ));
                                    }
                                    for (const auto& cand : cands) {
                                        if (ImGui::Selectable(cand.c_str(), cand == sv)) {
                                            auto oldVal = val; std::string oid = rec->id, fk = sf.key, nv = cand;
                                            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                                "修改引用 " + fk,
                                                [&st, oid, fk, nv]() { st.project.objectDb.setField(oid, fk, nv); st.projectDirty = true; },
                                                [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                            ));
                                        }
                                    }
                                    ImGui::EndCombo();
                                }
                                if (invalidRef) {
                                    ImGui::PopStyleColor();
                                    HelpTooltip("警告：该引用目标在物编数据库中不存在！");
                                }
                                // Drag-drop model from Asset Browser onto model_kind field!
                                if (sf.refType == "model" && !rec->readOnly && ImGui::BeginDragDropTarget()) {
                                    if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("WCE_ASSET_DOODAD")) {
                                        std::string nv(static_cast<const char*>(pl->Data));
                                        // ObjectDB doodad drags carry a full record id; resolve it to its model_kind for this field.
                                        if (st.project.objectDb.find(nv)) {
                                            auto mkv = st.project.objectDb.resolveField(nv, "model_kind");
                                            if (const auto* mk = std::get_if<std::string>(&mkv); mk && !mk->empty()) nv = *mk;
                                        }
                                        auto oldVal = val; std::string oid = rec->id, fk = sf.key;
                                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                            "拖放绑定模型 " + nv,
                                            [&st, oid, fk, nv]() { st.project.objectDb.setField(oid, fk, nv); st.projectDirty = true; },
                                            [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                        ));
                                    }
                                    ImGui::EndDragDropTarget();
                                }
                                }
                            } else if (sf.key == "inline_drops") {
                                const auto drops = ParseInlineDropTokens(sv);
                                ImGui::TextDisabled("%d 条独立掉落", static_cast<int>(drops.size()));
                                ImGui::SameLine();
                                if (ImGui::SmallButton("掉落表…")) BeginInlineDropEditor(rec->id, sf.key, sv);
                                HelpTooltip("按物品与独立概率配置掉落；每条分别掷骰，优先于掉落表引用");
                            } else if (sf.key == "boss_phases") {
                                const auto phases = ParseBossPhaseTokens(sv);
                                ImGui::TextDisabled("%d 个阶段", static_cast<int>(phases.size()));
                                ImGui::SameLine();
                                if (ImGui::SmallButton("阶段表…")) BeginBossPhaseEditor(rec->id, sf.key, sv);
                                HelpTooltip("配置 Boss 血量阈值、触发技能与横幅文案");
                            } else if (sf.key == "voice_set") {
                                std::vector<std::string> sets;
                                sets.push_back("");
                                for (const auto* srec : st.project.objectDb.listByKind("sound")) {
                                    if (!srec) continue;
                                    auto cv = st.project.objectDb.resolveField(srec->id, "clip_id");
                                    auto* cs = std::get_if<std::string>(&cv);
                                    if (!cs || !cs->starts_with("voice.")) continue;
                                    const std::size_t dot = cs->find('.', 6);
                                    if (dot != std::string::npos && dot > 6) sets.push_back(cs->substr(6, dot - 6));
                                }
                                std::sort(sets.begin(), sets.end());
                                sets.erase(std::unique(sets.begin(), sets.end()), sets.end());
                                ImGui::SetNextItemWidth(-1);
                                std::string preview = sv.empty() ? "(无语音集)" : sv;
                                if (ImGui::BeginCombo("##voiceset", preview.c_str())) {
                                    for (const auto& vs : sets) {
                                        const std::string lbl = vs.empty() ? "(无语音集)" : vs;
                                        if (ImGui::Selectable(lbl.c_str(), vs == sv)) {
                                            auto oldVal = val; std::string oid = rec->id, fk = sf.key, nv = vs;
                                            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                                "修改语音集 " + fk,
                                                [&st, oid, fk, nv]() { st.project.objectDb.setField(oid, fk, nv); st.projectDirty = true; },
                                                [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                            ));
                                        }
                                    }
                                    ImGui::EndCombo();
                                }
                                HelpTooltip("单位语音集前缀：会播放 voice.<set>.ready/what/yes/attack/death");
                            } else if (sf.key == "vfx_kind") {
                                ImGui::SmallButton("▶ 预览此特效##vfxInlinePreview");
                                if (ImGui::IsItemClicked()) {
                                    if (sv.empty()) {
                                        st.statusBanner = "请先选择 vfx_kind";
                                    } else {
                                        Vec2 pos = st.lastCursorHit ? st.lastCursorWorld : Vec2{st.camera.target.x, st.camera.target.z};
                                        auto schoolV = st.project.objectDb.resolveField(rec->id, "damage_school");
                                        std::string schoolStr = (std::get_if<std::string>(&schoolV)) ? *std::get_if<std::string>(&schoolV) : "fire";
                                        DamageSchool school = DamageSchool::Fire;
                                        if (schoolStr == "physical") school = DamageSchool::Physical;
                                        else if (schoolStr == "frost") school = DamageSchool::Frost;
                                        else if (schoolStr == "arcane") school = DamageSchool::Arcane;
                                        else if (schoolStr == "shadow") school = DamageSchool::Shadow;
                                        else if (schoolStr == "nature") school = DamageSchool::Nature;
                                        auto radV = st.project.objectDb.resolveField(rec->id, "aoe_radius");
                                        float rad = (std::get_if<double>(&radV)) ? std::max(0.5f, static_cast<float>(*std::get_if<double>(&radV))) : 3.0f;
                                        float h = st.project.terrain.sampleHeight(pos.x, pos.y);
                                        st.renderer.playPreviewVfx(sv, {pos.x, h + 0.5f, pos.y}, school, rad);
                                        st.statusBanner = "已在光标处播放技能特效: " + sv;
                                    }
                                }
                                HelpTooltip("在当前 3D 视口光标（或镜头中心）处立即试放一次该特效");
                        } else {
                                const char* csvRef = CsvRefTypeForField(rec->kind, sf.key);
                                std::string buf = sv;
                                ImGui::SetNextItemWidth(csvRef ? ImGui::GetContentRegionAvail().x - 62.0f : -1.0f);
                                if (InputTextStdString("##sv", buf, ImGuiInputTextFlags_EnterReturnsTrue)) {
                                    auto oldVal = val; std::string oid = rec->id, fk = sf.key, nv(buf);
                                    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                        "修改文本 " + fk,
                                        [&st, oid, fk, nv]() { st.project.objectDb.setField(oid, fk, nv); st.projectDirty = true; },
                                        [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                    ));
                                }
                                if (csvRef) {
                                    ImGui::SameLine();
                                    if (ImGui::SmallButton("列表…")) BeginCsvListEditor(rec->id, sf.key, csvRef, sv);
                                    HelpTooltip("该字段是逗号分隔的引用列表，可在此逐项增删排序或从数据库候选添加");
                                }
                            }
                        }
                        ImGui::EndDisabled();

                        ImGui::TableSetColumnIndex(2);
                        if (overridden && !rec->readOnly) {
                            if (ImGui::SmallButton("重置")) {
                                auto oldVal = val; std::string oid = rec->id, fk = sf.key;
                                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                    "重置字段 " + fk,
                                    [&st, oid, fk]() { st.project.objectDb.resetFieldToDefault(oid, fk); st.projectDirty = true; },
                                    [&st, oid, fk, oldVal]() { st.project.objectDb.setField(oid, fk, oldVal); st.projectDirty = true; }
                                ));
                            }
                        } else {
                            ImGui::TextDisabled("继承");
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::EndChild();

            DrawCsvListEditor(st);
            DrawInlineDropEditor(st);
            DrawBossPhaseEditor(st);

            if (rec->kind == "ability") {
                ImGui::Text("多等级填充:"); ImGui::SameLine();
                ImGui::SetNextItemWidth(62); ImGui::InputFloat("初值", &st.batchStartVal); ImGui::SameLine();
                ImGui::SetNextItemWidth(62); ImGui::InputFloat("步长/比", &st.batchStepOrFactor); ImGui::SameLine();
                ImGui::SetNextItemWidth(52); ImGui::InputInt("等级", &st.batchLevels);
            }
        }
        if (rec->kind == "ability") DrawObjAbilityReticleOverlay(st, rec->id);
    }
    ImGui::EndChild();
    ImGui::End();
}

void DrawEcaTriggerEditorWindow(EditorState& st) {
    if (!ImGui::Begin(kWinTrigger)) {
        ImGui::End();
        return;
    }

    // Left Pane: Search + Category Folder Grouping + Copy/Paste/Sort/Delete
    ImGui::BeginChild("TrigList", ImVec2(220, 0), true);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##TrigSearch", "搜索触发器/分组/事件/条件/动作...", st.trigSearchBuf, sizeof(st.trigSearchBuf));
    ImGui::Separator();

    // Group triggers by TriggerDef.category
    std::map<std::string, std::vector<int>> groups;
    for (int i = 0; i < static_cast<int>(st.project.triggers.triggers.size()); ++i) {
        const auto& t = st.project.triggers.triggers[static_cast<std::size_t>(i)];
        std::string cat = t.category.empty() ? "未分组" : t.category;
        if (!ContainsCaseInsensitive(cat, st.trigSearchBuf) && !TriggerMatchesSearch(t, st.trigSearchBuf, st.project.apiRegistry)) continue;
        groups[cat].push_back(i);
    }

    int delTrigIdx = -1, dupTrigIdx = -1, moveTrigIdx = -1, moveDir = 0;
    if (groups.empty()) ImGui::TextDisabled("无匹配触发器");
    for (const auto& [cat, indices] : groups) {
        if (ImGui::TreeNodeEx(std::format("[目录] {} ({})##tcat", cat, indices.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            for (int idx : indices) {
                auto& t = st.project.triggers.triggers[static_cast<std::size_t>(idx)];
                ImGui::PushID(idx);
                bool en = t.enabled;
                if (ImGui::Checkbox("##en", &en)) {
                    std::string before = st.project.triggers.toJson();
                    t.enabled = en;
                    CommitTriggerEdit(st, "切换触发器启用状态", before);
                }
                ImGui::SameLine();
                if (ImGui::Selectable(t.name.c_str(), st.selectedTriggerIdx == idx)) {
                    st.selectedTriggerIdx = idx;
                }
                if (ImGui::BeginPopupContextItem()) {
                    if (ImGui::MenuItem("复制触发器")) { st.triggerClipboard = t; st.statusBanner = "已复制触发器: " + t.name; }
                    if (ImGui::MenuItem("克隆触发器")) dupTrigIdx = idx;
                    if (ImGui::MenuItem("上移", nullptr, false, idx > 0)) { moveTrigIdx = idx; moveDir = -1; }
                    if (ImGui::MenuItem("下移", nullptr, false, idx + 1 < static_cast<int>(st.project.triggers.triggers.size()))) { moveTrigIdx = idx; moveDir = 1; }
                    ImGui::Separator();
                    if (ImGui::MenuItem("删除触发器")) delTrigIdx = idx;
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
    }

    if (dupTrigIdx >= 0) {
        std::string before = st.project.triggers.toJson();
        TriggerDef copy = st.project.triggers.triggers[static_cast<std::size_t>(dupTrigIdx)];
        // Find a non-colliding id: size()+1 can repeat after a previous copy was deleted.
        std::string baseId = copy.id + "_copy_";
        int suffix = static_cast<int>(st.project.triggers.triggers.size()) + 1;
        for (;; ++suffix) {
            std::string candidate = baseId + std::to_string(suffix);
            bool taken = false;
            for (const auto& t : st.project.triggers.triggers) {
                if (t.id == candidate) { taken = true; break; }
            }
            if (!taken) { copy.id = candidate; break; }
        }
        copy.name += " (副本)";
        // Reassign nodeIds across the whole statement tree (nested thenBody/elseBody included),
        // otherwise cloned triggers share nodeIds with the original and breakpoints/source maps collide.
        auto reassignIds = [&st](auto&& self, std::vector<StmtNode>& nodes) -> void {
            for (auto& n : nodes) {
                n.nodeId = st.project.triggers.allocateNodeId();
                self(self, n.thenBody);
                self(self, n.elseBody);
            }
        };
        reassignIds(reassignIds, copy.actions);
        st.project.triggers.triggers.push_back(std::move(copy));
        st.selectedTriggerIdx = static_cast<int>(st.project.triggers.triggers.size()) - 1;
        CommitTriggerEdit(st, "克隆触发器", before);
    } else if (moveTrigIdx >= 0) {
        int dst = moveTrigIdx + moveDir;
        if (dst >= 0 && dst < static_cast<int>(st.project.triggers.triggers.size())) {
            std::string before = st.project.triggers.toJson();
            std::swap(st.project.triggers.triggers[static_cast<std::size_t>(moveTrigIdx)],
                      st.project.triggers.triggers[static_cast<std::size_t>(dst)]);
            st.selectedTriggerIdx = dst;
            CommitTriggerEdit(st, "调整触发器顺序", before);
        }
    } else if (delTrigIdx >= 0) {
        std::string before = st.project.triggers.toJson();
        st.project.triggers.triggers.erase(st.project.triggers.triggers.begin() + delTrigIdx);
        st.selectedTriggerIdx = std::min(st.selectedTriggerIdx, static_cast<int>(st.project.triggers.triggers.size()) - 1);
        CommitTriggerEdit(st, "删除触发器", before);
    }

    ImGui::Separator();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##NewTrigCat", "分组目录名...", st.newTriggerCatBuf, sizeof(st.newTriggerCatBuf));
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##NewTrigName", "新触发器名...", st.newTriggerNameBuf, sizeof(st.newTriggerNameBuf));
    if (ImGui::Button("+ 新建触发器", ImVec2(-1, 0))) {
        std::string before = st.project.triggers.toJson();
        TriggerDef td;
        // Unique id: size()+1 repeats after a trigger is deleted and breaks script sync / references.
        for (int suffix = static_cast<int>(st.project.triggers.triggers.size()) + 1;; ++suffix) {
            std::string candidate = "trig_custom_" + std::to_string(suffix);
            bool taken = false;
            for (const auto& existing : st.project.triggers.triggers) {
                if (existing.id == candidate) { taken = true; break; }
            }
            if (!taken) { td.id = candidate; break; }
        }
        td.name = st.newTriggerNameBuf;
        td.category = std::strlen(st.newTriggerCatBuf) > 0 ? st.newTriggerCatBuf : "General";
        td.events.push_back({"event.map_init", {}});
        StmtNode act;
        act.nodeId = st.project.triggers.allocateNodeId();
        act.kind = StmtKind::ActionCall;
        act.apiOrVar = "action.log";
        act.args = {ExprNode::String("触发器已运行: " + td.name)};
        td.actions.push_back(std::move(act));
        st.project.triggers.triggers.push_back(std::move(td));
        st.selectedTriggerIdx = static_cast<int>(st.project.triggers.triggers.size()) - 1;
        CommitTriggerEdit(st, "新建触发器", before);
    }
    if (st.triggerClipboard && ImGui::Button("粘贴触发器", ImVec2(-1, 0))) {
        std::string before = st.project.triggers.toJson();
        TriggerDef pasted = *st.triggerClipboard;
        // Unique id: the size-based suffix can collide with an existing pasted/cloned trigger.
        const std::string pasteBase = st.triggerClipboard->id + "_paste_";
        for (int suffix = static_cast<int>(st.project.triggers.triggers.size()) + 1;; ++suffix) {
            std::string candidate = pasteBase + std::to_string(suffix);
            bool taken = false;
            for (const auto& existing : st.project.triggers.triggers) {
                if (existing.id == candidate) { taken = true; break; }
            }
            if (!taken) { pasted.id = candidate; break; }
        }
        pasted.name += " (粘贴)";
        // Reassign nodeIds across the entire nested statement tree, same as trigger cloning.
        auto reassignIds = [&st](auto&& self, std::vector<StmtNode>& nodes) -> void {
            for (auto& n : nodes) {
                n.nodeId = st.project.triggers.allocateNodeId();
                self(self, n.thenBody);
                self(self, n.elseBody);
            }
        };
        reassignIds(reassignIds, pasted.actions);
        st.project.triggers.triggers.push_back(std::move(pasted));
        st.selectedTriggerIdx = static_cast<int>(st.project.triggers.triggers.size()) - 1;
        CommitTriggerEdit(st, "粘贴触发器", before);
    }
    if (ImGui::SmallButton("导出JSON")) {
        auto outP = st.projectDir / "triggers_export.json";
        std::ofstream ofs(outP, std::ios::binary);
        if (ofs) { ofs << st.project.triggers.toJson(); st.statusBanner = "已导出触发器至 " + outP.string(); }
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("导入JSON")) {
        auto inP = st.projectDir / "triggers_export.json";
        std::ifstream ifs(inP, std::ios::binary);
        if (ifs) {
            std::ostringstream oss; oss << ifs.rdbuf();
            std::string before = st.project.triggers.toJson();
            if (st.project.triggers.fromJson(oss.str())) {
                CommitTriggerEdit(st, "导入触发器 JSON", before);
                st.statusBanner = "已从 triggers_export.json 导入触发器";
            }
        }
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Right Pane: ECA Tree / Globals / Lua Highlight Editor / Transpiled Preview
    ImGui::BeginChild("TrigEditorPane", ImVec2(0, 0), true);
    if (ImGui::BeginTabBar("EcaTabs")) {
        auto ecaTabFlags = [&](int idx) -> ImGuiTabItemFlags {
            if (st.requestedEcaTab == idx) { st.requestedEcaTab = -1; return ImGuiTabItemFlags_SetSelected; }
            return 0;
        };
        if (ImGui::BeginTabItem("ECA 强类型积木树", nullptr, ecaTabFlags(0))) {
            if (st.selectedTriggerIdx >= 0 && st.selectedTriggerIdx < static_cast<int>(st.project.triggers.triggers.size())) {
                auto& t = st.project.triggers.triggers[static_cast<std::size_t>(st.selectedTriggerIdx)];
                char tnBuf[128]{}; std::strncpy(tnBuf, t.name.c_str(), sizeof(tnBuf) - 1);
                ImGui::SetNextItemWidth(180);
                if (ImGui::InputText("名称", tnBuf, sizeof(tnBuf), ImGuiInputTextFlags_EnterReturnsTrue)) {
                    std::string before = st.project.triggers.toJson();
                    t.name = tnBuf;
                    CommitTriggerEdit(st, "重命名触发器", before);
                }
                ImGui::SameLine();
                char tcBuf[64]{}; std::strncpy(tcBuf, t.category.c_str(), sizeof(tcBuf) - 1);
                ImGui::SetNextItemWidth(120);
                if (ImGui::InputText("目录", tcBuf, sizeof(tcBuf), ImGuiInputTextFlags_EnterReturnsTrue)) {
                    std::string before = st.project.triggers.toJson();
                    t.category = tcBuf;
                    CommitTriggerEdit(st, "修改触发器目录", before);
                }
                ImGui::Separator();

                ImGui::TextColored({0.45f, 0.85f, 1.0f, 1.0f}, "事件 (Events):");
                for (int ei = 0; ei < static_cast<int>(t.events.size()); ++ei) {
                    auto& ev = t.events[static_cast<std::size_t>(ei)];
                    ImGui::PushID(3000 + ei);
                    if (ImGui::SmallButton("×")) {
                        std::string before = st.project.triggers.toJson();
                        t.events.erase(t.events.begin() + ei);
                        CommitTriggerEdit(st, "删除触发器事件", before);
                        ImGui::PopID();
                        break;
                    }
                    ImGui::SameLine();
                    const auto* spec = st.project.apiRegistry.findById(ev.eventApiId);
                    std::vector<std::string> prevs;
                    for (const auto& a : ev.args) prevs.push_back(EcaTranspiler::RenderExprSummary(a, st.project.apiRegistry));
                    std::string line = spec ? TriggerApiRegistry::FormatDisplay(*spec, prevs) : ev.eventApiId;
                    ImGui::Text("%s", line.c_str());
                    ImGui::SameLine();
                    if (ImGui::SmallButton("换类型##evswap")) ImGui::OpenPopup(("evswap" + std::to_string(ei)).c_str());
                    if (ImGui::BeginPopup(("evswap" + std::to_string(ei)).c_str())) {
                        for (const auto* es : st.project.apiRegistry.listByKind("event")) {
                            if (ImGui::Selectable(es->id.c_str(), es->id == ev.eventApiId)) {
                                if (es->id != ev.eventApiId) {
                                    std::string before = st.project.triggers.toJson();
                                    ev.eventApiId = es->id;
                                    ev.args = EcaTranspiler::MakeDefaultArgs(*es);
                                    CommitTriggerEdit(st, "切换触发器事件类型 " + es->id, before);
                                }
                                ImGui::CloseCurrentPopup();
                            }
                        }
                        ImGui::EndPopup();
                    }
                    if (spec && !ev.args.empty()) {
                        for (std::size_t ai = 0; ai < ev.args.size(); ++ai) {
                            ImGui::SameLine();
                            std::string pt = (ai < spec->params.size()) ? spec->params[ai].type : "string";
                            if (ImGui::SmallButton(std::format("[改:{}]##ev{}", ev.args[ai].value, ai).c_str())) {
                                st.editingExprSlot = &ev.args[ai];
                                st.editingSlotExpectedType = pt;
                                std::strncpy(st.slotLitBuf, ev.args[ai].value.c_str(), sizeof(st.slotLitBuf) - 1);
                                g_slotMeta = {ev.eventApiId, static_cast<int>(ai), st.editingExprSlot};
                                st.openSlotModal = true;
                            }
                        }
                    }
                    ImGui::PopID();
                }
                {
                    auto evSpecs = st.project.apiRegistry.listByKind("event");
                    if (!evSpecs.empty()) {
                        st.addEventApiIdx = std::clamp(st.addEventApiIdx, 0, static_cast<int>(evSpecs.size()) - 1);
                        ImGui::SetNextItemWidth(210);
                        if (ImGui::BeginCombo("##PickEvent", evSpecs[static_cast<std::size_t>(st.addEventApiIdx)]->id.c_str())) {
                            for (int ai = 0; ai < static_cast<int>(evSpecs.size()); ++ai) {
                                if (ImGui::Selectable(evSpecs[static_cast<std::size_t>(ai)]->id.c_str(), ai == st.addEventApiIdx))
                                    st.addEventApiIdx = ai;
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("+ 添加事件")) {
                            std::string before = st.project.triggers.toJson();
                            const auto* sp = evSpecs[static_cast<std::size_t>(st.addEventApiIdx)];
                            t.events.push_back({sp->id, EcaTranspiler::MakeDefaultArgs(*sp)});
                            CommitTriggerEdit(st, "添加触发器事件", before);
                        }
                    }
                }

                ImGui::Spacing();
                ImGui::TextColored({1.0f, 0.78f, 0.35f, 1.0f}, "条件 (支持嵌套 AND / OR 表达式构建器):");
                for (int ci = 0; ci < static_cast<int>(t.conditions.size()); ++ci) {
                    ImGui::PushID(4000 + ci);
                    if (ImGui::SmallButton("×")) {
                        std::string before = st.project.triggers.toJson();
                        t.conditions.erase(t.conditions.begin() + ci);
                        CommitTriggerEdit(st, "删除触发器条件", before);
                        ImGui::PopID();
                        break;
                    }
                    ImGui::SameLine();
                    ImGui::Text("%s", EcaTranspiler::RenderExprSummary(t.conditions[static_cast<std::size_t>(ci)], st.project.apiRegistry).c_str());
                    ImGui::SameLine();
                    if (ImGui::SmallButton("嵌套构建器")) {
                        st.condBuilderTriggerIdx = st.selectedTriggerIdx;
                        st.condBuilderCondIdx = ci;
                        st.openCondBuilderModal = true;
                    }
                    HelpTooltip("打开嵌套 AND/OR 与数值比较条件表达式构建器");
                    ImGui::PopID();
                }
                if (ImGui::SmallButton("+ 玩家==1")) {
                    std::string before = st.project.triggers.toJson();
                    t.conditions.push_back(ExprNode::Binary("==", ExprNode::Call("expr.unit_owner", {ExprNode::Call("expr.triggering_unit")}), ExprNode::Number(1)));
                    CommitTriggerEdit(st, "添加条件", before);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("+ 夜晚")) {
                    std::string before = st.project.triggers.toJson();
                    t.conditions.push_back(ExprNode::Call("expr.is_night"));
                    CommitTriggerEdit(st, "添加条件", before);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("+ 嵌套 AND 条件组")) {
                    std::string before = st.project.triggers.toJson();
                    t.conditions.push_back(ExprNode::Binary(
                        "and",
                        ExprNode::Binary("==", ExprNode::Call("expr.unit_owner", {ExprNode::Call("expr.triggering_unit")}), ExprNode::Number(1)),
                        ExprNode::Call("expr.is_night")));
                    CommitTriggerEdit(st, "添加嵌套 AND 条件", before);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("+ 嵌套 OR 条件组")) {
                    std::string before = st.project.triggers.toJson();
                    t.conditions.push_back(ExprNode::Binary("or", ExprNode::Call("expr.is_night"), ExprNode::Bool(true)));
                    CommitTriggerEdit(st, "添加嵌套 OR 条件", before);
                }

                ImGui::Spacing();
                ImGui::TextColored({0.55f, 0.95f, 0.55f, 1.0f}, "动作 (蓝槽改参数 / 左侧圆点设断点 / ↑↓× 排序删除):");
                DrawEcaStmtList(st, t.id, t.actions, 0);

                ImGui::Separator();
                auto actionSpecs = st.project.apiRegistry.listByKind("action");
                if (!actionSpecs.empty()) {
                    st.addActionApiIdx = std::clamp(st.addActionApiIdx, 0, static_cast<int>(actionSpecs.size()) - 1);
                    ImGui::SetNextItemWidth(220);
                    if (ImGui::BeginCombo("##PickAction", actionSpecs[static_cast<std::size_t>(st.addActionApiIdx)]->id.c_str())) {
                        for (int ai = 0; ai < static_cast<int>(actionSpecs.size()); ++ai) {
                            if (ImGui::Selectable(actionSpecs[static_cast<std::size_t>(ai)]->id.c_str(), ai == st.addActionApiIdx))
                                st.addActionApiIdx = ai;
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("+ 插入所选动作")) {
                        std::string before = st.project.triggers.toJson();
                        const auto* sp = actionSpecs[static_cast<std::size_t>(st.addActionApiIdx)];
                        StmtNode a;
                        a.nodeId = st.project.triggers.allocateNodeId();
                        a.kind = StmtKind::ActionCall;
                        a.apiOrVar = sp->id;
                        a.args = EcaTranspiler::MakeDefaultArgs(*sp);
                        t.actions.push_back(std::move(a));
                        CommitTriggerEdit(st, "插入动作 " + sp->id, before);
                    }
                }
                if (ImGui::Button("+ Wait(0.5s)")) {
                    std::string before = st.project.triggers.toJson();
                    StmtNode w; w.nodeId = st.project.triggers.allocateNodeId(); w.kind = StmtKind::Wait; w.args = {ExprNode::Number(0.5)};
                    t.actions.push_back(std::move(w));
                    CommitTriggerEdit(st, "插入 Wait 动作", before);
                }
                ImGui::SameLine();
                if (ImGui::Button("+ If/Else")) {
                    std::string before = st.project.triggers.toJson();
                    StmtNode nif; nif.nodeId = st.project.triggers.allocateNodeId(); nif.kind = StmtKind::IfElse;
                    nif.condition = ExprNode::Binary("==", ExprNode::Call("expr.unit_owner", {ExprNode::Call("expr.triggering_unit")}), ExprNode::Number(2));
                    StmtNode th; th.nodeId = st.project.triggers.allocateNodeId(); th.kind = StmtKind::ActionCall;
                    th.apiOrVar = "action.log"; th.args = {ExprNode::String("条件成立")};
                    nif.thenBody.push_back(std::move(th));
                    t.actions.push_back(std::move(nif));
                    CommitTriggerEdit(st, "插入 If/Else 分支", before);
                }
                ImGui::SameLine();
                if (ImGui::Button("+ For循环")) {
                    std::string before = st.project.triggers.toJson();
                    StmtNode lp; lp.nodeId = st.project.triggers.allocateNodeId(); lp.kind = StmtKind::ForLoop;
                    lp.apiOrVar = "i"; lp.args = {ExprNode::Number(1), ExprNode::Number(3)};
                    StmtNode bd; bd.nodeId = st.project.triggers.allocateNodeId(); bd.kind = StmtKind::ActionCall;
                    bd.apiOrVar = "action.log"; bd.args = {ExprNode::String("循环体执行")};
                    lp.thenBody.push_back(std::move(bd));
                    t.actions.push_back(std::move(lp));
                    CommitTriggerEdit(st, "插入 For 循环", before);
                }
                ImGui::SameLine();
                if (ImGui::Button("+ 遍历单位组")) {
                    std::string before = st.project.triggers.toJson();
                    StmtNode fe; fe.nodeId = st.project.triggers.allocateNodeId(); fe.kind = StmtKind::ForEachUnit;
                    fe.apiOrVar = "u";
                    fe.args = {ExprNode::Call("expr.units_in_range",
                                              {ExprNode::Call("expr.unit_x", {ExprNode::Call("expr.triggering_unit")}),
                                               ExprNode::Call("expr.unit_y", {ExprNode::Call("expr.triggering_unit")}),
                                               ExprNode::Number(8.0), ExprNode::Number(0)})};
                    StmtNode bd; bd.nodeId = st.project.triggers.allocateNodeId(); bd.kind = StmtKind::ActionCall;
                    bd.apiOrVar = "action.log"; bd.args = {ExprNode::String("遍历到单位")};
                    fe.thenBody.push_back(std::move(bd));
                    t.actions.push_back(std::move(fe));
                    CommitTriggerEdit(st, "插入遍历单位组循环", before);
                }
                ImGui::SameLine();
                if (ImGui::Button("+ 变量赋值")) {
                    std::string before = st.project.triggers.toJson();
                    StmtNode sv; sv.nodeId = st.project.triggers.allocateNodeId(); sv.kind = StmtKind::SetVar;
                    sv.apiOrVar = st.project.triggers.globals.empty() ? "v_local" : st.project.triggers.globals.front().name;
                    sv.args = {ExprNode::Number(0)};
                    t.actions.push_back(std::move(sv));
                    CommitTriggerEdit(st, "插入变量赋值", before);
                }
                ImGui::SameLine();
                if (ImGui::Button("+ 注释")) {
                    std::string before = st.project.triggers.toJson();
                    StmtNode c; c.nodeId = st.project.triggers.allocateNodeId(); c.kind = StmtKind::CustomLua;
                    c.apiOrVar = std::string("-- ") + st.trigCommentBuf;
                    t.actions.push_back(std::move(c));
                    CommitTriggerEdit(st, "插入注释", before);
                }
                ImGui::SameLine();
                if (ImGui::Button("+ 嵌入 Lua")) {
                    std::string before = st.project.triggers.toJson();
                    StmtNode c; c.nodeId = st.project.triggers.allocateNodeId(); c.kind = StmtKind::CustomLua; c.apiOrVar = st.customLuaBuf;
                    t.actions.push_back(std::move(c));
                    CommitTriggerEdit(st, "嵌入单行 Lua", before);
                }
                if (st.stmtClipboard) {
                    ImGui::SameLine();
                    if (ImGui::Button("+ 粘贴语句")) {
                        std::string before = st.project.triggers.toJson();
                        StmtNode pasted = *st.stmtClipboard;
                        std::function<void(StmtNode&)> reassign = [&](StmtNode& n) {
                            n.nodeId = st.project.triggers.allocateNodeId();
                            for (auto& b : n.thenBody) reassign(b);
                            for (auto& b : n.elseBody) reassign(b);
                        };
                        reassign(pasted);
                        t.actions.push_back(std::move(pasted));
                        CommitTriggerEdit(st, "粘贴 ECA 语句", before);
                    }
                    HelpTooltip("把剪贴板里的语句粘贴到动作列表末尾");
                }
                ImGui::SameLine();
                if (ImGui::Button("+ 新建触发器函数")) {
                    std::string before = st.project.triggers.toJson();
                    TriggerDef fn;
                    int n = 1;
                    do {
                        fn.id = "func_" + std::to_string(n);
                        ++n;
                    } while (std::any_of(st.project.triggers.triggers.begin(), st.project.triggers.triggers.end(),
                                          [&](const TriggerDef& td) { return td.id == fn.id; }));
                    fn.name = "自定义函数";
                    fn.category = "函数";
                    st.project.triggers.triggers.push_back(std::move(fn));
                    st.selectedTriggerIdx = static_cast<int>(st.project.triggers.triggers.size()) - 1;
                    CommitTriggerEdit(st, "新建触发器函数", before);
                }
                HelpTooltip("创建一个无事件的触发器，可通过 action.trigger_run 调用（等价于 WE 的函数）");
                ImGui::SetNextItemWidth(-1);
                ImGui::InputText("注释内容", st.trigCommentBuf, sizeof(st.trigCommentBuf));
                ImGui::SetNextItemWidth(-1);
                ImGui::InputText("单行 Lua 片段", st.customLuaBuf, sizeof(st.customLuaBuf));
            } else {
                ImGui::TextDisabled("请先在左侧选择或新建一个触发器。");
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("全局变量表", nullptr, ecaTabFlags(1))) {
            static const char* kVarTypes[8] = {"number", "string", "bool", "unit", "item", "region", "player", "unit_group"};
            ImGui::SetNextItemWidth(120); ImGui::InputText("变量名", st.newGlobalNameBuf, sizeof(st.newGlobalNameBuf));
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90); ImGui::Combo("类型", &st.newGlobalTypeIdx, kVarTypes, 8);
            ImGui::SameLine();
            ImGui::Checkbox("数组", &st.newGlobalIsArray);
            HelpTooltip("勾选后该变量是 Lua 表，可用下标读写（如 $g_items[1]）");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(85); ImGui::InputText("初值", st.newGlobalInitBuf, sizeof(st.newGlobalInitBuf));
            ImGui::SameLine();
            if (ImGui::Button("+ 添加变量")) {
                std::string before = st.project.triggers.toJson();
                GlobalVarDef g;
                g.name = st.newGlobalNameBuf;
                g.type = kVarTypes[st.newGlobalTypeIdx];
                g.isArray = st.newGlobalIsArray;
                if (g.isArray) g.initialValue = ExprNode::Raw("{}");
                else if (g.type == "number") g.initialValue = ExprNode::Number(std::atof(st.newGlobalInitBuf));
                else if (g.type == "bool") g.initialValue = ExprNode::Bool(std::string(st.newGlobalInitBuf) == "true");
                else if (g.type == "string") g.initialValue = ExprNode::String(st.newGlobalInitBuf);
                else if (g.type == "unit_group") g.initialValue = ExprNode::Raw("{}");
                else g.initialValue = ExprNode::Raw(st.newGlobalInitBuf[0] ? st.newGlobalInitBuf : "nil");
                st.project.triggers.globals.push_back(std::move(g));
                CommitTriggerEdit(st, "添加触发器全局变量", before);
            }
            ImGui::Separator();
            for (int gi = 0; gi < static_cast<int>(st.project.triggers.globals.size()); ++gi) {
                auto& g = st.project.triggers.globals[static_cast<std::size_t>(gi)];
                ImGui::PushID(gi);
                std::string gBeforeJson = st.project.triggers.toJson();
                bool mutated = false;
                ImGui::SetNextItemWidth(120);
                std::string nameBuf = g.name;
                if (InputTextStdString("##gName", nameBuf, ImGuiInputTextFlags_EnterReturnsTrue) && !nameBuf.empty() && nameBuf != g.name) {
                    const std::string oldName = g.name;
                    g.name = nameBuf;
                    // Rename every existing reference so triggers keep pointing at this variable.
                    std::function<void(ExprNode&)> renameExpr = [&](ExprNode& e) {
                        if (e.kind == ExprKind::VarRef && e.value == oldName) e.value = nameBuf;
                        for (auto& a : e.args) renameExpr(a);
                    };
                    std::function<void(StmtNode&)> renameStmt = [&](StmtNode& s) {
                        if (s.kind == StmtKind::SetVar && s.apiOrVar == oldName) s.apiOrVar = nameBuf;
                        for (auto& a : s.args) renameExpr(a);
                        renameExpr(s.condition);
                        for (auto& b : s.thenBody) renameStmt(b);
                        for (auto& b : s.elseBody) renameStmt(b);
                    };
                    for (auto& t : st.project.triggers.triggers) {
                        for (auto& ev : t.events) for (auto& a : ev.args) renameExpr(a);
                        for (auto& c : t.conditions) renameExpr(c);
                        for (auto& a : t.actions) renameStmt(a);
                    }
                    mutated = true;
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(90);
                int typeIdx = 0;
                for (int ti = 0; ti < 8; ++ti) if (g.type == kVarTypes[ti]) { typeIdx = ti; break; }
                if (ImGui::Combo("##gType", &typeIdx, kVarTypes, 8) && g.type != kVarTypes[typeIdx]) {
                    g.type = kVarTypes[typeIdx];
                    mutated = true;
                }
                ImGui::SameLine();
                if (ImGui::Checkbox("数组##gArr", &g.isArray)) {
                    if (g.isArray && g.initialValue.kind != ExprKind::RawLua) g.initialValue = ExprNode::Raw("{}");
                    mutated = true;
                }
                ImGui::SameLine();
                ImGui::TextDisabled("= %s", EcaTranspiler::RenderExprSummary(g.initialValue, st.project.apiRegistry).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("删除")) {
                    std::string before = st.project.triggers.toJson();
                    st.project.triggers.globals.erase(st.project.triggers.globals.begin() + gi);
                    CommitTriggerEdit(st, "删除触发器全局变量", before);
                    ImGui::PopID();
                    break;
                }
                if (mutated) CommitTriggerEdit(st, "编辑触发器全局变量", gBeforeJson);
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Lua 代码高亮编辑器", nullptr, ecaTabFlags(2))) {
            if (ImGui::Button("语法检查")) {
                st.project.customLua = st.mapScriptBuf;
                LuaSandboxVM::CheckSyntax(st.project.customLua, "custom.lua", &st.luaSyntaxErrLine, &st.luaSyntaxErrMsg);
            }
            ImGui::SameLine();
            if (ImGui::Button("热重载到试玩") && st.pieRunning && st.pieSim) {
                st.project.customLua = st.mapScriptBuf;
                std::string rerr;
                if (st.pieSim->loadScriptSource(st.project.customLua, "custom.lua", {}, &rerr)) {
                    st.luaSyntaxErrLine = -1;
                    st.luaSyntaxErrMsg.clear();
                    st.syncBreakpointsToPie();
                    st.statusBanner = "已热重载 custom.lua 至当前试玩会话";
                } else {
                    st.luaSyntaxErrMsg = rerr;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("导出 LuaLS 类型存根")) {
                std::ofstream ofs(st.projectDir / "engine_stubs.lua");
                if (ofs) {
                    ofs << st.project.apiRegistry.exportLuaTypeStubs();
                    st.statusBanner = "已导出 Lua 类型补全存根至 engine_stubs.lua";
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("导出生成的 Lua")) {
                std::ofstream ofs(st.projectDir / "triggers_gen.lua");
                if (ofs) {
                    ofs << st.cachedLuaSource;
                    st.statusBanner = "已导出生成的 Lua 至 triggers_gen.lua";
                }
            }
            HelpTooltip("把当前 ECA 触发器转译结果写入工程目录 triggers_gen.lua");
            if (ImGui::TreeNode("AI 脚本：自定义 怪物 / BOSS / 英雄 / 队友 行为")) {
                ImGui::TextWrapped(
                    "用 Engine.RegisterAI(范围, function(unit, kind) ... end) 接管单位 AI：返回 true = 本次决策由脚本完成，"
                    "返回 false/nil = 交还引擎默认 AI。匹配优先级：自定义 ai_script 标签（可在对象编辑器/摆放单位属性中绑定）> 单位原型ID > "
                    "\"monster\" / \"boss\" / \"companion\" / \"hero\"（玩家英雄自动托管或绑定 ai_script 时生效）> \"*\"。"
                    "回调每次 AI 思考调用一次（怪物约 5 次/秒，英雄 2 次/秒），不可使用 Engine.Wait，单次最多约 2 万条指令，连续出错 3 次自动停用。");
                ImGui::TextDisabled("点击模板追加到脚本末尾:");
                int tplIdx = 0;
                for (const auto& tpl : kAiScriptTemplates) {
                    ImGui::PushID(tplIdx++);
                    if (ImGui::Button(tpl.title)) {
                        std::string cur = st.mapScriptBuf;
                        if (!cur.empty() && cur.back() != '\n') cur += "\n";
                        if (!cur.empty()) cur += "\n";
                        cur += tpl.source;
                        std::strncpy(st.mapScriptBuf, cur.c_str(), sizeof(st.mapScriptBuf) - 1);
                        st.mapScriptBuf[sizeof(st.mapScriptBuf) - 1] = '\0';
                        st.project.customLua = st.mapScriptBuf;
                        st.projectDirty = true;
                        LuaSandboxVM::CheckSyntax(st.project.customLua, "custom.lua", &st.luaSyntaxErrLine, &st.luaSyntaxErrMsg);
                        st.statusBanner = std::string("已追加 AI 模板: ") + tpl.title;
                    }
                    ImGui::PopID();
                }
                if (ImGui::TreeNode("AI API 参考")) {
                    ImGui::BeginChild("AiApiRef", ImVec2(0, 220), true);
                    for (const auto& doc : kAiApiDocs) {
                        ImGui::TextColored({0.55f, 0.85f, 1.0f, 1.0f}, "%s", doc.signature);
                        ImGui::TextDisabled("    %s", doc.description);
                    }
                    ImGui::EndChild();
                    ImGui::TreePop();
                }
                ImGui::TreePop();
            }
            if (!st.luaSyntaxErrMsg.empty()) {
                ImGui::TextColored({1.0f, 0.3f, 0.3f, 1.0f}, "语法错误 (第 %d 行): %s", st.luaSyntaxErrLine, st.luaSyntaxErrMsg.c_str());
            } else {
                ImGui::TextColored({0.4f, 0.95f, 0.5f, 1.0f}, "Lua 5.4 语法校验通过 | 左侧槽位左键设断点、右键设条件断点");
            }

            LuaEditorRenderParams ep;
            ep.sourceFile = "custom.lua";
            if (st.pieSim && st.pieSim->scriptVM().isPaused() && st.pieSim->scriptVM().pauseInfo() &&
                st.pieSim->scriptVM().pauseInfo()->sourceFile == "custom.lua") {
                ep.pausedLine = st.pieSim->scriptVM().pauseInfo()->luaLine;
            }
            ep.errorLine = st.luaSyntaxErrLine;
            ep.errorMessage = st.luaSyntaxErrMsg;
            if (auto it = st.lineBreakpoints.find("custom.lua"); it != st.lineBreakpoints.end()) ep.breakpoints = &it->second;
            if (auto it = st.lineBpConditions.find("custom.lua"); it != st.lineBpConditions.end()) ep.breakpointConditions = &it->second;
            ep.onToggleBreakpoint = [&](int32_t ln) { st.toggleLineBreakpoint("custom.lua", ln); };
            ep.onSetBreakpointCondition = [&](int32_t ln, const std::string& cond) { st.setLineBreakpointCondition("custom.lua", ln, cond); };

            if (RenderSplitLuaCodeEditor("CustomLuaEditor", st.mapScriptBuf, sizeof(st.mapScriptBuf), 240.0f, st.customLuaViewMode, ep)) {
                st.project.customLua = st.mapScriptBuf;
                st.projectDirty = true;
                LuaSandboxVM::CheckSyntax(st.project.customLua, "custom.lua", &st.luaSyntaxErrLine, &st.luaSyntaxErrMsg);
            }
            ImGui::TextDisabled("API 快速补全插入（点击直接插入代码框）:");
            ImGui::BeginChild("ApiSuggest", ImVec2(0, 0), true);
            for (const auto* sp : st.project.apiRegistry.listByKind("action")) {
                if (ImGui::Selectable((sp->luaSymbol + "  -- " + sp->displayTemplate).c_str())) {
                    std::string cur = st.mapScriptBuf;
                    if (!cur.empty() && cur.back() != '\n') cur += "\n";
                    cur += sp->luaSymbol + "()\n";
                    std::strncpy(st.mapScriptBuf, cur.c_str(), sizeof(st.mapScriptBuf) - 1);
                    st.project.customLua = st.mapScriptBuf;
                    st.projectDirty = true;
                    LuaSandboxVM::CheckSyntax(st.project.customLua, "custom.lua", &st.luaSyntaxErrLine, &st.luaSyntaxErrMsg);
                }
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("转译高亮预览与 SourceMap", nullptr, ecaTabFlags(3))) {
            if (ImGui::Button("重新编译预览")) st.recompileEcaPreview();
            ImGui::SameLine();
            ImGui::TextDisabled("SourceMap 映射条数: %zu | 点击左侧行号槽可直接设 Lua 断点", st.cachedSourceMap.entries().size());
            ImGui::Separator();

            LuaEditorRenderParams gp;
            gp.sourceFile = "triggers_gen.lua";
            if (st.pieSim && st.pieSim->scriptVM().isPaused() && st.pieSim->scriptVM().pauseInfo() &&
                st.pieSim->scriptVM().pauseInfo()->sourceFile == "triggers_gen.lua") {
                gp.pausedLine = st.pieSim->scriptVM().pauseInfo()->luaLine;
            }
            gp.sourceMap = &st.cachedSourceMap;
            if (auto it = st.lineBreakpoints.find("triggers_gen.lua"); it != st.lineBreakpoints.end()) gp.breakpoints = &it->second;
            if (auto it = st.lineBpConditions.find("triggers_gen.lua"); it != st.lineBpConditions.end()) gp.breakpointConditions = &it->second;
            gp.onToggleBreakpoint = [&](int32_t ln) { st.toggleLineBreakpoint("triggers_gen.lua", ln); };
            gp.onSetBreakpointCondition = [&](int32_t ln, const std::string& cond) { st.setLineBreakpointCondition("triggers_gen.lua", ln, cond); };
            RenderHighlightedLuaView("TranspiledLuaView", st.cachedLuaSource, 0.0f, gp);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::EndChild();

    // Nested Condition Expression Builder Modal
    static std::string sCondBeforeJson;
    if (st.openCondBuilderModal) {
        sCondBeforeJson = st.project.triggers.toJson();
        ImGui::OpenPopup("嵌套条件表达式构建器");
        st.openCondBuilderModal = false;
    }
    if (ImGui::BeginPopupModal("嵌套条件表达式构建器", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (st.condBuilderTriggerIdx >= 0 && st.condBuilderTriggerIdx < static_cast<int>(st.project.triggers.triggers.size())) {
            auto& td = st.project.triggers.triggers[static_cast<std::size_t>(st.condBuilderTriggerIdx)];
            if (st.condBuilderCondIdx >= 0 && st.condBuilderCondIdx < static_cast<int>(td.conditions.size())) {
                bool mutated = false;
                ImGui::TextColored({0.45f, 0.88f, 1.0f, 1.0f}, "预览: %s",
                                   EcaTranspiler::RenderExprSummary(td.conditions[static_cast<std::size_t>(st.condBuilderCondIdx)], st.project.apiRegistry).c_str());
                ImGui::Separator();
                DrawNestedConditionNode(st, td.conditions[static_cast<std::size_t>(st.condBuilderCondIdx)], 0, mutated);
                if (mutated) {
                    CommitTriggerEdit(st, "编辑嵌套条件表达式", sCondBeforeJson);
                    sCondBeforeJson = st.project.triggers.toJson();
                }
            }
        }
        ImGui::Separator();
        if (ImGui::Button("完成", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // Strongly-Typed Slot Expression Picker Modal
    static std::vector<ExprNode*> slotNavStack;
    static std::vector<std::string> slotNavTypes;
    static const void* s_slotLitOwner = nullptr;
    if (st.openSlotModal) {
        slotNavStack.clear();
        slotNavTypes.clear();
        FillSlotBuffers(st, st.editingExprSlot ? st.editingExprSlot->value : "");
        s_slotLitOwner = st.editingExprSlot;
        ImGui::OpenPopup("编辑 ECA 强类型参数槽");
        st.openSlotModal = false;
    }
    if (ImGui::BeginPopupModal("编辑 ECA 强类型参数槽", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        // An undo/redo rebuilds the trigger tree, invalidating every pointer we saved here.
        ExprNode* safeSlot = nullptr;
        if (st.editingExprSlot) {
            safeSlot = FindExprNodeByAddressInDoc(st.project.triggers, reinterpret_cast<std::uintptr_t>(st.editingExprSlot));
        }
        if (!safeSlot) {
            slotNavStack.clear();
            slotNavTypes.clear();
            g_slotMeta = {};
        }
        st.editingExprSlot = safeSlot;
        if (s_slotLitOwner != st.editingExprSlot) {
            FillSlotBuffers(st, st.editingExprSlot ? st.editingExprSlot->value : "");
            s_slotLitOwner = st.editingExprSlot;
        }
        const TriggerParamSpec* curParam = nullptr;
        if (g_slotMeta.paramIndex >= 0 && (!g_slotMeta.slotAddr || g_slotMeta.slotAddr == st.editingExprSlot)) {
            if (const auto* ownerSpec = st.project.apiRegistry.findById(g_slotMeta.apiId)) {
                if (g_slotMeta.paramIndex < static_cast<int>(ownerSpec->params.size())) {
                    curParam = &ownerSpec->params[static_cast<std::size_t>(g_slotMeta.paramIndex)];
                }
            }
        }
        ImGui::TextColored({0.45f, 0.88f, 1.0f, 1.0f}, "槽位强类型约束: <%s>", st.editingSlotExpectedType.c_str());
        if (!slotNavStack.empty()) {
            if (ImGui::Button("← 返回上级表达式")) {
                st.editingExprSlot = slotNavStack.back();
                st.editingSlotExpectedType = slotNavTypes.back();
                slotNavStack.pop_back();
                slotNavTypes.pop_back();
                g_slotMeta = {};
                if (st.editingExprSlot) {
                    FillSlotBuffers(st, st.editingExprSlot->value);
                }
                s_slotLitOwner = st.editingExprSlot;
            }
            ImGui::SameLine();
            ImGui::TextDisabled("嵌套深度 %d", static_cast<int>(slotNavStack.size()));
        }
        if (st.editingExprSlot && (st.editingExprSlot->kind == ExprKind::ApiCall || st.editingExprSlot->kind == ExprKind::BinaryOp ||
                                   (st.editingExprSlot->kind == ExprKind::VarRef && !st.editingExprSlot->args.empty()))) {
            ImGui::TextWrapped("当前表达式: %s", EcaTranspiler::RenderExprSummary(*st.editingExprSlot, st.project.apiRegistry).c_str());
            const TriggerApiSpec* curSpec = st.editingExprSlot->kind == ExprKind::ApiCall
                ? st.project.apiRegistry.findById(st.editingExprSlot->value) : nullptr;
            if (curSpec) ImGui::TextDisabled("%s", curSpec->displayTemplate.c_str());
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.11f, 0.12f, 0.15f, 0.9f));
            ImGui::BeginChild("SubExprArgs", ImVec2(560, 132), true);
            for (int ai = 0; ai < static_cast<int>(st.editingExprSlot->args.size()); ++ai) {
                std::string argType = "number";
                if (curSpec && ai < static_cast<int>(curSpec->params.size())) argType = curSpec->params[static_cast<std::size_t>(ai)].type;
                else if (st.editingExprSlot->kind == ExprKind::BinaryOp) argType = st.editingSlotExpectedType;
                else if (st.editingExprSlot->kind == ExprKind::VarRef) argType = "number";
                ImGui::PushID(ai + 7000);
                ImGui::Text("[%d] <%s>", ai + 1, argType.c_str());
                ImGui::SameLine();
                ImGui::TextWrapped("%s", EcaTranspiler::RenderExprSummary(st.editingExprSlot->args[static_cast<std::size_t>(ai)], st.project.apiRegistry).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("编辑子参数")) {
                    slotNavStack.push_back(st.editingExprSlot);
                    slotNavTypes.push_back(st.editingSlotExpectedType);
                    const std::string parentApiId = st.editingExprSlot->value;
                    st.editingExprSlot = &st.editingExprSlot->args[static_cast<std::size_t>(ai)];
                    st.editingSlotExpectedType = argType;
                    g_slotMeta = {parentApiId, ai, st.editingExprSlot};
                    FillSlotBuffers(st, st.editingExprSlot->value);
                    s_slotLitOwner = st.editingExprSlot;
                }
                ImGui::PopID();
            }
            if (st.editingExprSlot->args.empty()) ImGui::TextDisabled("该表达式没有参数");
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::Separator();
        }
        if (curParam && !curParam->enumOptions.empty() && st.editingSlotExpectedType == "string") {
            const std::string curVal = st.editingExprSlot ? st.editingExprSlot->value : "";
            ImGui::Text("合法枚举选项:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(260);
            if (ImGui::BeginCombo("##slotEnumOptions", curVal.empty() ? "<选择参数值>" : curVal.c_str())) {
                for (const auto& opt : curParam->enumOptions) {
                    if (ImGui::Selectable(opt.c_str(), opt == curVal)) {
                        if (st.editingExprSlot) {
                            std::string before = st.project.triggers.toJson();
                            *st.editingExprSlot = ExprNode::String(opt);
                            CommitTriggerEdit(st, "修改参数 " + curParam->name, before);
                            ImGui::CloseCurrentPopup();
                        }
                    }
                }
                ImGui::EndCombo();
            }
        }
        EditorInputStdString("字面量 / 原始值", g_slotLitStr);
        SyncSlotLitBufOnly(st, g_slotLitStr);
        if (ImGui::Button("设为字面量") && st.editingExprSlot) {
            std::string before = st.project.triggers.toJson();
            const std::string litVal = g_slotLitStr;
            if (st.editingSlotExpectedType == "number") *st.editingExprSlot = ExprNode::Number(std::atof(litVal.c_str()));
            else if (st.editingSlotExpectedType == "bool") *st.editingExprSlot = ExprNode::Bool(litVal == "true" || litVal == "1");
            else if (st.editingSlotExpectedType == "string") *st.editingExprSlot = ExprNode::String(litVal);
            else *st.editingExprSlot = ExprNode::Raw(litVal);
            CommitTriggerEdit(st, "修改 ECA 参数字面量", before);
            ImGui::CloseCurrentPopup();
        }

        const bool paramPointXY = st.editingSlotExpectedType == "number" && curParam &&
            (curParam->pointXY || curParam->name == "x" || curParam->name == "y" ||
             curParam->name == "min_x" || curParam->name == "max_x" ||
             curParam->name == "min_y" || curParam->name == "max_y");
        if (paramPointXY) {
            const bool isY = curParam && IsYCoordParamName(curParam->name);
            const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(st.editingExprSlot);
            ImGui::TextDisabled("该参数为地图坐标 (%s)，可从 3D 视口直接点取地面坐标：", isY ? "取拾取点的 Y" : "取拾取点的 X");
            if (ImGui::Button("📍 在视口点取坐标")) {
                ImGui::CloseCurrentPopup();
                StartViewportWorldPick(st, "为触发器参数点取坐标：左键点击 3D 视口地面",
                    [&st, addr, isY](const std::string&, float x, float y) {
                        ExprNode* node = FindExprNodeByAddressInDoc(st.project.triggers, addr);
                        if (!node) {
                            st.statusBanner = "触发器已变更，未写入坐标，请重新打开参数弹窗后重试";
                            return;
                        }
                        std::string before = st.project.triggers.toJson();
                        *node = ExprNode::Number(isY ? static_cast<double>(y) : static_cast<double>(x));
                        CommitTriggerEdit(st, isY ? "视口点取参数 Y 坐标" : "视口点取参数 X 坐标", before);
                        st.statusBanner = std::format("已写入坐标 {} = {:.2f}", isY ? "Y" : "X", isY ? y : x);
                    });
            }
            // Convenience: when this slot and the next one are adjacent X/Y point params, fill both at once.
            if (curParam && !isY && st.editingExprSlot) {
                std::vector<ExprNode>* container = nullptr;
                int idxInContainer = -1;
                if (FindStmtContainerByAddressInDoc(st.project.triggers, reinterpret_cast<std::uintptr_t>(st.editingExprSlot), container, idxInContainer) &&
                    container && idxInContainer + 1 < static_cast<int>(container->size())) {
                    const std::uintptr_t nextAddr = reinterpret_cast<std::uintptr_t>(&(*container)[static_cast<std::size_t>(idxInContainer + 1)]);
                    ImGui::SameLine();
                    if (ImGui::Button("📍 点取并同时填入下一个 Y 参数")) {
                        ImGui::CloseCurrentPopup();
                        StartViewportWorldPick(st, "点取地面坐标：将同时填入当前 X 与相邻 Y 两个参数",
                            [&st, addr, nextAddr](const std::string&, float x, float y) {
                                ExprNode* xNode = FindExprNodeByAddressInDoc(st.project.triggers, addr);
                                ExprNode* yNode = FindExprNodeByAddressInDoc(st.project.triggers, nextAddr);
                                if (!xNode || !yNode) {
                                    st.statusBanner = "触发器已变更，未写入坐标，请重试";
                                    return;
                                }
                                std::string before = st.project.triggers.toJson();
                                *xNode = ExprNode::Number(static_cast<double>(x));
                                *yNode = ExprNode::Number(static_cast<double>(y));
                                CommitTriggerEdit(st, "视口点取同时填入 X/Y 坐标", before);
                                st.statusBanner = std::format("已同时填入坐标 X={:.2f}, Y={:.2f}", x, y);
                            });
                    }
                }
            }
        }
        ImGui::Separator();
        ImGui::Text("匹配类型的全局触发器变量:");
        for (const auto& g : st.project.triggers.globals) {
            const bool typeMatch = (g.type == st.editingSlotExpectedType) ||
                                   (st.editingSlotExpectedType == "unit_list" && g.type == "unit_group");
            if (typeMatch) {
                const std::string label = g.isArray ? ("$ " + g.name + "[下标]") : ("$ " + g.name);
                if (ImGui::Selectable(label.c_str()) && st.editingExprSlot) {
                    std::string before = st.project.triggers.toJson();
                    *st.editingExprSlot = ExprNode::Var(g.name);
                    if (g.isArray) st.editingExprSlot->args = {ExprNode::Number(1)};
                    CommitTriggerEdit(st, "绑定全局变量 " + g.name, before);
                    ImGui::CloseCurrentPopup();
                }
            }
        }
        if (st.editingSlotExpectedType == "unit") {
            ImGui::Separator();
            ImGui::TextColored({0.45f, 0.88f, 1.0f, 1.0f}, "预摆场景单位标签（Unit Tag）:");
            ImGui::TextWrapped("提示：可在地图上给预摆单位设置标签（instanceTag），也可点击下方按钮直接在 3D 视口左键点选场景单位（无标签会自动生成）。绑定结果为表达式 `标签为 \"...\" 的单位`，运行时会转成 Engine.GetUnitByTag(tag)。");
            if (ImGui::Button("📍 在 3D 视口点击选择场景单位")) {
                const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(st.editingExprSlot);
                ImGui::CloseCurrentPopup();
                StartViewportUnitTagPick(st, "点击要引用的场景单位（自动赋予/读取标签）",
                    [&st, addr](const std::string& tag, float, float) {
                        if (tag.empty()) {
                            st.statusBanner = "未获取到单位标签，请重新点选";
                            return;
                        }
                        ExprNode* node = FindExprNodeByAddressInDoc(st.project.triggers, addr);
                        if (!node) {
                            st.statusBanner = "触发器已变更，未写入单位引用，请重试";
                            return;
                        }
                        std::string before = st.project.triggers.toJson();
                        if (st.project.apiRegistry.findById("expr.unit_by_tag") != nullptr) {
                            *node = ExprNode::Call("expr.unit_by_tag", {ExprNode::String(tag)});
                        } else {
                            *node = ExprNode::String(tag);
                        }
                        CommitTriggerEdit(st, "视口绑定单位标签 " + tag, before);
                        st.statusBanner = "已绑定场景单位标签: " + tag;
                    });
            }
        }
        if (st.editingSlotExpectedType == "string") {
            ImGui::Separator();
            ImGui::Text("地图对象引用（点选即绑定 ID）:");
            ImGui::BeginChild("EcaRefPicker", ImVec2(420.0f, 180.0f), true);
            auto bindRef = [&](const std::string& id) {
                if (!st.editingExprSlot) return;
                std::string before = st.project.triggers.toJson();
                *st.editingExprSlot = ExprNode::String(id);
                CommitTriggerEdit(st, "绑定引用 " + id, before);
                ImGui::CloseCurrentPopup();
            };
            if (ImGui::CollapsingHeader("区域 (Region)")) {
                for (const auto& r : st.project.terrain.regions())
                    if (!r.id.empty() && ImGui::Selectable(r.id.c_str())) bindRef(r.id);
            }
            if (ImGui::CollapsingHeader("镜头预设 (Camera)")) {
                for (const auto& cp : st.project.terrain.cameraPresets())
                    if (!cp.id.empty() && ImGui::Selectable(cp.id.c_str())) bindRef(cp.id);
            }
            if (ImGui::CollapsingHeader("触发器 (Trigger)")) {
                for (const auto& t : st.project.triggers.triggers)
                    if (!t.id.empty() && ImGui::Selectable(t.id.c_str())) bindRef(t.id);
            }
            if (ImGui::CollapsingHeader("任务 / 对话 / 波次 / 营地 / 交互物")) {
                for (const auto& q : st.project.quests) if (!q.id.empty() && ImGui::Selectable(q.id.c_str())) bindRef(q.id);
                for (const auto& d : st.project.dialogues) if (!d.id.empty() && ImGui::Selectable(d.id.c_str())) bindRef(d.id);
                for (const auto& w : st.project.waves) if (!w.id.empty() && ImGui::Selectable(w.id.c_str())) bindRef(w.id);
                for (const auto& c : st.project.creepCamps) if (!c.id.empty() && ImGui::Selectable(c.id.c_str())) bindRef(c.id);
                for (const auto& in : st.project.interactables) if (!in.id.empty() && ImGui::Selectable(in.id.c_str())) bindRef(in.id);
            }
            if (ImGui::CollapsingHeader("物编原型 (ObjectDB)")) {
                static const char* kRefKinds[] = {
                    "unit", "ability", "buff", "item", "set", "enchant", "talent", "loot_table",
                    "upgrade", "doodad", "destructible", "projectile", "sound", "mount",
                    "faction", "glyph", "rune"
                };
                for (const char* kind : kRefKinds) {
                    for (const auto* rec : st.project.objectDb.listByKind(kind)) {
                        if (!rec) continue;
                        const std::string label = std::string(kind) + ": " + rec->id;
                        if (ImGui::Selectable(label.c_str())) bindRef(rec->id);
                    }
                }
            }
            ImGui::EndChild();
        }
        ImGui::Separator();
        ImGui::Text("匹配返回类型的注册 API 表达式:");
        for (const auto* ex : st.project.apiRegistry.listExprByReturnType(st.editingSlotExpectedType)) {
            if (ImGui::Selectable((ex->displayTemplate + "  [" + ex->id + "]").c_str()) && st.editingExprSlot) {
                std::string before = st.project.triggers.toJson();
                *st.editingExprSlot = ExprNode::Call(ex->id, EcaTranspiler::MakeDefaultArgs(*ex));
                CommitTriggerEdit(st, "绑定表达式 " + ex->id, before);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::Separator();
        if (ImGui::Button("取消")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    } else if (!slotNavStack.empty()) {
        // 弹窗已关闭（或表达式指针即将失效）时清空下钻栈，避免悬空指针
        slotNavStack.clear();
        slotNavTypes.clear();
    }

    ImGui::End();
}

} // namespace wce::editor
