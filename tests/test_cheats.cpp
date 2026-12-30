#include "TestHarness.hpp"

#include "AssetPacker/MapPacker.hpp"
#include "ObjectDB/Reputation.hpp"
#include "SimCore/ReplayAndLockstep.hpp"
#include "SimCore/SimWorld.hpp"

#include <filesystem>
#include <memory>
#include <string>

using namespace wce;

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";

    // ------------------------------------------------------------------
    // 1. Single-player cheat commands: resources, reputation, items, sets, mounts, glyphs, runes, god, nocd, reveal
    // ------------------------------------------------------------------
    {
        MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
        auto sim = std::make_unique<SimWorld>();
        std::string err;
        WCE_EXPECT_TRUE(MapPacker::BootProjectInMemory(demo, *sim, nullptr, &err));
        sim->startGame();

        // Spawn a class hero (mage) and set as main hero for set/item testing
        EntityHandle mage = sim->spawnHeroClass(1, "mage", 48.0f, 36.0f);
        WCE_EXPECT_TRUE(mage.valid());
        sim->setMainHero(1, mage);
        WCE_EXPECT_TRUE(sim->canExecuteCheats());

        // Resources: -gold / -lumber / greedisgood
        const int32_t g0 = sim->getGold(1);
        const int32_t l0 = sim->getLumber(1);
        sim->submitPlayerChat(1, "-gold 2500");
        WCE_EXPECT_EQ(sim->getGold(1), g0 + 2500);
        sim->submitPlayerChat(1, "-lumber 1200");
        WCE_EXPECT_EQ(sim->getLumber(1), l0 + 1200);
        sim->submitPlayerChat(1, "greedisgood 500");
        WCE_EXPECT_EQ(sim->getGold(1), g0 + 3000);
        WCE_EXPECT_EQ(sim->getLumber(1), l0 + 1700);

        // Reputation: -rep / -repmax
        const int32_t rep0 = sim->getReputation(1, "faction.wow.argent_dawn");
        sim->submitPlayerChat(1, "-rep argent_dawn 4000");
        WCE_EXPECT_EQ(sim->getReputation(1, "faction.wow.argent_dawn"), rep0 + 4000);
        sim->submitPlayerChat(1, "-repmax all");
        WCE_EXPECT_EQ(sim->getReputation(1, "faction.wow.argent_dawn"), ob::kRepMax);
        WCE_EXPECT_EQ(sim->getReputation(1, "faction.wow.ironforge"), ob::kRepMax);

        // Item & Set: -item / -set / -equipset
        sim->submitPlayerChat(1, "-item item.base.potion_hp 2");
        WCE_EXPECT_TRUE(sim->hasItem(mage, "item.base.potion_hp"));

        sim->submitPlayerChat(1, "-equipset set.class.archmage");
        WCE_EXPECT_TRUE(sim->getActiveSetPieces(mage, "set.class.archmage") >= 2);

        // Give another set into bag (-set)
        sim->submitPlayerChat(1, "-bagmax");
        WCE_EXPECT_EQ(sim->getInventoryBagLevel(mage), InventoryComp::kMaxBagLevel);
        sim->submitPlayerChat(1, "-set set.base.crusader");
        WCE_EXPECT_TRUE(sim->hasItem(mage, "item.base.crusader_helm"));
        WCE_EXPECT_TRUE(sim->hasItem(mage, "item.base.crusader_chest"));

        // Mounts / Glyphs / Runes
        sim->submitPlayerChat(1, "-mount mount.wow.steed");
        WCE_EXPECT_TRUE(sim->hasMount(1, "mount.wow.steed"));
        sim->submitPlayerChat(1, "-mount all");
        WCE_EXPECT_TRUE(sim->hasMount(1, "mount.wow.armored_steed"));
        sim->submitPlayerChat(1, "-glyph all");
        WCE_EXPECT_TRUE(!sim->inspectGlyphs(mage).knownGlyphs.empty());

        // Level / Points / Heal
        sim->submitPlayerChat(1, "-lvl 25");
        WCE_EXPECT_EQ(sim->getHeroLevel(mage), 25);

        // God mode blocks damage; toggling off restores damage
        const float hpFull = sim->getUnitHP(mage);
        sim->submitPlayerChat(1, "-god");
        WCE_EXPECT_TRUE(sim->isCheatGodMode(1));
        sim->dealDamage(kInvalidEntity, mage, 500.0f);
        WCE_EXPECT_TRUE(sim->getUnitHP(mage) >= hpFull - 0.1f);
        sim->submitPlayerChat(1, "-god");
        WCE_EXPECT_TRUE(!sim->isCheatGodMode(1));
        sim->dealDamage(kInvalidEntity, mage, 200.0f);
        WCE_EXPECT_TRUE(sim->getUnitHP(mage) < hpFull - 1.0f);
        sim->submitPlayerChat(1, "-heal");
        WCE_EXPECT_TRUE(sim->getUnitHP(mage) >= sim->getUnitMaxHP(mage) - 0.5f);

        // Reveal map
        sim->submitPlayerChat(1, "-reveal");
        WCE_EXPECT_TRUE(sim->isCheatRevealMap());
        auto snap = sim->buildSnapshotNow();
        WCE_EXPECT_TRUE(!snap.fogOfWar.empty());
        WCE_EXPECT_EQ(snap.fogOfWar.front(), 255);
        WCE_EXPECT_EQ(snap.fogOfWar.back(), 255);

        // No-cooldown mode
        sim->submitPlayerChat(1, "-nocd");
        WCE_EXPECT_TRUE(sim->isCheatNoCooldown(1));

        // ------------------------------------------------------------------
        // 2. Multiplayer mode disables cheats; disconnecting restores single-player cheats!
        // ------------------------------------------------------------------
        sim->setMultiplayerSession(true);
        WCE_EXPECT_TRUE(!sim->canExecuteCheats());
        WCE_EXPECT_TRUE(!sim->isCheatGodMode(1));
        WCE_EXPECT_TRUE(!sim->isCheatNoCooldown(1));
        WCE_EXPECT_TRUE(!sim->isCheatRevealMap());

        const int32_t gMp = sim->getGold(1);
        sim->submitPlayerChat(1, "-gold 99999");
        WCE_EXPECT_EQ(sim->getGold(1), gMp); // strictly unchanged in multiplayer
        sim->submitPlayerChat(1, "-god");
        WCE_EXPECT_TRUE(!sim->isCheatGodMode(1));

        // Disconnect back to single-player -> cheats work again!
        sim->setMultiplayerSession(false);
        WCE_EXPECT_TRUE(sim->canExecuteCheats());
        sim->submitPlayerChat(1, "-gold 777");
        WCE_EXPECT_EQ(sim->getGold(1), gMp + 777);
    }

    // ------------------------------------------------------------------
    // 3. LockstepSession::executeReadyTurn automatically enforces multiplayer cheat block
    // ------------------------------------------------------------------
    {
        MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
        auto sim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(MapPacker::BootProjectInMemory(demo, *sim));
        sim->startGame();

        LockstepSession sess(1, {1, 2}, 2);
        SimCommand cheatCmd;
        cheatCmd.tick = sim->currentTick();
        cheatCmd.player = 1;
        cheatCmd.kind = SimCommandKind::PlayerChat;
        cheatCmd.protoOrAbilityId = "-gold 50000";
        sess.queueLocalCommand(cheatCmd);

        const uint64_t hash = sim->computeWorldHash();
        const int32_t gBefore = sim->getGold(1);
        sess.commitLocalTurn(hash);
        LockstepTurnPacket peerPkt;
        peerPkt.turnId = 0;
        peerPkt.playerId = 2;
        peerPkt.worldStateHash = hash;
        sess.receivePeerPacket(peerPkt);

        WCE_EXPECT_TRUE(sess.executeReadyTurn(*sim));
        WCE_EXPECT_TRUE(sim->isMultiplayerSession());
        WCE_EXPECT_EQ(sim->getGold(1), gBefore);
    }

    // ------------------------------------------------------------------
    // 4. MapRules::allowCheats persistence (.wmap round-trip) & PIE override
    // ------------------------------------------------------------------
    {
        MapProject proj = MapProject::CreateDemoTowerDefenseMap(schemaDir);
        WCE_EXPECT_TRUE(proj.allowCheats); // default enabled
        proj.allowCheats = false;

        const std::filesystem::path tmpWmap = std::filesystem::temp_directory_path() / "wce_test_cheats_rule.wmap";
        auto rep = MapPacker::PackToWmap(proj, tmpWmap);
        WCE_EXPECT_TRUE(rep.ok);

        auto sim = std::make_unique<SimWorld>();
        LoadedWmapMetadata meta;
        std::string err;
        WCE_EXPECT_TRUE(MapPacker::LoadWmapIntoSim(tmpWmap, *sim, &meta, &err));
        std::error_code ec;
        std::filesystem::remove(tmpWmap, ec);

        WCE_EXPECT_TRUE(!meta.rules.allowCheats);
        WCE_EXPECT_TRUE(!sim->canExecuteCheats());
        sim->startGame();

        const int32_t g0 = sim->getGold(1);
        sim->submitPlayerChat(1, "-gold 1000");
        WCE_EXPECT_EQ(sim->getGold(1), g0); // blocked by map rule in GameClient single-player

        // Editor PIE override allows debugging even when map disables allow_cheats
        sim->setPieCheatOverride(true);
        WCE_EXPECT_TRUE(sim->canExecuteCheats());
        sim->submitPlayerChat(1, "-gold 1000");
        WCE_EXPECT_EQ(sim->getGold(1), g0 + 1000);
    }

    if (wce::test::gFailures != 0) {
        std::cerr << "[test_cheats] FAILED with " << wce::test::gFailures << " failure(s)\n";
        return 1;
    }
    std::cout << "[test_cheats] ALL PASSED\n";
    return 0;
}
