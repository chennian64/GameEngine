#include "TestHarness.hpp"

#include "AssetPacker/MapPacker.hpp"
#include "SimCore/ReplayAndLockstep.hpp"
#include "SimCore/SimWorld.hpp"

#include <deque>
#include <memory>
#include <string>
#include <vector>

using namespace wce;

static std::unique_ptr<SimWorld> MakeDemoSim(const std::filesystem::path& schemaDir) {
    MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
    auto sim = std::make_unique<SimWorld>();
    std::string err;
    if (!MapPacker::BootProjectInMemory(demo, *sim, nullptr, &err)) {
        std::cerr << "[FAIL] BootProjectInMemory: " << err << "\n";
        ++wce::test::gFailures;
    }
    sim->startGame();
    return sim;
}

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";

    // 1. parsePartySaveBlocks robustness & ordering
    {
        WCE_EXPECT_TRUE(SimWorld::parsePartySaveBlocks("not json").empty());
        WCE_EXPECT_TRUE(SimWorld::parsePartySaveBlocks("{}").empty());
        auto single = SimWorld::parsePartySaveBlocks(R"({"format":"wsave_v1","player":1,"hero":{"proto_id":"unit.base.hero"}})");
        WCE_EXPECT_EQ(single.size(), static_cast<std::size_t>(1));
        if (!single.empty()) WCE_EXPECT_EQ(single[0].first, 0); // sentinel: caller picks target player

        // Target id bounds
        WCE_EXPECT_TRUE(SimWorld::makeRpgRestoreCommands(0, "{}").empty());
        WCE_EXPECT_TRUE(SimWorld::makeRpgRestoreCommands(99, "{}").empty());
        auto tiny = SimWorld::makeRpgRestoreCommands(1, "abc");
        WCE_EXPECT_EQ(tiny.size(), static_cast<std::size_t>(1));
        WCE_EXPECT_EQ(tiny[0].slotIndex, 1);
        WCE_EXPECT_EQ(tiny[0].protoOrAbilityId, std::string("abc"));
    }

    // 2. Multi-player party save + chunked lockstep restore across two independent LockstepSession peers
    {
        auto simA = MakeDemoSim(schemaDir);
        auto simB = MakeDemoSim(schemaDir);

        auto setupParty = [](SimWorld& s) {
            EntityHandle h1 = s.spawnHeroClass(1, "mage", 40.0f, 36.0f);
            s.setMainHero(1, h1);
            EntityHandle h2 = s.spawnHeroClass(2, "warrior", 48.0f, 36.0f);
            s.setMainHero(2, h2);
            s.addHeroExp(h1, 2500);
            s.addHeroExp(h2, 4200);
            s.addGold(1, 777);
            s.addGold(2, 888);
            // Pad campaign variables so the combined party JSON far exceeds an 8192B UDP datagram.
            s.setCampaignVariable("lockstep_pad", std::string(26000, 'Q'));
        };
        setupParty(*simA);
        setupParty(*simB);
        WCE_EXPECT_EQ(simA->computeWorldHash(), simB->computeWorldHash());

        const int32_t expectedLv1 = simA->getHeroLevel(simA->getMainHero(1));
        const int32_t expectedLv2 = simA->getHeroLevel(simA->getMainHero(2));
        const int32_t expectedGold1 = simA->getGold(1);
        const int32_t expectedGold2 = simA->getGold(2);

        const std::string partyJson = simA->buildPartySaveJson({2, 1});
        WCE_EXPECT_TRUE(partyJson.size() > 30000u); // larger than 3 UDP buffers

        auto blocks = SimWorld::parsePartySaveBlocks(partyJson);
        WCE_EXPECT_EQ(blocks.size(), static_cast<std::size_t>(2));
        if (blocks.size() == 2) {
            WCE_EXPECT_EQ(blocks[0].first, 1);
            WCE_EXPECT_EQ(blocks[1].first, 2);
        }

        // Mutate both worlds identically after snapshot so we can verify restore actually reverts progress.
        auto mutateParty = [](SimWorld& s) {
            s.addHeroExp(s.getMainHero(1), 30000);
            s.addHeroExp(s.getMainHero(2), 30000);
            s.addGold(1, 555);
            s.addGold(2, 555);
        };
        mutateParty(*simA);
        mutateParty(*simB);
        WCE_EXPECT_TRUE(simA->getGold(1) != expectedGold1);
        WCE_EXPECT_EQ(simA->computeWorldHash(), simB->computeWorldHash());

        // Build host-side per-turn streaming queue (1 chunk per turn like GameClient).
        std::deque<SimCommand> hostQueue;
        std::size_t totalChunks = 0;
        for (const auto& [pid, blockJson] : blocks) {
            auto cmds = SimWorld::makeRpgRestoreCommands(pid, blockJson);
            totalChunks += cmds.size();
            for (auto& c : cmds) hostQueue.push_back(std::move(c));
        }
        WCE_EXPECT_TRUE(totalChunks >= 10u); // guarantees cross-turn reassembly

        LockstepSession sA(1, {1, 2}, 3);
        LockstepSession sB(2, {1, 2}, 3);
        const int maxTurns = static_cast<int>(totalChunks) + 8;
        for (int turn = 0; turn < maxTurns; ++turn) {
            if (!hostQueue.empty()) {
                sA.queueLocalCommand(std::move(hostQueue.front()));
                hostQueue.pop_front();
            }
            LockstepTurnPacket pktA = sA.commitLocalTurn(simA->computeWorldHash());
            LockstepTurnPacket pktB = sB.commitLocalTurn(simB->computeWorldHash());
            const auto bytesA = pktA.serialize();
            const auto bytesB = pktB.serialize();
            WCE_EXPECT_TRUE(bytesA.size() < 8192u);
            WCE_EXPECT_TRUE(bytesB.size() < 8192u);

            LockstepTurnPacket wireA, wireB;
            WCE_EXPECT_TRUE(wireA.deserialize(bytesA));
            WCE_EXPECT_TRUE(wireB.deserialize(bytesB));
            sB.receivePeerPacket(wireA);
            sA.receivePeerPacket(wireB);

            const bool okA = sA.executeReadyTurn(*simA);
            const bool okB = sB.executeReadyTurn(*simB);
            WCE_EXPECT_TRUE(okA);
            WCE_EXPECT_TRUE(okB);
            WCE_EXPECT_TRUE(!sA.desyncInfo().detected);
            WCE_EXPECT_TRUE(!sB.desyncInfo().detected);
            WCE_EXPECT_EQ(simA->computeWorldHash(), simB->computeWorldHash());
        }

        WCE_EXPECT_TRUE(hostQueue.empty());
        WCE_EXPECT_EQ(simA->getHeroLevel(simA->getMainHero(1)), expectedLv1);
        WCE_EXPECT_EQ(simA->getHeroLevel(simA->getMainHero(2)), expectedLv2);
        WCE_EXPECT_EQ(simA->getGold(1), expectedGold1);
        WCE_EXPECT_EQ(simA->getGold(2), expectedGold2);
        WCE_EXPECT_EQ(simB->getHeroLevel(simB->getMainHero(1)), expectedLv1);
        WCE_EXPECT_EQ(simB->getHeroLevel(simB->getMainHero(2)), expectedLv2);
        WCE_EXPECT_EQ(simA->computeWorldHash(), simB->computeWorldHash());
    }

    if (wce::test::gFailures != 0) {
        std::cerr << "[test_mp_save_load] FAILED with " << wce::test::gFailures << " failure(s)\n";
        return 1;
    }
    std::cout << "[test_mp_save_load] ALL PASSED\n";
    return 0;
}
