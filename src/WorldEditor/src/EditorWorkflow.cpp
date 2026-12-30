#include "WorldEditor/EditorState.hpp"

#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#endif

namespace wce::editor {

using json = nlohmann::json;

namespace {
constexpr float kDegToRad = 3.1415926535f / 180.0f;

std::optional<std::filesystem::path> PickWmapFile() {
#ifdef _WIN32
    wchar_t fileBuf[1024] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = L"打开 .wmap 地图包";
    ofn.lpstrFilter = L"WCE 地图包 (*.wmap)\0*.wmap\0所有文件 (*.*)\0*.*\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) return std::filesystem::path(fileBuf);
#endif
    return std::nullopt;
}

std::filesystem::path FindGameClientExecutable() {
#ifdef _WIN32
    wchar_t selfBuf[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, selfBuf, MAX_PATH) == 0) return {};
    const auto selfDir = std::filesystem::path(selfBuf).parent_path();
    const std::filesystem::path candidates[] = {
        selfDir / L"GameClient.exe",
        selfDir.parent_path().parent_path() / L"GameClient" / L"Release" / L"GameClient.exe",
        selfDir.parent_path().parent_path() / L"GameClient" / L"Debug" / L"GameClient.exe",
        selfDir.parent_path().parent_path().parent_path() / L"Release" / L"GameClient.exe",
    };
    for (const auto& c : candidates) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(c, ec)) return c;
    }
#endif
    return {};
}

// WE-style "Test Map" (Ctrl+F9): pack the in-memory project to a temp archive and boot the standalone client.
void LaunchMapInGame(EditorState& st) {
    st.runValidation();
    const auto tempPath = std::filesystem::temp_directory_path() /
                          std::format("wce_test_{}.wmap", static_cast<unsigned long>(GetCurrentProcessId()));
    auto rep = MapPacker::PackToWmap(st.project, tempPath);
    if (!rep.ok) {
        st.statusBanner = rep.errors.empty() ? "测试地图失败: 打包未通过" : "测试地图失败: " + rep.errors.front();
        return;
    }
    const auto exe = FindGameClientExecutable();
    if (exe.empty()) {
        st.statusBanner = "测试地图: 未找到 GameClient.exe，请先构建 GameClient";
        return;
    }
#ifdef _WIN32
    std::wstring cmd = L"\"" + exe.wstring() + L"\" \"" + tempPath.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        exe.parent_path().c_str(), &si, &pi)) {
        st.statusBanner = std::format("测试地图: 启动 GameClient 失败 (错误码 {})", GetLastError());
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    st.statusBanner = std::format("已在游戏中启动测试地图 ({})", tempPath.filename().string());
    Logger::Instance().info("编辑器", "{}", st.statusBanner);
#endif
}

std::string CurrentTimeHm() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
#ifdef _WIN32
    localtime_s(&tmBuf, &tt);
#else
    localtime_r(&tt, &tmBuf);
#endif
    return std::format("{:02d}:{:02d}:{:02d}", tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
}
} // namespace

void HelpTooltip(const char* text) {
    if (text && *text && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

bool ContainsCaseInsensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    auto toLower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
    auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
                          [&](char a, char b) { return toLower(static_cast<unsigned char>(a)) == toLower(static_cast<unsigned char>(b)); });
    return it != haystack.end();
}

namespace {
int EditorStringResizeCallback(ImGuiInputTextCallbackData* data) {
    auto* str = static_cast<std::string*>(data->UserData);
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        str->resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = str->data();
        data->BufSize = static_cast<int>(str->capacity() + 1);
    }
    return 0;
}
} // namespace

bool EditorInputStdString(const char* label, std::string& value, ImGuiInputTextFlags flags) {
    value.reserve(std::max<std::size_t>(value.size() + 1, 64));
    flags |= ImGuiInputTextFlags_CallbackResize;
    return ImGui::InputText(label, value.data(), value.capacity() + 1, flags, EditorStringResizeCallback, &value);
}

bool EditorInputStdStringMultiline(const char* label, std::string& value, ImVec2 size, ImGuiInputTextFlags flags) {
    value.reserve(std::max<std::size_t>(value.size() + 1, 64));
    flags |= ImGuiInputTextFlags_CallbackResize;
    return ImGui::InputTextMultiline(label, value.data(), value.capacity() + 1, size, flags, EditorStringResizeCallback, &value);
}

void StartViewportWorldPick(EditorState& st, const std::string& prompt, std::function<void(const std::string& tag, float x, float y)> onPick) {
    st.pickRequest.mode = 1;
    st.pickRequest.prompt = prompt;
    st.pickRequest.onPick = std::move(onPick);
    st.multiPointDrawActive = false;
    st.multiPointDrawPoints.clear();
    st.multiPointDrawLabel.clear();
    st.multiPointDrawDone = nullptr;
    st.statusBanner = prompt.empty() ? "请在视口中点击拾取世界坐标 (Esc 取消)" : prompt;
}

void StartViewportUnitTagPick(EditorState& st, const std::string& prompt, std::function<void(const std::string& tag, float x, float y)> onPick) {
    st.pickRequest.mode = 2;
    st.pickRequest.prompt = prompt;
    st.pickRequest.onPick = std::move(onPick);
    st.multiPointDrawActive = false;
    st.multiPointDrawPoints.clear();
    st.multiPointDrawLabel.clear();
    st.multiPointDrawDone = nullptr;
    st.statusBanner = prompt.empty() ? "请在视口中点击拾取单位标签 (Esc 取消)" : prompt;
}

void StartMultiPointDraw(EditorState& st, const std::string& label, std::function<void(const std::vector<Vec2>&)> onDone) {
    st.pickRequest.reset();
    st.multiPointDrawActive = true;
    st.multiPointDrawPoints.clear();
    st.multiPointDrawLabel = label;
    st.multiPointDrawDone = std::move(onDone);
    st.statusBanner = label.empty() ? "请在视口中依次点击绘制多点路径 (Enter 完成 / Esc 取消)" : (label + " (Enter 完成 / Esc 取消)");
}

void CancelViewportInteractionModes(EditorState& st) {
    st.pickRequest.reset();
    st.multiPointDrawActive = false;
    st.multiPointDrawPoints.clear();
    st.multiPointDrawLabel.clear();
    st.multiPointDrawDone = nullptr;
    st.regionDragging = false;
    st.boundsDragTarget = 0;
    st.activeGizmoAxis = 0;
}

Vec2 EditorState::applyGridSnap(Vec2 p) const noexcept {
    if (!snapGridEnabled || snapGridSize <= 0.01f) return p;
    float s = snapGridSize;
    return {std::round(p.x / s) * s, std::round(p.y / s) * s};
}

float EditorState::applyAngleSnap(float rad) const noexcept {
    if (!snapAngleEnabled || snapAngleStepDeg <= 0.5f) return rad;
    float step = snapAngleStepDeg * kDegToRad;
    return std::round(rad / step) * step;
}

float EditorState::nextRandomFloat(float lo, float hi) noexcept {
    uint32_t x = doodadRngState;
    x ^= x << 13u;
    x ^= x >> 17u;
    x ^= x << 5u;
    doodadRngState = x ? x : 0x6C078965u;
    float u = static_cast<float>(doodadRngState & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    return lo + (hi - lo) * u;
}

void EditorState::clearSelection() {
    selectedPlacedUnitIdx = -1;
    selectedDoodadIdx = -1;
    selectedInteractableIdx = -1;
    selectedUnits.clear();
    selectedDoodads.clear();
    selectedInteractables.clear();
    selectedRegions.clear();
    selectedRegionIdx = -1;
    selectedCameras.clear();
    selectedCameraIdx = -1;
    selectedItemIdx = -1;
    selectedItems.clear();
}

void EditorState::reloadImportedTerrainTextures() {
    for (const auto& ia : project.importedAssets) {
        std::string vp = ia.virtualPath;
        std::replace(vp.begin(), vp.end(), '\\', '/');
        static constexpr std::string_view kPrefix = "textures/terrain/";
        if (!vp.starts_with(kPrefix) || !vp.ends_with(".png")) continue;
        std::string key = vp.substr(kPrefix.size());
        key.resize(key.size() - 4);
        bool normal = false;
        if (key.ends_with("_normal")) {
            key.resize(key.size() - 7);
            normal = true;
        }
        if (key.empty()) continue;
        std::ifstream f(ia.hostPath, std::ios::binary);
        if (!f) continue;
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (!bytes.empty()) renderer.addTerrainTextureOverride(key, bytes, normal);
    }
}

void EditorState::selectSingleUnit(int idx) {
    clearSelection();
    if (idx >= 0 && idx < static_cast<int>(project.terrain.unitPlacements().size())) {
        selectedPlacedUnitIdx = idx;
        selectedUnits.insert(idx);
    }
}

void EditorState::selectSingleDoodad(int idx) {
    clearSelection();
    if (idx >= 0 && idx < static_cast<int>(project.terrain.doodads().size())) {
        selectedDoodadIdx = idx;
        selectedDoodads.insert(idx);
    }
}

void EditorState::selectSingleInteractable(int idx) {
    clearSelection();
    if (idx >= 0 && idx < static_cast<int>(project.interactables.size())) {
        selectedInteractableIdx = idx;
        selectedInteractables.insert(idx);
    }
}

void EditorState::selectSingleItem(int idx) {
    clearSelection();
    if (idx >= 0 && idx < static_cast<int>(project.terrain.items().size())) {
        selectedItemIdx = idx;
        selectedItems.insert(idx);
    }
}

void EditorState::selectSingleRegion(int idx, bool additive) {
    if (idx < 0 || idx >= static_cast<int>(project.terrain.regions().size())) {
        if (!additive) clearSelection();
        return;
    }
    if (additive) {
        if (selectedRegions.contains(idx)) {
            selectedRegions.erase(idx);
        } else {
            selectedRegions.insert(idx);
        }
        if (selectedRegions.empty()) selectedRegionIdx = -1;
        else if (selectedRegions.contains(idx)) selectedRegionIdx = idx;
        else selectedRegionIdx = *selectedRegions.rbegin();
    } else {
        clearSelection();
        selectedRegionIdx = idx;
        selectedRegions.insert(idx);
    }
}

void EditorState::selectSingleCamera(int idx, bool additive) {
    if (idx < 0 || idx >= static_cast<int>(project.terrain.cameraPresets().size())) {
        if (!additive) clearSelection();
        return;
    }
    if (additive) {
        if (selectedCameras.contains(idx)) {
            selectedCameras.erase(idx);
        } else {
            selectedCameras.insert(idx);
        }
        if (selectedCameras.empty()) selectedCameraIdx = -1;
        else if (selectedCameras.contains(idx)) selectedCameraIdx = idx;
        else selectedCameraIdx = *selectedCameras.rbegin();
    } else {
        clearSelection();
        selectedCameraIdx = idx;
        selectedCameras.insert(idx);
    }
}

InteractableDef EditorState::buildDestructibleFromProto(std::string_view protoId, Vec2 worldPos) const {
    std::string pid(protoId);
    InteractableDef inter;
    // Unique instance id: size()+1 repeats after a deletion and would make trigger/quest references ambiguous.
    for (int suffix = static_cast<int>(project.interactables.size()) + 1;; ++suffix) {
        std::string candidate = "dest." + std::to_string(suffix) + "." + pid;
        bool taken = false;
        for (const auto& e : project.interactables) {
            if (e.id == candidate) { taken = true; break; }
        }
        if (!taken) { inter.id = std::move(candidate); break; }
    }
    inter.pos = worldPos;
    inter.destructibleProtoId = pid;
    inter.destroyed = false;
    inter.active = true;

    auto resolveStr = [&](const char* key, const char* def) -> std::string {
        auto v = project.objectDb.resolveField(pid, key);
        return std::get_if<std::string>(&v) ? *std::get_if<std::string>(&v) : std::string(def);
    };
    auto resolveFloat = [&](const char* key, float def) -> float {
        auto v = project.objectDb.resolveField(pid, key);
        if (auto* d = std::get_if<double>(&v)) return static_cast<float>(*d);
        if (auto* i = std::get_if<int64_t>(&v)) return static_cast<float>(*i);
        return def;
    };
    auto resolveInt = [&](const char* key, int32_t def) -> int32_t {
        auto v = project.objectDb.resolveField(pid, key);
        if (auto* i = std::get_if<int64_t>(&v)) return static_cast<int32_t>(*i);
        if (auto* d = std::get_if<double>(&v)) return static_cast<int32_t>(*d);
        return def;
    };
    auto resolveBool = [&](const char* key, bool def) -> bool {
        auto v = project.objectDb.resolveField(pid, key);
        return std::get_if<bool>(&v) ? *std::get_if<bool>(&v) : def;
    };

    std::string nameKey = resolveStr("name_key", "str.destructible.default");
    inter.name = project.objectDb.stringTable().lookup(nameKey);
    inter.maxHp = std::max(1.0f, resolveFloat("max_hp", 200.0f));
    inter.hp = inter.maxHp;
    inter.armor = std::max(0.0f, resolveFloat("armor", 2.0f));
    inter.radius = std::max(0.35f, resolveFloat("collision_radius", 1.2f));
    inter.blocksPath = resolveBool("blocks_path", true);
    inter.blocksSight = resolveBool("blocks_sight", false);
    inter.lumberYield = std::max(0, resolveInt("lumber_yield", 0));
    inter.lootTableId = resolveStr("loot_table", "");
    inter.explosionRadius = std::max(0.0f, resolveFloat("explosion_radius", 0.0f));
    inter.explosionDamage = std::max(0.0f, resolveFloat("explosion_damage", 0.0f));
    inter.sfxHit = resolveStr("sfx_hit", "sound.base.hit");
    inter.sfxDeath = resolveStr("sfx_death", "sound.base.death");
    inter.kind = (!inter.lootTableId.empty() || inter.lumberYield > 0)
                 ? InteractableKind::DestructibleChest
                 : InteractableKind::DestructibleGate;
    return inter;
}

void EditorState::placeDestructibleAt(std::string_view protoId, Vec2 worldPos, const std::string& cmdLabel) {
    Vec2 snapped = applyGridSnap(worldPos);
    InteractableDef inter = buildDestructibleFromProto(protoId, snapped);
    auto before = project.interactables;
    auto after = before;
    after.push_back(inter);
    int newIdx = static_cast<int>(after.size()) - 1;
    cmdStack.execute(std::make_unique<LambdaEditorCommand>(
        cmdLabel,
        [this, after, newIdx]() {
            project.interactables = after;
            selectSingleInteractable(newIdx);
            projectDirty = true;
        },
        [this, before]() {
            project.interactables = before;
            clearSelection();
            projectDirty = true;
        }
    ));
    statusBanner = std::format("已摆放可破坏物: {} ({}) @ ({:.1f}, {:.1f})",
                               inter.name, inter.destructibleProtoId, inter.pos.x, inter.pos.y);
}

Vec2 EditorState::selectionCenterWorld() const {
    Vec2 sum{0.0f, 0.0f};
    int count = 0;
    const auto& units = project.terrain.unitPlacements();
    for (int idx : selectedUnits) {
        if (idx >= 0 && idx < static_cast<int>(units.size())) {
            sum.x += units[static_cast<std::size_t>(idx)].x;
            sum.y += units[static_cast<std::size_t>(idx)].y;
            ++count;
        }
    }
    const auto& doods = project.terrain.doodads();
    for (int idx : selectedDoodads) {
        if (idx >= 0 && idx < static_cast<int>(doods.size())) {
            sum.x += doods[static_cast<std::size_t>(idx)].x;
            sum.y += doods[static_cast<std::size_t>(idx)].y;
            ++count;
        }
    }
    auto addInteractable = [&](int idx) {
        if (idx >= 0 && idx < static_cast<int>(project.interactables.size())) {
            sum.x += project.interactables[static_cast<std::size_t>(idx)].pos.x;
            sum.y += project.interactables[static_cast<std::size_t>(idx)].pos.y;
            ++count;
        }
    };
    if (!selectedInteractables.empty()) {
        for (int idx : selectedInteractables) addInteractable(idx);
    } else {
        addInteractable(selectedInteractableIdx);
    }
    const auto& items = project.terrain.items();
    auto addItem = [&](int idx) {
        if (idx >= 0 && idx < static_cast<int>(items.size())) {
            sum.x += items[static_cast<std::size_t>(idx)].x;
            sum.y += items[static_cast<std::size_t>(idx)].y;
            ++count;
        }
    };
    if (!selectedItems.empty()) {
        for (int idx : selectedItems) addItem(idx);
    } else {
        addItem(selectedItemIdx);
    }
    const auto& regions = project.terrain.regions();
    auto addRegion = [&](int idx) {
        if (idx >= 0 && idx < static_cast<int>(regions.size())) {
            Vec2 rc = regions[static_cast<std::size_t>(idx)].bounds.center();
            sum.x += rc.x;
            sum.y += rc.y;
            ++count;
        }
    };
    if (!selectedRegions.empty()) {
        for (int idx : selectedRegions) addRegion(idx);
    } else {
        addRegion(selectedRegionIdx);
    }
    const auto& cams = project.terrain.cameraPresets();
    auto addCam = [&](int idx) {
        if (idx >= 0 && idx < static_cast<int>(cams.size())) {
            sum.x += cams[static_cast<std::size_t>(idx)].target.x;
            sum.y += cams[static_cast<std::size_t>(idx)].target.z;
            ++count;
        }
    };
    if (!selectedCameras.empty()) {
        for (int idx : selectedCameras) addCam(idx);
    } else {
        addCam(selectedCameraIdx);
    }
    if (count > 0) return {sum.x / count, sum.y / count};
    return {project.terrain.worldWidth() * 0.5f, project.terrain.worldHeight() * 0.5f};
}

void EditorState::focusCameraOnWorld(Vec2 worldPos, float targetDist) {
    constexpr float kRadToDeg = 180.0f / 3.14159265358979323846f;
    CameraPreset cp;
    cp.target = {worldPos.x, project.terrain.sampleHeight(worldPos.x, worldPos.y), worldPos.y};
    cp.distance = std::clamp(targetDist, 8.0f, 70.0f);
    cp.yaw = camera.yawRad;
    cp.pitch = camera.pitchRad;
    cp.transitionSec = 0.35f;
    cp.fovDeg = std::clamp(camera.fovRad * kRadToDeg, 20.0f, 100.0f);
    cp.rollDeg = std::clamp(camera.rollRad * kRadToDeg, -45.0f, 45.0f);
    cp.nearZ = std::clamp(camera.nearZ, 0.05f, 5.0f);
    cp.farZ = std::max(cp.nearZ + 10.0f, std::clamp(camera.farZ, 50.0f, 2000.0f));
    smoothJumpToCamera(cp);
}

void EditorState::focusCameraOnSelection() {
    if (pieRunning && pieSim && !pieSelectedUnits.empty()) {
        if (auto iv = pieSim->inspectUnit(*pieSelectedUnits.begin())) {
            focusCameraOnWorld(iv->pos, 18.0f);
            return;
        }
    }
    if (hasAnySelection()) {
        focusCameraOnWorld(selectionCenterWorld(), 16.0f);
    } else if (selectedRegionIdx >= 0 && selectedRegionIdx < static_cast<int>(project.terrain.regions().size())) {
        focusCameraOnWorld(project.terrain.regions()[static_cast<std::size_t>(selectedRegionIdx)].bounds.center(), 20.0f);
    } else {
        focusCameraOnWorld({project.terrain.worldWidth() * 0.5f, project.terrain.worldHeight() * 0.5f}, 24.0f);
    }
}

void EditorState::setBirdEyeOverview() {
    constexpr float kRadToDeg = 180.0f / 3.14159265358979323846f;
    float span = std::max(project.terrain.worldWidth(), project.terrain.worldHeight());
    CameraPreset cp;
    cp.target = {project.terrain.worldWidth() * 0.5f, 0.0f, project.terrain.worldHeight() * 0.5f};
    cp.distance = std::clamp(span * 1.12f, 24.0f, 85.0f);
    cp.yaw = 0.0f;
    cp.pitch = 1.38f;
    cp.transitionSec = 0.45f;
    cp.fovDeg = std::clamp(camera.fovRad * kRadToDeg, 20.0f, 100.0f);
    cp.rollDeg = std::clamp(camera.rollRad * kRadToDeg, -45.0f, 45.0f);
    cp.nearZ = std::clamp(camera.nearZ, 0.05f, 5.0f);
    cp.farZ = std::max(cp.nearZ + 10.0f, std::clamp(camera.farZ, 50.0f, 2000.0f));
    smoothJumpToCamera(cp);
    statusBanner = "已切换鸟瞰全局视图 (Home)";
}

void EditorState::smoothJumpToCamera(const CameraPreset& cp) {
    const float deg2rad = 3.14159265358979323846f / 180.0f;
    const float targetFov = std::clamp(cp.fovDeg, 20.0f, 100.0f) * deg2rad;
    const float targetRoll = std::clamp(cp.rollDeg, -45.0f, 45.0f) * deg2rad;
    const float targetNear = std::clamp(cp.nearZ, 0.05f, 5.0f);
    const float targetFar = std::max(targetNear + 10.0f, std::clamp(cp.farZ, 50.0f, 2000.0f));
    if (cp.transitionSec <= 0.03f) {
        camera.target = cp.target;
        camera.distance = cp.distance;
        camera.yawRad = cp.yaw;
        camera.pitchRad = cp.pitch;
        camera.fovRad = targetFov;
        camera.rollRad = targetRoll;
        camera.nearZ = targetNear;
        camera.farZ = targetFar;
        camTransitionActive = false;
        return;
    }
    camTransitionActive = true;
    camFromTarget = camera.target;
    camFromDist = camera.distance;
    camFromYaw = camera.yawRad;
    camFromPitch = camera.pitchRad;
    camFromFov = camera.fovRad;
    camFromRoll = camera.rollRad;
    camFromNearZ = camera.nearZ;
    camFromFarZ = camera.farZ;
    camToTarget = cp.target;
    camToDist = cp.distance;
    camToYaw = cp.yaw;
    camToPitch = cp.pitch;
    camToFov = targetFov;
    camToRoll = targetRoll;
    camToNearZ = targetNear;
    camToFarZ = targetFar;
    camTransitionElapsed = 0.0f;
    camTransitionDuration = std::clamp(cp.transitionSec, 0.05f, 5.0f);
}

void EditorState::updateCameraTransition(float dt) {
    if (!camTransitionActive) return;
    camTransitionElapsed += dt;
    float t = std::clamp(camTransitionElapsed / std::max(camTransitionDuration, 0.01f), 0.0f, 1.0f);
    float s = t * t * (3.0f - 2.0f * t); // smoothstep
    camera.target = camFromTarget * (1.0f - s) + camToTarget * s;
    camera.distance = camFromDist + (camToDist - camFromDist) * s;
    camera.yawRad = camFromYaw + (camToYaw - camFromYaw) * s;
    camera.pitchRad = camFromPitch + (camToPitch - camFromPitch) * s;
    camera.fovRad = camFromFov + (camToFov - camFromFov) * s;
    camera.rollRad = camFromRoll + (camToRoll - camFromRoll) * s;
    camera.nearZ = camFromNearZ + (camToNearZ - camFromNearZ) * s;
    camera.farZ = camFromFarZ + (camToFarZ - camFromFarZ) * s;
    if (t >= 1.0f) camTransitionActive = false;
}

void EditorState::copySelection() {
    if (!hasAnySelection()) {
        statusBanner = "当前没有可复制的选中对象；请选中单位、装饰物、交互物、地面物品、区域或镜头预设";
        return;
    }
    clipboardUnits.clear();
    clipboardDoodads.clear();
    clipboardInteractables.clear();
    clipboardItems.clear();
    clipboardRegions.clear();
    clipboardCameras.clear();
    const auto& units = project.terrain.unitPlacements();
    for (int idx : selectedUnits) {
        if (idx >= 0 && idx < static_cast<int>(units.size())) {
            clipboardUnits.push_back(units[static_cast<std::size_t>(idx)]);
        }
    }
    const auto& doods = project.terrain.doodads();
    for (int idx : selectedDoodads) {
        if (idx >= 0 && idx < static_cast<int>(doods.size())) {
            clipboardDoodads.push_back(doods[static_cast<std::size_t>(idx)]);
        }
    }
    auto copyInteractable = [&](int idx) {
        if (idx >= 0 && idx < static_cast<int>(project.interactables.size())) {
            clipboardInteractables.push_back(project.interactables[static_cast<std::size_t>(idx)]);
        }
    };
    if (!selectedInteractables.empty()) {
        for (int idx : selectedInteractables) copyInteractable(idx);
    } else {
        copyInteractable(selectedInteractableIdx);
    }
    const auto& items = project.terrain.items();
    auto copyItem = [&](int idx) {
        if (idx >= 0 && idx < static_cast<int>(items.size())) {
            clipboardItems.push_back(items[static_cast<std::size_t>(idx)]);
        }
    };
    if (!selectedItems.empty()) {
        for (int idx : selectedItems) copyItem(idx);
    } else {
        copyItem(selectedItemIdx);
    }
    const auto& regions = project.terrain.regions();
    auto copyRegion = [&](int idx) {
        if (idx >= 0 && idx < static_cast<int>(regions.size())) {
            clipboardRegions.push_back(regions[static_cast<std::size_t>(idx)]);
        }
    };
    if (!selectedRegions.empty()) {
        for (int idx : selectedRegions) copyRegion(idx);
    } else {
        copyRegion(selectedRegionIdx);
    }
    const auto& cams = project.terrain.cameraPresets();
    auto copyCam = [&](int idx) {
        if (idx >= 0 && idx < static_cast<int>(cams.size())) {
            clipboardCameras.push_back(cams[static_cast<std::size_t>(idx)]);
        }
    };
    if (!selectedCameras.empty()) {
        for (int idx : selectedCameras) copyCam(idx);
    } else {
        copyCam(selectedCameraIdx);
    }
    statusBanner = std::format("已复制 {} 单位 / {} 装饰 / {} 交互物 / {} 物品 / {} 区域 / {} 镜头 (Ctrl+C)",
                               clipboardUnits.size(), clipboardDoodads.size(), clipboardInteractables.size(),
                               clipboardItems.size(), clipboardRegions.size(), clipboardCameras.size());
}

void EditorState::pasteSelection(Vec2 anchorWorld) {
    if (clipboardUnits.empty() && clipboardDoodads.empty() && clipboardInteractables.empty() &&
        clipboardItems.empty() && clipboardRegions.empty() && clipboardCameras.empty()) return;
    Vec2 srcCenter{0.0f, 0.0f};
    int n = 0;
    for (const auto& u : clipboardUnits) { srcCenter.x += u.x; srcCenter.y += u.y; ++n; }
    for (const auto& d : clipboardDoodads) { srcCenter.x += d.x; srcCenter.y += d.y; ++n; }
    for (const auto& in : clipboardInteractables) { srcCenter.x += in.pos.x; srcCenter.y += in.pos.y; ++n; }
    for (const auto& it : clipboardItems) { srcCenter.x += it.x; srcCenter.y += it.y; ++n; }
    for (const auto& r : clipboardRegions) { Vec2 c = r.bounds.center(); srcCenter.x += c.x; srcCenter.y += c.y; ++n; }
    for (const auto& cp : clipboardCameras) { srcCenter.x += cp.target.x; srcCenter.y += cp.target.z; ++n; }
    if (n > 0) { srcCenter.x /= n; srcCenter.y /= n; }

    Vec2 delta = anchorWorld - srcCenter;
    const float mw = project.terrain.worldWidth();
    const float mh = project.terrain.worldHeight();
    // Compute one translation for the whole clipboard group, clamp the group's bounding box once,
    // then apply the same offset to every object so relative spacing is preserved near map edges.
    float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    bool anySource = false;
    auto includeSource = [&](Vec2 p) {
        anySource = true;
        minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
    };
    for (const auto& u : clipboardUnits) includeSource({u.x, u.y});
    for (const auto& d : clipboardDoodads) includeSource({d.x, d.y});
    for (const auto& in : clipboardInteractables) includeSource(in.pos);
    for (const auto& it : clipboardItems) includeSource({it.x, it.y});
    for (const auto& r : clipboardRegions) {
        includeSource({r.bounds.minX, r.bounds.minY});
        includeSource({r.bounds.maxX, r.bounds.maxY});
    }
    for (const auto& cp : clipboardCameras) includeSource({cp.target.x, cp.target.z});
    // Snap the group offset (not each object's absolute position) so relative offsets stay exact.
    delta = applyGridSnap(delta);
    if (anySource) {
        const float margin = 0.5f;
        const float loX = std::min(margin, std::max(margin, (mw - margin)));
        const float hiX = std::max(loX, mw - margin);
        const float loY = std::min(margin, std::max(margin, (mh - margin)));
        const float hiY = std::max(loY, mh - margin);
        if (maxX - minX >= hiX - loX) {
            delta.x = loX - minX;
        } else if (minX + delta.x < loX) {
            delta.x = loX - minX;
        } else if (maxX + delta.x > hiX) {
            delta.x = hiX - maxX;
        }
        if (maxY - minY >= hiY - loY) {
            delta.y = loY - minY;
        } else if (minY + delta.y < loY) {
            delta.y = loY - minY;
        } else if (maxY + delta.y > hiY) {
            delta.y = hiY - maxY;
        }
    }

    std::vector<UnitPlacement> newUnits = clipboardUnits;
    std::vector<DoodadPlacement> newDoods = clipboardDoodads;
    for (auto& u : newUnits) {
        u.x += delta.x; u.y += delta.y;
    }
    for (auto& d : newDoods) {
        d.x += delta.x; d.y += delta.y;
    }

    auto beforeUnits = project.terrain.unitPlacements();
    auto beforeDoods = project.terrain.doodads();
    auto beforeInters = project.interactables;
    auto beforeItems = project.terrain.items();
    auto beforeRegions = project.terrain.regions();
    auto beforeCams = project.terrain.cameraPresets();
    auto afterUnits = beforeUnits;
    auto afterDoods = beforeDoods;
    auto afterInters = beforeInters;
    auto afterItems = beforeItems;
    auto afterRegions = beforeRegions;
    auto afterCams = beforeCams;
    std::set<int> newSelU, newSelD, newSelI, newSelIt, newSelR, newSelCam;
    for (const auto& u : newUnits) {
        newSelU.insert(static_cast<int>(afterUnits.size()));
        afterUnits.push_back(u);
    }
    for (const auto& d : newDoods) {
        newSelD.insert(static_cast<int>(afterDoods.size()));
        afterDoods.push_back(d);
    }
    std::set<std::string> usedIds;
    for (const auto& in : afterInters) usedIds.insert(in.id);
    for (const auto& src : clipboardInteractables) {
        InteractableDef copy = src;
        copy.pos.x += delta.x;
        copy.pos.y += delta.y;
        const std::string base = src.id.empty() ? std::string("interactable") : src.id;
        int suffix = 1;
        std::string candidate;
        do {
            candidate = std::format("{}.copy{}", base, suffix++);
        } while (usedIds.contains(candidate));
        copy.id = candidate;
        usedIds.insert(candidate);
        newSelI.insert(static_cast<int>(afterInters.size()));
        afterInters.push_back(std::move(copy));
    }
    for (const auto& src : clipboardItems) {
        ItemPlacement copy = src;
        copy.x += delta.x;
        copy.y += delta.y;
        newSelIt.insert(static_cast<int>(afterItems.size()));
        afterItems.push_back(std::move(copy));
    }
    std::set<std::string> usedRegionIds;
    for (const auto& r : afterRegions) usedRegionIds.insert(r.id);
    for (const auto& src : clipboardRegions) {
        RegionDef copy = src;
        copy.bounds.minX += delta.x; copy.bounds.maxX += delta.x;
        copy.bounds.minY += delta.y; copy.bounds.maxY += delta.y;
        const std::string base = src.id.empty() ? std::string("region") : src.id;
        int suffix = 1;
        std::string candidate;
        do {
            candidate = std::format("{}.copy{}", base, suffix++);
        } while (usedRegionIds.contains(candidate));
        copy.id = candidate;
        usedRegionIds.insert(candidate);
        copy.name = (src.name.empty() ? base : src.name) + " (副本)";
        newSelR.insert(static_cast<int>(afterRegions.size()));
        afterRegions.push_back(std::move(copy));
    }
    std::set<std::string> usedCamIds;
    for (const auto& cp : afterCams) usedCamIds.insert(cp.id);
    for (const auto& src : clipboardCameras) {
        CameraPreset copy = src;
        copy.target.x += delta.x;
        copy.target.z += delta.y;
        const std::string base = src.id.empty() ? std::string("camera") : src.id;
        int suffix = 1;
        std::string candidate;
        do {
            candidate = std::format("{}.copy{}", base, suffix++);
        } while (usedCamIds.contains(candidate));
        copy.id = candidate;
        usedCamIds.insert(candidate);
        newSelCam.insert(static_cast<int>(afterCams.size()));
        afterCams.push_back(std::move(copy));
    }

    const std::size_t total = newUnits.size() + newDoods.size() + clipboardInteractables.size() +
                              clipboardItems.size() + clipboardRegions.size() + clipboardCameras.size();
    cmdStack.execute(std::make_unique<LambdaEditorCommand>(
        std::format("粘贴 {} 个对象", total),
        [this, afterUnits, afterDoods, afterInters, afterItems, afterRegions, afterCams,
         newSelU, newSelD, newSelI, newSelIt, newSelR, newSelCam]() {
            project.terrain.unitPlacements() = afterUnits;
            project.terrain.doodads() = afterDoods;
            project.interactables = afterInters;
            project.terrain.items() = afterItems;
            project.terrain.regions() = afterRegions;
            project.terrain.cameraPresets() = afterCams;
            project.terrain.rebuildWalkabilityFromCliffs();
            clearSelection();
            selectedUnits = newSelU;
            selectedDoodads = newSelD;
            selectedInteractables = newSelI;
            selectedItems = newSelIt;
            selectedRegions = newSelR;
            selectedCameras = newSelCam;
            selectedPlacedUnitIdx = selectedUnits.empty() ? -1 : *selectedUnits.begin();
            selectedDoodadIdx = selectedDoodads.empty() ? -1 : *selectedDoodads.begin();
            selectedInteractableIdx = selectedInteractables.empty() ? -1 : *selectedInteractables.begin();
            selectedItemIdx = selectedItems.empty() ? -1 : *selectedItems.begin();
            selectedRegionIdx = selectedRegions.empty() ? -1 : *selectedRegions.begin();
            selectedCameraIdx = selectedCameras.empty() ? -1 : *selectedCameras.begin();
            projectDirty = true;
        },
        [this, beforeUnits, beforeDoods, beforeInters, beforeItems, beforeRegions, beforeCams]() {
            project.terrain.unitPlacements() = beforeUnits;
            project.terrain.doodads() = beforeDoods;
            project.interactables = beforeInters;
            project.terrain.items() = beforeItems;
            project.terrain.regions() = beforeRegions;
            project.terrain.cameraPresets() = beforeCams;
            project.terrain.rebuildWalkabilityFromCliffs();
            clearSelection();
            projectDirty = true;
        }
    ));
    statusBanner = std::format("已粘贴 {} 单位 / {} 装饰 / {} 交互物 / {} 物品 / {} 区域 / {} 镜头 (Ctrl+V)",
                               newUnits.size(), newDoods.size(), clipboardInteractables.size(),
                               clipboardItems.size(), clipboardRegions.size(), clipboardCameras.size());
}

void EditorState::duplicateSelection() {
    if (!hasAnySelection()) return;
    // Duplicate must not clobber the user's clipboard: snapshot it, copy the selection, paste, then restore.
    auto savedUnits = clipboardUnits;
    auto savedDoodads = clipboardDoodads;
    auto savedInteractables = clipboardInteractables;
    auto savedItems = clipboardItems;
    auto savedRegions = clipboardRegions;
    auto savedCameras = clipboardCameras;
    copySelection();
    Vec2 c = selectionCenterWorld();
    pasteSelection({c.x + std::max(1.0f, snapGridSize), c.y + std::max(1.0f, snapGridSize)});
    clipboardUnits = std::move(savedUnits);
    clipboardDoodads = std::move(savedDoodads);
    clipboardInteractables = std::move(savedInteractables);
    clipboardItems = std::move(savedItems);
    clipboardRegions = std::move(savedRegions);
    clipboardCameras = std::move(savedCameras);
}

void EditorState::deleteSelection() {
    if (!hasAnySelection()) return;
    std::set<int> interIdxs = selectedInteractables;
    if (interIdxs.empty() && selectedInteractableIdx >= 0 &&
        selectedInteractableIdx < static_cast<int>(project.interactables.size())) {
        interIdxs.insert(selectedInteractableIdx);
    }
    std::set<int> itemIdxs = selectedItems;
    if (selectedItemIdx >= 0 && selectedItemIdx < static_cast<int>(project.terrain.items().size())) {
        itemIdxs.insert(selectedItemIdx);
    }
    std::set<int> regionIdxs = selectedRegions;
    if (regionIdxs.empty() && selectedRegionIdx >= 0 &&
        selectedRegionIdx < static_cast<int>(project.terrain.regions().size())) {
        regionIdxs.insert(selectedRegionIdx);
    }
    std::set<int> camIdxs = selectedCameras;
    if (camIdxs.empty() && selectedCameraIdx >= 0 &&
        selectedCameraIdx < static_cast<int>(project.terrain.cameraPresets().size())) {
        camIdxs.insert(selectedCameraIdx);
    }

    auto beforeUnits = project.terrain.unitPlacements();
    auto beforeDoods = project.terrain.doodads();
    auto beforeInters = project.interactables;
    auto beforeItems = project.terrain.items();
    auto beforeRegions = project.terrain.regions();
    auto beforeCams = project.terrain.cameraPresets();
    auto beforeBgmZones = project.bgmZones;
    auto afterUnits = beforeUnits;
    auto afterDoods = beforeDoods;
    auto afterInters = beforeInters;
    auto afterItems = beforeItems;
    auto afterRegions = beforeRegions;
    auto afterCams = beforeCams;
    auto afterBgmZones = beforeBgmZones;

    for (auto it = selectedUnits.rbegin(); it != selectedUnits.rend(); ++it) {
        if (*it >= 0 && *it < static_cast<int>(afterUnits.size())) {
            afterUnits.erase(afterUnits.begin() + *it);
        }
    }
    for (auto it = selectedDoodads.rbegin(); it != selectedDoodads.rend(); ++it) {
        if (*it >= 0 && *it < static_cast<int>(afterDoods.size())) {
            afterDoods.erase(afterDoods.begin() + *it);
        }
    }
    for (auto it = interIdxs.rbegin(); it != interIdxs.rend(); ++it) {
        if (*it >= 0 && *it < static_cast<int>(afterInters.size())) {
            afterInters.erase(afterInters.begin() + *it);
        }
    }
    for (auto it = itemIdxs.rbegin(); it != itemIdxs.rend(); ++it) {
        if (*it >= 0 && *it < static_cast<int>(afterItems.size())) {
            afterItems.erase(afterItems.begin() + *it);
        }
    }
    std::set<std::string> removedRegionIds;
    for (auto it = regionIdxs.rbegin(); it != regionIdxs.rend(); ++it) {
        if (*it >= 0 && *it < static_cast<int>(afterRegions.size())) {
            removedRegionIds.insert(afterRegions[static_cast<std::size_t>(*it)].id);
            afterRegions.erase(afterRegions.begin() + *it);
        }
    }
    if (!removedRegionIds.empty()) {
        std::erase_if(afterBgmZones, [&](const BgmZoneDef& bz) {
            return removedRegionIds.contains(bz.regionId);
        });
    }
    for (auto it = camIdxs.rbegin(); it != camIdxs.rend(); ++it) {
        if (*it >= 0 && *it < static_cast<int>(afterCams.size())) {
            afterCams.erase(afterCams.begin() + *it);
        }
    }

    const std::size_t removedUnits = beforeUnits.size() - afterUnits.size();
    const std::size_t removedDoods = beforeDoods.size() - afterDoods.size();
    const std::size_t removedInters = beforeInters.size() - afterInters.size();
    const std::size_t removedItems = beforeItems.size() - afterItems.size();
    const std::size_t removedRegions = beforeRegions.size() - afterRegions.size();
    const std::size_t removedCams = beforeCams.size() - afterCams.size();
    const std::size_t removedCount = removedUnits + removedDoods + removedInters + removedItems + removedRegions + removedCams;
    if (removedCount == 0) return;

    cmdStack.execute(std::make_unique<LambdaEditorCommand>(
        std::format("删除 {} 个场景对象", removedCount),
        [this, afterUnits, afterDoods, afterInters, afterItems, afterRegions, afterCams, afterBgmZones]() {
            project.terrain.unitPlacements() = afterUnits;
            project.terrain.doodads() = afterDoods;
            project.interactables = afterInters;
            project.terrain.items() = afterItems;
            project.terrain.regions() = afterRegions;
            project.terrain.cameraPresets() = afterCams;
            project.bgmZones = afterBgmZones;
            project.terrain.rebuildWalkabilityFromCliffs();
            clearSelection();
            projectDirty = true;
        },
        [this, beforeUnits, beforeDoods, beforeInters, beforeItems, beforeRegions, beforeCams, beforeBgmZones]() {
            project.terrain.unitPlacements() = beforeUnits;
            project.terrain.doodads() = beforeDoods;
            project.interactables = beforeInters;
            project.terrain.items() = beforeItems;
            project.terrain.regions() = beforeRegions;
            project.terrain.cameraPresets() = beforeCams;
            project.bgmZones = beforeBgmZones;
            project.terrain.rebuildWalkabilityFromCliffs();
            clearSelection();
            projectDirty = true;
        }
    ));
    statusBanner = std::format("已删除 {} 个对象 ({} 单位 / {} 装饰 / {} 交互物 / {} 物品 / {} 区域 / {} 镜头)",
                               removedCount, removedUnits, removedDoods, removedInters,
                               removedItems, removedRegions, removedCams);
}

void EditorState::alignSelection(int mode) {
    if (!hasAnySelection()) return;
    auto beforeUnits = project.terrain.unitPlacements();
    auto beforeDoods = project.terrain.doodads();
    auto beforeInters = project.interactables;
    auto beforeItems = project.terrain.items();
    auto beforeRegions = project.terrain.regions();
    auto afterUnits = beforeUnits;
    auto afterDoods = beforeDoods;
    auto afterInters = beforeInters;
    auto afterItems = beforeItems;
    auto afterRegions = beforeRegions;
    auto validInter = [&](int idx) { return idx >= 0 && idx < static_cast<int>(afterInters.size()); };
    auto validItem = [&](int idx) { return idx >= 0 && idx < static_cast<int>(afterItems.size()); };
    auto validRegion = [&](int idx) { return idx >= 0 && idx < static_cast<int>(afterRegions.size()); };
    std::set<int> itemIdxs = selectedItems;
    if (selectedItemIdx >= 0 && selectedItemIdx < static_cast<int>(afterItems.size())) itemIdxs.insert(selectedItemIdx);
    std::set<int> regionIdxs = selectedRegions;
    if (selectedRegionIdx >= 0 && selectedRegionIdx < static_cast<int>(afterRegions.size())) regionIdxs.insert(selectedRegionIdx);
    auto shiftRegion = [&](int idx, Vec2 d) {
        auto& r = afterRegions[static_cast<std::size_t>(idx)];
        r.bounds.minX += d.x; r.bounds.maxX += d.x;
        r.bounds.minY += d.y; r.bounds.maxY += d.y;
    };

    Vec2 c = selectionCenterWorld();
    if (mode == 0) { // Align X
        for (int idx : selectedUnits) if (idx >= 0 && idx < static_cast<int>(afterUnits.size())) afterUnits[static_cast<std::size_t>(idx)].x = c.x;
        for (int idx : selectedDoodads) if (idx >= 0 && idx < static_cast<int>(afterDoods.size())) afterDoods[static_cast<std::size_t>(idx)].x = c.x;
        for (int idx : selectedInteractables) if (validInter(idx)) afterInters[static_cast<std::size_t>(idx)].pos.x = c.x;
        for (int idx : itemIdxs) if (validItem(idx)) afterItems[static_cast<std::size_t>(idx)].x = c.x;
        for (int idx : regionIdxs) if (validRegion(idx)) shiftRegion(idx, {c.x - afterRegions[static_cast<std::size_t>(idx)].bounds.center().x, 0.0f});
    } else if (mode == 1) { // Align Y (world Z)
        for (int idx : selectedUnits) if (idx >= 0 && idx < static_cast<int>(afterUnits.size())) afterUnits[static_cast<std::size_t>(idx)].y = c.y;
        for (int idx : selectedDoodads) if (idx >= 0 && idx < static_cast<int>(afterDoods.size())) afterDoods[static_cast<std::size_t>(idx)].y = c.y;
        for (int idx : selectedInteractables) if (validInter(idx)) afterInters[static_cast<std::size_t>(idx)].pos.y = c.y;
        for (int idx : itemIdxs) if (validItem(idx)) afterItems[static_cast<std::size_t>(idx)].y = c.y;
        for (int idx : regionIdxs) if (validRegion(idx)) shiftRegion(idx, {0.0f, c.y - afterRegions[static_cast<std::size_t>(idx)].bounds.center().y});
    } else if (mode == 2) { // Snap all to grid
        float s = std::max(0.25f, snapGridSize);
        for (int idx : selectedUnits) {
            if (idx >= 0 && idx < static_cast<int>(afterUnits.size())) {
                auto& u = afterUnits[static_cast<std::size_t>(idx)];
                u.x = std::round(u.x / s) * s; u.y = std::round(u.y / s) * s;
            }
        }
        for (int idx : selectedDoodads) {
            if (idx >= 0 && idx < static_cast<int>(afterDoods.size())) {
                auto& d = afterDoods[static_cast<std::size_t>(idx)];
                d.x = std::round(d.x / s) * s; d.y = std::round(d.y / s) * s;
            }
        }
        for (int idx : selectedInteractables) {
            if (validInter(idx)) {
                auto& it = afterInters[static_cast<std::size_t>(idx)];
                it.pos.x = std::round(it.pos.x / s) * s; it.pos.y = std::round(it.pos.y / s) * s;
            }
        }
        for (int idx : itemIdxs) {
            if (validItem(idx)) {
                auto& it = afterItems[static_cast<std::size_t>(idx)];
                it.x = std::round(it.x / s) * s; it.y = std::round(it.y / s) * s;
            }
        }
        for (int idx : regionIdxs) {
            if (validRegion(idx)) {
                Vec2 rc = afterRegions[static_cast<std::size_t>(idx)].bounds.center();
                Vec2 target{std::round(rc.x / s) * s, std::round(rc.y / s) * s};
                shiftRegion(idx, target - rc);
            }
        }
    } else if (mode == 3) { // Distribute evenly along X
        struct Ref { int kind; int idx; float x; }; // 0=unit, 1=doodad, 2=interactable, 3=item, 4=region
        std::vector<Ref> refs;
        for (int idx : selectedUnits) if (idx >= 0 && idx < static_cast<int>(afterUnits.size())) refs.push_back({0, idx, afterUnits[static_cast<std::size_t>(idx)].x});
        for (int idx : selectedDoodads) if (idx >= 0 && idx < static_cast<int>(afterDoods.size())) refs.push_back({1, idx, afterDoods[static_cast<std::size_t>(idx)].x});
        for (int idx : selectedInteractables) if (validInter(idx)) refs.push_back({2, idx, afterInters[static_cast<std::size_t>(idx)].pos.x});
        for (int idx : itemIdxs) if (validItem(idx)) refs.push_back({3, idx, afterItems[static_cast<std::size_t>(idx)].x});
        for (int idx : regionIdxs) if (validRegion(idx)) refs.push_back({4, idx, afterRegions[static_cast<std::size_t>(idx)].bounds.center().x});
        if (refs.size() >= 3) {
            std::sort(refs.begin(), refs.end(), [](const Ref& a, const Ref& b) { return a.x < b.x; });
            float x0 = refs.front().x, x1 = refs.back().x;
            for (std::size_t i = 1; i + 1 < refs.size(); ++i) {
                float nx = x0 + (x1 - x0) * (static_cast<float>(i) / static_cast<float>(refs.size() - 1));
                if (refs[i].kind == 0) afterUnits[static_cast<std::size_t>(refs[i].idx)].x = nx;
                else if (refs[i].kind == 1) afterDoods[static_cast<std::size_t>(refs[i].idx)].x = nx;
                else if (refs[i].kind == 2) afterInters[static_cast<std::size_t>(refs[i].idx)].pos.x = nx;
                else if (refs[i].kind == 3) afterItems[static_cast<std::size_t>(refs[i].idx)].x = nx;
                else if (refs[i].kind == 4) shiftRegion(refs[i].idx, {nx - afterRegions[static_cast<std::size_t>(refs[i].idx)].bounds.center().x, 0.0f});
            }
        }
    }

    const char* lbl = (mode == 0) ? "按 X 轴对齐选中对象" : (mode == 1) ? "按 Y 轴对齐选中对象" : (mode == 2) ? "网格吸附选中对象" : "水平均匀分布对象";
    cmdStack.execute(std::make_unique<LambdaEditorCommand>(
        lbl,
        [this, afterUnits, afterDoods, afterInters, afterItems, afterRegions]() {
            project.terrain.unitPlacements() = afterUnits;
            project.terrain.doodads() = afterDoods;
            project.interactables = afterInters;
            project.terrain.items() = afterItems;
            project.terrain.regions() = afterRegions;
            project.terrain.rebuildWalkabilityFromCliffs();
            projectDirty = true;
        },
        [this, beforeUnits, beforeDoods, beforeInters, beforeItems, beforeRegions]() {
            project.terrain.unitPlacements() = beforeUnits;
            project.terrain.doodads() = beforeDoods;
            project.interactables = beforeInters;
            project.terrain.items() = beforeItems;
            project.terrain.regions() = beforeRegions;
            project.terrain.rebuildWalkabilityFromCliffs();
            projectDirty = true;
        }
    ));
    statusBanner = lbl;
}

void EditorState::recompileEcaPreview() {
    auto tr = EcaTranspiler::Transpile(project.triggers, project.apiRegistry, "triggers_gen.lua");
    cachedLuaSource = tr.luaSource;
    cachedSourceMap = std::move(tr.sourceMap);
}

void EditorState::syncBreakpointsToPie() {
    if (!pieSim) return;
    pieSim->scriptVM().clearBreakpoints();
    for (const auto& [tid, nid] : astBreakpoints) {
        pieSim->scriptVM().addAstBreakpoint(tid, nid);
    }
    for (const auto& [file, lines] : lineBreakpoints) {
        for (int32_t ln : lines) {
            std::string cond;
            if (auto cit = lineBpConditions.find(file); cit != lineBpConditions.end()) {
                if (auto lit = cit->second.find(ln); lit != cit->second.end()) cond = lit->second;
            }
            pieSim->scriptVM().addConditionalBreakpoint(file, ln, cond);
        }
    }
}

void EditorState::toggleLineBreakpoint(const std::string& file, int32_t line) {
    auto& s = lineBreakpoints[file];
    if (s.contains(line)) {
        s.erase(line);
        if (auto cit = lineBpConditions.find(file); cit != lineBpConditions.end()) cit->second.erase(line);
    } else {
        s.insert(line);
    }
    syncBreakpointsToPie();
    saveDebugState();
}

void EditorState::setLineBreakpointCondition(const std::string& file, int32_t line, const std::string& cond) {
    lineBreakpoints[file].insert(line);
    if (cond.empty()) {
        if (auto cit = lineBpConditions.find(file); cit != lineBpConditions.end()) cit->second.erase(line);
    } else {
        lineBpConditions[file][line] = cond;
    }
    syncBreakpointsToPie();
    saveDebugState();
}

void EditorState::saveDebugState() const {
    if (projectDir.empty()) return;
    try {
        json j;
        json ast = json::array();
        for (const auto& [tid, nid] : astBreakpoints) ast.push_back({tid, nid});
        j["astBreakpoints"] = std::move(ast);
        json lines = json::object();
        for (const auto& [file, set] : lineBreakpoints) {
            json arr = json::array();
            for (int32_t ln : set) arr.push_back(ln);
            lines[file] = std::move(arr);
        }
        j["lineBreakpoints"] = std::move(lines);
        json conds = json::object();
        for (const auto& [file, m] : lineBpConditions) {
            json o = json::object();
            for (const auto& [ln, c] : m) o[std::to_string(ln)] = c;
            conds[file] = std::move(o);
        }
        j["lineBpConditions"] = std::move(conds);
        j["watchExpressions"] = watchExpressions;
        std::ofstream ofs(projectDir / "editor_debug.json");
        if (ofs) ofs << j.dump(2);
    } catch (...) {}
}

void EditorState::loadDebugState() {
    astBreakpoints.clear();
    lineBreakpoints.clear();
    lineBpConditions.clear();
    if (projectDir.empty()) return;
    try {
        std::ifstream ifs(projectDir / "editor_debug.json");
        if (!ifs) return;
        json j = json::parse(ifs, nullptr, false);
        if (!j.is_object()) return;
        if (j.contains("astBreakpoints") && j["astBreakpoints"].is_array()) {
            for (const auto& e : j["astBreakpoints"]) {
                if (e.is_array() && e.size() == 2 && e[0].is_string() && e[1].is_number_unsigned()) {
                    astBreakpoints.insert({e[0].get<std::string>(), e[1].get<uint32_t>()});
                }
            }
        }
        if (j.contains("lineBreakpoints") && j["lineBreakpoints"].is_object()) {
            for (auto it = j["lineBreakpoints"].begin(); it != j["lineBreakpoints"].end(); ++it) {
                if (!it.value().is_array()) continue;
                for (const auto& ln : it.value()) {
                    if (ln.is_number_integer()) lineBreakpoints[it.key()].insert(ln.get<int32_t>());
                }
            }
        }
        if (j.contains("lineBpConditions") && j["lineBpConditions"].is_object()) {
            for (auto it = j["lineBpConditions"].begin(); it != j["lineBpConditions"].end(); ++it) {
                if (!it.value().is_object()) continue;
                for (auto cit = it.value().begin(); cit != it.value().end(); ++cit) {
                    if (!cit.value().is_string()) continue;
                    try {
                        lineBpConditions[it.key()][std::stoi(cit.key())] = cit.value().get<std::string>();
                    } catch (...) {}
                }
            }
        }
        if (j.contains("watchExpressions") && j["watchExpressions"].is_array()) {
            std::vector<std::string> loaded;
            for (const auto& w : j["watchExpressions"]) {
                if (w.is_string()) loaded.push_back(w.get<std::string>());
            }
            if (!loaded.empty()) watchExpressions = std::move(loaded);
        }
    } catch (...) {}
}

void EditorState::startPie() {
    stopPie();
    pieSim = std::make_unique<SimWorld>();
    TranspileResult tr;
    std::string err;
    if (!MapPacker::BootProjectInMemory(project, *pieSim, &tr, &err)) {
        statusBanner = "试玩启动失败: " + err;
        Logger::Instance().error("编辑器", "{}", statusBanner);
        pieSim.reset();
        return;
    }
    cachedLuaSource = tr.luaSource;
    cachedSourceMap = tr.sourceMap;
    syncBreakpointsToPie();
    // Map rules + balance config are applied by BootProjectInMemory.
    // PIE is always a single-player authoring/debug session: allow cheats even if map disables allow_cheats.
    pieSim->setPieCheatOverride(true);
    renderOpts.enableFogOfWar = project.enableFogOfWar;
    pieSim->startGame();
    pieLastTerrainRev = pieSim->terrainRevision();
    pieLastVisualEventTick = UINT64_MAX;
    pieRunning = true;
    pieManualPause = false;
    pieAccum = 0.0;
    pieSelectedUnits.clear();
    piePendingCastSlot = -1;
    for (EntityHandle h : pieSim->allAliveUnits()) {
        if (pieSim->getUnitProtoId(h) == "unit.base.hero") {
            pieSelectedUnits.insert(h);
            break;
        }
    }
    statusBanner = "编辑器内试玩运行中（30Hz 确定性固定步长）";
    Logger::Instance().info("编辑器", "已启动 Play-In-Editor 试玩会话");
}

void EditorState::restartPie() {
    startPie();
    if (pieRunning) {
        statusBanner = "试玩已重启（已重新加载触发器 / Lua / 数据表）";
        Logger::Instance().info("编辑器", "PIE 热重载重启完成");
    }
}

void EditorState::stopPie() {
    pieRunning = false;
    pieManualPause = false;
    pieLastVisualEventTick = UINT64_MAX;
    pieSim.reset();
    pieSelectedUnits.clear();
    piePendingCastSlot = -1;
    piePendingBuildProto.clear();
    pieShowCharSheet = false;
    pieShowBag = false;
    pieShowTalentTree = false;
    pieShowSpellbook = false;
    pieShowShop = false;
    pieShowEnchanter = false;
    pieShowQuestLog = false;
    pieShowDungeon = false;
    pieShowPvp = false;
    pieShowRts = false;
    pieShowReputation = false;
    pieShowMount = false;
    pieShowGlyph = false;
    statusBanner = "编辑模式";
}

void EditorState::runValidation() {
    validationIssues = project.validate();
    int errs = 0, warns = 0;
    for (const auto& is : validationIssues) {
        if (is.severity == ValidationSeverity::Error) ++errs;
        else if (is.severity == ValidationSeverity::Warning) ++warns;
    }
    statusBanner = std::format("地图校验完成: {} 个错误, {} 个警告, {} 条提示",
                               errs, warns, static_cast<int>(validationIssues.size()) - errs - warns);
}

void EditorState::jumpToValidationIssue(const MapValidationIssue& issue) {
    if (issue.focusPos.x >= 0.0f && issue.focusPos.y >= 0.0f) {
        focusCameraOnWorld(issue.focusPos, 16.0f);
    }
    if (issue.category == "Unit" && issue.targetIndex >= 0) {
        selectSingleUnit(issue.targetIndex);
    } else if (issue.category == "Doodad" && issue.targetIndex >= 0) {
        selectSingleDoodad(issue.targetIndex);
    } else if (issue.category == "Region" && issue.targetIndex >= 0) {
        selectedRegionIdx = issue.targetIndex;
    } else if (issue.category == "ObjectDB" && !issue.targetId.empty()) {
        if (const auto* rec = project.objectDb.find(issue.targetId)) {
            objFilterKind = rec->kind;
            selectedObjId = rec->id;
            ImGui::SetWindowFocus(kWinObjectDB);
        }
    } else if (issue.category == "Trigger" && issue.targetIndex >= 0) {
        selectedTriggerIdx = issue.targetIndex;
        requestedEcaTab = 0;
        ImGui::SetWindowFocus(kWinTrigger);
    } else if (issue.category == "Interactable" && issue.targetIndex >= 0) {
        selectSingleInteractable(issue.targetIndex);
    } else if (issue.category == "CameraPreset" && issue.targetIndex >= 0) {
        selectedCameras.clear();
        selectedCameras.insert(issue.targetIndex);
        selectedCameraIdx = issue.targetIndex;
        if (issue.targetIndex < static_cast<int>(project.terrain.cameraPresets().size())) {
            const auto& cp = project.terrain.cameraPresets()[static_cast<std::size_t>(issue.targetIndex)];
            focusCameraOnWorld({cp.target.x, cp.target.z}, 18.0f);
        }
    } else if (issue.category == "Quest") {
        requestedStoryUiTab = 0;
        ImGui::SetWindowFocus(kWinStoryUi);
    } else if (issue.category == "Dialogue") {
        requestedStoryUiTab = 5;
        ImGui::SetWindowFocus(kWinStoryUi);
    } else if (issue.category == "Cinematic") {
        requestedStoryUiTab = 1;
        ImGui::SetWindowFocus(kWinStoryUi);
    } else if (issue.category == "UI") {
        requestedStoryUiTab = 2;
        ImGui::SetWindowFocus(kWinStoryUi);
    } else if (issue.category == "CreepCamp" || issue.category == "Wave") {
        requestedStoryUiTab = 5;
        ImGui::SetWindowFocus(kWinStoryUi);
    } else if (issue.category == "Player") {
        selectedPlayerSlot = std::max(0, issue.targetIndex);
        ImGui::SetWindowFocus(kWinTools);
    } else if (issue.category == "Map") {
        ImGui::SetWindowFocus(kWinTools);
    } else if (issue.category == "Lua") {
        requestedEcaTab = 2;
        ImGui::SetWindowFocus(kWinTrigger);
    } else if (issue.category == "PvP") {
        requestedStoryUiTab = 8;
        ImGui::SetWindowFocus(kWinStoryUi);
    }
}

void EditorState::requestConfirm(std::string title, std::string msg, std::function<void()> action) {
    confirmTitle = std::move(title);
    confirmMessage = std::move(msg);
    confirmAction = std::move(action);
    showConfirmModal = true;
}

void EditorState::applyProjectLoaded(const std::string& bannerMsg) {
    stopPie();
    clearSelection();
    cmdStack.clear();
    projectDirty = false;
    selectedRegionIdx = -1;
    selectedPlayerSlot = 0;
    resolveAutosaveDir();
    loadDebugState();
    // Reset transient editing / interaction state so stale indices or dangling pointers from the
    // previous project can never be applied to the new one.
    editingExprSlot = nullptr;
    openSlotModal = false;
    openCondBuilderModal = false;
    condBuilderTriggerIdx = -1;
    condBuilderCondIdx = -1;
    triggerClipboard.reset();
    unitEditActive = false;
    doodadEditActive = false;
    envEditActive = false;
    envEditItem = 0;
    interEditActive = false;
    interEditItem = 0;
    unitEditItem = 0;
    doodadEditItem = 0;
    regionPropEditActive = false;
    regionPropEditItem = 0;
    camPresetEditActive = false;
    camPresetEditItem = 0;
    objColorEditActive = false;
    objColorEditKey.clear();
    objColorEditBefore.clear();
    camTransitionActive = false;
    cinematicPreviewActive = false;
    cinematicPreviewTrackId.clear();
    cinematicPreviewTime = 0.0f;
    // Project-scoped UI state that used indices/contents of the previous project must not leak into the new one.
    objMgrInteractablePicks.clear();
    objMgrRegionPicks.clear();
    objMgrCameraPicks.clear();
    if (project.hasCampaign) {
        campaign = project.campaign;
        campaignLoaded = true;
        project.campaign = campaign;
        project.hasCampaign = true;
    } else {
        campaign = CampaignDef{};
        campaignLoaded = false;
        // Autosave or hand-edited projects may carry only campaign.json alongside map.json.
        std::error_code ec;
        if (!projectDir.empty() && std::filesystem::exists(projectDir / "campaign.json", ec)) {
            CampaignDef loadedCamp;
            if (LoadCampaignJson(loadedCamp, projectDir / "campaign.json", nullptr)) {
                campaign = std::move(loadedCamp);
                campaignLoaded = true;
                project.campaign = campaign;
                project.hasCampaign = true;
            }
        }
    }
    draggingPlacedObj = false;
    draggingInteractable = false;
    marqueeActive = false;
    regionHandleDrag = -1;
    regionMoveDrag = false;
    regionDragging = false;
    terrainStrokeActive = false;
    terrainStrokeBefore = TerrainGridSnapshot{};
    doodadBatchStrokeActive = false;
    doodadBatchPlaced.clear();
    rampDragging = false;
    if (project.playerSlots.empty()) project.ensureDefaultPlayerSlots();
    selectedTriggerIdx = project.triggers.triggers.empty() ? -1 : 0;
    resizeMapW = project.terrain.width();
    resizeMapH = project.terrain.height();
    std::memset(mapScriptBuf, 0, sizeof(mapScriptBuf));
    std::strncpy(mapScriptBuf, project.customLua.c_str(), sizeof(mapScriptBuf) - 1);
    renderer.uploadTerrain(project.terrain);
    renderOpts.enableFogOfWar = project.enableFogOfWar;
    applyImportedProjectAssets();
    camera.target = {project.terrain.worldWidth() * 0.5f, 0.0f, project.terrain.worldHeight() * 0.5f};
    camera.distance = std::clamp(std::max(project.terrain.worldWidth(), project.terrain.worldHeight()) * 0.65f, 18.0f, 45.0f);
    recompileEcaPreview();
    runValidation();
    statusBanner = bannerMsg;
}

void EditorState::applyImportedProjectAssets() {
    for (const auto& ia : project.importedAssets) {
        if (!std::filesystem::exists(ia.hostPath)) continue;
        ImportExternalAsset(*this, ia.hostPath, false);
    }
    reloadImportedTerrainTextures();
}

void EditorState::loadRecentProjects() {
    recentProjectDirs.clear();
    std::ifstream ifs("world_editor_recent.json");
    if (!ifs) return;
    try {
        json j = json::parse(ifs);
        if (j.contains("recent") && j["recent"].is_array()) {
            for (const auto& item : j["recent"]) {
                std::filesystem::path p(item.get<std::string>());
                if (std::filesystem::exists(p / "map.json")) recentProjectDirs.push_back(p);
            }
        }
    } catch (...) {}
}

void EditorState::saveRecentProjects() const {
    json j;
    json arr = json::array();
    for (const auto& p : recentProjectDirs) arr.push_back(p.string());
    j["recent"] = std::move(arr);
    std::ofstream ofs("world_editor_recent.json");
    if (ofs) ofs << j.dump(2);
}

void EditorState::recordRecentProject(const std::filesystem::path& dir) {
    auto norm = std::filesystem::weakly_canonical(dir);
    recentProjectDirs.erase(
        std::remove_if(recentProjectDirs.begin(), recentProjectDirs.end(),
                       [&](const auto& p) { return std::filesystem::weakly_canonical(p) == norm; }),
        recentProjectDirs.end());
    recentProjectDirs.insert(recentProjectDirs.begin(), dir);
    if (recentProjectDirs.size() > 8) recentProjectDirs.resize(8);
    saveRecentProjects();
}

void EditorState::onProjectSaved() {
    projectDirty = false;
    if (recoveryBackupPending) {
        // Keep the recovery backup until the restored project has been saved successfully once.
        std::error_code ec;
        std::filesystem::remove_all(autosaveDir, ec);
        recoveryBackupPending = false;
    }
}

void EditorState::performAutosave() {
    if (autosaveDir.empty()) return;
    std::string err;
    if (saveProjectTo(autosaveDir, &err, true)) {
        lastAutosaveTimeStr = CurrentTimeHm();
        lastAutosaveFailed = false;
        autosaveErrorMsg.clear();
        // Remember which project this backup belongs to so crash recovery can restore the right origin.
        try {
            json origin;
            origin["projectDir"] = projectDir.string();
            origin["exportWmapPath"] = exportWmapPath.string();
            origin["projectName"] = project.name;
            std::ofstream ofs(autosaveDir / "autosave_origin.txt");
            if (ofs) ofs << origin.dump(2);
        } catch (...) {}
        Logger::Instance().info("自动保存", "已自动备份工程至 {}", autosaveDir.string());
    } else {
        lastAutosaveFailed = true;
        autosaveErrorMsg = err;
        statusBanner = "自动保存失败: " + err;
        Logger::Instance().error("自动保存", "自动备份失败: {}", err);
    }
}

bool EditorState::saveProjectTo(const std::filesystem::path& dir, std::string* outError, bool asAutosave) {
    std::filesystem::path targetDir = dir.empty() ? projectDir : dir;
    if (targetDir.empty()) {
        if (outError) *outError = "未设置工程目录，请使用另存为工程目录";
        return false;
    }
    // Embed the editor's authoritative CampaignDef so MapProject::saveToDirectory also writes campaign.json
    // and persists campaign metadata inside map.json for loadFromDirectory to restore.
    const CampaignDef savedCampaignBackup = project.campaign;
    const bool savedHasCampaignBackup = project.hasCampaign;
    project.campaign = campaign;
    project.hasCampaign = (campaignLoaded || !campaign.maps.empty() || savedHasCampaignBackup);
    bool ok = project.saveToDirectory(targetDir, outError);
    if (ok && project.hasCampaign) {
        std::string campErr;
        if (!SaveCampaignJson(campaign, targetDir / "campaign.json", &campErr)) {
            if (outError) *outError = campErr.empty() ? "写入 campaign.json 失败" : campErr;
            ok = false;
        }
    }
    // Restore the MapProject's prior embedded campaign flag so autosave (asAutosave=true) never dirties or
    // mutates project metadata semantics beyond the backup files it writes.
    if (asAutosave) {
        project.campaign = savedCampaignBackup;
        project.hasCampaign = savedHasCampaignBackup;
    }
    if (ok && !asAutosave) {
        onProjectSaved();
    }
    return ok;
}

void EditorState::checkCrashRecovery() {
    auto hasMap = [](const std::filesystem::path& d) { return std::filesystem::exists(d / "map.json"); };
    if (!autosaveDir.empty() && hasMap(autosaveDir)) {
        showCrashRecoveryModal = true;
        return;
    }
    if (autosaveBaseDir.empty()) return;
    std::error_code ec;
    std::filesystem::path best;
    std::filesystem::file_time_type bestTime{};
    for (const auto& entry : std::filesystem::directory_iterator(autosaveBaseDir, ec)) {
        if (!entry.is_directory(ec)) continue;
        if (!hasMap(entry.path())) continue;
        auto t = std::filesystem::last_write_time(entry.path() / "map.json", ec);
        if (best.empty() || t > bestTime) { best = entry.path(); bestTime = t; }
    }
    if (!best.empty()) {
        autosaveDir = best;
        showCrashRecoveryModal = true;
    }
}

void EditorState::resolveAutosaveDir() {
    if (autosaveBaseDir.empty()) return;
    std::string key = projectDir.filename().string();
    if (key.empty()) key = "default";
    std::string safe;
    for (char c : key) {
        safe += (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') ? c : '_';
    }
    const std::size_t h = std::hash<std::string>{}(projectDir.lexically_normal().string());
    autosaveDir = autosaveBaseDir / (safe + "_" + std::to_string(h % 1000000));
}

ImGuiKey EditorState::boundKey(const char* action, ImGuiKey def) const {
    if (auto it = keyBindings.find(action); it != keyBindings.end()) return static_cast<ImGuiKey>(it->second);
    return def;
}

void EditorState::setBoundKey(const char* action, int key) {
    keyBindings[action] = key;
    saveKeyBindings();
}

void EditorState::saveKeyBindings() const {
    try {
        json j = json::object();
        for (const auto& [k, v] : keyBindings) j[k] = v;
        std::ofstream ofs("world_editor_keys.json");
        if (ofs) ofs << j.dump(2);
    } catch (...) {}
}

void EditorState::loadKeyBindings() {
    try {
        std::ifstream ifs("world_editor_keys.json");
        if (!ifs) return;
        json j = json::parse(ifs, nullptr, false);
        if (!j.is_object()) return;
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (it.value().is_number_integer()) keyBindings[it.key()] = it.value().get<int>();
        }
    } catch (...) {}
}

void EditorState::applyTheme(int idx) {
    themeIdx = std::clamp(idx, 0, 2);
    ImGuiStyle& style = ImGui::GetStyle();
    if (themeIdx == 2) {
        ImGui::StyleColorsLight();
    } else {
        ImGui::StyleColorsDark();
    }
    style.WindowPadding = ImVec2(10, 8);
    style.FramePadding = ImVec2(7, 4);
    style.ItemSpacing = ImVec2(7, 5);
    style.WindowRounding = 5.0f;
    style.FrameRounding = 4.0f;
    style.TabRounding = 4.0f;
    style.ScrollbarRounding = 6.0f;
    style.DockingSeparatorSize = 3.0f;

    ImVec4* c = style.Colors;
    if (themeIdx == 0) { // 深空暗蓝
        c[ImGuiCol_WindowBg]         = ImVec4(0.10f, 0.11f, 0.14f, 1.00f);
        c[ImGuiCol_ChildBg]          = ImVec4(0.08f, 0.09f, 0.12f, 1.00f);
        c[ImGuiCol_TitleBg]          = ImVec4(0.07f, 0.08f, 0.11f, 1.00f);
        c[ImGuiCol_TitleBgActive]    = ImVec4(0.13f, 0.18f, 0.27f, 1.00f);
        c[ImGuiCol_Tab]              = ImVec4(0.13f, 0.15f, 0.20f, 1.00f);
        c[ImGuiCol_TabActive]        = ImVec4(0.20f, 0.36f, 0.58f, 1.00f);
        c[ImGuiCol_TabHovered]       = ImVec4(0.26f, 0.46f, 0.72f, 1.00f);
        c[ImGuiCol_Button]           = ImVec4(0.18f, 0.25f, 0.36f, 1.00f);
        c[ImGuiCol_ButtonHovered]    = ImVec4(0.25f, 0.38f, 0.56f, 1.00f);
        c[ImGuiCol_ButtonActive]     = ImVec4(0.16f, 0.45f, 0.75f, 1.00f);
        c[ImGuiCol_Header]           = ImVec4(0.18f, 0.30f, 0.46f, 0.75f);
        c[ImGuiCol_HeaderHovered]    = ImVec4(0.24f, 0.40f, 0.62f, 0.85f);
    } else if (themeIdx == 1) { // 艾泽拉斯金蓝 (Warcraft 风格)
        c[ImGuiCol_WindowBg]         = ImVec4(0.09f, 0.10f, 0.13f, 1.00f);
        c[ImGuiCol_ChildBg]          = ImVec4(0.07f, 0.08f, 0.10f, 1.00f);
        c[ImGuiCol_TitleBg]          = ImVec4(0.12f, 0.10f, 0.07f, 1.00f);
        c[ImGuiCol_TitleBgActive]    = ImVec4(0.32f, 0.24f, 0.11f, 1.00f);
        c[ImGuiCol_Tab]              = ImVec4(0.16f, 0.14f, 0.11f, 1.00f);
        c[ImGuiCol_TabActive]        = ImVec4(0.55f, 0.40f, 0.14f, 1.00f);
        c[ImGuiCol_TabHovered]       = ImVec4(0.68f, 0.50f, 0.18f, 1.00f);
        c[ImGuiCol_Button]           = ImVec4(0.20f, 0.27f, 0.38f, 1.00f);
        c[ImGuiCol_ButtonHovered]    = ImVec4(0.45f, 0.36f, 0.18f, 1.00f);
        c[ImGuiCol_ButtonActive]     = ImVec4(0.64f, 0.48f, 0.18f, 1.00f);
        c[ImGuiCol_Header]           = ImVec4(0.34f, 0.26f, 0.13f, 0.80f);
        c[ImGuiCol_HeaderHovered]    = ImVec4(0.48f, 0.36f, 0.18f, 0.90f);
        c[ImGuiCol_Border]           = ImVec4(0.48f, 0.38f, 0.20f, 0.55f);
    }
}

void SetupChineseThemeAndFonts(EditorState& st) {
    ImGuiIO& io = ImGui::GetIO();
    // Match GameClient font setup (seguisym symbol merge) so shared WowUi glyphs never fall back to '?'.
    static const ImWchar kSymbolRanges[] = {
        0x2190, 0x21FF, // Arrows
        0x25A0, 0x25FF, // Geometric shapes
        0x2600, 0x26FF, // Misc symbols
        0x2700, 0x27BF, // Dingbats
        0
    };
    const char* candidates[] = {
        "C:/Windows/Fonts/msyh.ttc",
        "C:/Windows/Fonts/simhei.ttf",
        "C:/Windows/Fonts/arial.ttf"
    };
    const bool hasSeguiSym = std::filesystem::exists("C:/Windows/Fonts/seguisym.ttf");
    for (const char* p : candidates) {
        if (std::filesystem::exists(p)) {
            if (hasSeguiSym) {
                io.Fonts->AddFontFromFileTTF(p, 16.5f, nullptr, io.Fonts->GetGlyphRangesChineseFull());
                ImFontConfig symCfg;
                symCfg.MergeMode = true;
                symCfg.PixelSnapH = true;
                io.Fonts->AddFontFromFileTTF("C:/Windows/Fonts/seguisym.ttf", 16.5f, &symCfg, kSymbolRanges);
            } else {
                static ImVector<ImWchar> mergedRanges;
                mergedRanges.clear();
                ImFontGlyphRangesBuilder builder;
                builder.AddRanges(io.Fonts->GetGlyphRangesChineseFull());
                builder.AddRanges(kSymbolRanges);
                builder.BuildRanges(&mergedRanges);
                io.Fonts->AddFontFromFileTTF(p, 16.5f, nullptr, mergedRanges.Data);
            }
            break;
        }
    }
    st.applyTheme(st.themeIdx);
}

void BuildDefaultDockLayout(ImGuiID dockspaceId, ImVec2 size) {
    ImGui::DockBuilderRemoveNode(dockspaceId);
    ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspaceId, size);

    ImGuiID dockMain = dockspaceId;
    ImGuiID dockLeft = 0;
    ImGuiID dockRight = 0;
    ImGuiID dockBottom = 0;

    dockLeft = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Left, 0.21f, nullptr, &dockMain);
    dockRight = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Right, 0.36f, nullptr, &dockMain);
    dockBottom = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Down, 0.30f, nullptr, &dockMain);

    ImGui::DockBuilderDockWindow(kWinTools, dockLeft);
    ImGui::DockBuilderDockWindow(kWinSelection, dockRight);
    ImGui::DockBuilderDockWindow(kWinViewport, dockMain);
    ImGui::DockBuilderDockWindow(kWinObjectDB, dockRight);
    ImGui::DockBuilderDockWindow(kWinVisualSystems, dockRight);
    ImGui::DockBuilderDockWindow(kWinTrigger, dockRight);
    ImGui::DockBuilderDockWindow(kWinStoryUi, dockRight);
    ImGui::DockBuilderDockWindow(kWinHeroRpg, dockBottom);
    ImGui::DockBuilderDockWindow(kWinDebugger, dockBottom);
    ImGui::DockBuilderDockWindow(kWinObjectManager, dockRight);
    ImGui::DockBuilderFinish(dockspaceId);
}

RenderSnapshot BuildAuthoringPreviewSnapshot(const MapProject& proj, const BakedObjectDB& baked, AnimState previewAnim, float previewPhase) {
    RenderSnapshot snap;
    snap.mapWidth = proj.terrain.width();
    snap.mapHeight = proj.terrain.height();
    uint32_t idx = 1;
    for (const auto& up : proj.terrain.unitPlacements()) {
        const auto* proto = baked.getUnitById(ProtoId(up.protoId));
        UnitSnapshot us;
        us.handle = {idx++, 1};
        us.protoId = up.protoId;
        us.modelKind = proto ? proto->modelKind : "";
        if (!up.skinModelKind.empty()) us.modelKind = up.skinModelKind; // per-instance skin override
        us.owner = up.owner;
        us.pos = {up.x, up.y};
        us.height = proj.terrain.sampleHeight(up.x, up.y);
        us.facing = up.facing;
        us.pitch = up.pitch;
        us.roll = up.roll;
        us.hp = proto ? proto->maxHp : 100.0f;
        us.maxHp = us.hp;
        us.mana = proto ? proto->maxMana : 0.0f;
        us.maxMana = us.mana;
        us.scale = (up.scale > 0.01f) ? up.scale : (proto ? proto->scale : 1.0f);
        us.radius = (up.collisionRadius > 0.01f) ? up.collisionRadius : (proto ? proto->collisionRadius : 0.45f);
        us.tint = proto ? proto->tint : Color4{0.35f, 0.7f, 1.0f, 1.0f};
        if (!up.teamColorHex.empty()) {
            // Mirror SimWorld::applyUnitPlacementOverrides so authored team colors show up before PIE.
            if (up.teamColorHex == "team") {
                static constexpr Color4 kTeamColors[8] = {
                    {0.50f, 0.50f, 0.50f, 1.0f}, {0.20f, 0.45f, 0.95f, 1.0f}, {0.85f, 0.25f, 0.22f, 1.0f},
                    {0.20f, 0.68f, 0.85f, 1.0f}, {0.42f, 0.20f, 0.78f, 1.0f}, {0.95f, 0.82f, 0.25f, 1.0f},
                    {0.90f, 0.48f, 0.15f, 1.0f}, {0.25f, 0.72f, 0.32f, 1.0f},
                };
                us.tint = kTeamColors[std::clamp(up.owner, 0, 7)];
            } else if (up.teamColorHex[0] == '#' && up.teamColorHex.size() >= 7) {
                auto hexByte = [](std::string_view sv) -> float {
                    int v = 0;
                    for (char c : sv) {
                        v *= 16;
                        if (c >= '0' && c <= '9') v += c - '0';
                        else if (c >= 'a' && c <= 'f') v += c - 'a' + 10;
                        else if (c >= 'A' && c <= 'F') v += c - 'A' + 10;
                    }
                    return static_cast<float>(v) / 255.0f;
                };
                const std::string_view hex(up.teamColorHex);
                us.tint = {hexByte(hex.substr(1, 2)), hexByte(hex.substr(3, 2)), hexByte(hex.substr(5, 2)), 1.0f};
            }
        }
        us.isStructure = proto ? proto->isStructure : false;
        us.isHero = proto ? proto->isHero : false;
        us.anim = us.isStructure ? AnimState::Idle : previewAnim;
        us.locomotion = us.isStructure ? AnimState::Idle : previewAnim;
        // locomotionPhase is in seconds for locomotion clips (Move cycles in 2*pi/6.2s for preview parity).
        us.locomotionPhase = (us.locomotion == AnimState::Move) ? previewPhase / 6.2f : previewPhase;
        // Attack/AttackCrit carry normalized progress [0..1] so the editor preview loops cleanly.
        us.animPhase = (us.anim == AnimState::Attack || us.anim == AnimState::AttackCrit)
                       ? std::fmod(previewPhase, 1.0f)
                       : previewPhase;
        snap.units.push_back(std::move(us));
    }
    snap.interactables.reserve(proj.interactables.size());
    for (const auto& inter : proj.interactables) {
        InteractableSnapshot is;
        is.id = inter.id;
        is.name = inter.name;
        is.kind = static_cast<uint8_t>(inter.kind);
        is.pos = inter.pos;
        is.height = proj.terrain.sampleHeight(inter.pos.x, inter.pos.y);
        is.radius = inter.radius;
        is.hp = inter.hp;
        is.maxHp = inter.maxHp;
        is.destroyed = inter.destroyed;
        is.active = inter.active;
        is.destructibleProtoId = inter.destructibleProtoId;
        if (!inter.destructibleProtoId.empty()) {
            if (const auto* dp = baked.getDestructibleById(ProtoId(inter.destructibleProtoId))) {
                is.modelKind = dp->modelKind;
                is.tint = dp->tint;
                is.scale = dp->scale;
            }
        }
        if (is.modelKind.empty()) {
            if (inter.kind == InteractableKind::DestructibleChest) {
                is.modelKind = "chest";
                is.tint = {0.86f, 0.64f, 0.18f, 1.0f};
                is.scale = 1.15f;
            } else if (inter.kind == InteractableKind::DestructibleGate) {
                is.modelKind = "gate";
                is.tint = {0.56f, 0.50f, 0.44f, 1.0f};
                is.scale = 1.0f;
            }
        }
        is.yaw = inter.yaw;
        if (inter.scale > 0.01f) is.scale = inter.scale;
        snap.interactables.push_back(std::move(is));
    }
    snap.groundItems.reserve(proj.terrain.items().size());
    uint64_t gItemId = 1;
    for (const auto& ip : proj.terrain.items()) {
        GroundItemSnapshot gi;
        gi.id = gItemId++;
        gi.itemId = ip.protoId;
        if (const auto* proto = baked.getItemById(ProtoId(ip.protoId))) {
            gi.rarity = proto->rarity;
        }
        gi.pos = {ip.x, ip.y};
        gi.height = proj.terrain.sampleHeight(ip.x, ip.y);
        snap.groundItems.push_back(std::move(gi));
    }
    return snap;
}

void HandleGlobalEditorHotkeys(EditorState& st, float dt) {
    ImGuiIO& io = ImGui::GetIO();

    if (io.WantTextInput || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) return;

    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z)) {
        st.cmdStack.undo();
        st.statusBanner = "已撤销";
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y)) {
        st.cmdStack.redo();
        st.statusBanner = "已重做";
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S)) {
        std::string err;
        if (st.saveProjectTo(st.projectDir, &err)) {
            st.recordRecentProject(st.projectDir);
            st.statusBanner = "已保存工程 (Ctrl+S): " + st.projectDir.string();
        } else {
            st.statusBanner = "保存失败: " + err;
            Logger::Instance().error("编辑器", "保存工程失败: {}", err);
        }
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_N)) {
        if (st.projectDirty) {
            st.requestConfirm("新建地图", "当前工程有未保存的修改，新建地图将丢弃这些修改。是否继续？",
                [&st]() { st.showNewMapModal = true; });
        } else {
            st.showNewMapModal = true;
        }
    }

    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        // Viewport already consumes Esc for pick/point-draw/measure-point cancellation; do not cascade into tool/selection reset.
        const bool viewportConsumedEsc = (st.pickRequest.mode != 0 || st.multiPointDrawActive ||
                                          (st.activeTool == ViewportTool::MeasureTool && !st.measurePoints.empty()));
        if (viewportConsumedEsc) {
            // Viewport interaction handler has already cancelled the inner mode.
        } else if (st.cinematicPreviewActive) {
            st.cinematicPreviewActive = false;
            st.statusBanner = "已停止剧情预览";
        } else if (st.pieRunning && st.pieSim && st.pieSim->activeDialogue().open) {
            st.pieSim->closeDialogue();
        } else if (st.activeTool != ViewportTool::Select) {
            st.activeTool = ViewportTool::Select;
            st.statusBanner = "已取消当前工具";
        } else if (st.hasAnySelection()) {
            st.clearSelection();
            st.statusBanner = "已取消选择";
        }
    }

    if (!st.pieRunning) {
        // Copy / Paste / Duplicate / Delete
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C)) st.copySelection();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V)) {
            Vec2 target = st.lastCursorHit ? st.lastCursorWorld : Vec2{st.camera.target.x, st.camera.target.z};
            st.pasteSelection(target);
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D)) st.duplicateSelection();
        if (ImGui::IsKeyPressed(ImGuiKey_Delete)) st.deleteSelection();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A)) {
            st.selectedUnits.clear();
            for (int i = 0; i < static_cast<int>(st.project.terrain.unitPlacements().size()); ++i) st.selectedUnits.insert(i);
            st.selectedDoodads.clear();
            for (int i = 0; i < static_cast<int>(st.project.terrain.doodads().size()); ++i) st.selectedDoodads.insert(i);
            st.selectedInteractables.clear();
            for (int i = 0; i < static_cast<int>(st.project.interactables.size()); ++i) st.selectedInteractables.insert(i);
            st.selectedItems.clear();
            for (int i = 0; i < static_cast<int>(st.project.terrain.items().size()); ++i) st.selectedItems.insert(i);
            st.selectedRegions.clear();
            for (int i = 0; i < static_cast<int>(st.project.terrain.regions().size()); ++i) st.selectedRegions.insert(i);
            st.selectedCameras.clear();
            for (int i = 0; i < static_cast<int>(st.project.terrain.cameraPresets().size()); ++i) st.selectedCameras.insert(i);
            st.selectedPlacedUnitIdx = st.selectedUnits.empty() ? -1 : *st.selectedUnits.begin();
            st.selectedDoodadIdx = st.selectedDoodads.empty() ? -1 : *st.selectedDoodads.begin();
            st.selectedInteractableIdx = st.selectedInteractables.empty() ? -1 : *st.selectedInteractables.begin();
            st.selectedItemIdx = st.selectedItems.empty() ? -1 : *st.selectedItems.begin();
            st.selectedRegionIdx = st.selectedRegions.empty() ? -1 : *st.selectedRegions.begin();
            st.selectedCameraIdx = st.selectedCameras.empty() ? -1 : *st.selectedCameras.begin();
            st.statusBanner = std::format("已全选 {} 单位 / {} 装饰物 / {} 交互物 / {} 物品 / {} 区域 / {} 镜头",
                                          st.selectedUnits.size(), st.selectedDoodads.size(), st.selectedInteractables.size(),
                                          st.selectedItems.size(), st.selectedRegions.size(), st.selectedCameras.size());
        }
        if (io.KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_UpArrow) || ImGui::IsKeyPressed(ImGuiKey_DownArrow) ||
                           ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_RightArrow))) {
            float step = io.KeyShift ? st.snapGridSize : (st.snapGridEnabled ? st.snapGridSize : 0.25f);
            float ndx = 0.0f, ndy = 0.0f;
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) ndy += step;
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) ndy -= step;
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) ndx += step;
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) ndx -= step;
            if (ndx != 0.0f || ndy != 0.0f) {
                auto beforeUnits = st.project.terrain.unitPlacements();
                auto beforeDoods = st.project.terrain.doodads();
                auto beforeInters = st.project.interactables;
                for (int i : st.selectedUnits) {
                    if (i >= 0 && i < static_cast<int>(st.project.terrain.unitPlacements().size())) {
                        auto& u = st.project.terrain.unitPlacements()[static_cast<std::size_t>(i)];
                        u.x = std::clamp(u.x + ndx, 0.0f, st.project.terrain.worldWidth());
                        u.y = std::clamp(u.y + ndy, 0.0f, st.project.terrain.worldHeight());
                    }
                }
                for (int i : st.selectedDoodads) {
                    if (i >= 0 && i < static_cast<int>(st.project.terrain.doodads().size())) {
                        auto& d = st.project.terrain.doodads()[static_cast<std::size_t>(i)];
                        d.x = std::clamp(d.x + ndx, 0.0f, st.project.terrain.worldWidth());
                        d.y = std::clamp(d.y + ndy, 0.0f, st.project.terrain.worldHeight());
                    }
                }
                // Move every selected interactable; fall back to the single active inspector target for old flows.
                std::set<int> interTargets = st.selectedInteractables;
                if (interTargets.empty() && st.selectedInteractableIdx >= 0) interTargets.insert(st.selectedInteractableIdx);
                for (int i : interTargets) {
                    if (i >= 0 && i < static_cast<int>(st.project.interactables.size())) {
                        auto& in = st.project.interactables[static_cast<std::size_t>(i)];
                        in.pos.x = std::clamp(in.pos.x + ndx, 0.0f, st.project.terrain.worldWidth());
                        in.pos.y = std::clamp(in.pos.y + ndy, 0.0f, st.project.terrain.worldHeight());
                    }
                }
                auto afterUnits = st.project.terrain.unitPlacements();
                auto afterDoods = st.project.terrain.doodads();
                auto afterInters = st.project.interactables;
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "方向键微移选中对象",
                    [&st, afterUnits, afterDoods, afterInters]() {
                        st.project.terrain.unitPlacements() = afterUnits; st.project.terrain.doodads() = afterDoods;
                        st.project.interactables = afterInters;
                        st.projectDirty = true;
                    },
                    [&st, beforeUnits, beforeDoods, beforeInters]() {
                        st.project.terrain.unitPlacements() = beforeUnits; st.project.terrain.doodads() = beforeDoods;
                        st.project.interactables = beforeInters;
                        st.projectDirty = true;
                    }
                ));
                st.projectDirty = true;
            }
        }

        // Tool hotkeys (when no Ctrl/Alt modifier)
        if (!io.KeyCtrl && !io.KeyAlt) {
            if (ImGui::IsKeyPressed(ImGuiKey_Q)) st.activeTool = ViewportTool::Select;
            if (ImGui::IsKeyPressed(ImGuiKey_1)) st.activeTool = ViewportTool::HeightRaise;
            if (ImGui::IsKeyPressed(ImGuiKey_2)) st.activeTool = ViewportTool::HeightLower;
            if (ImGui::IsKeyPressed(ImGuiKey_3)) st.activeTool = ViewportTool::HeightSmooth;
            if (ImGui::IsKeyPressed(ImGuiKey_4)) st.activeTool = ViewportTool::HeightFlatten;
            if (ImGui::IsKeyPressed(ImGuiKey_5)) st.activeTool = ViewportTool::HeightNoise;
            if (ImGui::IsKeyPressed(ImGuiKey_6)) st.activeTool = ViewportTool::HeightRamp;
            if (ImGui::IsKeyPressed(ImGuiKey_7)) st.activeTool = ViewportTool::CliffRaise;
            if (ImGui::IsKeyPressed(ImGuiKey_Minus)) st.activeTool = ViewportTool::CliffLower;
            if (ImGui::IsKeyPressed(ImGuiKey_C)) st.activeTool = ViewportTool::CameraPresetTool;
            if (ImGui::IsKeyPressed(ImGuiKey_U)) st.activeTool = ViewportTool::PlaceUnit;
            if (ImGui::IsKeyPressed(ImGuiKey_T)) st.activeTool = ViewportTool::PlaceDoodad;
            if (ImGui::IsKeyPressed(ImGuiKey_V)) st.activeTool = ViewportTool::PlaceDestructible;
            if (ImGui::IsKeyPressed(ImGuiKey_I)) st.activeTool = ViewportTool::PlaceItem;
            if (ImGui::IsKeyPressed(ImGuiKey_B)) st.activeTool = ViewportTool::DrawRegion;
            if (ImGui::IsKeyPressed(ImGuiKey_P)) st.activeTool = ViewportTool::AddPatrolWaypoint;
            if (ImGui::IsKeyPressed(ImGuiKey_H)) st.activeTool = ViewportTool::PlaceStartLocation;

            // Gizmo modes G/R/S (only when not panning with WASD or when object selected)
            if (ImGui::IsKeyPressed(ImGuiKey_G)) { st.activeTool = ViewportTool::Select; st.gizmoMode = GizmoMode::Translate; }
            if (ImGui::IsKeyPressed(ImGuiKey_R)) {
                if (st.activeTool == ViewportTool::PlaceUnit || st.activeTool == ViewportTool::PlaceDoodad) {
                    st.placementYaw += 45.0f * kDegToRad;
                } else {
                    st.activeTool = ViewportTool::Select;
                    st.gizmoMode = GizmoMode::Rotate;
                }
            }
            if (ImGui::IsKeyPressed(ImGuiKey_K)) { st.activeTool = ViewportTool::Select; st.gizmoMode = GizmoMode::Scale; }

            // Brush radius [ / ]
            if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) st.brushRadius = std::clamp(st.brushRadius - 0.4f, 0.6f, 10.0f);
            if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) st.brushRadius = std::clamp(st.brushRadius + 0.4f, 0.6f, 10.0f);

            // Focus / Bird's-eye / Ortho
            if (ImGui::IsKeyPressed(ImGuiKey_F)) st.focusCameraOnSelection();
            if (ImGui::IsKeyPressed(ImGuiKey_Home)) st.setBirdEyeOverview();
            if (ImGui::IsKeyPressed(ImGuiKey_O)) st.camera.orthographicTopDown = !st.camera.orthographicTopDown;
        }

        // Alt+1..9 Camera Preset Hotkeys
        if (io.KeyAlt) {
            for (int k = 0; k < 9; ++k) {
                ImGuiKey key = static_cast<ImGuiKey>(ImGuiKey_1 + k);
                if (ImGui::IsKeyPressed(key)) {
                    int slot = k + 1;
                    for (const auto& cp : st.project.terrain.cameraPresets()) {
                        if (cp.hotkeySlot == slot) {
                            st.smoothJumpToCamera(cp);
                            st.statusBanner = std::format("已跳转镜头预设 [Alt+{}]: {}", slot, cp.name);
                            break;
                        }
                    }
                }
            }
        }
    } else {
        if (ImGui::IsKeyPressed(ImGuiKey_F)) st.focusCameraOnSelection();
        if (!io.KeyCtrl && !io.KeyAlt) {
            if (!st.cameraFreeFly && ImGui::IsKeyPressed(ImGuiKey_C)) st.pieShowCharSheet = !st.pieShowCharSheet;
            if (ImGui::IsKeyPressed(ImGuiKey_I)) st.pieShowBag = !st.pieShowBag;
            if (ImGui::IsKeyPressed(ImGuiKey_T)) st.pieShowTalentTree = !st.pieShowTalentTree;
            if (ImGui::IsKeyPressed(ImGuiKey_K)) st.pieShowSpellbook = !st.pieShowSpellbook;
            if (ImGui::IsKeyPressed(ImGuiKey_B)) st.pieShowShop = !st.pieShowShop;
            if (ImGui::IsKeyPressed(ImGuiKey_J)) st.pieShowQuestLog = !st.pieShowQuestLog;
            if (ImGui::IsKeyPressed(ImGuiKey_P)) st.pieShowDungeon = !st.pieShowDungeon;
            if (ImGui::IsKeyPressed(ImGuiKey_H) && io.KeyShift) st.pieShowPvp = !st.pieShowPvp;
            if (ImGui::IsKeyPressed(ImGuiKey_N)) st.pieShowRts = !st.pieShowRts;
            if (ImGui::IsKeyPressed(ImGuiKey_U)) st.pieShowReputation = !st.pieShowReputation;
            if (ImGui::IsKeyPressed(ImGuiKey_Y)) st.pieShowMount = !st.pieShowMount;
            if (ImGui::IsKeyPressed(ImGuiKey_O)) st.pieShowGlyph = !st.pieShowGlyph;
            if (ImGui::IsKeyPressed(ImGuiKey_G) && st.pieSim) {
                EntityHandle hMount = st.pieSim->getMainHero(1);
                if (!hMount.valid() && !st.pieSelectedUnits.empty()) hMount = *st.pieSelectedUnits.begin();
                if (hMount.valid()) st.pieSim->toggleMount(hMount);
            }
        }
    }

    // F5 Start/Continue PIE
    if (ImGui::IsKeyPressed(st.boundKey("pie_start", ImGuiKey_F5))) {
        if (!st.pieRunning) st.startPie();
        else if (st.pieSim && st.pieSim->scriptVM().isPaused()) st.pieSim->scriptVM().debuggerContinue();
    }
    if (ImGui::IsKeyPressed(st.boundKey("pie_restart", ImGuiKey_F6)) && st.pieRunning) st.restartPie();
    if (ImGui::IsKeyPressed(st.boundKey("test_map", ImGuiKey_F9)) && !io.WantTextInput) LaunchMapInGame(st);
    if (ImGui::IsKeyPressed(st.boundKey("help", ImGuiKey_F1))) st.showShortcutsModal = true;
    if (ImGui::IsKeyPressed(st.boundKey("pathing_overlay", ImGuiKey_F4))) st.showPathingOverlay = !st.showPathingOverlay;

    // WASD / Arrow camera pan (when no Ctrl/Alt pressed)
    if (!io.KeyCtrl && !io.KeyAlt) {
        float speed = st.cameraPanSpeed * (io.KeyShift ? 2.0f : 1.0f) * dt;
        float dx = 0.0f, dy = 0.0f;
        if (ImGui::IsKeyDown(ImGuiKey_W) || ImGui::IsKeyDown(ImGuiKey_UpArrow)) dy += speed;
        if (ImGui::IsKeyDown(ImGuiKey_S) || ImGui::IsKeyDown(ImGuiKey_DownArrow)) dy -= speed;
        if (ImGui::IsKeyDown(ImGuiKey_D) || ImGui::IsKeyDown(ImGuiKey_RightArrow)) dx += speed;
        if (ImGui::IsKeyDown(ImGuiKey_A) || ImGui::IsKeyDown(ImGuiKey_LeftArrow)) dx -= speed;
        if (dx != 0.0f || dy != 0.0f) {
            st.camTransitionActive = false;
            st.camera.pan(dx, dy);
        }
        if (st.cameraFreeFly) {
            if (ImGui::IsKeyDown(ImGuiKey_E)) st.camera.target.y = std::clamp(st.camera.target.y + speed * 0.6f, -4.0f, 30.0f);
            if (ImGui::IsKeyDown(ImGuiKey_C)) st.camera.target.y = std::clamp(st.camera.target.y - speed * 0.6f, -4.0f, 30.0f);
        }
    }
}

void DrawMainMenuBar(EditorState& st) {
    if (!ImGui::BeginMainMenuBar()) return;

    if (ImGui::BeginMenu(st.tr("文件", "File"))) {
        if (ImGui::MenuItem(st.tr("新建地图向导...", "New Map Wizard..."), "Ctrl+N")) {
            if (st.projectDirty) {
                st.requestConfirm("新建地图", "当前工程有未保存的修改，新建地图将丢弃这些修改。是否继续？",
                    [&st]() { st.showNewMapModal = true; });
            } else {
                st.showNewMapModal = true;
            }
        }
        if (ImGui::MenuItem(st.tr("地图属性与尺寸...", "Map Properties & Size..."))) {
            st.resizeMapW = st.project.terrain.width();
            st.resizeMapH = st.project.terrain.height();
            st.showMapPropsModal = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem(st.tr("打开/重载当前工程", "Reload Project"))) {
            auto doReload = [&st]() {
                MapProject loaded;
                std::string err;
                if (loaded.loadFromDirectory(st.projectDir, st.schemaDir, &err)) {
                    st.project = std::move(loaded);
                    st.applyProjectLoaded("已从工程目录重载: " + st.projectDir.string());
                } else {
                    st.statusBanner = "加载失败: " + err;
                }
            };
            if (st.projectDirty) st.requestConfirm("重载工程确认", "当前工程有未保存的修改，确定放弃修改并重新加载吗？", doReload);
            else doReload();
        }
        if (ImGui::MenuItem(st.tr("打开 .wmap 为可编辑工程...", "Open .wmap as Project..."))) {
            auto doOpenWmap = [&st]() {
                if (auto picked = PickWmapFile(); picked) {
                    auto destDir = picked->parent_path() / (picked->stem().string() + "_unpacked");
                    // Never overwrite an existing unpacked project folder: pick the next free suffix.
                    for (int suffix = 2; std::filesystem::exists(destDir); ++suffix) {
                        destDir = picked->parent_path() / (picked->stem().string() + "_unpacked_" + std::to_string(suffix));
                    }
                    std::string err;
                    if (!MapPacker::ExtractWmapSources(*picked, destDir, &err)) {
                        st.statusBanner = "打开 .wmap 失败: " + err;
                    } else {
                        MapProject loaded;
                        if (loaded.loadFromDirectory(destDir, st.schemaDir, &err)) {
                            st.project = std::move(loaded);
                            st.projectDir = destDir;
                            st.exportWmapPath = *picked;
                            st.recordRecentProject(destDir);
                            st.applyProjectLoaded("已从 .wmap 还原工程: " + destDir.string());
                        } else {
                            st.statusBanner = "源文件解包成功，但加载工程失败: " + err;
                        }
                    }
                }
            };
            if (st.projectDirty) st.requestConfirm("打开 .wmap 确认", "当前工程有未保存的修改，确定放弃修改并打开 .wmap 工程吗？", doOpenWmap);
            else doOpenWmap();
        }
        if (ImGui::MenuItem(st.tr("保存工程 (JSON)", "Save Project"), "Ctrl+S")) {
            std::string err;
            if (st.saveProjectTo(st.projectDir, &err)) {
                st.recordRecentProject(st.projectDir);
                st.statusBanner = "已保存工程至 " + st.projectDir.string();
                Logger::Instance().info("编辑器", "{}", st.statusBanner);
            } else {
                st.statusBanner = "保存失败: " + err;
                Logger::Instance().error("编辑器", "保存工程失败: {}", err);
            }
        }
        if (ImGui::MenuItem(st.tr("另存为工程目录...", "Save Project As..."))) {
            std::strncpy(st.saveAsDirBuf, st.projectDir.string().c_str(), sizeof(st.saveAsDirBuf) - 1);
            st.showSaveAsModal = true;
        }
        if (ImGui::BeginMenu(st.tr("最近打开的工程", "Recent Projects"))) {
            if (st.recentProjectDirs.empty()) {
                ImGui::TextDisabled("暂无最近工程记录");
            } else {
                // Copy the list: opening a project calls recordRecentProject(), which mutates it.
                auto recentCopy = st.recentProjectDirs;
                for (const auto& rp : recentCopy) {
                    if (ImGui::MenuItem(rp.string().c_str())) {
                        auto doOpen = [&st, rp]() {
                            MapProject loaded;
                            std::string err;
                            if (loaded.loadFromDirectory(rp, st.schemaDir, &err)) {
                                st.projectDir = rp;
                                st.exportWmapPath = rp.parent_path() / (rp.filename().string() + ".wmap");
                                st.project = std::move(loaded);
                                st.recordRecentProject(rp);
                                st.applyProjectLoaded("已打开最近工程: " + rp.string());
                            } else {
                                st.statusBanner = "打开失败: " + err;
                            }
                        };
                        if (st.projectDirty) st.requestConfirm("打开工程确认", "当前工程有未保存的修改，确定放弃修改并打开该工程吗？", doOpen);
                        else doOpen();
                    }
                }
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::BeginMenu(st.tr("载入内置示例地图", "Load Demo Maps"))) {
            if (ImGui::MenuItem("《艾泽拉斯要塞塔防》32x32 Demo")) {
                auto doLoad = [&st]() {
                    st.project = MapProject::CreateDemoTowerDefenseMap(st.schemaDir);
                    st.projectDir = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "azeroth_bastion_td";
                    st.exportWmapPath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "azeroth_bastion_td.wmap";
                    st.applyProjectLoaded("已载入《艾泽拉斯要塞塔防》32x32 Demo");
                };
                if (st.projectDirty) st.requestConfirm("载入示例确认", "当前工程有未保存的修改，确定放弃修改并载入示例地图吗？", doLoad);
                else doLoad();
            }
            if (ImGui::MenuItem("《艾泽拉斯高清开放世界》720x720 Demo")) {
                auto doLoad = [&st]() {
                    st.project = MapProject::CreateHdShowcaseDemoMap(st.schemaDir);
                    st.projectDir = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "azeroth_hd_showcase";
                    st.exportWmapPath = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "azeroth_hd_showcase.wmap";
                    st.applyProjectLoaded("已载入《艾泽拉斯高清开放世界》720x720 超大地图 Demo");
                    st.camera.target = {360.0f, 0.0f, 360.0f};
                    st.camera.distance = 24.0f;
                };
                if (st.projectDirty) st.requestConfirm("载入示例确认", "当前工程有未保存的修改，确定放弃修改并载入示例地图吗？", doLoad);
                else doLoad();
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem(st.tr("执行全图校验与依赖检查", "Validate Map & Dependencies"))) {
            st.runValidation();
            st.requestedDebuggerTab = 1;
            ImGui::SetWindowFocus(kWinDebugger);
        }
        if (ImGui::MenuItem(st.tr("打包导出单文件 .wmap", "Pack & Export .wmap"))) {
            st.runValidation();
            auto rep = MapPacker::PackToWmap(st.project, st.exportWmapPath);
            if (rep.ok) {
                st.statusBanner = std::format("已导出 {} ({} 字节，SHA-256 校验通过)", rep.outputPath, rep.archiveBytes);
                Logger::Instance().info("打包器", "{}", st.statusBanner);
                st.audio.playSfx("sfx.levelup", 0.7f);
            } else if (!rep.errors.empty()) {
                st.statusBanner = "打包失败: " + rep.errors.front();
            }
        }
        if (ImGui::MenuItem(st.tr("在游戏中测试地图", "Test Map in Game"), "F9")) LaunchMapInGame(st);
        ImGui::Separator();
        const std::string autoLbl = std::format("定时自动保存 ({} 秒)", static_cast<int>(st.autosaveIntervalSec));
        ImGui::MenuItem(st.tr(autoLbl.c_str(), "Autosave"), nullptr, &st.autosaveEnabled);
        if (ImGui::BeginMenu(st.tr("自动保存间隔", "Autosave Interval"))) {
            for (int sec : {30, 60, 120, 300, 600}) {
                if (ImGui::MenuItem(std::format("{} 秒", sec).c_str(), nullptr,
                                    static_cast<int>(st.autosaveIntervalSec) == sec)) {
                    st.autosaveIntervalSec = static_cast<float>(sec);
                    st.autosaveTimerSec = 0.0f;
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem(st.tr("立即执行自动备份", "Autosave Now"))) {
            st.performAutosave();
            st.statusBanner = st.lastAutosaveFailed ? ("自动备份失败: " + st.autosaveErrorMsg)
                                                    : std::string("已手动创建自动恢复备份");
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu(st.tr("编辑", "Edit"))) {
        std::string uLbl = st.cmdStack.canUndo() ? ("撤销: " + st.cmdStack.nextUndoLabel()) : "撤销";
        std::string rLbl = st.cmdStack.canRedo() ? ("重做: " + st.cmdStack.nextRedoLabel()) : "重做";
        if (ImGui::MenuItem(uLbl.c_str(), "Ctrl+Z", false, st.cmdStack.canUndo())) {
            st.cmdStack.undo();
        }
        if (ImGui::MenuItem(rLbl.c_str(), "Ctrl+Y", false, st.cmdStack.canRedo())) {
            st.cmdStack.redo();
        }
        if (ImGui::MenuItem("打开操作历史面板...")) {
            st.requestedDebuggerTab = 2;
            ImGui::SetWindowFocus(kWinDebugger);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("复制选中对象", "Ctrl+C", false, st.hasAnySelection())) st.copySelection();
        if (ImGui::MenuItem("粘贴到镜头中心", "Ctrl+V", false, !st.clipboardUnits.empty() || !st.clipboardDoodads.empty() || !st.clipboardInteractables.empty() ||
                            !st.clipboardItems.empty() || !st.clipboardRegions.empty() || !st.clipboardCameras.empty())) {
            st.pasteSelection({st.camera.target.x, st.camera.target.z});
        }
        if (ImGui::MenuItem("克隆选中对象", "Ctrl+D", false, st.hasAnySelection())) st.duplicateSelection();
        if (ImGui::MenuItem("删除选中对象", "Delete", false, st.hasAnySelection())) st.deleteSelection();
        if (ImGui::MenuItem("反选所有场景对象")) {
            std::set<int> nextUnits;
            for (int i = 0; i < static_cast<int>(st.project.terrain.unitPlacements().size()); ++i) {
                if (!st.selectedUnits.contains(i)) nextUnits.insert(i);
            }
            std::set<int> nextDoodads;
            for (int i = 0; i < static_cast<int>(st.project.terrain.doodads().size()); ++i) {
                if (!st.selectedDoodads.contains(i)) nextDoodads.insert(i);
            }
            std::set<int> nextInters;
            for (int i = 0; i < static_cast<int>(st.project.interactables.size()); ++i) {
                if (!st.selectedInteractables.contains(i)) nextInters.insert(i);
            }
            st.selectedUnits = std::move(nextUnits);
            st.selectedDoodads = std::move(nextDoodads);
            st.selectedInteractables = std::move(nextInters);
            st.selectedPlacedUnitIdx = st.selectedUnits.empty() ? -1 : *st.selectedUnits.begin();
            st.selectedDoodadIdx = st.selectedDoodads.empty() ? -1 : *st.selectedDoodads.begin();
            st.selectedInteractableIdx = st.selectedInteractables.empty() ? -1 : *st.selectedInteractables.begin();
            st.statusBanner = std::format("反选: {} 个单位 / {} 个装饰物 / {} 个交互物",
                                          st.selectedUnits.size(), st.selectedDoodads.size(), st.selectedInteractables.size());
        }
        if (ImGui::MenuItem("选中同类单位", nullptr, false, st.selectedPlacedUnitIdx >= 0)) {
            const auto& units = st.project.terrain.unitPlacements();
            if (st.selectedPlacedUnitIdx < static_cast<int>(units.size())) {
                const std::string proto = units[static_cast<std::size_t>(st.selectedPlacedUnitIdx)].protoId;
                st.selectedUnits.clear();
                for (int i = 0; i < static_cast<int>(units.size()); ++i) {
                    if (units[static_cast<std::size_t>(i)].protoId == proto) st.selectedUnits.insert(i);
                }
                st.statusBanner = std::format("已选中同类单位 {} 个 ({})", st.selectedUnits.size(), proto);
            }
        }
        if (ImGui::MenuItem("选中同装饰物原型", nullptr, false, st.selectedDoodadIdx >= 0)) {
            const auto& doodads = st.project.terrain.doodads();
            if (st.selectedDoodadIdx < static_cast<int>(doodads.size())) {
                const std::string kind = doodads[static_cast<std::size_t>(st.selectedDoodadIdx)].kind;
                st.selectedDoodads.clear();
                for (int i = 0; i < static_cast<int>(doodads.size()); ++i) {
                    if (doodads[static_cast<std::size_t>(i)].kind == kind) st.selectedDoodads.insert(i);
                }
                st.statusBanner = std::format("已选中同装饰物 {} 个 ({})", st.selectedDoodads.size(), kind);
            }
        }
        if (ImGui::MenuItem("选中同类交互物", nullptr, false, st.selectedInteractableIdx >= 0)) {
            const auto& inters = st.project.interactables;
            if (st.selectedInteractableIdx < static_cast<int>(inters.size())) {
                const std::string proto = inters[static_cast<std::size_t>(st.selectedInteractableIdx)].destructibleProtoId;
                st.selectedInteractables.clear();
                for (int i = 0; i < static_cast<int>(inters.size()); ++i) {
                    if (inters[static_cast<std::size_t>(i)].destructibleProtoId == proto) st.selectedInteractables.insert(i);
                }
                st.selectedInteractableIdx = st.selectedInteractables.empty() ? -1 : *st.selectedInteractables.begin();
                st.statusBanner = std::format("已选中同类交互物 {} 个 ({})", st.selectedInteractables.size(),
                                              proto.empty() ? "交互物" : proto);
            }
        }
        ImGui::Separator();
        if (ImGui::BeginMenu("对齐与分布", st.hasAnySelection())) {
            if (ImGui::MenuItem("按 X 轴对齐")) st.alignSelection(0);
            if (ImGui::MenuItem("按 Y 轴对齐")) st.alignSelection(1);
            if (ImGui::MenuItem("全部吸附到网格")) st.alignSelection(2);
            if (ImGui::MenuItem("水平均匀分布 (需>=3个)")) st.alignSelection(3);
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu(st.tr("视图与主题", "View & Theme"))) {
        if (ImGui::MenuItem("重置默认工作区布局")) st.needResetLayout = true;
        ImGui::MenuItem("选中对象 / 属性窗口", nullptr, &st.showSelectionInspector);
        ImGui::MenuItem("可视化系统编辑器 (天赋/物品/套装/掉落/成长)", nullptr, &st.showVisualSystemsWindow);
        if (ImGui::MenuItem("聚焦选中对象", "F")) st.focusCameraOnSelection();
        if (ImGui::MenuItem("鸟瞰全局地图视图", "Home")) st.setBirdEyeOverview();
        ImGui::MenuItem("正交俯视模式", "O", &st.camera.orthographicTopDown);
        ImGui::MenuItem("自由飞行模式 (E/C升降)", nullptr, &st.cameraFreeFly);
        ImGui::MenuItem("鼠标边缘滚屏", nullptr, &st.cameraEdgeScroll);
        ImGui::Separator();
        ImGui::MenuItem("启用高清美术包 (wce_hd_art.wmap)", nullptr, &st.renderOpts.useHdArt);
        ImGui::MenuItem("PCF 软阴影", nullptr, &st.renderOpts.enableShadows);
        ImGui::MenuItem("动态波纹水面", nullptr, &st.renderOpts.enableWater);
        ImGui::MenuItem("天空盒 (Skybox)", nullptr, &st.renderOpts.enableSkybox);
        ImGui::MenuItem("后处理 (Post-Processing)", nullptr, &st.renderOpts.enablePostProcessing);
        if (st.renderOpts.enablePostProcessing) {
            ImGui::SetNextItemWidth(160);
            ImGui::SliderFloat("暗角强度##vign", &st.renderOpts.postVignette, 0.0f, 1.0f, "%.2f");
        }
        ImGui::MenuItem("近战暴击顿帧 (HitStop)", nullptr, &st.renderOpts.enableHitStop);
        ImGui::MenuItem("近战武器刀光轨迹", nullptr, &st.renderOpts.enableWeaponSwingArcs);
        ImGui::MenuItem("显示碰撞体 (圆/AABB)", nullptr, &st.renderOpts.showColliders);
        ImGui::MenuItem("显示怪物 AI/巡逻路径", nullptr, &st.renderOpts.showMonsterPaths);
        ImGui::MenuItem("显示 12 骨骼关节点", nullptr, &st.renderOpts.showSkeletonJoints);
        ImGui::MenuItem("显示视口性能 HUD", nullptr, &st.showViewportPerfHud);
        ImGui::Separator();
        if (ImGui::BeginMenu("编辑器主题")) {
            if (ImGui::MenuItem("深空暗蓝", nullptr, st.themeIdx == 0)) st.applyTheme(0);
            if (ImGui::MenuItem("艾泽拉斯金蓝 (WE风格)", nullptr, st.themeIdx == 1)) st.applyTheme(1);
            if (ImGui::MenuItem("经典浅灰", nullptr, st.themeIdx == 2)) st.applyTheme(2);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem(st.uiEnglish ? "界面语言: English -> 中文" : "界面语言: 中文 -> English")) {
            st.uiEnglish = !st.uiEnglish;
            st.project.objectDb.stringTable().setLocale(st.uiEnglish ? "en-US" : "zh-CN");
        }
        ImGui::Separator();
        bool bgm = st.audio.isBgmEnabled();
        if (ImGui::MenuItem("环境背景音乐 (BGM)", nullptr, &bgm)) st.audio.setBgmEnabled(bgm);
        bool muted = st.audio.isMuted();
        if (ImGui::MenuItem("静音", nullptr, &muted)) st.audio.setMuted(muted);
        {
            float mv = st.audio.masterVolume();
            if (ImGui::SliderFloat("主音量##am", &mv, 0.0f, 1.0f, "%.2f")) st.audio.setMasterVolume(mv);
            float sv = st.audio.sfxVolume();
            if (ImGui::SliderFloat("音效音量##as", &sv, 0.0f, 1.0f, "%.2f")) st.audio.setSfxVolume(sv);
            float bv = st.audio.bgmVolume();
            if (ImGui::SliderFloat("音乐音量##ab", &bv, 0.0f, 1.0f, "%.2f")) st.audio.setBgmVolume(bv);
            float av = st.audio.ambientVolume();
            if (ImGui::SliderFloat("环境音音量##aa", &av, 0.0f, 1.0f, "%.2f")) st.audio.setAmbientVolume(av);
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu(st.tr("帮助", "Help"))) {
        if (ImGui::MenuItem("快捷键一览表", "F1")) st.showShortcutsModal = true;
        if (ImGui::MenuItem("打开性能统计面板")) {
            st.requestedDebuggerTab = 3;
            ImGui::SetWindowFocus(kWinDebugger);
        }
        ImGui::EndMenu();
    }

    ImGui::Separator();
    if (!st.pieRunning) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.52f, 0.24f, 1.0f));
        if (ImGui::Button("▶ 启动试玩 (F5)")) st.startPie();
        ImGui::PopStyleColor();
        HelpTooltip("在编辑器内立即启动 30Hz 确定性无头仿真与 3D 试玩 (F5)");
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.20f, 0.20f, 1.0f));
        if (ImGui::Button("■ 停止试玩")) st.stopPie();
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::Button(st.pieManualPause ? "继续" : "暂停")) st.pieManualPause = !st.pieManualPause;
        ImGui::SameLine();
        if (ImGui::Button("单步 1 帧") && st.pieSim) {
            st.pieManualPause = true;
            st.pieSim->stepTick();
        }
        ImGui::SameLine();
        if (ImGui::Button("↻ 重启试玩")) st.restartPie();
        HelpTooltip("停止并按当前工程重新启动试玩（热重载触发器 / Lua / 数据表，F6）");
    }

    ImGui::SameLine(0.0f, 12.0f);
    ImGui::TextDisabled("%s%s (%dx%d)", st.project.name.c_str(), st.projectDirty ? "*" : "",
                        st.project.terrain.width(), st.project.terrain.height());

    ImGui::EndMainMenuBar();
}

void DrawStatusBar(EditorState& st) {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    constexpr float kBarH = 26.0f;
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x, vp->Pos.y + vp->Size.y - kBarH));
    ImGui::SetNextWindowSize(ImVec2(vp->Size.x, kBarH));
    ImGui::SetNextWindowViewport(vp->ID);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                             ImGuiWindowFlags_NoScrollbar;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    if (ImGui::Begin("##EditorStatusBar", nullptr, flags)) {
        // Left: Status message
        ImGui::TextColored({0.55f, 0.90f, 1.0f, 1.0f}, "%s", st.statusBanner.c_str());

        // Right-aligned live telemetry
        int errs = 0, warns = 0;
        for (const auto& is : st.validationIssues) {
            if (is.severity == ValidationSeverity::Error) ++errs;
            else if (is.severity == ValidationSeverity::Warning) ++warns;
        }
        float cursorH = st.lastCursorHit ? st.project.terrain.sampleHeight(st.lastCursorWorld.x, st.lastCursorWorld.y) : 0.0f;
        std::size_t selectedCount = st.selectedUnits.size() + st.selectedDoodads.size() + st.selectedInteractables.size();
        if (st.selectedInteractables.empty() && st.selectedInteractableIdx >= 0) ++selectedCount;
        const std::string autoStatus = !st.autosaveEnabled ? "关"
            : st.lastAutosaveFailed ? "失败"
            : (st.lastAutosaveTimeStr.empty() ? "待命" : st.lastAutosaveTimeStr);
        std::string info = std::format("坐标({:.1f},{:.1f} H:{:.2f}) | 选中:{} | 吸附:{} | 自动保存:{} | 校验:{}/{}",
                                       st.lastCursorWorld.x, st.lastCursorWorld.y, cursorH,
                                       selectedCount,
                                       st.snapGridEnabled ? std::format("{:.1f}m", st.snapGridSize) : "关",
                                       autoStatus,
                                       errs, warns);
        float textW = ImGui::CalcTextSize(info.c_str()).x + 18.0f;
        float rightX = std::max(ImGui::GetCursorPosX() + 12.0f, ImGui::GetWindowWidth() - textW);
        ImGui::SameLine(rightX);
        ImVec4 badgeCol = errs > 0 ? ImVec4(1.0f, 0.40f, 0.35f, 1.0f)
                        : warns > 0 ? ImVec4(1.0f, 0.85f, 0.35f, 1.0f)
                                    : ImVec4(0.65f, 0.90f, 0.70f, 1.0f);
        ImGui::TextColored(badgeCol, "%s", info.c_str());
        if (ImGui::IsItemClicked()) {
            st.runValidation();
            st.requestedDebuggerTab = 1;
            ImGui::SetWindowFocus(kWinDebugger);
        }
        HelpTooltip("点击运行全图校验并打开校验错误面板");
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void DrawEditorModals(EditorState& st) {
    // 1. New Map Wizard
    if (st.showNewMapModal) {
        ImGui::OpenPopup("新建地图向导");
        st.showNewMapModal = false;
    }
    if (ImGui::BeginPopupModal("新建地图向导", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextColored({1.0f, 0.85f, 0.3f, 1.0f}, "创建一张全新的自定义地图工程");
        ImGui::Separator();
        ImGui::InputText("地图名称", st.wizMapNameBuf, sizeof(st.wizMapNameBuf));
        ImGui::Text("快捷尺寸:");
        static constexpr int kPresets[6] = {64, 128, 256, 512, 720, 1024};
        for (int i = 0; i < 6; ++i) {
            ImGui::SameLine();
            if (ImGui::SmallButton(std::format("{}x{}", kPresets[i], kPresets[i]).c_str())) {
                st.wizWidth = st.wizHeight = kPresets[i];
            }
        }
        ImGui::SliderInt("宽度 (格)", &st.wizWidth, 16, 1024);
        ImGui::SliderInt("高度 (格)", &st.wizHeight, 16, 1024);
        static const char* kTerPresets[] = {"平坦草地", "平原缓坡", "山地峡谷", "冰雪高原", "熔火裂谷", "湖心岛屿"};
        static const char* kEnvPresets[] = {"艾尔文晴昼", "暮色黄昏", "冬泉雪夜", "熔火裂谷", "迷雾雨林"};
        ImGui::Combo("初始地形模板", &st.wizTerrainPreset, kTerPresets, 6);
        ImGui::Combo("初始大气环境", &st.wizEnvPreset, kEnvPresets, 5);
        ImGui::Checkbox("自动生成地图四周边界悬崖墙", &st.wizBorderWall);
        ImGui::Separator();
        if (ImGui::Button("创建地图", ImVec2(140, 0))) {
            std::string nm = st.wizMapNameBuf;
            st.project = MapProject::CreateBlankMap(st.schemaDir, nm, st.wizWidth, st.wizHeight,
                                                    st.wizTerrainPreset, st.wizEnvPreset, st.wizBorderWall);
            // Name the project directory after the map so same-sized maps don't overwrite each other.
            std::string slug = "custom_map_";
            for (char c : nm) {
                if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') slug.push_back(c);
                else if (c != ' ') slug.push_back('_');
            }
            if (slug == "custom_map_") slug += std::to_string(st.wizWidth) + "x" + std::to_string(st.wizHeight);
            const auto mapsRoot = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps";
            auto uniqueSlug = slug;
            for (int suffix = 2; std::filesystem::exists(mapsRoot / uniqueSlug); ++suffix) {
                uniqueSlug = slug + "_" + std::to_string(suffix);
            }
            st.projectDir = mapsRoot / uniqueSlug;
            st.exportWmapPath = mapsRoot / (uniqueSlug + ".wmap");
            st.applyProjectLoaded(std::format("已通过向导创建新地图《{}》({}x{})", nm, st.wizWidth, st.wizHeight));
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(100, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // 2. Map Properties & Resize Modal
    static ImGuiID metaEditItem = 0;
    static ImGuiID optEditItem = 0;
    if (st.showMapPropsModal) {
        ImGui::OpenPopup("地图属性与尺寸设置");
        st.showMapPropsModal = false;
    }
    if (ImGui::BeginPopupModal("地图属性与尺寸设置", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        struct MapMetaSnapshot {
            std::string name, author, description, victoryCondition;
            int32_t maxPlayers, teamCount, startingGold, startingLumber;
            uint64_t rngSeed;
            int32_t heroMaxLevel, openWorldHeroMaxLevel, maxPartyCompanions, creepUpgradeIntervalSec;
            int32_t startingSkillPoints, startingTalentPoints, skillPointsPerLevel, talentPointsPerLevel, talentResetCostGold;
            float cameraThirdPersonDistance, cameraPanSpeed;
            bool forceClassHall, allowCheats;
            std::string dungeonReviveClass;
        };
        auto captureMeta = [&]() -> MapMetaSnapshot {
            return {st.project.name, st.project.author, st.project.description, st.project.victoryCondition,
                    st.project.maxPlayers, st.project.teamCount, st.project.startingGold, st.project.startingLumber,
                    st.project.rngSeed, st.project.heroMaxLevel, st.project.openWorldHeroMaxLevel,
                    st.project.maxPartyCompanions, st.project.creepUpgradeIntervalSec,
                    st.project.startingSkillPoints, st.project.startingTalentPoints,
                    st.project.skillPointsPerLevel, st.project.talentPointsPerLevel,
                    st.project.talentResetCostGold,
                    st.project.cameraThirdPersonDistance, st.project.cameraPanSpeed,
                    st.project.forceClassHall, st.project.allowCheats, st.project.dungeonReviveClass};
        };
        static MapMetaSnapshot metaBefore;
        const MapMetaSnapshot metaFrameBefore = captureMeta();
        auto commitMetaEdit = [&](const MapMetaSnapshot& before, const MapMetaSnapshot& after) {
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                "修改地图属性",
                [&st, after]() {
                    st.project.name = after.name; st.project.author = after.author; st.project.description = after.description;
                    st.project.victoryCondition = after.victoryCondition; st.project.maxPlayers = after.maxPlayers;
                    st.project.teamCount = after.teamCount; st.project.startingGold = after.startingGold;
                    st.project.startingLumber = after.startingLumber; st.project.rngSeed = after.rngSeed;
                    st.project.heroMaxLevel = after.heroMaxLevel;
                    st.project.openWorldHeroMaxLevel = after.openWorldHeroMaxLevel;
                    st.project.maxPartyCompanions = after.maxPartyCompanions;
                    st.project.creepUpgradeIntervalSec = after.creepUpgradeIntervalSec;
                    st.project.startingSkillPoints = after.startingSkillPoints;
                    st.project.startingTalentPoints = after.startingTalentPoints;
                    st.project.skillPointsPerLevel = after.skillPointsPerLevel;
                    st.project.talentPointsPerLevel = after.talentPointsPerLevel;
                    st.project.talentResetCostGold = after.talentResetCostGold;
                    st.project.cameraThirdPersonDistance = after.cameraThirdPersonDistance;
                    st.project.cameraPanSpeed = after.cameraPanSpeed;
                    st.project.forceClassHall = after.forceClassHall;
                    st.project.allowCheats = after.allowCheats;
                    st.project.dungeonReviveClass = after.dungeonReviveClass;
                    st.projectDirty = true;
                },
                [&st, before]() {
                    st.project.name = before.name; st.project.author = before.author; st.project.description = before.description;
                    st.project.victoryCondition = before.victoryCondition; st.project.maxPlayers = before.maxPlayers;
                    st.project.teamCount = before.teamCount; st.project.startingGold = before.startingGold;
                    st.project.startingLumber = before.startingLumber; st.project.rngSeed = before.rngSeed;
                    st.project.heroMaxLevel = before.heroMaxLevel;
                    st.project.openWorldHeroMaxLevel = before.openWorldHeroMaxLevel;
                    st.project.maxPartyCompanions = before.maxPartyCompanions;
                    st.project.creepUpgradeIntervalSec = before.creepUpgradeIntervalSec;
                    st.project.startingSkillPoints = before.startingSkillPoints;
                    st.project.startingTalentPoints = before.startingTalentPoints;
                    st.project.skillPointsPerLevel = before.skillPointsPerLevel;
                    st.project.talentPointsPerLevel = before.talentPointsPerLevel;
                    st.project.talentResetCostGold = before.talentResetCostGold;
                    st.project.cameraThirdPersonDistance = before.cameraThirdPersonDistance;
                    st.project.cameraPanSpeed = before.cameraPanSpeed;
                    st.project.forceClassHall = before.forceClassHall;
                    st.project.allowCheats = before.allowCheats;
                    st.project.dungeonReviveClass = before.dungeonReviveClass;
                    st.projectDirty = true;
                }
            ));
            st.projectDirty = true;
        };
        auto trackMeta = [&]() {
            if (ImGui::IsItemEdited()) st.projectDirty = true;
            TrackImGuiWidgetEdit(metaEditItem, metaBefore, metaFrameBefore, captureMeta(), commitMetaEdit);
        };

        char nameBuf[128]{}; std::strncpy(nameBuf, st.project.name.c_str(), sizeof(nameBuf) - 1);
        if (ImGui::InputText("地图名称", nameBuf, sizeof(nameBuf))) { st.project.name = nameBuf; st.projectDirty = true; } trackMeta();
        char authorBuf[128]{}; std::strncpy(authorBuf, st.project.author.c_str(), sizeof(authorBuf) - 1);
        if (ImGui::InputText("作者", authorBuf, sizeof(authorBuf))) { st.project.author = authorBuf; st.projectDirty = true; } trackMeta();
        char descBuf[256]{}; std::strncpy(descBuf, st.project.description.c_str(), sizeof(descBuf) - 1);
        if (ImGui::InputTextMultiline("地图简介", descBuf, sizeof(descBuf), ImVec2(320, 56))) { st.project.description = descBuf; st.projectDirty = true; } trackMeta();

        ImGui::Separator();
        ImGui::TextColored({0.45f, 0.88f, 1.0f, 1.0f}, "玩家、队伍、初始资源与胜利条件");
        if (ImGui::SliderInt("最大玩家数", &st.project.maxPlayers, 1, 12)) st.projectDirty = true; trackMeta();
        if (ImGui::SliderInt("队伍数量", &st.project.teamCount, 1, 4)) st.projectDirty = true; trackMeta();
        if (ImGui::InputInt("初始金币", &st.project.startingGold, 50, 200)) st.projectDirty = true; trackMeta();
        if (ImGui::InputInt("初始木材", &st.project.startingLumber, 50, 200)) st.projectDirty = true; trackMeta();

        static const char* kVicKeys[] = {"defeat_boss", "survive_waves", "destroy_base", "custom"};
        static const char* kVicLabels[] = {"击败最终 Boss", "守住全部波次", "摧毁敌方主城", "自定义脚本触发"};
        int vIdx = 0;
        for (int i = 0; i < 4; ++i) if (st.project.victoryCondition == kVicKeys[i]) vIdx = i;
        if (ImGui::Combo("胜利条件", &vIdx, kVicLabels, 4)) {
            st.project.victoryCondition = kVicKeys[vIdx];
            st.projectDirty = true;
        } trackMeta();

        ImGui::Separator();
        ImGui::TextColored({0.55f, 0.95f, 0.65f, 1.0f}, "玩法规则（WE: Gameplay Constants）");
        if (ImGui::InputInt("英雄等级上限", &st.project.heroMaxLevel, 5, 10)) {
            st.project.heroMaxLevel = std::clamp(st.project.heroMaxLevel, 1, 200);
            if (st.project.openWorldHeroMaxLevel > st.project.heroMaxLevel)
                st.project.openWorldHeroMaxLevel = st.project.heroMaxLevel;
            st.projectDirty = true;
        } trackMeta();
        if (ImGui::InputInt("开放地图等级上限", &st.project.openWorldHeroMaxLevel, 5, 10)) {
            st.project.openWorldHeroMaxLevel = std::clamp(st.project.openWorldHeroMaxLevel, 1, st.project.heroMaxLevel);
            st.projectDirty = true;
        } trackMeta();
        if (ImGui::InputInt("队伍辅助英雄上限", &st.project.maxPartyCompanions, 1, 1)) {
            st.project.maxPartyCompanions = std::clamp(st.project.maxPartyCompanions, 0, 8);
            st.projectDirty = true;
        } trackMeta();
        if (ImGui::InputInt("野怪升级间隔 (秒)", &st.project.creepUpgradeIntervalSec, 10, 30)) {
            st.project.creepUpgradeIntervalSec = std::clamp(st.project.creepUpgradeIntervalSec, 1, 3600);
            st.projectDirty = true;
        } trackMeta();
        if (ImGui::InputInt("初始技能点", &st.project.startingSkillPoints, 1, 1)) {
            st.project.startingSkillPoints = std::clamp(st.project.startingSkillPoints, 0, 50);
            st.projectDirty = true;
        } trackMeta();
        if (ImGui::InputInt("初始天赋点", &st.project.startingTalentPoints, 1, 1)) {
            st.project.startingTalentPoints = std::clamp(st.project.startingTalentPoints, 0, 50);
            st.projectDirty = true;
        } trackMeta();
        if (ImGui::InputInt("每级技能点", &st.project.skillPointsPerLevel, 1, 1)) {
            st.project.skillPointsPerLevel = std::clamp(st.project.skillPointsPerLevel, 0, 10);
            st.projectDirty = true;
        } trackMeta();
        if (ImGui::InputInt("每级天赋点", &st.project.talentPointsPerLevel, 1, 1)) {
            st.project.talentPointsPerLevel = std::clamp(st.project.talentPointsPerLevel, 0, 10);
            st.projectDirty = true;
        } trackMeta();
        if (ImGui::InputInt("洗点金币 (0=免费)", &st.project.talentResetCostGold, 10, 100)) {
            st.project.talentResetCostGold = std::clamp(st.project.talentResetCostGold, 0, 100000);
            st.projectDirty = true;
        } trackMeta();
        if (ImGui::SliderFloat("第三人称相机距离", &st.project.cameraThirdPersonDistance, 2.0f, 40.0f, "%.1f")) {
            st.projectDirty = true;
        } trackMeta();
        if (ImGui::SliderFloat("相机平移速度", &st.project.cameraPanSpeed, 2.0f, 80.0f, "%.1f")) {
            st.projectDirty = true;
        } trackMeta();
        if (ImGui::Checkbox("开局弹出职业殿堂 (清除地图预置英雄)", &st.project.forceClassHall)) {
            st.projectDirty = true;
        } trackMeta();
        if (ImGui::Checkbox("允许单人模式调试秘籍 (联机时自动强制禁用)", &st.project.allowCheats)) {
            st.projectDirty = true;
        } trackMeta();
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("默认开启。关闭后在导出地图的 GameClient 单人游玩中也将禁止 Cheat 指令（编辑器 PIE 内仍可调试）。");
        }
        {
            static const char* kReviveClasses[] = {"paladin", "warrior", "mage", "priest", "rogue",
                                                   "warlock", "druid", "shaman", "hunter"};
            int revIdx = 0;
            for (int i = 0; i < 9; ++i) {
                if (st.project.dungeonReviveClass == kReviveClasses[i]) { revIdx = i; break; }
            }
            ImGui::SetNextItemWidth(180.0f);
            if (ImGui::BeginCombo("副本复活默认职业", st.project.dungeonReviveClass.empty()
                                                        ? "<paladin>" : st.project.dungeonReviveClass.c_str())) {
                for (int i = 0; i < 9; ++i) {
                    if (ImGui::Selectable(kReviveClasses[i], revIdx == i)) {
                        st.project.dungeonReviveClass = kReviveClasses[i];
                        st.projectDirty = true;
                    }
                }
                ImGui::EndCombo();
            }
            trackMeta();
        }
        uint64_t seedVal = st.project.rngSeed;
        if (ImGui::InputScalar("确定性随机种子", ImGuiDataType_U64, &seedVal)) {
            st.project.rngSeed = seedVal;
            st.projectDirty = true;
        } trackMeta();

        ImGui::Separator();
        ImGui::TextColored({0.55f, 0.95f, 0.65f, 1.0f}, "地图选项：载入画面 / 可玩区域 / 镜头边界 / 初始环境");
        {
            struct MapOptionsSnapshot {
                std::string loading;
                std::string loadingImage;
                std::string hdArtPackPath;
                SandboxConfig sandboxConfig;
                bool enableFogOfWar = true;
                bool showMinimap = true;
                Rect playable, camera;
                float time = 10.0f;
                float dayLengthSec = 120.0f;
                bool timePaused = false;
                int weather = 0;
            };
            auto captureOpt = [&]() {
                MapOptionsSnapshot s;
                s.loading = st.project.loadingScreenText;
                s.loadingImage = st.project.loadingScreenImage;
                s.hdArtPackPath = st.project.hdArtPackPath;
                s.sandboxConfig = st.project.sandboxConfig;
                s.enableFogOfWar = st.project.enableFogOfWar;
                s.showMinimap = st.project.showMinimap;
                s.playable = st.project.playableRect;
                s.camera = st.project.cameraBounds;
                s.time = st.project.initialTimeOfDay;
                s.dayLengthSec = st.project.initialDayLengthSec;
                s.timePaused = st.project.initialTimePaused;
                s.weather = st.project.initialWeather;
                return s;
            };
            static MapOptionsSnapshot optBefore;
            const MapOptionsSnapshot optFrameBefore = captureOpt();
            auto commitOptEdit = [&](const MapOptionsSnapshot& before, const MapOptionsSnapshot& after) {
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "修改地图选项",
                    [&st, after]() {
                        st.project.loadingScreenText = after.loading;
                        st.project.loadingScreenImage = after.loadingImage;
                        st.project.hdArtPackPath = after.hdArtPackPath;
                        st.project.sandboxConfig = after.sandboxConfig;
                        st.project.enableFogOfWar = after.enableFogOfWar;
                        st.project.showMinimap = after.showMinimap;
                        st.renderOpts.enableFogOfWar = after.enableFogOfWar;
                        st.project.playableRect = after.playable;
                        st.project.cameraBounds = after.camera;
                        st.project.initialTimeOfDay = after.time;
                        st.project.initialDayLengthSec = after.dayLengthSec;
                        st.project.initialTimePaused = after.timePaused;
                        st.project.initialWeather = after.weather;
                        st.projectDirty = true;
                    },
                    [&st, before]() {
                        st.project.loadingScreenText = before.loading;
                        st.project.loadingScreenImage = before.loadingImage;
                        st.project.hdArtPackPath = before.hdArtPackPath;
                        st.project.sandboxConfig = before.sandboxConfig;
                        st.project.enableFogOfWar = before.enableFogOfWar;
                        st.project.showMinimap = before.showMinimap;
                        st.renderOpts.enableFogOfWar = before.enableFogOfWar;
                        st.project.playableRect = before.playable;
                        st.project.cameraBounds = before.camera;
                        st.project.initialTimeOfDay = before.time;
                        st.project.initialDayLengthSec = before.dayLengthSec;
                        st.project.initialTimePaused = before.timePaused;
                        st.project.initialWeather = before.weather;
                        st.projectDirty = true;
                    }
                ));
                st.projectDirty = true;
            };
            auto flushOptPending = [&]() {
                if (optEditItem != 0) {
                    commitOptEdit(optBefore, optFrameBefore);
                    optEditItem = 0;
                }
            };
            auto trackOpt = [&]() {
                if (ImGui::IsItemEdited()) st.projectDirty = true;
                TrackImGuiWidgetEdit(optEditItem, optBefore, optFrameBefore, captureOpt(), commitOptEdit);
            };
            char loadBuf[512]{};
            std::strncpy(loadBuf, st.project.loadingScreenText.c_str(), sizeof(loadBuf) - 1);
            if (ImGui::InputTextMultiline("载入画面文字", loadBuf, sizeof(loadBuf), ImVec2(420, 44))) {
                st.project.loadingScreenText = loadBuf;
                st.projectDirty = true;
            } trackOpt();

            {
                std::string preview = st.project.loadingScreenImage.empty() ? "（纯文字，无背景图）" : st.project.loadingScreenImage;
                ImGui::SetNextItemWidth(360);
                if (ImGui::BeginCombo("载入画面背景图", preview.c_str())) {
                    if (ImGui::Selectable("（纯文字，无背景图）", st.project.loadingScreenImage.empty())) {
                        st.project.loadingScreenImage.clear();
                        st.projectDirty = true;
                    }
                    for (const auto& ia : st.project.importedAssets) {
                        if (ia.virtualPath.empty()) continue;
                        if (ImGui::Selectable(ia.virtualPath.c_str(), ia.virtualPath == st.project.loadingScreenImage)) {
                            st.project.loadingScreenImage = ia.virtualPath;
                            st.projectDirty = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                ImGui::TextDisabled("从导入资源选择（PNG/JPG/BMP）");
            } trackOpt();

            Rect pr = st.project.effectivePlayableRect();
            float prv[4] = {pr.minX, pr.minY, pr.maxX, pr.maxY};
            ImGui::SetNextItemWidth(360);
            if (ImGui::DragFloat4("可玩区域 (x0,y0,x1,y1)", prv, 0.5f, 0.0f, 1024.0f, "%.1f")) {
                st.project.playableRect = {prv[0], prv[1], prv[2], prv[3]};
                st.projectDirty = true;
            } trackOpt();
            ImGui::SameLine();
            if (ImGui::SmallButton("重置为全图")) {
                flushOptPending();
                MapOptionsSnapshot before = captureOpt();
                st.project.playableRect = {0.0f, 0.0f, st.project.terrain.worldWidth(), st.project.terrain.worldHeight()};
                st.projectDirty = true;
                MapOptionsSnapshot after = captureOpt();
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "重置可玩区域为全图",
                    [&st, after]() {
                        st.project.playableRect = after.playable;
                        st.projectDirty = true;
                    },
                    [&st, before]() {
                        st.project.playableRect = before.playable;
                        st.projectDirty = true;
                    }
                ));
            }

            Rect cb = st.project.effectiveCameraBounds();
            float cbv[4] = {cb.minX, cb.minY, cb.maxX, cb.maxY};
            ImGui::SetNextItemWidth(360);
            if (ImGui::DragFloat4("镜头边界 (x0,y0,x1,y1)", cbv, 0.5f, 0.0f, 1024.0f, "%.1f")) {
                st.project.cameraBounds = {cbv[0], cbv[1], cbv[2], cbv[3]};
                st.projectDirty = true;
            } trackOpt();
            ImGui::SameLine();
            if (ImGui::SmallButton("同可玩区域")) {
                flushOptPending();
                MapOptionsSnapshot before = captureOpt();
                st.project.cameraBounds = st.project.effectivePlayableRect();
                st.projectDirty = true;
                MapOptionsSnapshot after = captureOpt();
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "镜头边界同步可玩区域",
                    [&st, after]() {
                        st.project.cameraBounds = after.camera;
                        st.projectDirty = true;
                    },
                    [&st, before]() {
                        st.project.cameraBounds = before.camera;
                        st.projectDirty = true;
                    }
                ));
            }

            ImGui::SetNextItemWidth(220);
            if (ImGui::SliderFloat("初始时间 (小时)", &st.project.initialTimeOfDay, 0.0f, 24.0f, "%.1f h")) st.projectDirty = true;
            trackOpt();
            ImGui::SetNextItemWidth(220);
            if (ImGui::SliderFloat("昼夜周期 (秒/24h)", &st.project.initialDayLengthSec, 15.0f, 1800.0f, "%.0f s")) st.projectDirty = true;
            trackOpt();
            ImGui::SameLine();
            if (ImGui::Checkbox("暂停昼夜循环", &st.project.initialTimePaused)) st.projectDirty = true;
            trackOpt();
            static const char* kWeatherLabels[] = {"晴朗", "降雨", "降雪", "浓雾"};
            ImGui::SetNextItemWidth(160);
            if (ImGui::Combo("初始天气", &st.project.initialWeather, kWeatherLabels, 4)) st.projectDirty = true;
            trackOpt();

            if (ImGui::Checkbox("默认开启战争迷雾", &st.project.enableFogOfWar)) {
                st.renderOpts.enableFogOfWar = st.project.enableFogOfWar;
                st.projectDirty = true;
            } trackOpt();
            ImGui::SameLine();
            if (ImGui::Checkbox("显示右上角小地图", &st.project.showMinimap)) {
                st.projectDirty = true;
            } trackOpt();

            {
                char hdBuf[260]{};
                std::strncpy(hdBuf, st.project.hdArtPackPath.c_str(), sizeof(hdBuf) - 1);
                ImGui::SetNextItemWidth(280);
                if (ImGui::InputTextWithHint("高清美术包路径", "留空=默认 assets/wce_hd_art.wmap，none=禁用", hdBuf, sizeof(hdBuf))) {
                    st.project.hdArtPackPath = hdBuf;
                    st.projectDirty = true;
                } trackOpt();
                ImGui::SameLine();
                if (ImGui::SmallButton("默认##hddef")) {
                    flushOptPending();
                    MapOptionsSnapshot before = captureOpt();
                    st.project.hdArtPackPath.clear();
                    commitOptEdit(before, captureOpt());
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("禁用##hdnone")) {
                    flushOptPending();
                    MapOptionsSnapshot before = captureOpt();
                    st.project.hdArtPackPath = "none";
                    commitOptEdit(before, captureOpt());
                }
            }

            if (ImGui::TreeNode("Lua 脚本沙箱配额 (SandboxConfig)")) {
                int memMb = static_cast<int>(std::clamp<std::size_t>(
                    st.project.sandboxConfig.maxMemoryBytes / (1024u * 1024u), 1u, 256u));
                ImGui::SetNextItemWidth(180);
                if (ImGui::SliderInt("Lua 内存上限 (MB)", &memMb, 1, 256)) {
                    st.project.sandboxConfig.maxMemoryBytes = static_cast<std::size_t>(memMb) * 1024u * 1024u;
                    st.projectDirty = true;
                } trackOpt();
                ImGui::SetNextItemWidth(180);
                if (ImGui::InputInt("单次恢复指令上限", &st.project.sandboxConfig.maxInstructionsPerResume, 50000, 100000)) {
                    st.project.sandboxConfig.maxInstructionsPerResume =
                        std::clamp(st.project.sandboxConfig.maxInstructionsPerResume, 10000, 10000000);
                    st.projectDirty = true;
                } trackOpt();
                ImGui::SetNextItemWidth(180);
                if (ImGui::SliderInt("最大事件递归深度", &st.project.sandboxConfig.maxEventRecursionDepth, 4, 256)) {
                    st.projectDirty = true;
                } trackOpt();
                if (ImGui::SmallButton("恢复默认配额")) {
                    flushOptPending();
                    MapOptionsSnapshot before = captureOpt();
                    st.project.sandboxConfig = SandboxConfig{};
                    commitOptEdit(before, captureOpt());
                }
                ImGui::TreePop();
            }
        }

        ImGui::Separator();
        ImGui::TextColored({1.0f, 0.85f, 0.3f, 1.0f}, "地图尺寸与边界调整 (当前 %dx%d)",
                           st.project.terrain.width(), st.project.terrain.height());
        ImGui::SliderInt("目标宽度", &st.resizeMapW, 16, 1024);
        ImGui::SliderInt("目标高度", &st.resizeMapH, 16, 1024);
        if (ImGui::Button("保留地形数据调整尺寸")) {
            int newW = st.resizeMapW, newH = st.resizeMapH;
            const float ts = st.project.terrain.tileSize();
            const float newWorldW = static_cast<float>(newW) * ts;
            const float newWorldH = static_cast<float>(newH) * ts;
            const int curW = st.project.terrain.width(), curH = st.project.terrain.height();
            // Count authored content that would fall outside the new bounds so shrinking is never silent.
            int outUnits = 0, outDoodads = 0, outInters = 0, outRegions = 0, outCams = 0;
            int outSlots = 0, outCamps = 0, outWaves = 0, outAi = 0, outNav = 0, outBgm = 0;
            const int outCountTotal = [&]() {
                if (!(newW < curW || newH < curH)) return 0;
                const float oldW = st.project.terrain.worldWidth(), oldH = st.project.terrain.worldHeight();
                if (!(newWorldW < oldW || newWorldH < oldH)) return 0;
                auto outside = [&](float x, float y) {
                    return x < -0.001f || y < -0.001f || x > newWorldW + 0.001f || y > newWorldH + 0.001f;
                };
                auto outsideRect = [&](const Rect& r) {
                    return r.minX < -0.001f || r.minY < -0.001f || r.maxX > newWorldW + 0.001f || r.maxY > newWorldH + 0.001f;
                };
                for (const auto& u : st.project.terrain.unitPlacements()) if (outside(u.x, u.y)) ++outUnits;
                for (const auto& d : st.project.terrain.doodads()) if (outside(d.x, d.y)) ++outDoodads;
                for (const auto& in : st.project.interactables) if (outside(in.pos.x, in.pos.y)) ++outInters;
                for (const auto& r : st.project.terrain.regions()) if (outsideRect(r.bounds)) ++outRegions;
                for (const auto& cp : st.project.terrain.cameraPresets()) if (outside(cp.target.x, cp.target.z)) ++outCams;
                for (const auto& ps : st.project.playerSlots) if (outside(ps.startPos.x, ps.startPos.y)) ++outSlots;
                for (const auto& cc : st.project.creepCamps) {
                    bool hit = outside(cc.pos.x, cc.pos.y);
                    for (const auto& wp : cc.patrolWaypoints) if (outside(wp.x, wp.y)) { hit = true; break; }
                    if (hit) ++outCamps;
                }
                for (const auto& wv : st.project.waves) {
                    if (outside(wv.spawnPos.x, wv.spawnPos.y) || outside(wv.targetPos.x, wv.targetPos.y)) ++outWaves;
                }
                for (const auto& ai : st.project.aiPlayers) if (outside(ai.attackTargetPos.x, ai.attackTargetPos.y)) ++outAi;
                for (const auto& nl : st.project.navBridges) {
                    if (outside(nl.fromPos.x, nl.fromPos.y) || outside(nl.toPos.x, nl.toPos.y)) ++outNav;
                }
                for (const auto& bz : st.project.bgmZones) {
                    for (const auto& r : st.project.terrain.regions()) {
                        if (r.id == bz.regionId && outsideRect(r.bounds)) { ++outBgm; break; }
                    }
                }
                return outUnits + outDoodads + outInters + outRegions + outCams + outSlots + outCamps + outWaves + outAi + outNav + outBgm;
            }();
            const int outCount = outCountTotal;
            auto doResize = [&st, newW, newH, newWorldW, newWorldH]() {
                std::string beforeJson = st.project.terrain.toJson();
                const Rect beforePlayable = st.project.playableRect;
                const Rect beforeCamera = st.project.cameraBounds;
                st.project.terrain.resizePreserve(newW, newH);
                std::string afterJson = st.project.terrain.toJson();
                auto clampRect = [newWorldW, newWorldH](Rect r) {
                    if (r.maxX <= r.minX && r.maxY <= r.minY) return r; // zero rect = "unset / fall back to whole terrain"
                    r.minX = std::clamp(r.minX, 0.0f, newWorldW);
                    r.maxX = std::clamp(r.maxX, 0.0f, newWorldW);
                    r.minY = std::clamp(r.minY, 0.0f, newWorldH);
                    r.maxY = std::clamp(r.maxY, 0.0f, newWorldH);
                    if (r.maxX <= r.minX) r.maxX = std::min(newWorldW, r.minX + 1.0f);
                    if (r.maxY <= r.minY) r.maxY = std::min(newWorldH, r.minY + 1.0f);
                    return r;
                };
                const Rect afterPlayable = clampRect(st.project.playableRect);
                const Rect afterCamera = clampRect(st.project.cameraBounds);
                st.project.playableRect = afterPlayable;
                st.project.cameraBounds = afterCamera;
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    std::format("调整地图尺寸为 {}x{}", newW, newH),
                    [&st, afterJson, afterPlayable, afterCamera]() {
                        st.project.terrain.fromJson(afterJson);
                        st.project.playableRect = afterPlayable;
                        st.project.cameraBounds = afterCamera;
                        st.renderer.uploadTerrain(st.project.terrain);
                        st.projectDirty = true;
                    },
                    [&st, beforeJson, beforePlayable, beforeCamera]() {
                        st.project.terrain.fromJson(beforeJson);
                        st.project.playableRect = beforePlayable;
                        st.project.cameraBounds = beforeCamera;
                        st.renderer.uploadTerrain(st.project.terrain);
                        st.projectDirty = true;
                    }
                ));
                st.renderer.uploadTerrain(st.project.terrain);
                st.runValidation();
                st.projectDirty = true;
                st.statusBanner = std::format("已调整地图尺寸至 {}x{} (保留已有地形)", newW, newH);
            };
            if (outCount > 0) {
                std::string detail;
                auto addPart = [&](const char* label, int n) {
                    if (n <= 0) return;
                    if (!detail.empty()) detail += "、";
                    detail += std::format("{} {}", label, n);
                };
                addPart("单位", outUnits); addPart("装饰物", outDoodads); addPart("交互物", outInters);
                addPart("区域", outRegions); addPart("镜头预设", outCams); addPart("玩家出生点", outSlots);
                addPart("野怪营地", outCamps); addPart("进攻波次", outWaves); addPart("AI 目标点", outAi);
                addPart("导航桥", outNav); addPart("BGM 区域", outBgm);
                st.requestConfirm("缩小地图确认",
                    std::format("缩小到 {}x{} 会让 {} 项已摆放内容超出新地图边界（{}）。\n"
                                "这些内容的坐标不会被自动裁剪或迁移，确认后将保留原坐标并位于地图外；请确认后手动移动/删除，或取消并先调整它们。确定继续吗？",
                                newW, newH, outCount, detail),
                    [doResize]() { doResize(); });
            } else {
                doResize();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("生成边界悬崖墙")) {
            auto beforeSnap = st.project.terrain.captureGridSnapshot();
            st.project.terrain.applyBorderWall(st.borderWallMargin, 2, true);
            auto delta = st.project.terrain.captureGridDelta(beforeSnap);
            if (!delta.empty()) {
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "生成地图边界墙",
                    [&st, delta]() { st.project.terrain.applyGridDelta(delta, true); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; },
                    [&st, delta]() { st.project.terrain.applyGridDelta(delta, false); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; }
                ));
                st.renderer.uploadTerrain(st.project.terrain);
                st.projectDirty = true;
            }
        }
        ImGui::Separator();
        if (ImGui::Button("完成并关闭", ImVec2(140, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    } else {
        // Modal was dismissed without an edit-commit (Esc / close button): drop the stale
        // before-snapshot so the next session records a fresh one.
        metaEditItem = 0;
        optEditItem = 0;
    }

    // 3. Save As Modal
    static bool requestCloseSaveAsModal = false;
    if (st.showSaveAsModal) {
        ImGui::OpenPopup("另存为工程目录");
        st.showSaveAsModal = false;
    }
    if (ImGui::BeginPopupModal("另存为工程目录", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::InputText("目标目录路径", st.saveAsDirBuf, sizeof(st.saveAsDirBuf));
        if (ImGui::Button("保存", ImVec2(120, 0))) {
            std::filesystem::path dst(st.saveAsDirBuf);
            if (dst.empty()) {
                st.statusBanner = "另存失败: 目标目录为空";
            } else {
                auto doSaveAs = [&st, dst]() {
                    std::string err;
                    if (st.saveProjectTo(dst, &err)) {
                        st.projectDir = dst;
                        st.exportWmapPath = dst.parent_path() / (dst.filename().string() + ".wmap");
                        st.resolveAutosaveDir();
                        st.recordRecentProject(dst);
                        st.statusBanner = "已另存工程至: " + dst.string();
                        st.showSaveAsModal = false;
                        // Defer closing the Save As modal to its own popup scope; closing it from the
                        // nested overwrite-confirm message in the same frame corrupts the modal stack.
                        requestCloseSaveAsModal = true;
                    } else {
                        st.statusBanner = "另存失败: " + err;
                    }
                };
                std::error_code ec;
                if (std::filesystem::exists(dst / "map.json", ec)) {
                    st.requestConfirm("另存为覆盖确认",
                        "目标目录已存在 map.json，继续另存将覆盖其中的工程文件：\n" + dst.string() + "\n确定覆盖吗？", doSaveAs);
                } else {
                    doSaveAs();
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(100, 0))) ImGui::CloseCurrentPopup();
        if (requestCloseSaveAsModal) {
            requestCloseSaveAsModal = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // 4. Shortcuts Reference Modal
    if (st.showShortcutsModal) {
        ImGui::OpenPopup("快捷键一览与操作帮助");
        st.showShortcutsModal = false;
    }
    if (ImGui::BeginPopupModal("快捷键一览与操作帮助", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        // Rebind capture: the next key pressed becomes the new binding for keyCaptureAction.
        if (!st.keyCaptureAction.empty()) {
            for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k) {
                if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(k), false)) {
                    st.setBoundKey(st.keyCaptureAction.c_str(), k);
                    st.statusBanner = std::string("快捷键已绑定: ") + ImGui::GetKeyName(static_cast<ImGuiKey>(k));
                    st.keyCaptureAction.clear();
                    break;
                }
            }
            ImGui::TextColored({1.0f, 0.85f, 0.35f, 1.0f}, "请按下新的按键... (Esc 取消)");
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) st.keyCaptureAction.clear();
        }
        if (ImGui::BeginTable("ShortcutTbl", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg, ImVec2(480, 320))) {
            ImGui::TableSetupColumn("快捷键", ImGuiTableColumnFlags_WidthFixed, 165.0f);
            ImGui::TableSetupColumn("功能说明");
            ImGui::TableHeadersRow();
            const std::pair<const char*, const char*> rows[] = {
                {"Ctrl + N / Ctrl + S", "新建地图向导 / 保存工程"},
                {"Ctrl + Z / Ctrl + Y", "撤销 / 重做（覆盖主要编辑操作）"},
                {"Ctrl + C / V / D", "复制 / 粘贴 / 克隆选中对象（单位、装饰物、交互物、物品、区域、镜头）"},
                {"Delete", "删除全部选中的对象（单位、装饰物、交互物、物品、区域、镜头）"},
                {"W A S D / 方向键", "平移相机（按住 Shift 加速，自由飞行时 E/C 升降）"},
                {"中键拖拽 / 右键拖拽 / 滚轮", "旋转视角 / 平移镜头 / 缩放距离"},
                {"F / Home / O", "聚焦选中对象 / 鸟瞰全图 / 切换正交俯视"},
                {"Alt + 1..9", "平滑跳转至对应热键的镜头预设"},
                {"Q / G / R / K", "选择工具 / 移动 Gizmo / 旋转 Gizmo(或摆放旋转) / 缩放 Gizmo"},
                {"1 / 2 / 3 / 4 / 5 / 6 / 7 / -", "抬高 / 降低 / 平滑 / 平整 / 噪声 / 斜坡 / 升崖 / 降崖"},
                {"U / T / V / B / C / P", "摆放单位 / 摆放装饰物 / 摆放可破坏物 / 绘制区域 / 镜头预设工具 / 点画巡逻点"},
                {"[ / ]", "减小 / 增大地形笔刷半径"},
                {"Shift + 左键 / 空地拖拽", "多选加选 / 框选区域内全部对象"},
                {"视口右键点击", "打开上下文快捷操作菜单"},
                {"F5 / F6 / F1", "启动或继续试玩 (PIE) / 重启试玩(热重载) / 打开本帮助"},
                {"F9", "打包当前工程并在 GameClient 中测试地图"},
                {"F4", "切换寻路贴图叠加（阻挡/水面/悬崖）"}
            };
            for (const auto& [k, v] : rows) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0); ImGui::TextColored({1.0f, 0.85f, 0.35f, 1.0f}, "%s", k);
                ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(v);
            }
            ImGui::EndTable();
        }
        ImGui::Separator();
        ImGui::TextDisabled("可重绑定快捷键 (点击按钮后按下新按键)");
        struct RebindRow { const char* action; const char* label; ImGuiKey def; };
        const RebindRow rebindRows[] = {
            {"pie_start", "启动/继续试玩", ImGuiKey_F5},
            {"pie_restart", "重启试玩 (热重载)", ImGuiKey_F6},
            {"test_map", "打包并在游戏内测试", ImGuiKey_F9},
            {"pathing_overlay", "寻路贴图叠加", ImGuiKey_F4},
            {"help", "打开快捷键帮助", ImGuiKey_F1},
        };
        for (const auto& rr : rebindRows) {
            const ImGuiKey curKey = st.boundKey(rr.action, rr.def);
            ImGui::PushID(rr.action);
            ImGui::Text("%s: %s", rr.label, ImGui::GetKeyName(curKey));
            ImGui::SameLine();
            if (ImGui::SmallButton("改键##rebind")) {
                st.keyCaptureAction = rr.action;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("恢复默认##rebinddef")) {
                st.keyBindings.erase(rr.action);
                st.saveKeyBindings();
            }
            ImGui::PopID();
        }
        if (ImGui::Button("关闭", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // 5. Generic Confirmation Modal
    if (st.showConfirmModal) {
        ImGui::OpenPopup("操作确认");
        st.showConfirmModal = false;
    }
    if (ImGui::BeginPopupModal("操作确认", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextColored({1.0f, 0.75f, 0.3f, 1.0f}, "%s", st.confirmTitle.c_str());
        ImGui::Separator();
        ImGui::TextWrapped("%s", st.confirmMessage.c_str());
        ImGui::Spacing();
        if (ImGui::Button("确认执行", ImVec2(120, 0))) {
            if (st.confirmAction) st.confirmAction();
            st.confirmAction = nullptr;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(100, 0))) {
            st.confirmAction = nullptr;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // 5.5 Exit Confirmation Modal (Save / Discard / Cancel)
    if (st.showExitModal) {
        ImGui::OpenPopup("退出编辑器");
        st.showExitModal = false;
    }
    if (ImGui::BeginPopupModal("退出编辑器", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextColored({1.0f, 0.75f, 0.3f, 1.0f}, "当前工程有未保存的修改");
        ImGui::Separator();
        ImGui::TextWrapped("关闭编辑器前是否保存对工程 %s 的修改？", st.projectDir.string().c_str());
        ImGui::Spacing();
        if (ImGui::Button("保存并退出", ImVec2(120, 0))) {
            std::string err;
            if (st.saveProjectTo(st.projectDir, &err)) {
                st.recordRecentProject(st.projectDir);
                st.statusBanner = "已保存工程至 " + st.projectDir.string();
                st.closeConfirmed = true;
                ImGui::CloseCurrentPopup();
            } else {
                st.statusBanner = "保存失败: " + err;
                Logger::Instance().error("编辑器", "退出前保存工程失败: {}", err);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("不保存退出", ImVec2(120, 0))) {
            st.closeConfirmed = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(80, 0))) {
            st.closeConfirmed = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // 6. Crash Recovery Modal
    if (st.showCrashRecoveryModal) {
        ImGui::OpenPopup("发现自动保存备份");
        st.showCrashRecoveryModal = false;
    }
    if (ImGui::BeginPopupModal("发现自动保存备份", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("检测到上次会话的自动保存备份 (%s)。是否恢复该备份工程？", st.autosaveDir.string().c_str());
        std::string originName;
        std::string backupTime;
        try {
            std::ifstream ifs(st.autosaveDir / "autosave_origin.txt");
            if (ifs) {
                json origin = json::parse(ifs, nullptr, false);
                if (origin.is_object()) originName = origin.value("projectName", std::string());
            }
        } catch (...) {}
        {
            std::error_code ec;
            auto ft = std::filesystem::last_write_time(st.autosaveDir / "map.json", ec);
            if (!ec) {
                const std::time_t tt = std::chrono::system_clock::to_time_t(
                    std::chrono::system_clock::now() + (ft - std::filesystem::file_time_type::clock::now()));
                std::tm tmv{};
#if defined(_WIN32)
                localtime_s(&tmv, &tt);
#else
                localtime_r(&tt, &tmv);
#endif
                char buf[32]{};
                std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tmv);
                backupTime = buf;
            }
        }
        if (!originName.empty()) ImGui::Text("备份所属工程: %s", originName.c_str());
        if (!backupTime.empty()) ImGui::Text("备份时间: %s", backupTime.c_str());
        ImGui::Spacing();
        if (ImGui::Button("恢复自动备份", ImVec2(140, 0))) {
            MapProject recovered;
            std::string err;
            if (recovered.loadFromDirectory(st.autosaveDir, st.schemaDir, &err)) {
                // Restore the original project directory recorded at autosave time; otherwise recover into a fresh folder.
                bool restoredOrigin = false;
                try {
                    std::ifstream ifs(st.autosaveDir / "autosave_origin.txt");
                    if (ifs) {
                        json origin = json::parse(ifs, nullptr, false);
                        if (origin.is_object()) {
                            std::filesystem::path originDir(origin.value("projectDir", std::string()));
                            std::filesystem::path originWmap(origin.value("exportWmapPath", std::string()));
                            std::error_code ec2;
                            if (!originDir.empty() && (std::filesystem::exists(originDir, ec2) || std::filesystem::create_directories(originDir, ec2))) {
                                st.projectDir = originDir;
                                st.exportWmapPath = originWmap.empty()
                                    ? originDir.parent_path() / (originDir.filename().string() + ".wmap")
                                    : originWmap;
                                restoredOrigin = true;
                            }
                        }
                    }
                } catch (...) {}
                if (!restoredOrigin) {
                    const std::time_t tt = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
                    std::tm tmv{};
#if defined(_WIN32)
                    localtime_s(&tmv, &tt);
#else
                    localtime_r(&tt, &tmv);
#endif
                    char stamp[32]{};
                    std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tmv);
                    st.projectDir = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / (std::string("_recovered_") + stamp);
                    st.exportWmapPath = st.projectDir.parent_path() / (st.projectDir.filename().string() + ".wmap");
                }
                st.project = std::move(recovered);
                st.applyProjectLoaded(restoredOrigin ? "已从自动保存备份恢复工程并还原原工程目录" : "已从自动保存备份恢复工程到新目录");
                st.projectDirty = true;
                // Keep the backup around until the restored project is saved once (see onProjectSaved()).
                st.recoveryBackupPending = true;
            } else {
                st.statusBanner = "恢复失败: " + err;
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("忽略并清理备份", ImVec2(150, 0))) {
            std::error_code ec;
            std::filesystem::remove_all(st.autosaveDir, ec);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("稍后再说", ImVec2(90, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

} // namespace wce::editor
