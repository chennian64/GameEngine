#include "TestHarness.hpp"

#include "AssetPacker/MapPacker.hpp"
#include "SimCore/ReplayAndLockstep.hpp"
#include "SimCore/SimWorld.hpp"

#include <array>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace wce;

namespace {

std::unique_ptr<SimWorld> MakePvpOverworld(const BakedObjectDB& baked, uint64_t seed) {
    TerrainMap ter;
    ter.resize(48, 48);
    ter.rebuildWalkabilityFromCliffs();
    auto sim = std::make_unique<SimWorld>();
    WCE_EXPECT_TRUE(sim->initialize(baked, ter, seed));
    sim->startGame();
    return sim;
}

// Execute one full lockstep turn across N independent SimWorld + LockstepSession peers,
// round-tripping every packet through wire binary serialization to verify wire fidelity.
void RunLockstepTurn(std::vector<std::unique_ptr<SimWorld>>& sims,
                     std::vector<std::unique_ptr<LockstepSession>>& sessions) {
    const std::size_t n = sims.size();
    std::vector<std::vector<uint8_t>> wirePackets(n);
    for (std::size_t i = 0; i < n; ++i) {
        LockstepTurnPacket pkt = sessions[i]->commitLocalTurn(sims[i]->computeWorldHash());
        wirePackets[i] = pkt.serialize();
    }
    for (std::size_t src = 0; src < n; ++src) {
        LockstepTurnPacket decoded;
        WCE_EXPECT_TRUE(decoded.deserialize(wirePackets[src]));
        for (std::size_t dst = 0; dst < n; ++dst) {
            if (src == dst) continue;
            sessions[dst]->receivePeerPacket(decoded);
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        WCE_EXPECT_TRUE(sessions[i]->isTurnReady(sessions[i]->currentTurn()));
        WCE_EXPECT_TRUE(sessions[i]->executeReadyTurn(*sims[i]));
        WCE_EXPECT_TRUE(!sessions[i]->desyncInfo().detected);
    }
    const uint64_t refHash = sims[0]->computeWorldHash();
    for (std::size_t i = 1; i < n; ++i) {
        WCE_EXPECT_EQ(sims[i]->computeWorldHash(), refHash);
    }
}

EntityHandle FindArenaHero(const SimWorld& sim, int32_t playerId) {
    for (const auto& pr : sim.pvpMatchState().players) {
        if (pr.playerId == playerId) return pr.heroHandle;
    }
    return kInvalidEntity;
}

EntityHandle FindFirstEnemyArenaHero(const SimWorld& sim, int32_t myTeamId) {
    for (const auto& pr : sim.pvpMatchState().players) {
        if (pr.teamId != myTeamId && pr.alive && pr.heroHandle.valid() && sim.isUnitAlive(pr.heroHandle)) {
            return pr.heroHandle;
        }
    }
    return kInvalidEntity;
}

} // namespace

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
    BakedObjectDB baked = demo.objectDb.bake();

    // 1) LockstepSession 6-player capacity, clamping, diagnostics & PvP command wire roundtrip
    {
        WCE_EXPECT_EQ(LockstepSession::kMaxParticipants, 6);
        WCE_EXPECT_EQ(LockstepSession::kMaxRemotePeers, static_cast<std::size_t>(5));

        LockstepSession clamped(1, {1, 2, 3, 4, 5, 6, 7, 8}, 3);
        WCE_EXPECT_EQ(clamped.participants().size(), static_cast<std::size_t>(6));
        WCE_EXPECT_EQ(clamped.participants().back(), 6);

        // Before committing, all 6 participants are missing for turn 0; after local commit, 5 remain.
        WCE_EXPECT_EQ(clamped.missingPeersForCurrentTurn().size(), static_cast<std::size_t>(6));
        SimCommand teamCmd;
        teamCmd.kind = SimCommandKind::SetPvpTeams;
        teamCmd.protoOrAbilityId = "1:1;2:2;3:1;4:2;5:1;6:2";
        clamped.queueLocalCommand(teamCmd);
        LockstepTurnPacket pkt = clamped.commitLocalTurn(0x123456789ABCDEF0ULL);
        WCE_EXPECT_EQ(clamped.missingPeersForCurrentTurn().size(), static_cast<std::size_t>(5));

        const auto bytes = pkt.serialize();
        LockstepTurnPacket decoded;
        WCE_EXPECT_TRUE(decoded.deserialize(bytes));
        WCE_EXPECT_EQ(decoded.turnId, pkt.turnId);
        WCE_EXPECT_EQ(decoded.playerId, 1);
        WCE_EXPECT_EQ(decoded.worldStateHash, 0x123456789ABCDEF0ULL);
        WCE_EXPECT_EQ(decoded.commands.size(), static_cast<std::size_t>(1));
        WCE_EXPECT_EQ(static_cast<int>(decoded.commands[0].kind), static_cast<int>(SimCommandKind::SetPvpTeams));
        WCE_EXPECT_EQ(decoded.commands[0].protoOrAbilityId, std::string("1:1;2:2;3:1;4:2;5:1;6:2"));
    }

    // 2) 2-Peer Lockstep: SetPvpTeams monster isolation, local stealth projection parity,
    //    and 2v2 Arena (2 humans + 2 AI bots) full roundtrip with distinct fogViewerPlayer_
    {
        constexpr uint64_t kSeed = 20261280ULL;
        std::vector<std::unique_ptr<SimWorld>> sims;
        std::vector<std::unique_ptr<LockstepSession>> sessions;
        for (int32_t pid = 1; pid <= 2; ++pid) {
            auto s = MakePvpOverworld(baked, kSeed);
            s->setFogViewerPlayer(pid); // Local viewer differs per peer — must NEVER pollute world hash!
            EntityHandle h1 = s->spawnHeroClass(1, "warrior", 14.0f, 18.0f);
            EntityHandle h2 = s->spawnHeroClass(2, "rogue", 32.0f, 18.0f);
            WCE_EXPECT_TRUE(h1.valid() && h2.valid());
            s->setMainHero(1, h1);
            s->setMainHero(2, h2);
            // Author a map monster under owner 2: SetPvpTeams must isolate it to owner 7.
            EntityHandle creep = s->createUnit(2, "unit.base.melee", 24.0f, 28.0f);
            WCE_EXPECT_TRUE(creep.valid());
            sims.push_back(std::move(s));
            sessions.push_back(std::make_unique<LockstepSession>(pid, std::vector<int32_t>{1, 2}, 3));
        }

        // Turn 0: both peers submit SetPvpTeams("1:1;2:2")
        for (std::size_t i = 0; i < 2; ++i) {
            SimCommand tc;
            tc.kind = SimCommandKind::SetPvpTeams;
            tc.protoOrAbilityId = "1:1;2:2";
            sessions[i]->queueLocalCommand(tc);
        }
        RunLockstepTurn(sims, sessions);

        WCE_EXPECT_TRUE(sims[0]->areEnemies(1, 2));
        WCE_EXPECT_TRUE(sims[1]->areEnemies(1, 2));
        // Overworld creep originally placed as owner 2 must now be owner 7
        bool creepMovedTo7 = false;
        for (EntityHandle h : sims[0]->allAliveUnits()) {
            if (auto iv = sims[0]->inspectUnit(h); iv && !iv->isHero && iv->protoId == "unit.base.melee") {
                WCE_EXPECT_EQ(iv->owner, 7);
                creepMovedTo7 = true;
            }
        }
        WCE_EXPECT_TRUE(creepMovedTo7);

        // Local stealth projection check: apply Stealth to P2's Rogue (18 units away from P1)
        const EntityHandle p2Rogue = sims[0]->getMainHero(2);
        for (auto& s : sims) {
            s->addBuffFromSource(p2Rogue, p2Rogue, "buff.base.stealth", 10.0f);
        }
        const RenderSnapshot snap1 = sims[0]->buildSnapshotNow();
        const RenderSnapshot snap2 = sims[1]->buildSnapshotNow();
        bool p1SeesHidden = false;
        bool p2SeesVisible = false;
        for (const auto& u : snap1.units) {
            if (u.handle == p2Rogue) p1SeesHidden = (u.isStealth && u.hiddenFromLocalViewer);
        }
        for (const auto& u : snap2.units) {
            if (u.handle == p2Rogue) p2SeesVisible = (u.isStealth && !u.hiddenFromLocalViewer);
        }
        WCE_EXPECT_TRUE(p1SeesHidden);
        WCE_EXPECT_TRUE(p2SeesVisible);
        WCE_EXPECT_EQ(sims[0]->computeWorldHash(), sims[1]->computeWorldHash());

        // Enter Arena2v2 (FourPillars, normalized gear, 2 bots fill remaining slots)
        {
            SimCommand startCmd;
            startCmd.kind = SimCommandKind::StartPvpMatch;
            startCmd.slotIndex = (static_cast<int32_t>(PvpMode::Arena2v2) << 8) | static_cast<int32_t>(PvpArenaMap::FourPillars);
            startCmd.level = 1; // normalizeGear = true
            startCmd.protoOrAbilityId = "20261288";
            sessions[0]->queueLocalCommand(startCmd);
        }
        RunLockstepTurn(sims, sessions);
        WCE_EXPECT_TRUE(sims[0]->pvpMatchState().active);
        WCE_EXPECT_EQ(sims[0]->pvpMatchState().players.size(), static_cast<std::size_t>(4));

        // Both human peers ready up -> countdown compresses to 3s (90 ticks = 30 turns)
        for (std::size_t i = 0; i < 2; ++i) {
            SimCommand rc;
            rc.kind = SimCommandKind::ReadyPvpMatch;
            sessions[i]->queueLocalCommand(rc);
        }
        for (int t = 0; t < 35; ++t) RunLockstepTurn(sims, sessions);
        WCE_EXPECT_EQ(static_cast<int>(sims[0]->pvpMatchState().phase), static_cast<int>(PvpMatchPhase::Active));
        WCE_EXPECT_TRUE(sims[0]->pvpMatchState().gatesOpen);

        // Issue combat & trinket commands over 35 turns (105 ticks)
        for (int t = 0; t < 35; ++t) {
            if (t == 0) {
                EntityHandle h1 = FindArenaHero(*sims[0], 1);
                EntityHandle h2 = FindArenaHero(*sims[1], 2);
                EntityHandle e1 = FindFirstEnemyArenaHero(*sims[0], 1);
                EntityHandle e2 = FindFirstEnemyArenaHero(*sims[1], 2);
                if (h1.valid() && e1.valid()) {
                    SimCommand atk;
                    atk.kind = SimCommandKind::AttackTarget;
                    atk.units = {e1, h1};
                    sessions[0]->queueLocalCommand(atk);
                }
                if (h2.valid() && e2.valid()) {
                    SimCommand atk;
                    atk.kind = SimCommandKind::AttackTarget;
                    atk.units = {e2, h2};
                    sessions[1]->queueLocalCommand(atk);
                }
            }
            if (t == 15) {
                EntityHandle h1 = FindArenaHero(*sims[0], 1);
                if (h1.valid()) {
                    SimCommand tr;
                    tr.kind = SimCommandKind::CastPvpTrinket;
                    tr.units = {h1};
                    sessions[0]->queueLocalCommand(tr);
                }
            }
            RunLockstepTurn(sims, sessions);
        }

        // Leave arena via lockstep command and confirm lossless overworld restoration parity
        {
            SimCommand lc;
            lc.kind = SimCommandKind::LeavePvpMatch;
            sessions[0]->queueLocalCommand(lc);
        }
        RunLockstepTurn(sims, sessions);
        WCE_EXPECT_TRUE(!sims[0]->pvpMatchState().active);
        WCE_EXPECT_TRUE(!sims[1]->pvpMatchState().active);
        WCE_EXPECT_EQ(sims[0]->computeWorldHash(), sims[1]->computeWorldHash());
    }

    // 3) 4-Peer (2v2) Lockstep Determinism on CentralAltar
    {
        constexpr uint64_t kSeed = 20261291ULL;
        const std::vector<int32_t> pids = {1, 2, 3, 4};
        const char* classes[4] = {"warrior", "mage", "priest", "rogue"};
        std::vector<std::unique_ptr<SimWorld>> sims;
        std::vector<std::unique_ptr<LockstepSession>> sessions;
        for (int32_t pid : pids) {
            auto s = MakePvpOverworld(baked, kSeed);
            s->setFogViewerPlayer(pid);
            for (int32_t p = 1; p <= 4; ++p) {
                EntityHandle h = s->spawnHeroClass(p, classes[p - 1], 10.0f + p * 3.0f, 16.0f);
                WCE_EXPECT_TRUE(h.valid());
                s->setMainHero(p, h);
            }
            sims.push_back(std::move(s));
            sessions.push_back(std::make_unique<LockstepSession>(pid, pids, 3));
        }
        for (std::size_t i = 0; i < 4; ++i) {
            SimCommand tc;
            tc.kind = SimCommandKind::SetPvpTeams;
            tc.protoOrAbilityId = "1:1;2:2;3:1;4:2";
            sessions[i]->queueLocalCommand(tc);
        }
        RunLockstepTurn(sims, sessions);

        SimCommand startCmd;
        startCmd.kind = SimCommandKind::StartPvpMatch;
        startCmd.slotIndex = (static_cast<int32_t>(PvpMode::Arena2v2) << 8) | static_cast<int32_t>(PvpArenaMap::CentralAltar);
        startCmd.level = 1;
        startCmd.protoOrAbilityId = "20261292";
        sessions[0]->queueLocalCommand(startCmd);
        RunLockstepTurn(sims, sessions);
        WCE_EXPECT_EQ(sims[0]->pvpMatchState().players.size(), static_cast<std::size_t>(4));
        for (const auto& pr : sims[0]->pvpMatchState().players) WCE_EXPECT_TRUE(!pr.isBot);

        for (std::size_t i = 0; i < 4; ++i) {
            SimCommand rc;
            rc.kind = SimCommandKind::ReadyPvpMatch;
            sessions[i]->queueLocalCommand(rc);
        }
        for (int t = 0; t < 45; ++t) {
            if (t == 32) {
                for (std::size_t i = 0; i < 4; ++i) {
                    const int32_t pid = static_cast<int32_t>(i + 1);
                    const int32_t team = (pid == 1 || pid == 3) ? 1 : 2;
                    EntityHandle me = FindArenaHero(*sims[i], pid);
                    EntityHandle enemy = FindFirstEnemyArenaHero(*sims[i], team);
                    if (me.valid() && enemy.valid()) {
                        SimCommand atk;
                        atk.kind = SimCommandKind::AttackTarget;
                        atk.units = {enemy, me};
                        sessions[i]->queueLocalCommand(atk);
                    }
                }
            }
            RunLockstepTurn(sims, sessions);
        }
        WCE_EXPECT_TRUE(sims[0]->pvpMatchState().gatesOpen);
    }

    // 4) 6-Peer (3v3 Full Human) Lockstep Determinism on TwinBridges + Binary .wrep Replay Verification
    {
        constexpr uint64_t kSeed = 20261299ULL;
        const std::vector<int32_t> pids = {1, 2, 3, 4, 5, 6};
        const char* classes[6] = {"warrior", "mage", "priest", "rogue", "hunter", "paladin"};

        auto initSixPlayerOverworld = [&](int32_t fogViewer) {
            auto s = MakePvpOverworld(baked, kSeed);
            s->setFogViewerPlayer(fogViewer);
            for (int32_t p = 1; p <= 6; ++p) {
                EntityHandle h = s->spawnHeroClass(p, classes[p - 1], 8.0f + p * 3.0f, 18.0f);
                WCE_EXPECT_TRUE(h.valid());
                s->setMainHero(p, h);
            }
            return s;
        };

        std::vector<std::unique_ptr<SimWorld>> sims;
        std::vector<std::unique_ptr<LockstepSession>> sessions;
        for (int32_t pid : pids) {
            sims.push_back(initSixPlayerOverworld(pid));
            sessions.push_back(std::make_unique<LockstepSession>(pid, pids, 3));
        }

        // Turn 0: all 6 clients commit identical SetPvpTeams("1:1;2:2;3:1;4:2;5:1;6:2")
        for (std::size_t i = 0; i < 6; ++i) {
            SimCommand tc;
            tc.kind = SimCommandKind::SetPvpTeams;
            tc.protoOrAbilityId = "1:1;2:2;3:1;4:2;5:1;6:2";
            sessions[i]->queueLocalCommand(tc);
        }
        RunLockstepTurn(sims, sessions);

        // Turn 1: Host starts 3v3 TwinBridges arena with gear normalization
        {
            SimCommand startCmd;
            startCmd.kind = SimCommandKind::StartPvpMatch;
            startCmd.slotIndex = (static_cast<int32_t>(PvpMode::Arena3v3) << 8) | static_cast<int32_t>(PvpArenaMap::TwinBridges);
            startCmd.level = 1;
            startCmd.protoOrAbilityId = "20261300";
            sessions[0]->queueLocalCommand(startCmd);
        }
        RunLockstepTurn(sims, sessions);

        WCE_EXPECT_TRUE(sims[0]->pvpMatchState().active);
        WCE_EXPECT_EQ(sims[0]->pvpMatchState().players.size(), static_cast<std::size_t>(6));
        int32_t blueCnt = 0, redCnt = 0, botCnt = 0;
        for (const auto& pr : sims[0]->pvpMatchState().players) {
            if (pr.teamId == 1) ++blueCnt;
            else if (pr.teamId == 2) ++redCnt;
            if (pr.isBot) ++botCnt;
        }
        WCE_EXPECT_EQ(blueCnt, 3);
        WCE_EXPECT_EQ(redCnt, 3);
        WCE_EXPECT_EQ(botCnt, 0);

        // Turn 2: all 6 players ready up
        for (std::size_t i = 0; i < 6; ++i) {
            SimCommand rc;
            rc.kind = SimCommandKind::ReadyPvpMatch;
            sessions[i]->queueLocalCommand(rc);
        }

        // Run 80 turns (240 ticks = 8s): countdown -> gates open -> 3v3 combat with movement, abilities & trinkets
        for (int t = 0; t < 80; ++t) {
            if (t == 32) {
                for (std::size_t i = 0; i < 6; ++i) {
                    const int32_t pid = static_cast<int32_t>(i + 1);
                    const int32_t team = (pid % 2 == 1) ? 1 : 2;
                    EntityHandle me = FindArenaHero(*sims[i], pid);
                    EntityHandle enemy = FindFirstEnemyArenaHero(*sims[i], team);
                    if (me.valid() && enemy.valid()) {
                        SimCommand atk;
                        atk.kind = SimCommandKind::AttackTarget;
                        atk.units = {enemy, me};
                        sessions[i]->queueLocalCommand(atk);
                    }
                }
            } else if (t == 46) {
                // Everyone casts slot 0 toward arena center or nearest enemy
                for (std::size_t i = 0; i < 6; ++i) {
                    const int32_t pid = static_cast<int32_t>(i + 1);
                    const int32_t team = (pid % 2 == 1) ? 1 : 2;
                    EntityHandle me = FindArenaHero(*sims[i], pid);
                    EntityHandle enemy = FindFirstEnemyArenaHero(*sims[i], team);
                    if (me.valid() && sims[i]->isUnitAlive(me)) {
                        SimCommand cast;
                        cast.kind = SimCommandKind::CastAbilitySlot;
                        cast.units = {me};
                        if (enemy.valid()) cast.units.push_back(enemy);
                        cast.slotIndex = 0;
                        cast.targetPos = {28.0f, 22.0f};
                        sessions[i]->queueLocalCommand(cast);
                    }
                }
            } else if (t == 58) {
                // Blue team uses Gladiator's Medallion trinket, Red team repositions
                for (std::size_t i = 0; i < 6; ++i) {
                    const int32_t pid = static_cast<int32_t>(i + 1);
                    EntityHandle me = FindArenaHero(*sims[i], pid);
                    if (!me.valid() || !sims[i]->isUnitAlive(me)) continue;
                    if (pid % 2 == 1) {
                        SimCommand tr;
                        tr.kind = SimCommandKind::CastPvpTrinket;
                        tr.units = {me};
                        sessions[i]->queueLocalCommand(tr);
                    } else {
                        SimCommand mv;
                        mv.kind = SimCommandKind::MoveUnits;
                        mv.units = {me};
                        mv.targetPos = {28.0f, 22.0f};
                        sessions[i]->queueLocalCommand(mv);
                    }
                }
            }
            RunLockstepTurn(sims, sessions);
        }

        WCE_EXPECT_TRUE(sims[0]->pvpMatchState().gatesOpen);
        const uint64_t finalMatchHash = sims[0]->computeWorldHash();
        const uint64_t finalTick = sims[0]->currentTick();
        for (std::size_t i = 1; i < 6; ++i) {
            WCE_EXPECT_EQ(sims[i]->computeWorldHash(), finalMatchHash);
            WCE_EXPECT_EQ(sims[i]->currentTick(), finalTick);
        }

        // Binary .wrep Replay Save -> Load -> Full Playback Determinism Check
        auto tmpWrep = std::filesystem::temp_directory_path() / "wce_test_pvp_3v3_lockstep.wrep";
        std::string repErr;
        WCE_EXPECT_TRUE(ReplayFile::SaveToFile(tmpWrep, sims[0]->recordedReplay(), "TwinBridges3v3", &repErr));
        ReplayLog loadedRep;
        std::string loadedName;
        WCE_EXPECT_TRUE(ReplayFile::LoadFromFile(tmpWrep, loadedRep, &loadedName, &repErr));
        WCE_EXPECT_EQ(loadedName, std::string("TwinBridges3v3"));
        WCE_EXPECT_EQ(loadedRep.seed, kSeed);
        WCE_EXPECT_TRUE(!loadedRep.commands.empty());
        std::filesystem::remove(tmpWrep);

        auto simReplay = initSixPlayerOverworld(1);
        simReplay->setMultiplayerSession(true);
        simReplay->loadReplayForPlayback(loadedRep);
        for (uint64_t tk = 0; tk < finalTick; ++tk) {
            WCE_EXPECT_TRUE(simReplay->stepTick());
        }
        WCE_EXPECT_EQ(simReplay->currentTick(), finalTick);
        WCE_EXPECT_EQ(simReplay->computeWorldHash(), finalMatchHash);
    }

    if (wce::test::gFailures == 0) {
        std::cout << "[PASS] test_pvp_lockstep_determinism (6-player lockstep + 1v1/2v2/3v3 + stealth projection + .wrep replay)\n";
        return 0;
    }
    return 1;
}
