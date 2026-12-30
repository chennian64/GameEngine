#include "TestHarness.hpp"

#include "AssetPacker/MapPacker.hpp"
#include "SimCore/SimWorld.hpp"

#include <filesystem>
#include <iostream>
#include <memory>

using namespace wce;

namespace {

std::unique_ptr<SimWorld> MakePvpCombatWorld(const BakedObjectDB& baked, uint64_t seed) {
    TerrainMap ter;
    ter.resize(64, 64);
    ter.rebuildWalkabilityFromCliffs();
    auto sim = std::make_unique<SimWorld>();
    WCE_EXPECT_TRUE(sim->initialize(baked, ter, seed));
    sim->startGame();
    return sim;
}

} // namespace

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
    BakedObjectDB baked = demo.objectDb.bake();

    // 1) PvP damage multiplier + Resilience mitigation + Resilience cap
    {
        auto sim = MakePvpCombatWorld(baked, 20261240ULL);
        WCE_EXPECT_TRUE(sim->setPvpTeamsFromSpec("1:1;2:2;3:1"));
        WCE_EXPECT_TRUE(sim->areAllies(1, 3));
        WCE_EXPECT_TRUE(sim->areEnemies(1, 2));
        WCE_EXPECT_TRUE(sim->areEnemies(3, 2));

        EntityHandle h1 = sim->spawnHeroClass(1, "mage", 20.0f, 32.0f);
        EntityHandle h2 = sim->spawnHeroClass(2, "mage", 26.0f, 32.0f);
        EntityHandle mob = sim->createUnit(7, "unit.base.melee", 20.0f, 38.0f);
        WCE_EXPECT_TRUE(h1.valid() && h2.valid() && mob.valid());
        sim->setUnitHold(h1, true);
        sim->setUnitHold(h2, true);
        sim->setUnitHold(mob, true);
        sim->setUnitMaxHP(h2, 10000.0f);
        sim->setUnitHP(h2, 10000.0f);
        sim->setUnitMaxHP(mob, 10000.0f);
        sim->setUnitHP(mob, 10000.0f);

        // Use Chaos physical damage (bypasses armor) for clean ratio verification
        const float mobBefore = sim->getUnitHP(mob);
        sim->dealDamageEx(h1, mob, 1000.0f, DamageType::Chaos, false, DamageSchool::Physical, false, false);
        const float pveTaken = mobBefore - sim->getUnitHP(mob);

        const float p2Before0 = sim->getUnitHP(h2);
        sim->dealDamageEx(h1, h2, 1000.0f, DamageType::Chaos, false, DamageSchool::Physical, false, false);
        const float pvpTakenNoRes = p2Before0 - sim->getUnitHP(h2);
        WCE_EXPECT_NEAR(pvpTakenNoRes / pveTaken, sim->pvpBalanceConfig().pvpDamageMult, 0.02f);

        // Resilience 30% further cuts PvP damage by 30%
        sim->setUnitResilience(h2, 0.30f);
        WCE_EXPECT_NEAR(sim->getUnitResilience(h2), 0.30f, 0.001f);
        const float p2Before30 = sim->getUnitHP(h2);
        sim->dealDamageEx(h1, h2, 1000.0f, DamageType::Chaos, false, DamageSchool::Physical, false, false);
        const float pvpTakenRes30 = p2Before30 - sim->getUnitHP(h2);
        WCE_EXPECT_NEAR(pvpTakenRes30 / pvpTakenNoRes, 0.70f, 0.02f);

        // Resilience 80% is clamped by maxResilienceMitigation (45%)
        sim->setUnitResilience(h2, 0.80f);
        const float p2Before80 = sim->getUnitHP(h2);
        sim->dealDamageEx(h1, h2, 1000.0f, DamageType::Chaos, false, DamageSchool::Physical, false, false);
        const float pvpTakenResCap = p2Before80 - sim->getUnitHP(h2);
        WCE_EXPECT_NEAR(pvpTakenResCap / pvpTakenNoRes, 1.0f - sim->pvpBalanceConfig().maxResilienceMitigation, 0.02f);
    }

    // 2) PvP Hard-CC 6s cap, 5% maxHP break-on-damage threshold, Taunt immunity on player hero, Gladiator Trinket
    {
        auto sim = MakePvpCombatWorld(baked, 20261241ULL);
        WCE_EXPECT_TRUE(sim->setPvpTeams({{1, 1}, {2, 2}}));
        EntityHandle h1 = sim->spawnHeroClass(1, "warrior", 24.0f, 32.0f);
        EntityHandle h2 = sim->spawnHeroClass(2, "mage", 28.0f, 32.0f);
        EntityHandle mob = sim->createUnit(7, "unit.base.melee", 24.0f, 38.0f);
        sim->setUnitHold(h1, true);
        sim->setUnitHold(h2, true);
        sim->setUnitHold(mob, true);
        sim->setUnitMaxHP(h2, 10000.0f);
        sim->setUnitHP(h2, 10000.0f);

        // Single hard CC duration > 6s is clamped to <= 6.0s in PvP
        sim->addBuffFromSource(h1, h2, "buff.base.stun", 12.0f);
        WCE_EXPECT_TRUE(sim->isUnitStunned(h2));
        if (auto iv = sim->inspectUnit(h2)) {
            bool foundStun = false;
            for (const auto& bv : iv->buffViews) {
                if (bv.buffId == "buff.base.stun") {
                    foundStun = true;
                    WCE_EXPECT_TRUE(bv.remainingSec <= sim->pvpBalanceConfig().maxHardCcSec + 0.05f);
                }
            }
            WCE_EXPECT_TRUE(foundStun);
        }

        // Gladiator Medallion clears stun immediately, grants brief CC immunity, and starts 120s cooldown
        WCE_EXPECT_TRUE(sim->castPvpTrinket(h2));
        WCE_EXPECT_TRUE(!sim->isUnitStunned(h2));
        WCE_EXPECT_TRUE(sim->getPvpTrinketCooldownSec(h2) >= 119.5f);
        // Immediate CC during 0.5s immunity window is blocked
        sim->addBuffFromSource(h1, h2, "buff.base.silence", 4.0f);
        WCE_EXPECT_TRUE(!sim->isUnitSilenced(h2));
        // Second trinket cast while on cooldown fails
        WCE_EXPECT_TRUE(!sim->castPvpTrinket(h2));

        // Step past 0.5s immunity window (16 ticks)
        for (int i = 0; i < 16; ++i) sim->stepTick();

        // PvP Polymorph break-on-damage threshold: small hit (< 5% maxHP = 500) does NOT break sheep
        sim->addBuffFromSource(h1, h2, "buff.base.polymorph_sheep", 8.0f);
        WCE_EXPECT_TRUE(sim->isUnitPolymorphed(h2));
        // 100 chaos * 0.60 PvP = 60 dmg (0.6% of 10000 HP) -> must stay polymorphed
        sim->dealDamageEx(h1, h2, 100.0f, DamageType::Chaos, false, DamageSchool::Physical, false, false);
        WCE_EXPECT_TRUE(sim->isUnitPolymorphed(h2));
        // Large burst (1000 chaos * 0.60 = 600 >= 500 threshold) -> breaks polymorph
        sim->dealDamageEx(h1, h2, 1000.0f, DamageType::Chaos, false, DamageSchool::Physical, false, false);
        WCE_EXPECT_TRUE(!sim->isUnitPolymorphed(h2));

        // Taunt is immune on player heroes in PvP, but still works on monsters
        sim->addBuffFromSource(h1, h2, "buff.base.taunt", 4.0f);
        if (auto iv = sim->inspectUnit(h2)) {
            bool hasTaunt = false;
            for (const auto& bv : iv->buffViews) if (bv.buffId == "buff.base.taunt") hasTaunt = true;
            WCE_EXPECT_TRUE(!hasTaunt);
        }
        sim->addBuffFromSource(h1, mob, "buff.base.taunt", 4.0f);
        if (auto iv = sim->inspectUnit(mob)) {
            bool hasTaunt = false;
            for (const auto& bv : iv->buffViews) if (bv.buffId == "buff.base.taunt") hasTaunt = true;
            WCE_EXPECT_TRUE(hasTaunt);
        }
    }

    // 3) Strict 5-second PvP combat lock (no premature out-of-combat drop when no monsters exist)
    {
        auto sim = MakePvpCombatWorld(baked, 20261242ULL);
        WCE_EXPECT_TRUE(sim->setPvpTeams({{1, 1}, {2, 2}}));
        EntityHandle h1 = sim->spawnHeroClass(1, "warrior", 15.0f, 32.0f);
        EntityHandle h2 = sim->spawnHeroClass(2, "rogue", 45.0f, 32.0f);
        sim->setUnitHold(h1, true);
        sim->setUnitHold(h2, true);

        sim->dealDamageEx(h1, h2, 50.0f, DamageType::Chaos, false, DamageSchool::Physical, false, false);
        for (int i = 0; i < 60; ++i) sim->stepTick(); // 2.0s elapsed
        WCE_EXPECT_TRUE(sim->isUnitInPvpCombat(h1));
        WCE_EXPECT_TRUE(sim->isUnitInPvpCombat(h2));
        if (auto iv1 = sim->inspectUnit(h1)) WCE_EXPECT_TRUE(iv1->inCombat);
        if (auto iv2 = sim->inspectUnit(h2)) WCE_EXPECT_TRUE(iv2->inCombat);

        // Step past 5.0s (150 ticks total) -> combat drops cleanly
        for (int i = 0; i < 100; ++i) sim->stepTick();
        WCE_EXPECT_TRUE(!sim->isUnitInPvpCombat(h1));
        WCE_EXPECT_TRUE(!sim->isUnitInPvpCombat(h2));
        if (auto iv1 = sim->inspectUnit(h1)) WCE_EXPECT_TRUE(!iv1->inCombat);
    }

    // 4) 2D LoS pillar occlusion, projectile interception, PvP stealth detection & viewer-relative telegraphs
    {
        auto sim = MakePvpCombatWorld(baked, 20261243ULL);
        WCE_EXPECT_TRUE(sim->setPvpTeams({{1, 1}, {2, 2}}));

        InteractableDef pillar;
        pillar.id = "pvp.test_pillar";
        pillar.name = "竞技场石柱";
        pillar.kind = InteractableKind::DestructibleGate;
        pillar.pos = {30.0f, 32.0f};
        pillar.radius = 1.2f;
        pillar.maxHp = 99999.0f;
        pillar.hp = 99999.0f;
        pillar.blocksPath = true;
        pillar.blocksSight = true;
        pillar.active = true;
        sim->setInitialRpgWorldSystems({}, {pillar}, {}, {});

        EntityHandle h1 = sim->spawnHeroClass(1, "mage", 24.0f, 32.0f);
        EntityHandle h2 = sim->spawnHeroClass(2, "rogue", 36.0f, 32.0f);
        sim->setUnitHold(h1, true);
        sim->setUnitHold(h2, true);
        sim->stepTick();

        // Pillar directly between (24,32) and (36,32) blocks 2D LoS
        WCE_EXPECT_TRUE(!sim->hasCombatLineOfSight({24.0f, 32.0f}, {36.0f, 32.0f}, MovementType::Ground));
        WCE_EXPECT_TRUE(sim->hasCombatLineOfSight({24.0f, 32.0f}, {36.0f, 38.0f}, MovementType::Ground));

        // Non-piercing projectile fired across the pillar is intercepted mid-flight
        sim->setUnitHP(h2, sim->getUnitMaxHP(h2));
        const float h2HpBefore = sim->getUnitHP(h2);
        sim->spawnProjectileFromProto("projectile.base.frost_bolt", h1, h2, {36.0f, 32.0f}, 250.0f, DamageSchool::Frost, false);
        for (int i = 0; i < 40; ++i) sim->stepTick();
        WCE_EXPECT_TRUE(sim->activeProjectiles().empty());
        WCE_EXPECT_NEAR(sim->getUnitHP(h2), h2HpBefore, 0.01f);

        // PvP stealth proximity detection + LoS occlusion
        sim->addBuffFromSource(h2, h2, "buff.base.stealth", 15.0f);
        // Far away (12m): invisible
        WCE_EXPECT_TRUE(!sim->canPlayerSeeUnit(1, h2));
        // Close (3m) with clear LoS: visible
        WCE_EXPECT_TRUE(sim->setUnitPosition(h2, {27.0f, 32.0f}));
        WCE_EXPECT_TRUE(sim->canPlayerSeeUnit(1, h2));
        // Close (3m) across pillar: blocked by LoS -> invisible
        WCE_EXPECT_TRUE(sim->setUnitPosition(h1, {28.5f, 32.0f}));
        WCE_EXPECT_TRUE(sim->setUnitPosition(h2, {31.5f, 32.0f}));
        WCE_EXPECT_TRUE(!sim->canPlayerSeeUnit(1, h2));

        // Viewer-relative telegraph snapshot without perturbing deterministic world hash
        const uint64_t hashBeforeViewerSwitch = sim->computeWorldHash();
        sim->setFogViewerPlayer(2);
        const uint64_t hashAfterViewerSwitch = sim->computeWorldHash();
        WCE_EXPECT_EQ(hashBeforeViewerSwitch, hashAfterViewerSwitch);
    }

    if (wce::test::gFailures > 0) {
        std::cerr << "test_pvp_combat_rules FAILED (" << wce::test::gFailures << " failures)\n";
        return 1;
    }
    std::cout << "test_pvp_combat_rules PASSED!\n";
    return 0;
}
