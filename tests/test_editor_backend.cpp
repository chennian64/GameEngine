#include "AssetPacker/MapPacker.hpp"
#include "TestHarness.hpp"
#include "WorldEditor/EditorCommands.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace wce;

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";

    // 1. TerrainMap: resizePreserve, applyHeightBrushEx, applyRampBrush, applyCliffDeltaBrush, applyBorderWall, JSON color/cam roundtrip
    {
        TerrainMap tm;
        tm.resize(16, 16);
        tm.setHeightAtTile(4, 5, 2.5f);
        tm.setCliffAt(6, 6, 1);
        tm.resizePreserve(24, 24);
        WCE_EXPECT_EQ(tm.width(), 24);
        WCE_EXPECT_EQ(tm.height(), 24);
        WCE_EXPECT_NEAR(tm.heights()[static_cast<std::size_t>(5 * 24 + 4)], 2.5f, 1e-4);
        WCE_EXPECT_EQ(static_cast<int>(tm.cliffAt(6, 6)), 1);

        tm.applyHeightBrushEx(10.5f, 10.5f, 2.5f, 1.5f, 0.5f);
        WCE_EXPECT_TRUE(tm.heights()[static_cast<std::size_t>(10 * 24 + 10)] > 1.0f);

        tm.applyCliffDeltaBrush(12.5f, 12.5f, 2.0f, +1);
        WCE_EXPECT_EQ(static_cast<int>(tm.cliffAt(12, 12)), 1);
        tm.applyCliffDeltaBrush(12.5f, 12.5f, 2.0f, -1);
        WCE_EXPECT_EQ(static_cast<int>(tm.cliffAt(12, 12)), 0);

        // Ramp clears cliffs and smoothly interpolates height
        tm.applyCliffBrush(15.5f, 12.5f, 2.5f, 2);
        WCE_EXPECT_EQ(static_cast<int>(tm.cliffAt(15, 12)), 2);
        tm.applyRampBrush({12.0f, 12.5f}, {18.0f, 12.5f}, 1.5f);
        WCE_EXPECT_EQ(static_cast<int>(tm.cliffAt(15, 12)), 0);
        WCE_EXPECT_TRUE(tm.isWalkable(15, 12));

        // Border wall marks perimeter as cliff & blocked
        tm.applyBorderWall(2, 2, true);
        WCE_EXPECT_EQ(static_cast<int>(tm.cliffAt(0, 0)), 2);
        WCE_EXPECT_TRUE(!tm.isWalkable(0, 0));

        // Region color & CameraPreset transition/hotkey JSON roundtrip
        tm.regions().push_back({"reg_color_test", "Colored Region", {4.0f, 4.0f, 8.0f, 8.0f}, {0.9f, 0.25f, 0.5f, 0.45f}});
        tm.regions()[0].weather = 1;
        tm.regions()[0].ambientSound = "ambient.cave";
        tm.regions()[0].reverb = 1;
        tm.regions()[0].reverbWet = 0.7f;
        tm.regions()[0].reverbDecay = 0.45f;
        tm.cameraPresets().push_back({"cam_t", "Test Cam", {10.0f, 0.0f, 10.0f}, 20.0f, 0.3f, 0.9f, 1.25f, 3});
        tm.cameraPresets()[0].fovDeg = 52.0f;
        tm.cameraPresets()[0].rollDeg = 7.5f;
        tm.cameraPresets()[0].nearZ = 0.1f;
        tm.cameraPresets()[0].farZ = 800.0f;
        tm.environment().tileset = 2;
        tm.environment().cliffType = 3;
        tm.environment().terrainRoughness = 0.31f;
        tm.environment().terrainNormalStrength = 1.45f;
        tm.environment().tilesetTextureSets[0] = "obsidian";
        tm.environment().tilesetTextureSets[2] = "frost_pack";
        std::string j = tm.toJson();
        TerrainMap tm2;
        WCE_EXPECT_TRUE(tm2.fromJson(j));
        WCE_EXPECT_EQ(tm2.regions().size(), std::size_t{1});
        WCE_EXPECT_NEAR(tm2.regions()[0].color.r, 0.9f, 1e-3);
        WCE_EXPECT_NEAR(tm2.regions()[0].color.g, 0.25f, 1e-3);
        WCE_EXPECT_EQ(tm2.regions()[0].weather, 1);
        WCE_EXPECT_EQ(tm2.regions()[0].ambientSound, std::string("ambient.cave"));
        WCE_EXPECT_EQ(tm2.regions()[0].reverb, 1);
        WCE_EXPECT_NEAR(tm2.regions()[0].reverbWet, 0.7f, 1e-3);
        WCE_EXPECT_NEAR(tm2.regions()[0].reverbDecay, 0.45f, 1e-3);
        WCE_EXPECT_EQ(tm2.cameraPresets().size(), std::size_t{1});
        WCE_EXPECT_NEAR(tm2.cameraPresets()[0].transitionSec, 1.25f, 1e-3);
        WCE_EXPECT_EQ(tm2.cameraPresets()[0].hotkeySlot, 3);
        WCE_EXPECT_NEAR(tm2.cameraPresets()[0].rollDeg, 7.5f, 1e-3);
        WCE_EXPECT_NEAR(tm2.cameraPresets()[0].nearZ, 0.1f, 1e-3);
        WCE_EXPECT_NEAR(tm2.cameraPresets()[0].farZ, 800.0f, 1e-3);
        WCE_EXPECT_EQ(static_cast<int>(tm2.environment().tileset), 2);
        WCE_EXPECT_EQ(static_cast<int>(tm2.environment().cliffType), 3);
        WCE_EXPECT_NEAR(tm2.environment().terrainRoughness, 0.31f, 1e-3);
        WCE_EXPECT_NEAR(tm2.environment().terrainNormalStrength, 1.45f, 1e-3);
        WCE_EXPECT_EQ(tm2.environment().tilesetTextureSets[0], std::string("obsidian"));
        WCE_EXPECT_EQ(tm2.environment().tilesetTextureSets[1], std::string());
        WCE_EXPECT_EQ(tm2.environment().tilesetTextureSets[2], std::string("frost_pack"));

        // v11 binary now persists camera transition/hotkey/roll/clip (was silently dropped in v10)
        TerrainMap tmBinCam;
        WCE_EXPECT_TRUE(tmBinCam.deserializeBinary(tm.serializeBinary()));
        WCE_EXPECT_EQ(tmBinCam.cameraPresets().size(), std::size_t{1});
        if (!tmBinCam.cameraPresets().empty()) {
            const auto& cb = tmBinCam.cameraPresets()[0];
            WCE_EXPECT_NEAR(cb.transitionSec, 1.25f, 1e-3);
            WCE_EXPECT_EQ(cb.hotkeySlot, 3);
            WCE_EXPECT_NEAR(cb.fovDeg, 52.0f, 1e-3);
            WCE_EXPECT_NEAR(cb.rollDeg, 7.5f, 1e-3);
            WCE_EXPECT_NEAR(cb.nearZ, 0.1f, 1e-3);
            WCE_EXPECT_NEAR(cb.farZ, 800.0f, 1e-3);
        }
        WCE_EXPECT_EQ(static_cast<int>(tmBinCam.environment().tileset), 2);
        WCE_EXPECT_EQ(static_cast<int>(tmBinCam.environment().cliffType), 3);
        WCE_EXPECT_NEAR(tmBinCam.environment().terrainRoughness, 0.31f, 1e-3);
        WCE_EXPECT_NEAR(tmBinCam.environment().terrainNormalStrength, 1.45f, 1e-3);
        WCE_EXPECT_EQ(tmBinCam.environment().tilesetTextureSets[0], std::string("obsidian"));
        WCE_EXPECT_EQ(tmBinCam.environment().tilesetTextureSets[2], std::string("frost_pack"));
        WCE_EXPECT_EQ(tmBinCam.regions().size(), std::size_t{1});
        if (!tmBinCam.regions().empty()) {
            WCE_EXPECT_EQ(tmBinCam.regions()[0].reverb, 1);
            WCE_EXPECT_NEAR(tmBinCam.regions()[0].reverbWet, 0.7f, 1e-3);
            WCE_EXPECT_NEAR(tmBinCam.regions()[0].reverbDecay, 0.45f, 1e-3);
            WCE_EXPECT_EQ(tmBinCam.regions()[0].ambientSound, std::string("ambient.cave"));
        }
    }

    // 2. ObjectDatabase: renameObject cascades baseId & ref_type, resetAllFields
    // P2-6 / P2-7: pathing types, instance overrides, snapshot restore
    {
        TerrainMap tm;
        tm.resize(16, 16);

        // P2-7: pathing type layer defaults to Ground, paints Water / Blocked, derives Cliff
        WCE_EXPECT_EQ(static_cast<int>(tm.pathingAt(2, 2)), static_cast<int>(PathingFlags::Ground));
        tm.setPathingAt(3, 3, PathingFlags::Water);
        WCE_EXPECT_EQ(static_cast<int>(tm.pathingAt(3, 3)), static_cast<int>(PathingFlags::Water));
        WCE_EXPECT_TRUE(tm.isWalkable(3, 3)); // blocked_ untouched by a pure water paint
        WCE_EXPECT_TRUE(!tm.isTileWalkableEx(3, 3, nullptr)); // water-only tile closed to ground movers
        WCE_EXPECT_TRUE(tm.isTileWalkableEx(3, 3, nullptr, MovementType::Amphibious)); // amphibious crosses water
        WCE_EXPECT_TRUE(tm.isTileWalkableEx(3, 3, nullptr, MovementType::Air));        // air flies over water
        tm.setPathingAt(4, 4, static_cast<uint8_t>(PathingFlags::Water | PathingFlags::Ground));
        WCE_EXPECT_TRUE(tm.isTileWalkableEx(4, 4, nullptr)); // amphibious-capable tile stays walkable
        tm.setPathingAt(4, 5, static_cast<uint8_t>(PathingFlags::Ground | PathingFlags::NoBuild));
        WCE_EXPECT_TRUE(tm.isWalkable(4, 5)); // unbuildable is not a movement blocker
        WCE_EXPECT_TRUE((tm.pathingAt(4, 5) & PathingFlags::NoBuild) != 0);
        // Air-only pathing: closed to ground/amphibious, open to air, survives unblock
        tm.setPathingAt(4, 6, PathingFlags::AirOnly);
        WCE_EXPECT_TRUE((tm.pathingAt(4, 6) & PathingFlags::AirOnly) != 0);
        WCE_EXPECT_TRUE((tm.pathingAt(4, 6) & PathingFlags::Ground) == 0);
        WCE_EXPECT_TRUE(!tm.isTileWalkableEx(4, 6, nullptr));
        WCE_EXPECT_TRUE(!tm.isTileWalkableEx(4, 6, nullptr, MovementType::Amphibious));
        WCE_EXPECT_TRUE(tm.isTileWalkableEx(4, 6, nullptr, MovementType::Air));
        tm.setBlocked(4, 6, true);
        tm.setBlocked(4, 6, false);
        WCE_EXPECT_TRUE((tm.pathingAt(4, 6) & PathingFlags::AirOnly) != 0);
        WCE_EXPECT_TRUE((tm.pathingAt(4, 6) & PathingFlags::Ground) == 0);
        tm.setPathingAt(5, 5, PathingFlags::Blocked);
        WCE_EXPECT_TRUE(!tm.isWalkable(5, 5)); // Blocked bit mirrors blocked_
        tm.setBlocked(5, 5, false);
        WCE_EXPECT_TRUE(tm.isWalkable(5, 5));
        WCE_EXPECT_EQ(static_cast<int>(tm.pathingAt(5, 5)), static_cast<int>(PathingFlags::Ground));
        tm.setCliffAt(6, 6, 2);
        tm.rebuildWalkabilityFromCliffs();
        WCE_EXPECT_TRUE((tm.pathingAt(6, 6) & PathingFlags::Cliff) != 0); // Cliff bit is derived

        // P2-7: brush paint + snapshot capture/restore round-trip
        tm.applyPathingBrush(9.5f, 9.5f, 2.0f, PathingFlags::Water, true);
        WCE_EXPECT_EQ(static_cast<int>(tm.pathingAt(9, 9)), static_cast<int>(PathingFlags::Water));
        auto snap = tm.captureGridSnapshot();
        tm.applyPathingBrush(9.5f, 9.5f, 2.0f, PathingFlags::Ground, true);
        WCE_EXPECT_EQ(static_cast<int>(tm.pathingAt(9, 9)), static_cast<int>(PathingFlags::Ground));
        tm.restoreGridSnapshot(snap);
        WCE_EXPECT_EQ(static_cast<int>(tm.pathingAt(9, 9)), static_cast<int>(PathingFlags::Water));

        // Brush shapes: circle/square/diamond select different tile footprints at the same radius
        {
            TerrainMap shapeMap;
            shapeMap.resize(16, 16);
            shapeMap.setBrushShape(BrushShape::Circle);
            shapeMap.applyBlockBrush(8.5f, 8.5f, 2.0f, true);
            WCE_EXPECT_TRUE(!shapeMap.isWalkable(8, 8));
            WCE_EXPECT_TRUE(shapeMap.isWalkable(6, 6)); // euclidean 2.83 > 2
            shapeMap.setBrushShape(BrushShape::Square);
            shapeMap.applyBlockBrush(8.5f, 8.5f, 2.0f, true);
            WCE_EXPECT_TRUE(!shapeMap.isWalkable(6, 6)); // chebyshev 2 <= 2

            TerrainMap diamondMap;
            diamondMap.resize(16, 16);
            diamondMap.setBrushShape(BrushShape::Diamond);
            diamondMap.applyBlockBrush(8.5f, 8.5f, 3.0f, true);
            WCE_EXPECT_TRUE(diamondMap.isWalkable(6, 6));  // manhattan 4 > 3
            WCE_EXPECT_TRUE(!diamondMap.isWalkable(7, 6)); // manhattan 3 <= 3
        }

        // 8 surface layers: painting layer 6/7/8 leaves the base 4 layers intact and normalizes to 255
        {
            TerrainMap layerMap;
            layerMap.resize(16, 16);
            layerMap.setSplatAt(8, 8, {255, 0, 0, 0});
            layerMap.applySplatBrush(8.5f, 8.5f, 0.6f, 5, 1.0f);
            const auto sp = layerMap.splatAt(8, 8);
            WCE_EXPECT_TRUE(sp[5] > 0);
            int total = 0;
            for (uint8_t v : sp) total += v;
            WCE_EXPECT_TRUE(total >= 250 && total <= 260);
            WCE_EXPECT_EQ(static_cast<int>(sp[7]), 0);

            TerrainMap layerBin;
            WCE_EXPECT_TRUE(layerBin.deserializeBinary(layerMap.serializeBinary()));
            WCE_EXPECT_TRUE(layerBin.splatAt(8, 8)[5] > 0);
        }

        // P2-6: instance-level overrides survive binary (v6) and JSON round-trips
        UnitPlacement up;
        up.protoId = "unit.base.footman";
        up.owner = 2;
        up.x = 7.0f;
        up.y = 8.0f;
        up.scale = 1.35f;
        up.skinModelKind = "ghoul";
        up.teamColorHex = "#ff8800";
        up.collisionRadius = 0.75f;
        up.pitch = 0.42f;
        up.roll = -0.33f;
        tm.unitPlacements().push_back(up);

        DoodadPlacement dd;
        dd.kind = "pine_tree";
        dd.x = 9.5f;
        dd.y = 10.5f;
        dd.pitch = -0.18f;
        dd.roll = 0.27f;
        tm.doodads().push_back(dd);

        auto bin = tm.serializeBinary();
        TerrainMap tmBin;
        WCE_EXPECT_TRUE(tmBin.deserializeBinary(bin));
        WCE_EXPECT_EQ(tmBin.unitPlacements().size(), std::size_t{1});
        if (!tmBin.unitPlacements().empty()) {
            const auto& u = tmBin.unitPlacements()[0];
            WCE_EXPECT_NEAR(u.scale, 1.35f, 1e-4);
            WCE_EXPECT_EQ(u.skinModelKind, std::string("ghoul"));
            WCE_EXPECT_EQ(u.teamColorHex, std::string("#ff8800"));
            WCE_EXPECT_NEAR(u.collisionRadius, 0.75f, 1e-4);
            WCE_EXPECT_NEAR(u.pitch, 0.42f, 1e-4);
            WCE_EXPECT_NEAR(u.roll, -0.33f, 1e-4);
        }
        WCE_EXPECT_EQ(tmBin.doodads().size(), std::size_t{1});
        if (!tmBin.doodads().empty()) {
            WCE_EXPECT_NEAR(tmBin.doodads()[0].pitch, -0.18f, 1e-4);
            WCE_EXPECT_NEAR(tmBin.doodads()[0].roll, 0.27f, 1e-4);
        }
        WCE_EXPECT_EQ(static_cast<int>(tmBin.pathingAt(9, 9)), static_cast<int>(PathingFlags::Water));

        TerrainMap tmJson;
        WCE_EXPECT_TRUE(tmJson.fromJson(tm.toJson()));
        WCE_EXPECT_EQ(tmJson.unitPlacements().size(), std::size_t{1});
        if (!tmJson.unitPlacements().empty()) {
            const auto& u = tmJson.unitPlacements()[0];
            WCE_EXPECT_NEAR(u.scale, 1.35f, 1e-4);
            WCE_EXPECT_EQ(u.skinModelKind, std::string("ghoul"));
            WCE_EXPECT_EQ(u.teamColorHex, std::string("#ff8800"));
            WCE_EXPECT_NEAR(u.collisionRadius, 0.75f, 1e-4);
            WCE_EXPECT_NEAR(u.pitch, 0.42f, 1e-4);
            WCE_EXPECT_NEAR(u.roll, -0.33f, 1e-4);
        }
        WCE_EXPECT_EQ(tmJson.doodads().size(), std::size_t{1});
        if (!tmJson.doodads().empty()) {
            WCE_EXPECT_NEAR(tmJson.doodads()[0].pitch, -0.18f, 1e-4);
            WCE_EXPECT_NEAR(tmJson.doodads()[0].roll, 0.27f, 1e-4);
        }
        WCE_EXPECT_EQ(static_cast<int>(tmJson.pathingAt(9, 9)), static_cast<int>(PathingFlags::Water));
    }

    {
        ObjectDatabase db;
        WCE_EXPECT_TRUE(db.loadSchemaFile(schemaDir / "object_schema.json"));
        WCE_EXPECT_TRUE(db.loadObjectsFile(schemaDir / "builtin_prototypes.json", true));
        WCE_EXPECT_TRUE(db.createDerived("buff.custom.alpha", "buff.base.frost_slow") != nullptr);
        WCE_EXPECT_TRUE(db.createDerived("ability.custom.beta", "ability.base.frost_nova") != nullptr);
        WCE_EXPECT_TRUE(db.setField("ability.custom.beta", "apply_buff", std::string("buff.custom.alpha")));
        WCE_EXPECT_TRUE(db.createDerived("buff.custom.child", "buff.custom.alpha") != nullptr);

        std::string err;
        WCE_EXPECT_TRUE(db.renameObject("buff.custom.alpha", "buff.custom.alpha_v2", &err));
        WCE_EXPECT_TRUE(db.find("buff.custom.alpha") == nullptr);
        WCE_EXPECT_TRUE(db.find("buff.custom.alpha_v2") != nullptr);
        WCE_EXPECT_EQ(db.find("buff.custom.child")->baseId, std::string("buff.custom.alpha_v2"));
        auto refV = db.resolveField("ability.custom.beta", "apply_buff");
        WCE_EXPECT_EQ(std::get<std::string>(refV), std::string("buff.custom.alpha_v2"));
        WCE_EXPECT_TRUE(db.resetAllFields("ability.custom.beta"));
        WCE_EXPECT_TRUE(!db.isFieldOverridden("ability.custom.beta", "apply_buff"));
    }

    // 3. MapProject::CreateBlankMap & MapProject::validate
    {
        MapProject blank = MapProject::CreateBlankMap(schemaDir, "UnitTestMap", 32, 32, 1, 0, true);
        WCE_EXPECT_EQ(blank.terrain.width(), 32);
        WCE_EXPECT_EQ(blank.terrain.height(), 32);
        WCE_EXPECT_EQ(static_cast<int>(blank.terrain.cliffAt(0, 0)), 2);
        auto cleanIssues = blank.validate();
        int cleanErrors = 0;
        for (const auto& is : cleanIssues) if (is.severity == ValidationSeverity::Error) ++cleanErrors;
        WCE_EXPECT_EQ(cleanErrors, 0);

        // Inject dangling unit proto, OOB unit, duplicate region, and bad Lua syntax
        blank.terrain.unitPlacements().push_back({"unit.nonexistent.ghost", 1, 99.0f, 99.0f, 0.0f});
        blank.terrain.regions().push_back({"region.start_p1", "Dup", {1.0f, 1.0f, 3.0f, 3.0f}, {}});
        blank.customLua = "function broken(";
        auto badIssues = blank.validate();
        int badErrors = 0;
        for (const auto& is : badIssues) if (is.severity == ValidationSeverity::Error) ++badErrors;
        WCE_EXPECT_TRUE(badErrors >= 4);
    }

    // 4. CommandStack: pushExecuted & jumpToUndoDepth
    {
        CommandStack cs;
        int val = 0;
        cs.execute(std::make_unique<LambdaEditorCommand>("Step1", [&]() { val = 1; }, [&]() { val = 0; }));
        cs.execute(std::make_unique<LambdaEditorCommand>("Step2", [&]() { val = 2; }, [&]() { val = 1; }));
        val = 3;
        cs.pushExecuted(std::make_unique<LambdaEditorCommand>("Step3", [&]() { val = 3; }, [&]() { val = 2; }));
        WCE_EXPECT_EQ(cs.undoCount(), std::size_t{3});
        WCE_EXPECT_EQ(val, 3);
        cs.jumpToUndoDepth(1);
        WCE_EXPECT_EQ(val, 1);
        WCE_EXPECT_EQ(cs.undoCount(), std::size_t{1});
        WCE_EXPECT_EQ(cs.redoCount(), std::size_t{2});
        cs.jumpToUndoDepth(3);
        WCE_EXPECT_EQ(val, 3);
        WCE_EXPECT_EQ(cs.undoCount(), std::size_t{3});
        WCE_EXPECT_EQ(cs.redoCount(), std::size_t{0});
    }

    // 5. New WE ObjectDB Categories: doodad, destructible, projectile, sound (schema + derivation + refs + v11 binary + validate)
    {
        MapProject proj = MapProject::CreateBlankMap(schemaDir, "NewKindsTest", 32, 32, 0, 0, false);
        WCE_EXPECT_TRUE(proj.objectDb.listByKind("doodad").size() >= 4);
        WCE_EXPECT_TRUE(proj.objectDb.listByKind("destructible").size() >= 4);
        WCE_EXPECT_TRUE(proj.objectDb.listByKind("projectile").size() >= 4);
        WCE_EXPECT_TRUE(proj.objectDb.listByKind("sound").size() >= 8);

        // Derive custom prototypes across all 4 new categories
        WCE_EXPECT_TRUE(proj.objectDb.createDerived("doodad.custom.frost_pine", "doodad.base.pine_tree") != nullptr);
        WCE_EXPECT_TRUE(proj.objectDb.setField("doodad.custom.frost_pine", "default_scale", 1.45));
        WCE_EXPECT_TRUE(proj.objectDb.createDerived("sound.custom.boom", "sound.base.fire") != nullptr);
        WCE_EXPECT_TRUE(proj.objectDb.setField("sound.custom.boom", "volume", 1.2));
        WCE_EXPECT_TRUE(proj.objectDb.createDerived("destructible.custom.iron_gate", "destructible.base.wooden_gate") != nullptr);
        WCE_EXPECT_TRUE(proj.objectDb.setField("destructible.custom.iron_gate", "max_hp", 900.0));
        WCE_EXPECT_TRUE(proj.objectDb.setField("destructible.custom.iron_gate", "sfx_death", std::string("sound.custom.boom")));
        WCE_EXPECT_TRUE(proj.objectDb.createDerived("projectile.custom.ice_lance", "projectile.base.frost_bolt") != nullptr);
        WCE_EXPECT_TRUE(proj.objectDb.setField("projectile.custom.ice_lance", "speed", 26.0));
        WCE_EXPECT_TRUE(proj.objectDb.setField("projectile.custom.ice_lance", "sfx_launch", std::string("sound.custom.boom")));

        // Cross-table reference integrity + cascading rename
        auto refs = proj.objectDb.findReferencesTo("sound.custom.boom");
        WCE_EXPECT_EQ(refs.size(), std::size_t{2});
        std::string err;
        WCE_EXPECT_TRUE(proj.objectDb.renameObject("sound.custom.boom", "sound.custom.mega_boom", &err));
        WCE_EXPECT_EQ(std::get<std::string>(proj.objectDb.resolveField("destructible.custom.iron_gate", "sfx_death")),
                      std::string("sound.custom.mega_boom"));
        WCE_EXPECT_EQ(std::get<std::string>(proj.objectDb.resolveField("projectile.custom.ice_lance", "sfx_launch")),
                      std::string("sound.custom.mega_boom"));

        // Bake + v11 binary serialize/deserialize roundtrip
        BakedObjectDB baked = proj.objectDb.bake();
        auto bin = baked.serializeBinary();
        BakedObjectDB reloaded;
        WCE_EXPECT_TRUE(reloaded.deserializeBinary(bin));
        const auto* dp = reloaded.getDoodadById(ProtoId("doodad.custom.frost_pine"));
        const auto* dsp = reloaded.getDestructibleById(ProtoId("destructible.custom.iron_gate"));
        const auto* pp = reloaded.getProjectileById(ProtoId("projectile.custom.ice_lance"));
        const auto* sp = reloaded.getSoundById(ProtoId("sound.custom.mega_boom"));
        WCE_EXPECT_TRUE(dp != nullptr && dsp != nullptr && pp != nullptr && sp != nullptr);
        if (dp) WCE_EXPECT_NEAR(dp->defaultScale, 1.45f, 1e-3);
        if (dsp) {
            WCE_EXPECT_NEAR(dsp->maxHp, 900.0f, 1e-3);
            WCE_EXPECT_EQ(dsp->sfxDeath, std::string("sound.custom.mega_boom"));
        }
        if (pp) {
            WCE_EXPECT_NEAR(pp->speed, 26.0f, 1e-3);
            WCE_EXPECT_EQ(pp->sfxLaunch, std::string("sound.custom.mega_boom"));
        }
        if (sp) WCE_EXPECT_NEAR(sp->volume, 1.2f, 1e-3);

        // Validate catches broken sound reference on custom projectile
        WCE_EXPECT_TRUE(proj.objectDb.setField("projectile.custom.ice_lance", "sfx_impact", std::string("sound.missing.nope")));
        auto issues = proj.validate();
        bool caughtBrokenSound = false;
        for (const auto& is : issues) {
            if (is.category == "ObjectDB" && is.severity == ValidationSeverity::Error &&
                is.message.find("sound.missing.nope") != std::string::npos) {
                caughtBrokenSound = true;
            }
        }
        WCE_EXPECT_TRUE(caughtBrokenSound);
    }

    // 6. SimCore Runtime Integration: BakedObjectDB projectiles, destructibles & sounds
    {
        MapProject proj = MapProject::CreateBlankMap(schemaDir, "SimRuntimeProtoTest", 32, 32, 0, 0, false);
        BakedObjectDB baked = proj.objectDb.bake();
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, proj.terrain, 77777ULL));
        sim.startGame();

        EntityHandle hero = sim.createUnit(1, "unit.base.hero", 8.0f, 16.0f);
        EntityHandle enemyA = sim.createUnit(2, "unit.base.melee", 16.0f, 16.0f);
        EntityHandle enemyB = sim.createUnit(2, "unit.base.melee", 17.5f, 16.0f); // Within fireball splashRadius (2.4)
        WCE_EXPECT_TRUE(hero.valid() && enemyA.valid() && enemyB.valid());

        // 6a. Fireball projectile: parabolic arcHeight, splash damage, impact buff & launch/impact SoundCue
        float hpB0 = sim.getUnitHP(enemyB);
        uint64_t fbId = sim.spawnProjectileFromProto("projectile.base.fireball", hero, enemyA, {16.0f, 16.0f}, 45.0f, DamageSchool::Fire, false);
        WCE_EXPECT_TRUE(fbId > 0);

        bool sawLaunchSound = false;
        bool sawImpactSound = false;
        float maxArcY = 0.0f;
        float groundY = sim.terrain().sampleHeight(12.0f, 16.0f);
        for (int t = 0; t < 40; ++t) {
            sim.stepTick();
            RenderSnapshot prevS, currS;
            sim.snapshotBuffer().readLatest(prevS, currS);
            for (const auto& p : currS.projectiles) {
                if (p.id == fbId) maxArcY = std::max(maxArcY, p.height);
            }
            for (const auto& ev : currS.events) {
                if (ev.kind == VisualEventKind::SoundCue && ev.textOrFx == "sfx.fire") {
                    if (t == 0) sawLaunchSound = true;
                    else sawImpactSound = true;
                    WCE_EXPECT_NEAR(ev.volume, 0.95f, 0.01);
                    WCE_EXPECT_NEAR(ev.maxDistance, 50.0f, 0.1);
                    WCE_EXPECT_TRUE(ev.is3D);
                }
            }
        }
        WCE_EXPECT_TRUE(sawLaunchSound);
        WCE_EXPECT_TRUE(sawImpactSound);
        WCE_EXPECT_TRUE(maxArcY > groundY + 1.25f); // Parabolic arc lifted above baseline 1.05f!
        WCE_EXPECT_TRUE(sim.getUnitHP(enemyB) < hpB0); // Splash hit enemyB!

        // 6b. Piercing Shadow Orb (pierceCount=1): pierces enemyMid on the way to enemyFar
        // Spawn caster2 before the targets so party-size scaling is already at 2 heroes when recording hpMid0/hpFar0.
        EntityHandle caster2 = sim.createUnit(1, "unit.base.hero", 8.0f, 10.0f);
        EntityHandle enemyMid = sim.createUnit(2, "unit.base.melee", 12.0f, 10.0f);
        EntityHandle enemyFar = sim.createUnit(2, "unit.base.melee", 16.0f, 10.0f);
        float hpMid0 = sim.getUnitHP(enemyMid);
        float hpFar0 = sim.getUnitHP(enemyFar);
        sim.spawnProjectileFromProto("projectile.base.shadow_orb", caster2, enemyFar, {16.0f, 10.0f}, 35.0f, DamageSchool::Shadow, false);
        for (int t = 0; t < 40; ++t) sim.stepTick();
        WCE_EXPECT_TRUE(sim.getUnitHP(enemyMid) < hpMid0);
        WCE_EXPECT_TRUE(sim.getUnitHP(enemyFar) < hpFar0);

        // 6c. Destructible prototypes: Gate (armor + path blocking/unblocking), Ancient Tree (lumberYield=50), Chest (loot drop)
        std::string gateId = sim.spawnDestructibleFromProto("destructible.base.wooden_gate", 22.0f, 22.0f, "test.gate");
        WCE_EXPECT_EQ(gateId, std::string("test.gate"));
        WCE_EXPECT_TRUE(!sim.terrain().isWorldWalkable(22.0f, 22.0f));
        // Armor=54.0 (9x rescaled for the WoW curve) reduces 100 raw damage to ~73.5 -> gate (450 HP) stays alive!
        WCE_EXPECT_TRUE(sim.damageInteractable("test.gate", 100.0f, hero));
        float gateHpAfterHit = 0.0f;
        for (const auto& inter : sim.interactables()) if (inter.id == "test.gate") gateHpAfterHit = inter.hp;
        WCE_EXPECT_TRUE(gateHpAfterHit > 365.0f && gateHpAfterHit < 385.0f);
        WCE_EXPECT_TRUE(sim.damageInteractable("test.gate", 2000.0f, hero));
        WCE_EXPECT_TRUE(sim.terrain().isWorldWalkable(22.0f, 22.0f)); // Unblocked after destroyed!

        int32_t lumberBefore = sim.getLumber(1);
        std::string treeId = sim.spawnDestructibleFromProto("destructible.base.ancient_tree", 24.0f, 24.0f, "test.tree");
        WCE_EXPECT_TRUE(!treeId.empty());
        WCE_EXPECT_TRUE(sim.damageInteractable("test.tree", 500.0f, hero));
        WCE_EXPECT_EQ(sim.getLumber(1), lumberBefore + 50);

        std::string chestId = sim.spawnDestructibleFromProto("destructible.base.treasure_chest", 26.0f, 24.0f, "test.chest");
        WCE_EXPECT_TRUE(!chestId.empty());
        WCE_EXPECT_TRUE(sim.damageInteractable("test.chest", 500.0f, hero));
        // Verify sound cue emitted for chest destruction (sound.base.gold -> clip sfx.gold, is3D=false!)
        sim.stepTick();
        RenderSnapshot prevS, currS;
        sim.snapshotBuffer().readLatest(prevS, currS);
        bool sawGoldCue = false;
        for (const auto& ev : currS.events) {
            if (ev.kind == VisualEventKind::SoundCue && ev.textOrFx == "sfx.gold") {
                sawGoldCue = true;
                WCE_EXPECT_TRUE(!ev.is3D);
            }
        }
        WCE_EXPECT_TRUE(sawGoldCue);
    }

    // 7. Lua & ECA Trigger API Bindings: Engine.SpawnDestructible, Engine.DamageInteractable, Engine.SpawnProjectile, Engine.PlaySound
    {
        MapProject proj = MapProject::CreateBlankMap(schemaDir, "LuaProtoApiTest", 32, 32, 0, 0, false);
        WCE_EXPECT_TRUE(proj.apiRegistry.findById("action.spawn_destructible") != nullptr);
        WCE_EXPECT_TRUE(proj.apiRegistry.findById("action.damage_destructible") != nullptr);
        WCE_EXPECT_TRUE(proj.apiRegistry.findById("action.spawn_projectile") != nullptr);
        WCE_EXPECT_TRUE(proj.apiRegistry.findById("action.play_sound") != nullptr);

        // Verify ECA transpilation for the new actions
        TriggerDef td;
        td.id = "trig_proto_apis";
        td.name = "Proto API Test";
        td.events.push_back({"event.map_init", {}});
        auto makeAct = [&](const char* apiId, std::vector<ExprNode> args) {
            StmtNode s;
            s.nodeId = proj.triggers.allocateNodeId();
            s.kind = StmtKind::ActionCall;
            s.apiOrVar = apiId;
            s.args = std::move(args);
            return s;
        };
        td.actions.push_back(makeAct("action.spawn_destructible", {
            ExprNode::String("destructible.base.ancient_tree"), ExprNode::Number(20.0), ExprNode::Number(20.0), ExprNode::String("lua.tree")
        }));
        td.actions.push_back(makeAct("action.play_sound", {
            ExprNode::String("sound.base.levelup"), ExprNode::Number(16.0), ExprNode::Number(16.0), ExprNode::Bool(true)
        }));
        proj.triggers.triggers.push_back(std::move(td));

        proj.customLua = R"LUA(
Engine.RegisterEvent("OnMapInit", function()
    local caster = Engine.CreateUnit(1, "unit.base.hero", 8.0, 14.0)
    local target = Engine.CreateUnit(2, "unit.base.melee", 14.0, 14.0)
    local pid = Engine.SpawnProjectile("projectile.base.fireball", caster, target, 14.0, 14.0, 50.0, 2)
    assert(pid > 0, "SpawnProjectile must return positive id")
    local gid = Engine.SpawnDestructible("destructible.base.wooden_gate", 18.0, 18.0, "lua.gate")
    assert(gid == "lua.gate", "SpawnDestructible must return custom id")
    local hitOk = Engine.DamageInteractable("lua.tree", 500.0, caster)
    assert(hitOk == true, "DamageInteractable must damage ECA-spawned tree")
    Engine.PlaySound("sound.base.click")
end)
)LUA";

        SimWorld sim;
        TranspileResult tr;
        std::string err;
        WCE_EXPECT_TRUE(MapPacker::BootProjectInMemory(proj, sim, &tr, &err));
        WCE_EXPECT_TRUE(tr.ok);
        WCE_EXPECT_TRUE(tr.luaSource.find("Engine.SpawnDestructible") != std::string::npos);
        WCE_EXPECT_TRUE(tr.luaSource.find("Engine.PlaySound") != std::string::npos);

        int32_t lumberStart = sim.getLumber(1);
        sim.startGame();

        bool sawLevelupSfx = false;
        bool sawClickSfx = false;
        for (int t = 0; t < 35; ++t) {
            sim.stepTick();
            RenderSnapshot prevS, currS;
            sim.snapshotBuffer().readLatest(prevS, currS);
            for (const auto& ev : currS.events) {
                if (ev.kind == VisualEventKind::SoundCue) {
                    if (ev.textOrFx == "sfx.levelup" && !ev.is3D) sawLevelupSfx = true;
                    if (ev.textOrFx == "sfx.click" && !ev.is3D) sawClickSfx = true;
                }
            }
        }
        WCE_EXPECT_TRUE(sim.scriptVM().errors().empty());
        WCE_EXPECT_TRUE(!sim.terrain().isWorldWalkable(18.0f, 18.0f)); // lua.gate spawned & blocks path
        WCE_EXPECT_EQ(sim.getLumber(1), lumberStart + 50); // lua.tree destroyed by Lua DamageInteractable -> +50 lumber
        WCE_EXPECT_TRUE(sawLevelupSfx);
        WCE_EXPECT_TRUE(sawClickSfx);
    }

    // 8. Authoring-to-PIE Roundtrip for Editor-Placed Destructibles (extras.json save/load + BootProjectInMemory)
    {
        MapProject proj = MapProject::CreateBlankMap(schemaDir, "PlacedDestructibleRoundtrip", 32, 32, 0, 0, false);
        InteractableDef gate;
        gate.id = "dest.1.destructible.base.wooden_gate";
        gate.name = "加固要塞城门";
        gate.kind = InteractableKind::DestructibleGate;
        gate.pos = {15.0f, 15.0f};
        gate.radius = 1.6f;
        gate.maxHp = 450.0f;
        gate.hp = 450.0f;
        gate.destructibleProtoId = "destructible.base.wooden_gate";
        gate.armor = 6.0f;
        gate.blocksPath = true;
        gate.sfxHit = "sound.base.hit";
        gate.sfxDeath = "sound.base.death";
        gate.yaw = 1.25f;
        gate.scale = 1.35f;
        proj.interactables.push_back(gate);

        InteractableDef tree;
        tree.id = "dest.2.destructible.base.ancient_tree";
        tree.name = "可采伐古树";
        tree.kind = InteractableKind::DestructibleChest;
        tree.pos = {19.0f, 15.0f};
        tree.radius = 0.65f;
        tree.maxHp = 80.0f;
        tree.hp = 80.0f;
        tree.destructibleProtoId = "destructible.base.ancient_tree";
        tree.lumberYield = 50;
        tree.blocksPath = true;
        proj.interactables.push_back(tree);

        auto tmpDir = std::filesystem::temp_directory_path() / "wce_dest_roundtrip_test";
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);
        std::string err;
        WCE_EXPECT_TRUE(proj.saveToDirectory(tmpDir, &err));

        MapProject reloaded;
        WCE_EXPECT_TRUE(reloaded.loadFromDirectory(tmpDir, schemaDir, &err));
        WCE_EXPECT_EQ(reloaded.interactables.size(), std::size_t{2});
        WCE_EXPECT_EQ(reloaded.interactables[0].destructibleProtoId, std::string("destructible.base.wooden_gate"));
        WCE_EXPECT_NEAR(reloaded.interactables[0].armor, 6.0f, 1e-3);
        WCE_EXPECT_EQ(reloaded.interactables[1].lumberYield, 50);
        WCE_EXPECT_NEAR(reloaded.interactables[0].yaw, 1.25f, 1e-3);
        WCE_EXPECT_NEAR(reloaded.interactables[0].scale, 1.35f, 1e-3);

        SimWorld sim;
        WCE_EXPECT_TRUE(MapPacker::BootProjectInMemory(reloaded, sim, nullptr, &err));
        sim.startGame();
        // Verify InteractableSnapshot carries destructible prototype's modelKind, scale & color_hex tint!
        auto snap0 = sim.buildSnapshotNow();
        bool checkedGateSnap = false, checkedTreeSnap = false;
        for (const auto& is : snap0.interactables) {
            if (is.id == "dest.1.destructible.base.wooden_gate") {
                checkedGateSnap = true;
                WCE_EXPECT_EQ(is.modelKind, std::string("gate"));
                WCE_EXPECT_NEAR(is.scale, 1.35f, 1e-3);
                WCE_EXPECT_NEAR(is.tint.r, 0x8c / 255.0f, 0.01);
            } else if (is.id == "dest.2.destructible.base.ancient_tree") {
                checkedTreeSnap = true;
                WCE_EXPECT_EQ(is.modelKind, std::string("oak_tree"));
                WCE_EXPECT_NEAR(is.scale, 1.25f, 1e-3);
                WCE_EXPECT_NEAR(is.tint.g, 0x7d / 255.0f, 0.01);
            }
        }
        WCE_EXPECT_TRUE(checkedGateSnap);
        WCE_EXPECT_TRUE(checkedTreeSnap);

        // Also verify barrel & chest prototypes emit their exact modelKind & color_hex in runtime snapshot
        std::string bId = sim.spawnDestructibleFromProto("destructible.base.barrel", 12.0f, 12.0f, "snap.barrel");
        std::string cId = sim.spawnDestructibleFromProto("destructible.base.treasure_chest", 14.0f, 12.0f, "snap.chest");
        auto snap1 = sim.buildSnapshotNow();
        bool checkedBarrel = false, checkedChest = false;
        for (const auto& is : snap1.interactables) {
            if (is.id == bId) {
                checkedBarrel = true;
                WCE_EXPECT_EQ(is.modelKind, std::string("barrel"));
                WCE_EXPECT_NEAR(is.scale, 0.95f, 1e-3);
                WCE_EXPECT_NEAR(is.tint.r, 0xc2 / 255.0f, 0.01);
            } else if (is.id == cId) {
                checkedChest = true;
                WCE_EXPECT_EQ(is.modelKind, std::string("chest"));
                WCE_EXPECT_NEAR(is.scale, 1.15f, 1e-3);
                WCE_EXPECT_NEAR(is.tint.r, 0xea / 255.0f, 0.01);
            }
        }
        WCE_EXPECT_TRUE(checkedBarrel);
        WCE_EXPECT_TRUE(checkedChest);

        WCE_EXPECT_TRUE(!sim.terrain().isWorldWalkable(15.0f, 15.0f));
        WCE_EXPECT_TRUE(sim.damageInteractable("dest.1.destructible.base.wooden_gate", 2000.0f));
        WCE_EXPECT_TRUE(sim.terrain().isWorldWalkable(15.0f, 15.0f));
        int32_t lum0 = sim.getLumber(1);
        WCE_EXPECT_TRUE(sim.damageInteractable("dest.2.destructible.base.ancient_tree", 500.0f));
        WCE_EXPECT_EQ(sim.getLumber(1), lum0 + 50);
        std::filesystem::remove_all(tmpDir, ec);
    }

    // 9. Explosive Powder Barrel: BakedObjectDB v12 binary roundtrip, AoE Fire Damage & Chain Detonation
    {
        MapProject proj = MapProject::CreateBlankMap(schemaDir, "BarrelExplosionTest", 32, 32, 0, 0, false);
        BakedObjectDB baked = proj.objectDb.bake();
        const auto* bp = baked.getDestructibleById(ProtoId("destructible.base.barrel"));
        WCE_EXPECT_TRUE(bp != nullptr);
        if (bp) {
            WCE_EXPECT_NEAR(bp->explosionRadius, 4.2f, 1e-3);
            WCE_EXPECT_NEAR(bp->explosionDamage, 120.0f, 1e-3);
        }

        // Verify v12 binary serialize/deserialize roundtrip preserves explosion fields
        auto bin = baked.serializeBinary();
        BakedObjectDB reloadedDb;
        WCE_EXPECT_TRUE(reloadedDb.deserializeBinary(bin));
        const auto* bp2 = reloadedDb.getDestructibleById(ProtoId("destructible.base.barrel"));
        WCE_EXPECT_TRUE(bp2 != nullptr);
        if (bp2) {
            WCE_EXPECT_NEAR(bp2->explosionRadius, 4.2f, 1e-3);
            WCE_EXPECT_NEAR(bp2->explosionDamage, 120.0f, 1e-3);
        }

        // Verify extras.json save/load roundtrip preserves explosion fields on placed barrel
        InteractableDef placedBarrel;
        placedBarrel.id = "barrel.saved";
        placedBarrel.name = "火药桶";
        placedBarrel.kind = InteractableKind::DestructibleGate;
        placedBarrel.pos = {10.0f, 10.0f};
        placedBarrel.radius = 0.55f;
        placedBarrel.maxHp = 50.0f;
        placedBarrel.hp = 50.0f;
        placedBarrel.destructibleProtoId = "destructible.base.barrel";
        placedBarrel.blocksPath = true;
        placedBarrel.explosionRadius = 4.2f;
        placedBarrel.explosionDamage = 120.0f;
        placedBarrel.sfxDeath = "sound.base.fire";
        proj.interactables.push_back(placedBarrel);

        auto tmpDir = std::filesystem::temp_directory_path() / "wce_barrel_roundtrip_test";
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);
        std::string err;
        WCE_EXPECT_TRUE(proj.saveToDirectory(tmpDir, &err));
        MapProject loadedProj;
        WCE_EXPECT_TRUE(loadedProj.loadFromDirectory(tmpDir, schemaDir, &err));
        WCE_EXPECT_EQ(loadedProj.interactables.size(), std::size_t{1});
        WCE_EXPECT_NEAR(loadedProj.interactables[0].explosionRadius, 4.2f, 1e-3);
        WCE_EXPECT_NEAR(loadedProj.interactables[0].explosionDamage, 120.0f, 1e-3);
        std::filesystem::remove_all(tmpDir, ec);

        // Runtime simulation: barrel A -> chain detonates barrel B -> Fire AoE damages victim near B, leaves far unit safe
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(reloadedDb, proj.terrain, 99123ULL));
        sim.startGame();

        EntityHandle hero = sim.createUnit(1, "unit.base.hero", 4.0f, 4.0f);
        EntityHandle victimNearB = sim.createUnit(2, "unit.base.hero", 15.0f, 10.0f); // 2.0m from barrel B, 5.0m from barrel A
        EntityHandle safeFarUnit = sim.createUnit(2, "unit.base.hero", 26.0f, 26.0f); // Far outside any blast radius
        WCE_EXPECT_TRUE(hero.valid() && victimNearB.valid() && safeFarUnit.valid());

        std::string bA = sim.spawnDestructibleFromProto("destructible.base.barrel", 10.0f, 10.0f, "barrel.a");
        std::string bB = sim.spawnDestructibleFromProto("destructible.base.barrel", 13.0f, 10.0f, "barrel.b");
        WCE_EXPECT_EQ(bA, std::string("barrel.a"));
        WCE_EXPECT_EQ(bB, std::string("barrel.b"));

        // Step 1 tick so spatialGrid_ indexes all units cleanly
        sim.stepTick();
        float hpVictim0 = sim.getUnitHP(victimNearB);
        float hpSafe0 = sim.getUnitHP(safeFarUnit);

        // Destroy barrel A -> chain-detonates barrel B -> damages victimNearB with Fire AoE!
        WCE_EXPECT_TRUE(sim.damageInteractable("barrel.a", 60.0f, hero));

        bool aDestroyed = false, bDestroyed = false;
        for (const auto& inter : sim.interactables()) {
            if (inter.id == "barrel.a") aDestroyed = inter.destroyed;
            if (inter.id == "barrel.b") bDestroyed = inter.destroyed;
        }
        WCE_EXPECT_TRUE(aDestroyed);
        WCE_EXPECT_TRUE(bDestroyed);
        WCE_EXPECT_TRUE(sim.terrain().isWorldWalkable(10.0f, 10.0f));
        WCE_EXPECT_TRUE(sim.terrain().isWorldWalkable(13.0f, 10.0f));
        // Took the barrel's 120 Fire damage after magic resist; heroes use a neutral 1.0x armor-type
        // multiplier now (no 1.5x magic-vs-plate bonus), so the landing hit is ~58, not ~68.
        WCE_EXPECT_TRUE(sim.getUnitHP(victimNearB) < hpVictim0 - 40.0f);
        WCE_EXPECT_NEAR(sim.getUnitHP(safeFarUnit), hpSafe0, 0.5);

        // Verify Fire explosion VFX & sfx.fire SoundCue were published
        sim.stepTick();
        RenderSnapshot prevS, currS;
        sim.snapshotBuffer().readLatest(prevS, currS);
        int fireVfxCount = 0;
        int fireSfxCount = 0;
        for (const auto& ev : currS.events) {
            if (ev.kind == VisualEventKind::EffectBurst && ev.school == DamageSchool::Fire && ev.radius >= 4.0f) {
                ++fireVfxCount;
            }
            if (ev.kind == VisualEventKind::SoundCue && ev.textOrFx == "sfx.fire") {
                ++fireSfxCount;
            }
        }
        WCE_EXPECT_TRUE(fireVfxCount >= 2);
        WCE_EXPECT_TRUE(fireSfxCount >= 2);
    }

    // 10. Combat & AoE Ability Interaction with Destructibles (Right-Click AttackInteractable, Ranged Projectile & AoE Detonation)
    {
        MapProject proj = MapProject::CreateBlankMap(schemaDir, "AttackDestructibleCombatTest", 32, 32, 0, 0, false);
        BakedObjectDB baked = proj.objectDb.bake();
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, proj.terrain, 314159ULL));
        sim.startGame();

        // 10a. Melee hero walks up and destroys a blocking wooden gate via SimCommandKind::AttackInteractable
        EntityHandle hero = sim.createUnit(1, "unit.base.hero", 8.0f, 16.0f);
        std::string gateId = sim.spawnDestructibleFromProto("destructible.base.wooden_gate", 14.0f, 16.0f, "combat.gate");
        WCE_EXPECT_TRUE(hero.valid() && !gateId.empty());
        WCE_EXPECT_TRUE(!sim.terrain().isWorldWalkable(14.0f, 16.0f));

        SimCommand atkGate;
        atkGate.tick = sim.currentTick();
        atkGate.player = 1;
        atkGate.kind = SimCommandKind::AttackInteractable;
        atkGate.units = {hero};
        atkGate.protoOrAbilityId = gateId;
        sim.enqueueCommand(std::move(atkGate));

        // Simulate up to 15s (450 ticks) until melee hero walks in and hacks down the gate
        for (int t = 0; t < 450; ++t) {
            sim.stepTick();
            if (const auto* g = sim.findInteractable(gateId); g && g->destroyed) break;
        }
        const auto* gateAfter = sim.findInteractable(gateId);
        WCE_EXPECT_TRUE(gateAfter != nullptr && gateAfter->destroyed);
        WCE_EXPECT_TRUE(sim.terrain().isWorldWalkable(14.0f, 16.0f));

        // 10b. Ranged unit fires projectiles at an ancient tree via AttackInteractable -> destroys tree & grants +50 lumber
        EntityHandle archer = sim.createUnit(1, "unit.base.ranged", 8.0f, 8.0f);
        std::string treeId = sim.spawnDestructibleFromProto("destructible.base.ancient_tree", 13.0f, 8.0f, "combat.tree");
        WCE_EXPECT_TRUE(archer.valid() && !treeId.empty());
        int32_t lumber0 = sim.getLumber(1);

        SimCommand atkTree;
        atkTree.tick = sim.currentTick();
        atkTree.player = 1;
        atkTree.kind = SimCommandKind::AttackInteractable;
        atkTree.units = {archer};
        atkTree.protoOrAbilityId = treeId;
        sim.enqueueCommand(std::move(atkTree));

        bool sawArrowToTree = false;
        for (int t = 0; t < 300; ++t) {
            sim.stepTick();
            for (const auto& p : sim.activeProjectiles()) {
                if (p.targetInteractableId == treeId) sawArrowToTree = true;
            }
            if (const auto* tr = sim.findInteractable(treeId); tr && tr->destroyed) break;
        }
        WCE_EXPECT_TRUE(sawArrowToTree);
        const auto* treeAfter = sim.findInteractable(treeId);
        WCE_EXPECT_TRUE(treeAfter != nullptr && treeAfter->destroyed);
        WCE_EXPECT_EQ(sim.getLumber(1), lumber0 + 50);

        // 10c. AoE ability (frost_nova) cast near powder barrel A destroys A and chain-detonates barrel B!
        std::string bA = sim.spawnDestructibleFromProto("destructible.base.barrel", 22.0f, 22.0f, "aoe.barrel.a");
        std::string bB = sim.spawnDestructibleFromProto("destructible.base.barrel", 25.0f, 22.0f, "aoe.barrel.b");
        WCE_EXPECT_TRUE(!bA.empty() && !bB.empty());
        sim.castAbilityAtPoint(hero, "ability.base.frost_nova", 22.0f, 22.0f, 2);
        sim.stepTick();
        const auto* baAfter = sim.findInteractable(bA);
        const auto* bbAfter = sim.findInteractable(bB);
        WCE_EXPECT_TRUE(baAfter != nullptr && baAfter->destroyed);
        WCE_EXPECT_TRUE(bbAfter != nullptr && bbAfter->destroyed);

        // 10d. Lua & ECA Trigger Binding: Engine.OrderAttackInteractable / action.order_attack_interactable
        MapProject luaProj = MapProject::CreateBlankMap(schemaDir, "LuaOrderAttackDestTest", 32, 32, 0, 0, false);
        WCE_EXPECT_TRUE(luaProj.apiRegistry.findById("action.order_attack_interactable") != nullptr);

        TriggerDef td;
        td.id = "trig_order_attack_dest";
        td.name = "Order Attack Destructible Test";
        td.events.push_back({"event.map_init", {}});
        StmtNode act;
        act.nodeId = luaProj.triggers.allocateNodeId();
        act.kind = StmtKind::ActionCall;
        act.apiOrVar = "action.order_attack_interactable";
        act.args = {ExprNode::Number(0), ExprNode::String("lua.siege_tree")};
        td.actions.push_back(std::move(act));
        luaProj.triggers.triggers.push_back(std::move(td));

        luaProj.customLua = R"LUA(
Engine.RegisterEvent("OnMapInit", function()
    local u = Engine.CreateUnit(1, "unit.base.hero", 8.0, 12.0)
    local tid = Engine.SpawnDestructible("destructible.base.ancient_tree", 13.0, 12.0, "lua.siege_tree")
    assert(tid == "lua.siege_tree", "SpawnDestructible failed")
    Engine.OrderAttackInteractable(u, tid)
end)
)LUA";

        SimWorld luaSim;
        TranspileResult luaTr;
        std::string luaErr;
        WCE_EXPECT_TRUE(MapPacker::BootProjectInMemory(luaProj, luaSim, &luaTr, &luaErr));
        WCE_EXPECT_TRUE(luaTr.ok);
        WCE_EXPECT_TRUE(luaTr.luaSource.find("Engine.OrderAttackInteractable") != std::string::npos);

        int32_t luaLum0 = luaSim.getLumber(1);
        luaSim.startGame();
        for (int t = 0; t < 240; ++t) {
            luaSim.stepTick();
            if (const auto* lt = luaSim.findInteractable("lua.siege_tree"); lt && lt->destroyed) break;
        }
        WCE_EXPECT_TRUE(luaSim.scriptVM().errors().empty());
        const auto* luaTreeAfter = luaSim.findInteractable("lua.siege_tree");
        WCE_EXPECT_TRUE(luaTreeAfter != nullptr && luaTreeAfter->destroyed);
        WCE_EXPECT_EQ(luaSim.getLumber(1), luaLum0 + 50);
    }

    // Ground items, custom alliance matrix, and day/night cycle settings roundtrip & SimWorld runtime check
    {
        MapProject p = MapProject::CreateBlankMap(schemaDir, "EditorGapRoundtrip", 24, 24);
        p.terrain.items().push_back({"item.base.potion_hp", 10.5f, 11.5f});
        p.initialDayLengthSec = 240.0f;
        p.initialTimePaused = true;
        p.hasCustomAlliances = true;
        p.alliances.resetDefault();
        p.alliances.setRelation(1, 2, AllianceState::Ally, true, true, true);
        p.interactables.push_back({"inter.trap_rt", "机关", InteractableKind::SwitchTrap, {8.0f, 8.0f}, {0, 0},
                                   1.5f, 9999.0f, 9999.0f, false, false, "", "inter.gate_1", 75.0f, 0});
        p.interactables.back().blocksSight = true;

        const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "wce_editor_gap_rt";
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);
        std::filesystem::create_directories(tmpDir, ec);
        WCE_EXPECT_TRUE(p.saveToDirectory(tmpDir));

        MapProject p2;
        WCE_EXPECT_TRUE(p2.loadFromDirectory(tmpDir, schemaDir));
        WCE_EXPECT_EQ(p2.terrain.items().size(), std::size_t{1});
        WCE_EXPECT_EQ(p2.terrain.items()[0].protoId, std::string("item.base.potion_hp"));
        WCE_EXPECT_NEAR(p2.initialDayLengthSec, 240.0f, 1e-3);
        WCE_EXPECT_TRUE(p2.initialTimePaused);
        WCE_EXPECT_TRUE(p2.hasCustomAlliances);
        WCE_EXPECT_TRUE(p2.alliances.isAlly(1, 2));
        WCE_EXPECT_TRUE(p2.alliances.sharedVision[1][2]);
        WCE_EXPECT_TRUE(p2.alliances.sharedExpGold[1][2]);
        WCE_EXPECT_EQ(p2.interactables.size(), std::size_t{1});
        WCE_EXPECT_TRUE(!p2.interactables[0].active);
        WCE_EXPECT_TRUE(p2.interactables[0].blocksSight);

        // Pack -> LoadWmapIntoSim roundtrip
        const std::filesystem::path tmpWmap = tmpDir / "gap_rt.wmap";
        auto packRep = MapPacker::PackToWmap(p2, tmpWmap);
        WCE_EXPECT_TRUE(packRep.ok);
        SimWorld sim;
        WCE_EXPECT_TRUE(MapPacker::LoadWmapIntoSim(tmpWmap, sim));
        WCE_EXPECT_NEAR(sim.worldClock().dayLengthSec, 240.0f, 1e-3);
        WCE_EXPECT_TRUE(sim.worldClock().paused);
        WCE_EXPECT_TRUE(sim.alliance().isAlly(1, 2));
        WCE_EXPECT_TRUE(sim.alliance().sharedVision[1][2]);
        sim.startGame();
        const auto snap = sim.buildSnapshotNow();
        WCE_EXPECT_EQ(snap.groundItems.size(), std::size_t{1});
        if (!snap.groundItems.empty()) {
            WCE_EXPECT_EQ(snap.groundItems[0].itemId, std::string("item.base.potion_hp"));
        }
        std::filesystem::remove_all(tmpDir, ec);
    }

    if (wce::test::gFailures == 0) {
        std::printf("[PASS] test_editor_backend\n");
        return 0;
    }
    return 1;
}
