#include "TestHarness.hpp"

#include "AssetPacker/MapPacker.hpp"
#include "SimCore/SimWorld.hpp"

#include <filesystem>
#include <iostream>
#include <memory>

using namespace wce;

namespace {

std::unique_ptr<SimWorld> MakeFlatPvpWorld(const BakedObjectDB& baked, uint64_t seed) {
    TerrainMap ter;
    ter.resize(64, 64);
    ter.rebuildWalkabilityFromCliffs();
    auto sim = std::make_unique<SimWorld>();
    WCE_EXPECT_TRUE(sim->initialize(baked, ter, seed));
    sim->startGame();
    return sim;
}

bool HasDuelFlag(const SimWorld& sim) {
    for (const auto& inter : sim.interactables()) {
        if (inter.kind == InteractableKind::DuelFlag && !inter.destroyed && inter.active) return true;
    }
    return false;
}

} // namespace

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
    BakedObjectDB baked = demo.objectDb.bake();

    // 1) Invite validation, decline & expiration
    {
        auto sim = MakeFlatPvpWorld(baked, 20261230ULL);
        sim->alliance().setRelation(1, 2, AllianceState::Ally, true, true, true);
        EntityHandle h1 = sim->spawnHeroClass(1, "warrior", 10.0f, 32.0f);
        EntityHandle h2 = sim->spawnHeroClass(2, "mage", 40.0f, 32.0f);
        WCE_EXPECT_TRUE(h1.valid() && h2.valid());

        // Distance > duelMaxRequestDist (18m) -> rejected
        WCE_EXPECT_TRUE(!sim->requestDuel(h1, h2));
        WCE_EXPECT_TRUE(!sim->pvpDuelState().active);

        // Move within range and request duel
        WCE_EXPECT_TRUE(sim->setUnitPosition(h2, {18.0f, 32.0f}));
        WCE_EXPECT_TRUE(sim->requestDuel(h1, h2));
        WCE_EXPECT_TRUE(sim->pvpDuelState().active);
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpDuelState().phase), static_cast<int>(PvpMatchPhase::DuelPending));

        // Challenger cannot respond on target's behalf
        WCE_EXPECT_TRUE(!sim->respondDuel(1, true));
        // Target declines
        WCE_EXPECT_TRUE(sim->respondDuel(2, false));
        WCE_EXPECT_TRUE(!sim->pvpDuelState().active);
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpDuelState().lastEndReason), static_cast<int>(DuelEndReason::Declined));

        // Invite timeout expires cleanly
        sim->pvpBalanceConfig().duelInviteTimeoutTicks = 45;
        WCE_EXPECT_TRUE(sim->requestDuel(h1, h2));
        for (int i = 0; i < 45; ++i) sim->stepTick();
        WCE_EXPECT_TRUE(!sim->pvpDuelState().active);
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpDuelState().lastEndReason), static_cast<int>(DuelEndReason::Expired));
    }

    // 2) Full 1v1 duel lifecycle: countdown, DuelFlag, third-party isolation, 1 HP non-lethal finish, DoT cleanup & alliance restore
    {
        auto sim = MakeFlatPvpWorld(baked, 20261231ULL);
        sim->alliance().setRelation(1, 2, AllianceState::Ally, true, true, true);
        sim->alliance().setRelation(1, 3, AllianceState::Enemy, true, false, false);
        sim->alliance().setRelation(2, 3, AllianceState::Ally, true, false, false);

        EntityHandle h1 = sim->spawnHeroClass(1, "warrior", 26.0f, 32.0f);
        EntityHandle h2 = sim->spawnHeroClass(2, "mage", 34.0f, 32.0f);
        EntityHandle h3 = sim->spawnHeroClass(3, "priest", 30.0f, 36.0f);
        WCE_EXPECT_TRUE(h1.valid() && h2.valid() && h3.valid());
        sim->setUnitHold(h1, true);
        sim->setUnitHold(h2, true);
        sim->setUnitHold(h3, true);

        WCE_EXPECT_TRUE(sim->requestDuel(h1, h2));
        WCE_EXPECT_TRUE(sim->respondDuel(2, true));
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpDuelState().phase), static_cast<int>(PvpMatchPhase::DuelCountdown));
        WCE_EXPECT_TRUE(HasDuelFlag(*sim));
        WCE_EXPECT_NEAR(sim->pvpDuelState().flagPos.x, 30.0f, 0.25f);
        WCE_EXPECT_NEAR(sim->pvpDuelState().flagPos.y, 32.0f, 0.25f);

        // During countdown, duelists are not hostile yet
        for (int i = 0; i < 89; ++i) {
            sim->stepTick();
            WCE_EXPECT_TRUE(!sim->isDuelPair(h1, h2));
        }
        sim->stepTick(); // tick 90 -> Active
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpDuelState().phase), static_cast<int>(PvpMatchPhase::Active));
        WCE_EXPECT_TRUE(sim->isDuelPair(h1, h2));
        WCE_EXPECT_TRUE(sim->areEntitiesHostile(h1, h2));
        WCE_EXPECT_TRUE(!sim->areEntitiesAllied(h1, h2));

        // Third-party isolation: Player 3 cannot damage, CC, or buff active duelists
        WCE_EXPECT_TRUE(sim->isThirdPartyBlockedByDuel(h3, h1));
        WCE_EXPECT_TRUE(sim->isThirdPartyBlockedByDuel(h3, h2));
        const float h1HpBefore = sim->getUnitHP(h1);
        sim->dealDamage(h3, h1, 500.0f);
        WCE_EXPECT_NEAR(sim->getUnitHP(h1), h1HpBefore, 0.01f);
        sim->addBuffFromSource(h3, h1, "buff.base.stun", 4.0f);
        WCE_EXPECT_TRUE(!sim->isUnitStunned(h1));
        sim->addBuffFromSource(h3, h2, "buff.base.power_shield", 15.0f);
        if (auto iv2 = sim->inspectUnit(h2)) {
            bool hasThirdPartyShield = false;
            for (const auto& bv : iv2->buffViews) {
                if (bv.buffId == "buff.base.power_shield") hasThirdPartyShield = true;
            }
            WCE_EXPECT_TRUE(!hasThirdPartyShield);
        }

        // Apply harmful DoT from h1 to h2, then deliver lethal hit
        sim->addBuffFromSource(h1, h2, "buff.base.fiery_burn", 10.0f);
        sim->dealDamage(h1, h2, 99999.0f);

        // Non-lethal finish at 1 HP, duel cleared, flag removed, alliance/vision/loot restored
        WCE_EXPECT_TRUE(sim->isUnitAlive(h2));
        WCE_EXPECT_NEAR(sim->getUnitHP(h2), 1.0f, 0.01f);
        WCE_EXPECT_TRUE(!sim->pvpDuelState().active);
        WCE_EXPECT_TRUE(sim->pvpDuelState().lastWinner == h1);
        WCE_EXPECT_TRUE(sim->pvpDuelState().lastLoser == h2);
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpDuelState().lastEndReason), static_cast<int>(DuelEndReason::Defeat));
        WCE_EXPECT_TRUE(!HasDuelFlag(*sim));
        WCE_EXPECT_TRUE(sim->areAllies(1, 2));
        WCE_EXPECT_TRUE(sim->alliance().sharesVision(1, 2));
        WCE_EXPECT_TRUE(sim->alliance().sharesExpAndGold(1, 2));

        // Residual DoT must have been purged so stepping 60 ticks does not kill the 1 HP loser
        for (int i = 0; i < 60; ++i) sim->stepTick();
        WCE_EXPECT_TRUE(sim->isUnitAlive(h2));
        WCE_EXPECT_TRUE(sim->getUnitHP(h2) >= 1.0f);
    }

    // 3) Out-of-bounds 10s forfeit + chat commands (-duel / -accept / -forfeit / -trinket)
    {
        auto sim = MakeFlatPvpWorld(baked, 20261232ULL);
        sim->alliance().setRelation(1, 2, AllianceState::Ally, true, true, true);
        EntityHandle h1 = sim->spawnHeroClass(1, "warrior", 28.0f, 32.0f);
        EntityHandle h2 = sim->spawnHeroClass(2, "mage", 34.0f, 32.0f);
        sim->setUnitHold(h1, true);
        sim->setUnitHold(h2, true);

        // Drive via chat commands
        sim->submitPlayerChat(1, "-duel 2");
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpDuelState().phase), static_cast<int>(PvpMatchPhase::DuelPending));
        sim->submitPlayerChat(2, "-accept");
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpDuelState().phase), static_cast<int>(PvpMatchPhase::DuelCountdown));
        for (int i = 0; i < 90; ++i) sim->stepTick();
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpDuelState().phase), static_cast<int>(PvpMatchPhase::Active));

        // Test -trinket chat command clears stun
        sim->addBuffFromSource(h1, h2, "buff.base.stun", 4.0f);
        WCE_EXPECT_TRUE(sim->isUnitStunned(h2));
        sim->submitPlayerChat(2, "-trinket");
        WCE_EXPECT_TRUE(!sim->isUnitStunned(h2));
        WCE_EXPECT_TRUE(sim->getPvpTrinketCooldownSec(h2) > 100.0f);

        // Move h1 outside the 24m duel radius and step 300 ticks (10s) -> OutOfBounds defeat
        WCE_EXPECT_TRUE(sim->setUnitPosition(h1, {60.0f, 32.0f}));
        for (int i = 0; i < 299; ++i) {
            sim->stepTick();
            WCE_EXPECT_TRUE(sim->pvpDuelState().active);
        }
        sim->stepTick();
        WCE_EXPECT_TRUE(!sim->pvpDuelState().active);
        WCE_EXPECT_TRUE(sim->pvpDuelState().lastWinner == h2);
        WCE_EXPECT_TRUE(sim->pvpDuelState().lastLoser == h1);
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpDuelState().lastEndReason), static_cast<int>(DuelEndReason::OutOfBounds));

        // Re-center and test -forfeit chat command
        WCE_EXPECT_TRUE(sim->setUnitPosition(h1, {28.0f, 32.0f}));
        sim->submitPlayerChat(1, "-duel");
        sim->submitPlayerChat(2, "-accept");
        for (int i = 0; i < 90; ++i) sim->stepTick();
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpDuelState().phase), static_cast<int>(PvpMatchPhase::Active));
        sim->submitPlayerChat(1, "-forfeit");
        WCE_EXPECT_TRUE(!sim->pvpDuelState().active);
        WCE_EXPECT_TRUE(sim->pvpDuelState().lastWinner == h2);
        WCE_EXPECT_EQ(static_cast<int>(sim->pvpDuelState().lastEndReason), static_cast<int>(DuelEndReason::Forfeit));
    }

    // 4) Lockstep SimCommand determinism (two independent worlds must match computeWorldHash bit-for-bit)
    {
        auto runDeterministic = [&]() -> uint64_t {
            auto sim = MakeFlatPvpWorld(baked, 20261233ULL);
            sim->alliance().setRelation(1, 2, AllianceState::Ally, true, true, true);
            EntityHandle h1 = sim->spawnHeroClass(1, "warrior", 28.0f, 32.0f);
            EntityHandle h2 = sim->spawnHeroClass(2, "mage", 33.0f, 32.0f);
            sim->setUnitHold(h1, true);
            sim->setUnitHold(h2, true);

            SimCommand req;
            req.tick = sim->currentTick();
            req.player = 1;
            req.kind = SimCommandKind::RequestDuel;
            req.units = {h1, h2};
            sim->enqueueCommand(req);
            sim->stepTick();

            SimCommand acc;
            acc.tick = sim->currentTick();
            acc.player = 2;
            acc.kind = SimCommandKind::RespondDuel;
            acc.slotIndex = 1;
            sim->enqueueCommand(acc);
            for (int i = 0; i < 95; ++i) sim->stepTick();

            sim->addBuffFromSource(h1, h2, "buff.base.stun", 4.0f);
            SimCommand trk;
            trk.tick = sim->currentTick();
            trk.player = 2;
            trk.kind = SimCommandKind::CastPvpTrinket;
            trk.units = {h2};
            sim->enqueueCommand(trk);
            sim->stepTick();

            SimCommand forf;
            forf.tick = sim->currentTick();
            forf.player = 2;
            forf.kind = SimCommandKind::ForfeitDuel;
            sim->enqueueCommand(forf);
            sim->stepTick();
            return sim->computeWorldHash();
        };

        const uint64_t hashA = runDeterministic();
        const uint64_t hashB = runDeterministic();
        WCE_EXPECT_EQ(hashA, hashB);
    }

    if (wce::test::gFailures > 0) {
        std::cerr << "test_pvp_duel FAILED (" << wce::test::gFailures << " failures)\n";
        return 1;
    }
    std::cout << "test_pvp_duel PASSED!\n";
    return 0;
}
