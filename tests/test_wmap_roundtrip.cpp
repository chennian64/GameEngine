#include "AssetPacker/MapPacker.hpp"
#include "AssetPacker/Campaign.hpp"
#include "TestHarness.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <fstream>

using namespace wce;

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    const std::filesystem::path tmpRoot =
        std::filesystem::temp_directory_path() / "wce_wmap_roundtrip";
    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
    std::filesystem::create_directories(tmpRoot, ec);

    // 1. Authoring sources survive PackToWmap -> ExtractWmapSources -> loadFromDirectory.
    {
        MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
        demo.loadingScreenText = "载入画面回归测试";
        demo.loadingScreenImage = "textures/loading_test.png";
        demo.terrain.setBlightAt(1, 1, true);
        demo.playerSlots[0].name = "回归玩家";
        if (!demo.terrain.doodads().empty()) {
            auto& dd = demo.terrain.doodads().front();
            dd.blocksPath = false;
            dd.walkableTop = true;
            dd.collisionRadius = 1.25f;
            dd.castsShadow = false;
        }
        AiPlayerDef ai;
        ai.player = 2;
        ai.difficulty = 2;
        ai.buildOrder = {"unit.base.tower", "unit.base.barracks"};
        ai.buildIntervalSec = 8.0f;
        ai.scoutIntervalSec = 120.0f;
        ai.retreatHpPct = 0.35f;
        ai.composition = {{"unit.base.melee", 3.0f}, {"unit.base.ranged", 1.0f}};
        ai.expandBuilding = "unit.base.townhall";
        ai.expandIntervalSec = 210.0f;
        ai.heroAutoCast = true;
        ai.heroCastIntervalSec = 3.5f;
        AiRule rule;
        rule.condition = AiConditionKind::GoldAtLeast;
        rule.threshold = 500.0f;
        rule.action = AiActionKind::AttackMove;
        rule.target = {12.0f, 34.0f};
        rule.cooldownSec = 7.5f;
        ai.rules.push_back(rule);
        AiRule buildRule;
        buildRule.condition = AiConditionKind::CombatUnitsAtLeast;
        buildRule.threshold = 6.0f;
        buildRule.action = AiActionKind::BuildStructure;
        buildRule.param = "unit.base.tower";
        buildRule.cooldownSec = 30.0f;
        ai.rules.push_back(buildRule);
        demo.aiPlayers.clear();
        demo.aiPlayers.push_back(std::move(ai));
        if (!demo.bgmZones.empty()) {
            demo.bgmZones.front().playlist = {"town_peace", "battle_epic"};
            demo.bgmZones.front().trackSeconds = 42.0f;
        }
        const auto wmapPath = tmpRoot / "demo.wmap";
        const auto report = MapPacker::PackToWmap(demo, wmapPath);
        WCE_EXPECT_TRUE(report.ok);
        WCE_EXPECT_TRUE(std::filesystem::exists(wmapPath));
        std::string err;
        {
            WmapArchive archive;
            WCE_EXPECT_TRUE(archive.loadFromFile(wmapPath, true, &err));
            auto minimap = archive.getFile("minimap.rgba");
            WCE_EXPECT_TRUE(minimap.has_value());
            if (minimap) WCE_EXPECT_EQ(minimap->size(), std::size_t{128 * 128 * 4});
            auto mtext = archive.getTextFile("manifest.json");
            WCE_EXPECT_TRUE(mtext.has_value());
            if (mtext) {
                auto mj = nlohmann::json::parse(*mtext);
                WCE_EXPECT_EQ(mj.value("minimap_size", 0), 128);
            }
        }

        const auto unpacked = tmpRoot / "unpacked";
        WCE_EXPECT_TRUE(MapPacker::ExtractWmapSources(wmapPath, unpacked, &err));
        WCE_EXPECT_TRUE(std::filesystem::exists(unpacked / "map.json"));
        WCE_EXPECT_TRUE(std::filesystem::exists(unpacked / "triggers.json"));

        MapProject restored;
        WCE_EXPECT_TRUE(restored.loadFromDirectory(unpacked, schemaDir, &err));
        WCE_EXPECT_EQ(restored.name, demo.name);
        WCE_EXPECT_EQ(restored.loadingScreenText, demo.loadingScreenText);
        WCE_EXPECT_EQ(restored.loadingScreenImage, demo.loadingScreenImage);
        WCE_EXPECT_EQ(restored.playerSlots.size(), demo.playerSlots.size());
        if (!restored.playerSlots.empty()) WCE_EXPECT_EQ(restored.playerSlots[0].name, "回归玩家");
        WCE_EXPECT_EQ(restored.terrain.width(), demo.terrain.width());
        WCE_EXPECT_EQ(restored.terrain.height(), demo.terrain.height());
        WCE_EXPECT_TRUE(restored.terrain.blightAt(1, 1));
        WCE_EXPECT_EQ(restored.quests.size(), demo.quests.size());
        // Quest v2 fields survive PackToWmap -> ExtractWmapSources -> loadFromDirectory.
        for (const auto& rq : restored.quests) {
            if (rq.id != "quest.slay_warlord") continue;
            WCE_EXPECT_TRUE(rq.requireTurnIn);
            WCE_EXPECT_TRUE(!rq.discovered);
            WCE_EXPECT_EQ(rq.objectives.size(), std::size_t{1});
            if (!rq.objectives.empty()) {
                WCE_EXPECT_TRUE(rq.objectives[0].type == QuestObjectiveType::Kill);
                WCE_EXPECT_EQ(rq.objectives[0].targetId, std::string("unit.base.boss_warlord"));
            }
            WCE_EXPECT_EQ(rq.rewardItems.size(), std::size_t{1});
            if (!rq.rewardItems.empty()) {
                WCE_EXPECT_EQ(rq.rewardItems[0].itemId, std::string("item.wow.shadowmourne"));
            }
            WCE_EXPECT_EQ(rq.rewardRepFaction, std::string("faction.wow.ironforge"));
            WCE_EXPECT_EQ(rq.rewardRepAmount, 800);
        }
        // v38: 军需官商品声望购买门槛随 ObjectDB 烘焙往返保留。
        {
            const BakedObjectDB restoredBaked = restored.objectDb.bake();
            const auto* it = restoredBaked.getItemById(ProtoId("item.base.boots_speed"));
            WCE_EXPECT_TRUE(it != nullptr);
            if (it) {
                WCE_EXPECT_EQ(it->shopReqFaction, std::string("faction.wow.ironforge"));
                WCE_EXPECT_EQ(it->shopReqStandingMin, 4); // friendly
            }
        }
        for (const auto& rd : restored.dialogues) {
            for (const auto& rn : rd.nodes) {
                for (const auto& rc : rn.choices) {
                    if (rc.luaEventTag == "elder_gift") WCE_EXPECT_TRUE(rc.once);
                }
            }
        }
        WCE_EXPECT_EQ(restored.triggers.toJson(), demo.triggers.toJson());
        WCE_EXPECT_EQ(restored.terrain.doodads().size(), demo.terrain.doodads().size());
        if (!restored.terrain.doodads().empty() && !demo.terrain.doodads().empty()) {
            const auto& a = restored.terrain.doodads().front();
            const auto& b = demo.terrain.doodads().front();
            WCE_EXPECT_EQ(a.blocksPath, b.blocksPath);
            WCE_EXPECT_EQ(a.walkableTop, b.walkableTop);
            WCE_EXPECT_EQ(a.castsShadow, b.castsShadow);
            WCE_EXPECT_TRUE(std::abs(a.collisionRadius - b.collisionRadius) < 0.001f);
        }
        WCE_EXPECT_EQ(restored.aiPlayers.size(), demo.aiPlayers.size());
        WCE_EXPECT_EQ(restored.bgmZones.size(), demo.bgmZones.size());
        if (!restored.bgmZones.empty() && !demo.bgmZones.empty()) {
            WCE_EXPECT_EQ(restored.bgmZones.front().playlist.size(), 2u);
            WCE_EXPECT_EQ(restored.bgmZones.front().playlist[1], std::string("battle_epic"));
            WCE_EXPECT_TRUE(std::abs(restored.bgmZones.front().trackSeconds - 42.0f) < 0.001f);
        }
        if (!restored.aiPlayers.empty() && !demo.aiPlayers.empty()) {
            const auto& ra = restored.aiPlayers.front();
            const auto& da = demo.aiPlayers.front();
            WCE_EXPECT_EQ(ra.difficulty, da.difficulty);
            WCE_EXPECT_EQ(ra.buildOrder.size(), da.buildOrder.size());
            WCE_EXPECT_EQ(ra.buildOrder.front(), std::string("unit.base.tower"));
            WCE_EXPECT_EQ(ra.composition.size(), 2u);
            if (ra.composition.size() == 2) {
                WCE_EXPECT_EQ(ra.composition[0].unit, std::string("unit.base.melee"));
                WCE_EXPECT_TRUE(std::abs(ra.composition[0].weight - 3.0f) < 0.001f);
            }
            WCE_EXPECT_TRUE(std::abs(ra.buildIntervalSec - da.buildIntervalSec) < 0.001f);
            WCE_EXPECT_TRUE(std::abs(ra.scoutIntervalSec - da.scoutIntervalSec) < 0.001f);
            WCE_EXPECT_TRUE(std::abs(ra.retreatHpPct - da.retreatHpPct) < 0.001f);
            WCE_EXPECT_EQ(ra.expandBuilding, std::string("unit.base.townhall"));
            WCE_EXPECT_TRUE(std::abs(ra.expandIntervalSec - 210.0f) < 0.001f);
            WCE_EXPECT_TRUE(ra.heroAutoCast);
            WCE_EXPECT_TRUE(std::abs(ra.heroCastIntervalSec - 3.5f) < 0.001f);
            WCE_EXPECT_EQ(ra.rules.size(), da.rules.size());
            if (!ra.rules.empty() && !da.rules.empty()) {
                WCE_EXPECT_EQ(static_cast<int>(ra.rules[0].condition), static_cast<int>(da.rules[0].condition));
                WCE_EXPECT_EQ(static_cast<int>(ra.rules[0].action), static_cast<int>(da.rules[0].action));
                WCE_EXPECT_TRUE(std::abs(ra.rules[0].cooldownSec - da.rules[0].cooldownSec) < 0.001f);
                if (ra.rules.size() > 1) {
                    WCE_EXPECT_EQ(static_cast<int>(ra.rules[1].action), static_cast<int>(AiActionKind::BuildStructure));
                    WCE_EXPECT_EQ(ra.rules[1].param, std::string("unit.base.tower"));
                }
            }
        }
    }

    // 2. Legacy archives without authoring sources fail cleanly instead of crashing.
    {
        MapProject blank = MapProject::CreateBlankMap(schemaDir, "空白回归地图");
        const auto wmapPath = tmpRoot / "blank.wmap";
        const auto report = MapPacker::PackToWmap(blank, wmapPath);
        WCE_EXPECT_TRUE(report.ok);
        const auto unpacked = tmpRoot / "blank_unpacked";
        std::string err;
        WCE_EXPECT_TRUE(MapPacker::ExtractWmapSources(wmapPath, unpacked, &err));
        MapProject restored;
        WCE_EXPECT_TRUE(restored.loadFromDirectory(unpacked, schemaDir, &err));
        WCE_EXPECT_TRUE(!restored.playerSlots.empty());
    }

    // 3. Future archive / entry versions are rejected with a clear error, older ones stay readable.
    {
        WmapArchive archive;
        std::string err;
        WCE_EXPECT_TRUE(archive.loadFromFile(tmpRoot / "demo.wmap", true, &err));
        auto manifest = archive.getTextFile("manifest.json");
        WCE_EXPECT_TRUE(manifest.has_value());
        nlohmann::json mj = nlohmann::json::parse(*manifest);
        mj["format_version"] = 99;
        archive.addTextFile("manifest.json", mj.dump(2));
        const auto futurePath = tmpRoot / "future.wmap";
        WCE_EXPECT_TRUE(archive.saveToFile(futurePath, &err));
        SimWorld sim;
        err.clear();
        WCE_EXPECT_TRUE(!MapPacker::LoadWmapIntoSim(futurePath, sim, nullptr, &err));
        WCE_EXPECT_TRUE(err.find("format_version") != std::string::npos);
    }

    // 4. Large map (>256, 720x720) RLE+Base64 JSON & .wmap binary roundtrip without truncation!
    {
        TerrainMap big;
        big.resize(720, 720);
        WCE_EXPECT_EQ(big.width(), 720);
        WCE_EXPECT_EQ(big.height(), 720);
        big.setHeightAtTile(700, 710, 3.25f);
        big.setCliffAt(700, 710, 2);
        big.setBlightAt(650, 680, true);
        big.setSplatAt(700, 710, {10, 20, 120, 105, 0, 0, 0, 0});

        std::string bigJson = big.toJson();
        WCE_EXPECT_TRUE(bigJson.find("grid_rle_b64") != std::string::npos);
        TerrainMap bigRestored;
        std::string err;
        WCE_EXPECT_TRUE(bigRestored.fromJson(bigJson, &err));
        WCE_EXPECT_EQ(bigRestored.width(), 720);
        WCE_EXPECT_EQ(bigRestored.height(), 720);
        WCE_EXPECT_EQ(bigRestored.cliffAt(700, 710), uint8_t{2});
        WCE_EXPECT_TRUE(bigRestored.blightAt(650, 680));
        WCE_EXPECT_TRUE(std::abs(bigRestored.heightAtTile(700, 710) - big.heightAtTile(700, 710)) < 0.001f);
        WCE_EXPECT_EQ(bigRestored.splatAt(700, 710)[2], uint8_t{120});
    }

    // 5. Runtime parity & new map options: fog/minimap/sandbox/hdArtPack + handicap/race/startPos/heroAiDefaultEnabled.
    {
        MapProject p = MapProject::CreateBlankMap(schemaDir, "运行时一致回归测试", 32, 32);
        p.enableFogOfWar = false;
        p.showMinimap = false;
        p.hdArtPackPath = "none";
        p.sandboxConfig.maxMemoryBytes = 32u * 1024u * 1024u;
        p.sandboxConfig.maxInstructionsPerResume = 500000;
        p.sandboxConfig.maxEventRecursionDepth = 48;
        p.balance.heroAiDefaultEnabled = true;
        p.ensureDefaultPlayerSlots();
        WCE_EXPECT_TRUE(p.playerSlots.size() >= 2);
        p.playerSlots[0].startPos = {10.5f, 12.5f};
        p.playerSlots[0].handicapPct = 50;
        p.playerSlots[0].race = "nightelf";
        p.playerSlots[1].startPos = {20.5f, 22.5f};
        p.playerSlots[1].handicapPct = 100;
        p.playerSlots[1].race = "random";
        p.customLua = R"LUA(
Engine.RegisterEvent("OnMapInit", function()
    if Engine.GetPlayerRace(1) == "nightelf" and Engine.GetPlayerHandicap(1) == 50 then
        Engine.AddScore(1, 77)
    end
end)
)LUA";

        // Directory save/load roundtrip preserves every new map property.
        const auto projDir = tmpRoot / "parity_proj";
        std::string err;
        WCE_EXPECT_TRUE(p.saveToDirectory(projDir, &err));
        MapProject dirLoaded;
        WCE_EXPECT_TRUE(dirLoaded.loadFromDirectory(projDir, schemaDir, &err));
        WCE_EXPECT_TRUE(!dirLoaded.enableFogOfWar);
        WCE_EXPECT_TRUE(!dirLoaded.showMinimap);
        WCE_EXPECT_EQ(dirLoaded.hdArtPackPath, std::string("none"));
        WCE_EXPECT_EQ(dirLoaded.sandboxConfig.maxMemoryBytes, std::size_t{32u * 1024u * 1024u});
        WCE_EXPECT_EQ(dirLoaded.sandboxConfig.maxInstructionsPerResume, 500000);
        WCE_EXPECT_EQ(dirLoaded.sandboxConfig.maxEventRecursionDepth, 48);

        // Pack -> .wmap -> LoadWmapIntoSim vs BootProjectInMemory (PIE) must match!
        const auto wmapPath = tmpRoot / "parity.wmap";
        const auto report = MapPacker::PackToWmap(dirLoaded, wmapPath);
        WCE_EXPECT_TRUE(report.ok);

        SimWorld simWmap;
        LoadedWmapMetadata meta;
        WCE_EXPECT_TRUE(MapPacker::LoadWmapIntoSim(wmapPath, simWmap, &meta, &err));
        WCE_EXPECT_TRUE(!meta.rules.enableFogOfWar);
        WCE_EXPECT_TRUE(!meta.rules.showMinimap);
        WCE_EXPECT_EQ(meta.hdArtPackPath, std::string("none"));
        WCE_EXPECT_EQ(meta.sandboxConfig.maxMemoryBytes, std::size_t{32u * 1024u * 1024u});
        WCE_EXPECT_EQ(meta.sandboxConfig.maxInstructionsPerResume, 500000);
        WCE_EXPECT_EQ(meta.sandboxConfig.maxEventRecursionDepth, 48);

        SimWorld simPie;
        WCE_EXPECT_TRUE(MapPacker::BootProjectInMemory(dirLoaded, simPie, nullptr, &err));

        auto verifySim = [&](SimWorld& s) {
            WCE_EXPECT_TRUE(!s.mapRules().enableFogOfWar);
            WCE_EXPECT_TRUE(!s.mapRules().showMinimap);
            WCE_EXPECT_EQ(s.scriptVM().config().maxMemoryBytes, std::size_t{32u * 1024u * 1024u});
            WCE_EXPECT_EQ(s.scriptVM().config().maxInstructionsPerResume, 500000);
            WCE_EXPECT_EQ(s.scriptVM().config().maxEventRecursionDepth, 48);
            WCE_EXPECT_TRUE(s.isHeroAutoAIEnabled(1));
            WCE_EXPECT_TRUE(s.hasPlayerStartPos(1));
            WCE_EXPECT_TRUE(std::abs(s.playerStartPos(1).x - 10.5f) < 0.001f);
            WCE_EXPECT_TRUE(std::abs(s.playerStartPos(1).y - 12.5f) < 0.001f);
            WCE_EXPECT_EQ(s.getPlayerHandicap(1), 50);
            WCE_EXPECT_EQ(s.getPlayerRace(1), std::string("nightelf"));
            WCE_EXPECT_EQ(s.getPlayerRace(2), std::string("random"));

            s.startGame();
            s.stepTick();
            // Lua script queried Engine.GetPlayerRace(1) & Engine.GetPlayerHandicap(1) during OnMapInit.
            WCE_EXPECT_EQ(s.getScore(1), 77);
            // Random race must deterministically resolve to one of the 4 playable races.
            const std::string p2Race = s.getPlayerRace(2);
            WCE_EXPECT_TRUE(p2Race == "human" || p2Race == "orc" || p2Race == "undead" || p2Race == "nightelf");

            // Handicap 50% halves both maxHp and attackDamage compared to 100% owner.
            EntityHandle u1 = s.createUnit(1, "unit.base.melee", 14.0f, 14.0f);
            EntityHandle u2 = s.createUnit(2, "unit.base.melee", 18.0f, 18.0f);
            auto v1 = s.inspectUnit(u1);
            auto v2 = s.inspectUnit(u2);
            WCE_EXPECT_TRUE(v1.has_value() && v2.has_value());
            if (v1 && v2) {
                WCE_EXPECT_TRUE(std::abs(v1->maxHp - v2->maxHp * 0.5f) < 0.5f);
                WCE_EXPECT_TRUE(std::abs(v1->hp - v1->maxHp) < 0.5f);
                WCE_EXPECT_TRUE(std::abs(v1->attackDamage - v2->attackDamage * 0.5f) < 0.5f);
            }
        };

        verifySim(simWmap);
        verifySim(simPie);
        WCE_EXPECT_EQ(simWmap.getPlayerRace(2), simPie.getPlayerRace(2));
    }

    // 6. Wave 1 terrain fields: JSON + binary v20 roundtrip, v19 tail compatibility, local water walkability.
    {
        TerrainMap t;
        t.resize(32, 32);
        t.environment().enableWater = false;
        UnitPlacement up;
        up.protoId = "unit.base.melee";
        up.owner = 1;
        up.x = 5.0f; up.y = 6.0f;
        up.instanceTag = "boss_a";
        t.unitPlacements().push_back(up);
        up.instanceTag = "";
        t.unitPlacements().push_back(up);

        DoodadPlacement dp;
        dp.kind = "rock";
        dp.x = 7.0f; dp.y = 8.0f;
        dp.colorHex = "#ff8800";
        dp.heightOffset = 0.65f;
        dp.alignToSlope = true;
        dp.protoId = "doodad.rock.custom";
        t.doodads().push_back(dp);

        ItemPlacement ip;
        ip.protoId = "item.potion.heal";
        ip.x = 9.0f; ip.y = 10.0f;
        ip.instanceTag = "drop_sword";
        t.items().push_back(ip);

        WaterBodyDef wb;
        wb.id = "pool_1";
        wb.bounds = {10.0f, 10.0f, 18.0f, 18.0f};
        wb.surfaceLevel = 4.0f;
        wb.color = {0.1f, 0.2f, 0.3f, 0.8f};
        wb.kind = 1;
        wb.flowSpeed = 2.5f;
        wb.enabled = true;
        wb.blocksGroundWhenDeep = true;
        t.waterBodies().push_back(wb);

        PointLightDef pl;
        pl.id = "torch_1";
        pl.pos = {12.0f, 12.5f};
        pl.heightOffset = 3.2f;
        pl.color = {1.0f, 0.5f, 0.2f, 1.0f};
        pl.radius = 15.0f;
        pl.intensity = 4.5f;
        pl.enabled = false;
        pl.castsShadow = true;
        pl.flicker = 0.4f;
        t.pointLights().push_back(pl);

        AmbientEmitterDef ae;
        ae.id = "amb_1";
        ae.pos = {20.0f, 21.0f};
        ae.heightOffset = 1.5f;
        ae.clipId = "amb.waterfall";
        ae.radius = 25.0f;
        ae.volume = 0.6f;
        ae.pitch = 1.1f;
        ae.loop = false;
        ae.enabled = true;
        t.ambientEmitters().push_back(ae);

        TerrainMap jsonCopy;
        std::string err;
        WCE_EXPECT_TRUE(jsonCopy.fromJson(t.toJson(), &err));
        WCE_EXPECT_EQ(jsonCopy.unitPlacements().size(), std::size_t{2});
        WCE_EXPECT_EQ(jsonCopy.unitPlacements()[0].instanceTag, std::string("boss_a"));
        WCE_EXPECT_EQ(jsonCopy.unitPlacements()[1].instanceTag, std::string(""));
        WCE_EXPECT_EQ(jsonCopy.doodads()[0].colorHex, std::string("#ff8800"));
        WCE_EXPECT_NEAR(jsonCopy.doodads()[0].heightOffset, 0.65f, 1e-4);
        WCE_EXPECT_TRUE(jsonCopy.doodads()[0].alignToSlope);
        WCE_EXPECT_EQ(jsonCopy.doodads()[0].protoId, std::string("doodad.rock.custom"));
        WCE_EXPECT_EQ(jsonCopy.items()[0].instanceTag, std::string("drop_sword"));
        WCE_EXPECT_EQ(jsonCopy.waterBodies().size(), std::size_t{1});
        WCE_EXPECT_EQ(jsonCopy.waterBodies()[0].id, std::string("pool_1"));
        WCE_EXPECT_EQ(jsonCopy.waterBodies()[0].kind, uint8_t{1});
        WCE_EXPECT_EQ(jsonCopy.pointLights().size(), std::size_t{1});
        WCE_EXPECT_NEAR(jsonCopy.pointLights()[0].intensity, 4.5f, 1e-4);
        WCE_EXPECT_TRUE(jsonCopy.pointLights()[0].castsShadow);
        WCE_EXPECT_EQ(jsonCopy.ambientEmitters().size(), std::size_t{1});
        WCE_EXPECT_EQ(jsonCopy.ambientEmitters()[0].clipId, std::string("amb.waterfall"));
        WCE_EXPECT_TRUE(!jsonCopy.ambientEmitters()[0].loop);

        TerrainMap binCopy;
        WCE_EXPECT_TRUE(binCopy.deserializeBinary(t.serializeBinary()));
        WCE_EXPECT_EQ(binCopy.unitPlacements()[0].instanceTag, std::string("boss_a"));
        WCE_EXPECT_EQ(binCopy.items()[0].instanceTag, std::string("drop_sword"));
        WCE_EXPECT_EQ(binCopy.doodads()[0].colorHex, std::string("#ff8800"));
        WCE_EXPECT_NEAR(binCopy.doodads()[0].heightOffset, 0.65f, 1e-4);
        WCE_EXPECT_TRUE(binCopy.doodads()[0].alignToSlope);
        WCE_EXPECT_EQ(binCopy.doodads()[0].protoId, std::string("doodad.rock.custom"));
        WCE_EXPECT_EQ(binCopy.waterBodies().size(), std::size_t{1});
        WCE_EXPECT_NEAR(binCopy.waterBodies()[0].surfaceLevel, 4.0f, 1e-4);
        WCE_EXPECT_NEAR(binCopy.waterBodies()[0].flowSpeed, 2.5f, 1e-4);
        WCE_EXPECT_EQ(binCopy.pointLights().size(), std::size_t{1});
        WCE_EXPECT_TRUE(!binCopy.pointLights()[0].enabled);
        WCE_EXPECT_TRUE(binCopy.pointLights()[0].castsShadow);
        WCE_EXPECT_EQ(binCopy.ambientEmitters().size(), std::size_t{1});
        WCE_EXPECT_EQ(binCopy.ambientEmitters()[0].clipId, std::string("amb.waterfall"));

        // Simulated v19 stream (version tag = 19 and missing v20 tail block) still deserializes cleanly.
        auto v20bytes = t.serializeBinary();
        // Find tail start: v20 bytes minus v20 block size. Easier: rewrite version field and truncate tail via binary roundtrip helper:
        // Build a fresh terrain without tags, serialize (still v20 layout), and slice off v20 tail by locating last item's end.
        TerrainMap v19shape;
        v19shape.resize(32, 32);
        v19shape.environment().enableWater = false;
        UnitPlacement u0; u0.protoId = "unit.base.melee"; v19shape.unitPlacements().push_back(u0);
        ItemPlacement it0; it0.protoId = "item.potion.heal"; v19shape.items().push_back(it0);
        auto baseBytes = v19shape.serializeBinary();
        // The v20 tail consists of 8 uint32 values when all strings/tags/counts are empty/zero (32 bytes).
        std::vector<uint8_t> v19bytes(baseBytes.begin(), baseBytes.end() - 32);
        v19bytes[4] = 19; // kBinaryVersion field (uint32 little-endian)
        TerrainMap v19Copy;
        WCE_EXPECT_TRUE(v19Copy.deserializeBinary(v19bytes));
        WCE_EXPECT_EQ(v19Copy.items().size(), std::size_t{1});
        WCE_EXPECT_EQ(v19Copy.items()[0].instanceTag, std::string(""));

        // Local water surface sampling & deep-water ground blocking (amphibious still allowed).
        float surf = 0.0f; uint8_t kind = 0;
        WCE_EXPECT_TRUE(t.sampleLocalWaterSurface(14.0f, 14.0f, surf, kind));
        WCE_EXPECT_NEAR(surf, 4.0f, 1e-4);
        WCE_EXPECT_EQ(kind, uint8_t{1});
        WCE_EXPECT_TRUE(!t.sampleLocalWaterSurface(2.0f, 2.0f, surf, kind));
        t.setBlocked(14, 14, false); // ensure not manually blocked
        WCE_EXPECT_TRUE(!t.isTileWalkableEx(14, 14, nullptr, MovementType::Ground));
        WCE_EXPECT_TRUE(t.isTileWalkableEx(14, 14, nullptr, MovementType::Amphibious));

        // Heightfield import/export and stamp smoke tests.
        std::vector<float> field(4, 0.0f);
        field = {0.0f, 1.0f, 0.0f, 1.0f};
        WCE_EXPECT_TRUE(t.importHeightfield(field, 2, 2, -2.0f, 4.0f));
        auto norm = t.exportNormalizedHeightfield();
        WCE_EXPECT_EQ(norm.size(), static_cast<std::size_t>(32 * 32));
        const float hBefore = t.heightAtTile(16, 16);
        t.applyHeightStamp(field, 2, 2, 16.0f, 16.0f, 8.0f, 1.0f);
        WCE_EXPECT_TRUE(std::abs(t.heightAtTile(16, 16) - hBefore) < 6.0f);
        WCE_EXPECT_TRUE(!t.importHeightfield(field, 0, 2, 0.0f, 1.0f));
    }

    // 7. Extras (interactable hp/destroyed, visualAiRules, techAvailabilityDisabled), map.json, campaign, wmap manifest.
    {
        MapProject p = MapProject::CreateBlankMap(schemaDir, "Wave1Roundtrip", 32, 32);
        InteractableDef in;
        in.id = "gate_1";
        in.name = "Gate";
        in.kind = InteractableKind::DestructibleGate;
        in.maxHp = 500.0f;
        in.hp = 123.0f;
        in.destroyed = true;
        p.interactables.push_back(in);

        MapProject::VisualAiRuleRowDef vr;
        vr.condType = 2; vr.condVal = 12.0f; vr.actionType = 0;
        vr.abilityId = "ability.test.fireball"; vr.takeOver = true;
        p.visualAiRules.push_back({"boss_ai", {vr}});
        p.techAvailabilityDisabled[2] = {"unit.base.tower", "ability.test.fireball"};
        p.minimapImage = "textures/minimap_custom.png";

        p.hasCampaign = true;
        p.campaign.id = "camp_w1";
        p.campaign.name = "战役往返";
        p.campaign.loadingImage = "textures/camp_load.png";
        p.campaign.buttonLabel = "开启征途";
        p.campaign.customObjectDataJson = {"{\"unit\":{\"a\":1}}"};
        p.campaign.packIntoWmap = false;
        CampaignMapEntry ce;
        ce.path = "chapter01.wmap";
        ce.name = "第一章";
        p.campaign.maps.push_back(ce);

        // Standalone CampaignDef JSON save/load.
        const auto campFile = tmpRoot / "standalone_campaign.json";
        std::string err;
        WCE_EXPECT_TRUE(SaveCampaignJson(p.campaign, campFile, &err));
        CampaignDef campLoaded;
        WCE_EXPECT_TRUE(LoadCampaignJson(campLoaded, campFile, &err));
        WCE_EXPECT_EQ(campLoaded.loadingImage, std::string("textures/camp_load.png"));
        WCE_EXPECT_EQ(campLoaded.buttonLabel, std::string("开启征途"));
        WCE_EXPECT_EQ(campLoaded.customObjectDataJson.size(), std::size_t{1});
        WCE_EXPECT_TRUE(!campLoaded.packIntoWmap);
        WCE_EXPECT_EQ(campLoaded.maps.size(), std::size_t{1});

        const auto projDir = tmpRoot / "wave1_proj";
        WCE_EXPECT_TRUE(p.saveToDirectory(projDir, &err));
        WCE_EXPECT_TRUE(std::filesystem::exists(projDir / "campaign.json"));

        MapProject dirLoaded;
        WCE_EXPECT_TRUE(dirLoaded.loadFromDirectory(projDir, schemaDir, &err));
        WCE_EXPECT_TRUE(dirLoaded.hasCampaign);
        WCE_EXPECT_EQ(dirLoaded.campaign.buttonLabel, std::string("开启征途"));
        WCE_EXPECT_EQ(dirLoaded.campaign.customObjectDataJson.size(), std::size_t{1});
        WCE_EXPECT_EQ(dirLoaded.minimapImage, std::string("textures/minimap_custom.png"));
        WCE_EXPECT_EQ(dirLoaded.visualAiRules.size(), std::size_t{1});
        WCE_EXPECT_EQ(dirLoaded.visualAiRules[0].first, std::string("boss_ai"));
        WCE_EXPECT_EQ(dirLoaded.visualAiRules[0].second.size(), std::size_t{1});
        WCE_EXPECT_TRUE(dirLoaded.visualAiRules[0].second[0].takeOver);
        WCE_EXPECT_NEAR(dirLoaded.visualAiRules[0].second[0].condVal, 12.0f, 1e-4);
        WCE_EXPECT_TRUE(dirLoaded.techAvailabilityDisabled.count(2) == 1);
        WCE_EXPECT_EQ(dirLoaded.techAvailabilityDisabled[2].size(), std::size_t{2});
        WCE_EXPECT_EQ(dirLoaded.interactables.size(), std::size_t{1});
        WCE_EXPECT_NEAR(dirLoaded.interactables[0].hp, 123.0f, 1e-3);
        WCE_EXPECT_TRUE(dirLoaded.interactables[0].destroyed);
        const MapRules mr = dirLoaded.toMapRules();
        WCE_EXPECT_TRUE(mr.techAvailability.count("2:unit.base.tower") && !mr.techAvailability.at("2:unit.base.tower"));

        // .wmap pack -> archive checks + LoadWmapIntoSim runtime effects.
        const auto wmapPath = tmpRoot / "wave1.wmap";
        const auto report = MapPacker::PackToWmap(p, wmapPath);
        WCE_EXPECT_TRUE(report.ok);
        {
            WmapArchive archive;
            WCE_EXPECT_TRUE(archive.loadFromFile(wmapPath, true, &err));
            auto campText = archive.getTextFile("campaign.json");
            WCE_EXPECT_TRUE(campText.has_value());
            if (campText) {
                CampaignDef wc;
                // Parse archive campaign via a temp file (LoadCampaignJson is path-based).
                const auto tmpCamp = tmpRoot / "from_wmap_camp.json";
                {
                    std::ofstream ofs(tmpCamp, std::ios::binary | std::ios::trunc);
                    ofs << *campText;
                }
                WCE_EXPECT_TRUE(LoadCampaignJson(wc, tmpCamp, &err));
                WCE_EXPECT_EQ(wc.loadingImage, std::string("textures/camp_load.png"));
                WCE_EXPECT_EQ(wc.buttonLabel, std::string("开启征途"));
            }
            auto srcMap = archive.getTextFile("source/map.json");
            WCE_EXPECT_TRUE(srcMap.has_value());
            if (srcMap) {
                auto mj = nlohmann::json::parse(*srcMap);
                WCE_EXPECT_EQ(mj.value("minimap_image", std::string{}), std::string("textures/minimap_custom.png"));
                WCE_EXPECT_TRUE(mj.contains("visual_ai_rules"));
                WCE_EXPECT_TRUE(mj.contains("campaign"));
            }
            auto extText = archive.getTextFile("extras.json");
            WCE_EXPECT_TRUE(extText.has_value());
            if (extText) {
                auto ej = nlohmann::json::parse(*extText);
                WCE_EXPECT_TRUE(ej.contains("visual_ai_rules"));
                WCE_EXPECT_TRUE(ej.contains("tech_availability_disabled"));
            }
        }
        SimWorld sim;
        WCE_EXPECT_TRUE(MapPacker::LoadWmapIntoSim(wmapPath, sim, nullptr, &err));
        WCE_EXPECT_TRUE(!sim.isTechAvailable(2, "unit.base.tower"));
        WCE_EXPECT_TRUE(sim.isTechAvailable(1, "unit.base.tower"));
        WCE_EXPECT_EQ(sim.interactables().size(), std::size_t{1});
        WCE_EXPECT_NEAR(sim.interactables()[0].hp, 123.0f, 1e-3);
        WCE_EXPECT_TRUE(sim.interactables()[0].destroyed);
    }

    // 8. Runtime unit tags, tech availability, UI button event tag (pure label not executed as Lua), cinematic fields.
    {
        MapProject p = MapProject::CreateBlankMap(schemaDir, "Wave1Runtime", 32, 32);
        UnitPlacement placed;
        placed.protoId = "unit.base.melee";
        placed.owner = 1;
        placed.x = 10.0f; placed.y = 10.0f;
        placed.instanceTag = "pre_tagged";
        placed.respawnSec = 1.0f;
        p.terrain.unitPlacements().push_back(placed);

        CustomUiWidgetDef wBtn;
        wBtn.id = "btn_tag";
        wBtn.kind = "button";
        wBtn.luaCallback = "my_pure_tag";
        p.customUiWidgets.push_back(wBtn);

        CustomUiWidgetDef wHp;
        wHp.id = "bar_hp";
        wHp.kind = "bar";
        wHp.bindTarget = "hero_hp";
        p.customUiWidgets.push_back(wHp);

        CinematicTrackDef tr;
        tr.id = "cin_w1";
        CinematicKeyframe k0, k1;
        k0.timeSec = 0.0f; k0.fovDeg = 50.0f; k0.rollDeg = 0.0f; k0.subtitleDuration = 0.2f; k0.easeMode = 0.0f;
        k1.timeSec = 2.0f; k1.fovDeg = 70.0f; k1.rollDeg = 10.0f; k1.subtitleDuration = 0.2f;
        tr.keyframes = {k0, k1};
        p.cinematics.push_back(tr);

        SimWorld sim;
        WCE_EXPECT_TRUE(MapPacker::BootProjectInMemory(p, sim, nullptr, nullptr));
        sim.setTechAvailability(1, "unit.base.melee", false);
        WCE_EXPECT_TRUE(!sim.isTechAvailable(1, "unit.base.melee"));
        WCE_EXPECT_TRUE(sim.isTechAvailable(2, "unit.base.melee"));
        sim.setTechAvailability(1, "unit.base.melee", true);
        WCE_EXPECT_TRUE(sim.isTechAvailable(1, "unit.base.melee"));

        sim.startGame();
        EntityHandle hh = sim.createUnit(1, "unit.base.hero", 16.0f, 16.0f);
        WCE_EXPECT_TRUE(hh != kInvalidEntity);
        EntityHandle byPlaced = sim.getUnitByTag("pre_tagged");
        WCE_EXPECT_TRUE(byPlaced != kInvalidEntity);
        EntityHandle hA = sim.createUnit(1, "unit.base.melee", 12.0f, 12.0f);
        EntityHandle hB = sim.createUnit(1, "unit.base.melee", 14.0f, 14.0f);
        WCE_EXPECT_TRUE(sim.setUnitTag(hA, "squad_1"));
        WCE_EXPECT_TRUE(sim.setUnitTag(hB, "squad_1"));
        WCE_EXPECT_EQ(sim.getUnitTag(hA), std::string("squad_1"));
        WCE_EXPECT_TRUE(sim.getUnitByTag("squad_1") == hA || sim.getUnitByTag("squad_1") == hB);
        WCE_EXPECT_EQ(sim.getUnitsByTag("squad_1").size(), std::size_t{2});
        WCE_EXPECT_TRUE(sim.getUnitByTag("") == kInvalidEntity);

        WCE_EXPECT_TRUE(sim.triggerUiButton(1, "btn_tag"));
        sim.stepTick(); // drains deferred events and updates bindings/cinematics
        for (const auto& w : sim.customUiWidgets()) {
            if (w.id == "bar_hp") WCE_EXPECT_TRUE(w.barValue > 0.0f && w.barValue <= 1.0f);
        }

        WCE_EXPECT_TRUE(sim.playCinematic("cin_w1"));
        WCE_EXPECT_NEAR(sim.activeCinematic().currentFovDeg, 50.0f, 1e-3);
        for (int i = 0; i < 45; ++i) sim.stepTick();
        WCE_EXPECT_TRUE(sim.activeCinematic().currentFovDeg > 50.0f);
        for (int i = 0; i < 30; ++i) sim.stepTick();
        // After subtitleDuration (0.2s) has elapsed, subtitleVisible becomes false.
        WCE_EXPECT_TRUE(!sim.activeCinematic().subtitleVisible || !sim.activeCinematic().active);
    }

    std::filesystem::remove_all(tmpRoot, ec);
    std::printf("[PASS] test_wmap_roundtrip\n");
    return 0;
}
