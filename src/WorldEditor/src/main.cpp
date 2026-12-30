#include "WorldEditor/EditorState.hpp"
#include "RenderCore/RenderDevice.hpp"

#ifdef _WIN32
#include <windows.h>
#endif
#ifndef GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_NONE
#endif
#include <GLFW/glfw3.h>
#ifdef _WIN32
#ifndef GLFW_EXPOSE_NATIVE_WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#endif
#include <GLFW/glfw3native.h>
#endif
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <memory>

#ifdef _WIN32
namespace {
// Apply the embedded application icon resource (ID 101 in worldeditor.rc) to the window title bar & taskbar.
void ApplyEmbeddedWindowIcon(GLFWwindow* window, int iconResourceId) {
    HWND hwnd = window ? glfwGetWin32Window(window) : nullptr;
    if (!hwnd) return;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HICON bigIcon = static_cast<HICON>(LoadImageW(
        inst, MAKEINTRESOURCEW(iconResourceId), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    HICON smallIcon = static_cast<HICON>(LoadImageW(
        inst, MAKEINTRESOURCEW(iconResourceId), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (bigIcon) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(bigIcon));
    if (smallIcon) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
}
} // namespace
#endif

int main(int argc, char** argv) {
    using namespace wce;
    using namespace wce::editor;

    const rhi::Backend backend = rhi::ResolveBackendFromArgs(argc, argv);

    if (!glfwInit()) return 1;
    if (backend == rhi::Backend::OpenGL) {
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    } else {
        // D3D11 / D3D12 / Vulkan present through their own swapchains; GLFW only owns the window.
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    }

    GLFWwindow* window = glfwCreateWindow(1560, 940, "自定义类魔兽世界编辑器 (C++20 + Lua 5.4)", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return 1;
    }
#ifdef _WIN32
    ApplyEmbeddedWindowIcon(window, 101);
#endif
    if (backend == rhi::Backend::OpenGL) {
        glfwMakeContextCurrent(window);
        glfwSwapInterval(1);
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.IniFilename = "world_editor_layout_v3.ini";
    ImGui::StyleColorsDark();

    EditorState st;
    SetupChineseThemeAndFonts(st);

    // The render device creates the backend swapchain and (because the ImGui context exists)
    // initialises the matching ImGui renderer + GLFW platform backend.
    std::unique_ptr<rhi::IRenderDevice> device = rhi::CreateRenderDevice(backend);
    if (!device || !device->init(window, 1560, 940)) {
        if (device) device->shutdown();
        device.reset();
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 2;
    }

    st.schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    st.projectDir = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "azeroth_hd_showcase";
    st.exportWmapPath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "azeroth_hd_showcase.wmap";
    st.replayPath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "last_session.wrep";
    st.autosaveBaseDir = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "_autosave_recovery";
    st.needResetLayout = !std::filesystem::exists(io.IniFilename);

    // Load the previously saved project when one exists; only seed the built-in demo on first run.
    {
        std::string loadErr;
        if (std::filesystem::exists(st.projectDir / "map.json") &&
            st.project.loadFromDirectory(st.projectDir, st.schemaDir, &loadErr)) {
            st.statusBanner = "已加载工程: " + st.projectDir.string();
        } else {
            st.project = MapProject::CreateHdShowcaseDemoMap(st.schemaDir);
            if (!std::filesystem::exists(st.projectDir / "map.json")) {
                st.project.saveToDirectory(st.projectDir);
            } else {
                st.statusBanner = "加载工程失败，已回退内置示例: " + loadErr;
            }
        }
    }
    st.loadRecentProjects();
    st.recordRecentProject(st.projectDir);
    st.resolveAutosaveDir();
    st.checkCrashRecovery();
    st.loadKeyBindings();

    st.audio.initialize(true);
    st.assets.scanAssetDirectory(std::filesystem::path(WCE_SOURCE_DIR) / "assets");

    if (!st.renderer.initialize(device.get())) {
        device->shutdown();
        device.reset();
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 2;
    }
    {
        auto hdArtPath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "wce_hd_art.wmap";
        if (std::filesystem::exists(hdArtPath)) {
            std::string hdErr;
            if (st.renderer.loadHdArtPack(hdArtPath, &hdErr)) {
                st.statusBanner = "已自动挂载高清美术包 assets/wce_hd_art.wmap (GLB骨骼模型 + PBR地形 + 4x4特效)";
            }
        }
        // Reuse the archive already loaded by loadHdArtPack instead of reading + hashing the 400 MB pack twice.
        if (st.renderer.hdArtPack().isLoaded()) {
            for (const auto& [vp, entry] : st.renderer.hdArtPack().archive().entries()) {
                if (vp.starts_with("audio/bgm/") && vp.ends_with(".wav")) {
                    std::string clipId = std::filesystem::path(vp).stem().string();
                    st.audio.loadWavFromMemory(clipId, entry.data);
                } else if (vp.starts_with("imported/") && vp.ends_with(".wav")) {
                    std::string clipId = "custom." + std::filesystem::path(vp).stem().string();
                    st.audio.loadWavFromMemory(clipId, entry.data);
                }
            }
        }
        // Fallback: load loose BGM WAVs from assets/audio/bgm if present on disk
        std::error_code bgmEc;
        const auto bgmDir = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "audio" / "bgm";
        if (std::filesystem::is_directory(bgmDir, bgmEc)) {
            for (const auto& de : std::filesystem::directory_iterator(bgmDir, bgmEc)) {
                if (de.is_regular_file() && de.path().extension() == ".wav") {
                    st.audio.loadWavClip(de.path().stem().string(), de.path());
                }
            }
        }
    }
    st.applyProjectLoaded(st.statusBanner);

    auto prevTime = std::chrono::steady_clock::now();

    while (!st.closeConfirmed) {
        if (glfwWindowShouldClose(window)) {
            if (!st.projectDirty) {
                st.closeConfirmed = true;
                break;
            }
            glfwSetWindowShouldClose(window, GLFW_FALSE);
            // Dedicated three-way prompt: Save & Exit / Discard & Exit / Cancel (rendered by DrawEditorModals).
            if (!st.showExitModal) st.showExitModal = true;
        }
        glfwPollEvents();
        int dispW = 0, dispH = 0;
        glfwGetFramebufferSize(window, &dispW, &dispH);
        if (dispW <= 0 || dispH <= 0) {
            glfwWaitEventsTimeout(0.05);
            prevTime = std::chrono::steady_clock::now();
            continue;  // minimised: yield CPU instead of busy-spinning
        }

        auto now = std::chrono::steady_clock::now();
        float dt = std::clamp(std::chrono::duration<float>(now - prevTime).count(), 0.001f, 0.1f);
        prevTime = now;

        st.lastFrameMs = dt * 1000.0f;
        st.previewAnimTime += dt * 4.5f;
        st.pieUiAnimTimeSec += dt;
        st.updateCameraTransition(dt);

        // Timed autosave when project has unsaved edits
        if (st.autosaveEnabled && st.projectDirty && !st.pieRunning) {
            st.autosaveTimerSec += dt;
            if (st.autosaveTimerSec >= st.autosaveIntervalSec) {
                st.autosaveTimerSec = 0.0f;
                st.performAutosave();
            }
        }

        // Fixed-step 30Hz deterministic Play-In-Editor simulation
        if (st.pieRunning && st.pieSim && !st.pieManualPause && !st.pieSim->scriptVM().isPaused()) {
            st.pieAccum += dt;
            int sub = 0;
            while (st.pieAccum >= kFixedDt && sub++ < 4) {
                if (!st.pieSim->stepTick()) {
                    st.statusBanner = "试玩已命中 ECA 断点暂停！";
                    break;
                }
                st.pieAccum -= kFixedDt;
            }
            if (st.pieSim && st.pieSim->mapOutcome() != MapOutcome::Ongoing) {
                const bool won = st.pieSim->mapOutcome() == MapOutcome::Victory;
                st.statusBanner = std::format("{}：{}", won ? "胜利条件达成" : "地图失败",
                                              st.pieSim->outcomeReason().empty()
                                                  ? (won ? "victory" : "defeat")
                                                  : st.pieSim->outcomeReason());
            }
        }

        const float clearCol[4] = {0.08f, 0.09f, 0.11f, 1.0f};
        device->beginFrame(dispW, dispH, clearCol);
        device->newFrameImGui();
        ImGui::NewFrame();

        st.fpsHistory[static_cast<std::size_t>(st.fpsHistoryOffset)] = io.Framerate;
        st.fpsHistoryOffset = (st.fpsHistoryOffset + 1) % static_cast<int>(st.fpsHistory.size());

        HandleGlobalEditorHotkeys(st, dt);
        DrawMainMenuBar(st);

        // Leave 26px at bottom for dedicated Status Bar
        ImGuiViewport* mainVp = ImGui::GetMainViewport();
        constexpr float kStatusBarH = 26.0f;
        ImGui::SetNextWindowPos(mainVp->WorkPos);
        ImGui::SetNextWindowSize(ImVec2(mainVp->WorkSize.x, std::max(100.0f, mainVp->WorkSize.y - kStatusBarH)));
        ImGui::SetNextWindowViewport(mainVp->ID);
        ImGuiWindowFlags hostFlags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar |
                                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                     ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoBackground;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("##MainDockHost", nullptr, hostFlags);
        ImGui::PopStyleVar(3);

        ImGuiID dockId = ImGui::GetID("WorldEditorDockSpace");
        ImGui::DockSpace(dockId, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_PassthruCentralNode);
        if (st.needResetLayout) {
            BuildDefaultDockLayout(dockId, ImVec2(mainVp->WorkSize.x, std::max(100.0f, mainVp->WorkSize.y - kStatusBarH)));
            st.needResetLayout = false;
        }
        ImGui::End();

        // Render all 7 modular WorldEditor panels + modals + status bar
        DrawToolsAndSceneWindow(st);
        DrawSelectionInspectorWindow(st);
        DrawViewportWindow(st, dt);
        DrawObjectEditorWindow(st);
        DrawVisualSystemsEditorWindow(st);
        DrawEcaTriggerEditorWindow(st);
        DrawStoryUiAndAssetsWindow(st);
        DrawHeroRpgInspectorWindow(st);
        DrawObjectManagerWindow(st);
        DrawDebuggerAndConsoleWindow(st);
        DrawEditorModals(st);
        DrawStatusBar(st);

        ImGui::Render();
        device->presentFrame(ImGui::GetDrawData());
    }

    st.stopPie();
    // A clean exit means the autosave backup is no longer needed; leaving it behind would make
    // the next launch report a phantom crash recovery.
    {
        std::error_code ec;
        std::filesystem::remove_all(st.autosaveDir, ec);
    }
    st.audio.shutdown();
    st.renderer.shutdown();
    device->shutdown();
    device.reset();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
