// Offscreen dungeon screenshot tool: creates a hidden GLFW window (never steals focus, no input),
// generates a random dungeon, renders one frame and writes a PPM image (convert to PNG with PIL).
// Usage: dungeon_shot <out.ppm> [theme=1] [seed=1234] [view=overview|start|boss|bossclose|ui] [level=5]
//        [--backend gl|d3d11|d3d12|vulkan]   (or set WCE_BACKEND)
#include "RenderCore/RenderDevice.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "AssetPacker/MapPacker.hpp"
#include "SimCore/SimWorld.hpp"
#include "WowUi/WowDungeonFinder.hpp"

#include <imgui.h>

#ifndef GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_NONE
#endif
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace wce;

static void writePpm(const std::filesystem::path& out, int w, int h, const std::vector<uint8_t>& rgba) {
    std::ofstream f(out, std::ios::binary);
    f << "P6\n" << w << ' ' << h << "\n255\n";
    // Capture rows are bottom-up (GL convention) for every backend; PPM stores top-down.
    for (int y = h - 1; y >= 0; --y) {
        const uint8_t* row = &rgba[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4u];
        for (int x = 0; x < w; ++x) {
            f.put(static_cast<char>(row[x * 4 + 0]));
            f.put(static_cast<char>(row[x * 4 + 1]));
            f.put(static_cast<char>(row[x * 4 + 2]));
        }
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: dungeon_shot <out.ppm> [theme=1] [seed=1234] [view=overview|start|boss|bossclose|ui] [level=5] [--backend gl|d3d11|d3d12|vulkan]\n");
        return 1;
    }
    const rhi::Backend backend = rhi::ResolveBackendFromArgs(argc, argv);
    // Positional arguments are everything except the backend flag (and its value).
    std::vector<std::string> pos;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a(argv[i]);
        if (a == "--backend") { ++i; continue; }
        if (a.starts_with("--backend=")) continue;
        pos.emplace_back(a);
    }
    if (pos.empty()) {
        std::fprintf(stderr, "dungeon_shot: missing output path\n");
        return 1;
    }
    const std::filesystem::path outPath = pos[0];
    const int theme = pos.size() > 1 ? std::atoi(pos[1].c_str()) : 1;
    const uint64_t seed = pos.size() > 2 ? std::strtoull(pos[2].c_str(), nullptr, 10) : 1234ULL;
    const std::string view = pos.size() > 3 ? pos[3] : "overview";
    const int level = pos.size() > 4 ? std::atoi(pos[4].c_str()) : 5;

    glfwSetErrorCallback([](int code, const char* desc) { std::fprintf(stderr, "glfw error %d: %s\n", code, desc); });
    if (!glfwInit()) return 2;
    if (backend == rhi::Backend::OpenGL) {
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    } else {
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_FALSE);

    constexpr int kW = 1280;
    constexpr int kH = 720;
    GLFWwindow* window = glfwCreateWindow(kW, kH, "dungeon_shot", nullptr, nullptr);
    if (!window) { glfwTerminate(); return 3; }
    if (backend == rhi::Backend::OpenGL) {
        glfwMakeContextCurrent(window);
        glfwSwapInterval(0);
    }

    const bool uiMode = (view == "ui");
    if (uiMode) {
        // The ImGui context must exist before device->init so the device can attach its ImGui backend.
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGui::StyleColorsDark();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(static_cast<float>(kW), static_cast<float>(kH));
        io.DeltaTime = 1.0f / 60.0f;
        // Merge seguisym symbol glyphs so shared WowUi symbols match GameClient (never render as '?').
        static const ImWchar kShotSymbolRanges[] = {
            0x2190, 0x21FF, 0x25A0, 0x25FF, 0x2600, 0x26FF, 0x2700, 0x27BF, 0
        };
        io.Fonts->AddFontFromFileTTF("C:/Windows/Fonts/msyh.ttc", 16.5f, nullptr, io.Fonts->GetGlyphRangesChineseFull());
        if (std::filesystem::exists("C:/Windows/Fonts/seguisym.ttf")) {
            ImFontConfig symCfg;
            symCfg.MergeMode = true;
            symCfg.PixelSnapH = true;
            io.Fonts->AddFontFromFileTTF("C:/Windows/Fonts/seguisym.ttf", 16.5f, &symCfg, kShotSymbolRanges);
        } else {
            static ImVector<ImWchar> mergedRanges;
            mergedRanges.clear();
            ImFontGlyphRangesBuilder builder;
            builder.AddRanges(io.Fonts->GetGlyphRangesChineseFull());
            builder.AddRanges(kShotSymbolRanges);
            builder.BuildRanges(&mergedRanges);
            io.Fonts->AddFontFromFileTTF("C:/Windows/Fonts/msyh.ttc", 16.5f, nullptr, mergedRanges.Data);
        }
    }

    std::unique_ptr<rhi::IRenderDevice> device = rhi::CreateRenderDevice(backend);
    if (!device || !device->init(window, kW, kH)) {
        if (device) device->shutdown();
        device.reset();
        if (uiMode) ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 4;
    }
    std::fprintf(stderr, "dungeon_shot: backend = %s\n", device->backendLabel());

    SceneRenderer renderer;
    if (!renderer.initialize(device.get())) {
        device->shutdown();
        device.reset();
        if (uiMode) ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 4;
    }
    const std::filesystem::path hdArtPath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "wce_hd_art.wmap";
    if (std::filesystem::exists(hdArtPath)) {
        std::string err;
        renderer.loadHdArtPack(hdArtPath, &err);
    }

    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
    BakedObjectDB baked = demo.objectDb.bake();

    SimWorld sim;
    TerrainMap initTer;
    initTer.resize(32, 32);
    if (!sim.initialize(baked, initTer, 7777)) return 5;
    sim.startGame();

    if (uiMode) {
        // Offscreen render of the real Dungeon Finder window through the device's ImGui backend.
        WowDungeonFinderState uiState;
        uiState.themeIdx = theme;
        uiState.level = 8;
        uiState.diffIdx = 2;
        AudioEngine audio;
        bool open = true;
        std::vector<uint8_t> px;
        int capW = 0, capH = 0;
        for (int frame = 0; frame < 4; ++frame) {
            const float clearCol[4] = {0.05f, 0.05f, 0.07f, 1.0f};
            device->beginFrame(kW, kH, clearCol);
            device->newFrameImGui();
            ImGui::NewFrame();
            DrawWowDungeonFinderWindow(&open, uiState, nullptr, kInvalidEntity, sim, renderer, audio, frame * 0.016f);
            ImGui::Render();
            if (frame == 3) device->requestCapture();
            device->presentFrame(ImGui::GetDrawData());
        }
        if (device->fetchCapture(px, capW, capH) && capW > 0 && capH > 0) {
            writePpm(outPath, capW, capH, px);
        } else {
            std::fprintf(stderr, "dungeon_shot: capture failed\n");
        }
        renderer.shutdown();
        device->shutdown();
        device.reset();
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 0;
    }

    if (!sim.enterRandomDungeon(theme, level, 0, Affix_None, seed)) return 6;
    sim.stepTick();

    renderer.uploadTerrain(sim.terrain());
    RenderSnapshot snap = sim.buildSnapshotNow();

    RtsCamera cam;
    TerrainMap ter = sim.terrain();
    cam.setWorldBounds(0.0f, 0.0f, ter.worldWidth(), ter.worldHeight());
    if (view == "overview") {
        cam.orthographicTopDown = true;
        cam.target = {ter.worldWidth() * 0.5f, 0.0f, ter.worldHeight() * 0.5f};
        cam.distance = std::max(ter.worldWidth(), ter.worldHeight()) * 0.95f;
        cam.pitchRad = 1.15f;
        cam.yawRad = 0.0f;
    } else if (view == "boss") {
        const Vec2 p = sim.dungeonState().bossRoomCenter;
        cam.target = {p.x, 0.0f, p.y};
        cam.distance = 34.0f;
        cam.pitchRad = 0.9f;
        cam.yawRad = 0.55f;
    } else if (view == "bossclose") {
        const Vec2 bp = sim.dungeonState().bossRoomCenter;
        // Boss faces -X (facing = -1.57 in dungeon generator); place camera on its front-left quarter.
        cam.target = {bp.x, 2.4f, bp.y};
        cam.distance = 14.0f;
        cam.pitchRad = 0.3f;
        cam.yawRad = -1.35f;
        ter.environment().sunIntensity = 2.4f;
        ter.environment().ambientIntensity = 0.95f;
        ter.environment().fogColor = {0.42f, 0.44f, 0.5f, 1.0f};
        // Trigger Boss signature skill toward open floor & advance ticks so spell VFX flipbooks appear.
        for (EntityHandle h : sim.allAliveUnits()) {
            auto iv = sim.inspectUnit(h);
            if (iv && iv->unitRank == UnitRank::Boss && iv->owner == 7) {
                sim.castAbilitySlot(h, 0, iv->pos.x - 5.0f, iv->pos.y + 3.0f);
                break;
            }
        }
        for (int i = 0; i < 8; ++i) sim.stepTick();
        renderer.uploadTerrain(sim.terrain());
        snap = sim.buildSnapshotNow();
    } else {
        const Vec2 p = sim.dungeonState().startSpawnPos;
        cam.target = {p.x, 0.0f, p.y};
        cam.distance = 30.0f;
        cam.pitchRad = 0.88f;
        cam.yawRad = 0.5f;
    }

    SceneRenderOptions opts;
    opts.showGrid = false;
    opts.showRegions = false;
    opts.enableFogOfWar = false;
    opts.enableWater = true;
    opts.enableSkybox = true;
    opts.enablePostProcessing = true;
    opts.postVignette = 0.30f;
    opts.useHdArt = true;

    renderer.uploadTerrain(ter);
    const float sceneClear[4] = {0.04f, 0.05f, 0.08f, 1.0f};
    device->beginFrame(kW, kH, sceneClear);
    renderer.renderScene(ter, snap, snap, 1.0f, cam, {}, opts, false, kW, kH);
    device->requestCapture();
    device->presentFrame(nullptr);

    std::vector<uint8_t> px;
    int capW = 0, capH = 0;
    if (device->fetchCapture(px, capW, capH) && capW > 0 && capH > 0) {
        writePpm(outPath, capW, capH, px);
    } else {
        std::fprintf(stderr, "dungeon_shot: capture failed\n");
    }

    renderer.shutdown();
    device->shutdown();
    device.reset();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}