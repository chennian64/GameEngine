#include "TestHarness.hpp"
#include "AssetPacker/MapPacker.hpp"
#include "SimCore/NavMeshAndRvo.hpp"
#include "SimCore/ReplayAndLockstep.hpp"
#include "SimCore/SimWorld.hpp"

#include <filesystem>
#include <memory>
#include <set>
#include <unordered_map>

#include <set>

__declspec(noinline) static void RunClassicDungeonBossTests(wce::ObjectDatabase& objDb) {
    using namespace wce;
        const char* expectedBossByTheme[kDungeonThemeCount] = {
            "unit.boss.scarlet_commander", "unit.wow.ragnaros", "unit.wow.lich_king", "unit.boss.tichondrius",
            "unit.wow.illidan", "unit.boss.kelthuzad", "unit.boss.kiljaeden", "unit.boss.archimonde",
            "unit.boss.nefarian", "unit.boss.onyxia", "unit.boss.cthun", "unit.boss.kaelthas", "unit.boss.vashj",
        };
        WCE_EXPECT_EQ(kDungeonThemeCount, 13);
        const BakedObjectDB dungeonBaked = objDb.bake();
        for (int t = 0; t < kDungeonThemeCount; ++t) {
            auto th = static_cast<DungeonTheme>(t);
            auto la = DungeonGenerator::Generate(th, 7, DungeonDifficulty::Heroic, Affix_None, 20261227ULL);
            auto lb = DungeonGenerator::Generate(th, 7, DungeonDifficulty::Heroic, Affix_None, 20261227ULL);
            auto lc = DungeonGenerator::Generate(th, 7, DungeonDifficulty::Heroic, Affix_None, 20261228ULL);
            WCE_EXPECT_TRUE(la.terrain.serializeBinary() == lb.terrain.serializeBinary());
            WCE_EXPECT_TRUE(la.terrain.serializeBinary() != lc.terrain.serializeBinary());

            bool hasExpectedBoss = false;
            std::set<std::string> mobSpecies;
            for (const auto& up : la.terrain.unitPlacements()) {
                if (up.protoId == expectedBossByTheme[t] && up.owner == 7) hasExpectedBoss = true;
                if (up.owner == 7 && up.protoId != expectedBossByTheme[t]) mobSpecies.insert(up.protoId);
            }
            WCE_EXPECT_TRUE(hasExpectedBoss);
            WCE_EXPECT_TRUE(mobSpecies.size() >= 1u);

            // Live entry via enterRandomDungeon (also verifies theme clamp allows 0..12)
            TerrainMap tBase;
            tBase.resize(32, 32);
            auto dSimPtr = std::make_unique<SimWorld>();
            SimWorld& dSim = *dSimPtr;
            WCE_EXPECT_TRUE(dSim.initialize(objDb.bake(), tBase, 5150 + t));
            dSim.startGame();
            EntityHandle dHero = dSim.spawnHeroClass(1, "paladin", 6.0f, 6.0f);
            WCE_EXPECT_TRUE(dHero.valid());
            dSim.addHeroExp(dHero, 1000000); // Lv.40 解锁英雄难度
            WCE_EXPECT_TRUE(dSim.enterRandomDungeon(t, 6, static_cast<int32_t>(DungeonDifficulty::Heroic), Affix_None, 9911ULL));
            WCE_EXPECT_TRUE(dSim.dungeonState().active);
            EntityHandle bossH = kInvalidEntity;
            for (EntityHandle h : dSim.allAliveUnits()) {
                if (dSim.getUnitProtoId(h) == expectedBossByTheme[t]) { bossH = h; break; }
            }
            WCE_EXPECT_TRUE(bossH.valid());
            auto bv = dSim.inspectUnit(bossH);
            WCE_EXPECT_TRUE(bv && bv->unitRank == UnitRank::Boss);
            const auto* bProto = dungeonBaked.getUnitById(ProtoId(expectedBossByTheme[t]));
            WCE_EXPECT_TRUE(bProto != nullptr);
            if (bProto && bv) {
                WCE_EXPECT_TRUE(bProto->abilityList.size() >= 4u);
                for (const auto& abId : bProto->abilityList) {
                    WCE_EXPECT_TRUE(dungeonBaked.getAbilityById(ProtoId(abId)) != nullptr);
                }
            }
            // Killing the dungeon's raid boss marks dungeon completed
            if (bossH.valid()) {
                dSim.dealDamage(kInvalidEntity, bossH, 1.0e7f);
                WCE_EXPECT_TRUE(dSim.dungeonState().bossDefeated && dSim.dungeonState().completed);
            }
        }

        // New Boss 3D models baked into unit protos
        BakedObjectDB bakedNew = objDb.bake();
        const char* newBossIds[] = {"unit.boss.onyxia", "unit.boss.cthun", "unit.boss.kaelthas", "unit.boss.vashj"};
        const char* newBossModels[] = {"onyxia", "cthun", "kaelthas", "vashj"};
        for (int i = 0; i < 4; ++i) {
            const auto* up = bakedNew.getUnitById(ProtoId(newBossIds[i]));
            WCE_EXPECT_TRUE(up != nullptr);
            if (up) {
                WCE_EXPECT_EQ(up->modelKind, std::string(newBossModels[i]));
                WCE_EXPECT_TRUE(up->aiProfile == AIProfile::BossCaster);
                WCE_EXPECT_TRUE(up->unitRank == UnitRank::Boss);
            }
            WCE_EXPECT_TRUE(bakedNew.getLootTableById(ProtoId(bakedNew.getUnitById(ProtoId(newBossIds[i]))->lootTableId)) != nullptr);
        }
        // Signature loot items & loot tables exist
        const char* sigItems[] = {
            "item.classic.dragon_tooth_pendant", "item.classic.onyxia_scale_cloak", "item.classic.cthun_eye_staff",
            "item.classic.mishundare_crown", "item.classic.kt_flamestrike_blade", "item.classic.vashj_cobra_fang",
        };
        for (const char* iid : sigItems) WCE_EXPECT_TRUE(bakedNew.getItemById(ProtoId(iid)) != nullptr);
        const char* lootIds[] = {"loot.classic.onyxia", "loot.classic.cthun", "loot.classic.kaelthas", "loot.classic.vashj"};
        for (const char* lid : lootIds) {
            const auto* lt = bakedNew.getLootTableById(ProtoId(lid));
            WCE_EXPECT_TRUE(lt != nullptr && !lt->entries.empty());
        }

        {
        TerrainMap ter7;
        ter7.resize(24, 24);
        ter7.rebuildWalkabilityFromCliffs();
        auto sim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(sim->initialize(objDb.bake(), ter7, 2026));
        sim->startGame();
        EntityHandle hero = sim->createUnit(1, "unit.base.hero", 8.0f, 12.0f);
        EntityHandle ccBoss = sim->createUnit(2, "unit.base.boss_warlord", 20.0f, 4.0f);
        // Boss CC Immunity: Boss ignores polymorph/stun/silence/disarm/taunt/root/slow & knockback,
        // but STILL takes direct skill damage and DoT damage! (park Boss away from hero afterwards)
        {
            float bx = 20.0f, by = 4.0f;
            sim->setUnitPosition(ccBoss, {bx, by});
            sim->setUnitPosition(hero, {bx - 2.0f, by});
            sim->stepTick();
            WCE_EXPECT_TRUE(!sim->polymorphUnit(ccBoss, 5.0f));
            WCE_EXPECT_TRUE(!sim->isUnitPolymorphed(ccBoss));
            sim->castAbilityAtPoint(hero, "ability.base.polymorph", bx, by, 1);
            WCE_EXPECT_TRUE(!sim->isUnitPolymorphed(ccBoss));
            sim->addBuffFromSource(hero, ccBoss, "buff.base.stun", 4.0f);
            sim->addBuffFromSource(hero, ccBoss, "buff.base.silence", 4.0f);
            sim->addBuffFromSource(hero, ccBoss, "buff.base.disarm", 4.0f);
            sim->addBuffFromSource(hero, ccBoss, "buff.base.taunt", 4.0f);
            WCE_EXPECT_TRUE(!sim->buildSnapshotNow().units.empty());
            for (const auto& u : sim->buildSnapshotNow().units) {
                if (u.handle == ccBoss) {
                    WCE_EXPECT_TRUE(!u.isStunned && !u.isPolymorphed && !u.isRooted);
                }
            }
            // Entangle: no root, DoT still damages Boss
            sim->castAbilityAtPoint(hero, "ability.base.entangling_roots", bx, by, 1);
            WCE_EXPECT_TRUE(!sim->isUnitRooted(ccBoss));
            float bossHpAfterRootCast = sim->getUnitHP(ccBoss);
            sim->setUnitPosition(ccBoss, {bx, by});
            // Thunder Clap: knockback immune + full skill damage + slow immunity
            float kbHp0 = sim->getUnitHP(ccBoss);
            sim->castAbilityAtPoint(hero, "ability.wow.thunder_clap", bx, by, 1);
            WCE_EXPECT_TRUE(sim->getUnitHP(ccBoss) < kbHp0);
            for (int t = 0; t < 30; ++t) {
                sim->setUnitPosition(ccBoss, {bx, by});
                sim->setUnitPosition(hero, {bx - 2.0f, by});
                WCE_EXPECT_TRUE(sim->stepTick());
            }
            WCE_EXPECT_TRUE(sim->getUnitHP(ccBoss) < bossHpAfterRootCast);
            // Park Boss far away from hero after test
            sim->setUnitPosition(hero, {4.0f, 20.0f});
            sim->setUnitPosition(ccBoss, {20.0f, 4.0f});
        }

    }

    // Execute all 16 new Boss signature skills in an arena with nearby enemies: no crash, cooldowns set, summons/AoE work.
        TerrainMap arenaTer;
        arenaTer.resize(64, 64);
        for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) arenaTer.setCliffAt(x, y, 0);
        arenaTer.rebuildWalkabilityFromCliffs();
        auto arenaPtr = std::make_unique<SimWorld>();
        SimWorld& arena = *arenaPtr;
        WCE_EXPECT_TRUE(arena.initialize(bakedNew, arenaTer, 12345));
        arena.startGame();
        for (int i = 0; i < 4; ++i) {
            EntityHandle boss = arena.createUnit(7, newBossIds[i], 30.0f, 30.0f);
            WCE_EXPECT_TRUE(boss.valid());
            EntityHandle foe = arena.createUnit(1, "unit.base.melee", 33.0f, 32.0f);
            WCE_EXPECT_TRUE(foe.valid());
            const auto* up = bakedNew.getUnitById(ProtoId(newBossIds[i]));
            for (const auto& abId : up->abilityList) {
                const auto* ab = bakedNew.getAbilityById(ProtoId(abId));
                WCE_EXPECT_TRUE(ab != nullptr);
                const std::size_t aliveBefore = arena.aliveUnitCount();
                arena.castAbilityAtPoint(boss, abId, 33.0f, 32.0f, 1);
                if (ab->spellEffect == "summon" || ab->spellEffect == "meteor_summon") {
                    WCE_EXPECT_TRUE(arena.aliveUnitCount() > aliveBefore);
                    for (EntityHandle u : arena.allAliveUnits()) {
                        if (arena.getUnitProtoId(u) == "unit.summon.cthun_tentacle" || arena.getUnitProtoId(u) == "unit.summon.phoenix") {
                            arena.removeUnit(u);
                        }
                    }
                }
            }
        }

}

int main() {
    using namespace wce;
    std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";

    // 1. Pack Demo Tower Defense Map -> .wmap -> Verify SHA-256 -> Dual-run 1000-tick Determinism!
    MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
    // Dedicated non-boss training dummy (50,000 HP, stationary, zero damage, normal rank) for CC / execute tests.
    demo.objectDb.createDerived("unit.test.cc_dummy", "unit.base.melee");
    demo.objectDb.setField("unit.test.cc_dummy", "name_key", "str.unit.base.melee");
    demo.objectDb.setField("unit.test.cc_dummy", "max_hp", 50000.0);
    demo.objectDb.setField("unit.test.cc_dummy", "attack_damage", 0.0);
    demo.objectDb.setField("unit.test.cc_dummy", "move_speed", 0.0);
    demo.objectDb.setField("unit.test.cc_dummy", "unit_rank", "normal");
    demo.objectDb.setField("unit.test.cc_dummy", "ai_profile", "player_controlled");
    demo.objectDb.setField("unit.test.cc_dummy", "ability_list", "");
    demo.objectDb.setField("unit.test.cc_dummy", "loot_table", "");
    auto tmpWmap = std::filesystem::temp_directory_path() / "wce_determinism_demo.wmap";
    auto packRep = MapPacker::PackToWmap(demo, tmpWmap);
    WCE_EXPECT_TRUE(packRep.ok);
    WCE_EXPECT_TRUE(packRep.archiveBytes > 200);

    auto runSimulation = [&](uint64_t& outHash, int32_t& outScore, std::size_t& outUnits) {
        SimWorld sim;
        LoadedWmapMetadata meta;
        std::string err;
        WCE_EXPECT_TRUE(MapPacker::LoadWmapIntoSim(tmpWmap, sim, &meta, &err));
        sim.startGame();

        // Issue a deterministic player command at tick 180 (move hero forward and cast Frost Nova at tick 300)
        auto units = sim.allAliveUnits();
        EntityHandle hero = kInvalidEntity;
        for (EntityHandle h : units) {
            if (sim.getUnitProtoId(h) == "unit.base.hero") { hero = h; break; }
        }
        WCE_EXPECT_TRUE(hero.valid());

        SimCommand moveCmd;
        moveCmd.tick = 180;
        moveCmd.kind = SimCommandKind::AttackMoveUnits;
        moveCmd.units = {hero};
        moveCmd.targetPos = {16.0f, 16.0f};
        sim.enqueueCommand(moveCmd);

        SimCommand castCmd;
        castCmd.tick = 320;
        castCmd.kind = SimCommandKind::CastAbilityPoint;
        castCmd.units = {hero};
        castCmd.protoOrAbilityId = "ability.base.frost_nova";
        castCmd.targetPos = {13.0f, 16.0f};
        castCmd.level = 2;
        sim.enqueueCommand(castCmd);

        for (int t = 0; t < 1000; ++t) {
            WCE_EXPECT_TRUE(sim.stepTick());
        }

        outHash = sim.computeWorldHash();
        outScore = sim.getScore(1);
        outUnits = sim.aliveUnitCount();
        WCE_EXPECT_EQ(sim.scriptVM().errors().size(), std::size_t{0});
    };

    uint64_t hashA = 0, hashB = 0;
    int32_t scoreA = 0, scoreB = 0;
    std::size_t unitsA = 0, unitsB = 0;

    runSimulation(hashA, scoreA, unitsA);
    runSimulation(hashB, scoreB, unitsB);

    // 100% Bit-Exact Determinism across 1000 ticks!
    WCE_EXPECT_EQ(hashA, hashB);
    WCE_EXPECT_EQ(scoreA, scoreB);
    WCE_EXPECT_EQ(unitsA, unitsB);
    // Verify full TD loop worked: creeps spawned, towers attacked & killed creeps, Player 1 scored!
    WCE_EXPECT_TRUE(scoreA > 0);

    // 2. Cross-C-Boundary Deferred Event Test:
    // Lua calls DealDamage -> triggers OnUnitDamaged listener which calls Wait(0.5) -> must NOT error!
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(16, 16);
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 42));
        std::string err;
        WCE_EXPECT_TRUE(sim.loadScriptSource(R"(
            Engine.RegisterEvent("OnMapInit", function()
                local u1 = Engine.CreateUnit(1, "unit.base.hero", 4, 4)
                local u2 = Engine.CreateUnit(2, "unit.base.melee", 9, 4)
                Engine.DealDamage(u1, u2, 25)
            end)
            Engine.RegisterEvent("OnUnitDamaged", function()
                local dmg = Engine.GetDamageAmount()
                Engine.Wait(0.5)
                if dmg > 0 then
                    Engine.AddScore(1, 99)
                end
            end)
        )", "cross_c_boundary.lua", {}, &err));
        sim.startGame();
        for (int t = 0; t < 40; ++t) WCE_EXPECT_TRUE(sim.stepTick());
        WCE_EXPECT_EQ(sim.scriptVM().errors().size(), std::size_t{0});
        WCE_EXPECT_EQ(sim.getScore(1), 99);
    }

    // 3. Generational Handle safety: accessing a killed/removed unit from Lua returns safe defaults (no crash!)
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(16, 16);
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 7));
        WCE_EXPECT_TRUE(sim.loadScriptSource(R"(
            Engine.RegisterEvent("OnMapInit", function()
                local u = Engine.CreateUnit(2, "unit.base.melee", 5, 5)
                Engine.RemoveUnit(u)
                -- Stale generational handle must safely report dead / 0 HP without crashing!
                assert(not Engine.IsUnitAlive(u))
                assert(Engine.GetUnitHP(u) == 0)
                local u2 = Engine.CreateUnit(2, "unit.base.melee", 5, 5)
                -- Recycled slot has new generation -> old handle u is STILL invalid!
                assert(u ~= u2)
                assert(not Engine.IsUnitAlive(u))
                assert(Engine.IsUnitAlive(u2))
                Engine.AddScore(1, 123)
            end)
        )", "stale_handle.lua"));
        sim.startGame();
        for (int t = 0; t < 5; ++t) WCE_EXPECT_TRUE(sim.stepTick());
        WCE_EXPECT_EQ(sim.scriptVM().errors().size(), std::size_t{0});
        WCE_EXPECT_EQ(sim.getScore(1), 123);
    }

    // 4. Collision System verification: Circle-Circle separation, Static Structure impenetrability, AABB & Sweep!
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(16, 16);
        ter.doodads().push_back({"rock", 8.0f, 8.0f, 1.0f, 0.0f});
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 99));
        sim.startGame();

        // Spawn two units overlapping at exact same point -> CollisionSystem must push them apart!
        EntityHandle uA = sim.createUnit(1, "unit.base.melee", 5.0f, 5.0f);
        EntityHandle uB = sim.createUnit(1, "unit.base.melee", 5.05f, 5.0f);
        // Spawn a static tower and a unit overlapping its edge -> tower stays fixed, unit pushed out!
        EntityHandle tower = sim.createUnit(1, "unit.base.tower", 11.0f, 5.0f);
        EntityHandle uC = sim.createUnit(1, "unit.base.melee", 11.2f, 5.0f);

        for (int t = 0; t < 4; ++t) WCE_EXPECT_TRUE(sim.stepTick());

        float ax = 0, ay = 0, bx = 0, by = 0, tx = 0, ty = 0, cx = 0, cy = 0;
        sim.getUnitPos(uA, ax, ay);
        sim.getUnitPos(uB, bx, by);
        sim.getUnitPos(tower, tx, ty);
        sim.getUnitPos(uC, cx, cy);

        float distAB = Vec2::distance({ax, ay}, {bx, by});
        float distTC = Vec2::distance({tx, ty}, {cx, cy});
        WCE_EXPECT_TRUE(distAB >= 0.85f); // 0.45 + 0.45 = 0.90 non-penetrating!
        WCE_EXPECT_NEAR(tx, 11.0f, 1e-3); // Static structure did not move!
        WCE_EXPECT_TRUE(distTC >= 1.35f); // 0.95 + 0.45 = 1.40 non-penetrating!

        // Continuous swept segment-circle hit test
        float hitT = 1.0f;
        WCE_EXPECT_TRUE(CollisionSystem::SweepSegmentCircle({0, 0}, {10, 0}, {5, 0.2f}, 0.5f, hitT));
        WCE_EXPECT_TRUE(hitT > 0.4f && hitT < 0.6f);
    }

    // 5. Complete RPG Systems verification: Attributes, Items + Recipe Synthesis, Abilities, Talents!
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(16, 16);
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 101));
        sim.startGame();

        EntityHandle hero = sim.createUnit(1, "unit.base.hero", 6.0f, 6.0f);
        auto v0 = sim.inspectUnit(hero);
        WCE_EXPECT_TRUE(v0.has_value() && v0->isHero);
        float baseMaxHp = v0->maxHp;
        float baseAtk = v0->attackDamage;
        WCE_EXPECT_EQ(v0->abilities.size(), std::size_t{6}); // Q/W/E/R/F/G 6 spells!

        // Starter Uncommon Boots no longer grant passive move speed (reserved for Boss chase drops);
        // Boss-drop Judgement Sabatons boost speed and restore exact base speed on unequip (zero float drift)!
        float baseSpeed = v0->moveSpeed;
        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.base.boots_speed"));
        WCE_EXPECT_NEAR(sim.inspectUnit(hero)->moveSpeed, baseSpeed, 1e-4);
        WCE_EXPECT_TRUE(sim.unequipSlot(hero, static_cast<int32_t>(EquipSlot::Feet)));
        WCE_EXPECT_TRUE(sim.dropItemSlot(hero, 0));

        // High-tier boss drops & synthesized legendary require Lv.60: test on a Lv.60 hero while keeping `hero` Lv.1 for talent checks.
        EntityHandle eqHero = sim.createUnit(1, "unit.base.hero", 8.0f, 6.0f);
        WCE_EXPECT_TRUE(sim.setHeroLevel(eqHero, 60));
        auto eqV0 = sim.inspectUnit(eqHero);
        WCE_EXPECT_TRUE(eqV0.has_value());
        const float eqBaseSpeed = eqV0->moveSpeed;
        WCE_EXPECT_TRUE(sim.equipItemDirect(eqHero, "item.wow.judge_boots"));
        WCE_EXPECT_TRUE(sim.inspectUnit(eqHero)->moveSpeed > eqBaseSpeed + 0.35f);
        WCE_EXPECT_TRUE(sim.unequipSlot(eqHero, static_cast<int32_t>(EquipSlot::Feet)));
        WCE_EXPECT_NEAR(sim.inspectUnit(eqHero)->moveSpeed, eqBaseSpeed, 1e-4);
        // BoP boss drop: bound once equipped, so it can no longer be dropped into the world.
        WCE_EXPECT_TRUE(!sim.dropItemSlot(eqHero, 0));

        // Auto Recipe Synthesis: Boots + Claws -> Frostmourne Replica -> Equip MainHand!
        WCE_EXPECT_TRUE(sim.giveItem(eqHero, "item.base.boots_speed"));
        WCE_EXPECT_TRUE(sim.giveItem(eqHero, "item.base.claws_attack"));
        WCE_EXPECT_TRUE(sim.hasItem(eqHero, "item.base.frost_blade"));
        int32_t bladeSlot = -1;
        const auto afterSynthesis = sim.inspectUnit(eqHero);
        for (const auto& s : afterSynthesis->inventory) {
            if (s.occupied && s.itemId == "item.base.frost_blade") { bladeSlot = s.slot; break; }
        }
        WCE_EXPECT_TRUE(bladeSlot >= 0);
        WCE_EXPECT_TRUE(sim.equipFromInventory(eqHero, bladeSlot));
        WCE_EXPECT_TRUE(sim.getUnitDps(eqHero) > eqV0->expectedDps + 25.0f);

        // Active consumable potion heals 30% of max HP (v48), decrements charges & triggers shared cooldown
        sim.setUnitHP(hero, 100.0f);
        WCE_EXPECT_TRUE(sim.giveItem(hero, "item.base.potion_hp"));
        int32_t potionSlot = -1;
        const auto afterPotion = sim.inspectUnit(hero);
        const float potionMaxHp = afterPotion->maxHp;
        for (const auto& s : afterPotion->inventory) {
            if (s.occupied && s.itemId == "item.base.potion_hp") { potionSlot = s.slot; break; }
        }
        WCE_EXPECT_TRUE(potionSlot >= 0);
        WCE_EXPECT_TRUE(sim.useItemSlot(hero, potionSlot));
        const float hpAfterPotion = sim.getUnitHP(hero);
        WCE_EXPECT_TRUE(hpAfterPotion > 100.0f + potionMaxHp * 0.30f - 2.0f &&
                        hpAfterPotion < 100.0f + potionMaxHp * 0.30f + 2.0f);
        WCE_EXPECT_TRUE(sim.inspectUnit(hero)->itemUseCooldownRemainSec > 14.0f);
        WCE_EXPECT_TRUE(!sim.useItemSlot(hero, potionSlot)); // still on cooldown -> rejected, charge kept

        // Talent Tree prerequisite & level check + rank stat boost
        // WoW tier gating: Tier 2 needs 5 points already invested in the tree AND hero Lv.4!
        WCE_EXPECT_TRUE(!sim.learnTalent(hero, "talent.base.iron_wall"));
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.vitality"));
        WCE_EXPECT_EQ(sim.getTalentRank(hero, "talent.base.vitality"), 1);
        WCE_EXPECT_TRUE(sim.inspectUnit(hero)->maxHp > baseMaxHp + 100.0f);

        // Hero EXP -> Level 5 grants 6 talent points: 5 in-tree points unlock Tier 2!
        sim.addHeroExp(hero, 850);
        WCE_EXPECT_EQ(sim.getHeroLevel(hero), 5);
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.vitality"));
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.vitality"));
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.fortitude_improved_shield_wall"));
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.fortitude_improved_shield_wall"));
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.iron_wall"));
        WCE_EXPECT_EQ(sim.getTalentRank(hero, "talent.base.iron_wall"), 1);

        // Multi-slot ability upgrade & cast (consumes mana & sets cooldown!)
        WCE_EXPECT_TRUE(sim.upgradeAbility(hero, "ability.base.frost_nova"));
        float mpBefore = sim.getUnitMana(hero);
        WCE_EXPECT_TRUE(sim.castAbilitySlot(hero, 0, 8.0f, 6.0f));
        WCE_EXPECT_TRUE(sim.getUnitMana(hero) < mpBefore);
        WCE_EXPECT_TRUE(!sim.castAbilitySlot(hero, 0, 8.0f, 6.0f)); // On cooldown!
    }

    // 6. Paper-Doll 12-Slot Equipment, One-Hand/Two-Hand Mutex, Set Bonuses (2pc/4pc), Enchants, Armor Matrix & Monster AI!
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(24, 24);
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 777));
        sim.startGame();

        EntityHandle hero = sim.createUnit(1, "unit.base.hero", 8.0f, 8.0f);
        WCE_EXPECT_TRUE(sim.setHeroLevel(hero, 60));

        // 6a. One-Hand + Shield -> Equip Two-Hand Greatsword auto-unequips Shield & locks OffHand!
        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.base.sword_1h"));
        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.base.shield_off"));
        auto v1h = sim.inspectUnit(hero);
        WCE_EXPECT_TRUE(v1h->equipment[static_cast<int>(EquipSlot::OffHand)].occupied);
        WCE_EXPECT_TRUE(v1h->blockChance >= 0.29f);
        float dps1h = v1h->expectedDps;

        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.base.greatsword_2h"));
        auto v2h = sim.inspectUnit(hero);
        WCE_EXPECT_TRUE(v2h->equipment[static_cast<int>(EquipSlot::OffHand)].lockedByTwoHand);
        WCE_EXPECT_TRUE(!v2h->equipment[static_cast<int>(EquipSlot::OffHand)].occupied);
        WCE_EXPECT_NEAR(v2h->blockChance, 0.0f, 1e-4); // Shield returned to bag cleanly!
        WCE_EXPECT_TRUE(sim.hasItem(hero, "item.base.shield_off"));
        WCE_EXPECT_TRUE(v2h->maxDamage > v1h->maxDamage + 30.0f);

        // 6b. Set Bonus System: Crusader 2-piece & 4-piece activation + zero-drift unequip!
        float hpBeforeSet = sim.inspectUnit(hero)->maxHp;
        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.base.crusader_helm"));
        WCE_EXPECT_EQ(sim.getActiveSetPieces(hero, "set.base.crusader"), 1);
        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.base.crusader_chest"));
        WCE_EXPECT_EQ(sim.getActiveSetPieces(hero, "set.base.crusader"), 2);
        // 2pc adds +220 HP + 6 Armor on top of item stats!
        WCE_EXPECT_TRUE(sim.inspectUnit(hero)->maxHp > hpBeforeSet + 450.0f);
        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.base.crusader_legs"));
        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.base.crusader_boots"));
        WCE_EXPECT_EQ(sim.getActiveSetPieces(hero, "set.base.crusader"), 4);

        // 6b2. Neck + Ring1 + Ring2 + Shoulder slots: coexist without overwriting each other.
        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.equip.spirit_pendant")); // neck
        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.base.frostwolf_ring"));  // ring -> Ring1
        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.equip.arcane_signet"));  // ring -> Ring2
        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.jewel.titan_pauldrons"));// shoulder
        auto vJewel = sim.inspectUnit(hero);
        WCE_EXPECT_TRUE(vJewel.has_value());
        WCE_EXPECT_EQ(static_cast<int>(EquipSlot::Count), 12);
        WCE_EXPECT_TRUE(vJewel->equipment[static_cast<int>(EquipSlot::Neck)].occupied);
        WCE_EXPECT_EQ(vJewel->equipment[static_cast<int>(EquipSlot::Neck)].itemId, std::string("item.equip.spirit_pendant"));
        WCE_EXPECT_TRUE(vJewel->equipment[static_cast<int>(EquipSlot::Ring1)].occupied);
        WCE_EXPECT_TRUE(vJewel->equipment[static_cast<int>(EquipSlot::Ring2)].occupied);
        WCE_EXPECT_TRUE(vJewel->equipment[static_cast<int>(EquipSlot::Ring1)].itemId !=
                        vJewel->equipment[static_cast<int>(EquipSlot::Ring2)].itemId);
        WCE_EXPECT_TRUE(vJewel->equipment[static_cast<int>(EquipSlot::Shoulder)].occupied);
        WCE_EXPECT_TRUE(vJewel->equipment[static_cast<int>(EquipSlot::Accessory)].occupied == false);
        // Armor enchant must be rejected on non-armor jewelry slots (not a weapon slot -> armor enchant allowed, weapon enchant rejected)
        WCE_EXPECT_TRUE(!sim.enchantEquipSlot(hero, static_cast<int32_t>(EquipSlot::Neck), "enchant.base.fiery"));

        // 6b3. 6-piece set bonus: Crusader has 6 distinct slots; equip two more -> tier6Active & extra stats apply.
        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.set6.crusader_shoulder"));
        WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.set6.crusader_hands"));
        WCE_EXPECT_EQ(sim.getActiveSetPieces(hero, "set.base.crusader"), 6);
        auto vSet6 = sim.inspectUnit(hero);
        WCE_EXPECT_TRUE(vSet6.has_value());
        bool foundCrusader6 = false;
        for (const auto& s : vSet6->activeSets) {
            if (s.setId == "set.base.crusader") {
                foundCrusader6 = s.tier2Active && s.tier4Active && s.tier6Active;
            }
        }
        WCE_EXPECT_TRUE(foundCrusader6);
        WCE_EXPECT_TRUE(sim.unequipSlot(hero, static_cast<int32_t>(EquipSlot::Ring2)));
        WCE_EXPECT_TRUE(!sim.inspectUnit(hero)->equipment[static_cast<int>(EquipSlot::Ring2)].occupied);

        // 6c. Enchantment System: category validation + stat boost + zero-drift replacement + On-Hit Burn!
        // Armor enchant on MainHand weapon must fail; Weapon enchant on MainHand must succeed!
        WCE_EXPECT_TRUE(!sim.enchantEquipSlot(hero, static_cast<int32_t>(EquipSlot::MainHand), "enchant.base.titanium"));
        float dpsPreEnch = sim.getUnitDps(hero);
        WCE_EXPECT_TRUE(sim.enchantEquipSlot(hero, static_cast<int32_t>(EquipSlot::MainHand), "enchant.base.fiery"));
        WCE_EXPECT_TRUE(sim.getUnitDps(hero) > dpsPreEnch + 10.0f);
        WCE_EXPECT_TRUE(sim.enchantEquipSlot(hero, static_cast<int32_t>(EquipSlot::Chest), "enchant.base.titanium"));

        // 6d. Armor Type vs Damage Type Matrix check
        WCE_EXPECT_NEAR(ArmorDamageMultiplier(DamageType::Pierce, ArmorType::Light), 1.50f, 1e-4);
        WCE_EXPECT_NEAR(ArmorDamageMultiplier(DamageType::Pierce, ArmorType::Fortified), 0.50f, 1e-4);
        WCE_EXPECT_NEAR(ArmorDamageMultiplier(DamageType::Magic, ArmorType::Heavy), 1.50f, 1e-4);
        WCE_EXPECT_NEAR(ArmorDamageMultiplier(DamageType::Chaos, ArmorType::Fortified), 1.00f, 1e-4);

        // 6e. Monster AI FSM: Boss acquires threat -> chases -> casts/fights -> exceeds leash -> ReturnLeash!
        EntityHandle boss = sim.createUnit(2, "unit.base.boss_warlord", 13.5f, 8.0f);
        sim.setAILeashRange(boss, 10.5f); // pin explicit leash for this FSM check (world bosses default to 2x range)
        WCE_EXPECT_EQ(sim.getUnitAIState(boss), std::string("Idle"));
        for (int t = 0; t < 20; ++t) WCE_EXPECT_TRUE(sim.stepTick());
        std::string aiSt = sim.getUnitAIState(boss);
        WCE_EXPECT_TRUE(aiSt == "Chase" || aiSt == "Combat");

        // Kite hero far away across the map so boss chases beyond leashRange (10.5) -> must trigger ReturnLeash!
        sim.orderMoveTo(hero, 1.0f, 22.0f);
        bool sawReturnLeash = false;
        for (int t = 0; t < 260; ++t) {
            WCE_EXPECT_TRUE(sim.stepTick());
            if (sim.getUnitAIState(boss) == "ReturnLeash") {
                sawReturnLeash = true;
                break;
            }
        }
        WCE_EXPECT_TRUE(sawReturnLeash);
    }

    // 7. Item Rarity & iLvl, 6 Damage Schools & Resists, Blink, Polymorph (Sheep + Break on Damage), Entangling Roots, Shadow Bolt!
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(24, 24);
        // Add an unwalkable cliff strip at x >= 18 to test Blink cliff safety!
        for (int y = 0; y < 24; ++y)
            for (int x = 18; x < 24; ++x)
                ter.setCliffAt(x, y, 1);
        ter.rebuildWalkabilityFromCliffs();

        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 2026));
        sim.startGame();

        // 7a. Item Rarity tiers & iLvl verification
        WCE_EXPECT_EQ(sim.getItemRarity("item.base.potion_hp"), static_cast<int32_t>(ItemRarity::Common));
        WCE_EXPECT_EQ(sim.getItemRarity("item.base.sword_1h"), static_cast<int32_t>(ItemRarity::Uncommon));
        WCE_EXPECT_EQ(sim.getItemRarity("item.base.shield_off"), static_cast<int32_t>(ItemRarity::Rare));
        WCE_EXPECT_EQ(sim.getItemRarity("item.base.crusader_chest"), static_cast<int32_t>(ItemRarity::Epic));
        WCE_EXPECT_EQ(sim.getItemRarity("item.base.greatsword_2h"), static_cast<int32_t>(ItemRarity::Legendary));
        WCE_EXPECT_EQ(sim.getItemRarity("item.base.frostwolf_ring"), static_cast<int32_t>(ItemRarity::Mythic));
        WCE_EXPECT_TRUE(sim.getItemLevel("item.base.greatsword_2h") > sim.getItemLevel("item.base.sword_1h"));
        WCE_EXPECT_TRUE(ItemRarityStatMultiplier(ItemRarity::Legendary) > ItemRarityStatMultiplier(ItemRarity::Rare));

        EntityHandle hero = sim.createUnit(1, "unit.base.hero", 8.0f, 12.0f);
        EntityHandle dummy = sim.createUnit(2, "unit.wow.scarlet_crusader", 13.0f, 12.0f); // Non-boss dummy for CC mechanic checks
        sim.stepTick(); // populate spatial grid

        // 7b. 6 Damage Schools & independent elemental resistance verification
        sim.setUnitSchoolResist(dummy, DamageSchool::Frost, 0.50f);
        sim.setUnitSchoolResist(dummy, DamageSchool::Fire, 0.0f);
        float hp0 = sim.getUnitHP(dummy);
        sim.dealSchoolDamage(hero, dummy, 100.0f, static_cast<int32_t>(DamageSchool::Frost));
        float frostTaken = hp0 - sim.getUnitHP(dummy);
        float hp1 = sim.getUnitHP(dummy);
        sim.dealSchoolDamage(hero, dummy, 100.0f, static_cast<int32_t>(DamageSchool::Fire));
        float fireTaken = hp1 - sim.getUnitHP(dummy);
        WCE_EXPECT_TRUE(fireTaken > frostTaken * 1.5f); // 50% Frost resist visibly mitigates Frost vs Fire!

        // 7c. Blink Spell (clamps safely before cliff at x=18!)
        WCE_EXPECT_TRUE(sim.blinkUnit(hero, 22.0f, 12.0f));
        float hx = 0, hy = 0;
        sim.getUnitPos(hero, hx, hy);
        WCE_EXPECT_TRUE(hx > 12.0f && hx < 18.2f); // Teleported forward AND stopped safely before unwalkable cliff!
        WCE_EXPECT_TRUE(sim.terrain().isWorldWalkable(hx, hy));

        // 7d. Polymorph Spell (Sheep -> disables attack -> breaks immediately on damage) on non-boss dummy
        WCE_EXPECT_TRUE(sim.polymorphUnit(dummy, 5.0f));
        WCE_EXPECT_TRUE(sim.isUnitPolymorphed(dummy));
        sim.dealSchoolDamage(hero, dummy, 20.0f, static_cast<int32_t>(DamageSchool::Arcane));
        WCE_EXPECT_TRUE(!sim.isUnitPolymorphed(dummy)); // Damage broke Polymorph!

        // 7e. Entangling Roots Spell (roots target -> prevents movement + deals Nature DoT!)
        float dx0 = 0, dy0 = 0;
        sim.getUnitPos(dummy, dx0, dy0);
        sim.castAbilityAtPoint(hero, "ability.base.entangling_roots", dx0, dy0, 1);
        WCE_EXPECT_TRUE(sim.isUnitRooted(dummy));
        sim.orderMoveTo(dummy, 2.0f, 2.0f);
        float hpBeforeRootDot = sim.getUnitHP(dummy);
        for (int t = 0; t < 30; ++t) WCE_EXPECT_TRUE(sim.stepTick());
        float dx1 = 0, dy1 = 0;
        sim.getUnitPos(dummy, dx1, dy1);
        WCE_EXPECT_NEAR(Vec2::distance({dx0, dy0}, {dx1, dy1}), 0.0f, 0.25f); // Cannot walk while rooted!
        WCE_EXPECT_TRUE(sim.getUnitHP(dummy) < hpBeforeRootDot);              // Nature DoT ticked!

        // 7f. Shadow Bolt Spell (Shadow projectile + 35% Shadow Lifesteal!)
        sim.setUnitHP(hero, 150.0f);
        float heroHpPreShadow = sim.getUnitHP(hero);
        sim.castAbilityAtPoint(hero, "ability.base.shadow_bolt", dx1, dy1, 2);
        for (int t = 0; t < 25; ++t) WCE_EXPECT_TRUE(sim.stepTick());
        WCE_EXPECT_TRUE(sim.getUnitHP(hero) > heroHpPreShadow + 30.0f); // Shadow Bolt impacted & lifestealed!
    }

    // 8. Full 8-Class Hero Role System (Mage/Priest/Warrior/Rogue/Warlock/Paladin/Druid/Shaman):
    // Armor Proficiency, Weapon+Armor Dual Sets, Distinct Skill Kits & Damage Schools, Class-Restricted Talents!
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(24, 24);
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 8888));
        sim.startGame();

        const char* classes[8] = {"mage", "priest", "warrior", "rogue", "warlock", "paladin", "druid", "shaman"};
        const std::size_t expectedClassSkills[8] = {12, 11, 13, 11, 13, 14, 13, 15}; // T0 starter kits + classic WoW class skills
        EntityHandle heroes[8]{};
        for (int i = 0; i < 8; ++i) {
            heroes[i] = sim.spawnHeroClass(1, classes[i], 4.0f + i * 2.0f, 12.0f);
            WCE_EXPECT_TRUE(heroes[i].valid());
            WCE_EXPECT_EQ(sim.getHeroClass(heroes[i]), std::string(classes[i]));
            auto view = sim.inspectUnit(heroes[i]);
            WCE_EXPECT_TRUE(view.has_value());
            WCE_EXPECT_EQ(view->abilities.size(), expectedClassSkills[i]);
        }

        EntityHandle mage    = heroes[0];
        EntityHandle warrior = heroes[2];
        EntityHandle rogue   = heroes[3];
        EntityHandle paladin = heroes[5];
        EntityHandle shaman  = heroes[7];

        // Level heroes to 60 for T2+ armor proficiency and dual-set tests.
        for (EntityHandle hh : {mage, warrior, rogue, paladin, shaman}) {
            WCE_EXPECT_TRUE(sim.setHeroLevel(hh, 60));
        }

        // 8a. Armor Class Proficiency Enforcement:
        // Mage (Cloth) CANNOT wear Plate; Rogue (Leather) CANNOT wear Mail; Shaman (Mail) CANNOT wear Plate!
        WCE_EXPECT_TRUE(!sim.equipItemDirect(mage, "item.base.crusader_chest"));
        WCE_EXPECT_TRUE(!sim.equipItemDirect(rogue, "item.class.earthfury_chest"));
        WCE_EXPECT_TRUE(!sim.equipItemDirect(shaman, "item.class.might_chest"));
        WCE_EXPECT_TRUE(sim.equipItemDirect(warrior, "item.base.crusader_legs")); // Plate hero CAN wear Plate!

        // 8b. Dual Set Bonuses (Armor Set + Weapon Set simultaneously!)
        // Rogue: Bloodfang Leather 2pc + Twin Blades of Azzinoth 2pc Weapon Set!
        WCE_EXPECT_TRUE(sim.equipItemDirect(rogue, "item.class.bloodfang_hood"));
        WCE_EXPECT_TRUE(sim.equipItemDirect(rogue, "item.class.bloodfang_chest"));
        WCE_EXPECT_TRUE(sim.equipItemDirect(rogue, "item.weapon.warglaive_mh"));
        WCE_EXPECT_TRUE(sim.equipItemDirect(rogue, "item.weapon.warglaive_oh"));
        WCE_EXPECT_EQ(sim.getActiveSetPieces(rogue, "set.class.bloodfang"), 2);
        WCE_EXPECT_EQ(sim.getActiveSetPieces(rogue, "set.weapon.warglaives"), 2);
        // Shaman: Earthfury Mail 2pc + Doomhammer & Storm Shield 2pc Weapon Set!
        WCE_EXPECT_TRUE(sim.equipItemDirect(shaman, "item.class.earthfury_helm"));
        WCE_EXPECT_TRUE(sim.equipItemDirect(shaman, "item.class.earthfury_chest"));
        WCE_EXPECT_TRUE(sim.equipItemDirect(shaman, "item.weapon.doomhammer"));
        WCE_EXPECT_TRUE(sim.equipItemDirect(shaman, "item.weapon.totem_shield"));
        WCE_EXPECT_EQ(sim.getActiveSetPieces(shaman, "set.class.earthfury"), 2);
        WCE_EXPECT_EQ(sim.getActiveSetPieces(shaman, "set.weapon.doomhammer"), 2);
        // Paladin: Crusader Plate 4pc!
        WCE_EXPECT_TRUE(sim.equipItemDirect(paladin, "item.base.crusader_helm"));
        WCE_EXPECT_TRUE(sim.equipItemDirect(paladin, "item.base.crusader_chest"));
        WCE_EXPECT_TRUE(sim.equipItemDirect(paladin, "item.base.crusader_legs"));
        WCE_EXPECT_TRUE(sim.equipItemDirect(paladin, "item.base.crusader_boots"));
        WCE_EXPECT_EQ(sim.getActiveSetPieces(paladin, "set.base.crusader"), 4);

        // 8c. Class-Specific Talent Tree Enforcement:
        // Mage learns Mage talent (OK), blocked from Warrior talent; Warrior learns Warrior talent (OK), blocked from Mage talent!
        WCE_EXPECT_TRUE(sim.learnTalent(mage, "talent.mage.frost"));
        WCE_EXPECT_TRUE(!sim.learnTalent(mage, "talent.warrior.arms"));
        WCE_EXPECT_TRUE(sim.learnTalent(warrior, "talent.warrior.arms"));
        WCE_EXPECT_TRUE(!sim.learnTalent(warrior, "talent.mage.frost"));
        WCE_EXPECT_TRUE(sim.learnTalent(rogue, "talent.rogue.poison"));
        WCE_EXPECT_TRUE(sim.learnTalent(shaman, "talent.shaman.elem"));
    }

    // 9. Warcraft Economy (Gold/Lumber), Neutral Friendly NPC Shops (Buy/Sell/Range/Stock/Restock),
    //    Deterministic LootTable Drops & Hero Altar Revival (Countdown + Paid Buyout)!
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(32, 32);
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 9999));
        sim.startGame();

        // 9a. Initial Gold & Lumber economy
        WCE_EXPECT_EQ(sim.getGold(1), 1200);
        WCE_EXPECT_EQ(sim.getLumber(1), 200);
        sim.addGold(1, 300);
        sim.addLumber(1, 50);
        WCE_EXPECT_EQ(sim.getGold(1), 1500);
        WCE_EXPECT_EQ(sim.getLumber(1), 250);

        // 9b. Neutral Friendly NPC Shop (owner=0): range check, buy, stock decrement, timed restock, sell 50% refund
        EntityHandle shop = sim.createUnit(0, "unit.npc.goblin_shop", 20.0f, 20.0f);
        EntityHandle hero = sim.spawnHeroClass(1, "warrior", 2.0f, 2.0f); // Far away (> 12 units)
        WCE_EXPECT_TRUE(shop.valid());
        WCE_EXPECT_TRUE(hero.valid());
        WCE_EXPECT_EQ(sim.allShopNpcs().size(), std::size_t{1});

        // Out-of-range purchase MUST fail
        WCE_EXPECT_TRUE(!sim.buyFromShop(hero, shop, "item.base.potion_hp"));
        WCE_EXPECT_EQ(sim.getGold(1), 1500);

        // Spawn a close hero next to shop and buy potion_hp (cost 100g, stock 3 -> 2)
        EntityHandle buyer = sim.spawnHeroClass(1, "mage", 21.0f, 20.0f);
        WCE_EXPECT_TRUE(buyer.valid());
        auto shBefore = sim.inspectShop(shop);
        WCE_EXPECT_TRUE(shBefore.has_value());
        WCE_EXPECT_TRUE(!shBefore->items.empty());
        int32_t potionGold = shBefore->items[0].goldCost;
        int32_t stockBefore = shBefore->items[0].stock;

        WCE_EXPECT_TRUE(sim.buyFromShop(buyer, shop, "item.base.potion_hp"));
        WCE_EXPECT_EQ(sim.getGold(1), 1500 - potionGold);
        WCE_EXPECT_TRUE(sim.hasItem(buyer, "item.base.potion_hp"));
        auto shAfterBuy = sim.inspectShop(shop);
        WCE_EXPECT_EQ(shAfterBuy->items[0].stock, stockBefore - 1);

        // Sell potion from slot 0 back to shop -> 50% gold refund!
        int32_t goldPreSell = sim.getGold(1);
        WCE_EXPECT_TRUE(sim.sellToShop(buyer, shop, 0));
        WCE_EXPECT_EQ(sim.getGold(1), goldPreSell + std::max(1, potionGold / 2));
        WCE_EXPECT_TRUE(!sim.hasItem(buyer, "item.base.potion_hp"));

        // Timed restock (600 ticks = 20s) restores stock back to maxStock
        for (int t = 0; t < 605; ++t) WCE_EXPECT_TRUE(sim.stepTick());
        auto shRestocked = sim.inspectShop(shop);
        WCE_EXPECT_EQ(shRestocked->items[0].stock, stockBefore);

        // 9c. Neutral Friendly (owner=0) targeting immunity: enemies & towers must NEVER attack shop NPC
        EntityHandle creep = sim.createUnit(2, "unit.base.melee", 20.5f, 21.5f);
        EntityHandle tower = sim.createUnit(1, "unit.base.tower", 18.5f, 20.0f);
        WCE_EXPECT_TRUE(creep.valid() && tower.valid());
        float shopHpBefore = sim.getUnitHP(shop);
        for (int t = 0; t < 40; ++t) WCE_EXPECT_TRUE(sim.stepTick());
        WCE_EXPECT_NEAR(sim.getUnitHP(shop), shopHpBefore, 0.01f);

        // 9d. Deterministic Monster LootTable drop (Boss table has guaranteed item.base.greatsword_2h @ 1.0)
        int32_t dropped = sim.rollLootTable("loot.boss.warlord", 10.0f, 10.0f);
        WCE_EXPECT_TRUE(dropped >= 1);
        RenderSnapshot snapLoot = sim.buildSnapshotNow();
        WCE_EXPECT_TRUE(!snapLoot.groundItems.empty());

        // 9e. Hero Death -> DeadHeroRecord + Paid Altar Buyout Revival
        sim.killUnit(buyer);
        WCE_EXPECT_TRUE(sim.stepTick()); // finalizeDeadUnits cleans up dead hero
        WCE_EXPECT_TRUE(!sim.deadHeroes().empty());
        if (!sim.deadHeroes().empty()) {
            int32_t buyoutCost = sim.deadHeroes().front().buyoutGoldCost;
            int32_t goldBeforeRevive = sim.getGold(1);
            EntityHandle revived = sim.reviveDeadHero(1, 0, true);
            WCE_EXPECT_TRUE(revived.valid());
            WCE_EXPECT_TRUE(sim.isUnitAlive(revived));
            WCE_EXPECT_EQ(sim.getGold(1), goldBeforeRevive - buyoutCost);
            WCE_EXPECT_TRUE(sim.deadHeroes().empty());
        }
    }

    // 10. P0/P1/P2 Complete Regression:
    //     ECA Globals + Lua CheckSyntax, Multi-Layer NavMesh Bridge + RVO2 Avoidance,
    //     RTS Worker Harvest/Build/Train/Upgrade/Food, Quests/Cinematics/CustomUI,
    //     Binary .wrep Replay Save/Load, and 2-Peer Lockstep Deterministic Sync + Desync Detection!
    {
        // 10a. ECA Global Variables + LuaSandboxVM::CheckSyntax
        TriggerDocument gdoc;
        gdoc.globals.push_back({"g_bonus_gold", "number", false, ExprNode::Number(42.0)});
        auto tr = EcaTranspiler::Transpile(gdoc, demo.apiRegistry, "test_g.lua");
        WCE_EXPECT_TRUE(tr.ok);
        WCE_EXPECT_TRUE(tr.luaSource.find("local g_bonus_gold = 42") != std::string::npos);
        int32_t errLine = -1;
        std::string errMsg;
        WCE_EXPECT_TRUE(LuaSandboxVM::CheckSyntax("local x = 1 + 2\nreturn x", "ok.lua", &errLine, &errMsg));
        WCE_EXPECT_TRUE(!LuaSandboxVM::CheckSyntax("local x = 1\nif true then\n  broken ==\nend", "bad.lua", &errLine, &errMsg));
        WCE_EXPECT_EQ(errLine, 3);

        // 10b. Multi-Layer NavMesh with Cliff Bridge Portal + Deterministic RVO2 Local Avoidance
        TerrainMap cliffTer;
        cliffTer.resize(16, 16);
        for (int y = 0; y < 16; ++y)
            for (int x = 8; x < 16; ++x)
                cliffTer.setCliffAt(x, y, 1); // East half is raised cliff layer 1!
        cliffTer.rebuildWalkabilityFromCliffs();
        NavMesh nm;
        nm.buildFromTerrain(cliffTer, {NavBridgeLink{{6.5f, 8.0f}, {10.5f, 8.0f}, 0, 1, 2.0f, true}});
        auto bridgePath = nm.findSmoothPath({2.5f, 8.0f}, {13.5f, 8.0f});
        WCE_EXPECT_TRUE(bridgePath.size() >= 2);

        RvoAgent a1{{1, 1}, {5.0f, 5.0f}, {3.0f, 0.0f}, {3.0f, 0.0f}, 0.5f, 3.0f};
        RvoAgent a2{{2, 1}, {6.1f, 5.05f}, {-3.0f, 0.0f}, {-3.0f, 0.0f}, 0.5f, 3.0f};
        Vec2 safeV = RvoAvoidance::ComputeSafeVelocity(a1, {a2}, 1.0f);
        WCE_EXPECT_TRUE(safeV.length() <= 3.01f);
        WCE_EXPECT_TRUE(std::abs(safeV.y) > 0.05f || safeV.x < 2.95f); // Steers to avoid head-on collision!

        // 10c. RTS Worker Harvesting, Building Construction, Unit Training, Tech Upgrades & Food Cap
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap rtsTer;
        rtsTer.resize(28, 28);
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, rtsTer, 12345));
        sim.startGame();

        EntityHandle hall = sim.createUnit(1, "unit.base.town_hall", 14.0f, 14.0f);
        EntityHandle mine = sim.createUnit(0, "unit.neutral.gold_mine", 18.0f, 14.0f);
        EntityHandle worker = sim.createUnit(1, "unit.base.peasant", 15.5f, 14.0f);
        EntityHandle footman = sim.createUnit(1, "unit.base.melee", 12.0f, 14.0f);
        WCE_EXPECT_TRUE(hall.valid() && mine.valid() && worker.valid() && footman.valid());
        WCE_EXPECT_EQ(sim.getFoodCap(1), 6 + 12); // Base 6 + Town Hall 12

        // Worker harvests gold mine and deposits +10 gold at Town Hall
        int32_t goldBeforeMine = sim.getGold(1);
        WCE_EXPECT_TRUE(sim.orderHarvest(worker, mine, 18.0f, 14.0f));
        for (int t = 0; t < 180; ++t) WCE_EXPECT_TRUE(sim.stepTick());
        WCE_EXPECT_TRUE(sim.getGold(1) >= goldBeforeMine + 10);

        // Worker constructs a Farm (+6 Food when complete!)
        EntityHandle farm = sim.constructBuilding(worker, "unit.base.farm", 14.0f, 18.0f);
        WCE_EXPECT_TRUE(farm.valid());
        WCE_EXPECT_TRUE(sim.buildingConstructionRatio(farm) < 0.5f);
        for (int t = 0; t < 160; ++t) WCE_EXPECT_TRUE(sim.stepTick());
        WCE_EXPECT_NEAR(sim.buildingConstructionRatio(farm), 1.0f, 0.01f);
        WCE_EXPECT_EQ(sim.getFoodCap(1), 6 + 12 + 6);

        // Town Hall trains a new Peasant (queue finishes & spawns unit!)
        std::size_t workersBefore = sim.allPlayerWorkers(1).size();
        WCE_EXPECT_TRUE(sim.trainUnit(hall, "unit.base.peasant"));
        WCE_EXPECT_EQ(sim.inspectTrainQueue(hall).size(), std::size_t{1});
        for (int t = 0; t < 90; ++t) WCE_EXPECT_TRUE(sim.stepTick());
        WCE_EXPECT_EQ(sim.allPlayerWorkers(1).size(), workersBefore + 1);

        // Tech Tree Upgrade immediately buffs existing units via ModifierStack!
        float dmgBeforeUpg = sim.inspectUnit(footman)->attackDamage;
        WCE_EXPECT_TRUE(sim.researchUpgrade(1, "upgrade.iron_forged_swords"));
        WCE_EXPECT_EQ(sim.getUpgradeLevel(1, "upgrade.iron_forged_swords"), 1);
        WCE_EXPECT_NEAR(sim.inspectUnit(footman)->attackDamage, dmgBeforeUpg + 6.0f, 0.01f);

        // 10d. Quests, Cinematics & Custom FDF UI Widgets
        sim.setInitialQuestsAndUi(demo.quests, demo.cinematics, demo.customUiWidgets);
        int32_t gPreQuest = sim.getGold(1);
        sim.completeQuest("quest.defend_bastion");
        WCE_EXPECT_TRUE(sim.getGold(1) == gPreQuest + 350);
        WCE_EXPECT_TRUE(sim.playCinematic("cin.intro"));
        WCE_EXPECT_TRUE(sim.activeCinematic().active);
        for (int t = 0; t < 45; ++t) WCE_EXPECT_TRUE(sim.stepTick());
        sim.setUiWidgetText("ui.wave_banner", "第 2 波即将到来");
        WCE_EXPECT_EQ(sim.customUiWidgets()[0].text, std::string("第 2 波即将到来"));

        // 10e. Binary .wrep Replay Save / Load Roundtrip
        auto tmpWrep = std::filesystem::temp_directory_path() / "wce_test_session.wrep";
        WCE_EXPECT_TRUE(ReplayFile::SaveToFile(tmpWrep, sim.recordedReplay(), "TestMap"));
        ReplayLog loadedRep;
        std::string repMapName;
        WCE_EXPECT_TRUE(ReplayFile::LoadFromFile(tmpWrep, loadedRep, &repMapName));
        WCE_EXPECT_EQ(repMapName, std::string("TestMap"));
        WCE_EXPECT_EQ(loadedRep.seed, sim.recordedReplay().seed);
        std::filesystem::remove(tmpWrep);

        // 10f. 2-Peer Deterministic Lockstep Session (0 Desync across 10 turns + intentional Desync detection!)
        SimWorld peer1, peer2;
        WCE_EXPECT_TRUE(peer1.initialize(baked, rtsTer, 77777));
        WCE_EXPECT_TRUE(peer2.initialize(baked, rtsTer, 77777));
        peer1.startGame(); peer2.startGame();
        peer1.createUnit(1, "unit.base.melee", 6.0f, 10.0f);
        peer2.createUnit(1, "unit.base.melee", 6.0f, 10.0f);

        LockstepSession ls1(1, {1, 2}, 3);
        LockstepSession ls2(2, {1, 2}, 3);
        for (int turn = 0; turn < 10; ++turn) {
            if (turn == 2) {
                SimCommand mv; mv.kind = SimCommandKind::MoveUnits; mv.units = {peer1.allAliveUnits().front()}; mv.targetPos = {14.0f, 10.0f};
                ls1.queueLocalCommand(mv);
            }
            auto pkt1 = ls1.commitLocalTurn(peer1.computeWorldHash());
            auto pkt2 = ls2.commitLocalTurn(peer2.computeWorldHash());
            LockstepTurnPacket wire1, wire2;
            WCE_EXPECT_TRUE(wire1.deserialize(pkt1.serialize()));
            WCE_EXPECT_TRUE(wire2.deserialize(pkt2.serialize()));
            ls1.receivePeerPacket(wire2);
            ls2.receivePeerPacket(wire1);
            WCE_EXPECT_TRUE(ls1.executeReadyTurn(peer1));
            WCE_EXPECT_TRUE(ls2.executeReadyTurn(peer2));
            WCE_EXPECT_EQ(peer1.computeWorldHash(), peer2.computeWorldHash());
        }
        WCE_EXPECT_TRUE(!ls1.desyncInfo().detected);
        auto badPkt = ls2.commitLocalTurn(peer2.computeWorldHash() ^ 0xDEADULL);
        ls1.commitLocalTurn(peer1.computeWorldHash());
        ls1.receivePeerPacket(badPkt);
        WCE_EXPECT_TRUE(!ls1.executeReadyTurn(peer1));
        WCE_EXPECT_TRUE(ls1.desyncInfo().detected);
    }

    // 11. Deep RPG World Systems Regression:
    //     AllianceMatrix (Diplomacy/Shared Vision/Exp), Dialogue Tree + Quest Giver,
    //     Stun/Silence/Disarm/Taunt/Invulnerable/Stealth+TrueSight/Stackable/Dispel/Shield/Aegis/Summon/Knockback,
    //     Interactables (Waygate/DestructibleChest/DestructibleGate/HealingFountain), CreepCamp,
    //     Day/Night Clock + Weather, PlayerChat(-hg) + CustomUI Button Callback + RPG .wsave Save/Load!
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(demo.terrain.width(), demo.terrain.height());
        // Test UnitPlacement v3 instance overrides (startLevel + startItemsCsv + patrolWaypoints)
        UnitPlacement instHero;
        instHero.protoId = "unit.base.hero";
        instHero.owner = 1;
        instHero.x = 24.0f;
        instHero.y = 16.0f;
        instHero.startLevel = 3;
        instHero.startItemsCsv = "item.base.potion_hp";
        ter.unitPlacements().push_back(instHero);

        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 424242));
        sim.setInitialQuestsAndUi(demo.quests, demo.cinematics, demo.customUiWidgets);
        sim.setInitialRpgWorldSystems(demo.dialogues, demo.interactables, demo.creepCamps, demo.bgmZones);
        sim.startGame();

        EntityHandle hero = sim.allAliveUnits().front();
        WCE_EXPECT_EQ(sim.getHeroLevel(hero), 3);
        WCE_EXPECT_TRUE(sim.hasItem(hero, "item.base.potion_hp"));

        // 11a. Alliance Matrix: Ally Player 1 & Player 3 (shared vision + shared exp/gold, no friendly fire!)
        sim.setAlliance(1, 3, "ally");
        WCE_EXPECT_TRUE(sim.areAllies(1, 3));
        WCE_EXPECT_TRUE(!sim.alliance().isEnemy(1, 3));
        WCE_EXPECT_TRUE(sim.alliance().sharesVision(1, 3));
        WCE_EXPECT_TRUE(sim.alliance().isEnemy(1, 7)); // NeutralHostile creeps!

        // 11b. Buff Control States: Invulnerable, Shield Absorb, Aegis Lethal Save, Stackable Poison, Dispel, Stealth + True Sight
        EntityHandle enemy = sim.createUnit(2, "unit.base.melee", 20.0f, 16.0f);
        WCE_EXPECT_TRUE(enemy.valid());

        // Invulnerable blocks 100% damage
        sim.addBuff(enemy, "buff.base.divine_shield", 4.0f);
        float hpInv = sim.getUnitHP(enemy);
        sim.dealDamage(hero, enemy, 80.0f);
        WCE_EXPECT_NEAR(sim.getUnitHP(enemy), hpInv, 0.01f);
        WCE_EXPECT_TRUE(sim.dispelBuffs(enemy, false) >= 1); // Dispel removes divine shield!

        // Shield Absorb soaks incoming damage before HP!
        sim.addBuff(enemy, "buff.base.power_shield", 8.0f);
        float hpSh = sim.getUnitHP(enemy);
        sim.dealDamage(hero, enemy, 80.0f);
        WCE_EXPECT_NEAR(sim.getUnitHP(enemy), hpSh, 0.01f);

        // Lethal-damage Aegis survival hook saves hero at 35% HP!
        sim.setUnitAegisRevive(hero, true);
        sim.dealDamage(enemy, hero, 99999.0f);
        WCE_EXPECT_TRUE(sim.isUnitAlive(hero));
        WCE_EXPECT_TRUE(sim.getUnitHP(hero) > 40.0f);

        // Stealth makes enemy invisible until allied True Sight unit stands nearby!
        sim.addBuff(enemy, "buff.base.stealth", 8.0f);
        WCE_EXPECT_TRUE(!sim.isUnitVisibleTo(enemy, 1));
        EntityHandle detector = sim.createUnit(1, "unit.npc.quest_elder", 20.5f, 16.0f); // has_true_sight=true!
        WCE_EXPECT_TRUE(detector.valid());
        WCE_EXPECT_TRUE(sim.isUnitVisibleTo(enemy, 1));

        // 11c. Advanced Abilities: Timed Summon & War Stomp (Stun + Knockback)
        std::size_t countPreSummon = sim.aliveUnitCount();
        sim.castAbilityAtPoint(hero, "ability.base.summon_elemental", 24.0f, 16.0f, 1);
        WCE_EXPECT_EQ(sim.aliveUnitCount(), countPreSummon + 1);

        // 11d. Interactables: Destructible Chest drops loot & Destructible Gate unblocks terrain!
        Vec2 gatePos{14.0f, 10.5f};
        for (const auto& inter : demo.interactables) {
            if (inter.id == "inter.north_gate") { gatePos = inter.pos; break; }
        }
        WCE_EXPECT_TRUE(!sim.terrain().isWorldWalkable(gatePos.x, gatePos.y)); // Blocked by intact North Gate
        WCE_EXPECT_TRUE(sim.damageInteractable("inter.north_gate", 500.0f, hero));
        WCE_EXPECT_TRUE(sim.terrain().isWorldWalkable(gatePos.x, gatePos.y));  // Unblocked after gate destroyed!
        WCE_EXPECT_TRUE(sim.damageInteractable("inter.chest_1", 500.0f, hero));
        WCE_EXPECT_TRUE(!sim.buildSnapshotNow().groundItems.empty());  // Chest rolled Boss LootTable!

        // 11e. NPC Dialogue Tree choice grants item & gold
        int32_t gPreDlg = sim.getGold(1);
        WCE_EXPECT_TRUE(sim.openDialogue(hero, "dlg.elder_intro"));
        WCE_EXPECT_TRUE(sim.selectDialogueChoice(1)); // Choice 1: +potion +50g
        WCE_EXPECT_EQ(sim.getGold(1), gPreDlg + 50);

        // 11f. Day/Night Clock + Weather + Player Chat (-hg recall) + Custom UI Button Callback
        sim.setTimeOfDay(21.5f);
        WCE_EXPECT_TRUE(sim.isNightTime());
        sim.setWeather("rain");
        WCE_EXPECT_EQ(static_cast<int>(sim.buildSnapshotNow().weather), 1);
        sim.submitPlayerChat(1, "-hg");
        WCE_EXPECT_TRUE(sim.triggerUiButton(1, "ui.btn_recall"));

        // 11g. RPG Character & World Progress Save / Load (.wsave JSON roundtrip)
        sim.addGold(1, 777);
        int32_t savedGold = sim.getGold(1);
        int32_t savedLv = sim.getHeroLevel(hero);
        std::string saveJson = sim.saveRpgStateJson(1);

        SimWorld simReload;
        WCE_EXPECT_TRUE(simReload.initialize(baked, ter, 424242));
        simReload.setInitialQuestsAndUi(demo.quests, demo.cinematics, demo.customUiWidgets);
        simReload.startGame();
        WCE_EXPECT_TRUE(simReload.loadRpgStateJson(saveJson, 1));
        WCE_EXPECT_EQ(simReload.getGold(1), savedGold);
        WCE_EXPECT_EQ(simReload.getHeroLevel(simReload.allAliveUnits().front()), savedLv);
    }

    // 12. Random Dungeon Generator + GameBalanceConfig Mythic+ Scaling + WoW Content Pack (34+ Skills, 26+ Items, Boss Clear)!
    {
        BakedObjectDB baked = demo.objectDb.bake();
        // 12a. Verify WoW content pack merged cleanly into ObjectDB
        WCE_EXPECT_TRUE(baked.abilities().size() >= 45);
        WCE_EXPECT_TRUE(baked.items().size() >= 55);
        WCE_EXPECT_TRUE(baked.getUnitById(ProtoId("unit.npc.wow_quartermaster")) != nullptr);
        WCE_EXPECT_TRUE(baked.getUnitById(ProtoId("unit.wow.ragnaros")) != nullptr);
        WCE_EXPECT_TRUE(baked.getItemById(ProtoId("item.wow.shadowmourne")) != nullptr);
        WCE_EXPECT_TRUE(baked.getAbilityById(ProtoId("ability.wow.blizzard")) != nullptr);

        // 12b. Deterministic Random Dungeon Generation check (same seed -> bit-identical terrain & units!)
        auto layA = DungeonGenerator::Generate(DungeonTheme::MoltenCore, 5, DungeonDifficulty::Mythic,
                                               Affix_Fortified | Affix_Tyrannical, 88888ULL);
        auto layB = DungeonGenerator::Generate(DungeonTheme::MoltenCore, 5, DungeonDifficulty::Mythic,
                                               Affix_Fortified | Affix_Tyrannical, 88888ULL);
        WCE_EXPECT_TRUE(layA.terrain.serializeBinary() == layB.terrain.serializeBinary());
        WCE_EXPECT_EQ(layA.terrain.unitPlacements().size(), layB.terrain.unitPlacements().size());
        WCE_EXPECT_TRUE(layA.runState.rooms.size() >= 5);
        WCE_EXPECT_TRUE(layA.runState.totalMonsters >= 8);

        // 12b+. All 5 dungeon themes spawn bespoke `unit.dgn.*` monsters with valid models & non-BossCaster mob profiles;
        // elite lieutenants must never trigger dungeon completion on death, and different seeds draw varied monster species.
        const char* dgnMonsterIds[] = {
            "unit.dgn.scarlet_zealot", "unit.dgn.scarlet_arcanist", "unit.dgn.scarlet_paladin",
            "unit.dgn.molten_firelord", "unit.dgn.molten_magma_hound", "unit.dgn.molten_core_brute",
            "unit.dgn.ice_frost_reaver", "unit.dgn.ice_cult_necro", "unit.dgn.ice_sindragosa_guard",
            "unit.dgn.strath_crypt_ghoul", "unit.dgn.strath_plague_alchemist", "unit.dgn.strath_abomination",
            "unit.dgn.bt_fel_guard", "unit.dgn.bt_shadow_acolyte", "unit.dgn.bt_demon_hunter",
        };
        for (const char* mid : dgnMonsterIds) {
            const auto* up = baked.getUnitById(ProtoId(mid));
            WCE_EXPECT_TRUE(up != nullptr);
            if (up) {
                WCE_EXPECT_EQ(up->modelKind, std::string(mid).substr(9));
                WCE_EXPECT_TRUE(up->aiProfile != AIProfile::BossCaster);
            }
        }
        for (int t = 0; t < 5; ++t) {
            auto th = static_cast<DungeonTheme>(t);
            auto la = DungeonGenerator::Generate(th, 8, DungeonDifficulty::Heroic, Affix_None, 4242ULL);
            auto lb = DungeonGenerator::Generate(th, 8, DungeonDifficulty::Heroic, Affix_None, 4243ULL);
            std::set<std::string> speciesA;
            bool foundEliteRoomMob = false;
            for (const auto& up : la.terrain.unitPlacements()) {
                if (up.owner != 7) continue;
                if (up.protoId.rfind("unit.dgn.", 0) == 0) {
                    speciesA.insert(up.protoId);
                    WCE_EXPECT_TRUE(baked.getUnitById(ProtoId(up.protoId)) != nullptr);
                }
                for (const auto& r : la.runState.rooms) {
                    if (r.kind == "elite" && r.bounds.contains({up.x, up.y}) && up.protoId.rfind("unit.dgn.", 0) == 0) {
                        foundEliteRoomMob = true;
                    }
                }
            }
            WCE_EXPECT_TRUE(speciesA.size() >= 2);
            WCE_EXPECT_TRUE(foundEliteRoomMob);
            // Different seeds produce different deterministic layouts
            WCE_EXPECT_TRUE(la.terrain.serializeBinary() != lb.terrain.serializeBinary());
        }

        // 12b++ All 13 themes receive rich environment-specific landmarks, props & themed destructibles.
        {
            const std::set<std::string> newLandmarkKinds = {
                "castle_keep", "watchtower", "mage_tower", "lumber_mill",
                "arcane_sanctum", "frost_citadel", "dwarven_hall", "goblin_workshop",
            };
            const std::set<std::string> newTreeAndTerrainKinds = {
                "birch_tree", "autumn_tree", "willow_tree", "palm_tree", "snowy_pine",
                "giant_redwood", "arcane_tree", "charred_tree",
                "cliff_wall", "rock_spire", "boulder_cluster", "stone_arch", "ancient_obelisk",
                "crystal_cluster_large", "ice_spire_cluster", "lava_vent", "stone_bridge_segment",
                "fallen_log", "reed_cluster", "flower_meadow",
            };
            const std::set<std::string> newDestructibleProtos = {
                "destructible.base.powder_keg", "destructible.base.ironbound_chest", "destructible.base.wooden_crate",
                "destructible.base.ceramic_urn", "destructible.base.stone_sarcophagus", "destructible.base.siege_barricade",
                "destructible.base.crystal_ore_node", "destructible.base.plague_cauldron", "destructible.base.ice_wall_segment",
                "destructible.base.bone_totem", "destructible.base.haystack_bale", "destructible.base.ancient_relic_vault",
                "destructible.base.harvest_giant_redwood", "destructible.base.harvest_snowy_pine",
            };
            for (int t = 0; t < kDungeonThemeCount; ++t) {
                auto lay = DungeonGenerator::Generate(static_cast<DungeonTheme>(t), 5, DungeonDifficulty::Normal,
                                                      Affix_None, 606060ULL + t);
                std::set<std::string> seenKinds;
                int landmarks = 0;
                for (const auto& d : lay.terrain.doodads()) {
                    if (newLandmarkKinds.count(d.kind)) { ++landmarks; seenKinds.insert(d.kind); }
                    if (newTreeAndTerrainKinds.count(d.kind)) {
                        seenKinds.insert(d.kind);
                        const int tx = static_cast<int>(d.x), ty = static_cast<int>(d.y);
                        WCE_EXPECT_TRUE(lay.terrain.inBounds(tx, ty) && lay.terrain.cliffAt(tx, ty) == 0);
                    }
                }
                WCE_EXPECT_TRUE(landmarks >= 2); // start + boss rooms always carry landmarks
                WCE_EXPECT_TRUE(seenKinds.size() >= 5);
                int themedDest = 0;
                for (const auto& inter : lay.interactables) {
                    if (newDestructibleProtos.count(inter.destructibleProtoId)) {
                        ++themedDest;
                        WCE_EXPECT_TRUE(inter.maxHp > 0.0f && inter.hp == inter.maxHp);
                        WCE_EXPECT_TRUE(inter.radius > 0.1f && !inter.sfxDeath.empty());
                    }
                }
                WCE_EXPECT_TRUE(themedDest >= 12);
            }
            // Same seed -> bit-identical environment & interactables in a non-Molten theme as well.
            auto a1 = DungeonGenerator::Generate(DungeonTheme::TempleOfAhnQiraj, 6, DungeonDifficulty::Heroic, 0, 777ULL);
            auto a2 = DungeonGenerator::Generate(DungeonTheme::TempleOfAhnQiraj, 6, DungeonDifficulty::Heroic, 0, 777ULL);
            WCE_EXPECT_TRUE(a1.terrain.serializeBinary() == a2.terrain.serializeBinary());
            WCE_EXPECT_EQ(a1.interactables.size(), a2.interactables.size());
        }
        // Entering an elite monster room and killing only an elite lieutenant must NOT complete the dungeon
        {
            TerrainMap tEl;
            tEl.resize(32, 32);
            SimWorld simEl;
            WCE_EXPECT_TRUE(simEl.initialize(baked, tEl, 4242));
            simEl.startGame();
            EntityHandle elHero = simEl.spawnHeroClass(1, "paladin", 6.0f, 6.0f);
            WCE_EXPECT_TRUE(elHero.valid());
            simEl.addHeroExp(elHero, 1000000); // Lv.40 解锁英雄难度
            WCE_EXPECT_TRUE(simEl.enterRandomDungeon(static_cast<int32_t>(DungeonTheme::MoltenCore), 5,
                                                     static_cast<int32_t>(DungeonDifficulty::Heroic), Affix_None, 9911ULL));
            EntityHandle eliteMob = kInvalidEntity;
            for (EntityHandle h : simEl.allAliveUnits()) {
                if (simEl.getUnitProtoId(h) == "unit.dgn.molten_core_brute") { eliteMob = h; break; }
            }
            if (!eliteMob.valid()) {
                eliteMob = simEl.createUnit(7, "unit.dgn.molten_core_brute", simEl.dungeonState().bossRoomCenter.x - 4.0f,
                                            simEl.dungeonState().bossRoomCenter.y);
            }
            WCE_EXPECT_TRUE(eliteMob.valid());
            simEl.dealDamage(kInvalidEntity, eliteMob, 9999999.0f);
            WCE_EXPECT_TRUE(!simEl.dungeonState().bossDefeated);
            WCE_EXPECT_TRUE(!simEl.dungeonState().completed);
        }

        // 12c. GameBalanceConfig dynamic scaling: Lv.10 Mythic+ strictly stronger than Lv.1 Normal!
        TerrainMap terInit;
        terInit.resize(32, 32);
        SimWorld simLow, simHigh;
        WCE_EXPECT_TRUE(simLow.initialize(baked, terInit, 1111));
        WCE_EXPECT_TRUE(simHigh.initialize(baked, terInit, 1111));
        simLow.startGame();
        simHigh.startGame();

        WCE_EXPECT_TRUE(simLow.enterRandomDungeon(static_cast<int32_t>(DungeonTheme::MoltenCore), 1,
                                                  static_cast<int32_t>(DungeonDifficulty::Normal), Affix_None, 77777ULL));
        // 大秘境需 Lv.60：先以 Lv.40 进入普通副本，再在副本内升到 60 后切换 Mythic+。
        EntityHandle highHero = simHigh.spawnHeroClass(1, "paladin", 6.0f, 6.0f);
        WCE_EXPECT_TRUE(highHero.valid());
        simHigh.addHeroExp(highHero, 1000000); // Lv.40
        WCE_EXPECT_TRUE(simHigh.enterRandomDungeon(static_cast<int32_t>(DungeonTheme::MoltenCore), 1,
                                                   static_cast<int32_t>(DungeonDifficulty::Normal), Affix_None, 77777ULL));
        simHigh.addHeroExp(highHero, 10000000); // 副本内升至 Lv.60
        WCE_EXPECT_EQ(simHigh.getHeroLevel(highHero), SimWorld::kHeroMaxLevel);
        WCE_EXPECT_TRUE(simHigh.enterRandomDungeon(static_cast<int32_t>(DungeonTheme::MoltenCore), 10,
                                                   static_cast<int32_t>(DungeonDifficulty::MythicPlus),
                                                   Affix_Fortified | Affix_Tyrannical, 77777ULL));
        WCE_EXPECT_TRUE(simLow.terrainRevision() > 1);
        WCE_EXPECT_TRUE(simLow.dungeonState().active && simHigh.dungeonState().active);

        auto findBoss = [](SimWorld& w) -> EntityHandle {
            for (EntityHandle h : w.allAliveUnits()) {
                if (w.getUnitProtoId(h) == "unit.wow.ragnaros") return h;
            }
            return kInvalidEntity;
        };
        EntityHandle lowBoss = findBoss(simLow);
        EntityHandle highBoss = findBoss(simHigh);
        WCE_EXPECT_TRUE(lowBoss.valid() && highBoss.valid());
        auto lowV = simLow.inspectUnit(lowBoss);
        auto highV = simHigh.inspectUnit(highBoss);
        WCE_EXPECT_TRUE(lowV && highV);
        WCE_EXPECT_TRUE(highV->maxHp > lowV->maxHp * 4.0f);
        WCE_EXPECT_TRUE(highV->attackDamage > lowV->attackDamage * 3.0f);
        WCE_EXPECT_TRUE(highV->armor > lowV->armor + 10.0f);

        // 12d. Live WoW Skills (Blizzard, Ice Block, Infernal Summon, Bloodlust) & Legendary/Mythic Items!
        EntityHandle hero = kInvalidEntity;
        for (EntityHandle h : simLow.allAliveUnits()) {
            if (auto iv = simLow.inspectUnit(h); iv && iv->isHero && iv->owner == 1) { hero = h; break; }
        }
        WCE_EXPECT_TRUE(hero.valid());
        WCE_EXPECT_TRUE(simLow.learnAdditionalAbility(hero, "ability.wow.blizzard"));
        WCE_EXPECT_TRUE(simLow.learnAdditionalAbility(hero, "ability.wow.ice_block"));
        // Cast Ice Block -> grants Invulnerability blocking 100% damage
        simLow.castAbilityAtPoint(hero, "ability.wow.ice_block", 0.0f, 0.0f, 1);
        float hpIce = simLow.getUnitHP(hero);
        simLow.dealDamage(lowBoss, hero, 200.0f);
        WCE_EXPECT_NEAR(simLow.getUnitHP(hero), hpIce, 0.01f);

        // Cast Infernal Summon -> spawns unit.wow.infernal_golem!
        std::size_t preInf = simLow.aliveUnitCount();
        simLow.castAbilityAtPoint(hero, "ability.wow.infernal_summon",
                                  simLow.dungeonState().startSpawnPos.x + 1.5f,
                                  simLow.dungeonState().startSpawnPos.y, 1);
        WCE_EXPECT_EQ(simLow.aliveUnitCount(), preInf + 1);

        // Equip Mythic Shadowmourne (2H 155~215 dmg, Lv.60) -> boosts weapon maxDamage & expectedDps massively!
        WCE_EXPECT_TRUE(simLow.setHeroLevel(hero, 60));
        auto preSmView = simLow.inspectUnit(hero);
        float maxDmgPreSm = preSmView->maxDamage;
        float dpsPreSm = preSmView->expectedDps;
        WCE_EXPECT_TRUE(simLow.equipItemDirect(hero, "item.wow.shadowmourne"));
        auto postSmView = simLow.inspectUnit(hero);
        WCE_EXPECT_TRUE(postSmView->maxDamage > maxDmgPreSm + 100.0f);
        WCE_EXPECT_TRUE(postSmView->expectedDps > dpsPreSm + 80.0f);

        // Defeating the Raid Boss completes the dungeon & drops loot.wow.raid_boss!
        simLow.dealDamage(hero, lowBoss, 999999.0f);
        WCE_EXPECT_TRUE(simLow.dungeonState().bossDefeated);
        WCE_EXPECT_TRUE(simLow.dungeonState().completed);
        WCE_EXPECT_TRUE(!simLow.buildSnapshotNow().groundItems.empty());
    }

    RunClassicDungeonBossTests(demo.objectDb);

    // 13. HD Open World Demo Map (720x720): Pack -> Load -> 9 HD Class Heroes + Abundant Wild Monsters + Auto-Respawn!
    {
        MapProject hdProj = MapProject::CreateHdShowcaseDemoMap(schemaDir);
        WCE_EXPECT_EQ(hdProj.terrain.width(), 720);
        WCE_EXPECT_EQ(hdProj.terrain.height(), 720);
        WCE_EXPECT_EQ(hdProj.creepCamps.size(), std::size_t{38});

        auto tmpHdWmap = std::filesystem::temp_directory_path() / "wce_test_hd_showcase.wmap";
        auto rep = MapPacker::PackToWmap(hdProj, tmpHdWmap);
        WCE_EXPECT_TRUE(rep.ok);

        SimWorld hdSim;
        std::string err;
        WCE_EXPECT_TRUE(MapPacker::LoadWmapIntoSim(tmpHdWmap, hdSim, nullptr, &err));
        WCE_EXPECT_EQ(hdSim.terrain().width(), 720);
        WCE_EXPECT_EQ(hdSim.terrain().height(), 720);
        WCE_EXPECT_EQ(hdSim.creepCamps().size(), std::size_t{38});
        hdSim.startGame();
        WCE_EXPECT_TRUE(hdSim.stepTick()); // Tick 1 dispatches OnMapInit + initial full-pack creep camp spawns!

        // Verify all 38 creep camps and their patrol waypoints sit on walkable dry land.
        const float hdWaterLevel = hdSim.terrain().environment().waterLevel;
        for (const auto& camp : hdSim.creepCamps()) {
            WCE_EXPECT_TRUE(hdSim.terrain().isWorldWalkable(camp.pos.x, camp.pos.y));
            WCE_EXPECT_TRUE(hdSim.terrain().sampleHeight(camp.pos.x, camp.pos.y) >= hdWaterLevel);
            for (const Vec2& wp : camp.patrolWaypoints) {
                WCE_EXPECT_TRUE(hdSim.terrain().isWorldWalkable(wp.x, wp.y));
                WCE_EXPECT_TRUE(hdSim.terrain().sampleHeight(wp.x, wp.y) >= hdWaterLevel);
            }
        }

        // Verify every statically placed hostile wild monster (including patrol waypoints)
        // and every friendly defense tower sits on walkable dry land.
        int32_t staticHostileCount = 0;
        int32_t friendlyTowerCount = 0;
        for (const auto& up : hdSim.terrain().unitPlacements()) {
            const bool isStaticHostile = (up.owner == 2 || up.owner == 7);
            const bool isFriendlyTower = (up.owner == 1 &&
                (up.protoId == "unit.base.tower" || up.protoId == "unit.custom.frost_tower"));
            if (isStaticHostile) {
                ++staticHostileCount;
                WCE_EXPECT_TRUE(hdSim.terrain().isWorldWalkable(up.x, up.y));
                WCE_EXPECT_TRUE(hdSim.terrain().sampleHeight(up.x, up.y) >= hdWaterLevel);
                for (const Vec2& wp : up.patrolWaypoints) {
                    WCE_EXPECT_TRUE(hdSim.terrain().isWorldWalkable(wp.x, wp.y));
                    WCE_EXPECT_TRUE(hdSim.terrain().sampleHeight(wp.x, wp.y) >= hdWaterLevel);
                }
            } else if (isFriendlyTower) {
                ++friendlyTowerCount;
                WCE_EXPECT_TRUE(hdSim.terrain().isWorldWalkable(up.x, up.y));
                WCE_EXPECT_TRUE(hdSim.terrain().sampleHeight(up.x, up.y) >= hdWaterLevel);
            }
        }
        WCE_EXPECT_TRUE(staticHostileCount >= 80);
        WCE_EXPECT_EQ(friendlyTowerCount, 4);

        // All 9 HD class heroes (including Hunter!) spawned on OnMapInit with distinct modelKinds,
        // and all 7 HD World Bosses + all static hostile monsters + friendly towers sit on walkable dry land.
        std::set<std::string> classModels;
        std::set<std::string> foundWorldBosses;
        const std::set<std::string> expectedWorldBosses = {
            "unit.wow.ragnaros",
            "unit.wow.lich_king",
            "unit.wow.illidan",
            "unit.boss.onyxia",
            "unit.boss.kelthuzad",
            "unit.boss.kaelthas",
            "unit.boss.vashj",
        };
        int32_t wildMonsterCount = 0;
        int32_t liveFriendlyTowers = 0;
        EntityHandle sampleWildUnit = kInvalidEntity;
        Vec2 sampleWildPos{0.0f, 0.0f};
        EntityHandle sampleCampMob = kInvalidEntity;
        Vec2 sampleCampPos{0.0f, 0.0f};
        for (const auto& u : hdSim.buildSnapshotNow().units) {
            if (u.isHero && u.owner == 1) classModels.insert(u.modelKind);
            if (u.owner == 1 && u.isStructure) {
                ++liveFriendlyTowers;
                WCE_EXPECT_TRUE(hdSim.terrain().isWorldWalkable(u.pos.x, u.pos.y));
                WCE_EXPECT_TRUE(hdSim.terrain().sampleHeight(u.pos.x, u.pos.y) >= hdWaterLevel);
            }
            if (!u.isHero && !u.isStructure && (u.owner == 2 || u.owner == 7)) {
                ++wildMonsterCount;
                WCE_EXPECT_TRUE(u.protoId != "unit.base.boss_warlord");
                if (u.owner == 2) {
                    WCE_EXPECT_TRUE(hdSim.terrain().isWorldWalkable(u.pos.x, u.pos.y));
                    WCE_EXPECT_TRUE(hdSim.terrain().sampleHeight(u.pos.x, u.pos.y) >= hdWaterLevel);
                }
                if (expectedWorldBosses.contains(u.protoId)) {
                    foundWorldBosses.insert(u.protoId);
                    WCE_EXPECT_TRUE(hdSim.terrain().isWorldWalkable(u.pos.x, u.pos.y));
                    WCE_EXPECT_TRUE(hdSim.terrain().sampleHeight(u.pos.x, u.pos.y) >= hdWaterLevel);
                }
                if (!sampleWildUnit.valid() && u.owner == 2 && u.protoId == "unit.custom.ghoul" &&
                    Vec2::distance(u.pos, {354.0f, 404.0f}) < 3.0f) {
                    sampleWildUnit = u.handle;
                    sampleWildPos = u.pos;
                }
                if (!sampleCampMob.valid() && u.owner == 7 &&
                    Vec2::distance(u.pos, {320.0f, 445.0f}) < 5.0f) {
                    sampleCampMob = u.handle;
                    sampleCampPos = u.pos;
                }
            }
        }
        WCE_EXPECT_EQ(liveFriendlyTowers, 4);
        WCE_EXPECT_EQ(classModels.size(), std::size_t{9});
        WCE_EXPECT_TRUE(classModels.contains("mage"));
        WCE_EXPECT_TRUE(classModels.contains("paladin"));
        WCE_EXPECT_TRUE(classModels.contains("shaman"));
        WCE_EXPECT_TRUE(classModels.contains("druid"));
        WCE_EXPECT_TRUE(classModels.contains("hunter")); // Hunter HD model (model_kind = hunter)
        WCE_EXPECT_EQ(foundWorldBosses.size(), expectedWorldBosses.size());
        for (const auto& bossId : expectedWorldBosses) {
            WCE_EXPECT_TRUE(foundWorldBosses.contains(bossId));
        }
        WCE_EXPECT_TRUE(wildMonsterCount >= 220);
        WCE_EXPECT_TRUE(sampleWildUnit.valid());
        WCE_EXPECT_TRUE(sampleCampMob.valid());

        // Kill both a placed wild monster (respawnSec=20s) and a CreepCamp mob (respawnSec=20s), then advance 22s (660 ticks)
        hdSim.killUnit(sampleWildUnit);
        hdSim.killUnit(sampleCampMob);
        WCE_EXPECT_TRUE(hdSim.stepTick());
        WCE_EXPECT_TRUE(!hdSim.isUnitAlive(sampleWildUnit));
        WCE_EXPECT_TRUE(!hdSim.isUnitAlive(sampleCampMob));

        for (int t = 0; t < 660; ++t) WCE_EXPECT_TRUE(hdSim.stepTick());
        WCE_EXPECT_TRUE(hdSim.aliveUnitCount() >= 180);

        // Verify both the fixed wild monster and the camp mob respawned near their home coordinates!
        bool wildRespawned = false;
        int32_t southCampAlive = 0;
        for (const auto& u : hdSim.buildSnapshotNow().units) {
            if (u.owner == 2 && u.protoId == "unit.custom.ghoul" &&
                Vec2::distance(u.pos, sampleWildPos) < 4.5f) {
                wildRespawned = true;
            }
            if (u.owner == 7 && Vec2::distance(u.pos, {320.0f, 445.0f}) < 20.0f) {
                ++southCampAlive;
            }
        }
        WCE_EXPECT_TRUE(wildRespawned);
        WCE_EXPECT_TRUE(southCampAlive >= 4);
        std::filesystem::remove(tmpHdWmap);
    }

    // 14. Expanded Warcraft Skill Mechanics (6-Slot Class Kits, Sustained Zone DoT/HoT, Execute 2x, Chain Bounce, Cloak Dispel, Meteor Summon, CC Mana Guard)
    {
        SimWorld skSim;
        std::string err;
        WCE_EXPECT_TRUE(MapPacker::LoadWmapIntoSim(tmpWmap, skSim, nullptr, &err));
        skSim.startGame();

        const char* allClasses[8] = {"mage", "priest", "warrior", "rogue", "warlock", "paladin", "druid", "shaman"};
        const std::size_t expectedAllSkills[8] = {12, 11, 13, 11, 13, 14, 13, 15}; // T0 starter kits + classic WoW class skills
        for (int i = 0; i < 8; ++i) {
            EntityHandle ch = skSim.spawnHeroClass(1, allClasses[i], 10.0f + i * 1.5f, 10.0f);
            auto iv = skSim.inspectUnit(ch);
            WCE_EXPECT_TRUE(iv.has_value());
            WCE_EXPECT_EQ(iv->abilities.size(), expectedAllSkills[i]);
        }

        // 14a. Sustained Zone DoT (Blizzard) ticks multiple times over 2.5s
        EntityHandle mage = skSim.spawnHeroClass(1, "mage", 14.0f, 20.0f);
        EntityHandle dummy1 = skSim.createUnit(2, "unit.test.cc_dummy", 22.0f, 20.0f);
        WCE_EXPECT_TRUE(skSim.stepTick()); // Populate spatial grid
        float hpBefore = skSim.getUnitHP(dummy1);
        skSim.castAbilityAtPoint(mage, "ability.wow.blizzard", 22.0f, 20.0f, 1);
        float hpPulse1 = skSim.getUnitHP(dummy1);
        WCE_EXPECT_TRUE(hpPulse1 < hpBefore);
        for (int t = 0; t < 45; ++t) WCE_EXPECT_TRUE(skSim.stepTick());
        float hpPulseLater = skSim.getUnitHP(dummy1);
        WCE_EXPECT_TRUE(hpPulseLater < hpPulse1);

        // 14b. Execute deals 2x damage on <=35% HP target vs full HP target (zero-crit caster for determinism)
        {
            ObjectDatabase exDb = demo.objectDb;
            WCE_EXPECT_TRUE(exDb.createDerived("unit.test.exec_war", "unit.base.hero") != nullptr);
            WCE_EXPECT_TRUE(exDb.setField("unit.test.exec_war", "crit_chance", 0.0));
            WCE_EXPECT_TRUE(exDb.setField("unit.test.exec_war", "base_agi", 0.0));
            WCE_EXPECT_TRUE(exDb.setField("unit.test.exec_war", "base_int", 0.0));
            TerrainMap exTer;
            exTer.resize(24, 24);
            SimWorld exSim;
            WCE_EXPECT_TRUE(exSim.initialize(exDb.bake(), exTer, 77));
            exSim.startGame();
            EntityHandle war = exSim.createUnit(1, "unit.test.exec_war", 20.0f, 12.0f);
            EntityHandle fullT = exSim.createUnit(2, "unit.wow.ragnaros", 22.0f, 12.0f);
            EntityHandle lowT = exSim.createUnit(2, "unit.wow.ragnaros", 26.0f, 12.0f);
            exSim.setUnitHP(lowT, exSim.getUnitHP(lowT) * 0.28f);
            exSim.stepTick();
            float fullPre = exSim.getUnitHP(fullT);
            float lowPre = exSim.getUnitHP(lowT);
            // 物理技能接入未命中/躲闪/招架判定后，单次出手可能被规避；重试直到落地一次再比较 2x 处决伤害
            auto castExecuteUntilHit = [&](float tx, float ty, EntityHandle target, float preHp) -> float {
                for (int attempt = 0; attempt < 30; ++attempt) {
                    exSim.castAbilityAtPoint(war, "ability.wow.execute", tx, ty, 1);
                    const float lost = preHp - exSim.getUnitHP(target);
                    if (lost > 0.0f) return lost;
                }
                return 0.0f;
            };
            float fullLost = castExecuteUntilHit(22.0f, 12.0f, fullT, fullPre);
            float lowLost = castExecuteUntilHit(26.0f, 12.0f, lowT, lowPre);
            WCE_EXPECT_TRUE(fullLost > 0.0f && lowLost > fullLost * 1.75f);
        }

        // 14c. Chain Lightning bounces across multiple nearby enemies
        EntityHandle sha = skSim.spawnHeroClass(1, "shaman", 15.0f, 30.0f);
        EntityHandle c1 = skSim.createUnit(2, "unit.wow.scarlet_crusader", 18.0f, 30.0f);
        EntityHandle c2 = skSim.createUnit(2, "unit.wow.scarlet_crusader", 20.5f, 30.0f);
        EntityHandle c3 = skSim.createUnit(2, "unit.wow.scarlet_crusader", 23.0f, 30.0f);
        WCE_EXPECT_TRUE(skSim.stepTick()); // Populate spatial grid
        float c1Pre = skSim.getUnitHP(c1), c2Pre = skSim.getUnitHP(c2), c3Pre = skSim.getUnitHP(c3);
        for (int attempt = 0; attempt < 5; ++attempt) {
            skSim.castAbilityAtPoint(sha, "ability.class.chain_lightning", 18.0f, 30.0f, 1);
            if (skSim.getUnitHP(c1) < c1Pre && skSim.getUnitHP(c2) < c2Pre && skSim.getUnitHP(c3) < c3Pre) break;
        }
        WCE_EXPECT_TRUE(skSim.getUnitHP(c1) < c1Pre && skSim.getUnitHP(c2) < c2Pre && skSim.getUnitHP(c3) < c3Pre);

        // 14d. Cloak of Shadows dispels harmful debuffs + grants invulnerability
        EntityHandle rog = skSim.spawnHeroClass(1, "rogue", 25.0f, 30.0f);
        skSim.addBuffFromSource(dummy1, rog, "buff.class.agony", 6.0f);
        skSim.castAbilityAtPoint(rog, "ability.wow.cloak_of_shadows", 25.0f, 30.0f, 1);
        float rogHp = skSim.getUnitHP(rog);
        skSim.dealDamage(dummy1, rog, 150.0f);
        WCE_EXPECT_NEAR(skSim.getUnitHP(rog), rogHp, 0.01f);

        // 14e. Stunned caster attempting castAbilitySlot does NOT lose mana
        EntityHandle stunMage = skSim.spawnHeroClass(1, "mage", 8.0f, 8.0f);
        skSim.addBuffFromSource(dummy1, stunMage, "buff.base.stun", 3.0f);
        auto smViewPre = skSim.inspectUnit(stunMage);
        WCE_EXPECT_TRUE(smViewPre.has_value());
        float mpBeforeStun = smViewPre->mana;
        WCE_EXPECT_TRUE(!skSim.castAbilitySlot(stunMage, 0, 12.0f, 8.0f));
        auto smViewPost = skSim.inspectUnit(stunMage);
        WCE_EXPECT_TRUE(smViewPost.has_value());
        WCE_EXPECT_NEAR(smViewPost->mana, mpBeforeStun, 0.01f);
    }

    // 15. Class Resource Systems (Mage Mana, Warrior Rage, Rogue Energy+ComboPoints, Hunter Focus) + Hunter Class Full Suite!
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(32, 32);
        SimWorld resSim;
        WCE_EXPECT_TRUE(resSim.initialize(baked, ter, 515151));
        resSim.startGame();

        // 15a. Mage Mana: scales with INT (>500), spends on spell, regenerates passively, Evocation restores +180 Mana!
        EntityHandle mage = resSim.spawnHeroClass(1, "mage", 8.0f, 10.0f);
        auto mv0 = resSim.inspectUnit(mage);
        WCE_EXPECT_TRUE(mv0 && mv0->resourceType == ResourceType::Mana);
        WCE_EXPECT_TRUE(mv0->maxMana > 500.0f);
        WCE_EXPECT_EQ(resSim.getUnitResourceType(mage), std::string("mana"));
        resSim.setUnitMana(mage, 100.0f);
        // WoW: single-target spells need a live enemy under the click point.
        EntityHandle fbTarget = resSim.createUnit(2, "unit.test.cc_dummy", 12.0f, 10.0f);
        WCE_EXPECT_TRUE(resSim.castAbilitySlot(mage, 0, 12.0f, 10.0f)); // Frostbolt spends Mana & triggers 5s FSR
        resSim.killUnit(fbTarget);
        float mpAfterCast = resSim.getUnitMana(mage);
        WCE_EXPECT_TRUE(mpAfterCast < 100.0f);
        // During the 5-second rule (first 30 ticks = 1s), Spirit regen is suppressed
        for (int t = 0; t < 30; ++t) WCE_EXPECT_TRUE(resSim.stepTick());
        float mpDuringFsr = resSim.getUnitMana(mage);
        WCE_EXPECT_TRUE(mpDuringFsr < mpAfterCast + 2.0f);
        // After 5s FSR window expires (180 more ticks = 6s), full Spirit + out-of-combat Mana regen resumes!
        for (int t = 0; t < 180; ++t) WCE_EXPECT_TRUE(resSim.stepTick());
        WCE_EXPECT_TRUE(resSim.getUnitMana(mage) > mpDuringFsr + 4.0f); // Passive Mana regen after 5s FSR
        float mpPreEvo = resSim.getUnitMana(mage);
        resSim.castAbilityAtPoint(mage, "ability.mage.evocation", 8.0f, 10.0f, 1);
        WCE_EXPECT_TRUE(resSim.getUnitMana(mage) >= mpPreEvo + 170.0f);

        // 15b. Warrior Rage: fixed 0..100 cap, starts at 25, Charge costs 0 & generates +25, combat generates Rage, out-of-combat decays!
        EntityHandle war = resSim.spawnHeroClass(1, "warrior", 14.0f, 10.0f);
        EntityHandle target = resSim.createUnit(2, "unit.wow.ragnaros", 17.0f, 10.0f);
        auto wv0 = resSim.inspectUnit(war);
        WCE_EXPECT_TRUE(wv0 && wv0->resourceType == ResourceType::Rage);
        WCE_EXPECT_NEAR(wv0->maxMana, 100.0f, 0.01f);
        WCE_EXPECT_NEAR(wv0->mana, 25.0f, 0.01f);
        WCE_EXPECT_EQ(resSim.getUnitResourceType(war), std::string("rage"));
        WCE_EXPECT_TRUE(resSim.castAbilitySlot(war, 0, 17.0f, 10.0f)); // Charge: 0 cost, +25 Rage -> 50 Rage (skill hit must NOT add +14!)
        WCE_EXPECT_NEAR(resSim.getUnitMana(war), 50.0f, 0.5f);
        // Mortal Strike (slot 1): costs 30 Rage, must NOT refund +14 Rage on skill hit, and applies buff.wow.mortal_wounds (-4 armor)!
        float targetArmorPreMs = resSim.inspectUnit(target)->armor;
        WCE_EXPECT_TRUE(resSim.castAbilitySlot(war, 1, 17.0f, 10.0f));
        WCE_EXPECT_NEAR(resSim.getUnitMana(war), 20.0f, 0.5f);
        WCE_EXPECT_TRUE(resSim.inspectUnit(target)->armor < targetArmorPreMs - 3.5f);
        // Verify Colossus Smash (execute_strike + buff.base.sunder) and previously missing buffs exist in baked DB!
        WCE_EXPECT_TRUE(baked.getBuffById(ProtoId("buff.base.sunder")) != nullptr);
        WCE_EXPECT_TRUE(baked.getBuffById(ProtoId("buff.wow.mortal_wounds")) != nullptr);
        WCE_EXPECT_TRUE(baked.getBuffById(ProtoId("buff.base.shield_wall")) != nullptr);
        WCE_EXPECT_TRUE(baked.getBuffById(ProtoId("buff.base.poison")) != nullptr);
        {
            // Verify execute_strike deals 2x on <=35% HP target AND applies buff.base.sunder (-6 armor)
            EntityHandle csFull = resSim.createUnit(2, "unit.test.cc_dummy", 22.0f, 6.0f);
            EntityHandle csLow  = resSim.createUnit(2, "unit.test.cc_dummy", 26.0f, 6.0f);
            resSim.stepTick();
            float csLowMaxHp = resSim.inspectUnit(csLow)->maxHp;
            resSim.dealDamage(war, csLow, csLowMaxHp * 0.72f); // drop csLow below 35% HP
            float hpFull0 = resSim.getUnitHP(csFull);
            float hpLow0  = resSim.getUnitHP(csLow);
            float armorFull0 = resSim.inspectUnit(csFull)->armor;
            resSim.castAbilityAtPoint(war, "ability.talent.colossus_smash", 22.0f, 6.0f, 1);
            resSim.castAbilityAtPoint(war, "ability.talent.colossus_smash", 26.0f, 6.0f, 1);
            float dmgFull = hpFull0 - resSim.getUnitHP(csFull);
            float dmgLow  = hpLow0  - resSim.getUnitHP(csLow);
            WCE_EXPECT_TRUE(dmgLow > dmgFull * 1.55f);
            WCE_EXPECT_TRUE(resSim.inspectUnit(csFull)->armor <= armorFull0 - 5.5f);
            resSim.killUnit(csFull);
            resSim.killUnit(csLow);
        }
        float rageBeforeHit = resSim.getUnitMana(war);
        resSim.dealDamage(target, war, 40.0f); // Taking damage adds +8 Rage!
        WCE_EXPECT_TRUE(resSim.getUnitMana(war) >= std::min(100.0f, rageBeforeHit + 7.5f));
        // Kill target & wait > 5s (210 ticks) out of combat -> Warrior Rage decays & inspectUnit reports -3.0/s!
        resSim.killUnit(target);
        float ragePeak = resSim.getUnitMana(war);
        for (int t = 0; t < 210; ++t) WCE_EXPECT_TRUE(resSim.stepTick());
        WCE_EXPECT_TRUE(resSim.getUnitMana(war) < ragePeak - 4.0f);
        WCE_EXPECT_TRUE(resSim.inspectUnit(war)->manaRegen < -2.5f);

        // 15c. Rogue Energy + Combo Points: fixed 0..100, starts at 100, fast regen (+10/s),
        //      0-CP Finisher strictly blocked (no Energy/CD spent!), Sinister Strike (+1) + Fan of Knives (+2) build CP,
        //      Eviscerate & Kidney Shot consume CP with +25%/CP damage AND +0.35s/CP stun duration scaling!
        EntityHandle rog = resSim.spawnHeroClass(1, "rogue", 20.0f, 18.0f);
        EntityHandle dummyA = resSim.createUnit(2, "unit.wow.ragnaros", 22.0f, 18.0f);
        resSim.stepTick(); // populate spatial grid
        auto rv0 = resSim.inspectUnit(rog);
        WCE_EXPECT_TRUE(rv0 && rv0->resourceType == ResourceType::Energy);
        WCE_EXPECT_NEAR(rv0->maxMana, 100.0f, 0.01f);
        WCE_EXPECT_NEAR(rv0->mana, 100.0f, 0.01f);
        WCE_EXPECT_EQ(resSim.getUnitComboPoints(rog), 0);
        WCE_EXPECT_EQ(rv0->abilities.size(), std::size_t{11}); // 11 classic Rogue abilities (T0 starter weapons)
        WCE_EXPECT_EQ(rv0->abilities[0].abilityId, std::string("ability.class.sinister_strike"));
        WCE_EXPECT_EQ(rv0->abilities[0].comboDelta, 1);
        WCE_EXPECT_EQ(rv0->abilities[2].abilityId, std::string("ability.class.eviscerate"));
        WCE_EXPECT_EQ(rv0->abilities[2].comboDelta, -1);
        WCE_EXPECT_EQ(rv0->abilities[3].abilityId, std::string("ability.wow.kidney_shot"));
        WCE_EXPECT_EQ(rv0->abilities[3].comboDelta, -1);

        // 0-CP Finisher gate: Eviscerate (slot 2) & Kidney Shot (slot 3) MUST fail at 0 CP without spending Energy or triggering CD!
        WCE_EXPECT_TRUE(!resSim.castAbilitySlot(rog, 2, 22.0f, 18.0f));
        WCE_EXPECT_TRUE(!resSim.castAbilitySlot(rog, 3, 22.0f, 18.0f));
        WCE_EXPECT_NEAR(resSim.getUnitMana(rog), 100.0f, 0.01f);
        WCE_EXPECT_NEAR(resSim.inspectUnit(rog)->abilities[2].cooldownSec, 0.0f, 0.01f);
        WCE_EXPECT_NEAR(resSim.inspectUnit(rog)->abilities[3].cooldownSec, 0.0f, 0.01f);

        // Build 3 CP: Sinister Strike (30 Energy, +1 CP, 1.0s Energy GCD) -> wait GCD -> Fan of Knives (35 Energy, +2 CP) -> 3 CP!
        WCE_EXPECT_TRUE(resSim.castAbilitySlot(rog, 0, 22.0f, 18.0f)); // Sinister Strike: -30 Energy, +1 CP
        for (int t = 0; t < 30; ++t) WCE_EXPECT_TRUE(resSim.stepTick()); // wait 1.0s Energy GCD
        resSim.setUnitMana(rog, 70.0f); // normalize energy to verify exact 35-Energy deduction
        WCE_EXPECT_TRUE(resSim.castAbilitySlot(rog, 1, 22.0f, 18.0f)); // Fan of Knives: -35 Energy, +2 CP -> total 3 CP!
        WCE_EXPECT_EQ(resSim.getUnitComboPoints(rog), 3);
        float energyLow = resSim.getUnitMana(rog);
        WCE_EXPECT_NEAR(energyLow, 35.0f, 0.5f);
        for (int t = 0; t < 30; ++t) WCE_EXPECT_TRUE(resSim.stepTick()); // 1 second -> +10+ Energy regen & GCD clears!
        WCE_EXPECT_TRUE(resSim.getUnitMana(rog) > energyLow + 9.5f);
        // Finisher Eviscerate (slot 2) consumes all 3 CP back to 0 and deals heavy damage!
        float dummyHpBeforeEv = resSim.getUnitHP(dummyA);
        WCE_EXPECT_TRUE(resSim.castAbilitySlot(rog, 2, 22.0f, 18.0f));
        WCE_EXPECT_EQ(resSim.getUnitComboPoints(rog), 0);
        // Threshold re-baselined after spec_damage_mult removal: Lv1 eviscerate on Ragnaros' armor
        // now lands ~81 (was ~115 with the old 0.91 rogue multiplier), so 100 no longer means "landed".
        WCE_EXPECT_TRUE(resSim.getUnitHP(dummyA) < dummyHpBeforeEv - 60.0f);
        resSim.killUnit(dummyA);

        // Verify Kidney Shot (slot 3) buffDur combo scaling: 5-CP Kidney Shot stuns longer than 1-CP Kidney Shot!
        {
            TerrainMap kTer;
            kTer.resize(24, 24);
            auto kSimPtr = std::make_unique<SimWorld>();
            SimWorld& kSim = *kSimPtr;
            WCE_EXPECT_TRUE(kSim.initialize(baked, kTer, 7171));
            kSim.startGame();
            // First build 5 CP on rog5 cleanly before spawning rog1 so rog1 cannot gain extra CP from melee hits during the 45-tick wait.
            EntityHandle rog5 = kSim.spawnHeroClass(1, "rogue", 16.0f, 8.0f);
            EntityHandle tgt5 = kSim.createUnit(2, "unit.test.cc_dummy", 17.8f, 8.0f); // Non-boss stationary dummy so Kidney stun applies
            kSim.stepTick();
            WCE_EXPECT_TRUE(kSim.castAbilitySlot(rog5, 0, 17.8f, 8.0f)); // Sinister Strike: +1 CP (1.0s Energy GCD)
            for (int t = 0; t < 30; ++t) WCE_EXPECT_TRUE(kSim.stepTick());
            WCE_EXPECT_TRUE(kSim.castAbilitySlot(rog5, 1, 17.8f, 8.0f)); // Fan of Knives: +2 CP
            WCE_EXPECT_TRUE(kSim.castAbilitySlot(rog5, 4, 17.0f, 8.0f)); // Shadowstep: off-GCD +1 CP!
            for (int t = 0; t < 45; ++t) WCE_EXPECT_TRUE(kSim.stepTick());
            if (kSim.getUnitComboPoints(rog5) < 5) {
                kSim.addUnitResource(rog5, 100.0f);
                WCE_EXPECT_TRUE(kSim.castAbilitySlot(rog5, 0, 17.8f, 8.0f));
            }
            WCE_EXPECT_EQ(kSim.getUnitComboPoints(rog5), 5);

            // Now spawn rog1 + tgt1 out of melee range, grant exactly 1 CP via Shadowstep, and immediately cast Kidney Shot!
            EntityHandle rog1 = kSim.spawnHeroClass(1, "rogue", 5.0f, 8.0f);
            EntityHandle tgt1 = kSim.createUnit(2, "unit.test.cc_dummy", 9.8f, 8.0f);
            kSim.stepTick();
            WCE_EXPECT_EQ(kSim.getUnitComboPoints(rog1), 0);
            WCE_EXPECT_TRUE(kSim.castAbilitySlot(rog1, 4, 9.2f, 8.0f)); // Shadowstep: +1 CP
            WCE_EXPECT_EQ(kSim.getUnitComboPoints(rog1), 1);

            // Refill energy and cast Kidney Shot (slot 3, base stun 2.5s -> 1CP=2.85s=86t, 5CP=4.25s=128t)
            kSim.addUnitResource(rog1, 100.0f);
            kSim.addUnitResource(rog5, 100.0f);
            WCE_EXPECT_EQ(kSim.getUnitComboPoints(rog1), 1);
            WCE_EXPECT_EQ(kSim.getUnitComboPoints(rog5), 5);
            WCE_EXPECT_TRUE(kSim.castAbilitySlot(rog1, 3, 9.8f, 8.0f));
            WCE_EXPECT_TRUE(kSim.castAbilitySlot(rog5, 3, 17.8f, 8.0f));
            WCE_EXPECT_EQ(kSim.getUnitComboPoints(rog1), 0);
            WCE_EXPECT_EQ(kSim.getUnitComboPoints(rog5), 0);

            // Isolate the Kidney Shot CC window from auto-attack procs: pull both dummies out of
            // melee range inside the 24x24 arena so on-hit effects cannot refresh or add stuns.
            WCE_EXPECT_TRUE(kSim.setUnitPosition(tgt1, {3.0f, 20.0f}));
            WCE_EXPECT_TRUE(kSim.setUnitPosition(tgt5, {20.0f, 20.0f}));
            // Advance 100 ticks (~3.33s): 1-CP stun (2.85s) has EXPIRED, while 5-CP stun (4.25s) is STILL ACTIVE!
            for (int t = 0; t < 100; ++t) WCE_EXPECT_TRUE(kSim.stepTick());
            RenderSnapshot kSnap = kSim.buildSnapshotNow();
            bool tgt1Stunned = false, tgt5Stunned = false;
            for (const auto& u : kSnap.units) {
                if (u.handle == tgt1) tgt1Stunned = u.isStunned;
                if (u.handle == tgt5) tgt5Stunned = u.isStunned;
            }
            WCE_EXPECT_TRUE(!tgt1Stunned);
            WCE_EXPECT_TRUE(tgt5Stunned);
        }

        // 15d. Hunter Class + Focus System + Pet Summon + Freezing Trap + Bestial Wrath + Dragonstalker Set + Talents!
        EntityHandle hun = resSim.spawnHeroClass(1, "hunter", 10.0f, 24.0f);
        auto hv0 = resSim.inspectUnit(hun);
        WCE_EXPECT_TRUE(hv0.has_value());
        WCE_EXPECT_EQ(resSim.getHeroClass(hun), std::string("hunter"));
        WCE_EXPECT_TRUE(hv0->resourceType == ResourceType::Focus);
        WCE_EXPECT_TRUE(hv0->armorProficiency == ArmorClass::Mail);
        WCE_EXPECT_NEAR(hv0->maxMana, 100.0f, 0.01f);
        WCE_EXPECT_NEAR(hv0->mana, 100.0f, 0.01f);
        WCE_EXPECT_EQ(hv0->abilities.size(), std::size_t{14}); // 10 classic Hunter skills + 4 Aspects (T0 starter bow)
        {
            // Verify Dragonstalker 2pc activates on a Lv.60 Hunter
            EntityHandle hun60 = resSim.spawnHeroClass(1, "hunter", 6.0f, 24.0f);
            WCE_EXPECT_TRUE(resSim.setHeroLevel(hun60, 60));
            WCE_EXPECT_TRUE(resSim.equipItemDirect(hun60, "item.class.dragonstalker_helm"));
            WCE_EXPECT_TRUE(resSim.equipItemDirect(hun60, "item.class.dragonstalker_chest"));
            auto hv60 = resSim.inspectUnit(hun60);
            WCE_EXPECT_TRUE(hv60.has_value() && !hv60->activeSets.empty() && hv60->activeSets[0].tier2Active);
            resSim.removeUnit(hun60);
        }

        EntityHandle prey = resSim.createUnit(2, "unit.wow.ragnaros", 16.0f, 24.0f);
        float preyHp0 = resSim.getUnitHP(prey);
        WCE_EXPECT_TRUE(resSim.castAbilitySlot(hun, 0, 16.0f, 24.0f)); // Q: Aimed Shot (-25 Focus, flying projectile!)
        WCE_EXPECT_NEAR(resSim.getUnitMana(hun), 75.0f, 1.0f);
        for (int t = 0; t < 45; ++t) {
            resSim.setUnitPosition(prey, {16.0f, 24.0f});
            WCE_EXPECT_TRUE(resSim.stepTick()); // 1.5s GCD + Aimed Shot impact
        }
        WCE_EXPECT_TRUE(resSim.getUnitHP(prey) < preyHp0);
        resSim.setUnitMana(hun, 75.0f);
        WCE_EXPECT_TRUE(resSim.castAbilitySlot(hun, 1, 16.0f, 24.0f)); // W: Multi-Shot (-30 Focus)
        WCE_EXPECT_NEAR(resSim.getUnitMana(hun), 45.0f, 1.0f);
        for (int t = 0; t < 45; ++t) {
            resSim.setUnitPosition(prey, {16.0f, 24.0f});
            WCE_EXPECT_TRUE(resSim.stepTick());
        }
        resSim.setUnitMana(hun, 45.0f);
        WCE_EXPECT_TRUE(resSim.castAbilitySlot(hun, 2, 16.0f, 24.0f)); // E: Freezing Trap (-20 Focus, Stuns!)
        float focusAfterVolley = resSim.getUnitMana(hun);
        WCE_EXPECT_NEAR(focusAfterVolley, 25.0f, 1.0f);
        for (int t = 0; t < 45; ++t) {
            resSim.setUnitPosition(prey, {16.0f, 24.0f});
            WCE_EXPECT_TRUE(resSim.stepTick()); // clear GCD before Call Pet
        }
        // R: Call Beast Companion summons unit.hunter.wolf_pet!
        std::size_t prePetCount = resSim.aliveUnitCount();
        WCE_EXPECT_TRUE(resSim.castAbilitySlot(hun, 3, 10.0f, 24.0f)); // -25 Focus
        WCE_EXPECT_EQ(resSim.aliveUnitCount(), prePetCount + 1);
        auto hvPet1 = resSim.inspectUnit(hun);
        WCE_EXPECT_TRUE(hvPet1 && hvPet1->activePets.size() == 1);
        EntityHandle petH1 = hvPet1->activePets[0].handle;

        // Re-casting Call Pet refreshes existing pet instead of stacking duplicate wolves!
        resSim.castAbilityAtPoint(hun, "ability.hunter.call_pet", 10.0f, 24.0f, 1);
        WCE_EXPECT_EQ(resSim.aliveUnitCount(), prePetCount + 1);
        auto hvPet2 = resSim.inspectUnit(hun);
        WCE_EXPECT_TRUE(hvPet2 && hvPet2->activePets.size() == 1);
        EntityHandle petH2 = hvPet2->activePets[0].handle;
        WCE_EXPECT_TRUE(petH2 != petH1);

        // Move pet far away (>10m) and spawn an adjacent friendly footman (1.2m from Hunter):
        // F: Bestial Wrath must buff Hunter + distant pet, and MUST NOT buff the unrelated footman!
        WCE_EXPECT_TRUE(resSim.setUnitPosition(petH2, {22.0f, 24.0f}));
        EntityHandle bystanderFootman = resSim.createUnit(1, "unit.base.melee", 11.2f, 24.0f);
        resSim.stepTick();
        float footmanDmgPreBw = resSim.inspectUnit(bystanderFootman)->attackDamage;
        float petDmgPreBw = resSim.inspectUnit(petH2)->attackDamage;
        float focusPreBw = resSim.getUnitMana(hun);
        WCE_EXPECT_TRUE(resSim.castAbilitySlot(hun, 4, 10.0f, 24.0f));
        WCE_EXPECT_TRUE(resSim.getUnitMana(hun) >= std::min(100.0f, focusPreBw + 28.0f));
        WCE_EXPECT_TRUE(resSim.inspectUnit(petH2)->attackDamage > petDmgPreBw * 1.25f);
        WCE_EXPECT_TRUE(resSim.inspectUnit(hun)->activePets[0].hasBestialWrath);
        WCE_EXPECT_NEAR(resSim.inspectUnit(bystanderFootman)->attackDamage, footmanDmgPreBw, 0.01f);

        // Verify out-of-combat pet auto-follows master when Hunter moves far away!
        resSim.killUnit(prey);
        WCE_EXPECT_TRUE(resSim.setUnitPosition(hun, {6.0f, 24.0f}));
        WCE_EXPECT_TRUE(resSim.setUnitPosition(petH2, {18.0f, 24.0f}));
        float petDistBefore = Vec2::distance(resSim.inspectUnit(hun)->pos, resSim.inspectUnit(petH2)->pos);
        for (int t = 0; t < 45; ++t) WCE_EXPECT_TRUE(resSim.stepTick());
        float petDistAfter = Vec2::distance(resSim.inspectUnit(hun)->pos, resSim.inspectUnit(petH2)->pos);
        WCE_EXPECT_TRUE(petDistAfter < petDistBefore - 2.0f);

        // Exclusive Hunter Talents work on Hunter and are rejected on Mage!
        resSim.addHeroExp(hun, 300);
        WCE_EXPECT_TRUE(resSim.learnTalent(hun, "talent.hunter.marksmanship"));
        WCE_EXPECT_TRUE(resSim.learnTalent(hun, "talent.hunter.beast_mastery"));
        resSim.addHeroExp(mage, 300);
        WCE_EXPECT_TRUE(!resSim.learnTalent(mage, "talent.hunter.marksmanship"));
    }

    // 16. New Systems Verification:
    //     (a) Complete 5 Primary Stats (STA/STR/AGI/INT/SPI) + Crit/Dodge/Armor & Mitigation
    //     (b) 60-Slot Default Inventory + Per-Level +60 Bag Expansion + Sort + Save/Load
    //     (c) Talent Tree Tier-3 & Zero-Drift ResetTalents
    //     (d) Skill Upgrade System (AbilityView next-level scaling + persistence)
    //     (e) Environment & Terrain Editor Brushes + Presets + Binary v4 / JSON Roundtrip
    //     (f) Monster Pathfinding around Dynamic Structures & Cliffs + LOS Smoothing + DebugPaths
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(32, 32);
        // Test advanced terrain & environment editor brushes + presets + serialization
        ter.applyTerrainPreset(1);
        ter.applyHeightBrush(16.0f, 16.0f, 3.0f, 1.5f);
        ter.applySmoothBrush(16.0f, 16.0f, 3.0f, 0.5f);
        ter.applyFlattenBrush(10.0f, 10.0f, 3.0f, 0.0f, 1.0f);
        ter.applyNoiseBrush(22.0f, 22.0f, 3.0f, 0.4f, 42u);
        ter.autoSplatByHeightAndSlope();
        ter.applyEnvironmentPreset(2); // 冬泉雪夜
        auto binTer = ter.serializeBinary();
        TerrainMap terReload;
        WCE_EXPECT_TRUE(terReload.deserializeBinary(binTer));
        WCE_EXPECT_EQ(terReload.environment().previewWeather, uint8_t{2});
        WCE_EXPECT_NEAR(terReload.environment().previewTimeOfDay, 22.0f, 0.01f);
        TerrainMap terJson;
        WCE_EXPECT_TRUE(terJson.fromJson(ter.toJson()));
        WCE_EXPECT_NEAR(terJson.environment().sunColor.b, ter.environment().sunColor.b, 0.01f);

        // Flat arena with a wall of towers in the middle to verify dynamic-obstacle monster pathfinding!
        TerrainMap arena;
        arena.resize(32, 32);
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, arena, 2027));
        sim.startGame();

        EntityHandle hero = sim.spawnHeroClass(1, "rogue", 6.0f, 16.0f);
        auto v0 = sim.inspectUnit(hero);
        WCE_EXPECT_TRUE(v0.has_value());
        // (a) Full 5 Primary + 3 Combat Stats verified
        WCE_EXPECT_TRUE(v0->stamina >= 20.0f);
        WCE_EXPECT_TRUE(v0->strength >= 15.0f);
        WCE_EXPECT_TRUE(v0->agility >= 28.0f);
        WCE_EXPECT_TRUE(v0->intelligence >= 10.0f);
        WCE_EXPECT_TRUE(v0->spirit >= 12.0f);
        WCE_EXPECT_TRUE(v0->critChance > 0.05f);
        WCE_EXPECT_TRUE(v0->dodgeChance > 0.15f);
        WCE_EXPECT_TRUE(v0->armor > 5.0f);
        WCE_EXPECT_TRUE(v0->physicalReduction > 0.05f);

        // (b) 60-slot Default Backpack + Per-Level +60 Expansion + Sort
        WCE_EXPECT_EQ(v0->bagLevel, 1);
        WCE_EXPECT_EQ(v0->bagCapacity, 60);
        WCE_EXPECT_EQ(v0->inventory.size(), std::size_t{60});
        for (int k = 0; k < 15; ++k) {
            WCE_EXPECT_TRUE(sim.giveItem(hero, (k % 2 == 0) ? "item.base.sword_1h" : "item.base.shield_off"));
        }
        WCE_EXPECT_TRUE(sim.inspectUnit(hero)->bagUsed >= 15);
        sim.addGold(1, 2000);
        WCE_EXPECT_TRUE(sim.upgradeInventory(hero, true)); // Lv.2 -> 120 slots!
        WCE_EXPECT_EQ(sim.getInventoryBagLevel(hero), 2);
        WCE_EXPECT_EQ(sim.getInventoryCapacity(hero), 120);
        WCE_EXPECT_TRUE(sim.upgradeInventory(hero, true)); // Lv.3 -> 180 slots!
        WCE_EXPECT_EQ(sim.getInventoryCapacity(hero), 180);
        WCE_EXPECT_TRUE(sim.sortInventory(hero));

        // (c) Talent Tree Tier-3 learning (10 in-tree points, WoW 5-per-tier rule) + Zero-Drift ResetTalents
        sim.addHeroExp(hero, 6000); // Level 12 grants enough talent points for a 7-tier tree
        float hpPreTal = sim.inspectUnit(hero)->maxHp;
        float dodgePreTal = sim.inspectUnit(hero)->dodgeChance;
        const int32_t ptsBeforeTalLearn = sim.inspectUnit(hero)->talentPoints;
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.vitality"));
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.vitality"));
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.vitality"));
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.fortitude_improved_shield_wall"));
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.fortitude_improved_shield_wall"));
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.fortitude_improved_shield_wall"));
        // 6 branch points in 坚韧 -> Tier 2 unlocks
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.iron_wall"));
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.iron_wall"));
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.unyielding_spirit"));
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.unyielding_spirit")); // 10 points -> Tier 3 unlocks
        WCE_EXPECT_TRUE(sim.learnTalent(hero, "talent.base.immortal_bastion"));
        auto vTal = sim.inspectUnit(hero);
        WCE_EXPECT_TRUE(vTal->maxHp > hpPreTal + 180.0f);
        WCE_EXPECT_TRUE(vTal->armor > 0.0f);
        WCE_EXPECT_TRUE(sim.resetTalents(hero));
        auto vPostReset = sim.inspectUnit(hero);
        WCE_EXPECT_EQ(vPostReset->talentPoints, ptsBeforeTalLearn);
        WCE_EXPECT_EQ(sim.getTalentRank(hero, "talent.base.vitality"), 0);
        WCE_EXPECT_NEAR(vPostReset->dodgeChance, dodgePreTal, 1e-4f);

        // (d) Skill Upgrade System + Save/Load Persistence
        auto abPre = sim.inspectUnit(hero)->abilities[0];
        WCE_EXPECT_TRUE(abPre.canUpgrade);
        WCE_EXPECT_TRUE(sim.upgradeAbility(hero, abPre.abilityId));
        auto abPost = sim.inspectUnit(hero)->abilities[0];
        WCE_EXPECT_EQ(abPost.level, abPre.level + 1);
        std::string saveJson = sim.saveRpgStateJson(1);
        WCE_EXPECT_TRUE(sim.loadRpgStateJson(saveJson, 1));
        EntityHandle reloadedHero = kInvalidEntity;
        for (EntityHandle h : sim.allAliveUnits()) {
            if (auto iv = sim.inspectUnit(h); iv && iv->isHero && iv->owner == 1) { reloadedHero = h; break; }
        }
        WCE_EXPECT_TRUE(reloadedHero.valid());
        WCE_EXPECT_EQ(sim.getInventoryCapacity(reloadedHero), 180);
        WCE_EXPECT_EQ(sim.inspectUnit(reloadedHero)->abilities[0].level, abPost.level);

        // Campaign item handoff: hero-only carry must NOT import items, while item-only carry
        // restores the saved loadout onto a freshly picked hero.
        WCE_EXPECT_TRUE(sim.loadRpgStateJson(saveJson, 1, nullptr, false));
        EntityHandle gearlessHero = kInvalidEntity;
        for (EntityHandle h : sim.allAliveUnits()) {
            if (auto iv = sim.inspectUnit(h); iv && iv->isHero && iv->owner == 1) { gearlessHero = h; break; }
        }
        WCE_EXPECT_TRUE(gearlessHero.valid());
        WCE_EXPECT_EQ(sim.getInventoryCapacity(gearlessHero), 60);
        WCE_EXPECT_TRUE(sim.loadCarriedItemsJson(saveJson, gearlessHero));
        WCE_EXPECT_EQ(sim.getInventoryCapacity(gearlessHero), 180);
        WCE_EXPECT_TRUE(sim.inspectUnit(gearlessHero)->bagUsed >= 15);

        // (f) Monster Pathfinding around Dynamic Tower Wall + DebugPathSnapshot
        for (int ty = 12; ty <= 20; ++ty) {
            sim.createUnit(1, "unit.base.tower", 16.0f, static_cast<float>(ty));
        }
        EntityHandle mob = sim.createUnit(2, "unit.base.melee", 22.0f, 16.0f);
        WCE_EXPECT_TRUE(sim.stepTick()); // Rebuilds dynamic obstacle grid
        auto path = sim.findUnitPath({22.0f, 16.0f}, {10.0f, 16.0f}, true);
        WCE_EXPECT_TRUE(path.size() >= 2); // Must detour around the tower wall at x=16!
        bool detoured = false;
        for (const auto& wp : path) {
            if (wp.y < 12.0f || wp.y > 20.0f) { detoured = true; break; }
        }
        WCE_EXPECT_TRUE(detoured);
        sim.orderAttackMoveTo(mob, 10.0f, 16.0f);
        WCE_EXPECT_TRUE(sim.stepTick());
        auto snapNow = sim.buildSnapshotNow();
        WCE_EXPECT_TRUE(!snapNow.debugPaths.empty());
    }

    // 18. P1 Regression: Attack Windup / Corpses / Item Stacking / Quest Tracking+RewardExp /
    //     Non-Aura Passives / FlowField Cache
    {
        // 18a. Attack windup: damage lands at the damage point (attack_point 0.25s = 8 ticks), not on tick 1
        WCE_EXPECT_TRUE(demo.objectDb.createDerived("unit.test.windup_dummy", "unit.base.tower") != nullptr);
        WCE_EXPECT_TRUE(demo.objectDb.setField("unit.test.windup_dummy", "dodge_chance", 0.0));
        WCE_EXPECT_TRUE(demo.objectDb.setField("unit.test.windup_dummy", "attack_damage", 0.0));
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(16, 16);
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 26));
        EntityHandle atk = sim.createUnit(1, "unit.base.tower", 6.0f, 6.0f);   // stationary ranged attacker
        EntityHandle tgt = sim.createUnit(2, "unit.test.windup_dummy", 10.0f, 6.0f); // stationary, no dodge
        (void)atk;
        float hp0 = sim.getUnitHP(tgt);
        WCE_EXPECT_TRUE(sim.stepTick());
        WCE_EXPECT_NEAR(sim.getUnitHP(tgt), hp0, 1e-3f); // still winding up, no projectile yet
        for (int t = 0; t < 30; ++t) WCE_EXPECT_TRUE(sim.stepTick());
        WCE_EXPECT_TRUE(sim.getUnitHP(tgt) < hp0);

        // 18b. Corpse lingers after death instead of vanishing on the same tick
        EntityHandle victim = sim.createUnit(2, "unit.base.melee", 12.0f, 12.0f);
        std::size_t aliveBeforeKill = sim.aliveUnitCount();
        sim.killUnit(victim);
        WCE_EXPECT_TRUE(sim.stepTick());
        WCE_EXPECT_EQ(sim.aliveUnitCount(), aliveBeforeKill - 1);
        WCE_EXPECT_EQ(sim.corpses().size(), std::size_t{1});
        WCE_EXPECT_TRUE(sim.corpses()[0].decayTicks > 0);
        WCE_EXPECT_TRUE(sim.corpses()[0].protoId == ProtoId("unit.base.melee"));

        // 18c. Quest auto-tracking + rewardExp paid to the owner-1 hero
        QuestDef side;
        side.id = "quest.test.side";
        side.title = "支线";
        side.primary = false;
        side.rewardGold = 10;
        side.rewardExp = 20;
        side.objectives.push_back({"目标", 0, 1, false});
        QuestDef mainQ;
        mainQ.id = "quest.test.main";
        mainQ.title = "主线";
        mainQ.primary = true;
        mainQ.rewardGold = 30;
        mainQ.rewardExp = 40;
        mainQ.objectives.push_back({"目标", 0, 1, false});
        EntityHandle hero = sim.createUnit(1, "unit.base.hero", 4.0f, 4.0f);
        sim.setInitialQuestsAndUi({side, mainQ}, {}, {});
        WCE_EXPECT_EQ(sim.trackedQuestId(), std::string("quest.test.main"));
        // Manual quest tracking switch (used by WowQuestLog)
        WCE_EXPECT_TRUE(sim.setTrackedQuest("quest.test.side"));
        WCE_EXPECT_EQ(sim.trackedQuestId(), std::string("quest.test.side"));
        WCE_EXPECT_TRUE(sim.setTrackedQuest("quest.test.main"));
        WCE_EXPECT_EQ(sim.trackedQuestId(), std::string("quest.test.main"));
        int32_t goldBefore = sim.getGold(1);
        auto hvBefore = sim.inspectUnit(hero);
        WCE_EXPECT_TRUE(hvBefore.has_value());
        sim.completeQuest("quest.test.main");
        WCE_EXPECT_EQ(sim.getGold(1), goldBefore + 30);
        auto hvAfter = sim.inspectUnit(hero);
        WCE_EXPECT_TRUE(hvAfter.has_value());
        WCE_EXPECT_EQ(hvAfter->heroExp, hvBefore->heroExp + 40);
        WCE_EXPECT_EQ(hvAfter->heroLevel, hvBefore->heroLevel);
        WCE_EXPECT_EQ(sim.trackedQuestId(), std::string("quest.test.side")); // auto-advances to next active quest
        WCE_EXPECT_TRUE(!sim.setTrackedQuest("quest.test.main")); // completed quest cannot be re-tracked

        // 18d. Flow field cache usable for shared-goal group steering
        const FlowField& ff = sim.cachedFlowField({12.0f, 12.0f});
        WCE_EXPECT_EQ(ff.width, sim.terrain().width());
        Vec2 ffDir = ff.sample(2.0f, 2.0f);
        WCE_EXPECT_TRUE(ffDir.lengthSq() > 1e-6f);
    }
    {
        // 18e. Item stacking via max_stack + non-aura passive buff applied automatically
        ObjectDatabase& odb = demo.objectDb;
        WCE_EXPECT_TRUE(odb.createDerived("item.test.stack_potion", "item.base.potion_hp") != nullptr);
        WCE_EXPECT_TRUE(odb.setField("item.test.stack_potion", "max_stack", static_cast<int64_t>(5)));
        WCE_EXPECT_TRUE(odb.createDerived("ability.test.passive_armor", "ability.base.frost_nova") != nullptr);
        WCE_EXPECT_TRUE(odb.setField("ability.test.passive_armor", "is_passive", true));
        WCE_EXPECT_TRUE(odb.setField("ability.test.passive_armor", "is_aura", false));
        WCE_EXPECT_TRUE(odb.setField("ability.test.passive_armor", "apply_buff",
                                     std::string("buff.base.devotion_aura")));

        BakedObjectDB baked = odb.bake();
        TerrainMap ter;
        ter.resize(24, 24);
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 27));
        EntityHandle hero = sim.createUnit(1, "unit.base.hero", 8.0f, 8.0f);
        WCE_EXPECT_TRUE(sim.giveItem(hero, "item.test.stack_potion"));
        WCE_EXPECT_TRUE(sim.giveItem(hero, "item.test.stack_potion"));
        auto hv = sim.inspectUnit(hero);
        WCE_EXPECT_TRUE(hv.has_value());
        int32_t stackSlots = 0;
        int32_t stackTotal = 0;
        for (const auto& sl : hv->inventory) {
            if (sl.occupied && sl.itemId == "item.test.stack_potion") {
                ++stackSlots;
                stackTotal += sl.stackCount;
            }
        }
        WCE_EXPECT_EQ(stackSlots, 1);
        WCE_EXPECT_EQ(stackTotal, 2);

        WCE_EXPECT_TRUE(sim.learnAdditionalAbility(hero, "ability.test.passive_armor"));
        float armorBefore = sim.inspectUnit(hero)->armor;
        for (int t = 0; t < 20; ++t) WCE_EXPECT_TRUE(sim.stepTick());
        auto hv2 = sim.inspectUnit(hero);
        WCE_EXPECT_TRUE(hv2.has_value());
        WCE_EXPECT_TRUE(!hv2->activeBuffs.empty()); // non-aura passive maintained its buff
        WCE_EXPECT_TRUE(hv2->armor > armorBefore);
    }

    // 19. 570-Talent WoW-Style Talent Forest (9 Classes x 3 Specs x 7 Tiers x 3 Cols = 19 Nodes/Tree + 3 Universal Trees):
    //     Strictly Single-Stat Attribute Nodes, Zero Duplicate Stats in T1+T2, 5-points-per-tier Gating & Zero-Drift ResetTalents
    {
        BakedObjectDB baked = demo.objectDb.bake();
        int classTalentTotal = 0;
        int universalTalentTotal = 0;
        auto activeStatIndex = [](const BakedTalentProto& tp, int& countOut) -> int {
            const float vals[26] = {
                tp.strPerRank, tp.agiPerRank, tp.intPerRank, tp.staPerRank, tp.spiPerRank,
                tp.hpPerRank, tp.armorPerRank, tp.dmgPctPerRank, tp.critPerRank, tp.dodgePerRank,
                tp.spellPwrPerRank, tp.attackPowerPerRank, tp.spellDamagePerRank, tp.hitPerRank, tp.spellHitPerRank,
                tp.spellHastePerRank, tp.meleeHastePerRank, tp.rangedHastePerRank, tp.hastePerRank,
                static_cast<float>(tp.weaponSkillPerRank), tp.parryPerRank, tp.blockChancePerRank,
                tp.blockValuePerRank, tp.healPctPerRank, tp.spellDurationPctPerRank, tp.mp5PerRank
            };
            countOut = 0;
            int idx = -1;
            for (int k = 0; k < 26; ++k) {
                if (vals[k] > 1e-6f) {
                    ++countOut;
                    idx = k;
                }
            }
            return idx;
        };
        std::unordered_map<std::string, std::vector<int>> t12StatsByTree;
        for (const auto& tp : baked.talents()) {
            if (tp.classRestriction.empty()) ++universalTalentTotal;
            else ++classTalentTotal;
            int statCnt = 0;
            int statIdx = activeStatIndex(tp, statCnt);
            // Every talent enhances at most ONE stat; pure skill-enhance / capstone nodes carry 0 stat bonuses
            WCE_EXPECT_TRUE(statCnt <= 1);
            if (!tp.enhanceAbilityStr.empty() || !tp.unlockAbilityStr.empty()) {
                WCE_EXPECT_EQ(statCnt, 0);
            } else {
                WCE_EXPECT_EQ(statCnt, 1);
            }
            if ((tp.tier == 1 || tp.tier == 2) && statIdx >= 0) {
                t12StatsByTree[tp.classRestriction + ":" + tp.branch].push_back(statIdx);
            }
        }
        WCE_EXPECT_EQ(classTalentTotal, 513);
        WCE_EXPECT_EQ(universalTalentTotal, 57);
        WCE_EXPECT_EQ(t12StatsByTree.size(), std::size_t{30});
        for (const auto& [treeKey, svec] : t12StatsByTree) {
            (void)treeKey;
            WCE_EXPECT_EQ(svec.size(), std::size_t{5}); // 2 stat nodes in T1 + 3 stat nodes in T2
            std::set<int> uniq(svec.begin(), svec.end());
            WCE_EXPECT_EQ(uniq.size(), std::size_t{5}); // Zero duplicate stats across T1+T2!
        }

        TerrainMap ter;
        ter.resize(32, 32);
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 28));

        static constexpr const char* kAllClasses[9] = {
            "mage", "priest", "warrior", "rogue", "warlock", "paladin", "druid", "shaman", "hunter"
        };
        static constexpr const char* kOtherRoot[9] = {
            "talent.warrior.arms", "talent.mage.frost", "talent.priest.holy",
            "talent.paladin.ret", "talent.rogue.poison", "talent.warlock.affl",
            "talent.shaman.elem", "talent.druid.bal", "talent.mage.fire"
        };

        for (int ci = 0; ci < 9; ++ci) {
            EntityHandle h = sim.spawnHeroClass(1, kAllClasses[ci], 6.0f + ci * 2.0f, 10.0f);
            WCE_EXPECT_TRUE(h.valid());
            auto v0 = sim.inspectUnit(h);
            WCE_EXPECT_TRUE(v0.has_value());
            WCE_EXPECT_TRUE(!v0->modelKind.empty());
            WCE_EXPECT_TRUE(v0->averageItemLevel > 0.0f);

            // Group this class's talents by spec branch
            std::vector<std::string> branches;
            std::unordered_map<std::string, std::vector<TalentNodeView>> byBranch;
            int clsCount = 0;
            int uniCount = 0;
            for (const auto& tn : v0->talents) {
                if (tn.isClassTalent) {
                    ++clsCount;
                    WCE_EXPECT_EQ(tn.classRestriction, std::string(kAllClasses[ci]));
                    if (!byBranch.contains(tn.branch)) branches.push_back(tn.branch);
                    byBranch[tn.branch].push_back(tn);
                } else {
                    ++uniCount;
                }
            }
            WCE_EXPECT_EQ(clsCount, 57);   // 3 spec trees x 19 nodes (7 tiers x 3 cols)
            WCE_EXPECT_EQ(uniCount, 57);   // 3 universal branches x 19 nodes
            WCE_EXPECT_EQ(branches.size(), std::size_t{3});

            // Cross-class rejection even before leveling
            WCE_EXPECT_TRUE(!sim.learnTalent(h, kOtherRoot[ci]));

            // Level 30 grants 31 talent points: exactly enough to walk one tree to its T7 keystone
            sim.addHeroExp(h, 34000);
            auto vBase = sim.inspectUnit(h);
            WCE_EXPECT_TRUE(vBase.has_value());
            WCE_EXPECT_TRUE(vBase->heroLevel >= 29);
            WCE_EXPECT_TRUE(vBase->talentPoints >= 31);

            // Cross-class rejection still holds at high level
            WCE_EXPECT_TRUE(!sim.learnTalent(h, kOtherRoot[ci]));

            const int32_t pts0 = vBase->talentPoints;
            const float hp0 = vBase->maxHp;
            const float sta0 = vBase->stamina;
            const float sp0 = vBase->spellPower;
            const float dps0 = vBase->expectedDps;

            for (const auto& br : branches) {
                const auto& nodes = byBranch[br];
                WCE_EXPECT_EQ(nodes.size(), std::size_t{19});
                std::unordered_map<int, std::vector<const TalentNodeView*>> byTier;
                for (const auto& n : nodes) byTier[n.tier].push_back(&n);
                for (int t = 1; t <= 6; ++t) WCE_EXPECT_EQ(byTier[t].size(), std::size_t{3});
                WCE_EXPECT_EQ(byTier[7].size(), std::size_t{1});
                const std::string keystoneId = byTier[7][0]->talentId;
                const std::string keystoneAbility = byTier[7][0]->unlockAbilityId;
                WCE_EXPECT_TRUE(!keystoneAbility.empty());

                // WoW tier gating: T2 needs 5 in-tree points, T7 needs 30 -> both locked at 0 points
                WCE_EXPECT_TRUE(!sim.learnTalent(h, byTier[2][0]->talentId));
                WCE_EXPECT_TRUE(!sim.learnTalent(h, byTier[2][2]->talentId));
                WCE_EXPECT_TRUE(!sim.learnTalent(h, keystoneId));

                // Invest 5 points per tier across all 3 columns -> 30 in-tree points unlock the T7 keystone
                int32_t spent = 0;
                for (int tier = 1; tier <= 6; ++tier) {
                    // Put at least 1 point in Col0, Col1, Col2 so vertical prereqs stay open across all 3 columns
                    for (const auto* n : byTier[tier]) {
                        if (spent < tier * 5 && sim.getTalentRank(h, n->talentId) < n->maxRank) {
                            WCE_EXPECT_TRUE(sim.learnTalent(h, n->talentId));
                            ++spent;
                        }
                    }
                    for (const auto* n : byTier[tier]) {
                        while (spent < tier * 5 && sim.getTalentRank(h, n->talentId) < n->maxRank) {
                            WCE_EXPECT_TRUE(sim.learnTalent(h, n->talentId));
                            ++spent;
                        }
                    }
                    if (tier < 6) WCE_EXPECT_TRUE(!sim.learnTalent(h, keystoneId)); // still gated
                }
                WCE_EXPECT_EQ(spent, 30);

                // 31st point unlocks the T7 keystone talent and its brand-new ability
                WCE_EXPECT_TRUE(sim.learnTalent(h, keystoneId));
                WCE_EXPECT_EQ(sim.getTalentRank(h, keystoneId), 1);
                auto vMax = sim.inspectUnit(h);
                WCE_EXPECT_TRUE(vMax.has_value());
                bool hasKeystoneAbility = false;
                for (const auto& ab : vMax->abilities) {
                    if (ab.abilityId == keystoneAbility) hasKeystoneAbility = true;
                }
                WCE_EXPECT_TRUE(hasKeystoneAbility);
                WCE_EXPECT_TRUE((vMax->maxHp > hp0) || (vMax->stamina > sta0) ||
                                (vMax->spellPower > sp0) || (vMax->expectedDps > dps0));

                // Zero-drift ResetTalents refunds all 31 points and revokes the keystone ability
                WCE_EXPECT_TRUE(sim.resetTalents(h));
                auto vReset = sim.inspectUnit(h);
                WCE_EXPECT_TRUE(vReset.has_value());
                WCE_EXPECT_EQ(vReset->talentPoints, pts0);
                WCE_EXPECT_EQ(sim.getTalentRank(h, keystoneId), 0);
                bool revoked = true;
                for (const auto& ab : vReset->abilities) {
                    if (ab.abilityId == keystoneAbility) revoked = false;
                }
                WCE_EXPECT_TRUE(revoked);
                WCE_EXPECT_NEAR(vReset->maxHp, hp0, 1e-3f);
                WCE_EXPECT_NEAR(vReset->stamina, sta0, 1e-4f);
                WCE_EXPECT_NEAR(vReset->spellPower, sp0, 1e-4f);
                WCE_EXPECT_NEAR(vReset->expectedDps, dps0, 1e-3f);
            }
        }

        // 19b. v42 talent stats: 招架/格挡/五秒回蓝 通过 learnTalent 真正作用到 StatsComp，重置后零漂移
        {
            auto walkTree = [&](EntityHandle hero, const std::string& cls, const std::string& branch) {
                auto v0 = sim.inspectUnit(hero);
                WCE_EXPECT_TRUE(v0.has_value());
                std::vector<TalentNodeView> nodes;
                for (const auto& tn : v0->talents) {
                    if (tn.classRestriction == cls && tn.branch == branch) nodes.push_back(tn);
                }
                WCE_EXPECT_EQ(nodes.size(), std::size_t{19});
                int32_t spent = 0;
                for (int tier = 1; tier <= 6; ++tier) {
                    for (const auto& n : nodes) {
                        if (n.tier == tier && spent < tier * 5 && sim.getTalentRank(hero, n.talentId) < n.maxRank) {
                            WCE_EXPECT_TRUE(sim.learnTalent(hero, n.talentId));
                            ++spent;
                        }
                    }
                    for (const auto& n : nodes) {
                        while (n.tier == tier && spent < tier * 5 && sim.getTalentRank(hero, n.talentId) < n.maxRank) {
                            WCE_EXPECT_TRUE(sim.learnTalent(hero, n.talentId));
                            ++spent;
                        }
                    }
                }
                WCE_EXPECT_EQ(spent, 30);
            };

            // 防护战士：格挡值 / 格挡率 / 招架率
            EntityHandle tk = sim.spawnHeroClass(1, "warrior", 40.0f, 16.0f);
            WCE_EXPECT_TRUE(tk.valid());
            sim.addHeroExp(tk, 34000);
            auto tBefore = sim.inspectUnit(tk);
            WCE_EXPECT_TRUE(tBefore.has_value());
            walkTree(tk, "warrior", "防护");
            auto tAfter = sim.inspectUnit(tk);
            WCE_EXPECT_TRUE(tAfter.has_value());
            WCE_EXPECT_TRUE(tAfter->blockChance > tBefore->blockChance);
            WCE_EXPECT_TRUE(tAfter->blockValue > tBefore->blockValue);
            WCE_EXPECT_TRUE(tAfter->parryChance > tBefore->parryChance);
            WCE_EXPECT_TRUE(sim.resetTalents(tk));
            auto tReset = sim.inspectUnit(tk);
            WCE_EXPECT_TRUE(tReset.has_value());
            WCE_EXPECT_NEAR(tReset->blockChance, tBefore->blockChance, 1e-5f);
            WCE_EXPECT_NEAR(tReset->blockValue, tBefore->blockValue, 1e-3f);
            WCE_EXPECT_NEAR(tReset->parryChance, tBefore->parryChance, 1e-5f);

            // 神圣牧师：五秒回蓝
            EntityHandle hp = sim.spawnHeroClass(1, "priest", 46.0f, 16.0f);
            WCE_EXPECT_TRUE(hp.valid());
            sim.addHeroExp(hp, 34000);
            auto hBefore = sim.inspectUnit(hp);
            WCE_EXPECT_TRUE(hBefore.has_value());
            walkTree(hp, "priest", "神圣");
            auto hAfter = sim.inspectUnit(hp);
            WCE_EXPECT_TRUE(hAfter.has_value());
            WCE_EXPECT_TRUE(hAfter->manaRegen > hBefore->manaRegen);
            WCE_EXPECT_TRUE(sim.resetTalents(hp));
            auto hReset = sim.inspectUnit(hp);
            WCE_EXPECT_TRUE(hReset.has_value());
            WCE_EXPECT_NEAR(hReset->manaRegen, hBefore->manaRegen, 1e-3f);
        }

        // 20. Collector Bag One-Click SellJunk Verification:
        //     Protects consumables & wearable upgrades, sells low-rarity downgrades & incompatible armor, credits 50% gold
        {
            EntityHandle mage = sim.spawnHeroClass(1, "mage", 16.0f, 16.0f);
            WCE_EXPECT_TRUE(mage.valid());
            // Mage starts with Head/Chest/MainHand equipped (T0 ilvl 12; Feet slot is EMPTY).
            // Give: (1) HP potion (Common consumable -> MUST KEEP),
            //       (2) item.nonset.sword1_t1 (Uncommon iLvl12 MainHand -> <= Mage's ilvl 12 staff -> MUST SELL),
            //       (3) item.base.boots_speed (Uncommon iLvl22 Feet -> fills empty Feet slot -> PROTECTED when skipUpgrades=true),
            //       (4) item.base.shield_off (Rare iLvl40 OffHand -> Rare > Uncommon -> MUST KEEP)
            WCE_EXPECT_TRUE(sim.giveItem(mage, "item.base.potion_hp"));
            WCE_EXPECT_TRUE(sim.giveItem(mage, "item.nonset.sword1_t1"));
            WCE_EXPECT_TRUE(sim.giveItem(mage, "item.base.boots_speed"));
            WCE_EXPECT_TRUE(sim.giveItem(mage, "item.base.shield_off"));

            int32_t goldPre = sim.getGold(1);
            int32_t gained = sim.sellJunkItems(mage, static_cast<int32_t>(ItemRarity::Uncommon), true);
            WCE_EXPECT_TRUE(gained > 0);
            WCE_EXPECT_EQ(sim.getGold(1), goldPre + gained);

            auto mv = sim.inspectUnit(mage);
            WCE_EXPECT_TRUE(mv.has_value());
            bool hasPotion = false, hasSword1h = false, hasBoots = false, hasShield = false;
            for (const auto& sl : mv->inventory) {
                if (!sl.occupied) continue;
                if (sl.itemId == "item.base.potion_hp") hasPotion = true;
                if (sl.itemId == "item.nonset.sword1_t1") hasSword1h = true;
                if (sl.itemId == "item.base.boots_speed") hasBoots = true;
                if (sl.itemId == "item.base.shield_off") hasShield = true;
            }
            WCE_EXPECT_TRUE(hasPotion);   // Consumables protected
            WCE_EXPECT_TRUE(!hasSword1h); // Uncommon MainHand downgrade sold
            WCE_EXPECT_TRUE(hasBoots);    // Uncommon Feet fills empty slot -> protected by skipUpgrades=true
            WCE_EXPECT_TRUE(hasShield);   // Rare item kept above Uncommon threshold

            // Also test via SimCommandKind::SellJunk with Rare threshold + skipUpgrades=false
            int32_t goldPre2 = sim.getGold(1);
            SimCommand sellCmd;
            sellCmd.tick = sim.currentTick();
            sellCmd.kind = SimCommandKind::SellJunk;
            sellCmd.units = {mage};
            sellCmd.slotIndex = static_cast<int32_t>(ItemRarity::Rare);
            sellCmd.level = 0; // do not skip upgrades
            sim.enqueueCommand(std::move(sellCmd));
            WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_TRUE(sim.getGold(1) > goldPre2);
            auto mv2 = sim.inspectUnit(mage);
            bool hasBoots2 = false, hasShield2 = false, hasPotion2 = false;
            for (const auto& sl : mv2->inventory) {
                if (!sl.occupied) continue;
                if (sl.itemId == "item.base.boots_speed") hasBoots2 = true;
                if (sl.itemId == "item.base.shield_off") hasShield2 = true;
                if (sl.itemId == "item.base.potion_hp") hasPotion2 = true;
            }
            WCE_EXPECT_TRUE(!hasBoots2);  // Uncommon sold once skipUpgrades=false
            WCE_EXPECT_TRUE(!hasShield2); // Rare sold when threshold=Rare and skipUpgrades=false
            WCE_EXPECT_TRUE(hasPotion2);  // Consumable still protected!
        }

        // 21. Attack Power (AP) & Spell Damage (SP) Derived Stats, Item/Enchant Zero-Drift & Spell Scaling
        {
            ObjectDatabase apDb = demo.objectDb;
            WCE_EXPECT_TRUE(apDb.createDerived("item.test.ap_trinket", "item.base.sword_1h") != nullptr);
            WCE_EXPECT_TRUE(apDb.setField("item.test.ap_trinket", "equip_slot", std::string("accessory")));
            WCE_EXPECT_TRUE(apDb.setField("item.test.ap_trinket", "weapon_handedness", std::string("none")));
            WCE_EXPECT_TRUE(apDb.setField("item.test.ap_trinket", "weapon_min_dmg", 0.0));
            WCE_EXPECT_TRUE(apDb.setField("item.test.ap_trinket", "weapon_max_dmg", 0.0));
            WCE_EXPECT_TRUE(apDb.setField("item.test.ap_trinket", "weapon_attack_speed", 0.0));
            WCE_EXPECT_TRUE(apDb.setField("item.test.ap_trinket", "bonus_damage", 0.0));
            WCE_EXPECT_TRUE(apDb.setField("item.test.ap_trinket", "bonus_str", 0.0));
            WCE_EXPECT_TRUE(apDb.setField("item.test.ap_trinket", "bonus_attack_power", 70.0));
            WCE_EXPECT_TRUE(apDb.setField("item.test.ap_trinket", "bonus_spell_damage", 80.0));
            WCE_EXPECT_TRUE(apDb.createDerived("enchant.test.sp_en", "enchant.base.fiery") != nullptr);
            WCE_EXPECT_TRUE(apDb.setField("enchant.test.sp_en", "bonus_damage", 0.0));
            WCE_EXPECT_TRUE(apDb.setField("enchant.test.sp_en", "bonus_attack_power", 28.0));
            WCE_EXPECT_TRUE(apDb.setField("enchant.test.sp_en", "bonus_spell_damage", 40.0));
            WCE_EXPECT_TRUE(apDb.createDerived("unit.test.sp_dummy", "unit.base.melee") != nullptr);
            WCE_EXPECT_TRUE(apDb.setField("unit.test.sp_dummy", "max_hp", 5000.0));
            WCE_EXPECT_TRUE(apDb.setField("unit.test.sp_dummy", "magic_resist", 0.0));
            WCE_EXPECT_TRUE(apDb.createDerived("unit.test.sp_caster", "unit.base.hero") != nullptr);
            WCE_EXPECT_TRUE(apDb.setField("unit.test.sp_caster", "crit_chance", 0.0));
            WCE_EXPECT_TRUE(apDb.setField("unit.test.sp_caster", "base_agi", 0.0));
            WCE_EXPECT_TRUE(apDb.setField("unit.test.sp_caster", "base_int", 0.0));

            SimWorld apSim;
            TerrainMap apTer;
            apTer.resize(24, 24);
            WCE_EXPECT_TRUE(apSim.initialize(apDb.bake(), apTer, 2029));
            apSim.startGame();

            EntityHandle war = apSim.spawnHeroClass(1, "warrior", 8.0f, 8.0f);
            EntityHandle mage2 = apSim.spawnHeroClass(1, "mage", 10.0f, 8.0f);
            auto wv0 = apSim.inspectUnit(war);
            auto mv0 = apSim.inspectUnit(mage2);
            WCE_EXPECT_TRUE(wv0.has_value() && mv0.has_value());
            // Warrior derives higher AP from STR + Gorehowl + Fiery; Mage derives higher Spell Damage from INT + Atiesh + Frostbrand
            WCE_EXPECT_TRUE(wv0->attackPower > mv0->attackPower);
            WCE_EXPECT_TRUE(mv0->spellDamage > wv0->spellDamage);
            WCE_EXPECT_TRUE(wv0->attackPower >= 50.0f);
            WCE_EXPECT_TRUE(mv0->spellDamage >= 40.0f);

            // Equipping AP+SP trinket raises attackPower (+70), spellDamage (+80), and weapon DPS (+5 base DPS)
            const float ap0 = wv0->attackPower;
            const float sd0 = wv0->spellDamage;
            const float dps0 = wv0->expectedDps;
            WCE_EXPECT_TRUE(apSim.equipItemDirect(war, "item.test.ap_trinket"));
            auto wv1 = apSim.inspectUnit(war);
            WCE_EXPECT_NEAR(wv1->attackPower, ap0 + 70.0f, 1e-3f);
            WCE_EXPECT_NEAR(wv1->spellDamage, sd0 + 80.0f, 1e-3f);
            WCE_EXPECT_TRUE(wv1->expectedDps > dps0 + 4.0f);
            // Unequipping restores exact AP/SP/DPS with zero drift
            WCE_EXPECT_TRUE(apSim.unequipSlot(war, static_cast<int32_t>(EquipSlot::Accessory)));
            auto wv2 = apSim.inspectUnit(war);
            WCE_EXPECT_NEAR(wv2->attackPower, ap0, 1e-4f);
            WCE_EXPECT_NEAR(wv2->spellDamage, sd0, 1e-4f);
            WCE_EXPECT_NEAR(wv2->expectedDps, dps0, 1e-3f);

            // Replacing starter Fiery (+32 AP) with custom enchant (+28 AP, +40 SP) yields exact net delta (-4 AP, +40 SP)
            WCE_EXPECT_TRUE(apSim.enchantEquipSlot(war, static_cast<int32_t>(EquipSlot::MainHand), "enchant.test.sp_en"));
            auto wv3 = apSim.inspectUnit(war);
            WCE_EXPECT_NEAR(wv3->attackPower, ap0 - 32.0f + 28.0f, 1e-3f);
            WCE_EXPECT_NEAR(wv3->spellDamage, sd0 + 40.0f, 1e-3f);

            // Replacing Mage's Frostbrand (+36 SP) with new Arcane Spellpower enchant (+55 SP) yields exact net +19 SP
            const float mageSd0 = mv0->spellDamage;
            WCE_EXPECT_TRUE(apSim.enchantEquipSlot(mage2, static_cast<int32_t>(EquipSlot::MainHand), "enchant.base.spellpower"));
            auto mv1 = apSim.inspectUnit(mage2);
            WCE_EXPECT_NEAR(mv1->spellDamage, mageSd0 - 36.0f + 55.0f, 1e-3f);

            // Spell Damage scales magical ability damage (Frost Nova) deterministically on 5000-HP dummy
            EntityHandle caster = apSim.createUnit(1, "unit.test.sp_caster", 14.0f, 14.0f);
            EntityHandle dummyA = apSim.createUnit(2, "unit.test.sp_dummy", 14.0f, 15.0f);
            float hpBeforeA = apSim.getUnitHP(dummyA);
            apSim.castAbilityAtPoint(caster, "ability.base.frost_nova", 14.0f, 15.0f, 1);
            float dealtBase = hpBeforeA - apSim.getUnitHP(dummyA);

            // WoW AoE rule: Frost Nova is an area ability, so it gets 1/3 of the SP coefficient
            // (+80 spellDamage -> +80 * 0.85 / 3 = +22.7 raw frost dmg instead of +68).
            WCE_EXPECT_TRUE(apSim.equipItemDirect(caster, "item.test.ap_trinket"));
            EntityHandle dummyB = apSim.createUnit(2, "unit.test.sp_dummy", 18.0f, 15.0f);
            float hpBeforeB = apSim.getUnitHP(dummyB);
            apSim.castAbilityAtPoint(caster, "ability.base.frost_nova", 18.0f, 15.0f, 1);
            float dealtBoosted = hpBeforeB - apSim.getUnitHP(dummyB);
            WCE_EXPECT_TRUE(dealtBoosted > dealtBase + 12.0f);
            WCE_EXPECT_TRUE(dealtBoosted < dealtBase + 35.0f);
        }

        // 22. T1-T5 Three-Stage Talents (Stats -> Skill Enhance -> Keystone Unlock), Set AP/SP & Crit Balance Cap
        {
            SimWorld tSim;
            TerrainMap tTer;
            tTer.resize(28, 28);
            WCE_EXPECT_TRUE(tSim.initialize(demo.objectDb.bake(), tTer, 2030));
            tSim.startGame();

            EntityHandle mage = tSim.spawnHeroClass(1, "mage", 10.0f, 10.0f);
            auto mvStart = tSim.inspectUnit(mage);
            WCE_EXPECT_TRUE(mvStart.has_value());
            // Balanced starting crit & T0 starter stats (6 core skills, no starter legendary weapon skill)
            WCE_EXPECT_TRUE(mvStart->critChance >= 0.04f && mvStart->critChance <= 0.30f);
            WCE_EXPECT_TRUE(mvStart->spellDamage >= 40.0f);
            WCE_EXPECT_EQ(mvStart->abilities.size(), std::size_t{12});

            // Cannot jump straight to the T7 Frozen Orb keystone before leveling & spending branch points
            WCE_EXPECT_TRUE(!tSim.learnTalent(mage, "talent.mage.frozen_orb_key"));

            // Level 30 grants 31 talent points: exactly enough to walk a tree to its T7 keystone
            tSim.addHeroExp(mage, 34000);
            auto mvLv = tSim.inspectUnit(mage);
            WCE_EXPECT_TRUE(mvLv.has_value() && mvLv->heroLevel >= 29 && mvLv->talentPoints >= 31);

            // Baseline Blizzard stats before T3/T4 skill enhancement
            float baseBlizDmg = 0.0f, baseBlizMana = 0.0f, baseBlizCd = 0.0f, baseBlizRadius = 0.0f;
            for (const auto& ab : mvLv->abilities) {
                if (ab.abilityId == "ability.wow.blizzard") {
                    baseBlizDmg = ab.damage;
                    baseBlizMana = ab.manaCost;
                    baseBlizCd = ab.maxCooldownSec;
                    baseBlizRadius = ab.aoeRadius;
                }
            }
            WCE_EXPECT_TRUE(baseBlizDmg > 1.0f && baseBlizCd > 1.0f);

            // Walk the Frost tree through all 7 WoW tiers: exactly 5 in-tree points per tier = 30 -> T7 keystone
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost"));                    // T1a x3
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_improved_blizzard"));   // T1b x2
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_improved_blizzard"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.ice_barrier"));               // T2 x3
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.ice_barrier"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.ice_barrier"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frostbite"));                 // T2 x2
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frostbite"));
            // T3 Blizzard Mastery (req 10 branch pts) -> Blizzard damage +12%/rk & mana -8%/rk
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.blizzard_mastery"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.blizzard_mastery"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.blizzard_mastery"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.piercing_ice"));              // T3 x2
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.piercing_ice"));
            // T4 Cold Snap (req 15 branch pts) -> Blizzard/Frostbolt/IceBlock CD -10%/rk & mana -10%/rk
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.cold_snap"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.cold_snap"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_improved_frostbolt"));  // T4 x3
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_improved_frostbolt"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_improved_frostbolt"));
            // T5/T6 deepen the whole Frost kit (req 20 / 25 branch pts)
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_expertise"));           // T5 x3
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_expertise"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_expertise"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_vigor"));               // T5 x2
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_vigor"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_grand_master"));        // T6 x3
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_grand_master"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_grand_master"));
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_will"));                // T6 x2
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frost_will"));
            // T7 Keystone (req 30 branch pts, Lv.29) -> unlocks brand-new Frozen Orb ability!
            WCE_EXPECT_TRUE(tSim.learnTalent(mage, "talent.mage.frozen_orb_key"));

            auto mvBoost = tSim.inspectUnit(mage);
            WCE_EXPECT_TRUE(mvBoost.has_value());
            WCE_EXPECT_EQ(mvBoost->abilities.size(), std::size_t{13});
            bool foundBliz = false, foundOrb = false;
            int32_t orbSlot = -1;
            for (int32_t ai = 0; ai < static_cast<int32_t>(mvBoost->abilities.size()); ++ai) {
                const auto& ab = mvBoost->abilities[static_cast<std::size_t>(ai)];
                if (ab.abilityId == "ability.wow.blizzard") {
                    foundBliz = true;
                    WCE_EXPECT_TRUE(ab.talentDmgMult > 1.30f);
                    WCE_EXPECT_TRUE(ab.talentCdMult < 0.85f);
                    WCE_EXPECT_TRUE(ab.talentManaMult < 0.65f);
                    WCE_EXPECT_TRUE(ab.talentRadiusMult > 1.10f);
                    WCE_EXPECT_TRUE(ab.damage > baseBlizDmg * 1.30f);
                    WCE_EXPECT_TRUE(ab.maxCooldownSec < baseBlizCd * 0.85f);
                    WCE_EXPECT_TRUE(ab.manaCost < baseBlizMana * 0.65f);
                    WCE_EXPECT_TRUE(ab.aoeRadius > baseBlizRadius * 1.10f);
                }
                if (ab.abilityId == "ability.wow.frostbolt") {
                    WCE_EXPECT_TRUE(ab.talentRangeMult > 1.10f);
                }
                if (ab.abilityId == "ability.talent.frozen_orb") {
                    foundOrb = true;
                    orbSlot = ai;
                    WCE_EXPECT_TRUE(ab.fromTalent);
                }
            }
            WCE_EXPECT_TRUE(foundBliz && foundOrb && orbSlot >= 0);
            // Cast newly unlocked Frozen Orb on a nearby enemy dummy
            EntityHandle orbDummy = tSim.createUnit(2, "unit.wow.ragnaros", 14.0f, 10.0f);
            float orbHp0 = tSim.getUnitHP(orbDummy);
            WCE_EXPECT_TRUE(tSim.stepTick());
            WCE_EXPECT_TRUE(tSim.castAbilitySlot(mage, orbSlot, 14.0f, 10.0f));
            WCE_EXPECT_TRUE(tSim.getUnitHP(orbDummy) < orbHp0);

            // Resetting talents cleanly revokes Frozen Orb & restores exact Blizzard stats + talent points
            WCE_EXPECT_TRUE(tSim.resetTalents(mage));
            auto mvReset = tSim.inspectUnit(mage);
            WCE_EXPECT_TRUE(mvReset.has_value());
            WCE_EXPECT_EQ(mvReset->abilities.size(), std::size_t{12});
            for (const auto& ab : mvReset->abilities) {
                if (ab.abilityId == "ability.wow.blizzard") {
                    WCE_EXPECT_NEAR(ab.damage, baseBlizDmg, 1e-3f);
                    WCE_EXPECT_NEAR(ab.maxCooldownSec, baseBlizCd, 1e-3f);
                    WCE_EXPECT_NEAR(ab.manaCost, baseBlizMana, 1e-3f);
                }
            }

            // End-game crit balance check: Dual-Wield Warglaives + Full Bloodfang 6pc + Deathbringer Trinket
            // on Lv.60 Rogue must NOT hit 100% crit (healthy WoW end-game crit stays <= 65%)
            EntityHandle rog = tSim.spawnHeroClass(1, "rogue", 18.0f, 10.0f);
            WCE_EXPECT_TRUE(tSim.setHeroLevel(rog, 60));
            tSim.equipItemDirect(rog, "item.class.bloodfang_hood");
            tSim.equipItemDirect(rog, "item.class.bloodfang_chest");
            tSim.equipItemDirect(rog, "item.weapon.warglaive_mh");
            tSim.equipItemDirect(rog, "item.weapon.warglaive_oh");
            tSim.equipItemDirect(rog, "item.set6.bloodfang_shoulder");
            tSim.equipItemDirect(rog, "item.set6.bloodfang_legs");
            tSim.equipItemDirect(rog, "item.set6.bloodfang_hands");
            tSim.equipItemDirect(rog, "item.set6.bloodfang_feet");
            tSim.equipItemDirect(rog, "item.wow.trinket_deathbringer");
            tSim.equipItemDirect(rog, "item.jewel.ruby_ring");
            tSim.equipItemDirect(rog, "item.jewel.topaz_band");
            auto rvEnd = tSim.inspectUnit(rog);
            WCE_EXPECT_TRUE(rvEnd.has_value());
            WCE_EXPECT_TRUE(rvEnd->critChance >= 0.15f && rvEnd->critChance <= 0.65f);
            WCE_EXPECT_TRUE(rvEnd->hitChance >= 0.20f);
            WCE_EXPECT_TRUE(rvEnd->attackPower >= 450.0f);
        }
    }

    // 22. Talent rebalance (crit cap, AP/SP rewards), dual-wield miss penalty, physical & spell hit
    {
        ObjectDatabase tdb = demo.objectDb;
        WCE_EXPECT_TRUE(tdb.createDerived("item.test.dw_sword1", "item.base.sword_1h") != nullptr);
        WCE_EXPECT_TRUE(tdb.setField("item.test.dw_sword1", "bonus_hit", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("item.test.dw_sword1", "bonus_crit", 0.0));
        WCE_EXPECT_TRUE(tdb.createDerived("item.test.dw_sword2", "item.base.sword_1h") != nullptr);
        WCE_EXPECT_TRUE(tdb.setField("item.test.dw_sword2", "equip_slot", std::string("off_hand")));
        WCE_EXPECT_TRUE(tdb.setField("item.test.dw_sword2", "bonus_hit", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("item.test.dw_sword2", "bonus_crit", 0.0));
        WCE_EXPECT_TRUE(tdb.createDerived("item.test.hit_ring", "item.base.sword_1h") != nullptr);
        WCE_EXPECT_TRUE(tdb.setField("item.test.hit_ring", "equip_slot", std::string("ring1")));
        WCE_EXPECT_TRUE(tdb.setField("item.test.hit_ring", "weapon_min_dmg", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("item.test.hit_ring", "weapon_max_dmg", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("item.test.hit_ring", "weapon_attack_speed", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("item.test.hit_ring", "bonus_attack_power", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("item.test.hit_ring", "bonus_str", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("item.test.hit_ring", "bonus_crit", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("item.test.hit_ring", "bonus_hit", 0.20));
        WCE_EXPECT_TRUE(tdb.setField("item.test.hit_ring", "bonus_spell_hit", 0.20));

        WCE_EXPECT_TRUE(tdb.createDerived("unit.test.dw_hero", "unit.base.hero") != nullptr);
        WCE_EXPECT_TRUE(tdb.setField("unit.test.dw_hero", "crit_chance", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.test.dw_hero", "dodge_chance", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.test.dw_hero", "base_agi", 0.0));
        WCE_EXPECT_TRUE(tdb.createDerived("unit.boss.test_resist", "unit.base.melee") != nullptr);
        WCE_EXPECT_TRUE(tdb.setField("unit.boss.test_resist", "max_hp", 50000.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.boss.test_resist", "attack_damage", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.boss.test_resist", "dodge_chance", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.boss.test_resist", "armor", 200.0));

        BakedObjectDB tbaked = tdb.bake();
        for (const auto& tp : tbaked.talents()) {
            WCE_EXPECT_TRUE(tp.critPerRank <= 0.025f);
        }

        TerrainMap tter;
        tter.resize(40, 40);
        SimWorld tsim;
        WCE_EXPECT_TRUE(tsim.initialize(tbaked, tter, 4242));
        tsim.startGame();

        EntityHandle dwHero = tsim.createUnit(1, "unit.test.dw_hero", 10.0f, 10.0f);
        tsim.addHeroExp(dwHero, 6000);
        auto dv0 = tsim.inspectUnit(dwHero);
        WCE_EXPECT_TRUE(dv0.has_value());

        // 23. Single-stat talent rewards (STA / SP / AP / Physical Hit / Spell Hit), dual-wield miss & reset zero-drift
        WCE_EXPECT_TRUE(tsim.learnTalent(dwHero, "talent.base.vitality"));         // single-stat: +8 STA
        WCE_EXPECT_TRUE(tsim.learnTalent(dwHero, "talent.base.arcane_mind"));      // single-stat: +36 SP
        WCE_EXPECT_TRUE(tsim.learnTalent(dwHero, "talent.base.blade_mastery"));    // single-stat: +32 AP
        WCE_EXPECT_TRUE(tsim.learnTalent(dwHero, "talent.base.prowess_c3_t1"));    // single-stat: +2.5% Physical Hit
        WCE_EXPECT_TRUE(tsim.learnTalent(dwHero, "talent.base.arcana_c3_t1"));     // single-stat: +2.5% Spell Hit
        auto dvTal = tsim.inspectUnit(dwHero);
        WCE_EXPECT_TRUE(dvTal->attackPower > dv0->attackPower + 20.0f);
        WCE_EXPECT_TRUE(dvTal->spellDamage > dv0->spellDamage + 25.0f);
        WCE_EXPECT_TRUE(dvTal->hitChance >= 0.02f);
        WCE_EXPECT_TRUE(dvTal->spellHitChance >= 0.02f);
        WCE_EXPECT_TRUE(dvTal->critChance <= 0.65f);
        WCE_EXPECT_TRUE(tsim.resetTalents(dwHero));
        auto dvReset = tsim.inspectUnit(dwHero);
        WCE_EXPECT_NEAR(dvReset->attackPower, dv0->attackPower, 1e-3f);
        WCE_EXPECT_NEAR(dvReset->spellDamage, dv0->spellDamage, 1e-3f);
        WCE_EXPECT_NEAR(dvReset->hitChance, 0.0f, 1e-4f);
        WCE_EXPECT_NEAR(dvReset->spellHitChance, 0.0f, 1e-4f);
        WCE_EXPECT_NEAR(dvReset->spellMissVsBoss, 0.15f, 1e-4f);
        WCE_EXPECT_NEAR(dvReset->spellMissVsHero, 0.05f, 1e-4f);

        // Single hand has no dual-wield miss penalty; equipping a second 1H weapon activates 15%/30% miss.
        WCE_EXPECT_TRUE(tsim.equipItemDirect(dwHero, "item.test.dw_sword1"));
        auto sv1 = tsim.inspectUnit(dwHero);
        WCE_EXPECT_TRUE(!sv1->dualWielding);
        WCE_EXPECT_NEAR(sv1->mainHandMissChance, 0.0f, 1e-4f);
        WCE_EXPECT_NEAR(sv1->offHandMissChance, 0.0f, 1e-4f);

        WCE_EXPECT_TRUE(tsim.equipItemDirect(dwHero, "item.test.dw_sword2"));
        auto sv2 = tsim.inspectUnit(dwHero);
        WCE_EXPECT_TRUE(sv2->dualWielding);
        WCE_EXPECT_NEAR(sv2->mainHandMissChance, 0.15f, 1e-4f);
        WCE_EXPECT_NEAR(sv2->offHandMissChance, 0.30f, 1e-4f);
        WCE_EXPECT_TRUE(sv2->expectedDps > sv1->expectedDps);

        // Physical hit from item offsets main-hand miss fully and reduces off-hand miss from 30% to 10%.
        WCE_EXPECT_TRUE(tsim.equipItemDirect(dwHero, "item.test.hit_ring"));
        auto svHit = tsim.inspectUnit(dwHero);
        WCE_EXPECT_NEAR(svHit->hitChance, 0.20f, 1e-4f);
        WCE_EXPECT_NEAR(svHit->mainHandMissChance, 0.0f, 1e-4f);
        WCE_EXPECT_NEAR(svHit->offHandMissChance, 0.10f, 1e-4f);
        WCE_EXPECT_NEAR(svHit->spellHitChance, 0.20f, 1e-4f);
        WCE_EXPECT_NEAR(svHit->spellMissVsBoss, 0.0f, 1e-4f);
        WCE_EXPECT_NEAR(svHit->spellMissVsHero, 0.0f, 1e-4f);
        WCE_EXPECT_TRUE(svHit->expectedDps > sv2->expectedDps);

        // Verify real combat output over fixed ticks: dual wield without hit rating loses damage to misses
        // relative to theoretical no-miss output, and physical hit recovers it.
        EntityHandle tankA = tsim.createUnit(2, "unit.boss.test_resist", 10.8f, 10.0f);
        tsim.unequipSlot(dwHero, static_cast<int32_t>(EquipSlot::Ring1));
        tsim.orderAttackUnit(dwHero, tankA);
        for (int t = 0; t < 20; ++t) tsim.stepTick();
        float dwHpStart = tsim.getUnitHP(tankA);
        for (int t = 0; t < 600; ++t) tsim.stepTick();
        float dwDealtNoHit = dwHpStart - tsim.getUnitHP(tankA);

        tsim.equipItemDirect(dwHero, "item.test.hit_ring");
        tsim.orderAttackUnit(dwHero, tankA);
        for (int t = 0; t < 20; ++t) tsim.stepTick();
        float dwHpStart2 = tsim.getUnitHP(tankA);
        for (int t = 0; t < 600; ++t) tsim.stepTick();
        float dwDealtWithHit = dwHpStart2 - tsim.getUnitHP(tankA);
        WCE_EXPECT_TRUE(dwDealtNoHit > 0.0f);
        WCE_EXPECT_TRUE(dwDealtWithHit > dwDealtNoHit * 1.08f);

        // Spell hit in live combat: 0 spell hit suffers 15% boss resist, +20% spell hit never misses boss.
        {
            ObjectDatabase shDb = tdb;
            WCE_EXPECT_TRUE(shDb.createDerived("unit.test.sh_caster", "unit.base.hero") != nullptr);
            WCE_EXPECT_TRUE(shDb.setField("unit.test.sh_caster", "crit_chance", 0.0));
            WCE_EXPECT_TRUE(shDb.setField("unit.test.sh_caster", "base_agi", 0.0));
            WCE_EXPECT_TRUE(shDb.setField("unit.test.sh_caster", "base_int", 0.0));
            WCE_EXPECT_TRUE(shDb.createDerived("item.test.sp_hit_ring", "item.base.sword_1h") != nullptr);
            WCE_EXPECT_TRUE(shDb.setField("item.test.sp_hit_ring", "equip_slot", std::string("ring1")));
            WCE_EXPECT_TRUE(shDb.setField("item.test.sp_hit_ring", "weapon_min_dmg", 0.0));
            WCE_EXPECT_TRUE(shDb.setField("item.test.sp_hit_ring", "weapon_max_dmg", 0.0));
            WCE_EXPECT_TRUE(shDb.setField("item.test.sp_hit_ring", "weapon_attack_speed", 0.0));
            WCE_EXPECT_TRUE(shDb.setField("item.test.sp_hit_ring", "bonus_attack_power", 0.0));
            WCE_EXPECT_TRUE(shDb.setField("item.test.sp_hit_ring", "bonus_str", 0.0));
            WCE_EXPECT_TRUE(shDb.setField("item.test.sp_hit_ring", "bonus_crit", 0.0));
            WCE_EXPECT_TRUE(shDb.setField("item.test.sp_hit_ring", "bonus_hit", 0.0));
            WCE_EXPECT_TRUE(shDb.setField("item.test.sp_hit_ring", "bonus_spell_hit", 0.20));
            TerrainMap shTer;
            shTer.resize(30, 30);
            SimWorld shSim;
            WCE_EXPECT_TRUE(shSim.initialize(shDb.bake(), shTer, 909));
            shSim.startGame();
            EntityHandle boss = shSim.createUnit(2, "unit.boss.test_resist", 12.0f, 12.0f);
            EntityHandle cA = shSim.createUnit(1, "unit.test.sh_caster", 8.0f, 12.0f);
            shSim.stepTick();
            int landedA = 0, landedB = 0;
            for (int i = 0; i < 40; ++i) {
                float hpB = shSim.getUnitHP(boss);
                shSim.castAbilityAtPoint(cA, "ability.base.frost_nova", 12.0f, 12.0f, 1);
                if (shSim.getUnitHP(boss) < hpB - 0.01f) ++landedA;
            }
            EntityHandle cB = shSim.createUnit(1, "unit.test.sh_caster", 8.0f, 14.0f);
            WCE_EXPECT_TRUE(shSim.equipItemDirect(cB, "item.test.sp_hit_ring"));
            shSim.stepTick();
            for (int i = 0; i < 40; ++i) {
                float hpB = shSim.getUnitHP(boss);
                shSim.castAbilityAtPoint(cB, "ability.base.frost_nova", 12.0f, 12.0f, 1);
                if (shSim.getUnitHP(boss) < hpB - 0.01f) ++landedB;
            }
            WCE_EXPECT_TRUE(landedB == 40);
            WCE_EXPECT_TRUE(landedA < 40);
        }

        // Crit chance shown on inspector is capped at 65% even with huge bonus crit.
        WCE_EXPECT_TRUE(tsim.inspectUnit(dwHero)->critChance <= 0.65f);
    }

    // 24. Five WoW Combat Pillars: Directional Projectile + CastBar, 50 SP = 100 Healing,
    //     Combat/Out-of-Combat + 5-Second Mana Rule (FSR), 1.5x Spell Crit + Bonus Crit Damage,
    //     and Monster Level/Rank + Level Crushing/Suppression!
    {
        ObjectDatabase cdb = demo.objectDb;
        WCE_EXPECT_TRUE(cdb.createDerived("item.test.cdmg_ring", "item.base.sword_1h") != nullptr);
        WCE_EXPECT_TRUE(cdb.setField("item.test.cdmg_ring", "equip_slot", std::string("ring1")));
        WCE_EXPECT_TRUE(cdb.setField("item.test.cdmg_ring", "weapon_min_dmg", 0.0));
        WCE_EXPECT_TRUE(cdb.setField("item.test.cdmg_ring", "weapon_max_dmg", 0.0));
        WCE_EXPECT_TRUE(cdb.setField("item.test.cdmg_ring", "weapon_attack_speed", 0.0));
        WCE_EXPECT_TRUE(cdb.setField("item.test.cdmg_ring", "bonus_attack_power", 0.0));
        WCE_EXPECT_TRUE(cdb.setField("item.test.cdmg_ring", "bonus_str", 0.0));
        WCE_EXPECT_TRUE(cdb.setField("item.test.cdmg_ring", "bonus_crit", 0.0));
        WCE_EXPECT_TRUE(cdb.setField("item.test.cdmg_ring", "bonus_spell_damage", 50.0));
        WCE_EXPECT_TRUE(cdb.setField("item.test.cdmg_ring", "bonus_crit_damage", 0.30));

        WCE_EXPECT_TRUE(cdb.createDerived("unit.test.lv1_mob", "unit.base.melee") != nullptr);
        WCE_EXPECT_TRUE(cdb.setField("unit.test.lv1_mob", "unit_level", int64_t{1}));
        WCE_EXPECT_TRUE(cdb.setField("unit.test.lv1_mob", "unit_rank", std::string("normal")));
        WCE_EXPECT_TRUE(cdb.setField("unit.test.lv1_mob", "max_hp", 5000.0));
        WCE_EXPECT_TRUE(cdb.setField("unit.test.lv1_mob", "armor", 0.0));
        WCE_EXPECT_TRUE(cdb.setField("unit.test.lv1_mob", "dodge_chance", 0.0));
        WCE_EXPECT_TRUE(cdb.setField("unit.test.lv1_mob", "attack_damage", 20.0));

        WCE_EXPECT_TRUE(cdb.createDerived("unit.test.lv10_elite", "unit.test.lv1_mob") != nullptr);
        WCE_EXPECT_TRUE(cdb.setField("unit.test.lv10_elite", "unit_level", int64_t{10}));
        WCE_EXPECT_TRUE(cdb.setField("unit.test.lv10_elite", "unit_rank", std::string("elite")));

        TerrainMap cter;
        cter.resize(36, 36);
        SimWorld csim;
        WCE_EXPECT_TRUE(csim.initialize(cdb.bake(), cter, 7777));
        csim.startGame();

        EntityHandle mage = csim.spawnHeroClass(1, "mage", 10.0f, 10.0f);
        auto mv0 = csim.inspectUnit(mage);
        WCE_EXPECT_TRUE(mv0.has_value());
        // (a) Out-of-combat initially; 50 SP = 100 Healing Power (2.0x)
        WCE_EXPECT_TRUE(!mv0->inCombat);
        WCE_EXPECT_TRUE(!mv0->manaFsrLocked);
        WCE_EXPECT_NEAR(mv0->healingPower, mv0->spellDamage * 2.0f, 1e-3f);
        // (b) Physical crit base >= 2.0x, Spell crit base = 1.5x (+ equip/enchant bonusCritDamage)
        const float spCrit0 = mv0->spellCritMult;
        const float phCrit0 = mv0->critMult;
        WCE_EXPECT_TRUE(phCrit0 > spCrit0 + 0.35f);

        // Equipping +50 SP / +30% Crit Damage ring increases Healing Power by +100 and both crit mults by +0.30!
        WCE_EXPECT_TRUE(csim.equipItemDirect(mage, "item.test.cdmg_ring"));
        auto mvRing = csim.inspectUnit(mage);
        WCE_EXPECT_NEAR(mvRing->healingPower, mv0->healingPower + 100.0f, 1e-2f);
        WCE_EXPECT_NEAR(mvRing->spellCritMult, spCrit0 + 0.30f, 1e-3f);
        WCE_EXPECT_NEAR(mvRing->critMult, phCrit0 + 0.30f, 1e-3f);

        // (c) Cast Frostbolt at an enemy target: triggers cast bar (isCasting) -> launches visible projectile!
        EntityHandle castDummy = csim.createUnit(2, "unit.test.lv1_mob", 18.0f, 10.0f);
        WCE_EXPECT_TRUE(csim.castAbilitySlot(mage, 0, 18.0f, 10.0f));
        auto mvCast = csim.inspectUnit(mage);
        WCE_EXPECT_TRUE(mvCast->isCasting);
        WCE_EXPECT_TRUE(mvCast->castTotalSec >= 0.5f);
        WCE_EXPECT_TRUE(mvCast->inCombat);
        WCE_EXPECT_TRUE(mvCast->manaFsrLocked);
        const float regenLocked = mvCast->manaRegen;

        // Advance until cast finishes & projectile is in flight
        bool sawProjectile = false;
        for (int t = 0; t < 35; ++t) {
            csim.stepTick();
            RenderSnapshot pPrev, pCurr;
            csim.snapshotBuffer().readLatest(pPrev, pCurr);
            if (!pCurr.projectiles.empty()) {
                sawProjectile = true;
                break;
            }
        }
        WCE_EXPECT_TRUE(sawProjectile);
        csim.killUnit(castDummy);

        // (d) After 5.5s (165 ticks) with no mana spend or combat, hero exits FSR and exits combat with faster regen
        for (int t = 0; t < 165; ++t) csim.stepTick();
        auto mvOoc = csim.inspectUnit(mage);
        WCE_EXPECT_TRUE(!mvOoc->inCombat);
        WCE_EXPECT_TRUE(!mvOoc->manaFsrLocked);
        WCE_EXPECT_TRUE(mvOoc->manaRegen > regenLocked * 3.0f);

        // (e) Monster level/rank + level suppression/crushing blow: Lv.10 elite deals much more damage to Lv.1 mob
        //     than Lv.1 mob deals to Lv.10 elite!
        EntityHandle lv1 = csim.createUnit(1, "unit.test.lv1_mob", 24.0f, 24.0f);
        EntityHandle lv10 = csim.createUnit(2, "unit.test.lv10_elite", 26.0f, 24.0f);
        auto lv10v = csim.inspectUnit(lv10);
        WCE_EXPECT_EQ(lv10v->unitLevel, 10);
        WCE_EXPECT_TRUE(lv10v->unitRank == UnitRank::Elite);

        float lv1Hp0 = csim.getUnitHP(lv1);
        float lv10Hp0 = csim.getUnitHP(lv10);
        for (int i = 0; i < 10; ++i) {
            csim.dealDamage(lv10, lv1, 100.0f);
            csim.dealDamage(lv1, lv10, 100.0f);
        }
        float dmgHighToLow = lv1Hp0 - csim.getUnitHP(lv1);
        float dmgLowToHigh = lv10Hp0 - csim.getUnitHP(lv10);
        WCE_EXPECT_TRUE(dmgHighToLow > dmgLowToHigh * 2.0f);

        // (f) CameraDirective clear & SimCommandKind::StopUnits (for crisp WASD release stop)
        csim.cameraFocus(18.0f, 18.0f, 20.0f, 0.0f, 45.0f, 0.5f);
        WCE_EXPECT_TRUE(csim.cameraDirective().active);
        csim.clearCameraDirective();
        WCE_EXPECT_TRUE(!csim.cameraDirective().active);

        SimCommand mvCmd;
        mvCmd.tick = csim.currentTick();
        mvCmd.kind = SimCommandKind::MoveUnits;
        mvCmd.units = {mage};
        mvCmd.targetPos = {28.0f, 10.0f};
        csim.enqueueCommand(mvCmd);
        for (int t = 0; t < 5; ++t) csim.stepTick();
        float xMoving = 0.0f, yMoving = 0.0f;
        csim.getUnitPos(mage, xMoving, yMoving);
        WCE_EXPECT_TRUE(xMoving > 10.2f);
        SimCommand stopCmd;
        stopCmd.tick = csim.currentTick();
        stopCmd.kind = SimCommandKind::StopUnits;
        stopCmd.units = {mage};
        csim.enqueueCommand(stopCmd);
        csim.stepTick();
        float xStopped1 = 0.0f, yStopped1 = 0.0f;
        csim.getUnitPos(mage, xStopped1, yStopped1);
        for (int t = 0; t < 10; ++t) csim.stepTick();
        float xStopped2 = 0.0f, yStopped2 = 0.0f;
        csim.getUnitPos(mage, xStopped2, yStopped2);
        WCE_EXPECT_NEAR(xStopped2, xStopped1, 0.05f);
        WCE_EXPECT_NEAR(yStopped2, yStopped1, 0.05f);
    }

    // 24. Non-set standalone equipment catalog: all level bands, level-scaled stats, all 9 classes
    {
        ObjectDatabase nsDb;
        WCE_EXPECT_TRUE(nsDb.loadSchemaFile(schemaDir / "object_schema.json"));
        WCE_EXPECT_TRUE(nsDb.loadObjectsFile(schemaDir / "builtin_prototypes.json", true));
        WCE_EXPECT_TRUE(nsDb.loadObjectsFile(schemaDir / "class_prototypes.json", true));
        WCE_EXPECT_TRUE(nsDb.loadObjectsFile(schemaDir / "wow_content_pack.json", true));
        BakedObjectDB nsBaked = nsDb.bake();

        int nonsetCount = 0;
        for (const auto& it : nsBaked.items()) {
            if (it.idStr.starts_with("item.nonset.")) {
                ++nonsetCount;
                WCE_EXPECT_TRUE(it.setIdStr.empty()); // strictly non-set
                WCE_EXPECT_TRUE(it.equipSlot != EquipSlot::None);
            }
        }
        WCE_EXPECT_EQ(nonsetCount, 385);

        // 7 distinct item-level bands and strictly increasing budgets on chest pieces
        const int32_t bands[7] = {12, 26, 42, 58, 72, 86, 98};
        const char* bandKeys[7] = {"t1", "t2", "t3", "t4", "t5", "t6", "t7"};
        const char* arches[7] = {"cloth_caster", "leather_agi", "leather_int", "mail_agi", "mail_int", "plate_str", "plate_holy"};
        for (int bi = 0; bi < 7; ++bi) {
            for (const char* a : arches) {
                for (const char* slotName : {"head", "chest", "shoulder", "legs", "hands", "feet"}) {
                    std::string iid = std::string("item.nonset.") + a + "_" + slotName + "_" + bandKeys[bi];
                    const auto* ip = nsBaked.getItemById(ProtoId(iid));
                    WCE_EXPECT_TRUE(ip != nullptr);
                    if (!ip) continue;
                    WCE_EXPECT_EQ(ip->itemLevel, bands[bi]);
                    WCE_EXPECT_TRUE(ip->setIdStr.empty());
                    WCE_EXPECT_TRUE(ip->bonusHp > 0.0f && ip->bonusAttackPower > 0.0f);
                    if (bi > 0) {
                        std::string prevId = std::string("item.nonset.") + a + "_" + slotName + "_" + bandKeys[bi - 1];
                        const auto* prev = nsBaked.getItemById(ProtoId(prevId));
                        WCE_EXPECT_TRUE(prev != nullptr && ip->bonusHp > prev->bonusHp && ip->bonusAttackPower > prev->bonusAttackPower);
                    }
                }
            }
        }

        TerrainMap nsTer;
        nsTer.resize(32, 32);
        SimWorld nsSim;
        WCE_EXPECT_TRUE(nsSim.initialize(nsBaked, nsTer, 777));
        nsSim.startGame();

        // Spawn bare hero units via createUnit (no starter gear): 6 non-set pieces boost stats and activate zero sets.
        const char* clsKeys[9] = {"mage", "priest", "warlock", "rogue", "druid", "hunter", "shaman", "warrior", "paladin"};
        const char* chestArchForCls[9] = {"cloth_caster", "cloth_caster", "cloth_caster", "leather_agi", "leather_agi",
                                          "mail_agi", "mail_int", "plate_str", "plate_holy"};
        const char* slotNames[6] = {"head", "chest", "shoulder", "legs", "hands", "feet"};
        const int slotEnum[6] = {0, 1, 2, 3, 4, 5}; // indices in slotNames, mapped below via EquipSlot
        (void)slotEnum;
        for (int ci = 0; ci < 9; ++ci) {
            std::string protoId = std::string("unit.hero.") + clsKeys[ci];
            EntityHandle h = nsSim.createUnit(1, protoId, 4.0f + ci * 1.5f, 4.0f);
            WCE_EXPECT_TRUE(h.valid());
            WCE_EXPECT_TRUE(nsSim.setHeroLevel(h, 60));
            auto before = nsSim.inspectUnit(h);
            WCE_EXPECT_TRUE(before->activeSets.empty());
            for (const char* sn : slotNames) {
                std::string iid = std::string("item.nonset.") + chestArchForCls[ci] + "_" + sn + "_t3";
                WCE_EXPECT_TRUE(nsSim.equipItemDirect(h, iid));
            }
            auto after = nsSim.inspectUnit(h);
            WCE_EXPECT_TRUE(after->maxHp > before->maxHp + 50.0f);
            WCE_EXPECT_TRUE(after->activeSets.empty());
            // Plate chest must be rejected on a cloth hero
            if (before->armorProficiency == ArmorClass::Cloth) {
                WCE_EXPECT_TRUE(!nsSim.equipItemDirect(h, "item.nonset.plate_str_chest_t3"));
            }
        }

        // Quartermaster stocks all non-set items and can sell one to a player
        EntityHandle qm = nsSim.createUnit(0, "unit.npc.wow_quartermaster", 12.0f, 12.0f);
        EntityHandle buyer = nsSim.spawnHeroClass(1, "warrior", 12.0f, 13.5f);
        nsSim.addGold(1, 50000);
        auto shOpt = nsSim.inspectShop(qm);
        WCE_EXPECT_TRUE(shOpt.has_value());
        int nsInShop = 0;
        const ShopItemView* t1View = nullptr;
        for (const auto& si : shOpt->items) {
            if (si.itemId.starts_with("item.nonset.")) ++nsInShop;
            if (si.itemId == "item.nonset.plate_str_chest_t1") t1View = &si;
        }
        WCE_EXPECT_EQ(nsInShop, 385);
        // v38: 军需官商品需要对应声望才能购买（shop_req_*），且按声望给折扣。
        WCE_EXPECT_TRUE(t1View != nullptr);
        if (t1View) {
            WCE_EXPECT_EQ(t1View->reqFaction, std::string("faction.wow.ironforge"));
            WCE_EXPECT_EQ(t1View->reqStandingMin, 4); // friendly
            WCE_EXPECT_TRUE(!t1View->eligibleReputation);
        }
        WCE_EXPECT_TRUE(!nsSim.buyFromShop(buyer, qm, "item.nonset.plate_str_chest_t1")); // 声望不足
        WCE_EXPECT_TRUE(nsSim.setReputation(1, "faction.wow.ironforge", 3000));            // friendly
        auto shAfterRep = nsSim.inspectShop(qm);
        WCE_EXPECT_TRUE(shAfterRep.has_value());
        for (const auto& si : shAfterRep->items) {
            if (si.itemId == "item.nonset.plate_str_chest_t1") {
                WCE_EXPECT_TRUE(si.eligibleReputation);
                WCE_EXPECT_TRUE(si.effectiveGoldCost < si.goldCost); // friendly 5% off
            }
        }
        const int32_t goldBeforeQm = nsSim.getGold(1);
        WCE_EXPECT_TRUE(nsSim.buyFromShop(buyer, qm, "item.nonset.plate_str_chest_t1"));
        WCE_EXPECT_TRUE(nsSim.getGold(1) < goldBeforeQm); // 已按折后价扣款
    }

    // 25. Loot balance: declared chances equal real per-roll chances, item levels match the source band,
    //     drop counts per kill stay bounded, and dungeon bosses never roll a second loot table.
    {
        ObjectDatabase ltDb;
        WCE_EXPECT_TRUE(ltDb.loadSchemaFile(schemaDir / "object_schema.json"));
        WCE_EXPECT_TRUE(ltDb.loadObjectsFile(schemaDir / "builtin_prototypes.json", true));
        WCE_EXPECT_TRUE(ltDb.loadObjectsFile(schemaDir / "class_prototypes.json", true));
        WCE_EXPECT_TRUE(ltDb.loadObjectsFile(schemaDir / "wow_content_pack.json", true));
        BakedObjectDB ltBaked = ltDb.bake();

        struct LootBand {
            const char* tableId;
            int32_t minIlvl;
            int32_t maxIlvl;
            int32_t minExpectedX100;
            int32_t maxExpectedX100;
        };
        // 装备阶位（T0..T6，按 item_level）：creep/normal/warlord 仅 T0；heroic 仅 T1；
        // mythic T2..T6（阶位越高单件概率越低）；raid_boss 仅 T5/T6（仍满足 T2+）。
        const LootBand bands[] = {
            {"loot.creep.common", 12, 25, 36, 37},      // 0.365
            {"loot.dungeon.normal", 12, 25, 64, 66},    // 0.650
            {"loot.boss.warlord", 12, 25, 221, 223},    // 1 guaranteed + 2*0.61 = 2.22
            {"loot.dungeon.heroic", 26, 41, 145, 147},  // 2*0.73 = 1.46
            {"loot.dungeon.mythic", 42, 99, 150, 152},  // 2*0.755 = 1.51
            {"loot.wow.raid_boss", 86, 99, 200, 200},   // 2 rolls x 1.0 before level decay
        };
        for (const auto& band : bands) {
            const auto* lt = ltBaked.getLootTableById(ProtoId(band.tableId));
            WCE_EXPECT_TRUE(lt != nullptr);
            if (!lt) continue;
            WCE_EXPECT_TRUE(lt->dropRolls >= 1 && lt->dropRolls <= 2);
            float probSum = 0.0f;
            int32_t guaranteed = 0;
            for (const auto& e : lt->entries) {
                if (e.chance >= 0.999f) { ++guaranteed; continue; }
                probSum += e.chance;
                const auto* ip = ltBaked.getItemById(ProtoId(e.itemId));
                WCE_EXPECT_TRUE(ip != nullptr);
                if (ip && ip->itemKind == "equipment") {
                    WCE_EXPECT_TRUE(ip->itemLevel >= band.minIlvl && ip->itemLevel <= band.maxIlvl);
                }
            }
            // Total probabilistic chance must fit inside one roll, so declared chance == real chance.
            WCE_EXPECT_TRUE(probSum <= 1.001f);
            const float expected = static_cast<float>(guaranteed) + static_cast<float>(lt->dropRolls) * std::min(1.0f, probSum);
            const int32_t expectedX100 = static_cast<int32_t>(std::lround(expected * 100.0f));
            WCE_EXPECT_TRUE(expectedX100 >= band.minExpectedX100 && expectedX100 <= band.maxExpectedX100);
        }

        // Deterministic statistical check: previously-truncated tail non-set gear must now drop at its declared rate.
        TerrainMap ltTer;
        ltTer.resize(32, 32);
        SimWorld ltSim;
        WCE_EXPECT_TRUE(ltSim.initialize(ltBaked, ltTer, 4242));
        ltSim.startGame();

        int32_t creepDrops = 0;
        for (int i = 0; i < 1000; ++i) {
            creepDrops += ltSim.rollLootTable("loot.creep.common", 8.0f, 8.0f);
        }
        WCE_EXPECT_TRUE(creepDrops >= 300 && creepDrops <= 430); // expected ~365 (declared sum 0.365)

        int32_t creepNonsetDrops = 0;
        for (const auto& gi : ltSim.buildSnapshotNow().groundItems) {
            if (gi.itemId.starts_with("item.nonset.")) ++creepNonsetDrops;
        }
        // T0 15x0.004 = 0.06/kill -> ~60 of 1000 (gear total ~8.5%/kill)
        WCE_EXPECT_TRUE(creepNonsetDrops >= 25 && creepNonsetDrops <= 120);

        // Boss table: guaranteed T0 sword every call + 2 rolls at 0.61 -> 2.22 expected items per kill
        int32_t bossDrops = 0;
        for (int i = 0; i < 100; ++i) bossDrops += ltSim.rollLootTable("loot.boss.warlord", 10.0f, 10.0f);
        WCE_EXPECT_TRUE(bossDrops >= 200 && bossDrops <= 245);

        // 野外上下文（无副本）：raid_boss 的 T5/T6 装备全部超出野外 T0 上限，自动回落 T0 表。
        {
            const std::size_t wildBefore = ltSim.buildSnapshotNow().groundItems.size();
            int32_t wildRaidDrops = 0;
            for (int i = 0; i < 200; ++i) wildRaidDrops += ltSim.rollLootTable("loot.wow.raid_boss", 12.0f, 12.0f);
            const auto wildSnap = ltSim.buildSnapshotNow();
            WCE_EXPECT_TRUE(wildRaidDrops >= 80 && wildRaidDrops <= 180); // ~0.65 * 200
            for (std::size_t i = wildBefore; i < wildSnap.groundItems.size(); ++i) {
                const auto* ip = ltBaked.getItemById(ProtoId(wildSnap.groundItems[i].itemId));
                if (ip && ip->itemKind == "equipment") WCE_EXPECT_TRUE(ip->itemLevel < 26);
            }
        }

        // Lv.60 副本上下文：raid_boss 可正常掉落（T2+ 全开放）；掉率随等级衰减到 50%（每级 -1%）。
        TerrainMap hiTer;
        hiTer.resize(32, 32);
        SimWorld hiSim;
        WCE_EXPECT_TRUE(hiSim.initialize(ltBaked, hiTer, 999));
        hiSim.startGame();
        EntityHandle hiHero = hiSim.spawnHeroClass(1, "paladin", 8.0f, 8.0f);
        WCE_EXPECT_TRUE(hiHero.valid());
        hiSim.addHeroExp(hiHero, 1000000); // Lv.40 解锁英雄
        WCE_EXPECT_EQ(hiSim.getHeroLevel(hiHero), 40);
        WCE_EXPECT_TRUE(hiSim.enterRandomDungeon(0, 1, 0, 0, 999));
        hiSim.addHeroExp(hiHero, 10000000); // 副本内升到 Lv.60
        WCE_EXPECT_EQ(hiSim.getHeroLevel(hiHero), 60);
        WCE_EXPECT_TRUE(hiSim.enterRandomDungeon(0, 60, static_cast<int32_t>(DungeonDifficulty::MythicPlus), 0, 999));
        int32_t raidDrops = 0;
        for (int i = 0; i < 200; ++i) raidDrops += hiSim.rollLootTable("loot.wow.raid_boss", 12.0f, 12.0f);
        WCE_EXPECT_TRUE(raidDrops >= 340 && raidDrops <= 460); // 掉率不再随等级衰减：2 rolls * 1.0 = 2.0/call -> ~400

        // Lv.60 副本内误用 T0 表：T0 装备被阶位过滤并回落到 T2+ 表，新掉落装备全部 >= ilvl 42。
        {
            const std::size_t before60 = hiSim.buildSnapshotNow().groundItems.size();
            int32_t forcedDrops = 0;
            for (int i = 0; i < 100; ++i) forcedDrops += hiSim.rollLootTable("loot.dungeon.normal", 14.0f, 14.0f);
            const auto snap60 = hiSim.buildSnapshotNow();
            WCE_EXPECT_TRUE(forcedDrops > 0);
            for (std::size_t i = before60; i < snap60.groundItems.size(); ++i) {
                const auto* ip = ltBaked.getItemById(ProtoId(snap60.groundItems[i].itemId));
                if (ip && ip->itemKind == "equipment") WCE_EXPECT_TRUE(ip->itemLevel >= 42);
            }
        }

        // Dungeon boss must roll only its tier's loot table once: Lv.1 Normal boss -> loot.dungeon.normal (T0, max 1 item).
        TerrainMap dgTer;
        dgTer.resize(32, 32);
        SimWorld dgSim;
        WCE_EXPECT_TRUE(dgSim.initialize(ltBaked, dgTer, 77777));
        dgSim.startGame();
        WCE_EXPECT_TRUE(dgSim.enterRandomDungeon(static_cast<int32_t>(DungeonTheme::MoltenCore), 1,
                                                 static_cast<int32_t>(DungeonDifficulty::Normal), Affix_None, 77777ULL));
        EntityHandle dgBoss = kInvalidEntity;
        for (EntityHandle h : dgSim.allAliveUnits()) {
            if (dgSim.getUnitProtoId(h) == "unit.wow.ragnaros") { dgBoss = h; break; }
        }
        WCE_EXPECT_TRUE(dgBoss.valid());
        const std::size_t groundBefore = dgSim.buildSnapshotNow().groundItems.size();
        dgSim.dealDamage(kInvalidEntity, dgBoss, 9999999.0f);
        const std::size_t groundAfter = dgSim.buildSnapshotNow().groundItems.size();
        WCE_EXPECT_TRUE(groundAfter >= groundBefore);
        WCE_EXPECT_TRUE(groundAfter - groundBefore <= 1); // loot.dungeon.normal: 1 roll, T0
    }

    // 26. Creeps attacking the base level up periodically with match time (HP/damage/armor/level).
    {
        BakedObjectDB crBaked = demo.objectDb.bake();
        TerrainMap crTer;
        crTer.resize(32, 32);
        SimWorld crSim;
        WCE_EXPECT_TRUE(crSim.initialize(crBaked, crTer, 9090));
        crSim.startGame();

        EntityHandle creep = crSim.createUnit(2, "unit.base.melee", 10.0f, 10.0f);
        WCE_EXPECT_TRUE(creep.valid());
        auto v0 = crSim.inspectUnit(creep);
        WCE_EXPECT_TRUE(v0.has_value());
        WCE_EXPECT_EQ(v0->unitLevel, 1);
        const float hp0 = v0->maxHp;
        const float dmg0 = v0->attackDamage;
        const float armor0 = v0->armor;
        EntityHandle tower = crSim.createUnit(1, "unit.base.tower", 20.0f, 10.0f);
        WCE_EXPECT_TRUE(tower.valid());
        const float towerDmg0 = crSim.inspectUnit(tower)->attackDamage;

        // 90s at 30 Hz = 2700 ticks -> first creep upgrade tier
        const int32_t tierTicks = SimWorld::kCreepUpgradeIntervalSec * 30;
        for (int t = 0; t < tierTicks - 1; ++t) WCE_EXPECT_TRUE(crSim.stepTick());
        auto vPre = crSim.inspectUnit(creep);
        WCE_EXPECT_EQ(vPre->unitLevel, 1);
        WCE_EXPECT_NEAR(vPre->maxHp, hp0, 0.01f);

        WCE_EXPECT_TRUE(crSim.stepTick());
        auto v1 = crSim.inspectUnit(creep);
        WCE_EXPECT_EQ(v1->unitLevel, 2);
        WCE_EXPECT_NEAR(v1->maxHp, hp0 * 1.18f, 0.5f);
        WCE_EXPECT_TRUE(v1->attackDamage > dmg0 * 1.10f);
        WCE_EXPECT_TRUE(v1->armor > armor0 + 0.9f);
        // Defending towers scale with the creep tier so they can still finish creeps.
        WCE_EXPECT_TRUE(crSim.inspectUnit(tower)->attackDamage > towerDmg0 * 1.10f);

        // Newly spawned enemy lane creep inherits the current tier; friendly units stay untouched.
        EntityHandle newCreep = crSim.createUnit(2, "unit.base.melee", 12.0f, 10.0f);
        auto vn = crSim.inspectUnit(newCreep);
        WCE_EXPECT_EQ(vn->unitLevel, 2);
        WCE_EXPECT_NEAR(vn->maxHp, hp0 * 1.18f, 0.5f);
        EntityHandle friendly = crSim.createUnit(1, "unit.base.melee", 14.0f, 10.0f);
        auto vf = crSim.inspectUnit(friendly);
        WCE_EXPECT_EQ(vf->unitLevel, 1);
        WCE_EXPECT_NEAR(vf->maxHp, hp0, 0.01f);
    }

    // 27. WoW Movement Feel (Jump physics + DirectSteer backpedal/cancel-cast + Grounded speeds +
    //     Chase Boss-Drop Exclusive Move Speed / Attack Speed Gear!)
    {
        ObjectDatabase wdb;
        WCE_EXPECT_TRUE(wdb.loadSchemaFile(schemaDir / "object_schema.json"));
        WCE_EXPECT_TRUE(wdb.loadObjectsFile(schemaDir / "builtin_prototypes.json", true));
        WCE_EXPECT_TRUE(wdb.loadObjectsFile(schemaDir / "class_prototypes.json", true));
        WCE_EXPECT_TRUE(wdb.loadObjectsFile(schemaDir / "wow_content_pack.json", true));
        BakedObjectDB wbaked = wdb.bake();

        // 27a. Grounded overall speeds: heroes <= 3.8, regular monsters <= 3.35, bosses <= 2.75
        for (const auto& up : wbaked.units()) {
            if (up.isStructure || up.moveSpeed <= 0.01f) continue;
            if (up.isHero) {
                WCE_EXPECT_TRUE(up.moveSpeed >= 3.0f && up.moveSpeed <= 3.80f);
            } else if (up.unitRank == UnitRank::Boss) {
                WCE_EXPECT_TRUE(up.moveSpeed <= 2.75f);
            } else if (up.idStr != "unit.hunter.wolf_pet" && up.idStr != "unit.wow.spirit_wolf" &&
                       up.idStr.rfind("unit.summon.", 0) != 0) {
                WCE_EXPECT_TRUE(up.moveSpeed <= 3.35f);
            }
        }

        // 27b. Move Speed & Attack Speed bonuses are strictly exclusive to non-shop Boss/Raid chase drops!
        std::set<std::string> allShopItems;
        for (const auto& up : wbaked.units()) {
            if (!up.isShop) continue;
            for (const auto& sid : up.shopItems) allShopItems.insert(sid);
        }
        int chaseSpeedAspdCount = 0;
        for (const auto& ip : wbaked.items()) {
            const bool hasSpdOrAspd = (ip.bonusSpeedPct > 1e-4f || ip.bonusAspdPct > 1e-4f);
            if (!hasSpdOrAspd) continue;
            ++chaseSpeedAspdCount;
            // Must NOT be sold in any NPC shop and must be Epic+ chase drop
            WCE_EXPECT_TRUE(!allShopItems.contains(ip.idStr));
            WCE_EXPECT_TRUE(static_cast<int>(ip.rarity) >= static_cast<int>(ItemRarity::Epic));
        }
        WCE_EXPECT_EQ(chaseSpeedAspdCount, 10);
        // Zero enchants and zero sets grant passive move speed / attack speed
        for (const auto& ep : wbaked.enchants()) {
            WCE_EXPECT_NEAR(ep.bonusSpeedPct, 0.0f, 1e-4f);
            WCE_EXPECT_NEAR(ep.bonusAspdPct, 0.0f, 1e-4f);
        }
        for (const auto& sp : wbaked.sets()) {
            WCE_EXPECT_NEAR(sp.pieces2AspdPct, 0.0f, 1e-4f);
            WCE_EXPECT_NEAR(sp.pieces4SpeedPct, 0.0f, 1e-4f);
            WCE_EXPECT_NEAR(sp.pieces6AspdPct, 0.0f, 1e-4f);
            WCE_EXPECT_NEAR(sp.pieces6SpeedPct, 0.0f, 1e-4f);
        }

        // 27c. Jump physics (parabolic arc, no mid-air double jump, cancels spell cast, lands cleanly)
        TerrainMap wter;
        wter.resize(36, 36);
        SimWorld wsim;
        WCE_EXPECT_TRUE(wsim.initialize(wbaked, wter, 202612));
        wsim.startGame();

        EntityHandle mage = wsim.spawnHeroClass(1, "mage", 16.0f, 16.0f);
        WCE_EXPECT_TRUE(mage.valid());
        // WoW: Frostbolt is a unit-target spell, so the click point must hold an enemy.
        EntityHandle castDummy = wsim.createUnit(2, "unit.base.melee", 22.0f, 16.0f);
        WCE_EXPECT_TRUE(wsim.castAbilitySlot(mage, 0, 22.0f, 16.0f)); // Frostbolt 0.75s cast
        WCE_EXPECT_TRUE(wsim.inspectUnit(mage)->isCasting);
        wsim.killUnit(castDummy);

        SimCommand jmpCmd;
        jmpCmd.tick = wsim.currentTick();
        jmpCmd.kind = SimCommandKind::JumpUnit;
        jmpCmd.units = {mage};
        wsim.enqueueCommand(jmpCmd);
        wsim.stepTick();
        // Jumping cancels active cast and launches hero upward
        WCE_EXPECT_TRUE(!wsim.inspectUnit(mage)->isCasting);
        WCE_EXPECT_TRUE(wsim.getUnitJumpZ(mage) > 0.1f);
        // Cannot double-jump while airborne
        WCE_EXPECT_TRUE(!wsim.jumpUnit(mage));
        float peakZ = wsim.getUnitJumpZ(mage);
        for (int t = 0; t < 28; ++t) {
            wsim.stepTick();
            peakZ = std::max(peakZ, wsim.getUnitJumpZ(mage));
        }
        WCE_EXPECT_TRUE(peakZ >= 0.95f && peakZ <= 1.50f);
        WCE_EXPECT_NEAR(wsim.getUnitJumpZ(mage), 0.0f, 1e-3f);

        // 27d. DirectSteer: forward 100% speed vs backpedal 60% speed while facing forward + instant stop
        float x0 = 0.0f, y0 = 0.0f;
        wsim.getUnitPos(mage, x0, y0);
        for (int t = 0; t < 10; ++t) {
            SimCommand fwdCmd;
            fwdCmd.tick = wsim.currentTick();
            fwdCmd.kind = SimCommandKind::DirectSteer;
            fwdCmd.units = {mage};
            fwdCmd.targetPos = {1.0f, 0.0f};
            fwdCmd.slotIndex = 1000; // 1.00x
            fwdCmd.level = static_cast<int32_t>(std::lround(1.5708f * 10000.0f));
            wsim.enqueueCommand(fwdCmd);
            wsim.stepTick();
        }
        float xFwd = 0.0f, yFwd = 0.0f;
        wsim.getUnitPos(mage, xFwd, yFwd);
        const float fwdDist = xFwd - x0;
        WCE_EXPECT_TRUE(fwdDist > 0.8f);

        for (int t = 0; t < 10; ++t) {
            SimCommand backCmd;
            backCmd.tick = wsim.currentTick();
            backCmd.kind = SimCommandKind::DirectSteer;
            backCmd.units = {mage};
            backCmd.targetPos = {-1.0f, 0.0f};
            backCmd.slotIndex = 600; // 0.60x WoW backpedal
            backCmd.level = static_cast<int32_t>(std::lround(1.5708f * 10000.0f));
            wsim.enqueueCommand(backCmd);
            wsim.stepTick();
        }
        float xBack = 0.0f, yBack = 0.0f;
        wsim.getUnitPos(mage, xBack, yBack);
        const float backDist = xFwd - xBack;
        WCE_EXPECT_TRUE(backDist > 0.4f && backDist < fwdDist * 0.72f);

        // Zero-dir DirectSteer stops immediately
        SimCommand zeroCmd;
        zeroCmd.tick = wsim.currentTick();
        zeroCmd.kind = SimCommandKind::DirectSteer;
        zeroCmd.units = {mage};
        zeroCmd.targetPos = {0.0f, 0.0f};
        zeroCmd.slotIndex = 1000;
        zeroCmd.level = INT32_MIN;
        wsim.enqueueCommand(zeroCmd);
        wsim.stepTick();
        float xStop1 = 0.0f, yStop1 = 0.0f;
        wsim.getUnitPos(mage, xStop1, yStop1);
        for (int t = 0; t < 8; ++t) wsim.stepTick();
        float xStop2 = 0.0f, yStop2 = 0.0f;
        wsim.getUnitPos(mage, xStop2, yStop2);
        WCE_EXPECT_NEAR(xStop2, xStop1, 0.02f);
        WCE_EXPECT_NEAR(yStop2, yStop1, 0.02f);

        // 27e. Equipping Mythic Boss Drop (Frostmourne Mythic) boosts moveSpeed and DPS while its
        // slow 4.0s mythic two-hander swings less often than unarmed attacks!
        EntityHandle war = wsim.spawnHeroClass(1, "warrior", 10.0f, 10.0f);
        WCE_EXPECT_TRUE(wsim.setHeroLevel(war, 60));
        wsim.unequipSlot(war, static_cast<int32_t>(EquipSlot::MainHand));
        auto wBase = wsim.inspectUnit(war);
        WCE_EXPECT_TRUE(wsim.equipItemDirect(war, "item.wow.frostmourne_mythic"));
        auto wChase = wsim.inspectUnit(war);
        WCE_EXPECT_TRUE(wChase->moveSpeed > wBase->moveSpeed * 1.12f);
        WCE_EXPECT_TRUE(wChase->attacksPerSec < wBase->attacksPerSec * 0.75f);
        WCE_EXPECT_TRUE(wChase->expectedDps > wBase->expectedDps * 1.15f);
    }

    // 28. Hero level cap 60 (open world stops at 40, 40~60 only in dungeons; open-world loot stops at Lv.40)
    //     and monster level caps by rank (normal 60, elite 61, rare elite 62, boss 63).
    {
        ObjectDatabase lvDb;
        WCE_EXPECT_TRUE(lvDb.loadSchemaFile(schemaDir / "object_schema.json"));
        WCE_EXPECT_TRUE(lvDb.loadObjectsFile(schemaDir / "builtin_prototypes.json", true));
        WCE_EXPECT_TRUE(lvDb.loadObjectsFile(schemaDir / "class_prototypes.json", true));
        WCE_EXPECT_TRUE(lvDb.loadObjectsFile(schemaDir / "wow_content_pack.json", true));
        BakedObjectDB lvBaked = lvDb.bake();

        WCE_EXPECT_EQ(SimWorld::MaxMonsterLevelForRank(UnitRank::Normal), 60);
        WCE_EXPECT_EQ(SimWorld::MaxMonsterLevelForRank(UnitRank::Elite), 61);
        WCE_EXPECT_EQ(SimWorld::MaxMonsterLevelForRank(UnitRank::RareElite), 62);
        WCE_EXPECT_EQ(SimWorld::MaxMonsterLevelForRank(UnitRank::Boss), 63);

        TerrainMap lvTer;
        lvTer.resize(32, 32);
        SimWorld lvSim;
        WCE_EXPECT_TRUE(lvSim.initialize(lvBaked, lvTer, 2808));
        lvSim.startGame();

        EntityHandle hero = lvSim.spawnHeroClass(1, "warrior", 16.0f, 16.0f);
        WCE_EXPECT_TRUE(hero.valid());

        // 29-pre. 分级/阶位辅助规则：Lv.1-39 仅普通；40-59 英雄；60+ 史诗/大秘境。
        WCE_EXPECT_TRUE(MaxDungeonDifficultyForHeroLevel(1) == DungeonDifficulty::Normal);
        WCE_EXPECT_TRUE(MaxDungeonDifficultyForHeroLevel(39) == DungeonDifficulty::Normal);
        WCE_EXPECT_TRUE(MaxDungeonDifficultyForHeroLevel(40) == DungeonDifficulty::Heroic);
        WCE_EXPECT_TRUE(MaxDungeonDifficultyForHeroLevel(59) == DungeonDifficulty::Heroic);
        WCE_EXPECT_TRUE(MaxDungeonDifficultyForHeroLevel(60) == DungeonDifficulty::MythicPlus);
        WCE_EXPECT_EQ(ItemTierIndexFromItemLevel(12), 0);
        WCE_EXPECT_EQ(ItemTierIndexFromItemLevel(25), 0);
        WCE_EXPECT_EQ(ItemTierIndexFromItemLevel(26), 1);
        WCE_EXPECT_EQ(ItemTierIndexFromItemLevel(41), 1);
        WCE_EXPECT_EQ(ItemTierIndexFromItemLevel(42), 2);
        WCE_EXPECT_EQ(ItemTierIndexFromItemLevel(57), 2);
        WCE_EXPECT_EQ(ItemTierIndexFromItemLevel(98), 6);

        // 服务端难度门槛：Lv.1 英雄无法进入英雄/史诗/大秘境；Lv.40 解锁英雄；Lv.60 解锁史诗/大秘境。
        {
            TerrainMap gateTer;
            gateTer.resize(32, 32);
            SimWorld gateSim;
            WCE_EXPECT_TRUE(gateSim.initialize(lvBaked, gateTer, 2809));
            gateSim.startGame();
            EntityHandle gh = gateSim.spawnHeroClass(1, "warrior", 16.0f, 16.0f);
            WCE_EXPECT_TRUE(gh.valid());
            WCE_EXPECT_TRUE(!gateSim.enterRandomDungeon(0, 5, static_cast<int32_t>(DungeonDifficulty::Heroic), 0, 1));
            WCE_EXPECT_TRUE(!gateSim.enterRandomDungeon(0, 5, static_cast<int32_t>(DungeonDifficulty::Mythic), 0, 1));
            WCE_EXPECT_TRUE(!gateSim.enterRandomDungeon(0, 5, static_cast<int32_t>(DungeonDifficulty::MythicPlus), 0, 1));
            WCE_EXPECT_TRUE(!gateSim.dungeonState().active);
            WCE_EXPECT_TRUE(gateSim.enterRandomDungeon(0, 5, static_cast<int32_t>(DungeonDifficulty::Normal), 0, 1));
            WCE_EXPECT_TRUE(gateSim.exitDungeon());
            WCE_EXPECT_TRUE(!gateSim.dungeonState().active);
            gateSim.addHeroExp(gh, 56525); // Lv.39
            WCE_EXPECT_EQ(gateSim.getHeroLevel(gh), 39);
            WCE_EXPECT_TRUE(!gateSim.enterRandomDungeon(0, 40, static_cast<int32_t>(DungeonDifficulty::Heroic), 0, 1));
            gateSim.addHeroExp(gh, 1000000); // Lv.40
            WCE_EXPECT_EQ(gateSim.getHeroLevel(gh), 40);
            WCE_EXPECT_TRUE(!gateSim.enterRandomDungeon(0, 40, static_cast<int32_t>(DungeonDifficulty::Mythic), 0, 1));
            WCE_EXPECT_TRUE(gateSim.enterRandomDungeon(0, 40, static_cast<int32_t>(DungeonDifficulty::Heroic), 0, 1));
            WCE_EXPECT_TRUE(gateSim.dungeonState().active && gateSim.dungeonState().difficulty == DungeonDifficulty::Heroic);
            // Lv.40-59 副本：装备掉落固定为 T1（ilvl 26-41）；误用高阶表会被过滤并回落到 T1 表。
            {
                const std::size_t gb = gateSim.buildSnapshotNow().groundItems.size();
                int32_t midDrops = 0;
                for (int i = 0; i < 50; ++i) midDrops += gateSim.rollLootTable("loot.dungeon.mythic", 8.0f, 8.0f);
                WCE_EXPECT_TRUE(midDrops > 0);
                const auto gSnap = gateSim.buildSnapshotNow();
                for (std::size_t i = gb; i < gSnap.groundItems.size(); ++i) {
                    const auto* ip = lvBaked.getItemById(ProtoId(gSnap.groundItems[i].itemId));
                    if (ip && ip->itemKind == "equipment") WCE_EXPECT_TRUE(ip->itemLevel >= 26 && ip->itemLevel <= 41);
                }
            }
            gateSim.addHeroExp(gh, 10000000); // 副本内升至 Lv.60
            WCE_EXPECT_EQ(gateSim.getHeroLevel(gh), 60);
            WCE_EXPECT_TRUE(gateSim.enterRandomDungeon(0, 60, static_cast<int32_t>(DungeonDifficulty::Mythic), 0, 1));
            WCE_EXPECT_TRUE(gateSim.dungeonState().difficulty == DungeonDifficulty::Mythic);
            WCE_EXPECT_TRUE(gateSim.enterRandomDungeon(0, 60, static_cast<int32_t>(DungeonDifficulty::MythicPlus), 0, 1));
            WCE_EXPECT_TRUE(gateSim.dungeonState().difficulty == DungeonDifficulty::MythicPlus);
        }

        // 28a. Open world Lv.39: guaranteed-drop boss (loot.boss.warlord has a guaranteed T0 item) still drops T0 loot.
        lvSim.addHeroExp(hero, 56525); // cumulative exp to reach Lv.39 exactly
        WCE_EXPECT_EQ(lvSim.getHeroLevel(hero), 39);
        EntityHandle boss39 = lvSim.createUnit(7, "unit.base.boss_warlord", 12.0f, 12.0f);
        WCE_EXPECT_TRUE(boss39.valid());
        lvSim.dealDamage(hero, boss39, 999999.0f);
        const std::size_t groundAfter39 = lvSim.buildSnapshotNow().groundItems.size();
        WCE_EXPECT_TRUE(groundAfter39 > 0);

        // 28b. Open world caps at Lv.40 for exp; loot no longer hard-stops: still T0 only, with a lower drop chance.
        lvSim.addHeroExp(hero, 1000000);
        WCE_EXPECT_EQ(lvSim.getHeroLevel(hero), SimWorld::kOpenWorldHeroMaxLevel);
        WCE_EXPECT_EQ(lvSim.inspectUnit(hero)->heroExp, 0);
        lvSim.addHeroExp(hero, 5000);
        WCE_EXPECT_EQ(lvSim.getHeroLevel(hero), 40);
        WCE_EXPECT_EQ(lvSim.inspectUnit(hero)->heroExp, 0);

        EntityHandle boss40 = lvSim.createUnit(7, "unit.base.boss_warlord", 14.0f, 14.0f);
        WCE_EXPECT_TRUE(boss40.valid());
        lvSim.dealDamage(hero, boss40, 999999.0f);
        const auto snapAfter40 = lvSim.buildSnapshotNow();
        WCE_EXPECT_TRUE(snapAfter40.groundItems.size() > groundAfter39);
        for (std::size_t i = groundAfter39; i < snapAfter40.groundItems.size(); ++i) {
            const auto* ip = lvBaked.getItemById(ProtoId(snapAfter40.groundItems[i].itemId));
            if (ip && ip->itemKind == "equipment") WCE_EXPECT_TRUE(ip->itemLevel < 26); // 野外最高 T0
        }

        // 等级越高野外掉率越低：Lv.1 vs Lv.40 同种子同次数，Lv.40 掉率约为 Lv.1 的 61%。
        {
            TerrainMap dTer;
            dTer.resize(32, 32);
            SimWorld dLow, dHigh;
            WCE_EXPECT_TRUE(dLow.initialize(lvBaked, dTer, 555));
            WCE_EXPECT_TRUE(dHigh.initialize(lvBaked, dTer, 555));
            dLow.startGame();
            dHigh.startGame();
            EntityHandle lh = dLow.spawnHeroClass(1, "warrior", 16.0f, 16.0f);
            EntityHandle hh = dHigh.spawnHeroClass(1, "warrior", 16.0f, 16.0f);
            WCE_EXPECT_TRUE(lh.valid() && hh.valid());
            dHigh.addHeroExp(hh, 1000000);
            WCE_EXPECT_EQ(dHigh.getHeroLevel(hh), 40);
            int32_t lowDrops = 0, highDrops = 0;
            for (int i = 0; i < 300; ++i) {
                lowDrops += dLow.rollLootTable("loot.dungeon.normal", 8.0f, 8.0f);
                highDrops += dHigh.rollLootTable("loot.dungeon.normal", 8.0f, 8.0f);
            }
            WCE_EXPECT_TRUE(lowDrops > 120 && lowDrops < 260);
            // 掉率不再随等级衰减：两级掉落数量应基本一致。
            WCE_EXPECT_TRUE(highDrops > 120 && highDrops < 260);
            WCE_EXPECT_TRUE(highDrops >= lowDrops - lowDrops / 10 && highDrops <= lowDrops + lowDrops / 10);
        }

        // 28c. Inside a dungeon: 40 -> 60 is allowed, hard cap at 60; Lv.60 掉落生效 T2 及以上（过滤 T0/T1）。
        WCE_EXPECT_TRUE(lvSim.enterRandomDungeon(0, 1, 0, 0, 2808));
        WCE_EXPECT_TRUE(lvSim.getDungeonLevel() > 0);
        lvSim.addHeroExp(hero, 10000000);
        WCE_EXPECT_EQ(lvSim.getHeroLevel(hero), SimWorld::kHeroMaxLevel);
        WCE_EXPECT_EQ(lvSim.inspectUnit(hero)->heroExp, 0);
        lvSim.addHeroExp(hero, 5000);
        WCE_EXPECT_EQ(lvSim.getHeroLevel(hero), 60);
        WCE_EXPECT_EQ(lvSim.inspectUnit(hero)->heroExp, 0);

        const std::size_t groundBefore60 = lvSim.buildSnapshotNow().groundItems.size();
        for (int i = 0; i < 10; ++i) {
            EntityHandle dgnBoss = lvSim.createUnit(7, "unit.base.boss_warlord", 18.0f + i * 0.2f, 18.0f);
            WCE_EXPECT_TRUE(dgnBoss.valid());
            lvSim.dealDamage(hero, dgnBoss, 999999.0f);
        }
        const auto snap60 = lvSim.buildSnapshotNow();
        WCE_EXPECT_TRUE(snap60.groundItems.size() > groundBefore60);
        for (std::size_t i = groundBefore60; i < snap60.groundItems.size(); ++i) {
            const auto* ip = lvBaked.getItemById(ProtoId(snap60.groundItems[i].itemId));
            if (ip && ip->itemKind == "equipment") WCE_EXPECT_TRUE(ip->itemLevel >= 42); // T2 及以上
        }

        // 28d. Every non-hero unit respects its rank level cap (normal 60 / elite 61 / rare 62 / boss 63).
        for (EntityHandle uh : lvSim.allAliveUnits()) {
            auto uv = lvSim.inspectUnit(uh);
            if (!uv || uv->isHero) continue;
            WCE_EXPECT_TRUE(uv->unitLevel <= SimWorld::MaxMonsterLevelForRank(uv->unitRank));
        }

        // 28e. WoW exp falloff by monster level difference (only in open world, not in dungeons).
        WCE_EXPECT_NEAR(SimWorld::ComputeMonsterExpMultiplier(40, 40), 1.0f, 0.001f);
        WCE_EXPECT_NEAR(SimWorld::ComputeMonsterExpMultiplier(40, 41), 1.0f, 0.001f);
        WCE_EXPECT_NEAR(SimWorld::ComputeMonsterExpMultiplier(40, 39), 0.8f, 0.001f);
        WCE_EXPECT_NEAR(SimWorld::ComputeMonsterExpMultiplier(40, 38), 0.6f, 0.001f);
        WCE_EXPECT_NEAR(SimWorld::ComputeMonsterExpMultiplier(40, 37), 0.4f, 0.001f);
        WCE_EXPECT_NEAR(SimWorld::ComputeMonsterExpMultiplier(40, 36), 0.2f, 0.001f);
        WCE_EXPECT_NEAR(SimWorld::ComputeMonsterExpMultiplier(40, 35), 0.0f, 0.001f);
        WCE_EXPECT_NEAR(SimWorld::ComputeMonsterExpMultiplier(20, 10), 0.0f, 0.001f);

        TerrainMap owTer;
        owTer.resize(32, 32);
        UnitPlacement mobP;
        mobP.protoId = "unit.test.exp_mob";
        mobP.owner = 7;
        mobP.x = 12.0f; mobP.y = 12.0f;
        mobP.startLevel = 10;
        owTer.unitPlacements().push_back(mobP);
        auto bakeExpDb = [&]() {
            ObjectDatabase odb;
            odb.loadSchemaFile(schemaDir / "object_schema.json");
            odb.loadObjectsFile(schemaDir / "builtin_prototypes.json", true);
            odb.createDerived("unit.test.exp_mob", "unit.base.melee");
            odb.setField("unit.test.exp_mob", "unit_level", int64_t{10});
            odb.setField("unit.test.exp_mob", "bounty_exp", 100);
            odb.setField("unit.test.exp_mob", "max_hp", 50.0);
            return odb.bake();
        };
        {
            SimWorld owSim;
            owSim.initialize(bakeExpDb(), owTer, 2810);
            owSim.startGame();
            EntityHandle h = owSim.spawnHeroClass(1, "warrior", 14.0f, 12.0f);
            owSim.addHeroExp(h, 14725); // exact cumulative exp to reach Lv.20 in open world
            WCE_EXPECT_EQ(owSim.getHeroLevel(h), 20);
            int32_t bExp = owSim.inspectUnit(h)->heroExp;
            int32_t bLv = owSim.getHeroLevel(h);
            // Kill gray mob (Lv.10 vs hero Lv.20 -> >=5 levels below) => +0 exp.
            EntityHandle grayMob = owSim.createUnit(7, "unit.test.exp_mob", 14.5f, 12.0f);
            owSim.dealDamage(h, grayMob, 99999.0f);
            WCE_EXPECT_EQ(owSim.getHeroLevel(h), bLv);
            WCE_EXPECT_EQ(owSim.inspectUnit(h)->heroExp, bExp);

            // Kill green mob 2 levels below (Lv.18 vs Lv.20) => 60% of 100 = 60 exp.
            TerrainMap owTer2;
            owTer2.resize(32, 32);
            UnitPlacement mp2; mp2.protoId = "unit.test.exp_mob"; mp2.owner = 7; mp2.x = 12.0f; mp2.y = 12.0f; mp2.startLevel = 18;
            owTer2.unitPlacements().push_back(mp2);
            SimWorld owSim2;
            owSim2.initialize(bakeExpDb(), owTer2, 2811);
            owSim2.startGame();
            EntityHandle h2 = owSim2.spawnHeroClass(1, "warrior", 14.0f, 12.0f);
            owSim2.addHeroExp(h2, 14725);
            WCE_EXPECT_EQ(owSim2.getHeroLevel(h2), 20);
            const int32_t e2Before = owSim2.inspectUnit(h2)->heroExp;
            EntityHandle g2 = kInvalidEntity;
            for (EntityHandle cand : owSim2.allAliveUnits()) {
                auto iv = owSim2.inspectUnit(cand);
                if (iv && !iv->isHero) { g2 = cand; break; }
            }
            WCE_EXPECT_TRUE(g2.valid());
            owSim2.dealDamage(h2, g2, 99999.0f);
            WCE_EXPECT_EQ(owSim2.inspectUnit(h2)->heroExp, e2Before + 60);
        }
    }

    // 29. Monsters Use Abilities: creeps, world elites and bosses cast from their ability book.
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap mTer;
        mTer.resize(32, 32);
        SimWorld mSim;
        WCE_EXPECT_TRUE(mSim.initialize(baked, mTer, 2909));
        mSim.startGame();

        // 29a. Every combat monster has at least one ability; bosses carry a full kit; structures stay empty.
        const auto* bossProto = baked.getUnitById(ProtoId("unit.base.boss_warlord"));
        WCE_EXPECT_TRUE(bossProto && bossProto->abilityList.size() >= 4);
        const auto* meleeProto = baked.getUnitById(ProtoId("unit.base.melee"));
        WCE_EXPECT_TRUE(meleeProto && meleeProto->abilityList.size() >= 1);
        const auto* rangedProto = baked.getUnitById(ProtoId("unit.base.ranged"));
        WCE_EXPECT_TRUE(rangedProto && rangedProto->abilityList.size() >= 1);
        const auto* towerProto = baked.getUnitById(ProtoId("unit.base.tower"));
        WCE_EXPECT_TRUE(towerProto && towerProto->abilityList.empty());

        // 29b. A boss casts its abilities on its own in the open world.
        EntityHandle mHero = mSim.spawnHeroClass(1, "warrior", 16.0f, 16.0f);
        WCE_EXPECT_TRUE(mHero.valid());
        EntityHandle mBoss = mSim.createUnit(2, "unit.base.boss_warlord", 14.5f, 16.0f);
        WCE_EXPECT_TRUE(mBoss.valid());
        for (int t = 0; t < 60; ++t) WCE_EXPECT_TRUE(mSim.stepTick());
        auto bossView = mSim.inspectUnit(mBoss);
        WCE_EXPECT_TRUE(bossView.has_value());
        bool bossCast = false;
        if (bossView) {
            for (const auto& av : bossView->abilities) {
                if (av.cooldownSec > 0.0f) bossCast = true;
            }
        }
        WCE_EXPECT_TRUE(bossCast);
        auto heroView = mSim.inspectUnit(mHero);
        WCE_EXPECT_TRUE(heroView && !heroView->activeBuffs.empty()); // Thunder Clap slow applied

        // 29c. A world elite (guard_leash) outside any dungeon casts its signature self-buff.
        TerrainMap eTer;
        eTer.resize(32, 32);
        SimWorld eSim;
        WCE_EXPECT_TRUE(eSim.initialize(baked, eTer, 2910));
        eSim.startGame();
        EntityHandle eTarget = eSim.createUnit(1, "unit.base.tower", 16.0f, 16.0f);
        EntityHandle eElite = eSim.createUnit(2, "unit.dgn.scarlet_zealot", 17.5f, 16.0f);
        WCE_EXPECT_TRUE(eTarget.valid() && eElite.valid());
        for (int t = 0; t < 60; ++t) WCE_EXPECT_TRUE(eSim.stepTick());
        auto eliteView = eSim.inspectUnit(eElite);
        WCE_EXPECT_TRUE(eliteView.has_value());
        bool eliteCast = false;
        if (eliteView) {
            for (const auto& av : eliteView->abilities) {
                if (av.cooldownSec > 0.0f) eliteCast = true;
            }
        }
        WCE_EXPECT_TRUE(eliteCast);

        // 29d. Lane creeps also cast their ability against their current target.
        TerrainMap cTer;
        cTer.resize(32, 32);
        SimWorld cSim;
        WCE_EXPECT_TRUE(cSim.initialize(baked, cTer, 2911));
        cSim.startGame();
        EntityHandle cTarget = cSim.createUnit(1, "unit.base.tower", 16.0f, 16.0f);
        EntityHandle cCreep = cSim.createUnit(2, "unit.base.melee", 17.2f, 16.0f);
        WCE_EXPECT_TRUE(cTarget.valid() && cCreep.valid());
        for (int t = 0; t < 60; ++t) WCE_EXPECT_TRUE(cSim.stepTick());
        auto creepView = cSim.inspectUnit(cCreep);
        WCE_EXPECT_TRUE(creepView.has_value());
        bool creepCast = false;
        if (creepView) {
            for (const auto& av : creepView->abilities) {
                if (av.cooldownSec > 0.0f) creepCast = true;
            }
        }
        WCE_EXPECT_TRUE(creepCast);
    }

    // 30. Campaign "carry hero level = false" resets a restored hero to Lv.1 and strips
    //     per-level base stats instead of leaving the previous chapter's power spike.
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap hTer;
        hTer.resize(32, 32);
        SimWorld hSim;
        WCE_EXPECT_TRUE(hSim.initialize(baked, hTer, 3001));
        hSim.startGame();
        EntityHandle hero = hSim.spawnHeroClass(1, "warrior", 16.0f, 16.0f);
        WCE_EXPECT_TRUE(hero.valid());
        const int32_t baseLevel = hSim.getHeroLevel(hero);
        hSim.addHeroExp(hero, 50000);
        WCE_EXPECT_TRUE(hSim.getHeroLevel(hero) > baseLevel);
        hSim.resetHeroLevel(hero);
        WCE_EXPECT_EQ(hSim.getHeroLevel(hero), 1);
    }

    // 31. Tech-tree gates: a unit/building/upgrade is locked until its prerequisite building
    //     exists, and the same query drives the command UI.
    {
        ObjectDatabase gateDb;
        std::string gateErr;
        WCE_EXPECT_TRUE(gateDb.loadSchemaFile(schemaDir / "object_schema.json", &gateErr));
        WCE_EXPECT_TRUE(gateDb.loadObjectsFile(schemaDir / "builtin_prototypes.json", true, &gateErr));
        WCE_EXPECT_TRUE(gateDb.loadObjectsFromJson(R"({"objects":[
            {"id":"unit.test.gate.barracks","kind":"unit","base_id":"unit.base.tower","fields":{
                "is_structure":true,"train_units":"unit.test.gate.unit","gold_cost":0,"lumber_cost":0,"build_time":0.1}},
            {"id":"unit.test.gate.unit","kind":"unit","base_id":"unit.base.melee","fields":{
                "requires_buildings":"unit.base.tower","gold_cost":0,"lumber_cost":0,"food_cost":0,"voice_set":"gate"}},
            {"id":"upgrade.test.gate","kind":"upgrade","fields":{
                "max_level":2,"gold_cost":0,"lumber_cost":0,"requires_buildings":"unit.base.tower"}},
            {"id":"upgrade.test.gate2","kind":"upgrade","fields":{
                "max_level":1,"gold_cost":0,"lumber_cost":0,"requires_upgrades":"upgrade.test.gate:2"}}
        ]})", false, &gateErr));
        BakedObjectDB gateBaked = gateDb.bake();
        const auto* gateUnitProto = gateBaked.getUnitById(ProtoId("unit.test.gate.unit"));
        WCE_EXPECT_TRUE(gateUnitProto != nullptr);
        if (gateUnitProto) WCE_EXPECT_EQ(gateUnitProto->voiceSet, std::string("gate"));
        TerrainMap gateTer;
        gateTer.resize(32, 32);
        SimWorld gateSim;
        WCE_EXPECT_TRUE(gateSim.initialize(gateBaked, gateTer, 3101));
        gateSim.startGame();
        EntityHandle gateBarracks = gateSim.createUnit(1, "unit.test.gate.barracks", 10.0f, 10.0f);
        WCE_EXPECT_TRUE(gateBarracks.valid());
        WCE_EXPECT_TRUE(!gateSim.unitRequirementsMet(1, "unit.test.gate.unit"));
        WCE_EXPECT_TRUE(!gateSim.trainUnit(gateBarracks, "unit.test.gate.unit"));
        WCE_EXPECT_TRUE(!gateSim.upgradeRequirementsMet(1, "upgrade.test.gate"));

        EntityHandle gateTower = gateSim.createUnit(1, "unit.base.tower", 13.0f, 10.0f);
        WCE_EXPECT_TRUE(gateTower.valid());
        WCE_EXPECT_TRUE(gateSim.unitRequirementsMet(1, "unit.test.gate.unit"));
        WCE_EXPECT_TRUE(gateSim.trainUnit(gateBarracks, "unit.test.gate.unit"));
        WCE_EXPECT_TRUE(gateSim.upgradeRequirementsMet(1, "upgrade.test.gate"));
        WCE_EXPECT_TRUE(gateSim.researchUpgrade(1, "upgrade.test.gate"));
        WCE_EXPECT_TRUE(!gateSim.upgradeRequirementsMet(1, "upgrade.test.gate2"));
        WCE_EXPECT_TRUE(gateSim.researchUpgrade(1, "upgrade.test.gate"));
        WCE_EXPECT_TRUE(gateSim.upgradeRequirementsMet(1, "upgrade.test.gate2"));
    }

    // 32. WoW AoE Scaling Rules: area damage gets 1/3 of the AP/SP coefficient (single target keeps
    //     the full 0.35 AP / 0.85 SP), and total area damage is soft-capped at 10 targets.
    {
        ObjectDatabase aoeDb = demo.objectDb;
        WCE_EXPECT_TRUE(aoeDb.createDerived("item.test.aoe_trinket", "item.base.sword_1h") != nullptr);
        WCE_EXPECT_TRUE(aoeDb.setField("item.test.aoe_trinket", "equip_slot", std::string("accessory")));
        WCE_EXPECT_TRUE(aoeDb.setField("item.test.aoe_trinket", "weapon_handedness", std::string("none")));
        WCE_EXPECT_TRUE(aoeDb.setField("item.test.aoe_trinket", "weapon_min_dmg", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("item.test.aoe_trinket", "weapon_max_dmg", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("item.test.aoe_trinket", "weapon_attack_speed", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("item.test.aoe_trinket", "bonus_damage", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("item.test.aoe_trinket", "bonus_str", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("item.test.aoe_trinket", "bonus_attack_power", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("item.test.aoe_trinket", "bonus_spell_damage", 80.0));
        WCE_EXPECT_TRUE(aoeDb.setField("item.test.aoe_trinket", "bonus_crit", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("item.test.aoe_trinket", "bonus_hit", 0.0));
        WCE_EXPECT_TRUE(aoeDb.createDerived("unit.test.aoe_dummy", "unit.base.melee") != nullptr);
        WCE_EXPECT_TRUE(aoeDb.setField("unit.test.aoe_dummy", "max_hp", 50000.0));
        WCE_EXPECT_TRUE(aoeDb.setField("unit.test.aoe_dummy", "magic_resist", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("unit.test.aoe_dummy", "hp_regen", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("unit.test.aoe_dummy", "base_sta", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("unit.test.aoe_dummy", "base_spi", 0.0));
        WCE_EXPECT_TRUE(aoeDb.createDerived("unit.test.aoe_caster", "unit.base.hero") != nullptr);
        WCE_EXPECT_TRUE(aoeDb.setField("unit.test.aoe_caster", "crit_chance", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("unit.test.aoe_caster", "base_agi", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("unit.test.aoe_caster", "base_int", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("unit.test.aoe_caster", "base_spi", 0.0));
        WCE_EXPECT_TRUE(aoeDb.setField("unit.test.aoe_caster", "dodge_chance", 0.0));

        TerrainMap aoeTer;
        aoeTer.resize(40, 40);
        SimWorld aoeSim;
        WCE_EXPECT_TRUE(aoeSim.initialize(aoeDb.bake(), aoeTer, 3201));
        aoeSim.startGame();

        EntityHandle caster = aoeSim.createUnit(1, "unit.test.aoe_caster", 10.0f, 8.0f);
        EntityHandle dA = aoeSim.createUnit(2, "unit.test.aoe_dummy", 10.0f, 12.0f);
        EntityHandle dB = aoeSim.createUnit(2, "unit.test.aoe_dummy", 10.0f, 18.0f);
        WCE_EXPECT_TRUE(aoeSim.stepTick());

        // (a) Baseline without the +80 SP trinket
        float hA0 = aoeSim.getUnitHP(dA);
        aoeSim.castAbilityAtPoint(caster, "ability.base.frost_nova", 10.0f, 12.0f, 1);
        float aoeBase = hA0 - aoeSim.getUnitHP(dA);
        WCE_EXPECT_TRUE(aoeBase > 0.0f);

        float hB0 = aoeSim.getUnitHP(dB);
        aoeSim.castAbilityAtPoint(caster, "ability.base.shadow_bolt", 10.0f, 18.0f, 1);
        for (int t = 0; t < 90; ++t) WCE_EXPECT_TRUE(aoeSim.stepTick());
        float stBase = hB0 - aoeSim.getUnitHP(dB);
        WCE_EXPECT_TRUE(stBase > 0.0f);

        // (b) WoW 10-target soft cap: 20 dummies inside Frost Nova take 10/20 = half damage each.
        std::vector<EntityHandle> crowd;
        for (int row = 0; row < 4; ++row) {
            for (int col = 0; col < 5; ++col) {
                crowd.push_back(aoeSim.createUnit(2, "unit.test.aoe_dummy",
                                                  26.0f + (static_cast<float>(col) - 2.0f) * 0.7f,
                                                  20.0f + (static_cast<float>(row) - 1.5f) * 0.7f));
            }
        }
        WCE_EXPECT_TRUE(aoeSim.stepTick());
        std::vector<float> crowdHp0;
        for (EntityHandle ch : crowd) crowdHp0.push_back(aoeSim.getUnitHP(ch));
        aoeSim.castAbilityAtPoint(caster, "ability.base.frost_nova", 26.0f, 20.0f, 1);
        float crowdTotal = 0.0f;
        for (std::size_t i = 0; i < crowd.size(); ++i) crowdTotal += crowdHp0[i] - aoeSim.getUnitHP(crowd[i]);
        WCE_EXPECT_NEAR(crowdTotal, aoeBase * 10.0f, aoeBase * 0.5f);

        // (c) +80 SP: AoE gets 1/3 of the coefficient (+22.7), single target keeps the full 0.85 (+68).
        WCE_EXPECT_TRUE(aoeSim.equipItemDirect(caster, "item.test.aoe_trinket"));
        EntityHandle dC = aoeSim.createUnit(2, "unit.test.aoe_dummy", 10.0f, 32.0f);
        EntityHandle dD = aoeSim.createUnit(2, "unit.test.aoe_dummy", 10.0f, 36.0f);
        WCE_EXPECT_TRUE(aoeSim.stepTick());
        float hC0 = aoeSim.getUnitHP(dC);
        aoeSim.castAbilityAtPoint(caster, "ability.base.frost_nova", 10.0f, 32.0f, 1);
        float aoeBoosted = hC0 - aoeSim.getUnitHP(dC);
        float hD0 = aoeSim.getUnitHP(dD);
        aoeSim.castAbilityAtPoint(caster, "ability.base.shadow_bolt", 10.0f, 36.0f, 1);
        for (int t = 0; t < 90; ++t) WCE_EXPECT_TRUE(aoeSim.stepTick());
        float stBoosted = hD0 - aoeSim.getUnitHP(dD);

        // Magic damage on the medium-armor dummy is scaled by 0.90 (armor type) * 0.95 (school resist) = 0.855.
        constexpr float kMitigation = 0.90f * 0.95f;
        WCE_EXPECT_NEAR(aoeBoosted - aoeBase, 80.0f * 0.85f / 3.0f * kMitigation, 2.0f);
        WCE_EXPECT_NEAR(stBoosted - stBase, 80.0f * 0.85f * kMitigation, 2.0f);
        WCE_EXPECT_TRUE(stBoosted - stBase > (aoeBoosted - aoeBase) * 2.5f);
    }

    // 28. Audit defect regressions:
    //   28a. Ring2-only save/load & carried-items slot swap (no wiped slot, no empty ghost optional, enchant preserved)
    //   28b. Periodic 1.0s DoT tick accuracy (no 1/30s 1-dmg floor amplification), threat & kill attribution to caster
    //   28c. MovementType (Ground / Amphibious / Air) v23 binary roundtrip + Water/AirOnly/Cliff pathfinding & movement
    {
        ObjectDatabase regDb;
        WCE_EXPECT_TRUE(regDb.loadSchemaFile(schemaDir / "object_schema.json"));
        WCE_EXPECT_TRUE(regDb.loadObjectsFile(schemaDir / "builtin_prototypes.json", true));
        WCE_EXPECT_TRUE(regDb.loadObjectsFile(schemaDir / "class_prototypes.json", true));
        WCE_EXPECT_TRUE(regDb.loadObjectsFile(schemaDir / "wow_content_pack.json", true));

        // 28b custom 5 DPS DoT buff & zero-regen test dummy
        WCE_EXPECT_TRUE(regDb.createDerived("buff.test.low_dot", "buff.base.poison") != nullptr);
        WCE_EXPECT_TRUE(regDb.setField("buff.test.low_dot", "dot_per_sec", 5.0));
        WCE_EXPECT_TRUE(regDb.setField("buff.test.low_dot", "duration", 2.0));
        WCE_EXPECT_TRUE(regDb.setField("buff.test.low_dot", "move_speed_pct", 0.0));
        WCE_EXPECT_TRUE(regDb.createDerived("unit.test.dot_target", "unit.base.melee") != nullptr);
        WCE_EXPECT_TRUE(regDb.setField("unit.test.dot_target", "max_hp", 1000.0));
        WCE_EXPECT_TRUE(regDb.setField("unit.test.dot_target", "hp_regen", 0.0));
        WCE_EXPECT_TRUE(regDb.setField("unit.test.dot_target", "base_sta", 0.0));
        WCE_EXPECT_TRUE(regDb.setField("unit.test.dot_target", "base_spi", 0.0));
        WCE_EXPECT_TRUE(regDb.setField("unit.test.dot_target", "magic_resist", 0.0));
        WCE_EXPECT_TRUE(regDb.setField("unit.test.dot_target", "bounty_gold", 42));
        WCE_EXPECT_TRUE(regDb.setField("unit.test.dot_target", "bounty_exp", 60));
        WCE_EXPECT_TRUE(regDb.setField("unit.test.dot_target", "ai_profile", std::string("guard_leash")));

        // 28c custom amphibious & air units
        WCE_EXPECT_TRUE(regDb.createDerived("unit.test.amphibious", "unit.base.melee") != nullptr);
        WCE_EXPECT_TRUE(regDb.setField("unit.test.amphibious", "movement_type", std::string("amphibious")));
        WCE_EXPECT_TRUE(regDb.setField("unit.test.amphibious", "move_speed", 6.0));
        WCE_EXPECT_TRUE(regDb.createDerived("unit.test.flyer", "unit.base.melee") != nullptr);
        WCE_EXPECT_TRUE(regDb.setField("unit.test.flyer", "movement_type", std::string("air")));
        WCE_EXPECT_TRUE(regDb.setField("unit.test.flyer", "move_speed", 6.0));

        BakedObjectDB regBaked = regDb.bake();
        auto regBin = regBaked.serializeBinary();
        BakedObjectDB regRound;
        WCE_EXPECT_TRUE(regRound.deserializeBinary(regBin));
        const auto* ampProto = regRound.getUnitById(ProtoId("unit.test.amphibious"));
        const auto* airProto = regRound.getUnitById(ProtoId("unit.test.flyer"));
        WCE_EXPECT_TRUE(ampProto != nullptr && ampProto->movementType == MovementType::Amphibious);
        WCE_EXPECT_TRUE(airProto != nullptr && airProto->movementType == MovementType::Air);

        // 28a. Ring2-only save/load & loadCarriedItemsJson
        {
            TerrainMap ter;
            ter.resize(24, 24);
            SimWorld sim;
            WCE_EXPECT_TRUE(sim.initialize(regRound, ter, 2801));
            sim.startGame();
            EntityHandle hero = sim.spawnHeroClass(1, "mage", 10.0f, 10.0f);
            WCE_EXPECT_TRUE(sim.setHeroLevel(hero, 60));
            WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.base.frostwolf_ring"));  // Ring1
            WCE_EXPECT_TRUE(sim.equipItemDirect(hero, "item.equip.arcane_signet"));  // Ring2
            WCE_EXPECT_TRUE(sim.unequipSlot(hero, static_cast<int32_t>(EquipSlot::Ring1)));
            // Find an armor enchant applicable to Ring2 to verify slot restoration
            std::string armorEnchantId;
            for (const auto& en : regRound.enchants()) {
                if (en.allowsEquipSlot(static_cast<int32_t>(EquipSlot::Ring2))) { armorEnchantId = en.idStr; break; }
            }
            if (!armorEnchantId.empty()) {
                WCE_EXPECT_TRUE(sim.enchantEquipSlot(hero, static_cast<int32_t>(EquipSlot::Ring2), armorEnchantId));
            }
            std::string saveJson = sim.saveRpgStateJson(1);

            SimWorld reloadSim;
            WCE_EXPECT_TRUE(reloadSim.initialize(regRound, ter, 2802));
            reloadSim.startGame();
            WCE_EXPECT_TRUE(reloadSim.loadRpgStateJson(saveJson, 1));
            EntityHandle loadedHero = kInvalidEntity;
            for (EntityHandle uh : reloadSim.allAliveUnits()) {
                auto iv = reloadSim.inspectUnit(uh);
                if (iv && iv->isHero && iv->owner == 1) { loadedHero = uh; break; }
            }
            WCE_EXPECT_TRUE(loadedHero.valid());
            auto vLoaded = reloadSim.inspectUnit(loadedHero);
            WCE_EXPECT_TRUE(vLoaded.has_value());
            WCE_EXPECT_TRUE(!vLoaded->equipment[static_cast<int>(EquipSlot::Ring1)].occupied);
            WCE_EXPECT_TRUE(vLoaded->equipment[static_cast<int>(EquipSlot::Ring2)].occupied);
            WCE_EXPECT_EQ(vLoaded->equipment[static_cast<int>(EquipSlot::Ring2)].itemId, std::string("item.equip.arcane_signet"));
            if (!armorEnchantId.empty()) {
                WCE_EXPECT_EQ(vLoaded->equipment[static_cast<int>(EquipSlot::Ring2)].enchantId, armorEnchantId);
            }

            // Also verify loadCarriedItemsJson swaps cleanly without leaving an empty Ring1 ghost optional
            SimWorld carrySim;
            WCE_EXPECT_TRUE(carrySim.initialize(regRound, ter, 2803));
            carrySim.startGame();
            EntityHandle freshHero = carrySim.spawnHeroClass(1, "priest", 10.0f, 10.0f);
            WCE_EXPECT_TRUE(carrySim.loadCarriedItemsJson(saveJson, freshHero));
            auto vCarry = carrySim.inspectUnit(freshHero);
            WCE_EXPECT_TRUE(vCarry.has_value());
            WCE_EXPECT_TRUE(!vCarry->equipment[static_cast<int>(EquipSlot::Ring1)].occupied);
            WCE_EXPECT_TRUE(vCarry->equipment[static_cast<int>(EquipSlot::Ring2)].occupied);
            WCE_EXPECT_EQ(vCarry->equipment[static_cast<int>(EquipSlot::Ring2)].itemId, std::string("item.equip.arcane_signet"));
        }

        // 28b. Periodic 1.0s DoT accuracy + threat + kill attribution
        {
            TerrainMap ter;
            ter.resize(32, 32);
            SimWorld sim;
            WCE_EXPECT_TRUE(sim.initialize(regRound, ter, 2804));
            sim.startGame();
            EntityHandle caster = sim.spawnHeroClass(1, "warlock", 6.0f, 16.0f);
            EntityHandle victim = sim.createUnit(2, "unit.test.dot_target", 22.0f, 16.0f);
            sim.setUnitSchoolResist(victim, DamageSchool::Nature, 0.0f);
            sim.setUnitSchoolResist(victim, DamageSchool::Fire, 0.0f);
            sim.addBuffFromSource(caster, victim, "buff.test.low_dot", 2.0f);

            const float hp0 = sim.getUnitHP(victim);
            for (int t = 0; t < 15; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_NEAR(sim.getUnitHP(victim), hp0, 0.01f); // No premature per-tick floor damage!

            for (int t = 0; t < 15; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            const float dmg1s = hp0 - sim.getUnitHP(victim);
            WCE_EXPECT_TRUE(dmg1s > 3.0f && dmg1s < 6.0f); // ~4.5 damage (5 DPS * 0.90 armor type), NOT 30 DPS!
            for (int t = 0; t < 8; ++t) WCE_EXPECT_TRUE(sim.stepTick()); // allow AI thinkCooldownTicks (6 ticks) to fire
            const std::string aiSt = sim.getUnitAIState(victim);
            WCE_EXPECT_TRUE(aiSt == "Chase" || aiSt == "Combat"); // Caster attributed threat!

            // DoT kill grants gold & EXP to caster's owner
            const int32_t goldBefore = sim.getGold(1);
            const int32_t expBefore = sim.inspectUnit(caster)->heroExp;
            sim.setUnitHP(victim, 2.5f);
            for (int t = 0; t < 32; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_TRUE(!sim.isUnitAlive(victim));
            WCE_EXPECT_TRUE(sim.getGold(1) >= goldBefore + 42);
            WCE_EXPECT_TRUE(sim.inspectUnit(caster)->heroExp > expBefore || sim.getHeroLevel(caster) > 1);
        }

        // 28c. MovementType runtime pathfinding across Water & AirOnly barriers
        {
            TerrainMap ter;
            ter.resize(24, 24);
            // Full vertical Water river at x = 10..11, and AirOnly chasm at x = 15..16
            for (int y = 0; y < 24; ++y) {
                ter.setPathingAt(10, y, PathingFlags::Water);
                ter.setPathingAt(11, y, PathingFlags::Water);
                ter.setPathingAt(15, y, PathingFlags::AirOnly);
                ter.setPathingAt(16, y, PathingFlags::AirOnly);
            }
            SimWorld sim;
            WCE_EXPECT_TRUE(sim.initialize(regRound, ter, 2805));
            sim.startGame();

            EntityHandle grd = sim.createUnit(1, "unit.base.melee", 6.5f, 8.5f);
            EntityHandle amp = sim.createUnit(1, "unit.test.amphibious", 6.5f, 12.5f);
            EntityHandle air = sim.createUnit(1, "unit.test.flyer", 6.5f, 16.5f);

            // Ground cannot cross Water (x=10..11); Amphibious crosses Water to x=13.5; Air crosses both to x=20.5
            sim.orderMoveTo(grd, 13.5f, 8.5f);
            sim.orderMoveTo(amp, 13.5f, 12.5f);
            sim.orderMoveTo(air, 20.5f, 16.5f);
            for (int t = 0; t < 95; ++t) WCE_EXPECT_TRUE(sim.stepTick());

            float gx = 0.0f, gy = 0.0f, ax = 0.0f, ay = 0.0f, fx = 0.0f, fy = 0.0f;
            WCE_EXPECT_TRUE(sim.getUnitPos(grd, gx, gy));
            WCE_EXPECT_TRUE(sim.getUnitPos(amp, ax, ay));
            WCE_EXPECT_TRUE(sim.getUnitPos(air, fx, fy));
            WCE_EXPECT_TRUE(gx < 10.2f);  // Ground stopped before Water barrier
            WCE_EXPECT_TRUE(ax > 12.2f);  // Amphibious crossed Water barrier
            WCE_EXPECT_TRUE(fx > 18.5f);  // Air flew across both Water & AirOnly barriers

            // Amphibious cannot cross AirOnly chasm (x=15..16)
            sim.orderMoveTo(amp, 20.5f, 12.5f);
            for (int t = 0; t < 60; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_TRUE(sim.getUnitPos(amp, ax, ay));
            WCE_EXPECT_TRUE(ax < 15.2f);
        }
    }

    // 29. P0 WoW Combat Mechanics:
    //   29a. Global Cooldown (1.5s / 1.0s Energy), Off-GCD bypass & 300ms Spell Queue buffer
    //   29b. Active Interrupt (including on Boss!), School Lockout & Spell Pushback (direct vs DoT, interruptible vs non-interruptible)
    //   29c. Complete Single-Roll Melee Attack Table (Miss/Dodge/Parry/Glancing/Block/Crit/Crushing/Hit) & Back-Attack bypass
    //   29d. Threat OT Hysteresis (110% melee / 130% ranged), Healing Threat & ReturnLeash Evade Invulnerability
    {
        ObjectDatabase cDb;
        WCE_EXPECT_TRUE(cDb.loadSchemaFile(schemaDir / "object_schema.json"));
        WCE_EXPECT_TRUE(cDb.loadObjectsFile(schemaDir / "builtin_prototypes.json", true));
        WCE_EXPECT_TRUE(cDb.loadObjectsFile(schemaDir / "class_prototypes.json", true));
        WCE_EXPECT_TRUE(cDb.loadObjectsFile(schemaDir / "wow_content_pack.json", true));

        // Custom interrupt ability (off-GCD, 4.5s lockout) + interruptible/non-interruptible casted Fire & Frost spells
        WCE_EXPECT_TRUE(cDb.createDerived("ability.test.kick", "ability.base.frost_nova") != nullptr);
        WCE_EXPECT_TRUE(cDb.setField("ability.test.kick", "spell_effect", std::string("interrupt")));
        WCE_EXPECT_TRUE(cDb.setField("ability.test.kick", "damage_school", std::string("physical")));
        WCE_EXPECT_TRUE(cDb.setField("ability.test.kick", "triggers_gcd", false));
        WCE_EXPECT_TRUE(cDb.setField("ability.test.kick", "lockout_sec", 4.5));
        WCE_EXPECT_TRUE(cDb.setField("ability.test.kick", "cast_time", 0.0));
        WCE_EXPECT_TRUE(cDb.setField("ability.test.kick", "damage", std::vector<double>{0.0, 0.0}));
        WCE_EXPECT_TRUE(cDb.setField("ability.test.kick", "mana_cost", std::vector<double>{0.0, 0.0}));

        WCE_EXPECT_TRUE(cDb.createDerived("ability.test.fire_cast", "ability.base.frost_nova") != nullptr);
        WCE_EXPECT_TRUE(cDb.setField("ability.test.fire_cast", "damage_school", std::string("fire")));
        WCE_EXPECT_TRUE(cDb.setField("ability.test.fire_cast", "cast_time", 2.0));
        WCE_EXPECT_TRUE(cDb.setField("ability.test.fire_cast", "interruptible", true));
        WCE_EXPECT_TRUE(cDb.setField("ability.test.fire_cast", "mana_cost", std::vector<double>{0.0, 0.0}));

        WCE_EXPECT_TRUE(cDb.createDerived("ability.test.uninterruptible_cast", "ability.test.fire_cast") != nullptr);
        WCE_EXPECT_TRUE(cDb.setField("ability.test.uninterruptible_cast", "interruptible", false));

        WCE_EXPECT_TRUE(cDb.createDerived("ability.test.frost_instant", "ability.base.frost_nova") != nullptr);
        WCE_EXPECT_TRUE(cDb.setField("ability.test.frost_instant", "damage_school", std::string("frost")));
        WCE_EXPECT_TRUE(cDb.setField("ability.test.frost_instant", "cast_time", 0.0));
        WCE_EXPECT_TRUE(cDb.setField("ability.test.frost_instant", "mana_cost", std::vector<double>{0.0, 0.0}));

        WCE_EXPECT_TRUE(cDb.createDerived("unit.test.back_dummy", "unit.base.melee") != nullptr);
        WCE_EXPECT_TRUE(cDb.setField("unit.test.back_dummy", "max_hp", 20000.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.back_dummy", "dodge_chance", 0.70));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.back_dummy", "hp_regen", 0.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.back_dummy", "base_sta", 0.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.back_dummy", "base_spi", 0.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.back_dummy", "attack_damage", 0.0));

        WCE_EXPECT_TRUE(cDb.createDerived("unit.test.cast_boss", "unit.base.boss_warlord") != nullptr);
        WCE_EXPECT_TRUE(cDb.setField("unit.test.cast_boss", "max_hp", 50000.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.cast_boss", "attack_damage", 0.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.cast_boss", "ability_list", std::string("")));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.cast_boss", "default_ability", std::string("")));

        // High-HP normal-rank stationary dummy for deterministic skill visual tier tests (no boss phases / boss spell resist).
        WCE_EXPECT_TRUE(cDb.createDerived("unit.test.visual_dummy", "unit.base.melee") != nullptr);
        WCE_EXPECT_TRUE(cDb.setField("unit.test.visual_dummy", "max_hp", 50000.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.visual_dummy", "attack_damage", 0.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.visual_dummy", "move_speed", 0.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.visual_dummy", "unit_level", int64_t{1}));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.visual_dummy", "unit_rank", std::string("normal")));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.visual_dummy", "ai_profile", std::string("player_controlled")));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.visual_dummy", "ability_list", std::string("")));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.visual_dummy", "default_ability", std::string("")));

        WCE_EXPECT_TRUE(cDb.createDerived("unit.test.ot_guard", "unit.base.melee") != nullptr);
        WCE_EXPECT_TRUE(cDb.setField("unit.test.ot_guard", "max_hp", 50000.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.ot_guard", "attack_damage", 0.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.ot_guard", "ai_profile", std::string("guard_leash")));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.ot_guard", "leash_range", 10.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.ot_guard", "ability_list", std::string("")));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.ot_guard", "default_ability", std::string("")));

        WCE_EXPECT_TRUE(cDb.createDerived("unit.test.ot_actor", "unit.base.melee") != nullptr);
        WCE_EXPECT_TRUE(cDb.setField("unit.test.ot_actor", "max_hp", 10000.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.ot_actor", "attack_damage", 0.0));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.ot_actor", "ability_list", std::string("")));
        WCE_EXPECT_TRUE(cDb.setField("unit.test.ot_actor", "default_ability", std::string("")));

        BakedObjectDB cBaked = cDb.bake();
        auto cBin = cBaked.serializeBinary();
        BakedObjectDB cRound;
        WCE_EXPECT_TRUE(cRound.deserializeBinary(cBin));
        const auto* kickProto = cRound.getAbilityById(ProtoId("ability.test.kick"));
        const auto* unintProto = cRound.getAbilityById(ProtoId("ability.test.uninterruptible_cast"));
        WCE_EXPECT_TRUE(kickProto != nullptr && !kickProto->triggersGcd && kickProto->lockoutSec > 4.4f);
        WCE_EXPECT_TRUE(unintProto != nullptr && !unintProto->interruptible);

        // 29a. GCD (1.5s / 1.0s Energy) + Off-GCD bypass + 300ms Spell Queue buffer
        {
            TerrainMap ter;
            ter.resize(32, 32);
            SimWorld sim;
            WCE_EXPECT_TRUE(sim.initialize(cRound, ter, 2901));
            sim.startGame();

            EntityHandle war = sim.spawnHeroClass(1, "warrior", 10.0f, 10.0f);
            EntityHandle tgt = sim.createUnit(2, "unit.test.back_dummy", 12.0f, 10.0f);
            // Strip starter Gorehowl + Fiery (+14% melee haste) to verify clean 0%-haste 1.5s GCD baseline.
            WCE_EXPECT_TRUE(sim.unequipSlot(war, static_cast<int32_t>(EquipSlot::MainHand)));
            sim.addUnitResource(war, 100.0f);
            sim.stepTick();

            // Cast slot 1 (Mortal Strike, triggers 1.5s = 45 ticks GCD)
            WCE_EXPECT_TRUE(sim.castAbilitySlot(war, 1, 12.0f, 10.0f));
            WCE_EXPECT_NEAR(sim.getGcdRemainSec(war), 1.5f, 0.05f);
            // Another on-GCD slot (slot 2 Thunder Clap) immediately blocked without triggering CD or queue (>300ms remaining)
            WCE_EXPECT_TRUE(!sim.castAbilitySlot(war, 2, 12.0f, 10.0f));
            WCE_EXPECT_EQ(sim.inspectUnit(war)->queuedSlotIndex, -1);
            // Off-GCD ability (slot 5 Shield Wall) succeeds immediately during active GCD!
            WCE_EXPECT_TRUE(sim.castAbilitySlot(war, 5, 10.0f, 10.0f));

            // Advance 39 ticks -> 6 ticks (0.2s <= 0.3s queue window) left on GCD
            for (int t = 0; t < 39; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_TRUE(sim.getGcdRemainSec(war) > 0.1f && sim.getGcdRemainSec(war) <= 0.3f);
            // Press slot 2 inside 300ms queue window -> queued, not yet cast
            sim.addUnitResource(war, 100.0f);
            WCE_EXPECT_TRUE(!sim.castAbilitySlot(war, 2, 12.0f, 10.0f));
            WCE_EXPECT_EQ(sim.inspectUnit(war)->queuedSlotIndex, 2);
            // Advance 7 ticks -> queued slot 2 fires automatically on exact GCD expiry!
            for (int t = 0; t < 7; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            auto wvAfter = sim.inspectUnit(war);
            WCE_EXPECT_EQ(wvAfter->queuedSlotIndex, -1);
            WCE_EXPECT_TRUE(wvAfter->abilities[2].cooldownSec > 1.0f);
            WCE_EXPECT_TRUE(wvAfter->gcdRemainSec > 1.0f);
            (void)tgt;
        }

        // 29a-2. Spell Queue preserves targetUnit EntityHandle across movement & cancels if target dies
        {
            TerrainMap ter;
            ter.resize(32, 32);
            SimWorld sim;
            WCE_EXPECT_TRUE(sim.initialize(cRound, ter, 29011));
            sim.startGame();

            EntityHandle mage = sim.spawnHeroClass(1, "mage", 10.0f, 10.0f);
            // Strip starter Mage Staff + Frostbrand (+17% spell haste) for exact 1.5s GCD queue-window timing.
            WCE_EXPECT_TRUE(sim.unequipSlot(mage, static_cast<int32_t>(EquipSlot::MainHand)));
            EntityHandle mobA = sim.createUnit(2, "unit.test.back_dummy", 15.0f, 10.0f);
            EntityHandle mobB = sim.createUnit(2, "unit.test.back_dummy", 18.2f, 10.0f);
            sim.setUnitHold(mage, true);
            sim.setUnitHold(mobA, true);
            sim.setUnitHold(mobB, true);
            sim.stepTick();

            auto hpOf = [&](EntityHandle h) -> float {
                auto iv = sim.inspectUnit(h);
                return iv ? iv->hp : -1.0f;
            };

            // Explicit target cast selects mobB even when targetPos sits directly on mobA (>3m away from mobB)
            SimCommand cmdCastB;
            cmdCastB.tick = sim.currentTick();
            cmdCastB.kind = SimCommandKind::CastAbilitySlot;
            cmdCastB.units = {mage, mobB};
            cmdCastB.slotIndex = 0; // Frostbolt (unit_enemy, cast_range 11.0, cast_time 0.75s, CD 3.5s)
            cmdCastB.targetPos = {15.0f, 10.0f};
            sim.enqueueCommand(cmdCastB);
            const float hpABefore = hpOf(mobA);
            const float hpBBefore = hpOf(mobB);
            for (int t = 0; t < 45; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_NEAR(hpOf(mobA), hpABefore, 0.5f);
            WCE_EXPECT_TRUE(hpOf(mobB) < hpBBefore - 1.0f);

            // Wait for Frostbolt 3.5s CD to finish, then trigger a 1.5s GCD via slot 1 (Blizzard far away)
            for (int t = 0; t < 80; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            sim.addUnitResource(mage, 200.0f);
            WCE_EXPECT_TRUE(sim.castAbilitySlot(mage, 1, 5.0f, 10.0f));
            for (int t = 0; t < 39; ++t) WCE_EXPECT_TRUE(sim.stepTick()); // ~6 ticks left on GCD (<= 9 tick window)
            WCE_EXPECT_TRUE(!sim.castAbilitySlotOnTarget(mage, 0, mobA, 15.0f, 10.0f));
            WCE_EXPECT_EQ(sim.inspectUnit(mage)->queuedSlotIndex, 0);

            // Move mobA 4.5m away (far beyond 2m click radius, still inside Frostbolt 11m castRange)
            sim.setUnitPosition(mobA, {19.5f, 10.0f});
            const float hpABeforeQueue = hpOf(mobA);
            for (int t = 0; t < 55; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_EQ(sim.inspectUnit(mage)->queuedSlotIndex, -1);
            WCE_EXPECT_TRUE(hpOf(mobA) < hpABeforeQueue - 1.0f);

            // Queue Frostbolt on mobA again, then kill mobA before GCD expires -> queue cancels cleanly without firing!
            for (int t = 0; t < 160; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            sim.addUnitResource(mage, 200.0f);
            WCE_EXPECT_TRUE(sim.castAbilitySlot(mage, 1, 5.0f, 10.0f));
            for (int t = 0; t < 39; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_TRUE(!sim.castAbilitySlotOnTarget(mage, 0, mobA, 19.5f, 10.0f));
            WCE_EXPECT_EQ(sim.inspectUnit(mage)->queuedSlotIndex, 0);
            sim.killUnit(mobA);
            const float manaBeforeFlush = sim.getUnitMana(mage);
            for (int t = 0; t < 10; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_EQ(sim.inspectUnit(mage)->queuedSlotIndex, -1);
            WCE_EXPECT_TRUE(!sim.inspectUnit(mage)->isCasting);
            WCE_EXPECT_TRUE(sim.getUnitMana(mage) >= manaBeforeFlush - 0.1f);
        }

        // 29b. Active Interrupt on Boss + School Lockout + Spell Pushback
        {
            TerrainMap ter;
            ter.resize(32, 32);
            SimWorld sim;
            WCE_EXPECT_TRUE(sim.initialize(cRound, ter, 2902));
            sim.startGame();

            EntityHandle hero = sim.spawnHeroClass(1, "mage", 10.0f, 16.0f);
            EntityHandle boss = sim.createUnit(2, "unit.test.cast_boss", 13.0f, 16.0f);
            sim.setUnitHold(hero, true);
            WCE_EXPECT_TRUE(sim.learnAdditionalAbility(hero, "ability.test.kick"));
            sim.stepTick();

            // Boss begins 2.0s interruptible Fire cast -> RenderSnapshot emits Boss ground AoE telegraph!
            sim.castAbilityAtPoint(boss, "ability.test.fire_cast", 10.0f, 16.0f, 1);
            auto bvCast = sim.inspectUnit(boss);
            WCE_EXPECT_TRUE(bvCast && bvCast->isCasting && bvCast->castInterruptible);
            WCE_EXPECT_TRUE(bvCast->castSchool == DamageSchool::Fire);
            const auto snapTg0 = sim.buildSnapshotNow();
            WCE_EXPECT_EQ(snapTg0.castTelegraphs.size(), static_cast<std::size_t>(1));
            WCE_EXPECT_TRUE(snapTg0.castTelegraphs[0].isBoss && snapTg0.castTelegraphs[0].interruptible);
            WCE_EXPECT_NEAR(snapTg0.castTelegraphs[0].pos.x, 10.0f, 0.1f);
            WCE_EXPECT_TRUE(snapTg0.castTelegraphs[0].radius >= 1.5f);

            // Direct hit causes 0.5s Spell Pushback (capped at 2 pushbacks), DoT does NOT push back
            for (int t = 0; t < 20; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            const auto snapTgMid = sim.buildSnapshotNow();
            WCE_EXPECT_EQ(snapTgMid.castTelegraphs.size(), static_cast<std::size_t>(1));
            WCE_EXPECT_TRUE(snapTgMid.castTelegraphs[0].progress > snapTg0.castTelegraphs[0].progress + 0.1f);
            const float elapsedBeforePb = sim.inspectUnit(boss)->castElapsedSec;
            sim.dealDamageEx(hero, boss, 20.0f, DamageType::Normal, false, DamageSchool::Physical, false, false);
            const float elapsedAfterPb = sim.inspectUnit(boss)->castElapsedSec;
            WCE_EXPECT_TRUE(elapsedAfterPb < elapsedBeforePb - 0.35f);
            sim.dealDamageEx(hero, boss, 20.0f, DamageType::Magic, false, DamageSchool::Fire, false, true); // DoT: no pushback
            WCE_EXPECT_NEAR(sim.inspectUnit(boss)->castElapsedSec, elapsedAfterPb, 0.05f);

            // Hero kicks Boss -> Boss cast interrupted DESPITE Boss CC immunity, Fire locked 4.5s, telegraph cleared!
            sim.castAbilityAtPoint(hero, "ability.test.kick", 13.0f, 16.0f, 1);
            WCE_EXPECT_TRUE(!sim.inspectUnit(boss)->isCasting);
            WCE_EXPECT_TRUE(sim.buildSnapshotNow().castTelegraphs.empty());
            WCE_EXPECT_TRUE(sim.getSchoolLockoutSec(boss, DamageSchool::Fire) >= 4.4f);
            WCE_EXPECT_NEAR(sim.getSchoolLockoutSec(boss, DamageSchool::Frost), 0.0f, 0.01f);

            // Boss tries to re-cast Fire while locked -> blocked!
            sim.castAbilityAtPoint(boss, "ability.test.fire_cast", 10.0f, 16.0f, 1);
            WCE_EXPECT_TRUE(!sim.inspectUnit(boss)->isCasting);

            // Frost cast works while Fire is locked
            const float heroHpPreFrost = sim.getUnitHP(hero);
            sim.castAbilityAtPoint(boss, "ability.test.frost_instant", 10.0f, 16.0f, 1);
            WCE_EXPECT_TRUE(sim.getUnitHP(hero) < heroHpPreFrost);

            // Wait out 4.5s lockout (136 ticks), then test non-interruptible cast cannot be kicked
            for (int t = 0; t < 138; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_NEAR(sim.getSchoolLockoutSec(boss, DamageSchool::Fire), 0.0f, 0.01f);
            sim.castAbilityAtPoint(boss, "ability.test.uninterruptible_cast", 10.0f, 16.0f, 1);
            WCE_EXPECT_TRUE(sim.inspectUnit(boss)->isCasting && !sim.inspectUnit(boss)->castInterruptible);
            WCE_EXPECT_TRUE(!sim.interruptUnitCast(hero, boss, 4.0f));
            WCE_EXPECT_TRUE(sim.inspectUnit(boss)->isCasting);

            // 29b-2. Melee Crit Hit Flash & Directional Impact Spark Burst (decays cleanly to 0)
            const Vec2 bossPosPreHit = sim.inspectUnit(boss)->pos;
            const auto heroIvPreHit = sim.inspectUnit(hero);
            sim.dealDamageEx(hero, boss, 45.0f, DamageType::Normal, false, DamageSchool::Physical, true, false, true, MeleeOutcome::Crit);
            const auto snapHit0 = sim.buildSnapshotNow();
            float bossFlash0 = -1.0f;
            for (const auto& u : snapHit0.units) {
                if (u.handle == boss) { bossFlash0 = u.hitFlash; break; }
            }
            WCE_EXPECT_NEAR(bossFlash0, 1.0f, 1e-4f);
            bool sawCritSpark = false;
            bool sawCritSwing = false;
            for (const auto& ev : snapHit0.events) {
                if (ev.kind == VisualEventKind::EffectBurst && ev.textOrFx == "melee_crit_spark") {
                    sawCritSpark = true;
                    WCE_EXPECT_TRUE(ev.isCrit && ev.sourceUnit == hero && ev.targetUnit == boss);
                    const float distFromBoss = Vec2::distance(ev.pos, bossPosPreHit);
                    WCE_EXPECT_TRUE(distFromBoss <= 0.35f);
                    if (heroIvPreHit) {
                        const float distBossHero = Vec2::distance(bossPosPreHit, heroIvPreHit->pos);
                        if (distBossHero > 0.1f) {
                            // Spark is biased from boss slightly toward attacker
                            WCE_EXPECT_TRUE(distFromBoss >= 0.04f);
                            WCE_EXPECT_TRUE(Vec2::distance(ev.pos, heroIvPreHit->pos) < distBossHero);
                        }
                    }
                } else if (ev.kind == VisualEventKind::AttackSwing && ev.textOrFx == "slash_crit") {
                    sawCritSwing = true;
                    WCE_EXPECT_TRUE(ev.isCrit && ev.sourceUnit == hero && ev.targetUnit == boss);
                    WCE_EXPECT_TRUE(ev.radius >= 1.4f);
                }
            }
            WCE_EXPECT_TRUE(sawCritSpark);
            WCE_EXPECT_TRUE(sawCritSwing);
            for (int t = 0; t < 3; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            const auto snapHitMid = sim.buildSnapshotNow();
            float bossFlashMid = -1.0f;
            for (const auto& u : snapHitMid.units) {
                if (u.handle == boss) { bossFlashMid = u.hitFlash; break; }
            }
            WCE_EXPECT_TRUE(bossFlashMid > 0.05f && bossFlashMid < bossFlash0);
            for (int t = 0; t < 4; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            const auto snapHitEnd = sim.buildSnapshotNow();
            float bossFlashEnd = -1.0f;
            for (const auto& u : snapHitEnd.units) {
                if (u.handle == boss) { bossFlashEnd = u.hitFlash; break; }
            }
            WCE_EXPECT_NEAR(bossFlashEnd, 0.0f, 1e-5f);
        }

        // 29b-3. Warrior / Rogue / Paladin Melee Skill AttackSwing (slash_heavy / slash_cross / slash_spin) & Attack Anim
        {
            TerrainMap ter;
            ter.resize(32, 32);
            SimWorld sim;
            WCE_EXPECT_TRUE(sim.initialize(cRound, ter, 2903));
            sim.startGame();

            EntityHandle war = sim.spawnHeroClass(1, "warrior", 10.0f, 16.0f);
            EntityHandle rog = sim.spawnHeroClass(1, "rogue", 20.0f, 16.0f);
            EntityHandle pal = sim.spawnHeroClass(1, "paladin", 15.0f, 24.0f);
            // High-HP stationary dummies so damage stays well below 14% maxHp and proves skill visual tier drives arcs
            EntityHandle dWar1 = sim.createUnit(2, "unit.test.visual_dummy", 11.8f, 16.0f);
            EntityHandle dWar2 = sim.createUnit(2, "unit.test.visual_dummy", 11.8f, 17.0f);
            EntityHandle dWar3 = sim.createUnit(2, "unit.test.visual_dummy", 12.2f, 15.3f);
            EntityHandle dRog  = sim.createUnit(2, "unit.test.visual_dummy", 21.6f, 16.0f);
            EntityHandle dPal  = sim.createUnit(2, "unit.test.visual_dummy", 16.8f, 24.0f);
            WCE_EXPECT_TRUE(sim.stepTick());

            // 1) Warrior Mortal Strike on 3 enemies: emits 1 AttackSwing (heavy/cross), caps sparks <= 2, plays Attack anim
            sim.castAbilityAtPoint(war, "ability.wow.mortal_strike", 11.8f, 16.0f, 1);
            {
                const auto snap = sim.buildSnapshotNow();
                int swingCnt = 0;
                int sparkCnt = 0;
                for (const auto& ev : snap.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == war) {
                        ++swingCnt;
                        WCE_EXPECT_TRUE(ev.textOrFx == "slash_heavy" || ev.textOrFx == "slash_cross");
                        WCE_EXPECT_TRUE(ev.isHeavy);
                    } else if (ev.kind == VisualEventKind::EffectBurst &&
                               (ev.textOrFx == "melee_crit_spark" || ev.textOrFx == "melee_heavy_spark")) {
                        ++sparkCnt;
                    }
                }
                WCE_EXPECT_EQ(swingCnt, 1);
                WCE_EXPECT_TRUE(sparkCnt >= 1 && sparkCnt <= 2);
                AnimState warAnim = AnimState::Idle;
                for (const auto& u : snap.units) {
                    if (u.handle == war) { warAnim = u.anim; break; }
                }
                WCE_EXPECT_TRUE(warAnim == AnimState::Attack);
            }
            WCE_EXPECT_TRUE(sim.stepTick());

            // 2) Warrior Execute on low-HP target (<= 35% HP) -> upgrades to slash_cross + crit spark
            const float d1Hp = sim.getUnitHP(dWar1);
            sim.setUnitHP(dWar1, d1Hp * 0.25f);
            WCE_EXPECT_TRUE(sim.stepTick());
            sim.castAbilityAtPoint(war, "ability.wow.execute", 11.8f, 16.0f, 1);
            {
                const auto snap = sim.buildSnapshotNow();
                bool sawCross = false;
                bool sawCritSpark = false;
                for (const auto& ev : snap.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == war && ev.textOrFx == "slash_cross") {
                        sawCross = true;
                        WCE_EXPECT_TRUE(ev.isCrit && ev.isHeavy);
                    } else if (ev.kind == VisualEventKind::EffectBurst && ev.textOrFx == "melee_crit_spark") {
                        sawCritSpark = true;
                    }
                }
                WCE_EXPECT_TRUE(sawCross);
                WCE_EXPECT_TRUE(sawCritSpark);
            }
            WCE_EXPECT_TRUE(sim.stepTick());

            // 3) Warrior Bladestorm -> initial slash_spin + subsequent groundZone pulse emits rotated slash_spin with victim-only spark
            sim.castAbilityAtPoint(war, "ability.wow.bladestorm", 10.0f, 16.0f, 1);
            float firstSpinYaw = -999.0f;
            {
                const auto snap = sim.buildSnapshotNow();
                bool sawSpin = false;
                bool sawVictimOnlySpark = false;
                for (const auto& ev : snap.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == war && ev.textOrFx == "slash_spin") {
                        sawSpin = true;
                        firstSpinYaw = ev.yaw;
                    } else if (ev.kind == VisualEventKind::EffectBurst &&
                               (ev.textOrFx == "melee_heavy_spark" || ev.textOrFx == "melee_crit_spark") &&
                               !ev.sourceUnit.valid()) {
                        sawVictimOnlySpark = true;
                    }
                }
                WCE_EXPECT_TRUE(sawSpin);
                WCE_EXPECT_TRUE(sawVictimOnlySpark);
            }
            // Consume the initial cast's slash_spin event before scanning subsequent ground-zone pulses.
            WCE_EXPECT_TRUE(sim.stepTick());
            bool sawPulseSpin = false;
            for (int t = 0; t < 20; ++t) {
                WCE_EXPECT_TRUE(sim.stepTick());
                RenderSnapshot prevS, currS;
                sim.snapshotBuffer().readLatest(prevS, currS);
                for (const auto& ev : currS.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == war && ev.textOrFx == "slash_spin") {
                        sawPulseSpin = true;
                        WCE_EXPECT_TRUE(std::fabs(ev.yaw - firstSpinYaw) > 0.5f);
                    }
                }
                if (sawPulseSpin) break;
            }
            WCE_EXPECT_TRUE(sawPulseSpin);

            // 4) Rogue Sinister Strike (QuickSlash + Attack anim) & 5-CP Eviscerate (slash_cross)
            sim.castAbilityAtPoint(rog, "ability.class.sinister_strike", 21.6f, 16.0f, 1);
            {
                const auto snap = sim.buildSnapshotNow();
                bool sawQuick = false;
                for (const auto& ev : snap.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == rog &&
                        (ev.textOrFx == "slash_normal" || ev.textOrFx == "slash_crit")) {
                        sawQuick = true;
                    }
                }
                WCE_EXPECT_TRUE(sawQuick);
                AnimState rogAnim = AnimState::Idle;
                for (const auto& u : snap.units) {
                    if (u.handle == rog) { rogAnim = u.anim; break; }
                }
                WCE_EXPECT_TRUE(rogAnim == AnimState::Attack);
            }
            WCE_EXPECT_TRUE(sim.stepTick());
            // Build 4+ combo points via basic hits so Eviscerate upgrades to slash_cross
            for (int k = 0; k < 4; ++k) {
                sim.dealDamageEx(rog, dRog, 10.0f, DamageType::Normal, false, DamageSchool::Physical, true, false, false, MeleeOutcome::Hit, false, true, true);
            }
            WCE_EXPECT_TRUE(sim.getUnitComboPoints(rog) >= 4);
            WCE_EXPECT_TRUE(sim.stepTick());
            sim.castAbilityAtPoint(rog, "ability.class.eviscerate", 21.6f, 16.0f, 1);
            {
                const auto snap = sim.buildSnapshotNow();
                bool sawEvisCross = false;
                for (const auto& ev : snap.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == rog && ev.textOrFx == "slash_cross") {
                        sawEvisCross = true;
                    }
                }
                WCE_EXPECT_TRUE(sawEvisCross);
            }
            WCE_EXPECT_TRUE(sim.stepTick());

            // 5) Paladin Divine Storm (Arcane SpinWhirl) -> golden slash_spin + victim-only spark; Judgement -> NO AttackSwing
            sim.castAbilityAtPoint(pal, "ability.wow.divine_storm", 15.0f, 24.0f, 1);
            {
                const auto snap = sim.buildSnapshotNow();
                bool sawPalSpin = false;
                bool sawPalSpark = false;
                for (const auto& ev : snap.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == pal && ev.textOrFx == "slash_spin") {
                        sawPalSpin = true;
                        WCE_EXPECT_TRUE(ev.color.r > 0.9f && ev.color.g > 0.8f); // radiant gold
                    } else if (ev.kind == VisualEventKind::EffectBurst &&
                               (ev.textOrFx == "melee_heavy_spark" || ev.textOrFx == "melee_crit_spark") &&
                               !ev.sourceUnit.valid() && ev.targetUnit == dPal) {
                        sawPalSpark = true;
                    }
                }
                WCE_EXPECT_TRUE(sawPalSpin);
                WCE_EXPECT_TRUE(sawPalSpark);
            }
            WCE_EXPECT_TRUE(sim.stepTick());
            sim.castAbilityAtPoint(pal, "ability.class.judgement", 16.8f, 24.0f, 1);
            {
                const auto snap = sim.buildSnapshotNow();
                bool sawJudgeSwing = false;
                for (const auto& ev : snap.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == pal) sawJudgeSwing = true;
                }
                WCE_EXPECT_TRUE(!sawJudgeSwing);
                AnimState palAnim = AnimState::Idle;
                for (const auto& u : snap.units) {
                    if (u.handle == pal) { palAnim = u.anim; break; }
                }
                WCE_EXPECT_TRUE(palAnim == AnimState::Cast);
            }
            WCE_EXPECT_TRUE(sim.stepTick());

            // 6) Druid (skull_bash QuickSlash + feral_frenzy HeavyFinisher), Shaman (crash_lightning cyan SpinWhirl, wind_shear None),
            //    Paladin (rebuke QuickSlash), Rogue T7 (vendetta_strike / shadow_dance / blade_flurry) & Physical cone cleave
            EntityHandle dru = sim.spawnHeroClass(1, "druid", 6.0f, 24.0f);
            EntityHandle sha = sim.spawnHeroClass(1, "shaman", 24.0f, 24.0f);
            EntityHandle dDru = sim.createUnit(2, "unit.test.visual_dummy", 7.8f, 24.0f);
            EntityHandle dSha = sim.createUnit(2, "unit.test.visual_dummy", 25.8f, 24.0f);
            WCE_EXPECT_TRUE(sim.stepTick());

            sim.castAbilityAtPoint(dru, "ability.druid.skull_bash", 7.8f, 24.0f, 1);
            {
                const auto snap = sim.buildSnapshotNow();
                bool sawSkull = false;
                for (const auto& ev : snap.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == dru &&
                        (ev.textOrFx == "slash_normal" || ev.textOrFx == "slash_crit")) {
                        sawSkull = true;
                    }
                }
                WCE_EXPECT_TRUE(sawSkull);
            }
            WCE_EXPECT_TRUE(sim.stepTick());

            sim.castAbilityAtPoint(dru, "ability.talent.feral_frenzy", 7.8f, 24.0f, 1);
            {
                const auto snap = sim.buildSnapshotNow();
                bool sawFeral = false;
                for (const auto& ev : snap.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == dru &&
                        (ev.textOrFx == "slash_heavy" || ev.textOrFx == "slash_cross")) {
                        sawFeral = true;
                        WCE_EXPECT_TRUE(ev.color.g > 0.9f && ev.color.r < 0.7f); // emerald claw palette
                    }
                }
                WCE_EXPECT_TRUE(sawFeral);
            }
            WCE_EXPECT_TRUE(sim.stepTick());

            sim.castAbilityAtPoint(sha, "ability.talent.crash_lightning", 24.0f, 24.0f, 1);
            {
                const auto snap = sim.buildSnapshotNow();
                bool sawCrash = false;
                for (const auto& ev : snap.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == sha && ev.textOrFx == "slash_spin") {
                        sawCrash = true;
                        WCE_EXPECT_TRUE(ev.color.b > 0.95f && ev.color.g > 0.8f); // electric cyan-blue
                    }
                }
                WCE_EXPECT_TRUE(sawCrash);
            }
            WCE_EXPECT_TRUE(sim.stepTick());

            sim.castAbilityAtPoint(sha, "ability.shaman.wind_shear", 25.8f, 24.0f, 1);
            {
                const auto snap = sim.buildSnapshotNow();
                bool sawWindSwing = false;
                for (const auto& ev : snap.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == sha) sawWindSwing = true;
                }
                WCE_EXPECT_TRUE(!sawWindSwing);
            }
            WCE_EXPECT_TRUE(sim.stepTick());

            sim.castAbilityAtPoint(pal, "ability.paladin.rebuke", 16.8f, 24.0f, 1);
            sim.castAbilityAtPoint(rog, "ability.talent.shadow_dance", 21.6f, 16.0f, 1);
            sim.castAbilityAtPoint(war, "ability.creep.cleave", 11.8f, 16.0f, 1);
            {
                const auto snap = sim.buildSnapshotNow();
                bool sawRebuke = false, sawShadowDance = false, sawConeCleave = false;
                for (const auto& ev : snap.events) {
                    if (ev.kind != VisualEventKind::AttackSwing) continue;
                    if (ev.sourceUnit == pal && (ev.textOrFx == "slash_normal" || ev.textOrFx == "slash_crit")) sawRebuke = true;
                    if (ev.sourceUnit == rog && ev.textOrFx == "slash_spin" && ev.color.b > 0.95f && ev.color.r > 0.7f) sawShadowDance = true;
                    if (ev.sourceUnit == war && (ev.textOrFx == "slash_normal" || ev.textOrFx == "slash_crit")) sawConeCleave = true;
                }
                WCE_EXPECT_TRUE(sawRebuke);
                WCE_EXPECT_TRUE(sawShadowDance);
                WCE_EXPECT_TRUE(sawConeCleave);
            }
            WCE_EXPECT_TRUE(sim.stepTick());

            sim.castAbilityAtPoint(rog, "ability.talent.blade_flurry", 21.6f, 16.0f, 1);
            {
                const auto snap = sim.buildSnapshotNow();
                bool sawFlurry = false;
                for (const auto& ev : snap.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == rog && ev.textOrFx == "slash_spin") {
                        sawFlurry = true;
                    }
                }
                WCE_EXPECT_TRUE(sawFlurry);
            }
            WCE_EXPECT_TRUE(sim.stepTick());
            for (int k = 0; k < 4; ++k) {
                sim.dealDamageEx(rog, dRog, 10.0f, DamageType::Normal, false, DamageSchool::Physical, true, false, false, MeleeOutcome::Hit, false, true, true);
            }
            WCE_EXPECT_TRUE(sim.stepTick());
            sim.castAbilityAtPoint(rog, "ability.talent.vendetta_strike", 21.6f, 16.0f, 1);
            {
                const auto snap = sim.buildSnapshotNow();
                bool sawVendettaCross = false;
                for (const auto& ev : snap.events) {
                    if (ev.kind == VisualEventKind::AttackSwing && ev.sourceUnit == rog && ev.textOrFx == "slash_cross") {
                        sawVendettaCross = true;
                        WCE_EXPECT_TRUE(ev.color.g > 0.9f);
                    }
                }
                WCE_EXPECT_TRUE(sawVendettaCross);
            }
            (void)dWar2; (void)dWar3; (void)dDru; (void)dSha;
        }

        // 29c. Single-Roll Melee Attack Table & Back-Attack bypass
        {
            // Verify every bracket on a front attack: Miss 0.10, Dodge 0.15, Parry 0.10, Glancing 0.20, Block 0.10, Crit 0.15, Crushing 0.10, Hit 0.10
            WCE_EXPECT_TRUE(SimWorld::RollMeleeAttackTable(0.10f, 0.15f, 0.10f, 0.20f, 0.10f, 0.15f, 0.10f, false, 0.05f) == MeleeOutcome::Miss);
            WCE_EXPECT_TRUE(SimWorld::RollMeleeAttackTable(0.10f, 0.15f, 0.10f, 0.20f, 0.10f, 0.15f, 0.10f, false, 0.15f) == MeleeOutcome::Dodge);
            WCE_EXPECT_TRUE(SimWorld::RollMeleeAttackTable(0.10f, 0.15f, 0.10f, 0.20f, 0.10f, 0.15f, 0.10f, false, 0.30f) == MeleeOutcome::Parry);
            WCE_EXPECT_TRUE(SimWorld::RollMeleeAttackTable(0.10f, 0.15f, 0.10f, 0.20f, 0.10f, 0.15f, 0.10f, false, 0.45f) == MeleeOutcome::Glancing);
            WCE_EXPECT_TRUE(SimWorld::RollMeleeAttackTable(0.10f, 0.15f, 0.10f, 0.20f, 0.10f, 0.15f, 0.10f, false, 0.60f) == MeleeOutcome::Block);
            WCE_EXPECT_TRUE(SimWorld::RollMeleeAttackTable(0.10f, 0.15f, 0.10f, 0.20f, 0.10f, 0.15f, 0.10f, false, 0.72f) == MeleeOutcome::Crit);
            WCE_EXPECT_TRUE(SimWorld::RollMeleeAttackTable(0.10f, 0.15f, 0.10f, 0.20f, 0.10f, 0.15f, 0.10f, false, 0.85f) == MeleeOutcome::Crushing);
            WCE_EXPECT_TRUE(SimWorld::RollMeleeAttackTable(0.10f, 0.15f, 0.10f, 0.20f, 0.10f, 0.15f, 0.10f, false, 0.95f) == MeleeOutcome::Hit);

            // Back attack skips Dodge, Parry, and Block completely!
            WCE_EXPECT_TRUE(SimWorld::RollMeleeAttackTable(0.0f, 0.75f, 0.50f, 0.0f, 0.85f, 0.0f, 0.0f, true, 0.10f) == MeleeOutcome::Hit);
            // Facing north (0 rad -> fwd=(0,1)): attacker south of target is behind; attacker north is in front
            WCE_EXPECT_TRUE(SimWorld::IsAttackFromBehind({10.0f, 8.0f}, {10.0f, 10.0f}, 0.0f));
            WCE_EXPECT_TRUE(!SimWorld::IsAttackFromBehind({10.0f, 12.0f}, {10.0f, 10.0f}, 0.0f));
        }

        // 29d. Threat OT Hysteresis (110% melee / 130% ranged), Healing Threat & ReturnLeash Evade Immunity
        {
            TerrainMap ter;
            ter.resize(40, 40);
            SimWorld sim;
            WCE_EXPECT_TRUE(sim.initialize(cRound, ter, 2904));
            sim.startGame();

            EntityHandle mob = sim.createUnit(2, "unit.test.ot_guard", 20.0f, 20.0f);
            EntityHandle tank = sim.createUnit(1, "unit.test.ot_actor", 18.0f, 20.0f);
            EntityHandle meleeDps = sim.createUnit(1, "unit.test.ot_actor", 22.0f, 20.0f);   // 2.0m -> melee OT 110%
            EntityHandle rangedDps = sim.createUnit(1, "unit.test.ot_actor", 28.0f, 20.0f);  // 8.0m -> ranged OT 130%
            EntityHandle healer = sim.createUnit(1, "unit.test.ot_actor", 10.0f, 20.0f);
            sim.setUnitHP(mob, sim.getUnitMaxHP(mob));
            sim.stepTick();

            // Tank deals 200 dmg (after armor mitigation, let's use Chaos damage so threat == exact amount!)
            sim.dealDamageEx(tank, mob, 1000.0f, DamageType::Chaos, false, DamageSchool::Physical);
            for (int t = 0; t < 8; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_TRUE(sim.inspectUnit(mob)->currentTarget == tank);

            // Melee DPS deals 1050 Chaos dmg (< 110% of 1000) -> mob STAYS on tank!
            sim.setUnitPosition(mob, {20.0f, 20.0f});
            sim.setUnitPosition(tank, {18.0f, 20.0f});
            sim.setUnitPosition(meleeDps, {22.0f, 20.0f});
            sim.dealDamageEx(meleeDps, mob, 1050.0f, DamageType::Chaos, false, DamageSchool::Physical);
            for (int t = 0; t < 8; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_TRUE(sim.inspectUnit(mob)->currentTarget == tank);

            // Melee DPS adds 100 more (total 1150 >= 110% of 1000) -> mob switches to meleeDps!
            sim.dealDamageEx(meleeDps, mob, 100.0f, DamageType::Chaos, false, DamageSchool::Physical);
            for (int t = 0; t < 8; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_TRUE(sim.inspectUnit(mob)->currentTarget == meleeDps);

            // Ranged DPS (8m away) deals 1400 (< 130% of 1150 = 1495) -> mob STAYS on meleeDps!
            sim.setUnitPosition(mob, {20.0f, 20.0f});
            sim.setUnitPosition(rangedDps, {28.0f, 20.0f});
            sim.dealDamageEx(rangedDps, mob, 1400.0f, DamageType::Chaos, false, DamageSchool::Physical);
            for (int t = 0; t < 8; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_TRUE(sim.inspectUnit(mob)->currentTarget == meleeDps);

            // Ranged DPS adds 200 (total 1600 >= 130% of 1150) -> mob switches to rangedDps!
            sim.dealDamageEx(rangedDps, mob, 200.0f, DamageType::Chaos, false, DamageSchool::Physical);
            for (int t = 0; t < 8; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_TRUE(sim.inspectUnit(mob)->currentTarget == rangedDps);

            // Healing Threat: Priest heals wounded tank for a huge amount -> pulls aggro via 0.5x healing threat!
            sim.setUnitHP(tank, 50.0f);
            sim.setUnitPosition(healer, {18.0f, 21.0f});
            sim.addHealingThreat(healer, 5000.0f); // 2500 threat > 1600 * 1.10
            for (int t = 0; t < 8; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_TRUE(sim.inspectUnit(mob)->currentTarget == healer);

            // ReturnLeash Evade Invulnerability: drag mob past leashRange -> immune to damage & harmful debuffs!
            sim.setUnitPosition(mob, {38.0f, 20.0f});
            for (int t = 0; t < 8; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_EQ(sim.getUnitAIState(mob), std::string("ReturnLeash"));
            const float evadeHp0 = sim.getUnitHP(mob);
            sim.dealDamageEx(rangedDps, mob, 500.0f, DamageType::Chaos, false, DamageSchool::Physical);
            WCE_EXPECT_NEAR(sim.getUnitHP(mob), evadeHp0, 0.01f);
            sim.addBuffFromSource(rangedDps, mob, "buff.base.sunder", 6.0f);
            WCE_EXPECT_TRUE(sim.inspectUnit(mob)->activeBuffs.empty());
        }

        // 29e. Built-in All-9 Class Active Interrupts in class_prototypes.json:
        //      Warrior Pummel (4s), Rogue Kick (4s), Mage Counterspell (6s), Shaman Wind Shear (3s),
        //      Paladin Rebuke (4s), Hunter Counter Shot (3s), Druid Skull Bash (4s),
        //      Warlock Spell Lock (6s), Priest Silence (5s)
        {
            struct ClassInterruptSpec {
                const char* cls;
                const char* abilityId;
                const char* nameZh;
                DamageSchool school;
                float expectedLockoutSec;
                float expectedCost;
                int32_t onGcdSlot;
            };
            const ClassInterruptSpec specs[9] = {
                {"warrior", "ability.warrior.pummel",      "拳击",     DamageSchool::Physical, 4.0f, 10.0f, 1},
                {"rogue",   "ability.rogue.kick",          "脚踢",     DamageSchool::Physical, 4.0f, 15.0f, 0},
                {"mage",    "ability.mage.counterspell",   "法术反制", DamageSchool::Arcane,   6.0f, 35.0f, 1},
                {"shaman",  "ability.shaman.wind_shear",   "风剪",     DamageSchool::Nature,   3.0f, 20.0f, 0},
                {"paladin", "ability.paladin.rebuke",      "责难",     DamageSchool::Physical, 4.0f, 20.0f, 0},
                {"hunter",  "ability.hunter.counter_shot", "反制射击", DamageSchool::Physical, 3.0f, 15.0f, 1},
                {"druid",   "ability.druid.skull_bash",    "迎头痛击", DamageSchool::Physical, 4.0f, 20.0f, 0},
                {"warlock", "ability.warlock.spell_lock",  "法术封锁", DamageSchool::Shadow,   6.0f, 30.0f, 2},
                {"priest",  "ability.priest.silence",      "沉默",     DamageSchool::Shadow,   5.0f, 30.0f, 1},
            };

            for (int si = 0; si < 9; ++si) {
                const auto& sp = specs[si];
                const auto* proto = cRound.getAbilityById(ProtoId(sp.abilityId));
                WCE_EXPECT_TRUE(proto != nullptr);
                if (!proto) continue;
                WCE_EXPECT_EQ(proto->spellEffect, std::string("interrupt"));
                WCE_EXPECT_TRUE(!proto->triggersGcd);
                WCE_EXPECT_TRUE(proto->damageSchool == sp.school);
                WCE_EXPECT_NEAR(proto->lockoutSec, sp.expectedLockoutSec, 0.01f);
                WCE_EXPECT_NEAR(proto->manaCostAtLevel(1), sp.expectedCost, 0.01f);
                WCE_EXPECT_EQ(cRound.stringTable().lookup(proto->nameKey, "zh-CN"), std::string(sp.nameZh));

                TerrainMap ter;
                ter.resize(32, 32);
                SimWorld sim;
                WCE_EXPECT_TRUE(sim.initialize(cRound, ter, 2910 + si));
                sim.startGame();

                EntityHandle hero = sim.spawnHeroClass(1, sp.cls, 10.0f, 16.0f);
                EntityHandle boss = sim.createUnit(2, "unit.test.cast_boss", 12.0f, 16.0f);
                // Match Lv.9 cast_boss weapon skill so physical interrupts don't suffer huge Lv.1-vs-Lv.9 miss/parry penalties.
                sim.addHeroExp(hero, 4000);
                WCE_EXPECT_TRUE(sim.learnAdditionalAbility(hero, sp.abilityId));
                auto hv = sim.inspectUnit(hero);
                WCE_EXPECT_TRUE(hv.has_value());
                const int32_t intSlot = static_cast<int32_t>(hv->abilities.size()) - 1;
                WCE_EXPECT_EQ(hv->abilities[static_cast<std::size_t>(intSlot)].abilityId, std::string(sp.abilityId));
                WCE_EXPECT_TRUE(!hv->abilities[static_cast<std::size_t>(intSlot)].triggersGcd);
                sim.stepTick();

                // Trigger an on-GCD cast first so GCD is active, then verify the class interrupt fires immediately off-GCD!
                sim.addUnitResource(hero, 100.0f);
                WCE_EXPECT_TRUE(sim.castAbilitySlot(hero, sp.onGcdSlot, 12.0f, 16.0f));
                WCE_EXPECT_TRUE(sim.getGcdRemainSec(hero) >= 0.9f);

                // Boss begins interruptible Fire cast
                sim.castAbilityAtPoint(boss, "ability.test.fire_cast", 10.0f, 16.0f, 1);
                WCE_EXPECT_TRUE(sim.inspectUnit(boss)->isCasting);
                // Face boss away (+X) so hero at (10,16) strikes from behind (zero dodge/parry) for deterministic interrupt check.
                sim.setUnitFacing(boss, 1.5708f);

                // Refill resource to exact baseline to verify cost deduction
                sim.setUnitMana(hero, 80.0f);
                WCE_EXPECT_TRUE(sim.castAbilitySlot(hero, intSlot, 12.0f, 16.0f));
                WCE_EXPECT_NEAR(sim.getUnitMana(hero), 80.0f - sp.expectedCost, 0.5f);
                WCE_EXPECT_TRUE(!sim.inspectUnit(boss)->isCasting);
                WCE_EXPECT_NEAR(sim.getSchoolLockoutSec(boss, DamageSchool::Fire), sp.expectedLockoutSec, 0.1f);
            }
        }

        // 29f. WoW Crowd-Control Diminishing Returns (DR: 100% -> 50% -> 25% -> Immune, 18s reset)
        //      & Target Threat Percentage HUD Info (110% melee / 130% ranged OT thresholds)
        {
            TerrainMap ter;
            ter.resize(40, 40);
            SimWorld sim;
            WCE_EXPECT_TRUE(sim.initialize(cRound, ter, 2930));
            sim.startGame();

            EntityHandle caster = sim.spawnHeroClass(1, "mage", 10.0f, 16.0f);
            EntityHandle target = sim.createUnit(2, "unit.test.ot_guard", 14.0f, 16.0f);
            sim.stepTick();

            auto isTargetStunned = [&]() {
                RenderSnapshot s = sim.buildSnapshotNow();
                for (const auto& u : s.units) {
                    if (u.handle == target) return u.isStunned;
                }
                return false;
            };

            // 1st Stun (4.0s = 120 ticks -> 100% full duration)
            WCE_EXPECT_EQ(sim.getDrStage(target, DrCategory::Stun), 0);
            sim.addBuffFromSource(caster, target, "buff.base.stun", 4.0f);
            WCE_EXPECT_EQ(sim.getDrStage(target, DrCategory::Stun), 1);
            WCE_EXPECT_TRUE(isTargetStunned());
            for (int t = 0; t < 100; ++t) WCE_EXPECT_TRUE(sim.stepTick()); // 3.33s: still stunned
            WCE_EXPECT_TRUE(isTargetStunned());
            for (int t = 0; t < 25; ++t) WCE_EXPECT_TRUE(sim.stepTick());  // 4.17s: expired
            WCE_EXPECT_TRUE(!isTargetStunned());
            // DR reset timer is ticking down from 18.0s
            WCE_EXPECT_TRUE(sim.getDrResetRemainSec(target, DrCategory::Stun) > 16.5f);

            // 2nd Stun within 18s (4.0s * 50% = 2.0s = 60 ticks)
            sim.addBuffFromSource(caster, target, "buff.base.stun", 4.0f);
            WCE_EXPECT_EQ(sim.getDrStage(target, DrCategory::Stun), 2);
            WCE_EXPECT_TRUE(isTargetStunned());
            for (int t = 0; t < 45; ++t) WCE_EXPECT_TRUE(sim.stepTick()); // 1.5s: still stunned
            WCE_EXPECT_TRUE(isTargetStunned());
            for (int t = 0; t < 20; ++t) WCE_EXPECT_TRUE(sim.stepTick()); // 2.17s: expired (NOT 4.0s!)
            WCE_EXPECT_TRUE(!isTargetStunned());

            // 3rd Stun within 18s (4.0s * 25% = 1.0s = 30 ticks)
            sim.addBuffFromSource(caster, target, "buff.base.stun", 4.0f);
            WCE_EXPECT_EQ(sim.getDrStage(target, DrCategory::Stun), 3);
            WCE_EXPECT_TRUE(isTargetStunned());
            for (int t = 0; t < 20; ++t) WCE_EXPECT_TRUE(sim.stepTick()); // 0.67s: still stunned
            WCE_EXPECT_TRUE(isTargetStunned());
            for (int t = 0; t < 15; ++t) WCE_EXPECT_TRUE(sim.stepTick()); // 1.17s: expired
            WCE_EXPECT_TRUE(!isTargetStunned());

            // 4th Stun within 18s -> DR IMMUNE!
            const float resetBeforeImmune = sim.getDrResetRemainSec(target, DrCategory::Stun);
            sim.addBuffFromSource(caster, target, "buff.base.stun", 4.0f);
            WCE_EXPECT_TRUE(!isTargetStunned());
            WCE_EXPECT_EQ(sim.getDrStage(target, DrCategory::Stun), 3);
            // Immune attempt must NOT refresh the 18s reset timer!
            WCE_EXPECT_NEAR(sim.getDrResetRemainSec(target, DrCategory::Stun), resetBeforeImmune, 0.05f);

            // Category Isolation: Root (entangling_roots) & Polymorph work at full 100% even while Stun is DR-immune!
            WCE_EXPECT_EQ(sim.getDrStage(target, DrCategory::Incapacitate), 0);
            WCE_EXPECT_TRUE(sim.polymorphUnit(target, 3.0f));
            WCE_EXPECT_TRUE(sim.isUnitPolymorphed(target));
            WCE_EXPECT_EQ(sim.getDrStage(target, DrCategory::Incapacitate), 1);
            sim.removeBuff(target, "buff.base.polymorph_sheep");
            WCE_EXPECT_TRUE(!sim.isUnitPolymorphed(target));

            // Inspector exposes DR stage & remaining seconds
            auto tvDr = sim.inspectUnit(target);
            WCE_EXPECT_TRUE(tvDr.has_value());
            WCE_EXPECT_EQ(tvDr->drStages[static_cast<std::size_t>(DrCategory::Stun)], 3);
            WCE_EXPECT_TRUE(tvDr->drResetRemainSec[static_cast<std::size_t>(DrCategory::Stun)] > 10.0f);

            // Advance 18.5s (555 ticks) -> Stun DR cleanly resets to stage 0, next stun gets full 100% duration again!
            for (int t = 0; t < 555; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            WCE_EXPECT_EQ(sim.getDrStage(target, DrCategory::Stun), 0);
            WCE_EXPECT_NEAR(sim.getDrResetRemainSec(target, DrCategory::Stun), 0.0f, 0.01f);
            sim.addBuffFromSource(caster, target, "buff.base.stun", 4.0f);
            WCE_EXPECT_EQ(sim.getDrStage(target, DrCategory::Stun), 1);
            for (int t = 0; t < 100; ++t) WCE_EXPECT_TRUE(sim.stepTick()); // Full 4.0s restored!
            WCE_EXPECT_TRUE(isTargetStunned());

            // TargetThreatInfo HUD query: melee 110% OT threshold, ranged 130% OT threshold & exact threat percentages
            EntityHandle mob = sim.createUnit(2, "unit.test.ot_guard", 26.0f, 26.0f);
            EntityHandle tank = sim.createUnit(1, "unit.test.ot_actor", 24.0f, 26.0f);   // 2.0m melee
            EntityHandle mage2 = sim.createUnit(1, "unit.test.ot_actor", 34.0f, 26.0f);  // 8.0m ranged
            sim.stepTick();
            WCE_EXPECT_TRUE(!sim.getThreatInfoForTarget(mob, tank).hasThreat);

            sim.dealDamageEx(tank, mob, 1000.0f, DamageType::Chaos, false, DamageSchool::Physical);
            for (int t = 0; t < 8; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            auto tiTank = sim.getThreatInfoForTarget(mob, tank);
            WCE_EXPECT_TRUE(tiTank.hasThreat && tiTank.viewerIsAggroTarget);
            WCE_EXPECT_NEAR(tiTank.threatPercent, 100.0f, 0.5f);
            WCE_EXPECT_NEAR(tiTank.otThresholdPercent, 110.0f, 0.1f);
            WCE_EXPECT_EQ(tiTank.threatRank, 1);

            sim.setUnitPosition(mob, {26.0f, 26.0f});
            sim.setUnitPosition(mage2, {34.0f, 26.0f});
            sim.dealDamageEx(mage2, mob, 900.0f, DamageType::Chaos, false, DamageSchool::Physical);
            for (int t = 0; t < 8; ++t) WCE_EXPECT_TRUE(sim.stepTick());
            auto tiMage = sim.getThreatInfoForTarget(mob, mage2);
            WCE_EXPECT_TRUE(tiMage.hasThreat && !tiMage.viewerIsAggroTarget);
            WCE_EXPECT_NEAR(tiMage.threatPercent, 90.0f, 0.5f);
            WCE_EXPECT_NEAR(tiMage.otThresholdPercent, 130.0f, 0.1f);
            WCE_EXPECT_EQ(tiMage.threatRank, 2);
            WCE_EXPECT_TRUE(tiMage.topTarget == tank);
        }
    }

    // 33. WoW implicit-target alignment (v32): target_type enum, target validation before resource
    //     spend, min-range dead zone, 10-target AoE hard cap (no dilution), chain decay 0.7,
    //     frontal cone with max_targets, and party-only group support.
    {
        ObjectDatabase tdb;
        WCE_EXPECT_TRUE(tdb.loadSchemaFile(schemaDir / "object_schema.json"));
        WCE_EXPECT_TRUE(tdb.loadObjectsFile(schemaDir / "builtin_prototypes.json", true));
        WCE_EXPECT_TRUE(tdb.loadObjectsFile(schemaDir / "class_prototypes.json", true));
        WCE_EXPECT_TRUE(tdb.loadObjectsFile(schemaDir / "wow_content_pack.json", true));
        // Dummy: never fights back, never moves, never regenerates.
        WCE_EXPECT_TRUE(tdb.createDerived("unit.test.wow_dummy", "unit.base.melee") != nullptr);
        WCE_EXPECT_TRUE(tdb.setField("unit.test.wow_dummy", "max_hp", 50000.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.test.wow_dummy", "magic_resist", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.test.wow_dummy", "hp_regen", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.test.wow_dummy", "base_sta", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.test.wow_dummy", "base_spi", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.test.wow_dummy", "attack_damage", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.test.wow_dummy", "move_speed", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.test.wow_dummy", "ai_profile", std::string("player_controlled")));
        WCE_EXPECT_TRUE(tdb.createDerived("unit.test.wow_caster", "unit.base.hero") != nullptr);
        WCE_EXPECT_TRUE(tdb.setField("unit.test.wow_caster", "crit_chance", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.test.wow_caster", "base_agi", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.test.wow_caster", "base_int", 0.0));
        WCE_EXPECT_TRUE(tdb.setField("unit.test.wow_caster", "base_spi", 0.0));
        // Legacy (<= v31) target_type strings must fold into the new enum at bake time.
        WCE_EXPECT_TRUE(tdb.createDerived("ability.test.legacy_heal", "ability.base.frost_nova") != nullptr);
        WCE_EXPECT_TRUE(tdb.setField("ability.test.legacy_heal", "target_type", std::string("self_heal")));
        WCE_EXPECT_TRUE(tdb.setField("ability.test.legacy_heal", "spell_effect", std::string("self_heal")));
        WCE_EXPECT_TRUE(tdb.createDerived("ability.test.legacy_unit", "ability.base.shadow_bolt") != nullptr);
        WCE_EXPECT_TRUE(tdb.setField("ability.test.legacy_unit", "target_type", std::string("point_aoe")));
        BakedObjectDB tbaked = tdb.bake();

        // (a) Every ability resolves to one of the five v32 implicit-target kinds.
        for (const auto& ap : tbaked.abilities()) {
            const bool known = ap.targetType == "unit_enemy" || ap.targetType == "unit_ally" ||
                               ap.targetType == "point_ground" || ap.targetType == "self" || ap.targetType == "cone";
            WCE_EXPECT_TRUE(known);
            if (ap.targetType == "unit_enemy" || ap.targetType == "unit_ally") {
                WCE_EXPECT_TRUE(ap.aoeRadius >= 0.9f - 1e-4f);
            }
        }
        // (b) Legacy rows fold: self_heal -> self + hits_allies; point_aoe + single-target payload -> unit_enemy.
        const auto* legHeal = tbaked.getAbilityById(ProtoId("ability.test.legacy_heal"));
        WCE_EXPECT_TRUE(legHeal && legHeal->targetType == "self" && legHeal->hitsAllies);
        const auto* legUnit = tbaked.getAbilityById(ProtoId("ability.test.legacy_unit"));
        WCE_EXPECT_TRUE(legUnit && legUnit->targetType == "unit_enemy");

        TerrainMap ter;
        ter.resize(60, 60);
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(tbaked, ter, 3301));
        sim.startGame();

        // (c) Player cast path: clicking empty ground is rejected without spending mana or cooldown.
        EntityHandle mage = sim.spawnHeroClass(1, "mage", 10.0f, 10.0f);
        sim.setUnitMana(mage, 500.0f);
        const float fbRange = sim.inspectUnit(mage)->abilities[0].castRange;
        WCE_EXPECT_TRUE(!sim.castAbilitySlot(mage, 0, 14.0f, 10.0f)); // no unit under the cursor
        WCE_EXPECT_NEAR(sim.getUnitMana(mage), 500.0f, 0.01f);
        WCE_EXPECT_NEAR(sim.inspectUnit(mage)->abilities[0].cooldownSec, 0.0f, 1e-4f);
        // ... and so is a target beyond max range (WoW "Out of range", resources untouched).
        EntityHandle farT = sim.createUnit(2, "unit.test.wow_dummy", 50.0f, 10.0f);
        WCE_EXPECT_TRUE(fbRange < 39.0f);
        WCE_EXPECT_TRUE(!sim.castAbilitySlot(mage, 0, 50.0f, 10.0f));
        WCE_EXPECT_NEAR(sim.getUnitMana(mage), 500.0f, 0.01f);
        sim.killUnit(farT);

        // (d) WoW 10-target hard cap: 15 dummies in the blast, exactly 10 are hit and nobody is diluted.
        EntityHandle caster = sim.createUnit(1, "unit.test.wow_caster", 8.0f, 40.0f);
        EntityHandle solo = sim.createUnit(2, "unit.test.wow_dummy", 30.0f, 40.0f);
        sim.stepTick();
        float soloHp0 = sim.getUnitHP(solo);
        sim.castAbilityAtPoint(caster, "ability.base.frost_nova", 30.0f, 40.0f, 1);
        const float soloHit = soloHp0 - sim.getUnitHP(solo);
        WCE_EXPECT_TRUE(soloHit > 0.0f);
        sim.killUnit(solo);
        std::vector<EntityHandle> crowd;
        for (int i = 0; i < 15; ++i) {
            crowd.push_back(sim.createUnit(2, "unit.test.wow_dummy",
                                           40.0f + static_cast<float>(i % 5) * 0.6f,
                                           20.0f + static_cast<float>(i / 5) * 0.6f));
        }
        sim.stepTick();
        std::vector<float> crowdHp0;
        for (EntityHandle ch : crowd) crowdHp0.push_back(sim.getUnitHP(ch));
        sim.castAbilityAtPoint(caster, "ability.base.frost_nova", 41.2f, 20.6f, 1);
        int32_t crowdHits = 0;
        float crowdTotal = 0.0f;
        for (std::size_t i = 0; i < crowd.size(); ++i) {
            const float lost = crowdHp0[i] - sim.getUnitHP(crowd[i]);
            if (lost > 0.01f) ++crowdHits;
            crowdTotal += lost;
        }
        WCE_EXPECT_EQ(crowdHits, 10);
        WCE_EXPECT_NEAR(crowdTotal, soloHit * 10.0f, soloHit * 0.6f);
        for (EntityHandle ch : crowd) sim.killUnit(ch);

        // (e) Frontal cone (Cleave): 90° arc in front of the caster, capped by max_targets = 3.
        EntityHandle cleaver = sim.createUnit(1, "unit.test.wow_caster", 8.0f, 8.0f);
        std::vector<EntityHandle> front;
        for (int i = 0; i < 5; ++i) {
            front.push_back(sim.createUnit(2, "unit.test.wow_dummy", 9.0f + 0.45f * static_cast<float>(i), 8.0f));
        }
        EntityHandle behind = sim.createUnit(2, "unit.test.wow_dummy", 6.5f, 8.0f);
        sim.stepTick();
        std::vector<float> frontHp0;
        for (EntityHandle fh : front) frontHp0.push_back(sim.getUnitHP(fh));
        const float behindHp0 = sim.getUnitHP(behind);
        sim.castAbilityAtPoint(cleaver, "ability.creep.cleave", 12.0f, 8.0f, 1);
        int32_t coneHits = 0;
        for (std::size_t i = 0; i < front.size(); ++i) {
            if (frontHp0[i] - sim.getUnitHP(front[i]) > 0.01f) ++coneHits;
        }
        WCE_EXPECT_EQ(coneHits, 3);
        WCE_EXPECT_NEAR(sim.getUnitHP(behind), behindHp0, 0.01f); // facing matters: nothing behind the caster
        for (EntityHandle fh : front) sim.killUnit(fh);
        sim.killUnit(behind);

        // (f) Hunter dead zone: Multi-Shot rejects casts inside min_range (1.8 yd), then fires normally.
        EntityHandle hunter = sim.spawnHeroClass(1, "hunter", 20.0f, 50.0f);
        sim.setUnitMana(hunter, 500.0f);
        const float hunterMana0 = sim.getUnitMana(hunter);
        int32_t msSlot = -1;
        const auto hv = sim.inspectUnit(hunter);
        for (int i = 0; i < static_cast<int>(hv->abilities.size()); ++i) {
            if (hv->abilities[static_cast<std::size_t>(i)].abilityId == "ability.hunter.multi_shot") msSlot = i;
        }
        WCE_EXPECT_TRUE(msSlot >= 0);
        WCE_EXPECT_TRUE(!sim.castAbilitySlot(hunter, msSlot, 20.6f, 50.0f)); // 0.6 yd < 1.8 yd dead zone
        WCE_EXPECT_NEAR(sim.getUnitMana(hunter), hunterMana0, 0.01f);
        WCE_EXPECT_TRUE(sim.castAbilitySlot(hunter, msSlot, 26.0f, 50.0f)); // 6 yd: legal
        WCE_EXPECT_TRUE(sim.getUnitMana(hunter) < hunterMana0);

        // (g) Chain Lightning opens on the locked target and decays 0.7 per jump.
        EntityHandle chanCaster = sim.createUnit(1, "unit.test.wow_caster", 8.0f, 26.0f);
        EntityHandle c1 = sim.createUnit(2, "unit.test.wow_dummy", 11.0f, 26.0f);
        EntityHandle c2 = sim.createUnit(2, "unit.test.wow_dummy", 13.0f, 26.0f);
        EntityHandle c3 = sim.createUnit(2, "unit.test.wow_dummy", 15.0f, 26.0f);
        sim.stepTick();
        const float h1 = sim.getUnitHP(c1), h2 = sim.getUnitHP(c2), h3 = sim.getUnitHP(c3);
        sim.castAbilityAtPoint(chanCaster, "ability.class.chain_lightning", 11.0f, 26.0f, 1);
        const float d1 = h1 - sim.getUnitHP(c1);
        const float d2 = h2 - sim.getUnitHP(c2);
        const float d3 = h3 - sim.getUnitHP(c3);
        WCE_EXPECT_TRUE(d1 > 0.0f && d2 > 0.0f && d3 > 0.0f);
        WCE_EXPECT_NEAR(d2, d1 * 0.7f, std::max(1.0f, d1 * 0.05f));
        WCE_EXPECT_NEAR(d3, d1 * 0.49f, std::max(1.0f, d1 * 0.05f));

        // (h) WoW party/raid support: a hero group heal covers heroes + their summons,
        //     not player-owned footmen/soldiers.
        EntityHandle healer = sim.createUnit(1, "unit.test.wow_caster", 30.0f, 50.0f);
        EntityHandle footman = sim.createUnit(1, "unit.test.wow_dummy", 32.0f, 50.0f);
        sim.stepTick();
        sim.setUnitHP(healer, 100.0f);
        sim.setUnitHP(footman, 60.0f);
        sim.castAbilityAtPoint(healer, "ability.base.holy_light", 30.0f, 50.0f, 1);
        WCE_EXPECT_TRUE(sim.getUnitHP(healer) > 120.0f);          // hero healed
        WCE_EXPECT_NEAR(sim.getUnitHP(footman), 60.0f, 0.01f);    // footman excluded from the party heal
    }

    // 19. Quest & Reward System v2: objective auto-tracking (kill/collect/visit/talk),
    //     prerequisites/level gating, turn-in flow, item/skill rewards, one-shot dialogue rewards.
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(16, 16);
        ter.regions().push_back({"region.qtest", "任务测试区", {4.0f, 4.0f, 8.0f, 8.0f}, {0.2f, 0.8f, 1.0f, 0.3f}});
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 987654));
        EntityHandle hero = sim.createUnit(1, "unit.base.hero", 12.0f, 12.0f);
        WCE_EXPECT_TRUE(hero.valid());

        // 19a. Kill objective auto-advances on enemy kills, then auto-completes with item + skill point rewards.
        QuestDef qa;
        qa.id = "quest.t.kill";
        qa.title = "清剿近战兵";
        qa.primary = true;
        qa.rewardGold = 100;
        qa.rewardExp = 50;
        qa.rewardSkillPoints = 1;
        qa.rewardItems.push_back({"item.base.potion_hp", 1});
        qa.rewardRepFaction = "faction.wow.ironforge";
        qa.rewardRepAmount = 500;
        qa.objectives.push_back({"击杀近战兵", 0, 2, false, QuestObjectiveType::Kill, "unit.base.melee"});

        // 19b. Prerequisite + turn-in gated quest (hidden until accepted via dialogue/API).
        QuestDef qb;
        qb.id = "quest.t.visit";
        qb.title = "巡视任务区";
        qb.primary = false;
        qb.discovered = false;
        qb.prereqQuestId = "quest.t.kill";
        qb.requireTurnIn = true;
        qb.rewardGold = 40;
        qb.rewardExp = 10;
        qb.objectives.push_back({"进入任务测试区", 0, 1, false, QuestObjectiveType::VisitRegion, "region.qtest"});

        // 19c. Collect objective auto-completes when the item is granted.
        QuestDef qc;
        qc.id = "quest.t.collect";
        qc.title = "收集药水";
        qc.primary = false;
        qc.discovered = false;
        qc.rewardGold = 7;
        qc.objectives.push_back({"收集生命药水", 0, 1, false, QuestObjectiveType::Collect, "item.base.potion_hp"});

        // 19d. TalkTo objective auto-completes when the dialogue opens.
        QuestDef qd;
        qd.id = "quest.t.talk";
        qd.title = "与长老交谈";
        qd.primary = false;
        qd.discovered = false;
        qd.rewardGold = 3;
        qd.objectives.push_back({"与长老对话", 0, 1, false, QuestObjectiveType::TalkTo, "dlg.qtest"});

        // 19e. Level-gated quest.
        QuestDef qe;
        qe.id = "quest.t.highlevel";
        qe.title = "高等级试炼";
        qe.primary = false;
        qe.discovered = false;
        qe.reqLevel = 5;
        qe.objectives.push_back({"任意目标", 0, 1, false});

        DialogueTreeDef dlg;
        dlg.id = "dlg.qtest";
        dlg.npcName = "测试长老";
        dlg.startNodeId = "start";
        DialogueNodeDef node;
        node.id = "start";
        node.speaker = "测试长老";
        node.bodyText = "任务测试对话";
        DialogueChoiceDef acceptChoice;
        acceptChoice.text = "[接取] 巡视任务区";
        acceptChoice.grantQuestId = "quest.t.visit";
        node.choices.push_back(acceptChoice);
        DialogueChoiceDef turnInChoice;
        turnInChoice.text = "[交付] 巡视任务区";
        turnInChoice.completeQuestId = "quest.t.visit";
        node.choices.push_back(turnInChoice);
        DialogueChoiceDef giftChoice;
        giftChoice.text = "[领取] 补给 (+50金)";
        giftChoice.rewardGold = 50;
        node.choices.push_back(giftChoice);
        dlg.nodes.push_back(std::move(node));

        sim.setInitialQuestsAndUi({qa, qb, qc, qd, qe}, {}, {});
        sim.setInitialRpgWorldSystems({dlg}, {}, {}, {});

        // Prerequisite / level gating for accepting quests.
        WCE_EXPECT_TRUE(!sim.acceptQuest("quest.t.visit", hero));   // prereq quest.t.kill not completed yet
        WCE_EXPECT_TRUE(!sim.acceptQuest("quest.t.highlevel", hero)); // reqLevel 5 > hero Lv.1
        WCE_EXPECT_TRUE(sim.acceptQuest("quest.t.collect", hero));

        // Kill objective auto progress + auto-complete rewards.
        EntityHandle m1 = sim.createUnit(2, "unit.base.melee", 13.0f, 12.0f);
        EntityHandle m2 = sim.createUnit(2, "unit.base.melee", 14.0f, 12.0f);
        const int32_t gold0 = sim.getGold(1);
        sim.dealDamage(hero, m1, 1.0e6f);
        WCE_EXPECT_TRUE(!sim.quests()[0].completed); // 1/2 kills
        WCE_EXPECT_EQ(sim.quests()[0].objectives[0].current, 1);
        sim.dealDamage(hero, m2, 1.0e6f);
        WCE_EXPECT_TRUE(sim.quests()[0].completed);
        WCE_EXPECT_TRUE(sim.getGold(1) >= gold0 + 100); // 任务金币 (+ 击杀赏金)
        WCE_EXPECT_TRUE(sim.hasItem(hero, "item.base.potion_hp"));
        WCE_EXPECT_EQ(sim.getReputation(1, "faction.wow.ironforge"), 500); // 任务声望奖励
        const auto hv = sim.inspectUnit(hero);
        WCE_EXPECT_TRUE(hv.has_value());
        if (hv) {
            // 2 次击杀赏金经验 70 + 任务经验 50 = 120 -> 升到 Lv.2 后余 20 经验
            WCE_EXPECT_EQ(hv->heroLevel, 2);
            WCE_EXPECT_EQ(hv->heroExp, 20);
            WCE_EXPECT_EQ(hv->skillPoints, 3); // 初始 1 + 升级 1 + 任务奖励 1
        }

        // Prerequisite satisfied; visit region auto progress; requireTurnIn keeps quest active until turn-in.
        WCE_EXPECT_TRUE(sim.acceptQuest("quest.t.visit", hero));
        WCE_EXPECT_TRUE(sim.setUnitPosition(hero, {6.0f, 6.0f}));
        WCE_EXPECT_TRUE(sim.stepTick());
        WCE_EXPECT_TRUE(sim.quests()[1].objectives[0].completed);
        WCE_EXPECT_TRUE(!sim.quests()[1].completed); // waiting for NPC turn-in

        // Dialogue gating: accepted quest cannot be re-accepted; turn-in is available only when objectives done.
        WCE_EXPECT_TRUE(sim.openDialogue(hero, "dlg.qtest"));
        const DialogueNodeDef* dnode = sim.currentDialogueNode();
        WCE_EXPECT_TRUE(dnode != nullptr && dnode->choices.size() == 3);
        if (dnode && dnode->choices.size() == 3) {
            WCE_EXPECT_TRUE(!sim.isDialogueChoiceAvailable(dnode->choices[0], hero));
            WCE_EXPECT_TRUE(sim.isDialogueChoiceAvailable(dnode->choices[1], hero));
            WCE_EXPECT_TRUE(sim.isDialogueChoiceAvailable(dnode->choices[2], hero));
        }
        const int32_t gold1 = sim.getGold(1);
        WCE_EXPECT_TRUE(sim.selectDialogueChoice(1)); // turn in
        WCE_EXPECT_TRUE(sim.quests()[1].completed);
        WCE_EXPECT_EQ(sim.getGold(1), gold1 + 40);

        // Collect objective auto-completes on giveItem.
        WCE_EXPECT_TRUE(sim.giveItem(hero, "item.base.potion_hp"));
        WCE_EXPECT_TRUE(sim.quests()[2].completed);

        // TalkTo objective auto-completes when opening the dialogue.
        WCE_EXPECT_TRUE(sim.acceptQuest("quest.t.talk", hero));
        WCE_EXPECT_TRUE(sim.openDialogue(hero, "dlg.qtest"));
        WCE_EXPECT_TRUE(sim.quests()[3].completed);

        // One-shot reward choice: second claim is blocked, gold not granted twice.
        WCE_EXPECT_TRUE(sim.openDialogue(hero, "dlg.qtest"));
        const int32_t gold2 = sim.getGold(1);
        WCE_EXPECT_TRUE(sim.selectDialogueChoice(2));
        WCE_EXPECT_EQ(sim.getGold(1), gold2 + 50);
        WCE_EXPECT_TRUE(sim.openDialogue(hero, "dlg.qtest"));
        const DialogueNodeDef* dnode2 = sim.currentDialogueNode();
        WCE_EXPECT_TRUE(dnode2 != nullptr && dnode2->choices.size() == 3);
        if (dnode2 && dnode2->choices.size() == 3) {
            WCE_EXPECT_TRUE(!sim.isDialogueChoiceAvailable(dnode2->choices[2], hero));
        }
        WCE_EXPECT_TRUE(!sim.selectDialogueChoice(2));
        WCE_EXPECT_EQ(sim.getGold(1), gold2 + 50);

        // Completed non-repeatable quest cannot be re-accepted; failQuest marks quest failed.
        WCE_EXPECT_TRUE(!sim.acceptQuest("quest.t.collect", hero));
        sim.failQuest("quest.t.highlevel");
        WCE_EXPECT_TRUE(sim.quests()[4].failed);
        WCE_EXPECT_TRUE(!sim.acceptQuest("quest.t.highlevel", hero));

        // Save state carries tracked quest + one-shot dialogue claims.
        const std::string saveJson = sim.saveRpgStateJson(1);
        WCE_EXPECT_TRUE(saveJson.find("used_dialogue_choices") != std::string::npos);
        WCE_EXPECT_TRUE(saveJson.find("dlg.qtest|start|2") != std::string::npos);
        WCE_EXPECT_TRUE(saveJson.find("tracked_quest") != std::string::npos);
    }

    // 32. learnAdditionalAbility appends beyond 6 slots (no slot-5 overwrite) & persists across save/load
    {
        BakedObjectDB baked = demo.objectDb.bake();
        TerrainMap ter;
        ter.resize(32, 32);
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 3201));
        sim.startGame();

        EntityHandle mage = sim.spawnHeroClass(1, "mage", 16.0f, 16.0f);
        WCE_EXPECT_TRUE(mage.valid());
        auto mv0 = sim.inspectUnit(mage);
        WCE_EXPECT_TRUE(mv0.has_value());
        const std::size_t baseCount = mv0->abilities.size();
        WCE_EXPECT_EQ(baseCount, std::size_t{12});
        const std::string lastBaseId = mv0->abilities.back().abilityId;
        WCE_EXPECT_EQ(lastBaseId, std::string("ability.mage.arcane_missiles"));

        // Learning Arcane Explosion must append without overwriting the last base ability!
        WCE_EXPECT_TRUE(sim.learnAdditionalAbility(mage, "ability.wow.arcane_explosion"));
        // Duplicate learn is rejected cleanly.
        WCE_EXPECT_TRUE(!sim.learnAdditionalAbility(mage, "ability.wow.arcane_explosion"));

        auto mv1 = sim.inspectUnit(mage);
        WCE_EXPECT_TRUE(mv1.has_value());
        WCE_EXPECT_EQ(mv1->abilities.size(), baseCount + 1);
        auto hasAbility = [](const UnitInspectorView& uv, std::string_view id) {
            return std::any_of(uv.abilities.begin(), uv.abilities.end(),
                               [&](const AbilityView& av) { return av.abilityId == id; });
        };
        WCE_EXPECT_TRUE(hasAbility(*mv1, "ability.mage.arcane_missiles"));
        WCE_EXPECT_TRUE(hasAbility(*mv1, "ability.wow.arcane_explosion"));

        // Save -> Load must preserve both base kit and learned Arcane Explosion with its upgraded rank.
        sim.addHeroExp(mage, 2000);
        WCE_EXPECT_TRUE(sim.upgradeAbility(mage, "ability.wow.arcane_explosion"));
        const std::string saveJson = sim.saveRpgStateJson(1);
        WCE_EXPECT_TRUE(saveJson.find("ability.wow.arcane_explosion") != std::string::npos);

        SimWorld sim2;
        WCE_EXPECT_TRUE(sim2.initialize(baked, ter, 3202));
        sim2.startGame();
        std::string loadErr;
        WCE_EXPECT_TRUE(sim2.loadRpgStateJson(saveJson, 1, &loadErr));
        EntityHandle loadedMage = sim2.getMainHero(1);
        WCE_EXPECT_TRUE(loadedMage.valid());
        auto mv2 = sim2.inspectUnit(loadedMage);
        WCE_EXPECT_TRUE(mv2.has_value());
        WCE_EXPECT_EQ(mv2->abilities.size(), baseCount + 1);
        WCE_EXPECT_TRUE(hasAbility(*mv2, "ability.mage.arcane_missiles"));
        WCE_EXPECT_TRUE(hasAbility(*mv2, "ability.wow.arcane_explosion"));
        int32_t loadedExtraLv = 0;
        for (const auto& av : mv2->abilities) {
            if (av.abilityId == "ability.wow.arcane_explosion") loadedExtraLv = av.level;
        }
        WCE_EXPECT_EQ(loadedExtraLv, 2);
    }

    // 33. P1 Ability Scaling Regressions:
    //     (a) Holy Nova damage receives 1/3 AoE SP scaling while its ally heal keeps full healing-power scaling.
    //     (b) Weapon-based Arcane Shot (damage_school=arcane, weapon_dmg_pct=0.95) does NOT double-dip into spellPower,
    //         while pure spells (Warlock Shadow Bolt) scale cleanly with spellPower.
    {
        ObjectDatabase p1Db = demo.objectDb;
        std::string p1Err;
        WCE_EXPECT_TRUE(p1Db.loadObjectsFromJson(R"({"objects":[
            {"id":"upgrade.test.p1_spell_pwr","kind":"upgrade","fields":{
                "max_level":2,"gold_cost":0,"lumber_cost":0,"spell_pwr_per_level":0.5}}
        ]})", false, &p1Err));
        WCE_EXPECT_TRUE(p1Db.createDerived("item.test.p1_sp_trinket", "item.base.sword_1h") != nullptr);
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_sp_trinket", "equip_slot", std::string("accessory")));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_sp_trinket", "weapon_handedness", std::string("none")));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_sp_trinket", "weapon_min_dmg", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_sp_trinket", "weapon_max_dmg", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_sp_trinket", "weapon_attack_speed", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_sp_trinket", "bonus_damage", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_sp_trinket", "bonus_str", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_sp_trinket", "bonus_attack_power", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_sp_trinket", "bonus_spell_damage", 80.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_sp_trinket", "bonus_crit", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_sp_trinket", "bonus_hit", 0.0));

        WCE_EXPECT_TRUE(p1Db.createDerived("item.test.p1_flat_bow", "item.class.rhokdelar") != nullptr);
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_flat_bow", "weapon_min_dmg", 100.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_flat_bow", "weapon_max_dmg", 100.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_flat_bow", "weapon_attack_speed", 2.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_flat_bow", "weapon_range_bonus", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_flat_bow", "bonus_agi", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_flat_bow", "bonus_str", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_flat_bow", "bonus_int", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_flat_bow", "bonus_attack_power", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_flat_bow", "bonus_crit", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_flat_bow", "bonus_crit_damage", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_flat_bow", "bonus_ranged_haste", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_flat_bow", "bonus_hit", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("item.test.p1_flat_bow", "req_hero_level", int64_t{1}));

        WCE_EXPECT_TRUE(p1Db.createDerived("unit.test.p1_dummy", "unit.base.melee") != nullptr);
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_dummy", "armor_type", std::string("unarmored")));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_dummy", "armor", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_dummy", "magic_resist", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_dummy", "max_hp", 50000.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_dummy", "hp_regen", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_dummy", "base_sta", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_dummy", "base_spi", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_dummy", "attack_damage", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_dummy", "move_speed", 0.0));

        WCE_EXPECT_TRUE(p1Db.createDerived("unit.test.p1_caster", "unit.base.hero") != nullptr);
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_caster", "crit_chance", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_caster", "base_str", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_caster", "base_agi", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_caster", "base_int", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_caster", "base_spi", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_caster", "dodge_chance", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_caster", "attack_range", 1.0));

        WCE_EXPECT_TRUE(p1Db.createDerived("unit.test.p1_hunter", "unit.hero.hunter") != nullptr);
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_hunter", "crit_chance", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_hunter", "base_str", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_hunter", "base_agi", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_hunter", "base_int", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_hunter", "base_spi", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_hunter", "dodge_chance", 0.0));
        WCE_EXPECT_TRUE(p1Db.setField("unit.test.p1_hunter", "attack_range", 1.0));

        TerrainMap p1Ter;
        p1Ter.resize(40, 40);
        SimWorld p1Sim;
        WCE_EXPECT_TRUE(p1Sim.initialize(p1Db.bake(), p1Ter, 3301));
        p1Sim.startGame();

        // (a) Holy Nova: 1/3 AoE SP coefficient on damage (+22.67), full 2.0 * 0.85 healing-power coeff on heal (+136.0).
        //     Hero group heals cover heroes/summons only (collectSupport -> isPartySupportTarget), so use a hero ally.
        EntityHandle caster = p1Sim.createUnit(1, "unit.test.p1_caster", 10.0f, 8.0f);
        EntityHandle ally = p1Sim.createUnit(1, "unit.test.p1_caster", 10.0f, 6.0f);
        EntityHandle foeA = p1Sim.createUnit(2, "unit.test.p1_dummy", 10.0f, 11.0f);
        WCE_EXPECT_TRUE(caster.valid() && ally.valid() && foeA.valid());
        p1Sim.setUnitHold(ally, true);
        p1Sim.setUnitMaxHP(ally, 50000.0f);
        p1Sim.setUnitSchoolResist(foeA, DamageSchool::Arcane, 0.0f);
        p1Sim.setUnitHP(ally, 1000.0f);
        WCE_EXPECT_TRUE(p1Sim.stepTick());

        const float foeA0 = p1Sim.getUnitHP(foeA);
        const float ally0 = p1Sim.getUnitHP(ally);
        p1Sim.castAbilityAtPoint(caster, "ability.class.holy_nova", 10.0f, 8.0f, 1);
        const float hnDmgBase = foeA0 - p1Sim.getUnitHP(foeA);
        const float hnHealBase = p1Sim.getUnitHP(ally) - ally0;
        WCE_EXPECT_TRUE(hnDmgBase > 50.0f && hnHealBase > 80.0f);

        WCE_EXPECT_TRUE(p1Sim.equipItemDirect(caster, "item.test.p1_sp_trinket"));
        p1Sim.setUnitHP(ally, 1000.0f);
        p1Sim.setUnitHP(foeA, 50000.0f);
        p1Sim.castAbilityAtPoint(caster, "ability.class.holy_nova", 10.0f, 8.0f, 1);
        const float hnDmgBoosted = 50000.0f - p1Sim.getUnitHP(foeA);
        const float hnHealBoosted = p1Sim.getUnitHP(ally) - 1000.0f;
        const float hnDmgDelta = hnDmgBoosted - hnDmgBase;
        const float hnHealDelta = hnHealBoosted - hnHealBase;
        WCE_EXPECT_NEAR(hnDmgDelta, 80.0f * 0.85f / 3.0f, 1.5f);
        WCE_EXPECT_TRUE(hnDmgDelta < 80.0f * 0.85f * 0.5f);
        WCE_EXPECT_NEAR(hnHealDelta, 80.0f * 2.0f * 0.85f, 2.0f);

        // (b) Arcane Shot ignores spellPower multiplier (weapon_dmg_pct=0.95), whereas pure Shadow Bolt doubles at 2.0x.
        EntityHandle hunter = p1Sim.createUnit(1, "unit.test.p1_hunter", 24.0f, 10.0f);
        EntityHandle pureCaster = p1Sim.createUnit(1, "unit.test.p1_caster", 24.0f, 24.0f);
        EntityHandle arcTgtA = p1Sim.createUnit(2, "unit.test.p1_dummy", 30.0f, 10.0f);
        EntityHandle sbTgtA = p1Sim.createUnit(2, "unit.test.p1_dummy", 30.0f, 24.0f);
        WCE_EXPECT_TRUE(hunter.valid() && pureCaster.valid() && arcTgtA.valid() && sbTgtA.valid());
        p1Sim.setUnitHold(hunter, true);
        p1Sim.setUnitHold(pureCaster, true);
        WCE_EXPECT_TRUE(p1Sim.equipItemDirect(hunter, "item.test.p1_flat_bow"));
        p1Sim.setUnitSchoolResist(arcTgtA, DamageSchool::Arcane, 0.0f);
        p1Sim.setUnitSchoolResist(sbTgtA, DamageSchool::Shadow, 0.0f);
        WCE_EXPECT_TRUE(p1Sim.stepTick());
        WCE_EXPECT_NEAR(p1Sim.inspectUnit(hunter)->spellPower, 1.0f, 0.01f);

        const float arcA0 = p1Sim.getUnitHP(arcTgtA);
        const float sbA0 = p1Sim.getUnitHP(sbTgtA);
        p1Sim.castAbilityAtPoint(hunter, "ability.hunter.arcane_shot", 30.0f, 10.0f, 1);
        p1Sim.castAbilityAtPoint(pureCaster, "ability.warlock.shadow_bolt", 30.0f, 24.0f, 1);
        for (int t = 0; t < 45; ++t) WCE_EXPECT_TRUE(p1Sim.stepTick());
        const float arcBase = arcA0 - p1Sim.getUnitHP(arcTgtA);
        const float sbBase = sbA0 - p1Sim.getUnitHP(sbTgtA);
        WCE_EXPECT_TRUE(arcBase > 100.0f && sbBase > 10.0f);

        WCE_EXPECT_TRUE(p1Sim.researchUpgrade(1, "upgrade.test.p1_spell_pwr"));
        WCE_EXPECT_TRUE(p1Sim.researchUpgrade(1, "upgrade.test.p1_spell_pwr"));
        WCE_EXPECT_NEAR(p1Sim.inspectUnit(hunter)->spellPower, 2.0f, 0.01f);
        WCE_EXPECT_NEAR(p1Sim.inspectUnit(pureCaster)->spellPower, 2.0f, 0.01f);

        p1Sim.setUnitHP(arcTgtA, 50000.0f);
        p1Sim.setUnitHP(sbTgtA, 50000.0f);
        p1Sim.castAbilityAtPoint(hunter, "ability.hunter.arcane_shot", 30.0f, 10.0f, 1);
        p1Sim.castAbilityAtPoint(pureCaster, "ability.warlock.shadow_bolt", 30.0f, 24.0f, 1);
        for (int t = 0; t < 45; ++t) WCE_EXPECT_TRUE(p1Sim.stepTick());
        const float arcBoosted = 50000.0f - p1Sim.getUnitHP(arcTgtA);
        const float sbBoosted = 50000.0f - p1Sim.getUnitHP(sbTgtA);

        WCE_EXPECT_NEAR(arcBoosted, arcBase, 0.5f);
        WCE_EXPECT_NEAR(sbBoosted, sbBase * 2.0f, 1.5f);
    }

    std::filesystem::remove(tmpWmap);
    std::cout << "test_sim_determinism finished (hash=" << hashA << ", score=" << scoreA
              << ") with " << wce::test::gFailures << " failures.\n";
    return wce::test::gFailures == 0 ? 0 : 1;
}
