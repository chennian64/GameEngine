#include "ScriptRuntime/AiScriptTemplates.hpp"
#include "ScriptRuntime/TriggerApiRegistry.hpp"
#include "SimCore/SimWorld.hpp"
#include "TestHarness.hpp"

#include <filesystem>
#include <iostream>
#include <memory>
#include <string>

using namespace wce;

namespace {

bool HasErrorContaining(const SimWorld& sim, const std::string& needle) {
    for (const auto& e : sim.scriptVM().errors()) {
        if (e.message.find(needle) != std::string::npos) return true;
    }
    return false;
}

} // namespace

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    ObjectDatabase db;
    WCE_EXPECT_TRUE(db.loadSchemaFile(schemaDir / "object_schema.json"));
    WCE_EXPECT_TRUE(db.loadObjectsFile(schemaDir / "builtin_prototypes.json", true));
    WCE_EXPECT_TRUE(db.loadObjectsFile(schemaDir / "class_prototypes.json", true));
    WCE_EXPECT_TRUE(db.loadObjectsFile(schemaDir / "wow_content_pack.json", true));

    WCE_EXPECT_TRUE(db.createDerived("unit.test.script_mob", "unit.base.melee") != nullptr);
    WCE_EXPECT_TRUE(db.setField("unit.test.script_mob", "ability_list", std::string("")));
    WCE_EXPECT_TRUE(db.setField("unit.test.script_mob", "ai_profile", std::string("guard_leash")));
    WCE_EXPECT_TRUE(db.setField("unit.test.script_mob", "max_hp", 4000.0));
    WCE_EXPECT_TRUE(db.setField("unit.test.script_mob", "acquire_range", 10.0));

    WCE_EXPECT_TRUE(db.createDerived("unit.test.script_boss", "unit.base.melee") != nullptr);
    WCE_EXPECT_TRUE(db.setField("unit.test.script_boss", "ability_list", std::string("")));
    WCE_EXPECT_TRUE(db.setField("unit.test.script_boss", "ai_profile", std::string("boss_caster")));
    WCE_EXPECT_TRUE(db.setField("unit.test.script_boss", "max_hp", 4000.0));
    WCE_EXPECT_TRUE(db.setField("unit.test.script_boss", "acquire_range", 10.0));
    const BakedObjectDB baked = db.bake();

    auto makeWorld = [&](uint32_t seed) {
        auto sim = std::make_unique<SimWorld>();
        TerrainMap ter;
        ter.resize(48, 48);
        ter.rebuildWalkabilityFromCliffs();
        WCE_EXPECT_TRUE(sim->initialize(baked, ter, seed));
        sim->startGame();
        return sim;
    };
    auto stepN = [&](SimWorld& sim, int n) {
        for (int t = 0; t < n; ++t) WCE_EXPECT_TRUE(sim.stepTick());
    };
    // Prey (player 1 hero) 8m from a hostile mob (player 2): the default AI always reacts to it.
    auto setupDuel = [&](uint32_t seed, EntityHandle& hero, EntityHandle& mob) {
        auto sim = makeWorld(seed);
        hero = sim->spawnHeroClass(1, "warrior", 18.0f, 10.0f);
        mob = sim->createUnit(2, "unit.test.script_mob", 10.0f, 10.0f);
        WCE_EXPECT_TRUE(hero.valid());
        WCE_EXPECT_TRUE(mob.valid());
        return sim;
    };
    auto loadLua = [&](SimWorld& sim, const std::string& src) {
        std::string err;
        const bool ok = sim.loadScriptSource(src, "ai.lua", {}, &err);
        if (!ok) std::cout << "loadScriptSource failed: " << err << "\n";
        WCE_EXPECT_TRUE(ok);
    };

    // 1. Documentation can never drift from the bindings: every documented Engine.* function exists.
    {
        auto sim = makeWorld(11);
        std::string src;
        for (const auto& d : kAiApiDocs) {
            src += std::string("assert(type(Engine.") + d.name + ") == 'function', 'missing Engine." + d.name + "')\n";
        }
        loadLua(*sim, src);
        WCE_EXPECT_TRUE(sim->scriptVM().errors().empty());
    }

    // 2. Baseline: without scripts the monster reacts to the hero.
    {
        EntityHandle hero, mob;
        auto sim = setupDuel(21, hero, mob);
        stepN(*sim, 30);
        WCE_EXPECT_TRUE(sim->getUnitAIState(mob) != "Idle");
    }

    // 3. Takeover: a handler returning true replaces the built-in AI (monster stays Idle, handler ran).
    {
        EntityHandle hero, mob;
        auto sim = setupDuel(22, hero, mob);
        loadLua(*sim, R"(Engine.RegisterAI("monster", function(u, kind)
            assert(kind == "monster")
            assert(Engine.GetTriggeringUnit() == u)
            Engine.AddScore(1, 1)
            return true
        end))");
        stepN(*sim, 60);
        WCE_EXPECT_TRUE(sim->getScore(1) >= 5);
        WCE_EXPECT_TRUE(sim->getUnitAIState(mob) == "Idle");
        WCE_EXPECT_TRUE(sim->scriptVM().errors().empty());
    }

    // 4. Fall-through: returning false/nil hands the think back to the built-in AI.
    {
        EntityHandle hero, mob;
        auto sim = setupDuel(23, hero, mob);
        loadLua(*sim, R"(Engine.RegisterAI(function(u, kind) Engine.AddScore(1, 1) end))"); // scope defaults to "*"
        stepN(*sim, 30);
        WCE_EXPECT_TRUE(sim->getScore(1) >= 2);
        WCE_EXPECT_TRUE(sim->getUnitAIState(mob) != "Idle");
    }

    // 5. Priority: exact prototype id > category > "*"; the first handler that takes over wins.
    {
        EntityHandle hero, mob;
        auto sim = setupDuel(24, hero, mob);
        loadLua(*sim, R"(
            Engine.RegisterAI("*", function(u) Engine.AddScore(1, 1000) return false end)
            Engine.RegisterAI("monster", function(u) Engine.AddScore(1, 1) return true end)
            Engine.RegisterAI("unit.test.script_mob", function(u) Engine.AddScore(1, 100000) return true end)
        )");
        stepN(*sim, 60);
        const int32_t score = sim->getScore(1);
        WCE_EXPECT_TRUE(score >= 100000);
        WCE_EXPECT_EQ(score % 100000, 0); // neither "monster" (+1) nor "*" (+1000) ever ran
    }

    // 6. Boss category + the built-in boss template loads and runs cleanly.
    {
        auto sim = makeWorld(25);
        sim->spawnHeroClass(1, "warrior", 18.0f, 10.0f);
        EntityHandle boss = sim->createUnit(2, "unit.test.script_boss", 10.0f, 10.0f);
        WCE_EXPECT_TRUE(boss.valid());
        loadLua(*sim, R"(Engine.RegisterAI("boss", function(u, kind) assert(kind == "boss") Engine.AddScore(1, 1) return true end))");
        stepN(*sim, 30);
        WCE_EXPECT_TRUE(sim->getScore(1) >= 2);
        WCE_EXPECT_TRUE(sim->scriptVM().errors().empty());
    }

    // 7. Every shipped template is valid Lua and runs without script errors.
    for (const auto& tpl : kAiScriptTemplates) {
        int32_t line = -1;
        std::string msg;
        WCE_EXPECT_TRUE(LuaSandboxVM::CheckSyntax(tpl.source, "tpl.lua", &line, &msg));
        auto sim = makeWorld(26);
        sim->spawnHeroClass(1, "warrior", 18.0f, 10.0f);
        sim->createUnit(2, "unit.test.script_mob", 10.0f, 10.0f);
        sim->createUnit(2, "unit.test.script_boss", 12.0f, 12.0f);
        sim->setHeroAutoAI(1, true);
        loadLua(*sim, tpl.source);
        stepN(*sim, 90);
        if (!sim->scriptVM().errors().empty()) {
            std::cout << "template '" << tpl.title << "' error: " << sim->scriptVM().errors().front().message << "\n";
        }
        WCE_EXPECT_TRUE(sim->scriptVM().errors().empty());
    }

    // 8. Faulty handlers are contained: errors are reported, the handler is disabled, the sim keeps ticking.
    {
        EntityHandle hero, mob;
        auto sim = setupDuel(27, hero, mob);
        loadLua(*sim, R"(Engine.RegisterAI("monster", function(u) error("boom") end))");
        stepN(*sim, 120);
        WCE_EXPECT_TRUE(HasErrorContaining(*sim, "boom"));
        WCE_EXPECT_TRUE(HasErrorContaining(*sim, "disabled"));
        WCE_EXPECT_TRUE(sim->scriptVM().errors().size() <= 6); // not one error per think forever
        WCE_EXPECT_TRUE(sim->getUnitAIState(mob) != "Idle");    // default AI took over after the faults
    }
    {
        EntityHandle hero, mob;
        auto sim = setupDuel(28, hero, mob);
        loadLua(*sim, R"(Engine.RegisterAI("monster", function(u) Engine.Wait(1) return true end))");
        stepN(*sim, 20);
        WCE_EXPECT_TRUE(HasErrorContaining(*sim, "Wait"));
    }
    {
        EntityHandle hero, mob;
        auto sim = setupDuel(29, hero, mob);
        loadLua(*sim, R"(Engine.RegisterAI("monster", function(u) while true do end end))");
        stepN(*sim, 20); // must not hang the tick
        WCE_EXPECT_TRUE(HasErrorContaining(*sim, "quota"));
    }

    // 9. Hot reload replaces handlers instead of stacking them.
    {
        EntityHandle hero, mob;
        auto sim = setupDuel(30, hero, mob);
        const std::string src = R"(Engine.RegisterAI("monster", function(u) Engine.AddScore(1, 1) return true end))";
        loadLua(*sim, src);
        loadLua(*sim, src);
        loadLua(*sim, src);
        stepN(*sim, 7); // exactly one monster think (6-tick cadence)
        WCE_EXPECT_EQ(sim->getScore(1), 1);
    }

    // 10. AI parameter / targeting API (host level).
    {
        EntityHandle hero, mob;
        auto sim = setupDuel(31, hero, mob);
        EntityHandle near = sim->createUnit(1, "unit.base.melee", 13.0f, 10.0f);
        stepN(*sim, 2);

        WCE_EXPECT_TRUE(sim->getUnitAIProfile(mob) == "guard_leash");
        WCE_EXPECT_TRUE(sim->setUnitAIProfile(mob, "boss_caster"));
        WCE_EXPECT_TRUE(sim->getUnitAIProfile(mob) == "boss_caster");
        WCE_EXPECT_TRUE(!sim->setUnitAIProfile(mob, "no_such_profile"));
        WCE_EXPECT_TRUE(sim->getUnitAIProfile(hero) == "player_controlled");
        WCE_EXPECT_TRUE(sim->setUnitAIProfile(hero, "guard_leash")); // enemy/NPC heroes can be switched to AI profiles
        WCE_EXPECT_TRUE(sim->getUnitAIProfile(hero) == "guard_leash");
        WCE_EXPECT_TRUE(sim->setUnitAIProfile(hero, "player_controlled"));
        EntityHandle tower = sim->createUnit(1, "unit.base.tower", 35.0f, 35.0f);
        WCE_EXPECT_TRUE(tower.valid());
        WCE_EXPECT_TRUE(!sim->setUnitAIProfile(tower, "guard_leash")); // structures are never AI-steered

        WCE_EXPECT_TRUE(sim->setUnitAIScript(mob, "custom_tag"));
        WCE_EXPECT_TRUE(sim->getUnitAIScript(mob) == "custom_tag");
        WCE_EXPECT_TRUE(sim->setUnitAIScript(mob, ""));
        WCE_EXPECT_TRUE(sim->getUnitAIScript(mob).empty());

        float hx = 0.0f, hy = 0.0f;
        WCE_EXPECT_TRUE(sim->setAIHome(mob, 5.0f, 6.0f));
        WCE_EXPECT_TRUE(sim->getAIHome(mob, hx, hy));
        WCE_EXPECT_NEAR(hx, 5.0f, 0.001f);
        WCE_EXPECT_NEAR(hy, 6.0f, 0.001f);
        WCE_EXPECT_TRUE(sim->setAILeashRange(mob, 22.0f));
        WCE_EXPECT_NEAR(sim->getAILeashRange(mob), 22.0f, 0.001f);
        WCE_EXPECT_TRUE(sim->setAIFleeHpRatio(mob, 0.4f));
        WCE_EXPECT_TRUE(sim->setAIPatrol(mob, {1.0f, 2.0f, 3.0f, 4.0f}));
        WCE_EXPECT_TRUE(sim->setAIEnraged(mob, true));
        WCE_EXPECT_TRUE(sim->isAIEnraged(mob));
        WCE_EXPECT_TRUE(sim->setUnitAIState(mob, "Flee"));
        WCE_EXPECT_TRUE(sim->getUnitAIState(mob) == "Flee");
        WCE_EXPECT_TRUE(!sim->setUnitAIState(mob, "Dancing"));

        sim->addAIThreat(mob, hero, 50.0f);
        WCE_EXPECT_NEAR(sim->getAIThreat(mob, hero), 50.0f, 0.001f);
        sim->clearAIThreat(mob);
        WCE_EXPECT_NEAR(sim->getAIThreat(mob, hero), 0.0f, 0.001f);

        // Enemies of the mob (player 2): `near` at 3m, `hero` at 8m -> sorted by distance.
        const auto enemies = sim->getEnemiesInRange(mob, 12.0f);
        WCE_EXPECT_EQ(static_cast<int>(enemies.size()), 2);
        if (enemies.size() == 2) {
            WCE_EXPECT_TRUE(enemies[0] == near);
            WCE_EXPECT_TRUE(enemies[1] == hero);
        }
        WCE_EXPECT_TRUE(sim->findNearestEnemy(mob, 12.0f) == near);
        WCE_EXPECT_TRUE(!sim->findNearestEnemy(mob, 1.0f).valid());

        WCE_EXPECT_TRUE(sim->getUnitAbilityCount(hero) > 0);
        WCE_EXPECT_TRUE(!sim->getUnitAbilityId(hero, 0).empty());
        WCE_EXPECT_TRUE(sim->getUnitAbilityId(hero, 99).empty());
        WCE_EXPECT_TRUE(sim->orderStop(mob));
        WCE_EXPECT_TRUE(sim->getUnitOrderKind(mob) == "Idle");
        sim->orderMoveTo(mob, 15.0f, 15.0f);
        WCE_EXPECT_TRUE(sim->getUnitOrderKind(mob) == "Move");
        WCE_EXPECT_TRUE(sim->getUnitAttackRange(mob) > 0.0f);
        WCE_EXPECT_TRUE(sim->getUnitAcquireRange(mob) > 0.0f);
        WCE_EXPECT_TRUE(sim->setUnitTarget(mob, hero));
        WCE_EXPECT_TRUE(sim->getUnitTarget(mob) == hero);
    }

    // 11. The same API from Lua: perception + parameters.
    {
        EntityHandle hero, mob;
        auto sim = setupDuel(32, hero, mob);
        loadLua(*sim, R"(Engine.RegisterAI("monster", function(u)
            local foe = Engine.FindNearestEnemy(u, 15)
            if foe ~= 0 then Engine.AddScore(1, 1) end
            if #Engine.GetEnemiesInRange(u, 15) >= 1 then Engine.AddScore(1, 100) end
            Engine.SetAILeashRange(u, 33)
            Engine.SetAIPatrol(u, {{1, 1}, {2, 2}})
            Engine.AddThreat(u, foe, 5)
            assert(Engine.GetThreat(u, foe) >= 5)
            assert(Engine.GetAIProfile(u) == "guard_leash")
            return true
        end))");
        stepN(*sim, 30);
        WCE_EXPECT_TRUE(sim->getScore(1) >= 101);
        WCE_EXPECT_NEAR(sim->getAILeashRange(mob), 33.0f, 0.001f);
        WCE_EXPECT_TRUE(sim->scriptVM().errors().empty());
    }

    // 12. Hero auto-pilot takeover; Engine.HeroAutoManage re-uses the built-in housekeeping.
    {
        auto sim = makeWorld(41);
        EntityHandle hero = sim->spawnHeroClass(1, "warrior", 20.0f, 20.0f);
        sim->setHeroAutoAI(1, true);
        loadLua(*sim, R"(Engine.RegisterAI("hero", function(h, kind)
            assert(kind == "hero")
            Engine.AddScore(1, 1)
            return true
        end))");
        stepN(*sim, 90);
        auto v = sim->inspectUnit(hero);
        WCE_EXPECT_TRUE(v.has_value());
        WCE_EXPECT_TRUE(v->skillPoints > 0); // built-in point spending was skipped
        WCE_EXPECT_TRUE(sim->getScore(1) >= 3);
    }
    {
        auto sim = makeWorld(42);
        EntityHandle hero = sim->spawnHeroClass(1, "warrior", 20.0f, 20.0f);
        sim->setHeroAutoAI(1, true);
        loadLua(*sim, R"(Engine.RegisterAI("hero", function(h) Engine.HeroAutoManage(h) return true end))");
        stepN(*sim, 90);
        auto v = sim->inspectUnit(hero);
        WCE_EXPECT_TRUE(v.has_value());
        WCE_EXPECT_EQ(v->skillPoints, 0);
    }

    // 13. Companion heroes: "companion" and "hero" scopes both reach them.
    {
        auto sim = makeWorld(43);
        EntityHandle main = sim->spawnHeroClass(1, "warrior", 20.0f, 20.0f);
        WCE_EXPECT_TRUE(main.valid());
        EntityHandle comp = sim->recruitCompanionHero(1, "mage", 22.0f, 20.0f);
        WCE_EXPECT_TRUE(comp.valid());
        loadLua(*sim, R"(Engine.RegisterAI("companion", function(u, kind)
            assert(kind == "companion")
            Engine.AddScore(2, 1)
            return true
        end))");
        stepN(*sim, 60);
        WCE_EXPECT_TRUE(sim->getScore(2) >= 2);
        WCE_EXPECT_TRUE(sim->scriptVM().errors().empty());
    }

    // 14. Determinism: identical seed + identical AI script => identical world hash.
    {
        uint64_t hashes[2] = {0, 0};
        for (int run = 0; run < 2; ++run) {
            EntityHandle hero, mob;
            auto sim = setupDuel(51, hero, mob);
            loadLua(*sim, R"(Engine.RegisterAI("monster", function(u)
                local foe = Engine.FindNearestEnemy(u, 15)
                if foe ~= 0 then
                    Engine.OrderAttackUnit(u, foe)
                    Engine.AutoCastAbilities(u, foe)
                    return true
                end
                return false
            end))");
            stepN(*sim, 150);
            hashes[run] = sim->computeWorldHash();
        }
        WCE_EXPECT_TRUE(hashes[0] == hashes[1]);
    }

    // 15. Prototype & per-instance ai_script tag: serialization roundtrip + highest priority + NPC hero takeover.
    {
        ObjectDatabase tagDb = db;
        WCE_EXPECT_TRUE(tagDb.createDerived("unit.test.tagged_mob", "unit.test.script_mob") != nullptr);
        WCE_EXPECT_TRUE(tagDb.setField("unit.test.tagged_mob", "ai_script", std::string("proto_tag_ai")));
        const BakedObjectDB baked1 = tagDb.bake();
        const auto bin = baked1.serializeBinary();
        BakedObjectDB baked2;
        WCE_EXPECT_TRUE(baked2.deserializeBinary(bin));
        const auto* uProto = baked2.getUnitById(ProtoId("unit.test.tagged_mob"));
        WCE_EXPECT_TRUE(uProto != nullptr);
        if (uProto) WCE_EXPECT_EQ(uProto->aiScript, std::string("proto_tag_ai"));

        TerrainMap ter;
        ter.resize(40, 40);
        ter.rebuildWalkabilityFromCliffs();
        UnitPlacement placedMob;
        placedMob.protoId = "unit.test.tagged_mob";
        placedMob.owner = 2;
        placedMob.x = 10.0f;
        placedMob.y = 10.0f;
        placedMob.aiScript = "instance_tag_ai"; // overrides prototype's "proto_tag_ai"
        ter.unitPlacements().push_back(placedMob);

        UnitPlacement placedNpcHero;
        placedNpcHero.protoId = "unit.hero.warrior";
        placedNpcHero.owner = 2;
        placedNpcHero.x = 12.0f;
        placedNpcHero.y = 10.0f;
        placedNpcHero.aiScript = "npc_hero_ai"; // player_controlled profile, still runs bound AI script!
        ter.unitPlacements().push_back(placedNpcHero);

        // Verify TerrainMap binary & JSON roundtrips preserve aiScript.
        TerrainMap terFromBin, terFromJson;
        WCE_EXPECT_TRUE(terFromBin.deserializeBinary(ter.serializeBinary()));
        WCE_EXPECT_EQ(terFromBin.unitPlacements().size(), std::size_t(2));
        WCE_EXPECT_EQ(terFromBin.unitPlacements()[0].aiScript, std::string("instance_tag_ai"));
        WCE_EXPECT_EQ(terFromBin.unitPlacements()[1].aiScript, std::string("npc_hero_ai"));
        WCE_EXPECT_TRUE(terFromJson.fromJson(ter.toJson()));
        WCE_EXPECT_EQ(terFromJson.unitPlacements().size(), std::size_t(2));
        WCE_EXPECT_EQ(terFromJson.unitPlacements()[0].aiScript, std::string("instance_tag_ai"));
        WCE_EXPECT_EQ(terFromJson.unitPlacements()[1].aiScript, std::string("npc_hero_ai"));

        auto sim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(sim->initialize(baked2, terFromBin, 77));
        sim->startGame();
        loadLua(*sim, R"(
            Engine.RegisterAI("unit.test.tagged_mob", function(u) Engine.AddScore(1, 1) return true end)
            Engine.RegisterAI("proto_tag_ai", function(u) Engine.AddScore(1, 10) return true end)
            Engine.RegisterAI("instance_tag_ai", function(u)
                assert(Engine.GetUnitAIScript(u) == "instance_tag_ai")
                Engine.AddScore(1, 1000)
                return true
            end)
            Engine.RegisterAI("npc_hero_ai", function(u, kind)
                assert(kind == "hero")
                Engine.AddScore(2, 1)
                return true
            end)
        )");
        stepN(*sim, 30);
        WCE_EXPECT_TRUE(sim->getScore(1) >= 1000);
        WCE_EXPECT_EQ(sim->getScore(1) % 1000, 0); // instance_tag_ai beat proto_tag_ai and protoId
        WCE_EXPECT_TRUE(sim->getScore(2) >= 2);    // npc_hero_ai ran even with heroAutoAI off
        WCE_EXPECT_TRUE(sim->scriptVM().errors().empty());
    }

    // 16. trigger_api.json exposes AI actions/exprs and LuaLS stubs include Engine.RegisterAI.
    {
        TriggerApiRegistry reg;
        std::string err;
        WCE_EXPECT_TRUE(reg.loadFromFile(schemaDir / "trigger_api.json", &err));
        WCE_EXPECT_TRUE(reg.findById("action.ai_set_profile") != nullptr);
        WCE_EXPECT_TRUE(reg.findById("action.ai_set_script") != nullptr);
        WCE_EXPECT_TRUE(reg.findById("action.ai_set_hero_auto") != nullptr);
        WCE_EXPECT_TRUE(reg.findById("expr.ai_find_nearest_enemy") != nullptr);
        const std::string stubs = reg.exportLuaTypeStubs();
        WCE_EXPECT_TRUE(stubs.find("function Engine.RegisterAI") != std::string::npos);
        WCE_EXPECT_TRUE(stubs.find("function Engine.SetUnitAIScript") != std::string::npos);
        WCE_EXPECT_TRUE(stubs.find("function Engine.SetAIPatrol") != std::string::npos);
    }

    std::cout << "test_script_ai finished with " << wce::test::gFailures << " failures.\n";
    return wce::test::gFailures == 0 ? 0 : 1;
}
