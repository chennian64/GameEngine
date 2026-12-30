#include "TestHarness.hpp"
#include "ScriptRuntime/EcaAst.hpp"
#include "ScriptRuntime/LuaSandboxVM.hpp"
#include "ScriptRuntime/TriggerApiRegistry.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>

namespace {

using namespace wce;

class MockSimHost : public ISimHost {
public:
    uint64_t tick = 0;
    int32_t score = 0;
    std::vector<uint64_t> recordedHandles;
    std::map<uint64_t, std::string> unitTags; // packed handle -> tag
    std::map<std::pair<int32_t, std::string>, bool> techAvail;

    uint64_t currentTick() const noexcept override { return tick; }
    EntityHandle createUnit(int32_t, std::string_view, float, float) override { return {1, 1}; }
    bool isUnitAlive(EntityHandle) const override { return true; }
    void killUnit(EntityHandle) override {}
    void removeUnit(EntityHandle) override {}
    bool getUnitPos(EntityHandle, float& x, float& y) const override { x = 1; y = 2; return true; }
    float getUnitHP(EntityHandle) const override { return 100.0f; }
    float getUnitMaxHP(EntityHandle) const override { return 100.0f; }
    void setUnitHP(EntityHandle, float) override {}
    int32_t getUnitOwner(EntityHandle) const override { return 1; }
    std::string getUnitProtoId(EntityHandle) const override { return "unit.base.melee"; }
    void orderMoveTo(EntityHandle, float, float) override {}
    void orderAttackMoveTo(EntityHandle, float, float) override {}
    void dealDamage(EntityHandle, EntityHandle, float) override {}
    void addBuff(EntityHandle, std::string_view, float) override {}
    void removeBuff(EntityHandle, std::string_view) override {}
    void castAbilityAtPoint(EntityHandle, std::string_view, float, float, int32_t) override {}
    std::vector<EntityHandle> getUnitsInRange(float, float, float, int32_t) const override { return {}; }
    bool getRegionCenter(std::string_view, float& x, float& y) const override { x = 0; y = 0; return true; }
    void addScore(int32_t, int32_t delta) override { score += delta; }
    int32_t getScore(int32_t) const override { return score; }
    float randomFloat(float lo, float) override { return lo; }
    void showFloatingText(std::string_view, float, float) override {}
    void playEffect(std::string_view, float, float) override {}

    EntityHandle getUnitByTag(std::string_view tag) const override {
        for (const auto& [packed, t] : unitTags) {
            if (t == tag) return EntityHandle::unpack(packed);
        }
        return kInvalidEntity;
    }
    std::vector<EntityHandle> getUnitsByTag(std::string_view tag) const override {
        std::vector<EntityHandle> out;
        for (const auto& [packed, t] : unitTags) {
            if (t == tag) out.push_back(EntityHandle::unpack(packed));
        }
        return out;
    }
    bool setUnitTag(EntityHandle h, std::string_view tag) override {
        if (!h.valid()) return false;
        unitTags[h.pack()] = std::string(tag);
        return true;
    }
    std::string getUnitTag(EntityHandle h) const override {
        auto it = unitTags.find(h.pack());
        return it != unitTags.end() ? it->second : std::string{};
    }
    void setTechAvailability(int32_t player, std::string_view protoId, bool available) override {
        techAvail[{player, std::string(protoId)}] = available;
    }
    bool isTechAvailable(int32_t player, std::string_view protoId) const override {
        auto it = techAvail.find({player, std::string(protoId)});
        return it != techAvail.end() ? it->second : true;
    }
};

} // namespace

int main() {
    using namespace wce;
    std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";

    // 1. Sandbox isolation (io, os, package, dofile, debug must all be nil!)
    {
        MockSimHost host;
        LuaSandboxVM vm;
        WCE_EXPECT_TRUE(vm.initialize(&host));
        std::string err;
        WCE_EXPECT_TRUE(vm.executeScript(R"(
            assert(io == nil, "io must be nil")
            assert(os == nil, "os must be nil")
            assert(package == nil, "package must be nil")
            assert(dofile == nil, "dofile must be nil")
            assert(debug == nil, "debug must be nil")
            assert(load == nil and loadstring == nil, "load must be nil")
            assert(string.dump == nil, "string.dump must be nil")
            Engine.AddScore(1, 7)
        )", "sandbox_check.lua", &err));
        WCE_EXPECT_EQ(host.score, 7);
    }

    // 1b. Unit group actions (unit_group_add/remove/clear + indexed count)
    {
        MockSimHost host;
        LuaSandboxVM vm;
        WCE_EXPECT_TRUE(vm.initialize(&host));
        std::string err;
        WCE_EXPECT_TRUE(vm.executeScript(R"(
            Engine.CreateUnitGroup("g")
            Engine.UnitGroupAdd("g", 101)
            Engine.UnitGroupAdd("g", 101)
            Engine.UnitGroupAdd("g", 202)
            assert(Engine.GetUnitGroupCount("g") == 2, "dedup group add")
            local t = Engine.GetUnitGroup("g")
            assert(#t == 2 and t[1] == 101 and t[2] == 202, "group order")
            Engine.UnitGroupRemove("g", 101)
            assert(Engine.GetUnitGroupCount("g") == 1, "group remove")
            Engine.UnitGroupAddInRange("g", 0, 0, 100, -1)
            assert(Engine.GetUnitGroupCount("g") == 1, "empty spatial query")
            Engine.UnitGroupClear("g")
            assert(Engine.GetUnitGroupCount("g") == 0, "group clear")
        )", "unit_group.lua", &err));
        if (!err.empty()) std::printf("unit_group error: %s\n", err.c_str());
    }

    // 2. Instruction quota infinite-loop circuit breaker (< 50ms, no hang/crash!)
    {
        MockSimHost host;
        LuaSandboxVM vm;
        SandboxConfig cfg;
        cfg.maxInstructionsPerResume = 50000;
        WCE_EXPECT_TRUE(vm.initialize(&host, cfg));
        auto t0 = std::chrono::steady_clock::now();
        std::string err;
        bool ok = vm.executeScript("while true do end", "inf_loop.lua", &err);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        WCE_EXPECT_TRUE(!ok);
        WCE_EXPECT_TRUE(err.find("quota") != std::string::npos);
        WCE_EXPECT_TRUE(ms < 100);
    }

    // 3. Hard memory limit enforcement
    {
        MockSimHost host;
        LuaSandboxVM vm;
        SandboxConfig cfg;
        cfg.maxMemoryBytes = 256 * 1024; // 256 KB strict cap
        WCE_EXPECT_TRUE(vm.initialize(&host, cfg));
        std::string err;
        bool ok = vm.executeScript(R"(
            local t = {}
            for i = 1, 100000 do t[i] = string.rep("ABCDEFGH", 32) end
        )", "oom_test.lua", &err);
        WCE_EXPECT_TRUE(!ok);
        WCE_EXPECT_TRUE(vm.memoryUsedBytes() <= cfg.maxMemoryBytes);
    }

    // 4. Reentrant Coroutine EventContext Snapshot Isolation across Wait()
    {
        MockSimHost host;
        LuaSandboxVM vm;
        WCE_EXPECT_TRUE(vm.initialize(&host));
        std::string err;
        WCE_EXPECT_TRUE(vm.executeScript(R"(
            Engine.RegisterEvent("OnCustom", function()
                local before = Engine.GetTriggeringUnit()
                Engine.Wait(0.5)
                local after = Engine.GetTriggeringUnit()
                assert(before == after, "EventContext clobbered across Wait!")
                Engine.AddScore(1, before)
            end)
        )", "reentrant.lua", &err));

        EventContext ctxA; ctxA.eventName = "OnCustom"; ctxA.triggeringUnit = EntityHandle{10, 1};
        EventContext ctxB; ctxB.eventName = "OnCustom"; ctxB.triggeringUnit = EntityHandle{25, 1};
        vm.dispatchEvent("OnCustom", ctxA);
        vm.tickScheduler(0); // Coroutine A runs, captures 10, yields for 15 ticks

        host.tick = 5;
        vm.dispatchEvent("OnCustom", ctxB);
        vm.tickScheduler(5); // Coroutine B runs while A is sleeping, captures 25, yields

        for (uint64_t t = 6; t <= 25; ++t) {
            host.tick = t;
            vm.tickScheduler(t);
        }
        WCE_EXPECT_EQ(vm.errors().size(), std::size_t{0});
        // Both coroutines preserved their exact packed handle values
        int32_t expected = static_cast<int32_t>(ctxA.triggeringUnit.pack()) + static_cast<int32_t>(ctxB.triggeringUnit.pack());
        WCE_EXPECT_EQ(host.score, expected);
    }

    // 5. ECA AST -> Lua Transpiler + SourceMap + Non-Blocking Breakpoint Debugger!
    {
        TriggerApiRegistry reg;
        WCE_EXPECT_TRUE(reg.loadFromFile(schemaDir / "trigger_api.json"));
        WCE_EXPECT_TRUE(reg.exportLuaTypeStubs().find("Engine.DealDamage") != std::string::npos);
        // P1-4: OnUnitLeaveRegion registered + expanded Engine binding coverage
        WCE_EXPECT_TRUE(reg.findById("event.unit_leave_region") != nullptr);
        WCE_EXPECT_TRUE(reg.findById("action.cast_ability_slot") != nullptr);
        WCE_EXPECT_TRUE(reg.findById("action.revive_hero") != nullptr);
        WCE_EXPECT_TRUE(reg.findById("expr.is_unit_alive") != nullptr);
        WCE_EXPECT_TRUE(reg.findById("expr.tick_count") != nullptr);
        WCE_EXPECT_TRUE(reg.listByKind("event").size() >= 19);
        WCE_EXPECT_TRUE(reg.listByKind("action").size() >= 60);
        WCE_EXPECT_TRUE(reg.listByKind("expr").size() >= 40);
        WCE_EXPECT_TRUE(reg.exportLuaTypeStubs().find("Engine.CastAbilitySlot") != std::string::npos);

        TriggerDocument doc;
        TriggerDef t;
        t.id = "trig_dbg";
        t.name = "Debug Test";
        t.events.push_back({"event.map_init", {}});

        StmtNode s1;
        s1.nodeId = doc.allocateNodeId(); // #1
        s1.kind = StmtKind::SetVar;
        s1.apiOrVar = "bonus";
        s1.args = {ExprNode::Number(42)};

        StmtNode s2;
        s2.nodeId = doc.allocateNodeId(); // #2 (we set breakpoint HERE!)
        s2.kind = StmtKind::ActionCall;
        s2.apiOrVar = "action.add_score";
        s2.args = {ExprNode::Number(1), ExprNode::Var("bonus")};

        StmtNode s3;
        s3.nodeId = doc.allocateNodeId(); // #3
        s3.kind = StmtKind::ActionCall;
        s3.apiOrVar = "action.add_score";
        s3.args = {ExprNode::Number(1), ExprNode::Number(8)};

        t.actions = {s1, s2, s3};
        doc.triggers.push_back(std::move(t));

        auto tr = EcaTranspiler::Transpile(doc, reg, "triggers_gen.lua");
        WCE_EXPECT_TRUE(tr.ok);
        WCE_EXPECT_TRUE(tr.sourceMap.findByAstNode("trig_dbg", s2.nodeId).has_value());

        MockSimHost host;
        LuaSandboxVM vm;
        WCE_EXPECT_TRUE(vm.initialize(&host));
        vm.setSourceMap(tr.sourceMap);
        WCE_EXPECT_TRUE(vm.executeScript(tr.luaSource, "triggers_gen.lua"));

        // Set AST breakpoint on ECA node #2
        vm.addAstBreakpoint("trig_dbg", s2.nodeId);

        EventContext initCtx; initCtx.eventName = "OnMapInit";
        vm.dispatchEvent("OnMapInit", initCtx);

        // Tick -> must pause non-blockingly at ECA node #2 BEFORE executing AddScore(bonus)!
        bool completed = vm.tickScheduler(0);
        WCE_EXPECT_TRUE(!completed);
        WCE_EXPECT_TRUE(vm.isPaused());
        WCE_EXPECT_EQ(host.score, 0);
        WCE_EXPECT_TRUE(vm.pauseInfo().has_value());
        WCE_EXPECT_EQ(vm.pauseInfo()->triggerId, std::string("trig_dbg"));
        WCE_EXPECT_EQ(vm.pauseInfo()->astNodeId, s2.nodeId);

        // Inspect live local variable 'bonus' == 42 while paused!
        bool foundBonus = false;
        for (const auto& lv : vm.pauseInfo()->locals) {
            if (lv.name == "bonus" && lv.value == "42") foundBonus = true;
        }
        WCE_EXPECT_TRUE(foundBonus);

        // Step Over -> executes node #2 (score becomes 42), pauses at node #3!
        vm.debuggerStepOver();
        completed = vm.tickScheduler(0);
        WCE_EXPECT_TRUE(!completed);
        WCE_EXPECT_TRUE(vm.isPaused());
        WCE_EXPECT_EQ(host.score, 42);
        WCE_EXPECT_EQ(vm.pauseInfo()->astNodeId, s3.nodeId);

        // Continue -> finishes node #3 (score becomes 50), coroutine completes!
        vm.debuggerContinue();
        completed = vm.tickScheduler(0);
        WCE_EXPECT_TRUE(completed);
        WCE_EXPECT_TRUE(!vm.isPaused());
        WCE_EXPECT_EQ(host.score, 50);
    }

    // 4. Conditional Breakpoints, Watch Expression Evaluation & Live Debug REPL!
    {
        MockSimHost host;
        LuaSandboxVM vm;
        WCE_EXPECT_TRUE(vm.initialize(&host));
        const char* src = R"(
Engine.RegisterEvent("OnMapInit", function()
    local total = 0
    for i = 1, 5 do
        total = total + i
        Engine.AddScore(1, i)
    end
end)
)";
        std::string err;
        WCE_EXPECT_TRUE(vm.executeScript(src, "custom.lua", &err));
        // Line 6 is `Engine.AddScore(1, i)` — break ONLY when `i == 4`!
        vm.addConditionalBreakpoint("custom.lua", 6, "i == 4");

        EventContext ctx; ctx.eventName = "OnMapInit";
        vm.dispatchEvent("OnMapInit", ctx);

        bool finished = vm.tickScheduler(0);
        WCE_EXPECT_TRUE(!finished);
        WCE_EXPECT_TRUE(vm.isPaused());
        WCE_EXPECT_TRUE(vm.pauseInfo().has_value());
        WCE_EXPECT_EQ(vm.pauseInfo()->sourceFile, std::string("custom.lua"));
        WCE_EXPECT_EQ(vm.pauseInfo()->luaLine, 6);
        // Iterations 1..3 already executed: 1+2+3 = 6!
        WCE_EXPECT_EQ(host.score, 6);

        // Watch expression evaluates local variables `i` and `total` inside the paused frame!
        auto w1 = vm.evalWatchExpression("i * 10 + total");
        WCE_EXPECT_TRUE(w1.ok);
        WCE_EXPECT_EQ(w1.value, std::string("50")); // i=4, total=1+2+3+4=10 -> 4*10+10 = 50!

        // Live Debug REPL command mutates Engine state cleanly
        auto r1 = vm.executeDebugCommand("Engine.AddScore(1, 100); return Engine.GetScore(1)");
        WCE_EXPECT_TRUE(r1.ok);
        WCE_EXPECT_EQ(host.score, 106);

        auto bps = vm.listBreakpoints();
        WCE_EXPECT_EQ(bps.size(), std::size_t{1});
        WCE_EXPECT_EQ(bps[0].hitCount, uint32_t{1});

        vm.debuggerContinue();
        WCE_EXPECT_TRUE(vm.tickScheduler(0));
        WCE_EXPECT_TRUE(!vm.isPaused());
        WCE_EXPECT_EQ(host.score, 115); // 106 + 4 + 5 = 115!
    }

    // 5. Unit tags, tech availability & UI event tag Lua bindings
    {
        MockSimHost host;
        LuaSandboxVM vm;
        WCE_EXPECT_TRUE(vm.initialize(&host));
        std::string err;

        EntityHandle u1{11, 1};
        EntityHandle u2{12, 1};
        std::string tagScript =
            "local u = " + std::to_string(u1.pack()) + "\n"
            "local other = " + std::to_string(u2.pack()) + "\n"
            "assert(Engine.SetUnitTag(u, 'boss_1') == true)\n"
            "assert(Engine.GetUnitByTag('boss_1') == u)\n"
            "assert(Engine.GetUnitTag(u) == 'boss_1')\n"
            "assert(#Engine.GetUnitsByTag('boss_1') == 1)\n"
            "assert(Engine.SetUnitTag(other, 'boss_1') == true)\n"
            "assert(#Engine.GetUnitsByTag('boss_1') == 2)\n"
            "assert(Engine.GetUnitByTag('nonexistent') == 0)\n"
            "Engine.SetTechAvailability(1, 'u1', false)\n"
            "assert(Engine.IsTechAvailable(1, 'u1') == false)\n"
            "assert(Engine.IsTechAvailable(1, 'u2') == true)\n";
        WCE_EXPECT_TRUE(vm.executeScript(tagScript, "tags_tech.lua", &err));

        // GetUiEventTag from EventContext (and empty outside event)
        WCE_EXPECT_TRUE(vm.executeScript(
            "Engine.RegisterEvent('OnUiButtonClick', function() Engine.AddScore(1, Engine.GetUiEventTag() == 'btn_attack' and 5 or 0) end)",
            "uiev.lua", &err));
        EventContext ctx;
        ctx.eventName = "OnUiButtonClick";
        ctx.uiEventTag = "btn_attack";
        vm.dispatchEvent("OnUiButtonClick", ctx);
        vm.tickScheduler(0);
        WCE_EXPECT_EQ(host.score, 5);
        WCE_EXPECT_TRUE(vm.executeScript("assert(Engine.GetUiEventTag() == '')", "uiev_empty.lua", &err));
    }

    std::cout << "test_script_runtime finished with " << wce::test::gFailures << " failures.\n";
    return wce::test::gFailures == 0 ? 0 : 1;
}
