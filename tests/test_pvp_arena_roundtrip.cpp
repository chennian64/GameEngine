#include "TestHarness.hpp"

#include "AssetPacker/MapPacker.hpp"
#include "SimCore/SimWorld.hpp"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>

using namespace wce;

namespace {

std::unique_ptr<SimWorld> MakeOverworld(const BakedObjectDB& baked, uint64_t seed) {
    TerrainMap ter;
    ter.resize(48, 48);
    ter.rebuildWalkabilityFromCliffs();
    auto sim = std::make_unique<SimWorld>();
    WCE_EXPECT_TRUE(sim->initialize(baked, ter, seed));
    sim->startGame();
    return sim;
}

int32_t CountActiveShadowSightCrystals(const SimWorld& sim) {
    int32_t cnt = 0;
    for (const auto& inter : sim.interactables()) {
        if (inter.kind == InteractableKind::ShadowSightCrystal && !inter.destroyed && inter.active) ++cnt;
    }
    return cnt;
}

} // namespace

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
    BakedObjectDB baked = demo.objectDb.bake();

    // 1) All 3 symmetric arena layouts: closed gates during Preparing, full A* connectivity when Active, LoS & elevation
    for (int m = 0; m < 3; ++m) {
        const auto mapKind = static_cast<PvpArenaMap>(m);
        auto sim = MakeOverworld(baked, 20261250ULL + static_cast<uint64_t>(m));
        EntityHandle h1 = sim->spawnHeroClass(1, "warrior", 14.0f, 18.0f);
        WCE_EXPECT_TRUE(h1.valid());

        WCE_EXPECT_TRUE(sim->enterPvpArena(PvpMode::Arena1v1, mapKind, true, 20261250ULL + static_cast<uint64_t>(m)));
        WCE_EXPECT_TRUE(sim->pvpMatchState().active);
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpMatchState().phase), static_cast<int>(PvpMatchPhase::Preparing));
        WCE_EXPECT_TRUE(!sim->pvpMatchState().gatesOpen);
        WCE_EXPECT_EQ(sim->terrain().width(), 56);
        WCE_EXPECT_EQ(sim->terrain().height(), 44);

        // Gates must physically block pathing between Team 1 & Team 2 prep rooms while Preparing
        auto blockedPath = sim->findUnitPath(sim->pvpMatchState().team1Spawns[0], sim->pvpMatchState().team2Spawns[0]);
        WCE_EXPECT_TRUE(blockedPath.empty());

        // Ready up -> countdown compresses to 3s (90 ticks) -> gates open -> full cross-arena pathability
        WCE_EXPECT_TRUE(sim->readyPvpMatch(1));
        WCE_EXPECT_TRUE(sim->pvpMatchState().phaseRemainTicks <= 90);
        for (int i = 0; i < 90; ++i) sim->stepTick();
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpMatchState().phase), static_cast<int>(PvpMatchPhase::Active));
        WCE_EXPECT_TRUE(sim->pvpMatchState().gatesOpen);

        for (std::size_t s = 0; s < 3; ++s) {
            auto path = sim->findUnitPath(sim->pvpMatchState().team1Spawns[s], sim->pvpMatchState().team2Spawns[s]);
            WCE_EXPECT_TRUE(!path.empty());
        }

        if (mapKind == PvpArenaMap::FourPillars) {
            // NW pillar at (21, 15) blocks 2D LoS across it
            WCE_EXPECT_TRUE(!sim->hasCombatLineOfSight({17.0f, 15.0f}, {25.0f, 15.0f}, MovementType::Ground));
        } else if (mapKind == PvpArenaMap::TwinBridges) {
            // Elevated central bridge platform + smooth ramp pathing
            WCE_EXPECT_TRUE(sim->terrain().sampleHeight(28.0f, 22.0f) > 1.2f);
            auto bridgePath = sim->findUnitPath({16.0f, 22.0f}, {40.0f, 22.0f});
            WCE_EXPECT_TRUE(!bridgePath.empty());
        } else if (mapKind == PvpArenaMap::CentralAltar) {
            // Central altar at (28, 22) blocks straight center LoS
            WCE_EXPECT_TRUE(!sim->hasCombatLineOfSight({22.0f, 22.0f}, {34.0f, 22.0f}, MovementType::Ground));
        }

        WCE_EXPECT_TRUE(sim->leavePvpMatch());
        WCE_EXPECT_TRUE(!sim->pvpMatchState().active);
    }

    // 2) Gear Normalization snapshot/restore, Prep damage block, Shadow Sight, Dampening, Bot AI, Elimination & Settlement
    {
        auto sim = MakeOverworld(baked, 20261260ULL);
        sim->alliance().setRelation(1, 2, AllianceState::Ally, true, true, true);
        EntityHandle origHero = sim->spawnHeroClass(1, "warrior", 19.5f, 23.5f);
        WCE_EXPECT_TRUE(origHero.valid());
        WCE_EXPECT_TRUE(sim->setHeroLevel(origHero, 5));
        WCE_EXPECT_TRUE(sim->giveItem(origHero, "item.base.boots_speed"));
        const int32_t origLevel = sim->getHeroLevel(origHero);
        const float origResilience = sim->getUnitResilience(origHero);
        WCE_EXPECT_EQ(origLevel, 5);
        WCE_EXPECT_NEAR(origResilience, 0.0f, 0.001f);
        WCE_EXPECT_EQ(sim->getActiveSetPieces(origHero, "set.wow.dreadnaught"), 0);

        // Shorten arena timers for fast deterministic verification
        sim->pvpBalanceConfig().shadowSightSpawnSec = 2.0f;
        sim->pvpBalanceConfig().shadowSightIntervalSec = 10.0f;
        sim->pvpBalanceConfig().dampeningStartSec = 3.0f;
        sim->pvpBalanceConfig().dampeningStepSec = 1.0f;
        sim->pvpBalanceConfig().dampeningStepPct = 0.10f;

        WCE_EXPECT_TRUE(sim->enterPvpArena(PvpMode::Arena1v1, PvpArenaMap::FourPillars, true, 20261260ULL));
        WCE_EXPECT_EQ(sim->pvpMatchState().players.size(), 2u);
        EntityHandle p1Arena = kInvalidEntity;
        EntityHandle botArena = kInvalidEntity;
        int32_t botOwner = 0;
        for (const auto& pr : sim->pvpMatchState().players) {
            if (pr.playerId == 1 && !pr.isBot) p1Arena = pr.heroHandle;
            if (pr.isBot && pr.teamId == 2) { botArena = pr.heroHandle; botOwner = pr.playerId; }
        }
        WCE_EXPECT_TRUE(p1Arena.valid() && botArena.valid());
        WCE_EXPECT_TRUE(sim->areEnemies(1, botOwner));

        // Normalized Lv.60 + T3 Dreadnaught 6pc + 25% Resilience inside arena
        WCE_EXPECT_EQ(sim->getHeroLevel(p1Arena), 60);
        WCE_EXPECT_EQ(sim->getHeroLevel(botArena), 60);
        WCE_EXPECT_EQ(sim->getActiveSetPieces(p1Arena, "set.wow.dreadnaught"), 6);
        WCE_EXPECT_NEAR(sim->getUnitResilience(p1Arena), sim->pvpBalanceConfig().normalizedArenaResilience, 0.001f);

        // Damage must be blocked while Preparing
        const float botPrepHp = sim->getUnitHP(botArena);
        sim->dealDamageEx(p1Arena, botArena, 5000.0f, DamageType::Chaos, false, DamageSchool::Physical, false, false);
        WCE_EXPECT_NEAR(sim->getUnitHP(botArena), botPrepHp, 0.01f);

        // Early ready -> Active after 90 ticks
        WCE_EXPECT_TRUE(sim->readyPvpMatch(1));
        for (int i = 0; i < 90; ++i) sim->stepTick();
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpMatchState().phase), static_cast<int>(PvpMatchPhase::Active));

        // Verify Bot AI actively moves out of its prep room toward the opponent
        float botX0 = 0.0f, botY0 = 0.0f;
        WCE_EXPECT_TRUE(sim->getUnitPos(botArena, botX0, botY0));
        for (int i = 0; i < 60; ++i) sim->stepTick(); // 2.0s elapsed -> Shadow Sight spawns + Bot moves
        float botX1 = 0.0f, botY1 = 0.0f;
        WCE_EXPECT_TRUE(sim->getUnitPos(botArena, botX1, botY1));
        WCE_EXPECT_TRUE(Vec2::distance({botX0, botY0}, {botX1, botY1}) > 1.5f);
        WCE_EXPECT_EQ(CountActiveShadowSightCrystals(*sim), 2);

        // Shadow Sight anti-stealth check: stealthed enemy 12m away is invisible until p1 picks up crystal
        sim->setUnitHold(p1Arena, true);
        sim->setUnitHold(botArena, true);
        const Vec2 cryPos = sim->pvpMatchState().shadowSightPositions[0];
        WCE_EXPECT_TRUE(sim->setUnitPosition(p1Arena, {cryPos.x - 4.0f, cryPos.y}));
        WCE_EXPECT_TRUE(sim->setUnitPosition(botArena, {cryPos.x + 8.0f, cryPos.y}));
        sim->addBuffFromSource(botArena, botArena, "buff.base.stealth", 15.0f);
        WCE_EXPECT_TRUE(!sim->canPlayerSeeUnit(1, botArena));

        // Move p1 onto Shadow Sight crystal -> auto-pickup grants 15s Shadow Sight -> stealthed enemy 12m away revealed!
        WCE_EXPECT_TRUE(sim->setUnitPosition(p1Arena, cryPos));
        WCE_EXPECT_TRUE(sim->setUnitPosition(botArena, {cryPos.x + 12.0f, cryPos.y}));
        sim->stepTick();
        WCE_EXPECT_TRUE(sim->hasShadowSight(p1Arena));
        WCE_EXPECT_TRUE(sim->canPlayerSeeUnit(1, botArena));

        // Step past dampeningStartSec (3s + 2s = 5s -> >= 30% dampening) and verify dampening escalates cleanly
        // Give p1Arena a temporary HP buffer so the active PvP Bot AI cannot eliminate stationary p1 during timing checks.
        sim->setUnitMaxHP(p1Arena, 500000.0f);
        sim->setUnitHP(p1Arena, 500000.0f);
        for (int i = 0; i < 100; ++i) sim->stepTick();
        WCE_EXPECT_TRUE(sim->pvpMatchState().dampeningRatio >= 0.29f);
        sim->addBuffFromSource(p1Arena, p1Arena, "buff.base.power_shield", 15.0f);
        // Compare against higher dampening (step another 120 ticks = +4s -> >= 70% dampening)
        const float dampEarly = sim->pvpMatchState().dampeningRatio;
        for (int i = 0; i < 120; ++i) sim->stepTick();
        WCE_EXPECT_TRUE(sim->pvpMatchState().dampeningRatio > dampEarly + 0.25f);

        // Eliminate enemy bot -> no altar deadHeroes entry, match settles with Team 1 victory
        sim->dealDamageEx(p1Arena, botArena, 999999.0f, DamageType::Chaos, false, DamageSchool::Physical, false, false);
        sim->stepTick();
        WCE_EXPECT_TRUE(sim->deadHeroes().empty());
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpMatchState().phase), static_cast<int>(PvpMatchPhase::Settling));
        WCE_EXPECT_EQ(sim->pvpMatchState().winnerTeam, 1);

        // Leave arena -> overworld, alliance, original Lv.5 hero, T0 gear, bag item, resilience & position restored losslessly!
        WCE_EXPECT_TRUE(sim->leavePvpMatch());
        WCE_EXPECT_TRUE(!sim->pvpMatchState().active);
        WCE_EXPECT_EQ(sim->terrain().width(), 48);
        WCE_EXPECT_EQ(sim->terrain().height(), 48);
        WCE_EXPECT_TRUE(sim->areAllies(1, 2));

        EntityHandle restoredHero = sim->getMainHero(1);
        WCE_EXPECT_TRUE(restoredHero.valid());
        WCE_EXPECT_EQ(sim->getHeroLevel(restoredHero), 5);
        WCE_EXPECT_EQ(sim->getActiveSetPieces(restoredHero, "set.wow.dreadnaught"), 0);
        WCE_EXPECT_TRUE(sim->hasItem(restoredHero, "item.base.boots_speed"));
        WCE_EXPECT_NEAR(sim->getUnitResilience(restoredHero), 0.0f, 0.001f);
        float rx = 0.0f, ry = 0.0f;
        WCE_EXPECT_TRUE(sim->getUnitPos(restoredHero, rx, ry));
        WCE_EXPECT_NEAR(rx, 19.5f, 0.25f);
        WCE_EXPECT_NEAR(ry, 23.5f, 0.25f);
        // Zero bot heroes leaked into overworld
        WCE_EXPECT_EQ(sim->allAliveUnits().size(), 1u);
    }

    // 3) 3v3 Auto-Backfill & Lockstep SimCommand Determinism
    {
        auto runArena3v3 = [&]() -> uint64_t {
            auto sim = MakeOverworld(baked, 20261270ULL);
            EntityHandle h1 = sim->spawnHeroClass(1, "mage", 20.0f, 20.0f);
            WCE_EXPECT_TRUE(h1.valid());

            SimCommand startCmd;
            startCmd.tick = sim->currentTick();
            startCmd.player = 1;
            startCmd.kind = SimCommandKind::StartPvpMatch;
            startCmd.slotIndex = (static_cast<int32_t>(PvpMode::Arena3v3) << 8) | static_cast<int32_t>(PvpArenaMap::TwinBridges);
            startCmd.level = 1; // normalizeGear = true
            startCmd.protoOrAbilityId = "20261270";
            sim->enqueueCommand(startCmd);
            sim->stepTick();

            WCE_EXPECT_EQ(sim->pvpMatchState().players.size(), 6u);
            int32_t t1 = 0, t2 = 0, bots = 0;
            for (const auto& pr : sim->pvpMatchState().players) {
                if (pr.teamId == 1) ++t1;
                if (pr.teamId == 2) ++t2;
                if (pr.isBot) ++bots;
            }
            WCE_EXPECT_EQ(t1, 3);
            WCE_EXPECT_EQ(t2, 3);
            WCE_EXPECT_EQ(bots, 5);

            SimCommand readyCmd;
            readyCmd.tick = sim->currentTick();
            readyCmd.player = 1;
            readyCmd.kind = SimCommandKind::ReadyPvpMatch;
            sim->enqueueCommand(readyCmd);
            for (int i = 0; i < 150; ++i) sim->stepTick();

            SimCommand leaveCmd;
            leaveCmd.tick = sim->currentTick();
            leaveCmd.player = 1;
            leaveCmd.kind = SimCommandKind::LeavePvpMatch;
            sim->enqueueCommand(leaveCmd);
            sim->stepTick();
            return sim->computeWorldHash();
        };

        const uint64_t hashA = runArena3v3();
        const uint64_t hashB = runArena3v3();
        WCE_EXPECT_EQ(hashA, hashB);
    }

    // 4) MapProject / .wmap Persistence of PvpBalanceConfig + PvpCustomArenaConfig + Resilience + Custom Arena Runtime
    {
        MapProject customProj = MapProject::CreateBlankMap(schemaDir, "自定义竞技场测试", 56, 44);
        auto layout = PvpArenaGenerator::Generate(PvpArenaMap::FourPillars, 20261280ULL);
        for (int32_t y = 20; y <= 24; ++y) {
            layout.terrain.setBlocked(11, y, false);
            layout.terrain.setBlocked(12, y, false);
            layout.terrain.setBlocked(43, y, false);
            layout.terrain.setBlocked(44, y, false);
        }
        layout.terrain.rebuildWalkabilityFromCliffs();
        customProj.terrain = std::move(layout.terrain);
        customProj.interactables = std::move(layout.interactables);
        customProj.playerSlots.clear();
        for (int si = 0; si < 2; ++si) {
            PlayerSlotDef ps;
            ps.id = si + 1;
            ps.team = si + 1;
            ps.name = (si == 0) ? "蓝队1" : "红队1";
            ps.startPos = (si == 0) ? layout.team1Spawns[0] : layout.team2Spawns[0];
            ps.active = true;
            customProj.playerSlots.push_back(std::move(ps));
        }

        // Add PvP-specific interactables (DuelFlag + ShadowSightCrystal) to test persistence
        InteractableDef duelFlag;
        duelFlag.id = "pvp.test_duel_flag";
        duelFlag.name = "测试决斗旗";
        duelFlag.kind = InteractableKind::DuelFlag;
        duelFlag.pos = {28.0f, 22.0f};
        duelFlag.radius = 18.0f;
        duelFlag.active = true;
        customProj.interactables.push_back(duelFlag);

        // Configure custom PvP balance & custom arena layout
        customProj.pvpBalance.pvpDamageMult = 0.72f;
        customProj.pvpBalance.pvpHealMult = 0.78f;
        customProj.pvpBalance.maxResilienceMitigation = 0.50f;
        customProj.pvpBalance.arenaPrepTicks = 120;
        customProj.pvpCustomArena.enabled = true;
        customProj.pvpCustomArena.displayName = "编辑器自定义竞技场";
        customProj.pvpCustomArena.defaultMode = 1;
        customProj.pvpCustomArena.maxMatchSec = 420;
        customProj.pvpCustomArena.team1Spawns = layout.team1Spawns;
        customProj.pvpCustomArena.team2Spawns = layout.team2Spawns;
        customProj.pvpCustomArena.shadowSightPositions = layout.shadowSightPositions;
        customProj.pvpCustomArena.gateIds = layout.gateIds;

        // Configure custom PvP rewards (editable in WorldEditor & persisted in extras.json / .wmap)
        customProj.pvpRewards.arenaWinHonor = 280;
        customProj.pvpRewards.duelWinHonor = 65;
        customProj.pvpRewards.customizeCatalog = true;
        customProj.pvpRewards.catalog = {
            {"item.pvp.merciless_greatsword", "set.pvp.merciless_plate", ArmorClass::Plate, 5, true, 120, 0, 0}
        };
        customProj.pvpRewards.customizeMilestones = true;
        customProj.pvpRewards.milestones = {
            {"pvp.milestone.custom_test", "自定义首胜巨剑", "测试自定义里程碑", 5, true, 1, 0, {"item.pvp.merciless_greatsword"}}
        };

        // Author custom derived item bonus_resilience & unit resilience in ObjectDB (v49)
        std::string err;
        auto* pvpBoots = customProj.objectDb.createDerived("item.custom.pvp_boots", "item.base.boots_speed", &err);
        auto* pvpGuard = customProj.objectDb.createDerived("unit.custom.pvp_guard", "unit.base.melee", &err);
        WCE_EXPECT_TRUE(pvpBoots != nullptr);
        WCE_EXPECT_TRUE(pvpGuard != nullptr);
        WCE_EXPECT_TRUE(customProj.objectDb.setField("item.custom.pvp_boots", "bonus_resilience", 0.15, &err));
        WCE_EXPECT_TRUE(customProj.objectDb.setField("unit.custom.pvp_guard", "resilience", 0.12, &err));

        const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "wce_test_pvp_editor_roundtrip";
        const std::filesystem::path tmpWmap = std::filesystem::temp_directory_path() / "wce_test_pvp_editor_roundtrip.wmap";
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);
        std::filesystem::remove(tmpWmap, ec);

        WCE_EXPECT_TRUE(customProj.saveToDirectory(tmpDir, &err));
        MapProject reloaded;
        WCE_EXPECT_TRUE(reloaded.loadFromDirectory(tmpDir, schemaDir, &err));
        WCE_EXPECT_NEAR(reloaded.pvpBalance.pvpDamageMult, 0.72f, 0.001f);
        WCE_EXPECT_NEAR(reloaded.pvpBalance.pvpHealMult, 0.78f, 0.001f);
        WCE_EXPECT_EQ(reloaded.pvpBalance.arenaPrepTicks, 120);
        WCE_EXPECT_TRUE(reloaded.pvpCustomArena.enabled);
        WCE_EXPECT_EQ(reloaded.pvpCustomArena.displayName, std::string("编辑器自定义竞技场"));
        WCE_EXPECT_EQ(reloaded.pvpCustomArena.defaultMode, 1);
        WCE_EXPECT_EQ(reloaded.pvpCustomArena.maxMatchSec, 420);
        WCE_EXPECT_EQ(reloaded.pvpCustomArena.gateIds.size(), 2u);
        WCE_EXPECT_EQ(reloaded.pvpRewards.arenaWinHonor, 280);
        WCE_EXPECT_EQ(reloaded.pvpRewards.duelWinHonor, 65);
        WCE_EXPECT_TRUE(reloaded.pvpRewards.customizeCatalog);
        WCE_EXPECT_EQ(reloaded.pvpRewards.catalog.size(), 1u);
        WCE_EXPECT_EQ(reloaded.pvpRewards.catalog[0].honorCost, 120);
        WCE_EXPECT_TRUE(reloaded.pvpRewards.customizeMilestones);
        WCE_EXPECT_EQ(reloaded.pvpRewards.milestones.size(), 1u);
        WCE_EXPECT_EQ(reloaded.pvpRewards.milestones[0].customItemIds.size(), 1u);

        PackReport packRep = MapPacker::PackToWmap(reloaded, tmpWmap);
        WCE_EXPECT_TRUE(packRep.ok);

        SimWorld customSim;
        LoadedWmapMetadata loadedMeta;
        WCE_EXPECT_TRUE(MapPacker::LoadWmapIntoSim(tmpWmap, customSim, &loadedMeta, &err));
        customSim.startGame();

        WCE_EXPECT_NEAR(customSim.pvpBalanceConfig().pvpDamageMult, 0.72f, 0.001f);
        WCE_EXPECT_TRUE(customSim.customPvpArenaConfig().enabled);
        WCE_EXPECT_EQ(customSim.customPvpArenaConfig().displayName, std::string("编辑器自定义竞技场"));
        WCE_EXPECT_EQ(customSim.pvpRewardConfig().arenaWinHonor, 280);
        WCE_EXPECT_EQ(customSim.activePvpRewardCatalog().size(), 1u);
        WCE_EXPECT_EQ(customSim.activePvpMilestones().size(), 1u);
        customSim.addPvpHonor(1, 150);
        WCE_EXPECT_TRUE(customSim.canClaimPvpReward(1, "item.pvp.merciless_greatsword"));

        // Verify unit resilience & item bonus_resilience baked through v49 ObjectDB
        EntityHandle footman = customSim.createUnit(1, "unit.custom.pvp_guard", 20.0f, 20.0f);
        WCE_EXPECT_TRUE(footman.valid());
        WCE_EXPECT_NEAR(customSim.getUnitResilience(footman), 0.12f, 0.001f);

        EntityHandle hero = customSim.spawnHeroClass(1, "warrior", 24.0f, 22.0f);
        WCE_EXPECT_TRUE(hero.valid());
        WCE_EXPECT_NEAR(customSim.getUnitResilience(hero), 0.0f, 0.001f);
        WCE_EXPECT_TRUE(customSim.equipItemDirect(hero, "item.custom.pvp_boots"));
        WCE_EXPECT_NEAR(customSim.getUnitResilience(hero), 0.15f, 0.001f);
        WCE_EXPECT_TRUE(customSim.unequipSlot(hero, static_cast<int32_t>(EquipSlot::Feet)));
        WCE_EXPECT_NEAR(customSim.getUnitResilience(hero), 0.0f, 0.001f);

        // Enter Custom Arena -> verifies custom name, sealed prep gates, gate opening, and lossless leave
        WCE_EXPECT_TRUE(customSim.enterPvpArena(PvpMode::Arena1v1, PvpArenaMap::Custom, false, 20261280ULL));
        WCE_EXPECT_TRUE(customSim.pvpMatchState().active);
        WCE_EXPECT_EQ(customSim.pvpMatchState().displayName, std::string("编辑器自定义竞技场"));
        WCE_EXPECT_EQ(customSim.pvpMatchState().maxMatchTicks, 30 * 420);
        WCE_EXPECT_TRUE(customSim.findUnitPath(customSim.pvpMatchState().team1Spawns[0], customSim.pvpMatchState().team2Spawns[0]).empty());

        WCE_EXPECT_TRUE(customSim.readyPvpMatch(1));
        for (int i = 0; i < 95; ++i) customSim.stepTick();
        WCE_EXPECT_EQ(static_cast<int>(customSim.pvpMatchState().phase), static_cast<int>(PvpMatchPhase::Active));
        WCE_EXPECT_TRUE(customSim.pvpMatchState().gatesOpen);
        WCE_EXPECT_TRUE(!customSim.findUnitPath(customSim.pvpMatchState().team1Spawns[0], customSim.pvpMatchState().team2Spawns[0]).empty());

        WCE_EXPECT_TRUE(customSim.leavePvpMatch());
        WCE_EXPECT_TRUE(!customSim.pvpMatchState().active);
        std::filesystem::remove_all(tmpDir, ec);
        std::filesystem::remove(tmpWmap, ec);
    }

    // 5) T4 (Gladiator) & T5 (Merciless) PvP Sets + Weapons, Set Resilience, Arena Reward Delivery & RPG Save/Load
    {
        const auto& catalog = GetPvpRewardCatalog();
        WCE_EXPECT_EQ(catalog.size(), 72u);

        int32_t t4Armor = 0, t4Wep = 0, t5Armor = 0, t5Wep = 0;
        for (const auto& entry : catalog) {
            const auto* ip = baked.getItemById(ProtoId(entry.itemId));
            WCE_EXPECT_TRUE(ip != nullptr);
            if (!ip) continue;
            WCE_EXPECT_EQ(ip->itemLevel, entry.tier == 4 ? 94 : 99);
            WCE_EXPECT_TRUE(ip->rarity == (entry.tier == 4 ? ItemRarity::Legendary : ItemRarity::Mythic));
            WCE_EXPECT_EQ(ip->setIdStr, entry.setId);
            WCE_EXPECT_TRUE(ip->bonusResilience > 0.015f);
            WCE_EXPECT_NEAR(ip->bonusSpeedPct, 0.0f, 1e-5f);
            WCE_EXPECT_NEAR(ip->bonusAspdPct, 0.0f, 1e-5f);
            const auto* sp = baked.getSetById(ProtoId(entry.setId));
            WCE_EXPECT_TRUE(sp != nullptr);
            if (sp) {
                WCE_EXPECT_TRUE(sp->pieces2Resilience > 0.02f);
                WCE_EXPECT_TRUE(sp->pieces4Resilience > 0.02f);
                WCE_EXPECT_TRUE(sp->pieces6Resilience > 0.02f);
            }
            if (entry.tier == 4) { entry.isWeapon ? ++t4Wep : ++t4Armor; }
            else                 { entry.isWeapon ? ++t5Wep : ++t5Armor; }
        }
        WCE_EXPECT_EQ(t4Armor, 24);
        WCE_EXPECT_EQ(t4Wep, 12);
        WCE_EXPECT_EQ(t5Armor, 24);
        WCE_EXPECT_EQ(t5Wep, 12);

        // Verify PvP weapon counts toward set pieces & T4/T5 set resilience stacks and mitigates PvP damage
        auto sim = MakeOverworld(baked, 20261290ULL);
        EntityHandle warr = sim->spawnHeroClass(1, "warrior", 18.0f, 18.0f);
        EntityHandle mage = sim->spawnHeroClass(2, "mage", 24.0f, 18.0f);
        WCE_EXPECT_TRUE(warr.valid() && mage.valid());
        WCE_EXPECT_TRUE(sim->setHeroLevel(warr, 60));
        WCE_EXPECT_TRUE(sim->setHeroLevel(mage, 60));
        sim->alliance().setRelation(1, 2, AllianceState::Enemy, true, false, false);

        // Baseline PvP hit without resilience
        sim->setUnitMaxHP(warr, 100000.0f);
        sim->setUnitHP(warr, 100000.0f);
        sim->dealDamageEx(mage, warr, 1000.0f, DamageType::Chaos, false, DamageSchool::Physical, false, false);
        const float dmgNoRes = 100000.0f - sim->getUnitHP(warr);

        // Equip 5 T4 Plate armor pieces + 1 T4 PvP Greatsword => must activate full 6-piece set bonus + weapon DPS!
        WCE_EXPECT_TRUE(sim->equipItemDirect(warr, "item.pvp.gladiator_plate_helm"));
        WCE_EXPECT_TRUE(sim->equipItemDirect(warr, "item.pvp.gladiator_plate_shoulder"));
        WCE_EXPECT_TRUE(sim->equipItemDirect(warr, "item.pvp.gladiator_plate_chest"));
        WCE_EXPECT_TRUE(sim->equipItemDirect(warr, "item.pvp.gladiator_plate_hands"));
        WCE_EXPECT_TRUE(sim->equipItemDirect(warr, "item.pvp.gladiator_plate_legs"));
        WCE_EXPECT_TRUE(sim->equipItemDirect(warr, "item.pvp.gladiator_greatsword"));
        WCE_EXPECT_EQ(sim->getActiveSetPieces(warr, "set.pvp.gladiator_plate"), 6);
        const float t4Res = sim->getUnitResilience(warr);
        WCE_EXPECT_TRUE(t4Res >= 0.31f && t4Res <= 0.36f); // 15.5% armor + 4.5% weapon + 12% set

        sim->setUnitMaxHP(warr, 100000.0f);
        sim->setUnitHP(warr, 100000.0f);
        sim->dealDamageEx(mage, warr, 1000.0f, DamageType::Chaos, false, DamageSchool::Physical, false, false);
        const float dmgT4Res = 100000.0f - sim->getUnitHP(warr);
        WCE_EXPECT_TRUE(dmgT4Res < dmgNoRes * 0.72f);

        // Equip T5 Merciless Cloth 5 armor + T5 War Staff on mage => higher resilience than T4
        WCE_EXPECT_TRUE(sim->equipItemDirect(mage, "item.pvp.merciless_cloth_helm"));
        WCE_EXPECT_TRUE(sim->equipItemDirect(mage, "item.pvp.merciless_cloth_shoulder"));
        WCE_EXPECT_TRUE(sim->equipItemDirect(mage, "item.pvp.merciless_cloth_chest"));
        WCE_EXPECT_TRUE(sim->equipItemDirect(mage, "item.pvp.merciless_cloth_hands"));
        WCE_EXPECT_TRUE(sim->equipItemDirect(mage, "item.pvp.merciless_cloth_legs"));
        WCE_EXPECT_TRUE(sim->equipItemDirect(mage, "item.pvp.merciless_warstaff"));
        WCE_EXPECT_EQ(sim->getActiveSetPieces(mage, "set.pvp.merciless_cloth"), 6);
        WCE_EXPECT_TRUE(sim->getUnitResilience(mage) > t4Res + 0.05f);

        // Arena victory -> persists Honor/Rating/Wins -> claim milestone & T4 reward while still in arena -> auto-delivered on leave!
        auto rewardSim = MakeOverworld(baked, 20261295ULL);
        EntityHandle hero1 = rewardSim->spawnHeroClass(1, "rogue", 20.0f, 20.0f);
        WCE_EXPECT_TRUE(hero1.valid());
        WCE_EXPECT_EQ(rewardSim->pvpProfile(1).honorPoints, 0);
        WCE_EXPECT_EQ(rewardSim->pvpProfile(1).arenaRating, 1500);
        WCE_EXPECT_TRUE(!rewardSim->isPvpMilestoneUnlocked(1, "pvp.milestone.t4_weapon"));

        // T5 weapon must be gated initially even with honor
        rewardSim->addPvpHonor(1, 1500);
        std::string denyReason;
        WCE_EXPECT_TRUE(!rewardSim->canClaimPvpReward(1, "item.pvp.merciless_shanker", &denyReason));
        WCE_EXPECT_TRUE(!denyReason.empty());

        // Enter 1v1 arena, win match -> +150 Honor, +24 Rating (1524), 1 win -> unlocks first-win T4 weapon milestone
        WCE_EXPECT_TRUE(rewardSim->enterPvpArena(PvpMode::Arena1v1, PvpArenaMap::FourPillars, true, 20261295ULL));
        WCE_EXPECT_TRUE(rewardSim->readyPvpMatch(1));
        for (int i = 0; i < 95; ++i) rewardSim->stepTick();
        EntityHandle p1H = kInvalidEntity, botH = kInvalidEntity;
        for (const auto& pr : rewardSim->pvpMatchState().players) {
            if (pr.playerId == 1 && !pr.isBot) p1H = pr.heroHandle;
            if (pr.isBot && pr.teamId == 2) botH = pr.heroHandle;
        }
        WCE_EXPECT_TRUE(p1H.valid() && botH.valid());
        rewardSim->dealDamageEx(p1H, botH, 999999.0f, DamageType::Chaos, false, DamageSchool::Physical, false, false);
        rewardSim->stepTick();
        WCE_EXPECT_EQ(static_cast<int>(rewardSim->pvpMatchState().phase), static_cast<int>(PvpMatchPhase::Settling));
        WCE_EXPECT_EQ(rewardSim->pvpProfile(1).honorPoints, 1650);
        WCE_EXPECT_EQ(rewardSim->pvpProfile(1).arenaRating, 1524);
        WCE_EXPECT_EQ(rewardSim->pvpProfile(1).peakArenaRating, 1524);
        WCE_EXPECT_EQ(rewardSim->pvpProfile(1).arenaWins, 1);
        WCE_EXPECT_TRUE(rewardSim->isPvpMilestoneUnlocked(1, "pvp.milestone.t4_weapon"));

        // Claim T4 weapon milestone (gives rogue dual daggers) + exchange T4 leather helm via lockstep SimCommand while inside arena
        {
            SimCommand claimMs;
            claimMs.tick = rewardSim->currentTick();
            claimMs.player = 1;
            claimMs.kind = SimCommandKind::ClaimPvpReward;
            claimMs.slotIndex = 1;
            claimMs.protoOrAbilityId = "pvp.milestone.t4_weapon";
            rewardSim->enqueueCommand(claimMs);

            SimCommand buyHelm;
            buyHelm.tick = rewardSim->currentTick();
            buyHelm.player = 1;
            buyHelm.kind = SimCommandKind::ClaimPvpReward;
            buyHelm.slotIndex = 0;
            buyHelm.protoOrAbilityId = "item.pvp.gladiator_leather_helm";
            rewardSim->enqueueCommand(buyHelm);
            rewardSim->stepTick();
        }
        WCE_EXPECT_TRUE(rewardSim->isPvpMilestoneClaimed(1, "pvp.milestone.t4_weapon"));
        // Duplicate milestone claim must fail
        WCE_EXPECT_TRUE(!rewardSim->claimPvpMilestone(1, "pvp.milestone.t4_weapon"));
        // Pending queue holds 3 items (shanker + shiv + helm) until leaving arena
        WCE_EXPECT_EQ(rewardSim->pendingPvpRewardItems(1).size(), 3u);
        WCE_EXPECT_EQ(rewardSim->pvpProfile(1).honorPoints, 1650 - 400);

        // Leave arena -> overworld rogue restored AND all 3 PvP reward items auto-delivered to bag!
        WCE_EXPECT_TRUE(rewardSim->leavePvpMatch());
        WCE_EXPECT_TRUE(rewardSim->pendingPvpRewardItems(1).empty());
        EntityHandle restoredRogue = rewardSim->getMainHero(1);
        WCE_EXPECT_TRUE(restoredRogue.valid());
        WCE_EXPECT_TRUE(rewardSim->hasItem(restoredRogue, "item.pvp.gladiator_shanker"));
        WCE_EXPECT_TRUE(rewardSim->hasItem(restoredRogue, "item.pvp.gladiator_shiv"));
        WCE_EXPECT_TRUE(rewardSim->hasItem(restoredRogue, "item.pvp.gladiator_leather_helm"));

        // Unlock T5 via rating >= 1700 -> claim T5 PvP weapon directly in overworld
        rewardSim->setPvpRating(1, 1720);
        WCE_EXPECT_TRUE(rewardSim->canClaimPvpReward(1, "item.pvp.merciless_shanker"));
        WCE_EXPECT_TRUE(rewardSim->claimPvpReward(1, "item.pvp.merciless_shanker"));
        WCE_EXPECT_TRUE(rewardSim->hasItem(restoredRogue, "item.pvp.merciless_shanker"));

        // RPG Save / Load preserves PvP profile (honor, rating, peak, wins, claimed milestones)
        const std::string savedJson = rewardSim->saveRpgStateJson(1);
        auto loadedSim = MakeOverworld(baked, 20261299ULL);
        std::string loadErr;
        WCE_EXPECT_TRUE(loadedSim->loadRpgStateJson(savedJson, 1, &loadErr));
        WCE_EXPECT_EQ(loadedSim->pvpProfile(1).honorPoints, rewardSim->pvpProfile(1).honorPoints);
        WCE_EXPECT_EQ(loadedSim->pvpProfile(1).arenaRating, 1720);
        WCE_EXPECT_EQ(loadedSim->pvpProfile(1).peakArenaRating, 1720);
        WCE_EXPECT_EQ(loadedSim->pvpProfile(1).arenaWins, 1);
        WCE_EXPECT_TRUE(loadedSim->isPvpMilestoneClaimed(1, "pvp.milestone.t4_weapon"));
    }

    if (wce::test::gFailures > 0) {
        std::cerr << "test_pvp_arena_roundtrip FAILED (" << wce::test::gFailures << " failures)\n";
        return 1;
    }
    std::cout << "test_pvp_arena_roundtrip PASSED!\n";
    return 0;
}
