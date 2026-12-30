#include "SimCore/SimWorld.hpp"
#include "TestHarness.hpp"

#include <filesystem>
#include <memory>
#include <string>

using namespace wce;

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    ObjectDatabase db;
    WCE_EXPECT_TRUE(db.loadSchemaFile(schemaDir / "object_schema.json"));
    WCE_EXPECT_TRUE(db.loadObjectsFile(schemaDir / "builtin_prototypes.json", true));
    WCE_EXPECT_TRUE(db.loadObjectsFile(schemaDir / "class_prototypes.json", true));
    WCE_EXPECT_TRUE(db.loadObjectsFile(schemaDir / "wow_content_pack.json", true));

    // Derived monster prototypes with hand-picked ability books so the AI's situational
    // ability choice is observable (slot 0 = damage spell, slot 1 = situational spell).
    ObjectDatabase mobDb = db;
    WCE_EXPECT_TRUE(mobDb.createDerived("unit.test.heal_mob", "unit.base.melee") != nullptr);
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.heal_mob", "ability_list",
                                   std::string("ability.class.frost_shock,ability.base.holy_light")));
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.heal_mob", "ai_profile", std::string("guard_leash")));
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.heal_mob", "max_hp", 400.0));
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.heal_mob", "acquire_range", 10.0));

    WCE_EXPECT_TRUE(mobDb.createDerived("unit.test.interrupt_mob", "unit.base.melee") != nullptr);
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.interrupt_mob", "ability_list",
                                   std::string("ability.class.frost_shock,ability.mage.counterspell")));
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.interrupt_mob", "ai_profile", std::string("guard_leash")));
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.interrupt_mob", "acquire_range", 9.0));
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.interrupt_mob", "max_hp", 400.0));

    WCE_EXPECT_TRUE(mobDb.createDerived("unit.test.kiter", "unit.base.ranged") != nullptr);
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.kiter", "ability_list", std::string("")));
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.kiter", "ai_profile", std::string("guard_leash")));
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.kiter", "max_hp", 4000.0));

    WCE_EXPECT_TRUE(mobDb.createDerived("unit.test.zone_mob", "unit.base.melee") != nullptr);
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.zone_mob", "ability_list", std::string("")));
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.zone_mob", "ai_profile", std::string("guard_leash")));
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.zone_mob", "max_hp", 4000.0));

    WCE_EXPECT_TRUE(mobDb.createDerived("unit.test.target_dummy", "unit.base.melee") != nullptr);
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.target_dummy", "ability_list", std::string("")));
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.target_dummy", "ai_profile", std::string("static_turret")));
    WCE_EXPECT_TRUE(mobDb.setField("unit.test.target_dummy", "max_hp", 50000.0));

    const BakedObjectDB mobBaked = mobDb.bake();

    auto makeWorld = [&](uint32_t seed) {
        auto sim = std::make_unique<SimWorld>();
        TerrainMap ter;
        ter.resize(40, 40);
        ter.rebuildWalkabilityFromCliffs();
        WCE_EXPECT_TRUE(sim->initialize(mobBaked, ter, seed));
        sim->startGame();
        return sim;
    };

    // 1. Wounded monster heals itself first, even though its book slot 0 is a damage spell.
    {
        auto sim = makeWorld(9001);
        sim->spawnHeroClass(1, "warrior", 18.0f, 10.0f);
        EntityHandle mob = sim->createUnit(2, "unit.test.heal_mob", 10.0f, 10.0f);
        sim->setUnitHP(mob, 160.0f); // 40% of 400, before the monster takes its first think
        const float hpBefore = sim->getUnitHP(mob);
        for (int t = 0; t < 20; ++t) WCE_EXPECT_TRUE(sim->stepTick());
        WCE_EXPECT_TRUE(sim->getUnitHP(mob) > hpBefore + 40.0f);
        auto mv = sim->inspectUnit(mob);
        WCE_EXPECT_TRUE(mv.has_value());
        WCE_EXPECT_TRUE(mv->abilities.size() >= 2);
        WCE_EXPECT_TRUE(mv->abilities[1].cooldownSec > 0.0f); // holy_light was the cast that happened
    }

    // 2. Healthy monster does not waste its heal: it falls back to book order (slot 0 damage).
    {
        auto sim = makeWorld(9002);
        WCE_EXPECT_TRUE(sim->spawnHeroClass(1, "warrior", 18.0f, 10.0f).valid());
        EntityHandle mob = sim->createUnit(2, "unit.test.heal_mob", 10.0f, 10.0f);
        for (int t = 0; t < 30; ++t) WCE_EXPECT_TRUE(sim->stepTick());
        auto mv = sim->inspectUnit(mob);
        WCE_EXPECT_TRUE(mv.has_value());
        WCE_EXPECT_TRUE(mv->abilities.size() >= 2);
        WCE_EXPECT_NEAR(mv->abilities[1].cooldownSec, 0.0f, 0.01f);
        WCE_EXPECT_TRUE(mv->abilities[0].cooldownSec > 0.0f);
    }

    // 3. A hero's interruptible cast is interrupted: the monster prefers its interrupt (slot 1)
    //    over its in-range damage spell (slot 0).
    {
        auto sim = makeWorld(9003);
        EntityHandle caster = sim->spawnHeroClass(1, "mage", 20.0f, 10.0f);
        EntityHandle mob = sim->createUnit(2, "unit.test.interrupt_mob", 14.0f, 10.0f);
        EntityHandle dummy = sim->createUnit(2, "unit.test.target_dummy", 24.0f, 10.0f);
        WCE_EXPECT_TRUE(sim->castAbilitySlot(caster, 3, 24.0f, 10.0f)); // pyroblast, 1.2s channel
        auto during = sim->inspectUnit(caster);
        WCE_EXPECT_TRUE(during.has_value());
        WCE_EXPECT_TRUE(during->isCasting);
        for (int t = 0; t < 20; ++t) WCE_EXPECT_TRUE(sim->stepTick());
        auto after = sim->inspectUnit(caster);
        WCE_EXPECT_TRUE(after.has_value());
        WCE_EXPECT_TRUE(!after->isCasting);
        WCE_EXPECT_TRUE(after->schoolLockoutSec[static_cast<std::size_t>(DamageSchool::Fire)] > 0.0f);
        auto mv = sim->inspectUnit(mob);
        WCE_EXPECT_TRUE(mv.has_value());
        WCE_EXPECT_TRUE(mv->abilities.size() >= 2);
        WCE_EXPECT_TRUE(mv->abilities[1].cooldownSec > 0.0f);
    }

    // 4. Monsters step out of hostile ground zones instead of standing in them.
    {
        auto sim = makeWorld(9004);
        EntityHandle caster = sim->spawnHeroClass(1, "mage", 6.0f, 6.0f);
        EntityHandle mob = sim->createUnit(2, "unit.test.zone_mob", 20.0f, 20.0f);
        WCE_EXPECT_TRUE(sim->stepTick());
        sim->castAbilityAtPoint(caster, "ability.wow.blizzard", 20.0f, 20.0f, 1);
        float mx = 0.0f, my = 0.0f;
        WCE_EXPECT_TRUE(sim->getUnitPos(mob, mx, my));
        const float d0 = Vec2::distance({mx, my}, {20.0f, 20.0f});
        for (int t = 0; t < 60; ++t) WCE_EXPECT_TRUE(sim->stepTick());
        WCE_EXPECT_TRUE(sim->getUnitPos(mob, mx, my));
        const float d1 = Vec2::distance({mx, my}, {20.0f, 20.0f});
        WCE_EXPECT_TRUE(d1 > d0 + 2.0f);
    }

    // 5. Ranged monsters back off while continuing to fire when something crowds them.
    {
        auto sim = makeWorld(9005);
        EntityHandle hero = sim->spawnHeroClass(1, "warrior", 20.6f, 20.0f);
        EntityHandle mob = sim->createUnit(2, "unit.test.kiter", 20.0f, 20.0f);
        WCE_EXPECT_TRUE(sim->stepTick());
        float hx = 0.0f, hy = 0.0f, mx = 0.0f, my = 0.0f;
        WCE_EXPECT_TRUE(sim->getUnitPos(hero, hx, hy));
        WCE_EXPECT_TRUE(sim->getUnitPos(mob, mx, my));
        const float d0 = Vec2::distance({mx, my}, {hx, hy});
        for (int t = 0; t < 45; ++t) WCE_EXPECT_TRUE(sim->stepTick());
        WCE_EXPECT_TRUE(sim->getUnitPos(hero, hx, hy));
        WCE_EXPECT_TRUE(sim->getUnitPos(mob, mx, my));
        const float d1 = Vec2::distance({mx, my}, {hx, hy});
        WCE_EXPECT_TRUE(d1 > d0 + 1.5f);
    }

    // 6. Smarter monster AI stays deterministic: same seed => identical world hash.
    {
        auto run = [&]() -> uint64_t {
            auto sim = makeWorld(9006);
            sim->spawnHeroClass(1, "mage", 12.0f, 10.0f);
            sim->createUnit(2, "unit.test.interrupt_mob", 18.0f, 10.0f);
            sim->createUnit(2, "unit.test.kiter", 24.0f, 10.0f);
            for (int t = 0; t < 90; ++t) sim->stepTick();
            return sim->computeWorldHash();
        };
        WCE_EXPECT_EQ(run(), run());
    }

    // 7. New Boss interruptible casts: Archimonde's Doom Guard Rain & Kel'Thuzad's Frostbolt Volley.
    {
        // 7a. Interrupting Archimonde's Doom Guard Rain locks Fire school and prevents Infernal summon.
        auto sim = makeWorld(9007);
        EntityHandle mage = sim->spawnHeroClass(1, "mage", 14.0f, 16.0f);
        EntityHandle arch = sim->createUnit(2, "unit.boss.archimonde", 22.0f, 16.0f);
        WCE_EXPECT_TRUE(mage.valid() && arch.valid());
        WCE_EXPECT_TRUE(sim->stepTick());
        const std::size_t aliveBefore = sim->aliveUnitCount();
        sim->castAbilityAtPoint(arch, "ability.boss.doom_guard_rain", 14.0f, 16.0f, 1);
        auto during = sim->inspectUnit(arch);
        WCE_EXPECT_TRUE(during.has_value());
        WCE_EXPECT_TRUE(during->isCasting);
        WCE_EXPECT_TRUE(during->castInterruptible);
        WCE_EXPECT_EQ(during->castAbilityId, std::string("ability.boss.doom_guard_rain"));

        sim->castAbilityAtPoint(mage, "ability.mage.counterspell", 22.0f, 16.0f, 1);
        auto after = sim->inspectUnit(arch);
        WCE_EXPECT_TRUE(after.has_value());
        WCE_EXPECT_TRUE(!after->isCasting);
        WCE_EXPECT_TRUE(after->schoolLockoutSec[static_cast<std::size_t>(DamageSchool::Fire)] > 0.0f);
        // Advance past the 1.4s cast time to confirm no Infernal Golem was summoned after interrupt.
        for (int t = 0; t < 50; ++t) WCE_EXPECT_TRUE(sim->stepTick());
        WCE_EXPECT_EQ(sim->aliveUnitCount(), aliveBefore);
    }
    {
        // 7b. Kel'Thuzad auto-casts Frostbolt Volley via Boss AI and can be interrupted to lock Frost school.
        auto sim = makeWorld(9008);
        EntityHandle mage = sim->spawnHeroClass(1, "mage", 14.0f, 16.0f);
        EntityHandle kt = sim->createUnit(2, "unit.boss.kelthuzad", 22.0f, 16.0f);
        WCE_EXPECT_TRUE(mage.valid() && kt.valid());
        bool sawFrostVolleyCast = false;
        for (int t = 0; t < 40; ++t) {
            WCE_EXPECT_TRUE(sim->stepTick());
            auto view = sim->inspectUnit(kt);
            if (view && view->isCasting && view->castAbilityId == "ability.boss.frost_bolt_volley") {
                sawFrostVolleyCast = true;
                WCE_EXPECT_TRUE(view->castInterruptible);
                break;
            }
        }
        WCE_EXPECT_TRUE(sawFrostVolleyCast);
        float kx = 0.0f, ky = 0.0f;
        WCE_EXPECT_TRUE(sim->getUnitPos(kt, kx, ky));
        sim->castAbilityAtPoint(mage, "ability.mage.counterspell", kx, ky, 1);
        auto after = sim->inspectUnit(kt);
        WCE_EXPECT_TRUE(after.has_value());
        WCE_EXPECT_TRUE(!after->isCasting);
        WCE_EXPECT_TRUE(after->schoolLockoutSec[static_cast<std::size_t>(DamageSchool::Frost)] > 0.0f);
    }

    // 8. Plague Alchemist auto-casts interruptible Plague Cloud (zone_dot), applying poison and multi-pulse damage.
    {
        auto sim = makeWorld(9009);
        EntityHandle dummy = sim->createUnit(1, "unit.test.target_dummy", 20.0f, 20.0f);
        EntityHandle alch = sim->createUnit(2, "unit.dgn.strath_plague_alchemist", 14.0f, 20.0f);
        WCE_EXPECT_TRUE(dummy.valid() && alch.valid());

        bool sawPlagueCast = false;
        for (int t = 0; t < 30; ++t) {
            WCE_EXPECT_TRUE(sim->stepTick());
            auto av = sim->inspectUnit(alch);
            if (av && av->isCasting && av->castAbilityId == "ability.creep.plague_cloud") {
                sawPlagueCast = true;
                WCE_EXPECT_TRUE(av->castInterruptible);
                break;
            }
        }
        WCE_EXPECT_TRUE(sawPlagueCast);

        // Wait for the 1.1s cast to complete and land the initial zone_dot pulse + poison debuff.
        bool castFinished = false;
        for (int t = 0; t < 45; ++t) {
            WCE_EXPECT_TRUE(sim->stepTick());
            auto av = sim->inspectUnit(alch);
            if (av && !av->isCasting) {
                castFinished = true;
                break;
            }
        }
        WCE_EXPECT_TRUE(castFinished);

        // Move alchemist out of attack range so subsequent HP loss comes solely from sustained zone_dot + poison.
        sim->setUnitPosition(alch, {2.0f, 2.0f});
        const float hpAfterLanding = sim->getUnitHP(dummy);
        auto dv0 = sim->inspectUnit(dummy);
        WCE_EXPECT_TRUE(dv0.has_value());
        WCE_EXPECT_TRUE(!dv0->activeBuffs.empty());

        for (int t = 0; t < 45; ++t) WCE_EXPECT_TRUE(sim->stepTick());
        const float hpAfterPulse2 = sim->getUnitHP(dummy);
        WCE_EXPECT_TRUE(hpAfterPulse2 < hpAfterLanding - 10.0f);
    }

    // 9. Boss & class summons (Onyx Whelp, Phoenix, Infernal Golem) auto-cast their configured abilities.
    {
        struct SummonCase {
            const char* protoId;
            std::size_t minAbilities;
        };
        const SummonCase cases[] = {
            {"unit.summon.onyx_whelp", 1},
            {"unit.summon.phoenix", 2},
            {"unit.wow.infernal_golem", 2},
        };
        uint32_t seed = 9010;
        for (const auto& sc : cases) {
            auto sim = makeWorld(seed++);
            EntityHandle dummy = sim->createUnit(1, "unit.test.target_dummy", 20.0f, 20.0f);
            EntityHandle sum = sim->createUnit(2, sc.protoId, 17.5f, 20.0f);
            WCE_EXPECT_TRUE(dummy.valid() && sum.valid());

            auto initialView = sim->inspectUnit(sum);
            WCE_EXPECT_TRUE(initialView.has_value());
            WCE_EXPECT_TRUE(initialView->abilities.size() >= sc.minAbilities);

            bool castAny = false;
            for (int t = 0; t < 90; ++t) {
                WCE_EXPECT_TRUE(sim->stepTick());
                auto mv = sim->inspectUnit(sum);
                if (mv) {
                    if (mv->isCasting) castAny = true;
                    for (const auto& av : mv->abilities) {
                        if (av.cooldownSec > 0.0f) castAny = true;
                    }
                }
                if (castAny) break;
            }
            WCE_EXPECT_TRUE(castAny);
        }
    }

    // 10. Multi-source overlapping stuns advance DR (1 -> 2 -> 3 -> Immune) and never stun-lock.
    {
        auto sim = makeWorld(9020);
        EntityHandle hero = sim->spawnHeroClass(1, "warrior", 18.0f, 18.0f);
        // Place sources far outside War Stomp / aggro range so monster AI never injects extra stuns mid-test.
        EntityHandle m1 = sim->createUnit(2, "unit.dgn.ogre_mauler", 2.0f, 2.0f);
        EntityHandle m2 = sim->createUnit(2, "unit.dgn.ogre_mauler", 34.0f, 2.0f);
        EntityHandle m3 = sim->createUnit(2, "unit.dgn.ogre_mauler", 2.0f, 34.0f);
        EntityHandle m4 = sim->createUnit(2, "unit.dgn.ogre_mauler", 34.0f, 34.0f);
        WCE_EXPECT_TRUE(hero.valid() && m1.valid() && m2.valid() && m3.valid() && m4.valid());

        // Apply 4 overlapping stuns from 4 distinct monsters while the first stun is still active.
        sim->addBuffFromSource(m1, hero, "buff.base.stun", 2.0f);
        WCE_EXPECT_EQ(sim->getDrStage(hero, DrCategory::Stun), 1);
        for (int t = 0; t < 10; ++t) WCE_EXPECT_TRUE(sim->stepTick()); // still stunned

        sim->addBuffFromSource(m2, hero, "buff.base.stun", 2.0f);
        WCE_EXPECT_EQ(sim->getDrStage(hero, DrCategory::Stun), 2);
        for (int t = 0; t < 10; ++t) WCE_EXPECT_TRUE(sim->stepTick()); // still stunned

        sim->addBuffFromSource(m3, hero, "buff.base.stun", 2.0f);
        WCE_EXPECT_EQ(sim->getDrStage(hero, DrCategory::Stun), 3);

        // Wait for remaining stun to expire; then m4's stun must be DR-immune and not re-stun.
        for (int t = 0; t < 50; ++t) WCE_EXPECT_TRUE(sim->stepTick());
        sim->addBuffFromSource(m4, hero, "buff.base.stun", 2.0f);
        bool heroStunnedAfterDrImmune = false;
        for (const auto& u : sim->buildSnapshotNow().units) {
            if (u.handle == hero) heroStunnedAfterDrImmune = u.isStunned;
        }
        WCE_EXPECT_TRUE(!heroStunnedAfterDrImmune);
        WCE_EXPECT_EQ(sim->getDrStage(hero, DrCategory::Stun), 3);
    }

    // 11. Pack opening cast stagger: 4 clustered casters do not all fire on the exact same tick,
    //     yet all 4 eventually cast over the staggered window.
    {
        auto sim = makeWorld(9021);
        EntityHandle dummy = sim->createUnit(1, "unit.test.target_dummy", 20.0f, 20.0f);
        EntityHandle pack[4] = {
            sim->createUnit(2, "unit.dgn.scarlet_arcanist", 14.0f, 18.0f),
            sim->createUnit(2, "unit.dgn.scarlet_arcanist", 14.0f, 19.5f),
            sim->createUnit(2, "unit.dgn.scarlet_arcanist", 14.0f, 21.0f),
            sim->createUnit(2, "unit.dgn.scarlet_arcanist", 14.0f, 22.5f),
        };
        WCE_EXPECT_TRUE(dummy.valid());
        auto startedCast = [&](EntityHandle h) {
            auto mv = sim->inspectUnit(h);
            if (!mv) return false;
            if (mv->isCasting) return true;
            for (const auto& av : mv->abilities) {
                if (av.cooldownSec > 0.0f) return true;
            }
            return false;
        };

        // After 10 ticks, only the lead caster (index 0) should have opened cast; peers are staggered.
        for (int t = 0; t < 10; ++t) WCE_EXPECT_TRUE(sim->stepTick());
        WCE_EXPECT_TRUE(startedCast(pack[0]));
        WCE_EXPECT_TRUE(!startedCast(pack[3]));

        // After 70 more ticks (~2.67s total), all 4 pack casters have engaged their abilities.
        for (int t = 0; t < 70; ++t) WCE_EXPECT_TRUE(sim->stepTick());
        for (int i = 0; i < 4; ++i) {
            WCE_EXPECT_TRUE(startedCast(pack[i]));
        }
    }

    // 12. Dungeon balance check: all 13 themes keep boss-room guards <= 3 and avoid heavy elite-rank
    //     inversion in trash rooms; molten_core_brute no longer carries chain-stun earthquake.
    {
        const auto* bruteProto = mobBaked.getUnitById(ProtoId("unit.dgn.molten_core_brute"));
        WCE_EXPECT_TRUE(bruteProto != nullptr);
        if (bruteProto) {
            bool hasEarthquake = false;
            for (const auto& ab : bruteProto->abilityList) {
                if (ab == "ability.wow.earthquake") hasEarthquake = true;
            }
            WCE_EXPECT_TRUE(!hasEarthquake);
        }

        for (int ti = 0; ti < kDungeonThemeCount; ++ti) {
            auto layout = DungeonGenerator::Generate(static_cast<DungeonTheme>(ti), 1,
                                                     DungeonDifficulty::Normal, Affix_None, 9030ULL + ti);
            const DungeonRoom& bossRoom = layout.runState.rooms[1];
            int bossRoomGuards = 0;
            for (const auto& up : layout.terrain.unitPlacements()) {
                if (up.owner != 7) continue;
                const auto* uProto = mobBaked.getUnitById(ProtoId(up.protoId));
                WCE_EXPECT_TRUE(uProto != nullptr);
                if (!uProto) continue;
                if (bossRoom.bounds.contains({up.x, up.y}) && uProto->aiProfile != AIProfile::BossCaster) {
                    ++bossRoomGuards;
                }
            }
            WCE_EXPECT_TRUE(bossRoomGuards >= 2 && bossRoomGuards <= 3);

            // Check that no combat room in any theme spawns 1,000+ HP rare_elite/heavy brute tanks as trash.
            for (std::size_t ri = 2; ri < layout.runState.rooms.size(); ++ri) {
                const DungeonRoom& r = layout.runState.rooms[ri];
                if (r.kind != "combat") continue;
                for (const auto& up : layout.terrain.unitPlacements()) {
                    if (up.owner != 7 || !r.bounds.contains({up.x, up.y})) continue;
                    const auto* uProto = mobBaked.getUnitById(ProtoId(up.protoId));
                    if (uProto) {
                        WCE_EXPECT_TRUE(uProto->maxHp < 1000.0f);
                    }
                }
            }
        }

        // Verify Serpentshrine Cavern combat rooms feature Water Elementals & Treants,
        // and Sunwell Plateau differs from Black Temple trash pool.
        auto ssc = DungeonGenerator::Generate(DungeonTheme::SerpentshrineCavern, 1,
                                              DungeonDifficulty::Normal, Affix_None, 9050ULL);
        bool sscHasWaterElem = false, sscHasTreant = false;
        for (const auto& up : ssc.terrain.unitPlacements()) {
            if (up.protoId == "unit.summon.water_elemental") sscHasWaterElem = true;
            if (up.protoId == "unit.wow.treant") sscHasTreant = true;
        }
        WCE_EXPECT_TRUE(sscHasWaterElem);
        WCE_EXPECT_TRUE(sscHasTreant);

        auto bt = DungeonGenerator::Generate(DungeonTheme::BlackTemple, 1,
                                             DungeonDifficulty::Normal, Affix_None, 9051ULL);
        auto swp = DungeonGenerator::Generate(DungeonTheme::SunwellPlateau, 1,
                                              DungeonDifficulty::Normal, Affix_None, 9052ULL);
        bool btHasAcolyte = false, swpHasArcanist = false, swpHasAcolyte = false;
        for (const auto& up : bt.terrain.unitPlacements()) {
            if (up.protoId == "unit.dgn.bt_shadow_acolyte") btHasAcolyte = true;
        }
        for (const auto& up : swp.terrain.unitPlacements()) {
            if (up.protoId == "unit.dgn.scarlet_arcanist") swpHasArcanist = true;
            if (up.protoId == "unit.dgn.bt_shadow_acolyte") swpHasAcolyte = true;
        }
        WCE_EXPECT_TRUE(btHasAcolyte && swpHasArcanist && !swpHasAcolyte);

        // Verify Scarlet Monastery uses Scarlet High Commander and Stratholme uses Tichondrius.
        auto sm = DungeonGenerator::Generate(DungeonTheme::ScarletMonastery, 1,
                                             DungeonDifficulty::Normal, Affix_None, 9053ULL);
        auto st = DungeonGenerator::Generate(DungeonTheme::Stratholme, 1,
                                             DungeonDifficulty::Normal, Affix_None, 9054ULL);
        bool smHasCommander = false, stHasTichondrius = false;
        for (const auto& up : sm.terrain.unitPlacements()) {
            if (up.protoId == "unit.boss.scarlet_commander") smHasCommander = true;
        }
        for (const auto& up : st.terrain.unitPlacements()) {
            if (up.protoId == "unit.boss.tichondrius") stHasTichondrius = true;
        }
        WCE_EXPECT_TRUE(smHasCommander);
        WCE_EXPECT_TRUE(stHasTichondrius);
    }

    // 13. Scarlet High Commander heals when wounded via interruptible Holy Mend, and Counterspell locks Arcane.
    {
        auto sim = makeWorld(9060);
        EntityHandle mage = sim->spawnHeroClass(1, "mage", 14.0f, 16.0f);
        EntityHandle cmd = sim->createUnit(2, "unit.boss.scarlet_commander", 19.0f, 16.0f);
        WCE_EXPECT_TRUE(mage.valid() && cmd.valid());
        sim->setUnitHP(cmd, 1100.0f); // ~52% HP -> triggers high-priority self_heal (scarlet_holy_mend)
        bool sawHolyMend = false;
        for (int t = 0; t < 40; ++t) {
            WCE_EXPECT_TRUE(sim->stepTick());
            auto cv = sim->inspectUnit(cmd);
            if (cv && cv->isCasting && cv->castAbilityId == "ability.boss.scarlet_holy_mend") {
                sawHolyMend = true;
                WCE_EXPECT_TRUE(cv->castInterruptible);
                break;
            }
        }
        WCE_EXPECT_TRUE(sawHolyMend);
        float cx = 0.0f, cy = 0.0f;
        WCE_EXPECT_TRUE(sim->getUnitPos(cmd, cx, cy));
        sim->castAbilityAtPoint(mage, "ability.mage.counterspell", cx, cy, 1);
        auto after = sim->inspectUnit(cmd);
        WCE_EXPECT_TRUE(after.has_value());
        WCE_EXPECT_TRUE(!after->isCasting);
        WCE_EXPECT_TRUE(after->schoolLockoutSec[static_cast<std::size_t>(DamageSchool::Arcane)] > 0.0f);
    }

    // 14. Stuck ReturnLeash recovery: a guard_leash monster blocked from walking back to homePos
    //     releases locked attackers immediately and teleports home to exit ReturnLeash within ~5s,
    //     preventing infinite invulnerable evade loops where melee heroes swing forever for 0 damage.
    {
        auto sim = std::make_unique<SimWorld>();
        TerrainMap ter;
        ter.resize(40, 40);
        ter.rebuildWalkabilityFromCliffs();
        // Build an impassable wall along x = 15 separating homePos (10, 10) from the monster at (22, 10).
        for (int32_t ty = 0; ty < 40; ++ty) {
            ter.setBlocked(15, ty, true);
        }
        WCE_EXPECT_TRUE(sim->initialize(mobBaked, ter, 9070));
        sim->startGame();

        EntityHandle war = sim->spawnHeroClass(1, "warrior", 24.0f, 10.0f);
        EntityHandle mob = sim->createUnit(2, "unit.test.zone_mob", 22.0f, 10.0f);
        WCE_EXPECT_TRUE(war.valid() && mob.valid());
        WCE_EXPECT_TRUE(sim->setAIHome(mob, 10.0f, 10.0f));
        WCE_EXPECT_TRUE(sim->setAILeashRange(mob, 8.0f));
        sim->orderAttackUnit(war, mob);

        // Step a few ticks until the monster detects it is beyond leashRange and enters ReturnLeash.
        for (int t = 0; t < 15; ++t) WCE_EXPECT_TRUE(sim->stepTick());
        WCE_EXPECT_EQ(sim->getUnitAIState(mob), std::string("ReturnLeash"));
        // Warrior's attack lock onto the evading monster must have been cleared.
        auto wv = sim->inspectUnit(war);
        WCE_EXPECT_TRUE(wv.has_value());
        WCE_EXPECT_TRUE(!wv->currentTarget.valid());

        // Advance past the 150-tick (5s) ReturnLeash timeout: monster must teleport back to homePos and become Idle.
        for (int t = 0; t < 165; ++t) WCE_EXPECT_TRUE(sim->stepTick());
        WCE_EXPECT_EQ(sim->getUnitAIState(mob), std::string("Idle"));
        float mx = 0.0f, my = 0.0f;
        WCE_EXPECT_TRUE(sim->getUnitPos(mob, mx, my));
        WCE_EXPECT_TRUE(Vec2::distance({mx, my}, {10.0f, 10.0f}) < 1.5f);
    }

    // 15. Boss leash rules: 2x world boss leash, retarget in-territory enemies instead of evading, dungeon bosses never leash.
    {
        auto sim = makeWorld(6015);
        EntityHandle boss = sim->createUnit(7, "unit.base.boss_warlord", 20.0f, 20.0f);
        WCE_EXPECT_TRUE(boss.valid());
        const float defaultLeash = sim->getAILeashRange(boss);
        WCE_EXPECT_NEAR(defaultLeash, 21.0f, 0.01f); // base prototype 10.5 doubled for world bosses

        sim->setAILeashRange(boss, 12.0f);
        sim->setAIHome(boss, 20.0f, 20.0f);
        EntityHandle insideHero = sim->spawnHeroClass(1, "warrior", 20.0f, 25.0f);
        EntityHandle kiterHero = sim->spawnHeroClass(2, "mage", 20.0f, 37.0f); // 17m from home (> 12m leash)
        WCE_EXPECT_TRUE(insideHero.valid() && kiterHero.valid());
        sim->addBuff(insideHero, "buff.base.divine_shield", 60.0f);
        sim->addBuff(kiterHero, "buff.base.divine_shield", 60.0f);
        sim->addBuff(boss, "buff.base.divine_shield", 60.0f);
        sim->setUnitPosition(boss, {20.0f, 33.0f});
        sim->addAIThreat(boss, kiterHero, 5000.0f);
        sim->addAIThreat(boss, insideHero, 80.0f);
        sim->setUnitHold(insideHero, true);
        sim->setUnitHold(kiterHero, true);
        bool evadedWhileAllyInside = false;
        bool targetedInsideHero = false;
        for (int t = 0; t < 40; ++t) {
            WCE_EXPECT_TRUE(sim->stepTick());
            if (sim->getUnitAIState(boss) == "ReturnLeash") evadedWhileAllyInside = true;
            auto bv = sim->inspectUnit(boss);
            if (bv && bv->currentTarget == insideHero) targetedInsideHero = true;
        }
        WCE_EXPECT_TRUE(!evadedWhileAllyInside);
        WCE_EXPECT_TRUE(targetedInsideHero);

        // Once NO enemy remains inside territory, the world boss evades back home normally.
        sim->setUnitPosition(boss, {20.0f, 33.0f});
        sim->setUnitPosition(insideHero, {20.0f, 38.0f});
        sim->clearAIThreat(boss);
        sim->addAIThreat(boss, kiterHero, 1000.0f);
        bool evadedWhenAllOutside = false;
        for (int t = 0; t < 40; ++t) {
            WCE_EXPECT_TRUE(sim->stepTick());
            if (sim->getUnitAIState(boss) == "ReturnLeash") evadedWhenAllOutside = true;
        }
        WCE_EXPECT_TRUE(evadedWhenAllOutside);
    }
    {
        auto dSim = makeWorld(6020);
        EntityHandle mainH = dSim->spawnHeroClass(1, "paladin", 10.0f, 10.0f);
        WCE_EXPECT_TRUE(dSim->enterRandomDungeon(1, 1, 0, 0, 12345ULL));
        WCE_EXPECT_TRUE(dSim->dungeonState().active);
        EntityHandle dBoss = dSim->createUnit(7, "unit.base.boss_warlord",
                                              dSim->dungeonState().bossRoomCenter.x,
                                              dSim->dungeonState().bossRoomCenter.y);
        WCE_EXPECT_TRUE(dBoss.valid());
        dSim->setAIHome(dBoss, dSim->dungeonState().bossRoomCenter.x, dSim->dungeonState().bossRoomCenter.y);
        dSim->setAILeashRange(dBoss, 5.0f);
        dSim->addBuff(dBoss, "buff.base.divine_shield", 60.0f);
        dSim->addBuff(mainH, "buff.base.divine_shield", 60.0f);
        Vec2 farPos{dSim->dungeonState().startSpawnPos.x, dSim->dungeonState().startSpawnPos.y};
        dSim->setUnitPosition(dBoss, farPos);
        dSim->setUnitPosition(mainH, farPos);
        dSim->addAIThreat(dBoss, mainH, 1000.0f);
        bool dungeonBossEvaded = false;
        for (int t = 0; t < 90; ++t) {
            WCE_EXPECT_TRUE(dSim->stepTick());
            if (dSim->getUnitAIState(dBoss) == "ReturnLeash") dungeonBossEvaded = true;
        }
        WCE_EXPECT_TRUE(!dungeonBossEvaded);
        float bx = 0.0f, by = 0.0f;
        WCE_EXPECT_TRUE(dSim->getUnitPos(dBoss, bx, by));
        WCE_EXPECT_TRUE(Vec2::distance({bx, by}, dSim->dungeonState().bossRoomCenter) > 10.0f);
    }

    // 16. Wave attackers (lane_attacker profile) do not leash-back/idle at spawn; healing fountain skips hostile enemies.
    {
        auto sim = makeWorld(7001);
        EntityHandle ghoul = sim->createUnit(2, "unit.dgn.strath_crypt_ghoul", 20.0f, 20.0f);
        WCE_EXPECT_TRUE(ghoul.valid());
        WCE_EXPECT_TRUE(sim->setUnitAIProfile(ghoul, "lane_attacker"));
        sim->orderAttackMoveTo(ghoul, 34.0f, 20.0f);
        for (int t = 0; t < 180; ++t) sim->stepTick();
        float gx=0, gy=0; sim->getUnitPos(ghoul, gx, gy);
        WCE_EXPECT_TRUE(gx > 26.0f); // marched well past spawn instead of bouncing back on 13m leash
    }
    {
        BakedObjectDB dbF = mobDb.bake();
        TerrainMap terF; terF.resize(40, 40); terF.rebuildWalkabilityFromCliffs();
        SimWorld simF; WCE_EXPECT_TRUE(simF.initialize(dbF, terF, 7002));
        std::vector<InteractableDef> fInts; fInts.push_back({"f.test_sanc", "Test Fountain", InteractableKind::HealingFountain, {20.0f, 20.0f}, {0.0f, 0.0f}, 4.0f, 9999.0f, 9999.0f, false, true, "", "", 55.0f, 0}); simF.setInitialRpgWorldSystems({}, fInts, {}, {});
        simF.startGame();
        EntityHandle foe = simF.createUnit(2, "unit.base.melee", 20.0f, 20.0f);
        EntityHandle ally = simF.createUnit(1, "unit.base.melee", 20.0f, 20.0f);
        simF.setUnitHold(foe, true); simF.setUnitHold(ally, true);
        simF.setUnitHP(foe, 40.0f); simF.setUnitHP(ally, 40.0f);
        for (int t = 0; t < 10; ++t) simF.stepTick();
        simF.setUnitPosition(foe, {20.0f, 20.0f}); simF.setUnitPosition(ally, {20.0f, 20.0f});
        simF.setUnitHP(foe, 40.0f); simF.setUnitHP(ally, 40.0f);
        for (int t = 0; t < 60; ++t) simF.stepTick();
        // max_hp of unit.base.melee is 120: friendly ally is topped up by the fountain, hostile foe is NOT.
        WCE_EXPECT_TRUE(simF.getUnitHP(ally) >= 119.0f);
        simF.setUnitHP(foe, 40.0f);
        simF.setUnitPosition(foe, {20.0f, 20.0f});
        simF.setUnitPosition(ally, {20.0f, 20.0f});
        for (int t = 0; t < 60; ++t) simF.stepTick();
        WCE_EXPECT_TRUE(simF.getUnitHP(foe) < 60.0f); // only natural regen, zero fountain ticks
    }

    std::cout << "test_monster_ai finished with " << wce::test::gFailures << " failures.\n";
    return wce::test::gFailures == 0 ? 0 : 1;
}
