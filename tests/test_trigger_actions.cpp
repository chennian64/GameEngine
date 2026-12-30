#include "ScriptRuntime/EcaAst.hpp"
#include "ScriptRuntime/LuaSandboxVM.hpp"
#include "ScriptRuntime/TriggerApiRegistry.hpp"
#include "TestHarness.hpp"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

using namespace wce;

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    TriggerApiRegistry registry;
    WCE_EXPECT_TRUE(registry.loadFromFile(schemaDir / "trigger_api.json"));

    const std::vector<std::string> newActionIds = {
        "action.unit_stop", "action.unit_hold", "action.unit_face", "action.unit_set_owner",
        "action.unit_attack_unit", "action.unit_patrol",
        "action.camera_focus", "action.camera_focus_unit", "action.camera_reset",
        "action.camera_preset",
        "action.trigger_run", "action.trigger_enable", "action.trigger_disable",
        "action.region_add", "action.region_remove",
        "action.ui_message", "action.ui_leaderboard", "action.ui_leaderboard_hide",
        "action.ui_close_dialogue",
        "action.campaign_advance", "action.campaign_set_variable",
        "action.unit_group_create", "action.unit_group_add", "action.unit_group_remove",
        "action.unit_group_clear", "action.unit_group_add_in_range",
        "action.unit_patrol_route", "action.declare_victory", "action.declare_defeat",
        "action.create_quest", "action.open_dialogue"
    };

    for (const auto& id : newActionIds) {
        const auto* spec = registry.findById(id);
        WCE_EXPECT_TRUE(spec != nullptr);
        if (!spec) continue;
        WCE_EXPECT_EQ(spec->kind, std::string("action"));
        WCE_EXPECT_TRUE(!spec->luaSymbol.empty());
        auto args = EcaTranspiler::MakeDefaultArgs(*spec);
        WCE_EXPECT_EQ(args.size(), spec->params.size());
    }

    // All new actions plus cross-trigger calls must transpile into syntactically valid Lua.
    TriggerDocument doc;
    TriggerDef mainTrig;
    mainTrig.id = "trig.regression";
    mainTrig.name = "回归触发器";
    mainTrig.enabled = true;
    for (const auto& id : newActionIds) {
        const auto* spec = registry.findById(id);
        if (!spec) continue;
        StmtNode st;
        st.nodeId = doc.allocateNodeId();
        st.kind = StmtKind::ActionCall;
        st.apiOrVar = id;
        st.args = EcaTranspiler::MakeDefaultArgs(*spec);
        mainTrig.actions.push_back(std::move(st));
    }
    doc.triggers.push_back(std::move(mainTrig));

    TriggerDef disabledTrig;
    disabledTrig.id = "trig.disabled";
    disabledTrig.name = "默认禁用触发器";
    disabledTrig.enabled = false;
    StmtNode logAction;
    logAction.nodeId = doc.allocateNodeId();
    logAction.kind = StmtKind::ActionCall;
    logAction.apiOrVar = "action.log";
    logAction.args = {ExprNode::String("disabled")};
    disabledTrig.actions.push_back(std::move(logAction));
    doc.triggers.push_back(std::move(disabledTrig));

    auto tr = EcaTranspiler::Transpile(doc, registry, "triggers_gen.lua");
    WCE_EXPECT_TRUE(tr.ok);
    for (const auto& e : tr.errors) std::printf("transpile error: %s\n", e.c_str());
    WCE_EXPECT_TRUE(tr.luaSource.find("__WCE_TRIGGERS[\"trig.regression\"]") != std::string::npos);
    WCE_EXPECT_TRUE(tr.luaSource.find("__WCE_TRIGGER_ENABLED[\"trig.disabled\"] = false") != std::string::npos);
    WCE_EXPECT_TRUE(tr.luaSource.find("Engine.RunTrigger") != std::string::npos);
    WCE_EXPECT_TRUE(tr.luaSource.find("Engine.PatrolUnit") != std::string::npos);
    WCE_EXPECT_TRUE(tr.luaSource.find("Engine.SetLeaderboard") != std::string::npos);
    WCE_EXPECT_TRUE(tr.luaSource.find("Engine.CampaignAdvance") != std::string::npos);
    WCE_EXPECT_TRUE(tr.luaSource.find("Engine.SetCampaignVariable") != std::string::npos);
    WCE_EXPECT_TRUE(registry.findById("expr.campaign_variable") != nullptr);
    WCE_EXPECT_TRUE(registry.findById("expr.terrain_blight") != nullptr);
    WCE_EXPECT_TRUE(registry.findById("expr.unit_group_units") != nullptr);
    WCE_EXPECT_TRUE(registry.findById("expr.unit_group_count") != nullptr);
    WCE_EXPECT_TRUE(tr.luaSource.find("Engine.UnitGroupAdd") != std::string::npos);
    WCE_EXPECT_TRUE(tr.luaSource.find("Engine.UnitGroupAddInRange") != std::string::npos);
    WCE_EXPECT_TRUE(tr.luaSource.find("Engine.DeclareVictory") != std::string::npos);
    WCE_EXPECT_TRUE(tr.luaSource.find("Engine.DeclareDefeat") != std::string::npos);
    WCE_EXPECT_TRUE(tr.luaSource.find("Engine.SetAIPatrol") != std::string::npos);
    WCE_EXPECT_TRUE(registry.findById("event.unit_spawned") != nullptr);
    WCE_EXPECT_TRUE(registry.findById("expr.unit_max_mana") != nullptr);
    WCE_EXPECT_TRUE(registry.findById("expr.dungeon_total") != nullptr);
    if (const auto* regAdd = registry.findById("action.region_add")) {
        WCE_EXPECT_EQ(regAdd->params.size(), std::size_t{6});
    }

    // New tag / tech / UI event APIs & schema hints
    const std::vector<std::string> wave1Ids = {
        "action.set_unit_tag", "action.set_tech_availability",
        "expr.unit_by_tag", "expr.unit_tag", "expr.units_by_tag",
        "expr.ui_event_tag", "expr.is_tech_available"
    };
    for (const auto& id : wave1Ids) {
        const auto* spec = registry.findById(id);
        WCE_EXPECT_TRUE(spec != nullptr);
        if (!spec) continue;
        WCE_EXPECT_TRUE(!spec->luaSymbol.empty());
    }
    if (const auto* sw = registry.findById("action.set_weather")) {
        WCE_EXPECT_TRUE(!sw->params.empty());
        if (!sw->params.empty()) {
            const auto& opts = sw->params[0].enumOptions;
            WCE_EXPECT_TRUE(std::find(opts.begin(), opts.end(), "rain") != opts.end());
        }
    }
    if (const auto* cu = registry.findById("action.create_unit")) {
        bool foundPointXY = false;
        for (const auto& p : cu->params) {
            if (p.name == "x" || p.name == "y") {
                WCE_EXPECT_TRUE(p.pointXY);
                foundPointXY = true;
            }
        }
        WCE_EXPECT_TRUE(foundPointXY);
    }
    {
        TriggerDocument doc2;
        TriggerDef t2;
        t2.id = "trig.wave1";
        t2.enabled = true;
        for (const char* id : {"action.set_unit_tag", "action.set_tech_availability"}) {
            const auto* spec = registry.findById(id);
            if (!spec) continue;
            StmtNode st;
            st.nodeId = doc2.allocateNodeId();
            st.kind = StmtKind::ActionCall;
            st.apiOrVar = id;
            st.args = EcaTranspiler::MakeDefaultArgs(*spec);
            t2.actions.push_back(std::move(st));
        }
        StmtNode setVar;
        setVar.nodeId = doc2.allocateNodeId();
        setVar.kind = StmtKind::SetVar;
        setVar.apiOrVar = "tagged_unit";
        setVar.args = {ExprNode::Call("expr.unit_by_tag", {ExprNode::String("boss_1")})};
        t2.actions.push_back(std::move(setVar));
        doc2.triggers.push_back(std::move(t2));
        auto tr2 = EcaTranspiler::Transpile(doc2, registry, "wave1_gen.lua");
        WCE_EXPECT_TRUE(tr2.ok);
        WCE_EXPECT_TRUE(tr2.luaSource.find("Engine.GetUnitByTag(") != std::string::npos);
        WCE_EXPECT_TRUE(LuaSandboxVM::CheckSyntax(tr2.luaSource, "wave1_gen.lua", nullptr));
    }

    std::vector<uint8_t> bytecode;
    std::string compileErr;
    WCE_EXPECT_TRUE(LuaSandboxVM::CompileToBytecode(tr.luaSource, "triggers_gen.lua", bytecode, &compileErr));
    if (!compileErr.empty()) std::printf("lua compile error: %s\n", compileErr.c_str());
    WCE_EXPECT_TRUE(!bytecode.empty());

    std::printf("[PASS] test_trigger_actions\n");
    return 0;
}
