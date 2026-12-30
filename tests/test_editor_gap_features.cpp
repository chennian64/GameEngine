#include "AssetPacker/Campaign.hpp"
#include "AssetPacker/MapPacker.hpp"
#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/CustomUiRenderer.hpp"
#include "ScriptRuntime/LuaSandboxVM.hpp"
#include "TestHarness.hpp"

#include <imgui.h>

#include <cmath>
#include <filesystem>

using namespace wce;

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    const auto tmpRoot = std::filesystem::temp_directory_path() / "wce_editor_gap_features_test";
    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
    std::filesystem::create_directories(tmpRoot, ec);

    // 1. Unit instanceTag: SimWorld tag lookup & lifecycle
    {
        MapProject proj = MapProject::CreateBlankMap(schemaDir, "TagTestMap", 32, 32, 0, 0, true);
        UnitPlacement up;
        up.protoId = "unit.base.melee";
        up.owner = 7;
        up.x = 10.0f;
        up.y = 10.0f;
        up.instanceTag = "boss_alpha";
        proj.terrain.unitPlacements().push_back(up);

        auto sim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(proj.terrain.waterBodies().empty());
        // Spawn via wmap pack/load which runs full world initialization + placed units
        proj.hasCampaign = true;
        proj.campaign.name = "战役集成测试";
        proj.campaign.loadingImage = "textures/camp.png";
        proj.campaign.buttonLabel = "出发吧";
        proj.techAvailabilityDisabled[2] = {"unit.base.ranged"};

        const auto wmapPath = tmpRoot / "tag_test.wmap";
        const auto report = MapPacker::PackToWmap(proj, wmapPath);
        WCE_EXPECT_TRUE(report.ok);
        SimWorld loadedSim;
        LoadedWmapMetadata meta;
        std::string err;
        WCE_EXPECT_TRUE(MapPacker::LoadWmapIntoSim(wmapPath, loadedSim, &meta, &err));
        loadedSim.startGame(); // LoadWmapIntoSim mirrors GameClient load; startGame() spawns placed units.

        EntityHandle boss = loadedSim.getUnitByTag("boss_alpha");
        WCE_EXPECT_TRUE(boss.valid());
        WCE_EXPECT_EQ(loadedSim.getUnitTag(boss), std::string("boss_alpha"));
        WCE_EXPECT_EQ(loadedSim.getUnitsByTag("boss_alpha").size(), std::size_t{1});
        WCE_EXPECT_TRUE(!loadedSim.getUnitByTag("no_such_tag").valid());

        loadedSim.setUnitTag(boss, "boss_beta");
        WCE_EXPECT_TRUE(!loadedSim.getUnitByTag("boss_alpha").valid());
        WCE_EXPECT_EQ(loadedSim.getUnitByTag("boss_beta").pack(), boss.pack());

        // Tech availability per player
        loadedSim.setTechAvailability(2, "unit.base.ranged", false);
        WCE_EXPECT_TRUE(!loadedSim.isTechAvailable(2, "unit.base.ranged"));
        WCE_EXPECT_TRUE(loadedSim.isTechAvailable(1, "unit.base.ranged"));
        WCE_EXPECT_TRUE(!loadedSim.unitRequirementsMet(2, "unit.base.ranged") ||
                        loadedSim.mapRules().techAvailability.find("2:unit.base.ranged") != loadedSim.mapRules().techAvailability.end());
        loadedSim.setTechAvailability(2, "unit.base.ranged", true);
        WCE_EXPECT_TRUE(loadedSim.isTechAvailable(2, "unit.base.ranged"));

    }

    // 2. Interactable initial destroyed / hp & local terrain extras JSON+binary roundtrip
    {
        MapProject p = MapProject::CreateBlankMap(schemaDir, "InterTest", 32, 32, 0, 0, true);
        InteractableDef inter;
        inter.id = "inter.ruined_gate";
        inter.name = "残破门";
        inter.kind = InteractableKind::DestructibleGate;
        inter.pos = {14.0f, 14.0f};
        inter.maxHp = 500.0f;
        inter.hp = 120.0f;
        inter.destroyed = true;
        p.interactables.push_back(inter);

        WaterBodyDef wb;
        wb.id = "wb.lava1";
        wb.bounds = {4.0f, 4.0f, 12.0f, 12.0f};
        wb.surfaceLevel = 1.25f;
        wb.kind = 1;
        wb.color = {0.95f, 0.35f, 0.08f, 0.92f};
        p.terrain.waterBodies().push_back(wb);

        PointLightDef pl;
        pl.id = "pl.torch1";
        pl.pos = {9.0f, 9.0f};
        pl.color = {1.0f, 0.65f, 0.2f, 1.0f};
        pl.radius = 14.5f;
        pl.intensity = 3.2f;
        p.terrain.pointLights().push_back(pl);

        AmbientEmitterDef ae;
        ae.id = "amb.lava";
        ae.pos = {8.0f, 8.0f};
        ae.clipId = "sfx.fire";
        ae.radius = 22.0f;
        ae.volume = 0.75f;
        p.terrain.ambientEmitters().push_back(ae);

        TerrainMap tmCopy;
        WCE_EXPECT_TRUE(tmCopy.fromJson(p.terrain.toJson()));
        WCE_EXPECT_EQ(tmCopy.waterBodies().size(), std::size_t{1});
        WCE_EXPECT_EQ(tmCopy.pointLights().size(), std::size_t{1});
        WCE_EXPECT_EQ(tmCopy.ambientEmitters().size(), std::size_t{1});
        if (!tmCopy.waterBodies().empty()) {
            WCE_EXPECT_NEAR(tmCopy.waterBodies()[0].surfaceLevel, 1.25f, 1e-4);
            WCE_EXPECT_EQ(static_cast<int>(tmCopy.waterBodies()[0].kind), 1);
        }

        TerrainMap binCopy;
        WCE_EXPECT_TRUE(binCopy.deserializeBinary(p.terrain.serializeBinary()));
        WCE_EXPECT_EQ(binCopy.waterBodies().size(), std::size_t{1});
        WCE_EXPECT_EQ(binCopy.pointLights().size(), std::size_t{1});
        WCE_EXPECT_EQ(binCopy.ambientEmitters().size(), std::size_t{1});

        const auto wmapPath = tmpRoot / "inter_test.wmap";
        WCE_EXPECT_TRUE(MapPacker::PackToWmap(p, wmapPath).ok);
        SimWorld sim;
        std::string err;
        WCE_EXPECT_TRUE(MapPacker::LoadWmapIntoSim(wmapPath, sim, nullptr, &err));
        bool foundDestroyed = false;
        for (const auto& iv : sim.terrain().regions()) (void)iv;
        // Verify via SimWorld public interactables accessor if present: check render or RPG state via damage immunity.
        for (const auto& it : sim.interactables()) {
            if (it.id == "inter.ruined_gate") {
                foundDestroyed = true;
                WCE_EXPECT_TRUE(it.destroyed);
                WCE_EXPECT_NEAR(it.hp, 120.0f, 0.5f);
            }
        }
        WCE_EXPECT_TRUE(foundDestroyed);
    }

    // 3. Shared CustomUiRenderer smoke test in headless ImGui context (no backend needed)
    {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 720.0f);
        unsigned char* fontData = nullptr;
        int fontW = 0, fontH = 0;
        io.Fonts->GetTexDataAsRGBA32(&fontData, &fontW, &fontH);
        io.Fonts->SetTexID(ImTextureID(1));
        ImGui::NewFrame();
        ImGui::Begin("##hidden_host");
        ImDrawList* dl = ImGui::GetWindowDrawList();
        CustomUiWidgetDef bar;
        bar.id = "bar.test";
        bar.kind = "bar";
        bar.text = "HP";
        bar.normX = 0.1f;
        bar.normY = 0.1f;
        bar.normW = 0.25f;
        bar.normH = 0.05f;
        bar.barValue = 0.5f;
        bar.bindTarget = "hero_hp";
        CustomUiWidgetDef icon;
        icon.id = "icon.test";
        icon.kind = "icon";
        icon.iconPath = "ui/icons/test.png";
        icon.anchor = "center";
        icon.normX = 0.5f;
        icon.normY = 0.5f;
        DrawCustomUiWidgets(dl, {0, 0}, {1280, 720}, {bar, icon},
                            [](const std::string& p) -> uint64_t { return p.empty() ? 0u : 42u; },
                            [](const std::string& target, const CustomUiWidgetDef&) -> float {
                                return target == "hero_hp" ? 0.8f : -1.0f;
                            });
        ImGui::End();
        ImGui::Render();
        WCE_EXPECT_TRUE(true);
        ImGui::DestroyContext();
    }

    // 4. Common spatial gains helper sanity
    {
        float l = 0.0f, r = 0.0f;
        AudioEngine::ComputeSpatialGains({0.0f, 0.0f, 5.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 20.0f, 1.0f, l, r);
        WCE_EXPECT_TRUE(l > 0.0f && std::abs(l - r) < 1e-4f);
        AudioEngine::ComputeSpatialGains({100.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 20.0f, 1.0f, l, r);
        WCE_EXPECT_NEAR(l, 0.0f, 1e-5);
        WCE_EXPECT_NEAR(r, 0.0f, 1e-5);
    }

    std::filesystem::remove_all(tmpRoot, ec);
    if (wce::test::gFailures == 0) {
        std::cout << "All editor gap feature integration tests PASSED\n";
    }
    return wce::test::gFailures == 0 ? 0 : 1;
}
