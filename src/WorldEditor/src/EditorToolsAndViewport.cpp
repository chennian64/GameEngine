#include "WorldEditor/EditorState.hpp"
#include "WowUi/WowBuffBar.hpp"
#include "RenderCore/CustomUiRenderer.hpp"
#include "RenderCore/HdArtPack.hpp"
#include "SimCore/NavMeshAndRvo.hpp"

#include "SimCore/AudioOcclusion.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <set>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#endif

namespace wce::editor {

namespace {

std::optional<std::filesystem::path> PickHeightmapOpenPath() {
#ifdef _WIN32
    wchar_t fileBuf[1024] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = L"选择高度图贴图";
    ofn.lpstrFilter = L"高度图图片 (*.png;*.bmp;*.tga;*.jpg;*.jpeg)\0*.png;*.bmp;*.tga;*.jpg;*.jpeg\0所有文件 (*.*)\0*.*\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) return std::filesystem::path(fileBuf);
#endif
    return std::nullopt;
}

std::optional<std::filesystem::path> PickHeightmapSavePath() {
#ifdef _WIN32
    wchar_t fileBuf[1024] = L"heightmap.bmp";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = 1024;
    ofn.lpstrTitle = L"导出高度图 (BMP 8位灰度, 带色阶文件头)";
    ofn.lpstrFilter = L"位图 (*.bmp)\0*.bmp\0";
    ofn.lpstrDefExt = L"bmp";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn)) return std::filesystem::path(fileBuf);
#endif
    return std::nullopt;
}

// Writes 8-bit grayscale BMP (256-entry gray palette) so WIC-based importers read exact luminance.
bool WriteGrayscaleBmp8(const std::filesystem::path& path, const std::vector<uint8_t>& gray, int32_t w, int32_t h) {
    if (w <= 0 || h <= 0 || gray.size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h)) return false;
    const uint32_t rowStride = (static_cast<uint32_t>(w) + 3u) & ~3u;
    const uint32_t imgBytes = rowStride * static_cast<uint32_t>(h);
    const uint32_t dataOffset = 14u + 40u + 1024u;
    const uint32_t fileSize = dataOffset + imgBytes;
    std::vector<uint8_t> buf(dataOffset + imgBytes, 0);
    auto put16 = [&](std::size_t o, uint16_t v) { buf[o] = v & 0xFFu; buf[o + 1] = (v >> 8) & 0xFFu; };
    auto put32 = [&](std::size_t o, uint32_t v) { buf[o] = v & 0xFFu; buf[o + 1] = (v >> 8) & 0xFFu; buf[o + 2] = (v >> 16) & 0xFFu; buf[o + 3] = (v >> 24) & 0xFFu; };
    buf[0] = 'B'; buf[1] = 'M';
    put32(2, fileSize); put32(10, dataOffset);
    put32(14, 40); put32(18, static_cast<uint32_t>(w)); put32(22, static_cast<uint32_t>(h));
    put16(26, 1); put16(28, 8); put32(30, 0); put32(34, imgBytes);
    put32(46, 256); put32(50, 256);
    for (int i = 0; i < 256; ++i) {
        const std::size_t po = 14u + 40u + static_cast<std::size_t>(i) * 4u;
        buf[po] = buf[po + 1] = buf[po + 2] = static_cast<uint8_t>(i);
        buf[po + 3] = 0;
    }
    for (int32_t y = 0; y < h; ++y) {
        const std::size_t dstRow = static_cast<std::size_t>(h - 1 - y) * rowStride;
        const std::size_t srcRow = static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
        std::memcpy(buf.data() + dataOffset + dstRow, gray.data() + srcRow, static_cast<std::size_t>(w));
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    return out.good();
}

void PushTerrainSnapshotUndo(EditorState& st, const char* label, const TerrainGridSnapshot& before) {
    const auto delta = st.project.terrain.captureGridDelta(before);
    if (delta.empty()) return;
    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
        label,
        [&st, delta]() { st.project.terrain.applyGridDelta(delta, true); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; },
        [&st, delta]() { st.project.terrain.applyGridDelta(delta, false); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; }
    ));
    st.renderer.uploadTerrain(st.project.terrain);
    st.project.terrain.rebuildWalkabilityFromCliffs();
    st.projectDirty = true;
}

} // namespace

bool DrawRefCombo(EditorState& st, const char* label, std::string& value,
                  const std::vector<std::string>& candidates, float width,
                  const char* noneLabel) {
    std::string preview = value.empty() ? std::string(noneLabel ? noneLabel : "(无)") : value;
    if (!value.empty()) {
        if (const auto* rec = st.project.objectDb.find(value)) {
            auto nv = st.project.objectDb.resolveField(rec->id, "name_key");
            if (auto* s = std::get_if<std::string>(&nv); s && !s->empty()) {
                const std::string disp = st.project.objectDb.stringTable().lookup(*s);
                if (disp != *s && !disp.empty()) preview = value + " (" + disp + ")";
            }
        }
    }
    ImGui::SetNextItemWidth(width);
    bool changed = false;
    if (ImGui::BeginCombo(label, preview.c_str())) {
        char search[128]{};
        ImGui::InputTextWithHint("##refComboSearch", "搜索 ID / 名称...", search, sizeof(search));
        ImGui::Separator();
        if (noneLabel && (search[0] == '\0' || ContainsCaseInsensitive(noneLabel, search))) {
            if (ImGui::Selectable(noneLabel, value.empty())) {
                value.clear();
                changed = true;
            }
        }
        int shown = 0;
        for (const auto& c : candidates) {
            if (c.empty()) continue;
            std::string itemLabel = c;
            if (const auto* rec = st.project.objectDb.find(c)) {
                auto nv = st.project.objectDb.resolveField(rec->id, "name_key");
                if (auto* s = std::get_if<std::string>(&nv); s && !s->empty()) {
                    const std::string disp = st.project.objectDb.stringTable().lookup(*s);
                    if (disp != *s && !disp.empty()) itemLabel += " (" + disp + ")";
                }
            }
            if (search[0] != '\0' &&
                !ContainsCaseInsensitive(itemLabel, search) &&
                !ContainsCaseInsensitive(c, search)) continue;
            if (ImGui::Selectable((itemLabel + "##" + c).c_str(), value == c)) {
                value = c;
                changed = true;
            }
            if (++shown >= 400) break;
        }
        if (shown == 0 && (search[0] != '\0')) ImGui::TextDisabled("无匹配项");
        ImGui::EndCombo();
    }
    return changed;
}

namespace {
constexpr float kPiLocal = 3.1415926535f;

// Gameplay route / overlay drag type ids (routeDragType).
enum RouteDragKind : int {
    kRouteDragNone = 0,
    kRouteDragWaveSpawn = 1,        // waves[i].spawnPos
    kRouteDragWaveTarget = 2,       // waves[i].targetPos
    kRouteDragCampPos = 3,          // creepCamps[i].pos
    kRouteDragCampWaypoint = 4,     // creepCamps[i].patrolWaypoints[subIndex]
    kRouteDragBridgeFrom = 5,       // navBridges[i].fromPos
    kRouteDragBridgeTo = 6,         // navBridges[i].toPos
    kRouteDragWaygateTarget = 7,    // interactables[i].targetPos
    kRouteDragAiAttackTarget = 8,   // aiPlayers[i].attackTargetPos
    kRouteDragUnitWaypoint = 9,     // unitPlacements[i].patrolWaypoints[subIndex]
    kRouteDragInteractRadius = 10,  // interactables[i].radius (edge handle)
    kRouteDragCameraTarget = 11,    // cameraPresets[i].target (target/eye rig drag)
    kRouteDragWaterBodyMove = 20,   // waterBodies[i].bounds move
    kRouteDragPointLightMove = 21,  // pointLights[i].pos move
    kRouteDragAmbientMove = 22      // ambientEmitters[i].pos move
};

float DistToSeg(float px, float py, float ax, float ay, float bx, float by) {
    const float vx = bx - ax, vy = by - ay;
    const float len2 = vx * vx + vy * vy;
    float t = len2 > 1e-6f ? ((px - ax) * vx + (py - ay) * vy) / len2 : 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    return std::hypot(px - (ax + vx * t), py - (ay + vy * t));
}

bool ProjectScreen(EditorState& st, Vec3 world, ImVec2 vpOrigin, float vpW, float vpH, float aspect, ImVec2& out) {
    Vec2 sn;
    if (!st.renderer.worldToScreen(world, st.camera, aspect, sn)) return false;
    out = {vpOrigin.x + sn.x * vpW, vpOrigin.y + sn.y * vpH};
    return true;
}

// Intersect a viewport mouse ray with the horizontal plane y = planeY (world XZ stored in Vec2.x/.y).
bool ScreenRayOnHorizontalPlane(EditorState& st, ImVec2 mouseScreen, ImVec2 vpOrigin, float vpW, float vpH,
                                float aspect, float planeY, Vec2& outXZ) {
    const float nx = (mouseScreen.x - vpOrigin.x) / std::max(1.0f, vpW);
    const float ny = (mouseScreen.y - vpOrigin.y) / std::max(1.0f, vpH);
    const Vec3 eye = st.camera.eyePosition();
    const Vec3 fwd = st.camera.forwardVector();
    const Vec3 right = Vec3::cross(fwd, Vec3{0.0f, 1.0f, 0.0f}).normalized();
    const Vec3 camUp = Vec3::cross(right, fwd);
    const float ndcX = nx * 2.0f - 1.0f, ndcY = 1.0f - ny * 2.0f;
    Vec3 rayOrigin = eye;
    Vec3 dir = fwd;
    if (st.camera.orthographicTopDown) {
        const float halfH = std::max(4.0f, st.camera.distance * 0.52f);
        const float halfW = halfH * std::max(0.25f, aspect);
        rayOrigin = eye + right * (ndcX * halfW) + camUp * (ndcY * halfH);
    } else {
        const float tanHalf = std::tan(std::clamp(st.camera.fovRad, 0.15f, 2.6f) * 0.5f);
        dir = (fwd + right * (ndcX * tanHalf * aspect) + camUp * (ndcY * tanHalf)).normalized();
    }
    if (std::abs(dir.y) < 1e-4f) return false;
    const float t = (planeY - eye.y) / dir.y;
    if (t <= 0.0f) return false;
    outXZ = {eye.x + dir.x * t, eye.z + dir.z * t};
    return true;
}

// Screen-space hit-test against the exact gizmo layout drawn in SceneRenderer.
// Returns 0=none, 1=X, 2=Y, 3=Z, 4=YawRing, 5=PitchRing, 6=RollRing, 7=UniformScale.
int PickGizmoHandle(EditorState& st, const Vec2& centerWorld, float gY, ImVec2 mouseScreen,
                    ImVec2 vpOrigin, float vpW, float vpH, float aspect) {
    const Vec3 c{centerWorld.x, gY + 0.4f, centerWorld.y};
    auto segDist = [&](Vec3 a, Vec3 b, float& dOut) -> bool {
        ImVec2 pa, pb;
        if (!ProjectScreen(st, a, vpOrigin, vpW, vpH, aspect, pa) ||
            !ProjectScreen(st, b, vpOrigin, vpW, vpH, aspect, pb)) return false;
        dOut = DistToSeg(mouseScreen.x, mouseScreen.y, pa.x, pa.y, pb.x, pb.y);
        return true;
    };
    auto ptDist = [&](Vec3 p, float& dOut) -> bool {
        ImVec2 ps;
        if (!ProjectScreen(st, p, vpOrigin, vpW, vpH, aspect, ps)) return false;
        dOut = std::hypot(mouseScreen.x - ps.x, mouseScreen.y - ps.y);
        return true;
    };
    int bestAxis = 0;
    float bestDist = 1e9f;
    if (st.gizmoMode == GizmoMode::Rotate) {
        const float ringR = 0.78f; // scale 1.55 on ringMesh_
        const Vec3 rc{centerWorld.x, gY + 0.16f, centerWorld.y};
        auto testRing = [&](int axisId, auto posFn) {
            ImVec2 prev{};
            bool hasPrev = ProjectScreen(st, posFn(0.0f), vpOrigin, vpW, vpH, aspect, prev);
            float minD = 1e9f;
            for (int s = 1; s <= 28; ++s) {
                const float a = (kPiLocal * 2.0f) * static_cast<float>(s) / 28.0f;
                ImVec2 cur{};
                if (ProjectScreen(st, posFn(a), vpOrigin, vpW, vpH, aspect, cur) && hasPrev) {
                    minD = std::min(minD, DistToSeg(mouseScreen.x, mouseScreen.y, prev.x, prev.y, cur.x, cur.y));
                }
                prev = cur;
                hasPrev = true;
            }
            (void)rc;
            if (minD < 10.0f && minD < bestDist) { bestDist = minD; bestAxis = axisId; }
        };
        // Yaw: horizontal ring (cyan); Pitch: X-rotated vertical ring (red); Roll: Z-rotated vertical ring (blue).
        testRing(4, [&](float a) { return Vec3{rc.x + ringR * std::cos(a), rc.y, rc.z + ringR * std::sin(a)}; });
        testRing(5, [&](float a) { return Vec3{rc.x + ringR * std::cos(a), rc.y + ringR * std::sin(a), rc.z}; });
        testRing(6, [&](float a) { return Vec3{rc.x, rc.y + ringR * std::cos(a), rc.z + ringR * std::sin(a)}; });
        return bestAxis;
    }
    // Translate & Scale share the 3 colored axis segments.
    const float endLen = (st.gizmoMode == GizmoMode::Scale) ? 1.75f : 1.8f;
    auto testAxis = [&](int axisId, Vec3 tip) {
        float d = 0.0f;
        if (segDist(c, tip, d) && d < 10.0f && d < bestDist) { bestDist = d; bestAxis = axisId; }
    };
    testAxis(1, {c.x + endLen, c.y, c.z});
    testAxis(2, {c.x, gY + (st.gizmoMode == GizmoMode::Scale ? 2.15f : 2.2f), c.z});
    testAxis(3, {c.x, c.y, c.z + endLen});
    if (st.gizmoMode == GizmoMode::Scale) {
        // End cubes take priority within a slightly larger grab radius; yellow ring = uniform scale.
        float dCube = 0.0f;
        bestAxis = 0; bestDist = 1e9f;
        auto testCube = [&](int axisId, Vec3 p) {
            if (ptDist(p, dCube) && dCube < 13.0f) {
                float sd = 1e9f;
                segDist(c, p, sd);
                const float score = std::min(dCube, sd);
                if (score < bestDist) { bestDist = score; bestAxis = axisId; }
            }
        };
        testCube(1, {c.x + 1.75f, c.y, c.z});
        testCube(2, {c.x, gY + 2.15f, c.z});
        testCube(3, {c.x, c.y, c.z + 1.75f});
        float dRing = 1e9f;
        auto ringTest = [&](float a) { return Vec3{c.x + 0.6f * std::cos(a), gY + 0.1f, c.z + 0.6f * std::sin(a)}; };
        ImVec2 prev{};
        bool hasPrev = ProjectScreen(st, ringTest(0.0f), vpOrigin, vpW, vpH, aspect, prev);
        for (int s = 1; s <= 24; ++s) {
            ImVec2 cur{};
            if (ProjectScreen(st, ringTest(static_cast<float>(s) * (kPiLocal * 2.0f) / 24.0f), vpOrigin, vpW, vpH, aspect, cur) && hasPrev) {
                dRing = std::min(dRing, DistToSeg(mouseScreen.x, mouseScreen.y, prev.x, prev.y, cur.x, cur.y));
            }
            prev = cur; hasPrev = true;
        }
        if (bestAxis == 0 && dRing < 11.0f) bestAxis = 7;
    }
    return bestAxis;
}

Color4 ParseHexColorLocal(const std::string& hex, Color4 fallback = {1.0f, 1.0f, 1.0f, 1.0f}) {
    if (hex.empty()) return fallback;
    std::string s = hex.front() == '#' ? hex.substr(1) : hex;
    if (s.size() != 6) return fallback;
    try {
        const unsigned long v = std::stoul(s, nullptr, 16);
        return {static_cast<float>((v >> 16) & 0xFF) / 255.0f,
                static_cast<float>((v >> 8) & 0xFF) / 255.0f,
                static_cast<float>(v & 0xFF) / 255.0f, 1.0f};
    } catch (...) {
        return fallback;
    }
}

std::string ToHexColorLocal(Color4 c) {
    return std::format("#{:02x}{:02x}{:02x}",
                       static_cast<int>(std::clamp(c.r, 0.0f, 1.0f) * 255.0f + 0.5f),
                       static_cast<int>(std::clamp(c.g, 0.0f, 1.0f) * 255.0f + 0.5f),
                       static_cast<int>(std::clamp(c.b, 0.0f, 1.0f) * 255.0f + 0.5f));
}

template <typename VecT, typename GetId>
std::string UniqueIdFor(const VecT& items, const std::string& prefix, GetId&& getId) {
    for (int suffix = static_cast<int>(items.size()) + 1;; ++suffix) {
        const std::string candidate = prefix + std::to_string(suffix);
        bool taken = false;
        for (const auto& item : items) {
            if (getId(item) == candidate) { taken = true; break; }
        }
        if (!taken) return candidate;
    }
}

struct RouteHandlePt {
    int type = 0;
    int index = -1;
    int subIndex = -1;
    Vec2 world;
    const char* tip = "";
    ImU32 color = IM_COL32(255, 220, 90, 255);
};

std::vector<RouteHandlePt> CollectRouteHandles(const EditorState& st) {
    std::vector<RouteHandlePt> out;
    if (!st.showGameplayRoutesOverlay || st.pieRunning) return out;
    auto add = [&](int t, int idx, int sub, Vec2 w, const char* tip, ImU32 col) {
        out.push_back({t, idx, sub, w, tip, col});
    };
    for (int i = 0; i < static_cast<int>(st.project.waves.size()); ++i) {
        const auto& w = st.project.waves[static_cast<std::size_t>(i)];
        add(kRouteDragWaveSpawn, i, -1, w.spawnPos, "拖动波次刷新点", IM_COL32(255, 92, 76, 255));
        add(kRouteDragWaveTarget, i, -1, w.targetPos, "拖动波次目标点", IM_COL32(255, 150, 90, 255));
    }
    for (int i = 0; i < static_cast<int>(st.project.creepCamps.size()); ++i) {
        const auto& c = st.project.creepCamps[static_cast<std::size_t>(i)];
        add(kRouteDragCampPos, i, -1, c.pos, "拖动营地中心", IM_COL32(245, 176, 62, 255));
        for (int wi = 0; wi < static_cast<int>(c.patrolWaypoints.size()); ++wi) {
            add(kRouteDragCampWaypoint, i, wi, c.patrolWaypoints[static_cast<std::size_t>(wi)], "拖动营地巡逻点", IM_COL32(255, 214, 110, 255));
        }
    }
    for (int i = 0; i < static_cast<int>(st.project.navBridges.size()); ++i) {
        const auto& b = st.project.navBridges[static_cast<std::size_t>(i)];
        add(kRouteDragBridgeFrom, i, -1, b.fromPos, "拖动导航桥起点", IM_COL32(120, 232, 255, 255));
        add(kRouteDragBridgeTo, i, -1, b.toPos, "拖动导航桥终点", IM_COL32(120, 232, 255, 255));
    }
    if (st.layerShowInteractables && !st.layerLockInteractables) {
        for (int i = 0; i < static_cast<int>(st.project.interactables.size()); ++i) {
            const auto& in = st.project.interactables[static_cast<std::size_t>(i)];
            if (in.kind == InteractableKind::Waygate) {
                add(kRouteDragWaygateTarget, i, -1, in.targetPos, "拖动传送阵终点", IM_COL32(128, 224, 255, 255));
            }
            if (in.kind == InteractableKind::HealingFountain || in.kind == InteractableKind::SwitchTrap ||
                in.kind == InteractableKind::DuelFlag || in.kind == InteractableKind::ShadowSightCrystal ||
                st.selectedInteractableIdx == i || st.selectedInteractables.contains(i)) {
                add(kRouteDragInteractRadius, i, -1, {in.pos.x + std::max(0.2f, in.radius), in.pos.y}, "拖动交互半径边缘", IM_COL32(96, 240, 170, 255));
            }
        }
    }
    for (int i = 0; i < static_cast<int>(st.project.aiPlayers.size()); ++i) {
        const auto& ai = st.project.aiPlayers[static_cast<std::size_t>(i)];
        if (ai.enabled) add(kRouteDragAiAttackTarget, i, -1, ai.attackTargetPos, "拖动 AI 进攻集结目标", IM_COL32(255, 110, 150, 255));
    }
    for (int i = 0; i < static_cast<int>(st.project.terrain.unitPlacements().size()); ++i) {
        const auto& up = st.project.terrain.unitPlacements()[static_cast<std::size_t>(i)];
        if (!st.layerShowUnits || st.layerLockUnits) break;
        if (!st.selectedUnits.contains(i) && st.selectedPlacedUnitIdx != i) continue;
        for (int wi = 0; wi < static_cast<int>(up.patrolWaypoints.size()); ++wi) {
            add(kRouteDragUnitWaypoint, i, wi, up.patrolWaypoints[static_cast<std::size_t>(wi)], "拖动单位巡逻点", IM_COL32(255, 232, 80, 255));
        }
    }
    return out;
}

// Transient drag snapshots that must survive across hover/mouse-up boundaries without header changes.
struct ViewportTransientDrags {
    std::vector<std::pair<int, Vec2>> itemPositionsBefore;
    std::vector<std::pair<int, float>> doodadHeightBefore;
    WaveDef waveBefore;
    CreepCampDef campBefore;
    NavBridgeLink bridgeBefore;
    InteractableDef interBefore;
    UnitPlacement unitBefore;
    WaterBodyDef waterBefore;
    PointLightDef lightBefore;
    AmbientEmitterDef emitterBefore;
    CameraPreset camBefore;
    AiPlayerDef aiBefore;
    std::vector<UnitPlacement> gUnitsBefore;
    std::vector<DoodadPlacement> gDoodsBefore;
    std::vector<InteractableDef> gIntersBefore;
    std::vector<ItemPlacement> gItemsBefore;
    bool camDragActive = false;
    float gizmoPrevAngle = 0.0f;
    float lightDragOffsetY = 0.0f;
    float emitterParamBefore = 0.0f;
    float emitterParamAfter = 0.0f;
    std::string emitterParamId;
    std::vector<AmbientEmitterDef> emitterPanelBefore;
    AmbientEmitterDef emitterTemplate{"" , {16.0f, 16.0f}, 1.2f, "amb.wind", 18.0f, 0.8f, 1.0f, true, true};
};

ViewportTransientDrags& VDrags() {
    static ViewportTransientDrags inst;
    return inst;
}

// Copy the ObjectDB doodad prototype's pathing/shadow flags into a new placement so
// per-instance overrides start from the author-defined defaults.
void ApplyDoodadProtoDefaults(EditorState& st, const std::string& protoId, DoodadPlacement& dp) {
    if (protoId.empty() || !st.project.objectDb.find(protoId)) return;
    auto boolField = [&](const char* key, bool& out) {
        FieldValue v = st.project.objectDb.resolveField(protoId, key);
        if (auto* b = std::get_if<bool>(&v)) out = *b;
    };
    auto floatField = [&](const char* key, float& out) {
        FieldValue v = st.project.objectDb.resolveField(protoId, key);
        if (auto* d = std::get_if<double>(&v)) out = static_cast<float>(*d);
        else if (auto* i = std::get_if<int64_t>(&v)) out = static_cast<float>(*i);
    };
    boolField("blocks_path", dp.blocksPath);
    boolField("walkable_top", dp.walkableTop);
    boolField("casts_shadow", dp.castsShadow);
    floatField("collision_radius", dp.collisionRadius);
    dp.protoId = protoId;
    if (dp.colorHex.empty()) {
        FieldValue cv = st.project.objectDb.resolveField(protoId, "color_hex");
        if (auto* s = std::get_if<std::string>(&cv); s && !s->empty()) dp.colorHex = *s;
    }
}

// Single placement path for palette doodads (drag-drop, brush and context menu): honors the random
// scale / yaw options and prototype defaults instead of hard-coding scale=1 or skipping the overrides.
// protoIdOrKind may be a full ObjectDB doodad record id or a model_kind/mesh id (asset drag/drop).
DoodadPlacement MakePaletteDoodadPlacement(EditorState& st, const std::string& protoIdOrKind, Vec2 pos) {
    std::string protoId;
    std::string kind = protoIdOrKind;
    if (!protoIdOrKind.empty()) {
        if (st.project.objectDb.find(protoIdOrKind)) {
            protoId = protoIdOrKind;
        } else {
            const std::string base = "doodad.base." + protoIdOrKind;
            if (st.project.objectDb.find(base)) {
                protoId = base;
            } else {
                for (const auto* rec : st.project.objectDb.listByKind("doodad")) {
                    auto mkv = st.project.objectDb.resolveField(rec->id, "model_kind");
                    if (auto* s = std::get_if<std::string>(&mkv); s && *s == protoIdOrKind) {
                        protoId = rec->id;
                        break;
                    }
                }
            }
        }
    }
    if (!protoId.empty()) {
        auto mkv = st.project.objectDb.resolveField(protoId, "model_kind");
        if (auto* s = std::get_if<std::string>(&mkv); s && !s->empty()) kind = *s;
    }
    float sc = st.doodadRandomScale ? st.nextRandomFloat(st.doodadScaleMin, std::max(st.doodadScaleMin, st.doodadScaleMax)) : st.doodadDefaultScale;
    float yw = st.doodadRandomYaw ? st.nextRandomFloat(-kPiLocal, kPiLocal) : st.applyAngleSnap(st.placementYaw);
    DoodadPlacement dp{kind, pos.x, pos.y, sc, yw};
    if (!protoId.empty()) ApplyDoodadProtoDefaults(st, protoId, dp);
    dp.protoId = protoId;
    return dp;
}

// Region ids are stored as LiteralString trigger arguments and BgmZoneDef::regionId; keep both in sync on rename.
void RenameRegionReferences(EditorState& st, const std::string& oldId, const std::string& newId) {
    if (oldId.empty() || oldId == newId) return;
    auto fixExpr = [&](auto& self, ExprNode& expr) -> void {
        if (expr.kind == ExprKind::LiteralString && expr.value == oldId) expr.value = newId;
        for (auto& arg : expr.args) self(self, arg);
    };
    auto fixStmt = [&](auto& self, StmtNode& stmt) -> void {
        for (auto& arg : stmt.args) fixExpr(fixExpr, arg);
        fixExpr(fixExpr, stmt.condition);
        for (auto& child : stmt.thenBody) self(self, child);
        for (auto& child : stmt.elseBody) self(self, child);
    };
    for (auto& g : st.project.triggers.globals) fixExpr(fixExpr, g.initialValue);
    for (auto& trigger : st.project.triggers.triggers) {
        for (auto& ev : trigger.events) for (auto& arg : ev.args) fixExpr(fixExpr, arg);
        for (auto& cond : trigger.conditions) fixExpr(fixExpr, cond);
        for (auto& action : trigger.actions) fixStmt(fixStmt, action);
    }
    for (auto& bz : st.project.bgmZones) {
        if (bz.regionId == oldId) bz.regionId = newId;
    }
    st.recompileEcaPreview();
}

// Destructibles have no category_tag in schema, so derive a WE-like palette group from the model name.
std::string ClassifyDestructibleModel(const std::string& mk) {
    std::string s = mk;
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    auto has = [&](const char* k) { return s.find(k) != std::string::npos; };
    if (has("tree") || has("log") || has("stump")) return "树木";
    if (has("rock") || has("boulder") || has("crystal") || has("ore")) return "岩石矿物";
    if (has("ice") || has("frost") || has("snow")) return "冰霜";
    if (has("gate") || has("wall") || has("tower") || has("keep") || has("bridge") || has("barricade")) return "工事建筑";
    if (has("chest") || has("barrel") || has("crate") || has("urn") || has("cauldron")) return "容器";
    return "杂物";
}

struct ToolBtnDef {
    ViewportTool tool;
    const char* badge;
    const char* label;
    const char* tip;
};

bool DrawToolButton(EditorState& st, const ToolBtnDef& def, float width) {
    bool active = (st.activeTool == def.tool);
    if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.52f, 0.85f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.60f, 0.92f, 1.0f));
    }
    std::string cap = std::format("[{}] {}##tool{}", def.badge, def.label, static_cast<int>(def.tool));
    bool clicked = ImGui::Button(cap.c_str(), ImVec2(width, 26.0f));
    if (active) ImGui::PopStyleColor(2);
    HelpTooltip(def.tip);
    if (clicked) st.activeTool = def.tool;
    return clicked;
}

void DrawToolGrid(EditorState& st, std::initializer_list<ToolBtnDef> defs, int cols = 2) {
    float avail = ImGui::GetContentRegionAvail().x;
    float spacing = ImGui::GetStyle().ItemSpacing.x;
    float btnW = std::max(60.0f, (avail - spacing * static_cast<float>(cols - 1)) / static_cast<float>(cols));
    int i = 0;
    for (const auto& d : defs) {
        if (i % cols != 0) ImGui::SameLine();
        DrawToolButton(st, d, btnW);
        ++i;
    }
}

void CommitEnvUndo(EditorState& st, const TerrainEnvironment& before, const TerrainEnvironment& after) {
    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
        "调整大气与环境参数",
        [&st, after]() { st.project.terrain.environment() = after; st.project.terrain.rebuildWalkabilityFromCliffs(); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; },
        [&st, before]() { st.project.terrain.environment() = before; st.project.terrain.rebuildWalkabilityFromCliffs(); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; }
    ));
    st.projectDirty = true;
}

void ComputePathTestNow(EditorState& st) {
    st.pathTestResult.clear();
    st.pathTestReachable = false;
    if (st.pathTestPoints.size() < 2) return;
    const Vec2 start = st.pathTestPoints[0];
    const Vec2 goal = st.pathTestPoints[1];
    if (Vec2::distance(start, goal) < 0.05f) return;
    const MovementType mt = (st.pathTestMoveTypeIdx == 1) ? MovementType::Amphibious
                          : (st.pathTestMoveTypeIdx == 2) ? MovementType::Air : MovementType::Ground;
    st.pathTestResult = st.project.terrain.findPathEx(start, goal, nullptr, true, mt);
    if (!st.pathTestResult.empty()) {
        st.pathTestReachable = Vec2::distance(st.pathTestResult.back(), goal) < 2.0f;
    }
}

void TickEditorAmbientEmitters(EditorState& st, float dt) {
    static float emitTimer = 0.0f;
    emitTimer += dt;
    if (emitTimer < 0.1f) return;
    emitTimer = 0.0f;
    if (st.pieRunning) return; // PIE drives its own runtime emitters
    if (!st.layerShowAmbientEmitters) return; // loop emitters auto-expire in 0.5s when not refreshed
    const Vec3 listenerPos = st.camera.target;
    const Vec3 listenerRight{std::cos(st.camera.yawRad), 0.0f, -std::sin(st.camera.yawRad)};
    for (const auto& em : st.project.terrain.ambientEmitters()) {
        if (!em.enabled || em.clipId.empty()) continue;
        if (!em.loop) continue;
        const float groundY = st.project.terrain.sampleHeight(em.pos.x, em.pos.y);
        const Vec3 src{em.pos.x, groundY + em.heightOffset, em.pos.y};
        float gainL = 0.0f, gainR = 0.0f;
        AudioEngine::ComputeSpatialGains(src, listenerPos, listenerRight,
                                         std::max(1.0f, em.radius), std::clamp(em.volume, 0.0f, 2.0f), gainL, gainR);
        st.audio.setLoopingEmitter("editor_amb:" + em.id, em.clipId, gainL, gainR, std::clamp(em.pitch, 0.5f, 2.0f));
    }
}

void PushUnitPatrolWaypointsUndo(EditorState& st, int uIdx, const std::vector<Vec2>& newPts) {
    auto& units = st.project.terrain.unitPlacements();
    if (uIdx < 0 || uIdx >= static_cast<int>(units.size())) return;
    const auto before = units[static_cast<std::size_t>(uIdx)].patrolWaypoints;
    if (before == newPts) return;
    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
        "绘制单位多点巡逻路线",
        [&st, uIdx, newPts]() { auto& v = st.project.terrain.unitPlacements(); if (uIdx >= 0 && uIdx < static_cast<int>(v.size())) v[static_cast<std::size_t>(uIdx)].patrolWaypoints = newPts; st.projectDirty = true; },
        [&st, uIdx, before]() { auto& v = st.project.terrain.unitPlacements(); if (uIdx >= 0 && uIdx < static_cast<int>(v.size())) v[static_cast<std::size_t>(uIdx)].patrolWaypoints = before; st.projectDirty = true; }
    ));
    st.projectDirty = true;
}

void StartUnitPatrolRouteDraw(EditorState& st, int uIdx) {
    StartMultiPointDraw(st, "左键加巡逻点 / 右键或 Enter 完成 / Esc 取消",
        [&st, uIdx](const std::vector<Vec2>& pts) { PushUnitPatrolWaypointsUndo(st, uIdx, pts); });
}

void DrawSelectedWaterLightSoundPanels(EditorState& st) {
    auto refreshTerrainAndDirty = [&st]() {
        st.project.terrain.rebuildWalkabilityFromCliffs();
        st.renderer.uploadTerrain(st.project.terrain);
        st.projectDirty = true;
    };
    // Water bodies: selection, list, bounds/surface editing and delete.
    if (st.layerShowWaterBodies && !st.project.terrain.waterBodies().empty()) {
        if (ImGui::CollapsingHeader(std::format("局部水体列表 ({})", st.project.terrain.waterBodies().size()).c_str())) {
            for (int i = 0; i < static_cast<int>(st.project.terrain.waterBodies().size()); ++i) {
                const auto& wb = st.project.terrain.waterBodies()[static_cast<std::size_t>(i)];
                ImGui::PushID(31000 + i);
                if (ImGui::Selectable(((wb.kind == 1 ? "熔岩 " : "水域 ") + wb.id).c_str(), st.selectedWaterBodyIdx == i)) {
                    st.selectedWaterBodyIdx = i;
                }
                ImGui::PopID();
            }
        }
    }
    const auto& wbs = st.project.terrain.waterBodies();
    if (st.selectedWaterBodyIdx >= 0 && st.selectedWaterBodyIdx < static_cast<int>(wbs.size())) {
        const int wi = st.selectedWaterBodyIdx;
        auto& wb = st.project.terrain.waterBodies()[static_cast<std::size_t>(wi)];
        if (ImGui::CollapsingHeader("选中水体属性", ImGuiTreeNodeFlags_DefaultOpen)) {
            const WaterBodyDef frameBefore = wb;
            static ImGuiID s_wbItem = 0;
            static WaterBodyDef s_wbBefore{};
            auto commitWb = [&st, wi](const WaterBodyDef& b, const WaterBodyDef& a) {
                if (b.bounds.minX == a.bounds.minX && b.bounds.minY == a.bounds.minY &&
                    b.bounds.maxX == a.bounds.maxX && b.bounds.maxY == a.bounds.maxY &&
                    b.surfaceLevel == a.surfaceLevel && b.enabled == a.enabled &&
                    b.blocksGroundWhenDeep == a.blocksGroundWhenDeep) return;
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "调整水体属性",
                    [&st, wi, a]() { auto& v = st.project.terrain.waterBodies(); if (wi >= 0 && wi < static_cast<int>(v.size())) v[static_cast<std::size_t>(wi)] = a; st.project.terrain.rebuildWalkabilityFromCliffs(); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; },
                    [&st, wi, b]() { auto& v = st.project.terrain.waterBodies(); if (wi >= 0 && wi < static_cast<int>(v.size())) v[static_cast<std::size_t>(wi)] = b; st.project.terrain.rebuildWalkabilityFromCliffs(); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; }
                ));
                st.project.terrain.rebuildWalkabilityFromCliffs();
                st.renderer.uploadTerrain(st.project.terrain);
                st.projectDirty = true;
            };
            auto trackWb = [&]() { TrackImGuiWidgetEdit(s_wbItem, s_wbBefore, frameBefore, wb, commitWb); };
            ImGui::DragFloat("最小 X", &wb.bounds.minX, 0.25f); trackWb();
            ImGui::DragFloat("最小 Y", &wb.bounds.minY, 0.25f); trackWb();
            ImGui::DragFloat("最大 X", &wb.bounds.maxX, 0.25f); trackWb();
            ImGui::DragFloat("最大 Y", &wb.bounds.maxY, 0.25f); trackWb();
            wb.bounds.minX = std::min(wb.bounds.minX, wb.bounds.maxX - 0.5f);
            wb.bounds.minY = std::min(wb.bounds.minY, wb.bounds.maxY - 0.5f);
            ImGui::DragFloat("水面高度", &wb.surfaceLevel, 0.05f, -20.0f, 60.0f, "%.2f m"); trackWb();
            ImGui::ColorEdit4("水体颜色##wbcol", &wb.color.r); trackWb();
            if (ImGui::Checkbox("深水阻挡地面单位##wbblk", &wb.blocksGroundWhenDeep)) trackWb();
            if (ImGui::Checkbox("启用水体##wben", &wb.enabled)) trackWb();
            if (ImGui::Button("吸附到全局水位", ImVec2(-1, 0))) {
                const float before = wb.surfaceLevel;
                const float after = st.project.terrain.environment().waterLevel;
                wb.surfaceLevel = after;
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "水体吸附全局水位",
                    [&st, wi, after]() { auto& v = st.project.terrain.waterBodies(); if (wi >= 0 && wi < static_cast<int>(v.size())) { v[static_cast<std::size_t>(wi)].surfaceLevel = after; st.project.terrain.rebuildWalkabilityFromCliffs(); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; } },
                    [&st, wi, before]() { auto& v = st.project.terrain.waterBodies(); if (wi >= 0 && wi < static_cast<int>(v.size())) { v[static_cast<std::size_t>(wi)].surfaceLevel = before; st.project.terrain.rebuildWalkabilityFromCliffs(); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; } }
                ));
                refreshTerrainAndDirty();
            }
            if (ImGui::Button("删除选水体", ImVec2(-1, 0))) {
                auto beforeVec = st.project.terrain.waterBodies();
                auto afterVec = beforeVec;
                afterVec.erase(afterVec.begin() + wi);
                st.selectedWaterBodyIdx = -1;
                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                    "删除局部水体",
                    [&st, afterVec]() { st.project.terrain.waterBodies() = afterVec; st.project.terrain.rebuildWalkabilityFromCliffs(); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; },
                    [&st, beforeVec]() { st.project.terrain.waterBodies() = beforeVec; st.project.terrain.rebuildWalkabilityFromCliffs(); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; }
                ));
                refreshTerrainAndDirty();
            }
        }
    }

    // Selected point light editing
    const auto& pls = st.project.terrain.pointLights();
    if (st.selectedPointLightIdx >= 0 && st.selectedPointLightIdx < static_cast<int>(pls.size())) {
        const int li = st.selectedPointLightIdx;
        auto& pl = st.project.terrain.pointLights()[static_cast<std::size_t>(li)];
        if (ImGui::CollapsingHeader("选中点光源属性", ImGuiTreeNodeFlags_DefaultOpen)) {
            const PointLightDef frameBefore = pl;
            static ImGuiID s_plItem = 0;
            static PointLightDef s_plBefore{};
            auto commitPl = [&st, li](const PointLightDef& b, const PointLightDef& a) {
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "修改点光源参数",
                    [&st, li, a]() { auto& v = st.project.terrain.pointLights(); if (li >= 0 && li < static_cast<int>(v.size())) v[static_cast<std::size_t>(li)] = a; st.projectDirty = true; },
                    [&st, li, b]() { auto& v = st.project.terrain.pointLights(); if (li >= 0 && li < static_cast<int>(v.size())) v[static_cast<std::size_t>(li)] = b; st.projectDirty = true; }
                ));
                st.projectDirty = true;
            };
            auto trackPl = [&]() { if (ImGui::IsItemEdited()) st.projectDirty = true; TrackImGuiWidgetEdit(s_plItem, s_plBefore, frameBefore, pl, commitPl); };
            ImGui::TextDisabled("ID: %s", pl.id.c_str());
            ImGui::DragFloat2("位置##plpos", &pl.pos.x, 0.1f); trackPl();
            ImGui::SliderFloat("高度偏移##plh", &pl.heightOffset, 0.0f, 30.0f, "%.1f m"); trackPl();
            ImGui::ColorEdit3("光源颜色##plcol", &pl.color.r); trackPl();
            ImGui::SliderFloat("半径##plr", &pl.radius, 1.0f, 80.0f, "%.1f m"); trackPl();
            ImGui::SliderFloat("强度##pli", &pl.intensity, 0.1f, 12.0f, "%.2f"); trackPl();
            ImGui::SliderFloat("火光闪烁##plf", &pl.flicker, 0.0f, 1.0f, "%.2f"); trackPl();
            if (ImGui::Checkbox("启用##plen", &pl.enabled)) trackPl();
            ImGui::SameLine();
            if (ImGui::Checkbox("投影##plsh", &pl.castsShadow)) trackPl();
            if (ImGui::Button("删除选中光源", ImVec2(-1, 0))) {
                auto beforeVec = st.project.terrain.pointLights();
                auto afterVec = beforeVec;
                afterVec.erase(afterVec.begin() + li);
                st.selectedPointLightIdx = -1;
                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                    "删除点光源 " + pl.id,
                    [&st, afterVec]() { st.project.terrain.pointLights() = afterVec; st.projectDirty = true; },
                    [&st, beforeVec]() { st.project.terrain.pointLights() = beforeVec; st.projectDirty = true; }
                ));
            }
        }
    }

    // Selected ambient emitter editing (uses deferred panel snapshot for sliders)
    const auto& aes = st.project.terrain.ambientEmitters();
    if (st.selectedAmbientEmitterIdx >= 0 && st.selectedAmbientEmitterIdx < static_cast<int>(aes.size())) {
        const int ai = st.selectedAmbientEmitterIdx;
        auto& em = st.project.terrain.ambientEmitters()[static_cast<std::size_t>(ai)];
        if (ImGui::CollapsingHeader("选中环境声源属性", ImGuiTreeNodeFlags_DefaultOpen)) {
            const AmbientEmitterDef emFrameBefore = em;
            static ImGuiID s_emItem = 0;
            static AmbientEmitterDef s_emBefore;
            auto commitEm = [&st, ai](const AmbientEmitterDef& b, const AmbientEmitterDef& a) {
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "修改环境声源",
                    [&st, ai, a]() { auto& v = st.project.terrain.ambientEmitters(); if (ai >= 0 && ai < static_cast<int>(v.size())) v[static_cast<std::size_t>(ai)] = a; st.projectDirty = true; },
                    [&st, ai, b]() { auto& v = st.project.terrain.ambientEmitters(); if (ai >= 0 && ai < static_cast<int>(v.size())) v[static_cast<std::size_t>(ai)] = b; st.projectDirty = true; }
                ));
                st.projectDirty = true;
            };
            auto trackEm = [&]() {
                if (ImGui::IsItemEdited()) st.projectDirty = true;
                TrackImGuiWidgetEdit(s_emItem, s_emBefore, emFrameBefore, em, commitEm);
            };
            ImGui::TextDisabled("ID: %s", em.id.c_str());
            if (EditorInputStdString("音频 clip##emclip", em.clipId)) trackEm();
            ImGui::DragFloat2("位置##empos", &em.pos.x, 0.1f); trackEm();
            ImGui::SliderFloat("高度##emh", &em.heightOffset, 0.0f, 20.0f, "%.1f m"); trackEm();
            ImGui::SliderFloat("音量##emv", &em.volume, 0.0f, 2.0f, "%.2f"); trackEm();
            ImGui::SliderFloat("半径##emr", &em.radius, 2.0f, 100.0f, "%.1f m"); trackEm();
            ImGui::SliderFloat("音调##emp", &em.pitch, 0.5f, 2.0f, "%.2f"); trackEm();
            if (ImGui::Checkbox("循环##emloop", &em.loop)) trackEm();
            ImGui::SameLine();
            if (ImGui::Checkbox("启用##emen", &em.enabled)) trackEm();
            if (ImGui::Button("试听当前音频", ImVec2(-1, 0))) {
                st.audio.playSfx(em.clipId, std::clamp(em.volume, 0.05f, 1.0f), std::clamp(em.pitch, 0.5f, 2.0f));
            }
            ImGui::SameLine();
            if (ImGui::Button("删除选中声源")) {
                auto beforeV = st.project.terrain.ambientEmitters();
                auto afterV = beforeV;
                afterV.erase(afterV.begin() + ai);
                st.selectedAmbientEmitterIdx = -1;
                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                    "删除环境声源 " + em.id,
                    [&st, afterV]() { st.project.terrain.ambientEmitters() = afterV; st.projectDirty = true; },
                    [&st, beforeV]() { st.project.terrain.ambientEmitters() = beforeV; st.projectDirty = true; }
                ));
            }
        }
    }
}

void DrawSpecialToolParams(EditorState& st) {
    auto& pls = st.project.terrain.pointLights();
    auto& aes = st.project.terrain.ambientEmitters();
    switch (st.activeTool) {
    case ViewportTool::DrawWaterBody: {
        ImGui::Separator();
        ImGui::TextColored({0.35f, 0.88f, 1.0f, 1.0f}, "局部水体绘制（水 / 熔岩）");
        ImGui::RadioButton("水##wbk0", &st.waterBodyDefaultKind, 0); ImGui::SameLine();
        ImGui::RadioButton("熔岩##wbk1", &st.waterBodyDefaultKind, 1);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("熔岩使用橙红自发光颜色与 kind=1 标记");
        ImGui::SliderFloat("水面相对偏移##wboff", &st.waterBodyHeightOffset, -5.0f, 20.0f, "%.2f m");
        ImGui::ColorEdit4("水面颜色##wbcnew", &st.newWaterColor.r);
        ImGui::TextDisabled("在视口按住左键拖拽矩形创建局部水域；点击已有水体内部可选中并拖动。");
        ImGui::Checkbox("显示水体##wblayer", &st.layerShowWaterBodies);
        ImGui::SameLine();
        ImGui::TextDisabled("提示：深水 (>0.35m) 默认阻挡地面单位；层显示勾选框见下方。");
        ImGui::Checkbox("显示点光##pll", &st.layerShowPointLights);
        ImGui::SameLine();
        ImGui::Checkbox("显示声源##ael", &st.layerShowAmbientEmitters);
        DrawSelectedWaterLightSoundPanels(st);
        break;
    }
    case ViewportTool::PlacePointLight: {
        ImGui::Separator();
        ImGui::TextColored({1.0f, 0.82f, 0.35f, 1.0f}, "点光源放置与调色");
        ImGui::ColorEdit3("光源颜色##nlc", &st.newLightColor.r);
        ImGui::SliderFloat("半径##nlr", &st.newLightRadius, 2.0f, 60.0f, "%.1f m");
        ImGui::SliderFloat("强度##nli", &st.newLightIntensity, 0.2f, 10.0f, "%.2f");
        ImGui::SliderFloat("离地高度##nlh", &st.newLightHeightOffset, 0.0f, 20.0f, "%.1f m");
        if (ImGui::SmallButton("篝火橙")) { st.newLightColor = {1.0f, 0.56f, 0.18f, 1.0f}; st.newLightIntensity = 3.2f; st.newLightRadius = 11.0f; }
        ImGui::SameLine();
        if (ImGui::SmallButton("冰霜蓝")) { st.newLightColor = {0.32f, 0.72f, 1.0f, 1.0f}; st.newLightIntensity = 2.8f; }
        ImGui::SameLine();
        if (ImGui::SmallButton("奥术紫")) { st.newLightColor = {0.68f, 0.32f, 1.0f, 1.0f}; }
        ImGui::SameLine();
        if (ImGui::SmallButton("圣光金")) { st.newLightColor = {1.0f, 0.90f, 0.52f, 1.0f}; }
        if (ImGui::SmallButton("复制选中光源参数") && st.selectedPointLightIdx >= 0 &&
            st.selectedPointLightIdx < static_cast<int>(pls.size())) {
            const auto& src = pls[static_cast<std::size_t>(st.selectedPointLightIdx)];
            st.newLightColor = src.color; st.newLightRadius = src.radius;
            st.newLightIntensity = src.intensity; st.newLightHeightOffset = src.heightOffset;
        }
        ImGui::TextDisabled("左键点击地面放置；点击光圈标记可选中拖动；右键点光源标记直接删除。");
        ImGui::Checkbox("显示点光源##plshow", &st.layerShowPointLights);
        DrawSelectedWaterLightSoundPanels(st);
        break;
    }
    case ViewportTool::PlaceAmbientEmitter: {
        ImGui::Separator();
        ImGui::TextColored({0.80f, 0.55f, 1.0f, 1.0f}, "环境声源放置（编辑器内实时空间循环播放）");
        AmbientEmitterDef& s_tpl = VDrags().emitterTemplate;
        std::vector<std::string> clipIds = st.audio.listClipIds();
        for (const auto* rec : st.project.objectDb.listByKind("sound")) {
            auto cv = st.project.objectDb.resolveField(rec->id, "clip_id");
            if (auto* s = std::get_if<std::string>(&cv); s && !s->empty() &&
                std::find(clipIds.begin(), clipIds.end(), *s) == clipIds.end()) clipIds.push_back(*s);
        }
        std::string clipSel = s_tpl.clipId.empty() ? "amb.wind" : s_tpl.clipId;
        if (ImGui::BeginCombo("音频 clip 选择##emclipcombo", clipSel.c_str())) {
            for (const auto& c : clipIds) {
                if (ImGui::Selectable(c.c_str(), clipSel == c)) s_tpl.clipId = c;
            }
            ImGui::EndCombo();
        }
        EditorInputStdString("手输 clip_id##emclipinput", s_tpl.clipId);
        if (s_tpl.clipId.empty()) s_tpl.clipId = "amb.wind";
        ImGui::SliderFloat("音量##templv", &s_tpl.volume, 0.0f, 2.0f, "%.2f");
        ImGui::SliderFloat("半径##templr", &s_tpl.radius, 2.0f, 80.0f, "%.1f m");
        ImGui::SliderFloat("音调##templp", &s_tpl.pitch, 0.5f, 2.0f, "%.2f");
        ImGui::SliderFloat("离地高度##templh", &s_tpl.heightOffset, 0.0f, 15.0f, "%.1f m");
        ImGui::Checkbox("循环播放##temploop", &s_tpl.loop);
        ImGui::SameLine();
        if (ImGui::SmallButton("试听模板##templplay")) st.audio.playSfx(s_tpl.clipId, std::clamp(s_tpl.volume, 0.05f, 1.0f), s_tpl.pitch);
        ImGui::TextDisabled("左键放置声源；点击紫色标记可选中拖动并在下方编辑。水声/风声靠近镜头焦点即可听见。");
        ImGui::Checkbox("显示声源标记##emlayer", &st.layerShowAmbientEmitters);
        DrawSelectedWaterLightSoundPanels(st);
        break;
    }
    case ViewportTool::MeasureTool: {
        ImGui::Separator();
        ImGui::TextColored({1.0f, 0.9f, 0.3f, 1.0f}, "空间测量尺");
        ImGui::TextDisabled("左键添加测点；右键撤销上一点；Esc 或按钮清空。");
        float total = 0.0f;
        for (std::size_t i = 1; i < st.measurePoints.size(); ++i)
            total += Vec2::distance(st.measurePoints[i - 1], st.measurePoints[i]);
        float area = 0.0f;
        if (st.measurePoints.size() >= 3) {
            for (std::size_t i = 0; i < st.measurePoints.size(); ++i) {
                const auto& a = st.measurePoints[i];
                const auto& b = st.measurePoints[(i + 1) % st.measurePoints.size()];
                area += a.x * b.y - b.x * a.y;
            }
            area = std::abs(area) * 0.5f;
        }
        ImGui::Text("测点: %zu | 总距离: %.2f m", st.measurePoints.size(), total);
        if (st.measurePoints.size() >= 3) ImGui::Text("多边形面积: %.2f m²", area);
        if (st.measurePoints.size() >= 3) {
            Vec2 v1 = st.measurePoints[0] - st.measurePoints[1];
            Vec2 v2 = st.measurePoints[2] - st.measurePoints[1];
            if (v1.length() > 1e-4f && v2.length() > 1e-4f) {
                const float c = std::clamp(Vec2::dot(v1, v2) / (v1.length() * v2.length()), -1.0f, 1.0f);
                ImGui::Text("夹角 ∠: %.1f°", std::acos(c) * 180.0f / kPiLocal);
            }
        }
        if (ImGui::Button("清空测量点", ImVec2(-1, 0))) st.measurePoints.clear();
        break;
    }
    case ViewportTool::PathTestTool: {
        ImGui::Separator();
        ImGui::TextColored({0.42f, 1.0f, 0.62f, 1.0f}, "寻路实测");
        static const char* kMoveNames[] = {"地面", "两栖", "空中"};
        if (ImGui::Combo("移动类型##ptmove", &st.pathTestMoveTypeIdx, kMoveNames, 3)) ComputePathTestNow(st);
        ImGui::TextDisabled("第 1 次左键设起点，第 2 次设终点并寻路，第 3 次重设起点。");
        float plen = 0.0f;
        for (std::size_t i = 1; i < st.pathTestResult.size(); ++i)
            plen += Vec2::distance(st.pathTestResult[i - 1], st.pathTestResult[i]);
        const float straight = st.pathTestPoints.size() >= 2 ? Vec2::distance(st.pathTestPoints[0], st.pathTestPoints[1]) : 0.0f;
        ImGui::Text("路径点: %zu | 路径长: %.1f m", st.pathTestResult.size(), plen);
        ImGui::Text("可达: %s", st.pathTestReachable ? "是" : "否");
        ImGui::Text("直线: %.1f m | 路径/直线比: %.2f", straight, straight > 0.01f ? plen / straight : 1.0f);
        if (ImGui::Button("清空测试点", ImVec2(-1, 0))) {
            st.pathTestPoints.clear(); st.pathTestResult.clear(); st.pathTestReachable = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("重新寻路")) ComputePathTestNow(st);
        ImGui::Checkbox("显示 NavMesh 多边形叠加", &st.showNavMeshPolysOverlay);
        HelpTooltip("按 NavMesh 合并后的层区分颜色（层0青/1蓝/2紫/3绿/4橙）绘制导航格，直观查看桥接与分层");
        break;
    }
    case ViewportTool::PickRouteTool: {
        ImGui::Separator();
        ImGui::TextColored({0.4f, 0.95f, 1.0f, 1.0f}, "多点巡逻路线绘制");
        int uIdx = st.selectedPlacedUnitIdx;
        if (uIdx < 0 && !st.selectedUnits.empty()) uIdx = *st.selectedUnits.begin();
        if (uIdx >= 0 && uIdx < static_cast<int>(st.project.terrain.unitPlacements().size())) {
            ImGui::Text("目标单位: #%d (%s)", uIdx, st.project.terrain.unitPlacements()[static_cast<std::size_t>(uIdx)].protoId.c_str());
            ImGui::TextDisabled("左键在地面逐点添加，右键或 Enter 完成，Esc 取消。");
            if (!st.multiPointDrawActive && ImGui::Button("开始为单位画巡逻路线", ImVec2(-1, 0)))
                StartUnitPatrolRouteDraw(st, uIdx);
        } else {
            ImGui::TextDisabled("请先在 Select 工具下选中一个单位，再切换到此工具为其画多点巡逻路线。");
        }
        break;
    }
    default: break;
    }
}

void BeginRouteHandleDrag(EditorState& st, int type, int idx, int sub, const Vec2& hitWorld) {
    auto& vd = VDrags();
    st.routeDragType = type;
    st.routeDragIndex = idx;
    st.routeDragSubIndex = sub;
    st.dragObjStartWorld = hitWorld;
    st.dragStartMouseScreen = ImGui::GetIO().MousePos;
    st.projectDirty = true;
    switch (type) {
    case kRouteDragWaveSpawn:
        if (idx >= 0 && idx < static_cast<int>(st.project.waves.size())) { vd.waveBefore = st.project.waves[static_cast<std::size_t>(idx)]; st.routeDragBeforeA = vd.waveBefore.spawnPos; }
        break;
    case kRouteDragWaveTarget:
        if (idx >= 0 && idx < static_cast<int>(st.project.waves.size())) { vd.waveBefore = st.project.waves[static_cast<std::size_t>(idx)]; st.routeDragBeforeA = vd.waveBefore.targetPos; }
        break;
    case kRouteDragCampPos:
        if (idx >= 0 && idx < static_cast<int>(st.project.creepCamps.size())) { vd.campBefore = st.project.creepCamps[static_cast<std::size_t>(idx)]; st.routeDragBeforeA = vd.campBefore.pos; st.routeDragWaypointsBefore = vd.campBefore.patrolWaypoints; }
        break;
    case kRouteDragCampWaypoint:
        if (idx >= 0 && idx < static_cast<int>(st.project.creepCamps.size())) { vd.campBefore = st.project.creepCamps[static_cast<std::size_t>(idx)]; st.routeDragWaypointsBefore = vd.campBefore.patrolWaypoints; if (sub >= 0 && sub < static_cast<int>(st.routeDragWaypointsBefore.size())) st.routeDragBeforeA = st.routeDragWaypointsBefore[static_cast<std::size_t>(sub)]; }
        break;
    case kRouteDragBridgeFrom:
        if (idx >= 0 && idx < static_cast<int>(st.project.navBridges.size())) { vd.bridgeBefore = st.project.navBridges[static_cast<std::size_t>(idx)]; st.routeDragBeforeA = vd.bridgeBefore.fromPos; }
        break;
    case kRouteDragBridgeTo:
        if (idx >= 0 && idx < static_cast<int>(st.project.navBridges.size())) { vd.bridgeBefore = st.project.navBridges[static_cast<std::size_t>(idx)]; st.routeDragBeforeA = vd.bridgeBefore.toPos; }
        break;
    case kRouteDragWaygateTarget:
        if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) { vd.interBefore = st.project.interactables[static_cast<std::size_t>(idx)]; st.routeDragBeforeA = vd.interBefore.targetPos; }
        break;
    case kRouteDragAiAttackTarget:
        if (idx >= 0 && idx < static_cast<int>(st.project.aiPlayers.size())) { vd.aiBefore = st.project.aiPlayers[static_cast<std::size_t>(idx)]; st.routeDragBeforeA = vd.aiBefore.attackTargetPos; }
        break;
    case kRouteDragUnitWaypoint:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size())) { vd.unitBefore = st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)]; st.routeDragWaypointsBefore = vd.unitBefore.patrolWaypoints; if (sub >= 0 && sub < static_cast<int>(st.routeDragWaypointsBefore.size())) st.routeDragBeforeA = st.routeDragWaypointsBefore[static_cast<std::size_t>(sub)]; }
        break;
    case kRouteDragInteractRadius:
        if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) { vd.interBefore = st.project.interactables[static_cast<std::size_t>(idx)]; st.routeDragBeforeA = {vd.interBefore.radius, 0.0f}; }
        break;
    case kRouteDragCameraTarget:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.cameraPresets().size())) { vd.camBefore = st.project.terrain.cameraPresets()[static_cast<std::size_t>(idx)]; st.routeDragBeforeA = {vd.camBefore.target.x, vd.camBefore.target.z}; }
        break;
    case kRouteDragWaterBodyMove:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.waterBodies().size())) { vd.waterBefore = st.project.terrain.waterBodies()[static_cast<std::size_t>(idx)]; st.routeDragBeforeA = vd.waterBefore.bounds.center(); }
        break;
    case kRouteDragPointLightMove:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.pointLights().size())) { vd.lightBefore = st.project.terrain.pointLights()[static_cast<std::size_t>(idx)]; st.routeDragBeforeA = vd.lightBefore.pos; }
        break;
    case kRouteDragAmbientMove:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.ambientEmitters().size())) { vd.emitterBefore = st.project.terrain.ambientEmitters()[static_cast<std::size_t>(idx)]; st.routeDragBeforeA = vd.emitterBefore.pos; }
        break;
    default: break;
    }
}

void UpdateRouteHandleDragLive(EditorState& st, const Vec2& hitWorld, ImVec2 mouseScreen, ImVec2 vpOrigin, float vpW, float vpH, float aspect) {
    const int type = st.routeDragType;
    const int idx = st.routeDragIndex;
    const int sub = st.routeDragSubIndex;
    const Vec2 delta = hitWorld - st.dragObjStartWorld;
    switch (type) {
    case kRouteDragWaveSpawn:
        if (idx >= 0 && idx < static_cast<int>(st.project.waves.size())) st.project.waves[static_cast<std::size_t>(idx)].spawnPos = st.applyGridSnap(st.routeDragBeforeA + delta);
        break;
    case kRouteDragWaveTarget:
        if (idx >= 0 && idx < static_cast<int>(st.project.waves.size())) st.project.waves[static_cast<std::size_t>(idx)].targetPos = st.applyGridSnap(st.routeDragBeforeA + delta);
        break;
    case kRouteDragCampPos:
        if (idx >= 0 && idx < static_cast<int>(st.project.creepCamps.size())) st.project.creepCamps[static_cast<std::size_t>(idx)].pos = st.applyGridSnap(st.routeDragBeforeA + delta);
        break;
    case kRouteDragCampWaypoint:
        if (idx >= 0 && idx < static_cast<int>(st.project.creepCamps.size())) {
            auto& wps = st.project.creepCamps[static_cast<std::size_t>(idx)].patrolWaypoints;
            if (sub >= 0 && sub < static_cast<int>(wps.size()) && sub < static_cast<int>(st.routeDragWaypointsBefore.size()))
                wps[static_cast<std::size_t>(sub)] = st.applyGridSnap(st.routeDragWaypointsBefore[static_cast<std::size_t>(sub)] + delta);
        }
        break;
    case kRouteDragBridgeFrom:
        if (idx >= 0 && idx < static_cast<int>(st.project.navBridges.size())) st.project.navBridges[static_cast<std::size_t>(idx)].fromPos = st.applyGridSnap(st.routeDragBeforeA + delta);
        break;
    case kRouteDragBridgeTo:
        if (idx >= 0 && idx < static_cast<int>(st.project.navBridges.size())) st.project.navBridges[static_cast<std::size_t>(idx)].toPos = st.applyGridSnap(st.routeDragBeforeA + delta);
        break;
    case kRouteDragWaygateTarget:
        if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) st.project.interactables[static_cast<std::size_t>(idx)].targetPos = st.applyGridSnap(st.routeDragBeforeA + delta);
        break;
    case kRouteDragAiAttackTarget:
        if (idx >= 0 && idx < static_cast<int>(st.project.aiPlayers.size())) st.project.aiPlayers[static_cast<std::size_t>(idx)].attackTargetPos = st.applyGridSnap(st.routeDragBeforeA + delta);
        break;
    case kRouteDragUnitWaypoint:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size())) {
            auto& wps = st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)].patrolWaypoints;
            if (sub >= 0 && sub < static_cast<int>(wps.size()) && sub < static_cast<int>(st.routeDragWaypointsBefore.size()))
                wps[static_cast<std::size_t>(sub)] = st.applyGridSnap(st.routeDragWaypointsBefore[static_cast<std::size_t>(sub)] + delta);
        }
        break;
    case kRouteDragInteractRadius:
        if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) {
            auto& in = st.project.interactables[static_cast<std::size_t>(idx)];
            in.radius = std::clamp(Vec2::distance(in.pos, hitWorld), 0.35f, 60.0f);
        }
        break;
    case kRouteDragCameraTarget:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.cameraPresets().size())) {
            Vec2 planeHit{};
            auto& cp = st.project.terrain.cameraPresets()[static_cast<std::size_t>(idx)];
            Vec2 startPlane{};
            if (ScreenRayOnHorizontalPlane(st, mouseScreen, vpOrigin, vpW, vpH, aspect, VDrags().camBefore.target.y, planeHit) &&
                ScreenRayOnHorizontalPlane(st, st.dragStartMouseScreen, vpOrigin, vpW, vpH, aspect, VDrags().camBefore.target.y, startPlane)) {
                cp.target.x = st.routeDragBeforeA.x + (planeHit.x - startPlane.x);
                cp.target.z = st.routeDragBeforeA.y + (planeHit.y - startPlane.y);
            } else {
                cp.target.x = st.routeDragBeforeA.x + delta.x;
                cp.target.z = st.routeDragBeforeA.y + delta.y;
            }
        }
        break;
    case kRouteDragWaterBodyMove:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.waterBodies().size())) {
            const auto& b0 = VDrags().waterBefore.bounds;
            const float w = b0.maxX - b0.minX, h = b0.maxY - b0.minY;
            st.project.terrain.waterBodies()[static_cast<std::size_t>(idx)].bounds = {b0.minX + delta.x, b0.minY + delta.y, b0.minX + delta.x + w, b0.minY + delta.y + h};
        }
        break;
    case kRouteDragPointLightMove:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.pointLights().size()))
            st.project.terrain.pointLights()[static_cast<std::size_t>(idx)].pos = {st.routeDragBeforeA.x + delta.x, st.routeDragBeforeA.y + delta.y};
        break;
    case kRouteDragAmbientMove:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.ambientEmitters().size()))
            st.project.terrain.ambientEmitters()[static_cast<std::size_t>(idx)].pos = {st.routeDragBeforeA.x + delta.x, st.routeDragBeforeA.y + delta.y};
        break;
    default: return;
    }
    st.projectDirty = true;
}

void FinishRouteHandleDragUndo(EditorState& st) {
    const int type = st.routeDragType;
    const int idx = st.routeDragIndex;
    auto& vd = VDrags();
    switch (type) {
    case kRouteDragWaveSpawn:
    case kRouteDragWaveTarget:
        if (idx >= 0 && idx < static_cast<int>(st.project.waves.size())) {
            const auto b = vd.waveBefore; const auto a = st.project.waves[static_cast<std::size_t>(idx)];
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>("拖动波次锚点",
                [&st, idx, a]() { if (idx >= 0 && idx < static_cast<int>(st.project.waves.size())) st.project.waves[static_cast<std::size_t>(idx)] = a; st.projectDirty = true; },
                [&st, idx, b]() { if (idx >= 0 && idx < static_cast<int>(st.project.waves.size())) st.project.waves[static_cast<std::size_t>(idx)] = b; st.projectDirty = true; }));
        }
        break;
    case kRouteDragCampPos:
    case kRouteDragCampWaypoint:
        if (idx >= 0 && idx < static_cast<int>(st.project.creepCamps.size())) {
            const auto b = vd.campBefore; const auto a = st.project.creepCamps[static_cast<std::size_t>(idx)];
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>("拖动营地/巡逻点",
                [&st, idx, a]() { if (idx >= 0 && idx < static_cast<int>(st.project.creepCamps.size())) st.project.creepCamps[static_cast<std::size_t>(idx)] = a; st.projectDirty = true; },
                [&st, idx, b]() { if (idx >= 0 && idx < static_cast<int>(st.project.creepCamps.size())) st.project.creepCamps[static_cast<std::size_t>(idx)] = b; st.projectDirty = true; }));
        }
        break;
    case kRouteDragBridgeFrom:
    case kRouteDragBridgeTo:
        if (idx >= 0 && idx < static_cast<int>(st.project.navBridges.size())) {
            const auto b = vd.bridgeBefore; const auto a = st.project.navBridges[static_cast<std::size_t>(idx)];
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>("拖动导航桥端点",
                [&st, idx, a]() { if (idx >= 0 && idx < static_cast<int>(st.project.navBridges.size())) st.project.navBridges[static_cast<std::size_t>(idx)] = a; st.projectDirty = true; },
                [&st, idx, b]() { if (idx >= 0 && idx < static_cast<int>(st.project.navBridges.size())) st.project.navBridges[static_cast<std::size_t>(idx)] = b; st.projectDirty = true; }));
        }
        break;
    case kRouteDragWaygateTarget:
    case kRouteDragInteractRadius:
        if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) {
            const auto b = vd.interBefore; const auto a = st.project.interactables[static_cast<std::size_t>(idx)];
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>("拖动交互物终点/半径",
                [&st, idx, a]() { if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) st.project.interactables[static_cast<std::size_t>(idx)] = a; st.projectDirty = true; },
                [&st, idx, b]() { if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) st.project.interactables[static_cast<std::size_t>(idx)] = b; st.projectDirty = true; }));
        }
        break;
    case kRouteDragAiAttackTarget:
        if (idx >= 0 && idx < static_cast<int>(st.project.aiPlayers.size())) {
            const auto b = vd.aiBefore; const auto a = st.project.aiPlayers[static_cast<std::size_t>(idx)];
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>("拖动 AI 进攻目标",
                [&st, idx, a]() { if (idx >= 0 && idx < static_cast<int>(st.project.aiPlayers.size())) st.project.aiPlayers[static_cast<std::size_t>(idx)] = a; st.projectDirty = true; },
                [&st, idx, b]() { if (idx >= 0 && idx < static_cast<int>(st.project.aiPlayers.size())) st.project.aiPlayers[static_cast<std::size_t>(idx)] = b; st.projectDirty = true; }));
        }
        break;
    case kRouteDragUnitWaypoint:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size())) {
            const auto b = vd.unitBefore; const auto a = st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)];
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>("拖动单位巡逻点",
                [&st, idx, a]() { auto& v = st.project.terrain.unitPlacements(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)] = a; st.projectDirty = true; },
                [&st, idx, b]() { auto& v = st.project.terrain.unitPlacements(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)] = b; st.projectDirty = true; }));
        }
        break;
    case kRouteDragCameraTarget:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.cameraPresets().size())) {
            const auto b = vd.camBefore; const auto a = st.project.terrain.cameraPresets()[static_cast<std::size_t>(idx)];
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>("拖动机位预设",
                [&st, idx, a]() { auto& v = st.project.terrain.cameraPresets(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)] = a; st.projectDirty = true; },
                [&st, idx, b]() { auto& v = st.project.terrain.cameraPresets(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)] = b; st.projectDirty = true; }));
        }
        break;
    case kRouteDragWaterBodyMove:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.waterBodies().size())) {
            const auto b = vd.waterBefore; const auto a = st.project.terrain.waterBodies()[static_cast<std::size_t>(idx)];
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>("移动局部水体",
                [&st, idx, a]() { auto& v = st.project.terrain.waterBodies(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)] = a; st.project.terrain.rebuildWalkabilityFromCliffs(); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; },
                [&st, idx, b]() { auto& v = st.project.terrain.waterBodies(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)] = b; st.project.terrain.rebuildWalkabilityFromCliffs(); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; }));
        }
        break;
    case kRouteDragPointLightMove:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.pointLights().size())) {
            const auto b = vd.lightBefore; const auto a = st.project.terrain.pointLights()[static_cast<std::size_t>(idx)];
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>("移动点光源",
                [&st, idx, a]() { auto& v = st.project.terrain.pointLights(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)] = a; st.projectDirty = true; },
                [&st, idx, b]() { auto& v = st.project.terrain.pointLights(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)] = b; st.projectDirty = true; }));
        }
        break;
    case kRouteDragAmbientMove:
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.ambientEmitters().size())) {
            const auto b = vd.emitterBefore; const auto a = st.project.terrain.ambientEmitters()[static_cast<std::size_t>(idx)];
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>("移动环境声源",
                [&st, idx, a]() { auto& v = st.project.terrain.ambientEmitters(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)] = a; st.projectDirty = true; },
                [&st, idx, b]() { auto& v = st.project.terrain.ambientEmitters(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)] = b; st.projectDirty = true; }));
        }
        break;
    default: break;
    }
    st.routeDragType = 0;
    st.routeDragIndex = -1;
    st.routeDragSubIndex = -1;
    st.projectDirty = true;
}

void BeginGizmoAxisDrag(EditorState& st, int axis, const Vec2& hitWorld, ImVec2 mouseScreen, ImVec2 vpOrigin, float vpW, float vpH, float aspect) {
    auto& vd = VDrags();
    st.activeGizmoAxis = axis;
    st.draggingPlacedObj = true;
    st.gizmoDragSuppressClick = true;
    st.dragObjStartWorld = hitWorld;
    st.dragStartMouseScreen = mouseScreen;
    st.gizmoDragAccum = 0.0f;
    const Vec2 c0 = st.selectionCenterWorld();
    st.gizmoDragStartTarget = {c0.x, st.project.terrain.sampleHeight(c0.x, c0.y), c0.y};

    vd.doodadHeightBefore.clear();
    for (int idx : st.selectedDoodads) {
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size()))
            vd.doodadHeightBefore.push_back({idx, st.project.terrain.doodads()[static_cast<std::size_t>(idx)].heightOffset});
    }
    vd.itemPositionsBefore.clear();
    std::set<int> itemIdxs = st.selectedItems;
    if (itemIdxs.empty() && st.selectedItemIdx >= 0 && st.selectedItemIdx < static_cast<int>(st.project.terrain.items().size()))
        itemIdxs.insert(st.selectedItemIdx);
    for (int idx : itemIdxs) {
        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.items().size())) {
            const auto& it = st.project.terrain.items()[static_cast<std::size_t>(idx)];
            vd.itemPositionsBefore.push_back({idx, {it.x, it.y}});
        }
    }
    vd.gUnitsBefore = st.project.terrain.unitPlacements();
    vd.gDoodsBefore = st.project.terrain.doodads();
    vd.gIntersBefore = st.project.interactables;
    vd.gItemsBefore = st.project.terrain.items();

    st.dragStartUnitPositions.clear(); st.dragStartUnitFacings.clear();
    st.dragStartUnitPitches.clear(); st.dragStartUnitRolls.clear(); st.dragStartUnitScales.clear();
    st.dragStartDoodadPositions.clear(); st.dragStartDoodadYaws.clear();
    st.dragStartDoodadPitches.clear(); st.dragStartDoodadRolls.clear(); st.dragStartDoodadScales.clear();
    st.dragStartInteractablePositions.clear(); st.dragStartInteractableYaws.clear(); st.dragStartInteractableScales.clear();
    for (int idx : st.selectedUnits) {
        if (idx < 0 || idx >= static_cast<int>(st.project.terrain.unitPlacements().size())) continue;
        const auto& u = st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)];
        st.dragStartUnitPositions.push_back({idx, {u.x, u.y}});
        st.dragStartUnitFacings.push_back({idx, u.facing});
        st.dragStartUnitPitches.push_back({idx, u.pitch});
        st.dragStartUnitRolls.push_back({idx, u.roll});
        st.dragStartUnitScales.push_back({idx, u.scale});
    }
    for (int idx : st.selectedDoodads) {
        if (idx < 0 || idx >= static_cast<int>(st.project.terrain.doodads().size())) continue;
        const auto& d = st.project.terrain.doodads()[static_cast<std::size_t>(idx)];
        st.dragStartDoodadPositions.push_back({idx, {d.x, d.y}});
        st.dragStartDoodadYaws.push_back({idx, d.yaw});
        st.dragStartDoodadPitches.push_back({idx, d.pitch});
        st.dragStartDoodadRolls.push_back({idx, d.roll});
        st.dragStartDoodadScales.push_back({idx, d.scale});
    }
    std::set<int> interSel = st.selectedInteractables;
    if (st.selectedInteractableIdx >= 0 && st.selectedInteractableIdx < static_cast<int>(st.project.interactables.size()) && interSel.empty())
        interSel.insert(st.selectedInteractableIdx);
    for (int idx : interSel) {
        if (idx < 0 || idx >= static_cast<int>(st.project.interactables.size())) continue;
        const auto& in = st.project.interactables[static_cast<std::size_t>(idx)];
        st.dragStartInteractablePositions.push_back({idx, in.pos});
        st.dragStartInteractableYaws.push_back({idx, in.yaw});
        st.dragStartInteractableScales.push_back({idx, in.scale});
    }
    st.draggingInteractable = !st.dragStartInteractablePositions.empty();
    if (axis == 2 || axis == 5 || axis == 6 || axis == 7 || st.gizmoMode == GizmoMode::Scale) {
        // Keep Scale/Rotate model-only uniform scale and vertical offset clean of interactable side-effects when unused.
    }
    (void)vpOrigin; (void)vpW; (void)vpH; (void)aspect;
}

bool GizmoSceneChanged(const EditorState& st, const ViewportTransientDrags& vd) {
    if (vd.gUnitsBefore.size() != st.project.terrain.unitPlacements().size() ||
        vd.gDoodsBefore.size() != st.project.terrain.doodads().size() ||
        vd.gIntersBefore.size() != st.project.interactables.size() ||
        vd.gItemsBefore.size() != st.project.terrain.items().size()) return true;
    for (std::size_t i = 0; i < vd.gUnitsBefore.size(); ++i) {
        const auto& a = vd.gUnitsBefore[i]; const auto& b = st.project.terrain.unitPlacements()[i];
        if (a.x != b.x || a.y != b.y || a.facing != b.facing || a.pitch != b.pitch || a.roll != b.roll || a.scale != b.scale) return true;
    }
    for (std::size_t i = 0; i < vd.gDoodsBefore.size(); ++i) {
        const auto& a = vd.gDoodsBefore[i]; const auto& b = st.project.terrain.doodads()[i];
        if (a.x != b.x || a.y != b.y || a.yaw != b.yaw || a.pitch != b.pitch || a.roll != b.roll || a.scale != b.scale || a.heightOffset != b.heightOffset) return true;
    }
    for (std::size_t i = 0; i < vd.gIntersBefore.size(); ++i) {
        const auto& a = vd.gIntersBefore[i]; const auto& b = st.project.interactables[i];
        if (a.pos.x != b.pos.x || a.pos.y != b.pos.y || a.yaw != b.yaw || a.scale != b.scale) return true;
    }
    for (std::size_t i = 0; i < vd.gItemsBefore.size(); ++i) {
        const auto& a = vd.gItemsBefore[i]; const auto& b = st.project.terrain.items()[i];
        if (a.x != b.x || a.y != b.y) return true;
    }
    return false;
}

void UpdateGizmoAxisDragLive(EditorState& st, ImVec2 mouseScreen, ImVec2 vpOrigin, float vpW, float vpH, float aspect) {
    const int axis = st.activeGizmoAxis;
    if (axis == 0) return;
    const float dragPx = std::hypot(mouseScreen.x - st.dragStartMouseScreen.x, mouseScreen.y - st.dragStartMouseScreen.y);
    if (dragPx <= 2.0f) return;
    const float mouseDx = mouseScreen.x - st.dragStartMouseScreen.x;
    const float mouseDy = mouseScreen.y - st.dragStartMouseScreen.y;

    if (st.gizmoMode == GizmoMode::Scale) {
        // Model scale is uniform (scale field); tooltip documents that single axis scales the model uniformly.
        const float factor = std::clamp(1.0f + (mouseDx - mouseDy) * 0.008f, 0.25f, 4.0f);
        for (const auto& [idx, s0] : st.dragStartUnitScales) {
            if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size())) {
                const float base = s0 > 0.01f ? s0 : 1.0f;
                st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)].scale = std::clamp(base * factor, 0.3f, 3.5f);
            }
        }
        for (const auto& [idx, s0] : st.dragStartDoodadScales) {
            if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size()))
                st.project.terrain.doodads()[static_cast<std::size_t>(idx)].scale = std::clamp(s0 * factor, 0.3f, 3.5f);
        }
        for (const auto& [idx, s0] : st.dragStartInteractableScales) {
            if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) {
                const float base = s0 > 0.01f ? s0 : 1.0f;
                st.project.interactables[static_cast<std::size_t>(idx)].scale = std::clamp(base * factor, 0.3f, 3.5f);
            }
        }
        st.projectDirty = true;
        return;
    }
    if (st.gizmoMode == GizmoMode::Rotate || axis >= 4) {
        const float gY = st.gizmoDragStartTarget.y;
        ImVec2 centerScr{};
        ProjectScreen(st, {st.gizmoDragStartTarget.x, gY + 0.4f, st.gizmoDragStartTarget.z}, vpOrigin, vpW, vpH, aspect, centerScr);
        const float curAng = std::atan2(mouseScreen.y - centerScr.y, mouseScreen.x - centerScr.x);
        const float startAng = std::atan2(st.dragStartMouseScreen.y - centerScr.y, st.dragStartMouseScreen.x - centerScr.x);
        float dAng = curAng - startAng;
        while (dAng > kPiLocal) dAng -= kPiLocal * 2.0f;
        while (dAng < -kPiLocal) dAng += kPiLocal * 2.0f;
        const float deltaRot = -dAng;
        constexpr float kPitchLimit = 1.5533431f;
        if (axis == 5) {
            for (const auto& [idx, p0] : st.dragStartUnitPitches)
                if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size()))
                    st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)].pitch = std::clamp(p0 + deltaRot, -kPitchLimit, kPitchLimit);
            for (const auto& [idx, p0] : st.dragStartDoodadPitches)
                if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size()))
                    st.project.terrain.doodads()[static_cast<std::size_t>(idx)].pitch = std::clamp(p0 + deltaRot, -kPitchLimit, kPitchLimit);
        } else if (axis == 6) {
            for (const auto& [idx, r0] : st.dragStartUnitRolls)
                if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size()))
                    st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)].roll = std::clamp(r0 + deltaRot, -kPiLocal, kPiLocal);
            for (const auto& [idx, r0] : st.dragStartDoodadRolls)
                if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size()))
                    st.project.terrain.doodads()[static_cast<std::size_t>(idx)].roll = std::clamp(r0 + deltaRot, -kPiLocal, kPiLocal);
        } else {
            for (const auto& [idx, f0] : st.dragStartUnitFacings)
                if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size()))
                    st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)].facing = st.applyAngleSnap(f0 + deltaRot);
            for (const auto& [idx, y0] : st.dragStartDoodadYaws)
                if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size()))
                    st.project.terrain.doodads()[static_cast<std::size_t>(idx)].yaw = st.applyAngleSnap(y0 + deltaRot);
            for (const auto& [idx, y0] : st.dragStartInteractableYaws)
                if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size()))
                    st.project.interactables[static_cast<std::size_t>(idx)].yaw = st.applyAngleSnap(y0 + deltaRot);
        }
        st.projectDirty = true;
        return;
    }
    // Translate: intersect the horizontal plane through gizmo axis origin for exact X / Z projection.
    Vec2 curPlane{}, startPlane{};
    const float planeY = st.gizmoDragStartTarget.y + 0.4f;
    const bool planeOk = ScreenRayOnHorizontalPlane(st, mouseScreen, vpOrigin, vpW, vpH, aspect, planeY, curPlane) &&
                         ScreenRayOnHorizontalPlane(st, st.dragStartMouseScreen, vpOrigin, vpW, vpH, aspect, planeY, startPlane);
    const Vec2 delta = planeOk ? (curPlane - startPlane) : (st.lastCursorHit ? (st.lastCursorWorld - st.dragObjStartWorld) : Vec2{0.0f, 0.0f});
    auto applyMove = [&](Vec2 mv) {
        for (const auto& [idx, p0] : st.dragStartUnitPositions) {
            if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size())) {
                auto& u = st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)];
                Vec2 np = st.applyGridSnap(p0 + mv); u.x = np.x; u.y = np.y;
            }
        }
        for (const auto& [idx, p0] : st.dragStartDoodadPositions) {
            if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size())) {
                auto& d = st.project.terrain.doodads()[static_cast<std::size_t>(idx)];
                Vec2 np = st.applyGridSnap(p0 + mv); d.x = np.x; d.y = np.y;
            }
        }
        for (const auto& [idx, p0] : st.dragStartInteractablePositions) {
            if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size()))
                st.project.interactables[static_cast<std::size_t>(idx)].pos = st.applyGridSnap(p0 + mv);
        }
        for (const auto& [idx, p0] : VDrags().itemPositionsBefore) {
            if (idx >= 0 && idx < static_cast<int>(st.project.terrain.items().size())) {
                Vec2 np = st.applyGridSnap(p0 + mv);
                st.project.terrain.items()[static_cast<std::size_t>(idx)].x = np.x;
                st.project.terrain.items()[static_cast<std::size_t>(idx)].y = np.y;
            }
        }
        st.projectDirty = true;
    };
    if (axis == 1) applyMove({delta.x, 0.0f});
    else if (axis == 3) applyMove({0.0f, delta.y});
    else if (axis == 2) {
        // Doodads lift vertically via heightOffset; ground-bound units move along view-forward XZ.
        Vec3 fwd = (st.camera.target - st.camera.eyePosition()); fwd = fwd.normalized();
        Vec2 fwdXZ{fwd.x, fwd.z};
        if (fwdXZ.length() < 1e-4f) fwdXZ = {0.0f, -1.0f};
        fwdXZ = fwdXZ.normalized();
        const float depthStep = -mouseDy * 0.04f;
        applyMove({fwdXZ.x * depthStep, fwdXZ.y * depthStep});
        for (const auto& [idx, p0] : st.dragStartDoodadPositions) {
            if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size())) {
                st.project.terrain.doodads()[static_cast<std::size_t>(idx)].x = p0.x;
                st.project.terrain.doodads()[static_cast<std::size_t>(idx)].y = p0.y;
            }
        }
        for (const auto& [idx, h0] : VDrags().doodadHeightBefore) {
            if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size()))
                st.project.terrain.doodads()[static_cast<std::size_t>(idx)].heightOffset = std::clamp(h0 - mouseDy * 0.03f, -10.0f, 50.0f);
        }
    }
}

void FinishGizmoAxisDragUndo(EditorState& st) {
    auto& vd = VDrags();
    if (GizmoSceneChanged(st, vd)) {
        auto uA = st.project.terrain.unitPlacements();
        auto dA = st.project.terrain.doodads();
        auto iA = st.project.interactables;
        auto itA = st.project.terrain.items();
        st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
            "Gizmo 轴向变换选中对象",
            [&st, uA, dA, iA, itA]() {
                st.project.terrain.unitPlacements() = uA; st.project.terrain.doodads() = dA;
                st.project.interactables = iA; st.project.terrain.items() = itA;
                st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true;
            },
            [&st, uB = vd.gUnitsBefore, dB = vd.gDoodsBefore, iB = vd.gIntersBefore, itB = vd.gItemsBefore]() {
                st.project.terrain.unitPlacements() = uB; st.project.terrain.doodads() = dB;
                st.project.interactables = iB; st.project.terrain.items() = itB;
                st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true;
            }
        ));
        st.project.terrain.rebuildWalkabilityFromCliffs();
    }
    st.activeGizmoAxis = 0;
    st.gizmoDragSuppressClick = true;
}

void FinishMultiPointDrawLocal(EditorState& st, bool commit) {
    auto done = st.multiPointDrawDone;
    const auto pts = st.multiPointDrawPoints;
    const bool invoke = commit && pts.size() >= 2 && static_cast<bool>(done);
    st.multiPointDrawActive = false;
    st.multiPointDrawDone = nullptr;
    st.multiPointDrawPoints.clear();
    st.multiPointDrawLabel.clear();
    if (invoke) done(pts);
}

void ClearItemSelectionLocal(EditorState& st) {
    st.selectedItems.clear();
    st.selectedItemIdx = -1;
}

void SelectSingleItemCleanLocal(EditorState& st, int idx) {
    st.selectSingleItem(idx);
    st.selectedUnits.clear(); st.selectedPlacedUnitIdx = -1;
    st.selectedDoodads.clear(); st.selectedDoodadIdx = -1;
    st.selectedInteractables.clear(); st.selectedInteractableIdx = -1;
    st.selectedRegions.clear(); st.selectedRegionIdx = -1;
    st.selectedCameras.clear(); st.selectedCameraIdx = -1;
}

} // namespace

namespace {
void DrawExtendedEditorOverlays(EditorState& st, ImDrawList* dl, ImVec2 vpOrigin, float vpW, float vpH,
                                float aspect, const TerrainMap& activeTerrain) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool hovered = ImGui::IsItemHovered();
    auto labelText = [&](ImVec2 p, ImU32 col, const std::string& text) {
        dl->AddText({p.x + 1.0f, p.y + 1.0f}, IM_COL32(0, 0, 0, 220), text.c_str());
        dl->AddText(p, col, text.c_str());
    };
    auto projGround = [&](Vec2 w, float yOff, ImVec2& out) -> bool {
        return ProjectScreen(st, {w.x, activeTerrain.sampleHeight(w.x, w.y) + yOff, w.y},
                             vpOrigin, vpW, vpH, aspect, out);
    };
    auto drawWorldCircle2D = [&](Vec2 center, float radius, ImU32 col, float thickness = 1.6f, int segs = 32) {
        ImVec2 prev{}; bool hasPrev = false;
        for (int s = 0; s <= segs; ++s) {
            const float a = static_cast<float>(s) * (kPiLocal * 2.0f) / static_cast<float>(segs);
            ImVec2 cur{};
            if (projGround({center.x + radius * std::cos(a), center.y + radius * std::sin(a)}, 0.25f, cur)) {
                if (hasPrev) dl->AddLine(prev, cur, col, thickness);
                prev = cur; hasPrev = true;
            } else hasPrev = false;
        }
    };

    // 1) Unit instanceTag badges above nameplates.
    for (const auto& up : st.project.terrain.unitPlacements()) {
        if (up.instanceTag.empty() || !st.layerShowUnits) continue;
        ImVec2 p{};
        if (!projGround({up.x, up.y}, 2.8f, p)) continue;
        const std::string tag = "[" + up.instanceTag + "]";
        const ImVec2 ts = ImGui::CalcTextSize(tag.c_str());
        dl->AddRectFilled({p.x - ts.x * 0.5f - 3.0f, p.y - 2.0f}, {p.x + ts.x * 0.5f + 3.0f, p.y + ts.y + 1.0f}, IM_COL32(28, 18, 48, 185), 3.0f);
        labelText({p.x - ts.x * 0.5f, p.y}, IM_COL32(255, 228, 120, 245), tag);
    }

    // 2) Route endpoint grab handles (hover/drag enlarge & brighten).
    if (st.showGameplayRoutesOverlay || st.routeDragType != 0) {
        const auto handles = CollectRouteHandles(st);
        for (const auto& rh : handles) {
            ImVec2 hp{};
            if (!projGround(rh.world, 0.55f, hp)) continue;
            const bool isActive = (st.routeDragType == rh.type && st.routeDragIndex == rh.index && st.routeDragSubIndex == rh.subIndex);
            const bool isHover = !isActive && std::hypot(io.MousePos.x - hp.x, io.MousePos.y - hp.y) < 11.0f;
            const float r = isActive ? 8.0f : (isHover ? 7.5f : 5.0f);
            const ImU32 fill = (isActive || isHover) ? IM_COL32(255, 250, 190, 255) : rh.color;
            dl->AddCircleFilled(hp, r, fill);
            dl->AddCircle(hp, r + 1.5f, (isActive || isHover) ? IM_COL32(255, 240, 120, 255) : IM_COL32(20, 24, 32, 230), 0, 1.6f);
            if (isHover && hovered) ImGui::SetTooltip("%s", rh.tip);
        }
    }

    // 3) Point lights & ambient emitter markers (position orb + ground radius ring).
    if (st.layerShowPointLights || st.activeTool == ViewportTool::PlacePointLight) {
        for (const auto& pl : st.project.terrain.pointLights()) {
            const ImU32 c = ImGui::ColorConvertFloat4ToU32({pl.color.r, pl.color.g, pl.color.b, 1.0f});
            const ImU32 soft = ImGui::ColorConvertFloat4ToU32({pl.color.r, pl.color.g, pl.color.b, 0.55f});
            drawWorldCircle2D(pl.pos, std::max(1.0f, pl.radius), soft, 1.3f, 32);
            ImVec2 sp{};
            if (!ProjectScreen(st, {pl.pos.x, activeTerrain.sampleHeight(pl.pos.x, pl.pos.y) + pl.heightOffset, pl.pos.y}, vpOrigin, vpW, vpH, aspect, sp)) continue;
            dl->AddCircleFilled(sp, 6.0f, pl.enabled ? c : IM_COL32(100, 100, 100, 220));
            dl->AddCircle(sp, 8.0f, IM_COL32(30, 25, 15, 220), 0, 1.6f);
            labelText({sp.x + 9.0f, sp.y - 9.0f}, c, std::format("光 {} ({:.0f}m)", pl.id, pl.radius));
        }
    }
    if (st.selectedPointLightIdx >= 0 && st.selectedPointLightIdx < static_cast<int>(st.project.terrain.pointLights().size())) {
        const auto& pl = st.project.terrain.pointLights()[static_cast<std::size_t>(st.selectedPointLightIdx)];
        drawWorldCircle2D(pl.pos, std::max(1.0f, pl.radius), IM_COL32(255, 250, 180, 235), 2.4f, 36);
    }
    if (st.layerShowAmbientEmitters || st.activeTool == ViewportTool::PlaceAmbientEmitter) {
        for (const auto& em : st.project.terrain.ambientEmitters()) {
            drawWorldCircle2D(em.pos, std::max(1.0f, em.radius), IM_COL32(186, 120, 255, 105), 1.2f, 32);
            ImVec2 sp{};
            if (!ProjectScreen(st, {em.pos.x, activeTerrain.sampleHeight(em.pos.x, em.pos.y) + em.heightOffset, em.pos.y}, vpOrigin, vpW, vpH, aspect, sp)) continue;
            dl->AddCircleFilled(sp, 6.0f, em.enabled ? IM_COL32(176, 106, 255, 240) : IM_COL32(100, 90, 120, 200));
            dl->AddCircle(sp, 8.5f, IM_COL32(245, 225, 255, 235), 0, 1.6f);
            labelText({sp.x + 9.0f, sp.y - 9.0f}, IM_COL32(224, 190, 255, 245), std::format("音 {} {}", em.id, em.clipId));
        }
    }

    // 4) Local water body creation preview + selected water outline.
    if (st.waterBodyDragActive) {
        const float x0 = std::min(st.waterBodyDragStart.x, st.waterBodyDragEnd.x);
        const float x1 = std::max(st.waterBodyDragStart.x, st.waterBodyDragEnd.x);
        const float y0 = std::min(st.waterBodyDragStart.y, st.waterBodyDragEnd.y);
        const float y1 = std::max(st.waterBodyDragStart.y, st.waterBodyDragEnd.y);
        const Vec2 cs[4] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
        ImVec2 ps[4]; bool ok = true;
        for (int k = 0; k < 4; ++k) ok &= projGround(cs[k], 0.45f, ps[k]);
        if (ok) {
            dl->AddQuadFilled(ps[0], ps[1], ps[2], ps[3], IM_COL32(56, 206, 255, 72));
            for (int k = 0; k < 4; ++k) dl->AddLine(ps[k], ps[(k + 1) % 4], IM_COL32(120, 238, 255, 245), 2.4f);
            labelText(ps[0], IM_COL32(150, 245, 255, 255), std::format("局部水域 {:.1f} × {:.1f}m", x1 - x0, y1 - y0));
        }
    }
    if (st.selectedWaterBodyIdx >= 0 && st.selectedWaterBodyIdx < static_cast<int>(st.project.terrain.waterBodies().size())) {
        const auto& wb = st.project.terrain.waterBodies()[static_cast<std::size_t>(st.selectedWaterBodyIdx)];
        ImVec2 p0, p1, p2, p3;
        const Rect b = wb.bounds;
        if (projGround({b.minX, b.minY}, 0.55f, p0) && projGround({b.maxX, b.minY}, 0.55f, p1) &&
            projGround({b.maxX, b.maxY}, 0.55f, p2) && projGround({b.minX, b.maxY}, 0.55f, p3)) {
            ImU32 c = IM_COL32(255, 232, 90, 245);
            dl->AddLine(p0, p1, c, 2.2f); dl->AddLine(p1, p2, c, 2.2f);
            dl->AddLine(p2, p3, c, 2.2f); dl->AddLine(p3, p0, c, 2.2f);
            labelText(p0, c, wb.id + " 可拖动/调水面");
        }
    }

    // 5) Measurement distances / closed polygon area / angle.
    if (st.activeTool == ViewportTool::MeasureTool && !st.measurePoints.empty()) {
        const std::size_t n = st.measurePoints.size();
        float total = 0.0f;
        for (std::size_t i = 1; i < n; ++i) total += Vec2::distance(st.measurePoints[i - 1], st.measurePoints[i]);
        for (std::size_t i = 1; i < n; ++i) {
            ImVec2 a{}, b{};
            if (projGround(st.measurePoints[i - 1], 0.45f, a) && projGround(st.measurePoints[i], 0.45f, b)) {
                dl->AddLine(a, b, IM_COL32(255, 232, 70, 245), 2.6f);
                const float segM = Vec2::distance(st.measurePoints[i - 1], st.measurePoints[i]);
                labelText({(a.x + b.x) * 0.5f + 4.0f, (a.y + b.y) * 0.5f - 12.0f}, IM_COL32(255, 240, 130, 255), std::format("{:.2f}m", segM));
            }
        }
        if (n >= 3) {
            ImVec2 pFirst{}, pLast{}, pSecond{}, pMid{};
            projGround(st.measurePoints[0], 0.42f, pFirst);
            projGround(st.measurePoints[1], 0.42f, pSecond);
            projGround(st.measurePoints[2], 0.42f, pLast);
            projGround({(st.measurePoints[0].x + st.measurePoints[1].x + st.measurePoints[2].x) / 3.0f,
                        (st.measurePoints[0].y + st.measurePoints[1].y + st.measurePoints[2].y) / 3.0f}, 0.42f, pMid);
            for (std::size_t i = 0; i < n; ++i) {
                ImVec2 a{}, b{};
                if (projGround(st.measurePoints[i], 0.42f, a) && projGround(st.measurePoints[(i + 1) % n], 0.42f, b))
                    dl->AddLine(a, b, IM_COL32(120, 235, 255, 185), 1.6f);
            }
            float area = 0.0f;
            for (std::size_t i = 0; i < n; ++i) {
                const auto& a = st.measurePoints[i];
                const auto& b = st.measurePoints[(i + 1) % n];
                area += a.x * b.y - b.x * a.y;
            }
            area = std::abs(area) * 0.5f;
            labelText({pMid.x + 6.0f, pMid.y - 6.0f}, IM_COL32(120, 240, 255, 255), std::format("面积 {:.1f} m²", area));
            Vec2 v1 = st.measurePoints[0] - st.measurePoints[1];
            Vec2 v2 = st.measurePoints[2] - st.measurePoints[1];
            if (v1.length() > 1e-4f && v2.length() > 1e-4f) {
                const float cosA = std::clamp(Vec2::dot(v1, v2) / (v1.length() * v2.length()), -1.0f, 1.0f);
                labelText({pSecond.x + 8.0f, pSecond.y - 14.0f}, IM_COL32(255, 200, 90, 255),
                          std::format("∠{:.1f}°", std::acos(cosA) * 180.0f / kPiLocal));
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            ImVec2 p{};
            if (projGround(st.measurePoints[i], 0.45f, p)) {
                dl->AddCircleFilled(p, 4.5f, IM_COL32(255, 240, 110, 255));
                labelText({p.x + 6.0f, p.y + 2.0f}, IM_COL32(255, 240, 160, 245), std::to_string(i + 1));
            }
        }
        labelText({vpOrigin.x + 14.0f, vpOrigin.y + 40.0f}, IM_COL32(255, 236, 110, 255),
                  std::format("[测量尺] 点 {} | 总长 {:.2f}m (右键撤销点)", n, total));
    }

    // 6) Path test start/goal/path & NavMesh polygon overlay (hash-cached rebuild).
    if (!st.pathTestPoints.empty()) {
        ImVec2 ps{};
        if (projGround(st.pathTestPoints[0], 0.6f, ps)) {
            dl->AddCircleFilled(ps, 7.5f, IM_COL32(72, 240, 110, 255));
            dl->AddCircle(ps, 10.0f, IM_COL32(230, 255, 230, 255), 0, 2.0f);
            labelText({ps.x + 11.0f, ps.y - 12.0f}, IM_COL32(140, 255, 160, 255), "起点");
        }
    }
    if (st.pathTestPoints.size() >= 2) {
        ImVec2 pg{};
        if (projGround(st.pathTestPoints[1], 0.6f, pg)) {
            dl->AddCircleFilled(pg, 7.5f, IM_COL32(255, 72, 66, 255));
            dl->AddCircle(pg, 10.0f, IM_COL32(255, 225, 220, 255), 0, 2.0f);
            labelText({pg.x + 11.0f, pg.y - 12.0f}, IM_COL32(255, 140, 130, 255), "终点");
        }
    }
    if (!st.pathTestResult.empty()) {
        const ImU32 pCol = st.pathTestReachable ? IM_COL32(70, 255, 120, 250) : IM_COL32(255, 80, 70, 250);
        ImVec2 prev{}; bool hasPrev = false;
        for (const auto& wp : st.pathTestResult) {
            ImVec2 cur{};
            if (projGround(wp, 0.5f, cur)) {
                if (hasPrev) dl->AddLine(prev, cur, pCol, 3.0f);
                prev = cur; hasPrev = true;
            } else hasPrev = false;
        }
    }
    if (st.activeTool == ViewportTool::PathTestTool) {
        for (const auto& b : st.project.navBridges) {
            ImVec2 a{}, c{};
            if (projGround(b.fromPos, 0.55f, a) && projGround(b.toPos, 0.55f, c)) {
                dl->AddLine(a, c, IM_COL32(110, 225, 255, 210), 2.2f);
                dl->AddCircleFilled(a, 4.0f, IM_COL32(110, 225, 255, 240));
                dl->AddCircleFilled(c, 4.0f, IM_COL32(110, 225, 255, 240));
            }
        }
    }
    if (st.showNavMeshPolysOverlay) {
        struct NavCache {
            NavMesh mesh;
            std::vector<NavPolyCell> polys;
            uint64_t hash = 0;
            bool valid = false;
        };
        static NavCache s_navCache;
        uint64_t navHash = 1469598103934665603ULL;
        auto mixU64 = [&](uint64_t v) { navHash ^= v; navHash *= 1099511628211ULL; };
        mixU64(static_cast<uint64_t>(st.project.terrain.width()));
        mixU64(static_cast<uint64_t>(st.project.terrain.height()));
        for (float h : st.project.terrain.heights()) { uint32_t bits = 0; std::memcpy(&bits, &h, 4); mixU64(bits); }
        for (uint8_t c : st.project.terrain.cliffs()) mixU64(c);
        for (uint8_t p : st.project.terrain.pathing()) mixU64(p);
        for (const auto& b : st.project.navBridges) {
            for (float f : {b.fromPos.x, b.fromPos.y, b.toPos.x, b.toPos.y}) { uint32_t bits = 0; std::memcpy(&bits, &f, 4); mixU64(bits); }
            mixU64(static_cast<uint64_t>(std::round(b.width * 100.0f)));
        }
        if (!s_navCache.valid || s_navCache.hash != navHash) {
            s_navCache.mesh.buildFromTerrain(st.project.terrain, st.project.navBridges);
            s_navCache.polys = s_navCache.mesh.polys();
            s_navCache.hash = navHash;
            s_navCache.valid = true;
        }
        static const ImU32 kLayerFill[5] = {
            IM_COL32(60, 220, 230, 34), IM_COL32(80, 130, 255, 38), IM_COL32(170, 90, 255, 38),
            IM_COL32(80, 230, 120, 36), IM_COL32(255, 170, 60, 40)
        };
        static const ImU32 kLayerLine[5] = {
            IM_COL32(80, 235, 245, 135), IM_COL32(110, 160, 255, 140), IM_COL32(195, 130, 255, 140),
            IM_COL32(100, 250, 145, 140), IM_COL32(255, 190, 90, 145)
        };
        const float ts = st.project.terrain.tileSize();
        for (const auto& poly : s_navCache.polys) {
            const uint8_t li = static_cast<uint8_t>(poly.layer % 5);
            const float wx0 = static_cast<float>(poly.minX) * ts;
            const float wy0 = static_cast<float>(poly.minY) * ts;
            const float wx1 = static_cast<float>(poly.maxX + 1) * ts;
            const float wy1 = static_cast<float>(poly.maxY + 1) * ts;
            const Vec2 cs[4] = {{wx0, wy0}, {wx1, wy0}, {wx1, wy1}, {wx0, wy1}};
            ImVec2 ps[4]; bool ok = true;
            for (int k = 0; k < 4; ++k) ok &= projGround(cs[k], 0.12f, ps[k]);
            if (!ok) continue;
            dl->AddQuadFilled(ps[0], ps[1], ps[2], ps[3], kLayerFill[li]);
            for (int k = 0; k < 4; ++k) dl->AddLine(ps[k], ps[(k + 1) % 4], kLayerLine[li], 1.0f);
        }
    }

    // 7) Multi-point polyline & rubber-band to cursor.
    if (st.multiPointDrawActive) {
        ImVec2 prev{}; bool hasPrev = false;
        for (std::size_t i = 0; i < st.multiPointDrawPoints.size(); ++i) {
            ImVec2 cur{};
            if (projGround(st.multiPointDrawPoints[i], 0.65f, cur)) {
                if (hasPrev) dl->AddLine(prev, cur, IM_COL32(80, 245, 255, 255), 3.0f);
                dl->AddCircleFilled(cur, 6.0f, IM_COL32(255, 232, 80, 255));
                labelText({cur.x + 8.0f, cur.y - 8.0f}, IM_COL32(255, 245, 160, 255), std::to_string(i + 1));
                prev = cur; hasPrev = true;
            } else hasPrev = false;
        }
        if (hasPrev && st.lastCursorHit) {
            ImVec2 cur{};
            if (projGround(st.lastCursorWorld, 0.65f, cur)) {
                for (int s = 0; s < 12; s += 2) {
                    const float t0 = static_cast<float>(s) / 12.0f, t1 = static_cast<float>(s + 1) / 12.0f;
                    dl->AddLine({prev.x + (cur.x - prev.x) * t0, prev.y + (cur.y - prev.y) * t0},
                                {prev.x + (cur.x - prev.x) * t1, prev.y + (cur.y - prev.y) * t1},
                                IM_COL32(120, 255, 200, 220), 2.0f);
                }
            }
        }
        const std::string prompt = st.multiPointDrawLabel.empty() ? "左键加点，右键/Enter 完成，Esc 取消"
            : st.multiPointDrawLabel + "（左键加点 / 右键或 Enter 完成 / Esc 取消）";
        const ImVec2 tsz = ImGui::CalcTextSize(prompt.c_str());
        ImVec2 p0{vpOrigin.x + (vpW - tsz.x) * 0.5f - 12.0f, vpOrigin.y + 56.0f};
        dl->AddRectFilled(p0, {p0.x + tsz.x + 24.0f, p0.y + tsz.y + 12.0f}, IM_COL32(16, 42, 48, 225), 5.0f);
        labelText({p0.x + 12.0f, p0.y + 6.0f}, IM_COL32(130, 255, 230, 255), prompt);
    }

    // 8) Generic pick banner & crosshair.
    if (st.pickRequest.mode != 0) {
        const std::string prompt = (st.pickRequest.prompt.empty() ? "请在视口点击目标" : st.pickRequest.prompt) + "  —  左键确认 / 右键或 Esc 取消";
        const ImVec2 tsz = ImGui::CalcTextSize(prompt.c_str());
        ImVec2 p0{vpOrigin.x + (vpW - tsz.x) * 0.5f - 14.0f, vpOrigin.y + 12.0f};
        dl->AddRectFilled(p0, {p0.x + tsz.x + 28.0f, p0.y + tsz.y + 14.0f}, IM_COL32(48, 30, 10, 235), 5.0f);
        dl->AddRect(p0, {p0.x + tsz.x + 28.0f, p0.y + tsz.y + 14.0f}, IM_COL32(255, 206, 80, 240), 5.0f, 0, 1.5f);
        labelText({p0.x + 14.0f, p0.y + 7.0f}, IM_COL32(255, 232, 150, 255), prompt);
        if (st.lastCursorHit) {
            ImVec2 cp{};
            if (projGround(st.lastCursorWorld, 0.5f, cp)) {
                dl->AddCircle(cp, 12.0f, IM_COL32(255, 210, 80, 240), 20, 2.0f);
                dl->AddLine({cp.x - 18.0f, cp.y}, {cp.x + 18.0f, cp.y}, IM_COL32(255, 210, 80, 220), 1.5f);
                dl->AddLine({cp.x, cp.y - 18.0f}, {cp.x, cp.y + 18.0f}, IM_COL32(255, 210, 80, 220), 1.5f);
            }
        }
    }

    // 9) Gizmo hover / active axis highlight overlay.
    const int hlAxis = (st.activeGizmoAxis != 0) ? st.activeGizmoAxis : st.hoveredGizmoAxis;
    if (hlAxis != 0 && st.activeTool == ViewportTool::Select && st.hasAnySelection()) {
        const Vec2 c = st.selectionCenterWorld();
        const float gY = activeTerrain.sampleHeight(c.x, c.y);
        const ImU32 hiCol = IM_COL32(255, 255, 140, 255);
        ImVec2 pa{}, pb{};
        if (hlAxis == 1) {
            ProjectScreen(st, {c.x, gY + 0.4f, c.y}, vpOrigin, vpW, vpH, aspect, pa);
            ProjectScreen(st, {c.x + 1.85f, gY + 0.4f, c.y}, vpOrigin, vpW, vpH, aspect, pb);
            dl->AddLine(pa, pb, hiCol, 4.5f);
        } else if (hlAxis == 3) {
            ProjectScreen(st, {c.x, gY + 0.4f, c.y}, vpOrigin, vpW, vpH, aspect, pa);
            ProjectScreen(st, {c.x, gY + 0.4f, c.y + 1.85f}, vpOrigin, vpW, vpH, aspect, pb);
            dl->AddLine(pa, pb, hiCol, 4.5f);
        } else if (hlAxis == 2) {
            ProjectScreen(st, {c.x, gY + 0.4f, c.y}, vpOrigin, vpW, vpH, aspect, pa);
            ProjectScreen(st, {c.x, gY + 2.25f, c.y}, vpOrigin, vpW, vpH, aspect, pb);
            dl->AddLine(pa, pb, hiCol, 4.5f);
        } else if (hlAxis >= 4 && hlAxis <= 6) {
            const float rr = 0.78f;
            const Vec3 rc{c.x, gY + 0.16f, c.y};
            ImVec2 prev{};
            bool hasP = false;
            for (int s = 0; s <= 32; ++s) {
                const float a = static_cast<float>(s) * (kPiLocal * 2.0f) / 32.0f;
                Vec3 wp = (hlAxis == 4) ? Vec3{rc.x + rr * std::cos(a), rc.y, rc.z + rr * std::sin(a)}
                        : (hlAxis == 5) ? Vec3{rc.x + rr * std::cos(a), rc.y + rr * std::sin(a), rc.z}
                                        : Vec3{rc.x, rc.y + rr * std::cos(a), rc.z + rr * std::sin(a)};
                ImVec2 cur{};
                if (ProjectScreen(st, wp, vpOrigin, vpW, vpH, aspect, cur) && hasP) dl->AddLine(prev, cur, hiCol, 3.5f);
                prev = cur; hasP = true;
            }
        }
    }
}
} // namespace

bool TryConsumeViewportPickRequest(EditorState& st, bool leftClicked, const Vec2& hitWorld) {
    if (st.pickRequest.mode == 0) return false;
    const bool rightReleased = ImGui::IsMouseReleased(ImGuiMouseButton_Right) && !ImGui::IsMouseDragging(ImGuiMouseButton_Right, 4.0f);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || rightReleased) {
        st.pickRequest.reset();
        st.statusBanner = "已取消视口拾取";
        return true;
    }
    if (!leftClicked || !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return true;
    if (st.pickRequest.mode == 1) {
        auto cb = st.pickRequest.onPick;
        st.pickRequest.reset();
        if (cb) cb("", hitWorld.x, hitWorld.y);
        return true;
    }
    if (st.pickRequest.mode == 2) {
        auto& units = st.project.terrain.unitPlacements();
        int bestIdx = -1;
        float bestD = 2.5f;
        for (int i = 0; i < static_cast<int>(units.size()); ++i) {
            const float d = Vec2::distance({units[static_cast<std::size_t>(i)].x, units[static_cast<std::size_t>(i)].y}, hitWorld);
            if (d <= bestD) { bestD = d; bestIdx = i; }
        }
        if (bestIdx < 0) {
            st.statusBanner = "请点击一个场景单位（需距点击点 2.5m 内，右键/Esc 取消）";
            return true; // keep pickRequest active so the user can click again
        }
        const UnitPlacement beforeOne = units[static_cast<std::size_t>(bestIdx)];
        std::string tag = beforeOne.instanceTag;
        if (tag.empty()) {
            tag = UniqueIdFor(units, "unit_tag_" + std::to_string(bestIdx + 1) + "_", [](const UnitPlacement& u) { return u.instanceTag; });
            units[static_cast<std::size_t>(bestIdx)].instanceTag = tag;
            const UnitPlacement afterOne = units[static_cast<std::size_t>(bestIdx)];
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                "为单位生成实例标签 " + tag,
                [&st, bestIdx, afterOne]() { auto& v = st.project.terrain.unitPlacements(); if (bestIdx >= 0 && bestIdx < static_cast<int>(v.size())) v[static_cast<std::size_t>(bestIdx)] = afterOne; st.projectDirty = true; },
                [&st, bestIdx, beforeOne]() { auto& v = st.project.terrain.unitPlacements(); if (bestIdx >= 0 && bestIdx < static_cast<int>(v.size())) v[static_cast<std::size_t>(bestIdx)] = beforeOne; st.projectDirty = true; }
            ));
            st.projectDirty = true;
        }
        const float ux = units[static_cast<std::size_t>(bestIdx)].x, uy = units[static_cast<std::size_t>(bestIdx)].y;
        auto cb = st.pickRequest.onPick;
        st.pickRequest.reset();
        if (cb) cb(tag, ux, uy);
        return true;
    }
    return true;
}

void DrawToolsAndSceneWindow(EditorState& st) {
    if (!ImGui::Begin(kWinTools)) {
        ImGui::End();
        return;
    }

    // 1. Interactive Minimap with Zoom & Layer Toggles
    if (ImGui::CollapsingHeader("实时小地图与图层", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImVec2 mmPos = ImGui::GetCursorScreenPos();
        float mmSz = std::min(st.minimapSizePx, ImGui::GetContentRegionAvail().x);
        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(st.renderer.minimapTextureId())), ImVec2(mmSz, mmSz));
        HelpTooltip("左键点击或拖拽小地图可快速定位 3D 视口镜头");
        if (ImGui::IsItemHovered() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            ImGuiIO& io = ImGui::GetIO();
            float u = std::clamp((io.MousePos.x - mmPos.x) / std::max(mmSz, 1.0f), 0.0f, 1.0f);
            float v = std::clamp((io.MousePos.y - mmPos.y) / std::max(mmSz, 1.0f), 0.0f, 1.0f);
            st.camTransitionActive = false;
            st.camera.target.x = u * st.project.terrain.worldWidth();
            st.camera.target.z = v * st.project.terrain.worldHeight();
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderFloat("##MMSz", &st.minimapSizePx, 130.0f, 280.0f, "小地图尺寸 %.0fpx");
        ImGui::Checkbox("单位##mm", &st.renderOpts.minimapShowUnits); ImGui::SameLine();
        ImGui::Checkbox("区域##mm", &st.renderOpts.minimapShowRegions); ImGui::SameLine();
        ImGui::Checkbox("视野框##mm", &st.renderOpts.minimapShowCamera);
    }

    // 2. Grouped Visual Toolbar (all viewport tools, grouped by workflow)
    if (ImGui::CollapsingHeader("场景工具箱", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::TextDisabled("选择与路径");
        DrawToolGrid(st, {
            {ViewportTool::Select,            "Q", "选择/Gizmo", "左键选/拖拽，Shift加选，空地拖拽框选，G/R/K切换变换"},
            {ViewportTool::AddPatrolWaypoint, "P", "点画巡逻点", "先选中单位，再在地面左键点击添加巡逻路径点"},
            {ViewportTool::DrawRegion,        "B", "绘制区域",   "在 3D 视口左键拖拽拉出新的矩形触发区域"},
            {ViewportTool::CameraPresetTool,  "C", "镜头预设",   "管理、更新并平滑跳转地图预设机位"}
        }, 2);

        ImGui::TextDisabled("地形雕刻 (高度 / 悬崖 / 斜坡)");
        DrawToolGrid(st, {
            {ViewportTool::HeightRaise,   "1", "抬高地形", "左键抬高地面高度（受半径/强度/硬度控制）"},
            {ViewportTool::HeightLower,   "2", "降低地形", "左键压低地面高度"},
            {ViewportTool::HeightSmooth,  "3", "平滑地形", "柔化崎岖地形与陡坡"},
            {ViewportTool::HeightFlatten, "4", "平整高度", "将地表逐步压平至指定目标高度"},
            {ViewportTool::HeightNoise,   "5", "随机噪声", "叠加自然起伏噪声细节"},
            {ViewportTool::HeightRamp,    "6", "拖拽斜坡", "从起点拖到终点，生成连接高低地的可通行斜坡"},
            {ViewportTool::CliffRaise,    "7", "悬崖升高", "将笔刷内悬崖层级 +1（最高4层）"},
            {ViewportTool::CliffLower,    "-", "悬崖降低", "将笔刷内悬崖层级 -1"},
            {ViewportTool::CliffLevel2,   "层","指定层高崖", "直接将悬崖设为笔刷参数中指定的层数 (0-4)（点选）"},
            {ViewportTool::CliffFlat,     "平","平整悬崖", "将悬崖归零为平地（点选）"}
        }, 2);

        ImGui::TextDisabled("地表纹理与寻路阻挡");
        {
            static const ViewportTool kSplatTools[8] = {
                ViewportTool::SplatGrass, ViewportTool::SplatDirt, ViewportTool::SplatStone, ViewportTool::SplatSnow,
                ViewportTool::SplatAutumn, ViewportTool::SplatMoss, ViewportTool::SplatScorch, ViewportTool::SplatIce
            };
            static const char* kSplatNames[8] = {"草地", "泥路", "岩石", "雪地", "秋林", "苔藓", "焦土", "冰面"};
            static const ImU32 kSplatColors[8] = {
                IM_COL32(93, 156, 71, 255), IM_COL32(139, 105, 71, 255), IM_COL32(120, 120, 128, 255), IM_COL32(226, 238, 246, 255),
                IM_COL32(196, 146, 60, 255), IM_COL32(78, 128, 88, 255), IM_COL32(112, 58, 44, 255), IM_COL32(150, 196, 224, 255)
            };
            ImGui::TextDisabled("地表调色板（点击选择画笔，缩略图随 Tileset 变化）");
            if (ImGui::BeginTable("SplatPalette", 4, ImGuiTableFlags_SizingStretchSame)) {
                for (int i = 0; i < 8; ++i) {
                    if ((i % 4) == 0) ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(i % 4);
                    ImGui::PushID(12000 + i);
                    const bool selected = (st.activeTool == kSplatTools[i]);
                    if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.52f, 0.85f, 1.0f));
                    const auto tex = st.renderer.terrainLayerTexture(i, st.project.terrain.environment().tileset);
                    if (tex) {
                        if (ImGui::ImageButton("##splatpal", static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(44, 44))) {
                            st.activeTool = kSplatTools[i];
                        }
                    } else {
                        if (ImGui::ColorButton("##splatpal", ImGui::ColorConvertU32ToFloat4(kSplatColors[i]), 0, ImVec2(44, 44))) {
                            st.activeTool = kSplatTools[i];
                        }
                    }
                    if (selected) ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("第 %d 层：%s\n点击切换为该地表画笔", i + 1, kSplatNames[i]);
                    }
                    ImGui::TextDisabled("%s", kSplatNames[i]);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            auto& env = st.project.terrain.environment();
            const TerrainEnvironment envFrameBefore = env;
            auto trackEnvMat = [&]() {
                if (ImGui::IsItemEdited()) st.projectDirty = true;
                TrackImGuiWidgetEdit(st.envEditItem, st.envEditBefore, envFrameBefore, env,
                                     [&](const TerrainEnvironment& before, const TerrainEnvironment& after) {
                                         CommitEnvUndo(st, before, after);
                                     });
            };
            ImGui::SetNextItemWidth(150);
            ImGui::SliderFloat("粗糙度##terrainmat", &env.terrainRoughness, 0.05f, 1.0f, "%.2f"); trackEnvMat();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(150);
            ImGui::SliderFloat("法线强度##terrainmat", &env.terrainNormalStrength, 0.0f, 2.0f, "%.2f"); trackEnvMat();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("粗糙度控制湿滑/干燥高光，法线强度控制 HD 法线贴图的起伏强度");
            }
        }
        DrawToolGrid(st, {
            {ViewportTool::SplatGrass,  "草", "草地",   "绘制草地地表权重通道（点选工具）"},
            {ViewportTool::SplatDirt,   "泥", "泥路",   "绘制泥路地表权重通道（点选工具）"},
            {ViewportTool::SplatStone,  "石", "岩石",   "绘制岩石地表权重通道（点选工具）"},
            {ViewportTool::SplatSnow,   "雪", "雪地",   "绘制雪地地表权重通道（点选工具）"},
            {ViewportTool::SplatAutumn, "秋", "秋林", "绘制第 5 层秋色草甸地表（8 层地表）"},
            {ViewportTool::SplatMoss,   "苔", "苔藓", "绘制第 6 层湿苔地表（8 层地表）"},
            {ViewportTool::SplatScorch, "焦", "焦土", "绘制第 7 层火山焦土地表（8 层地表）"},
            {ViewportTool::SplatIce,    "冰", "冰面", "绘制第 8 层冰霜地表（8 层地表）"},
            {ViewportTool::PaintBlight, "腐", "腐蚀地表", "绘制魔兽式腐蚀地表（暗紫色，可被脚本读取）"},
            {ViewportTool::ClearBlight, "净", "净化腐蚀", "清除腐蚀地表"},
            {ViewportTool::BlockPath,   "堵", "设阻挡", "绘制不可通行寻路阻挡格"},
            {ViewportTool::UnblockPath, "通", "清阻挡", "清除手动寻路阻挡格"},
            {ViewportTool::PathingWater,  "深", "深水", "绘制仅水上/两栖单位可通行的深水格（地面单位不可进入）"},
            {ViewportTool::PathingShallowWater, "浅", "浅水", "绘制地面单位也可通行的浅水格"},
            {ViewportTool::PathingGround, "地", "地面通行", "恢复为默认地面通行寻路类型"},
            {ViewportTool::PathingNoBuild, "禁", "不可建造", "标记为可行走但禁止放置建筑的格子（WE 可建造判定）"},
            {ViewportTool::PathingAirOnly, "空", "仅空中", "标记为仅空中单位可穿越，地面/两栖寻路完全封闭（WE 空中路径纹理）"}
        }, 2);

        ImGui::TextDisabled("实体摆放");
        DrawToolGrid(st, {
            {ViewportTool::PlaceUnit,         "U", "摆放单位",     "在地面预览并摆放单位/建筑/英雄（按R旋转45度）"},
            {ViewportTool::PlaceDoodad,       "T", "摆放装饰物",   "在地面预览并摆放树木/岩石/柱子/glTF装饰物"},
            {ViewportTool::PlaceDestructible, "V", "摆放可破坏物", "从物编可破坏物列表摆放城门/宝箱/古树/火药桶"},
            {ViewportTool::PlaceItem,         "I", "摆放物品",     "在地面直接摆放装备/药水/卷轴，玩家进入游戏可直接拾取"},
            {ViewportTool::PlaceStartLocation,"H", "玩家出生点",   "为当前选中的玩家槽位在地面点选出生点"}
        }, 2);
        ImGui::TextDisabled("水域 / 光源 / 声源 / 测量与路线工具（点击选择，无快捷键冲突）");
        DrawToolGrid(st, {
            {ViewportTool::DrawWaterBody,        "水", "绘制局部水域", "按住左键在地面拖拽矩形创建水域或熔岩，支持点选拖动与水位编辑"},
            {ViewportTool::PlacePointLight,      "光", "放置点光源",   "左键放置局部点光源（篝火/冰霜/奥术/圣光），点击光圈可选中拖动"},
            {ViewportTool::PlaceAmbientEmitter,  "音", "放置环境声源", "左键放置空间循环声源（水声/风声），编辑器内实时立体声播放"},
            {ViewportTool::MeasureTool,          "尺", "空间测量尺",   "左键多点测量距离、多边形面积与夹角；右键撤销点，Esc 清空"},
            {ViewportTool::PathTestTool,         "寻", "寻路实测",     "左键设起点与终点实测 A* 寻路（地面/两栖/空中），查看可达性与 NavMesh"},
            {ViewportTool::PickRouteTool,        "线", "画多点巡逻路线", "为选中单位在视口连续点选多点巡逻路线（左键加点，右键/Enter 完成）"}
        }, 2);

        // Brush parameters
        bool isTerrainBrush = (st.activeTool >= ViewportTool::HeightRaise && st.activeTool <= ViewportTool::PathingAirOnly);
        if (isTerrainBrush) {
            ImGui::Separator();
            static const char* kBrushShapes[] = {"圆形", "方形", "菱形"};
            ImGui::Combo("笔刷形状", &st.brushShape, kBrushShapes, 3);
            HelpTooltip("所有地形/寻路笔刷的形状：圆形=欧氏距离，方形=切比雪夫距离，菱形=曼哈顿距离");
            ImGui::TextDisabled("半径预设");
            if (ImGui::SmallButton("小 1.5m")) st.brushRadius = 1.5f;
            ImGui::SameLine();
            if (ImGui::SmallButton("中 2.2m")) st.brushRadius = 2.2f;
            ImGui::SameLine();
            if (ImGui::SmallButton("大 4m")) st.brushRadius = 4.0f;
            ImGui::SameLine();
            if (ImGui::SmallButton("超大 7m")) st.brushRadius = 7.0f;
            ImGui::SliderFloat("笔刷半径 ([/])", &st.brushRadius, 0.6f, 10.0f, "%.1f m");
            HelpTooltip("可用键盘 [ 和 ] 键快速缩放笔刷半径");
            ImGui::SliderFloat("笔刷强度", &st.brushStrength, 0.10f, 1.0f, "%.2f");
            HelpTooltip("控制高度雕刻、平滑、平整与纹理绘制的速率");
            if (st.activeTool == ViewportTool::HeightRaise || st.activeTool == ViewportTool::HeightLower) {
                ImGui::SliderFloat("笔刷硬度", &st.brushHardness, 0.0f, 0.95f, "%.2f");
                HelpTooltip("0=柔和衰减，越接近 1 边缘越陡峭平顶");
            }
            if (st.activeTool == ViewportTool::HeightFlatten) {
                ImGui::SliderFloat("目标高度", &st.flattenTargetHeight, -5.0f, 10.0f, "%.2f m");
                if (ImGui::SmallButton("吸取当前鼠标地表高度") && st.lastCursorHit) {
                    st.flattenTargetHeight = st.project.terrain.sampleHeight(st.lastCursorWorld.x, st.lastCursorWorld.y);
                }
            }
            if (st.activeTool == ViewportTool::HeightNoise) {
                ImGui::SliderFloat("噪声振幅", &st.noiseAmplitude, 0.05f, 1.5f, "%.2f");
            }
            if (st.activeTool == ViewportTool::CliffLevel2) {
                ImGui::SliderInt("目标悬崖层数", &st.cliffTargetLevel, 0, 4);
                HelpTooltip("点击一次即把笔刷内所有格子的悬崖层数直接设为该值（0=平地，4=最高崖）");
            }
            if (st.activeTool == ViewportTool::HeightRamp) {
                ImGui::SliderFloat("斜坡半宽", &st.rampHalfWidth, 0.8f, 6.0f, "%.1f m");
                ImGui::TextDisabled("在视口按住左键从起点拖到终点生成斜坡");
            }
            if (st.lastCursorHit) {
                const TerrainMap& terr = st.project.terrain;
                const float ts = std::max(0.0001f, terr.tileSize());
                const int32_t ctx = std::clamp(static_cast<int32_t>(st.lastCursorWorld.x / ts), 0, std::max(0, terr.width() - 1));
                const int32_t cty = std::clamp(static_cast<int32_t>(st.lastCursorWorld.y / ts), 0, std::max(0, terr.height() - 1));
                ImGui::TextDisabled("光标: 格(%d,%d) 高度 %.2fm 悬崖层 %u 寻路 0x%02X%s",
                                    ctx, cty, terr.sampleHeight(st.lastCursorWorld.x, st.lastCursorWorld.y),
                                    static_cast<unsigned>(terr.cliffAt(ctx, cty)),
                                    static_cast<unsigned>(terr.pathingAt(ctx, cty)),
                                    terr.blightAt(ctx, cty) ? " 腐蚀" : "");
            }
        }
        DrawSpecialToolParams(st);

        // Heightfield import / export / local stamp (backed by TerrainMap importHeightfield / exportNormalizedHeightfield / applyHeightStamp)
        if (ImGui::TreeNode("高度图导入导出与局部印章##HeightfieldTools")) {
            static float s_hfMinH = 0.0f, s_hfMaxH = 6.0f;
            static float s_stampSize = 24.0f, s_stampStrength = 1.0f;
            static int s_loadedSrcW = 0, s_loadedSrcH = 0;
            static std::vector<float> s_loadedField;
            ImGui::InputFloat2("高度范围(最低,最高)##hfMinMax", &s_hfMinH);
            HelpTooltip("导入 0..255 灰度图线性映射到的最低/最高高度（米），最高高度必须大于最低高度");
            if (ImGui::Button("导入高度图(整图映射)...")) {
                if (auto path = PickHeightmapOpenPath()) {
                    ImportedTexture tex;
                    std::string err;
                    if (st.assets.importTexture(*path, tex, &err) && tex.width > 0 && tex.height > 0 && s_hfMaxH > s_hfMinH) {
                        s_loadedField.resize(static_cast<std::size_t>(tex.width) * tex.height);
                        for (int i = 0; i < tex.width * tex.height; ++i) {
                            const float lum = (0.2126f * tex.rgbaPixels[i * 4] + 0.7152f * tex.rgbaPixels[i * 4 + 1] + 0.0722f * tex.rgbaPixels[i * 4 + 2]) / 255.0f;
                            s_loadedField[i] = lum;
                        }
                        const auto before = st.project.terrain.captureGridSnapshot();
                        st.project.terrain.importHeightfield(s_loadedField, tex.width, tex.height, s_hfMinH, s_hfMaxH);
                        PushTerrainSnapshotUndo(st, "导入高度图", before);
                        s_loadedSrcW = tex.width; s_loadedSrcH = tex.height;
                        st.statusBanner = std::format("已导入高度图 {}x{} -> 高度 [{:.1f}, {:.1f}]m（支持 Ctrl+Z）", tex.width, tex.height, s_hfMinH, s_hfMaxH);
                    } else {
                        st.statusBanner = err.empty() ? "高度图导入失败（请检查图片格式及高度范围）" : ("高度图读取失败: " + err);
                    }
                }
            }
            HelpTooltip("整图灰度线性映射到 [最低,最高] 米，覆盖当前高度；可 Ctrl+Z 撤销");
            ImGui::SameLine();
            if (ImGui::Button("导出高度图(.bmp)")) {
                const auto norm = st.project.terrain.exportNormalizedHeightfield();
                const int32_t tw = st.project.terrain.width(), th = st.project.terrain.height();
                std::vector<uint8_t> gray(static_cast<std::size_t>(tw) * th);
                for (std::size_t i = 0; i < norm.size(); ++i) gray[i] = static_cast<uint8_t>(std::clamp(std::round(norm[i] * 255.0f), 0.0f, 255.0f));
                if (auto path = PickHeightmapSavePath()) {
                    if (WriteGrayscaleBmp8(*path, gray, tw, th)) st.statusBanner = "已导出 8 位灰度高度图: " + path->string();
                    else st.statusBanner = "高度图写入失败: " + path->string();
                }
            }
            HelpTooltip("把当前地图高度按全图最低/最高归一化为 8 位灰度 BMP（可直接再次导入）");
            ImGui::Separator();
            ImGui::SliderFloat("印章尺寸(m)##hfStamp", &s_stampSize, 4.0f, 128.0f, "%.1f");
            ImGui::SliderFloat("印章强度##hfStampStr", &s_stampStrength, 0.1f, 2.0f, "%.2f");
            if (s_loadedSrcW <= 0) ImGui::TextDisabled("先在上方导入一张高度图，再点选印章中心");
            else {
                ImGui::Text("已就绪印章图: %d x %d", s_loadedSrcW, s_loadedSrcH);
                if (ImGui::Button("在视口点选印章中心##hfStampClick")) {
                    StartViewportWorldPick(st, "点选高度图印章中心",
                        [&st, s_loadedField = s_loadedField, w = s_loadedSrcW, h = s_loadedSrcH](const std::string&, float x, float y) {
                            const auto before = st.project.terrain.captureGridSnapshot();
                            st.project.terrain.applyHeightStamp(s_loadedField, w, h, x, y, s_stampSize, s_stampStrength);
                            PushTerrainSnapshotUndo(st, "局部高度图印章", before);
                            st.statusBanner = std::format("已应用局部高度图印章 ({:.1f}, {:.1f})", x, y);
                        });
                }
                HelpTooltip("把导入的灰度图作为局部起伏印章（含边缘羽化）叠加到指定位置");
            }
            ImGui::TreePop();
        }

        // Quick Terrain Macro Tools
        if (ImGui::TreeNode("地形宏工具 (自动纹理 / 模板 / 边界墙)")) {
            if (ImGui::Button("按高度与坡度自动刷纹理", ImVec2(-1, 0))) {
                auto before = st.project.terrain.captureGridSnapshot();
                st.project.terrain.autoSplatByHeightAndSlope();
                auto after = st.project.terrain.captureGridSnapshot();
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "自动按高度坡度生成纹理",
                    [&st, after]() { st.project.terrain.restoreGridSnapshot(after); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; },
                    [&st, before]() { st.project.terrain.restoreGridSnapshot(before); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; }
                ));
                st.renderer.uploadTerrain(st.project.terrain);
                st.projectDirty = true;
            }
            static const char* kTerP[] = {"平原缓坡", "山地峡谷", "冰雪高原", "熔火裂谷", "湖心岛屿"};
            ImGui::SetNextItemWidth(-70);
            ImGui::Combo("##TerP", &st.terrainPresetIdx, kTerP, 5);
            ImGui::SameLine();
            if (ImGui::Button("应用##tp", ImVec2(-1, 0))) {
                int pid = st.terrainPresetIdx;
                st.requestConfirm("应用地形模板", "将覆写当前全部地形高度、悬崖与地表纹理（支持 Ctrl+Z 撤销），确认继续？", [&st, pid]() {
                    auto before = st.project.terrain.captureGridSnapshot();
                    TerrainEnvironment envBefore = st.project.terrain.environment();
                    st.project.terrain.applyTerrainPreset(pid);
                    auto after = st.project.terrain.captureGridSnapshot();
                    TerrainEnvironment envAfter = st.project.terrain.environment();
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "应用地形模板",
                        [&st, after, envAfter]() { st.project.terrain.restoreGridSnapshot(after); st.project.terrain.environment() = envAfter; st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; },
                        [&st, before, envBefore]() { st.project.terrain.restoreGridSnapshot(before); st.project.terrain.environment() = envBefore; st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; }
                    ));
                    st.renderer.uploadTerrain(st.project.terrain);
                    st.projectDirty = true;
                });
            }
            ImGui::SetNextItemWidth(70);
            ImGui::InputInt("边距##bw", &st.borderWallMargin);
            st.borderWallMargin = std::clamp(st.borderWallMargin, 1, 8);
            ImGui::SameLine();
            if (ImGui::Button("生成四周边界墙", ImVec2(-1, 0))) {
                auto before = st.project.terrain.captureGridSnapshot();
                st.project.terrain.applyBorderWall(st.borderWallMargin, 2, true);
                auto after = st.project.terrain.captureGridSnapshot();
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "生成四周边界墙",
                    [&st, after]() { st.project.terrain.restoreGridSnapshot(after); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; },
                    [&st, before]() { st.project.terrain.restoreGridSnapshot(before); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; }
                ));
                st.renderer.uploadTerrain(st.project.terrain);
                st.projectDirty = true;
            }
            ImGui::TreePop();
        }
    }

    // 3. Snap, Gizmo & Layer Visibility/Lock
    if (ImGui::CollapsingHeader("吸附、对齐与图层锁定")) {
        ImGui::Checkbox("网格吸附", &st.snapGridEnabled);
        HelpTooltip("摆放、移动、粘贴对象时自动对齐到设定步长网格");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(78);
        ImGui::DragFloat("步长##gs", &st.snapGridSize, 0.25f, 0.25f, 4.0f, "%.2fm");

        ImGui::Checkbox("角度吸附", &st.snapAngleEnabled);
        HelpTooltip("旋转单位或装饰物时按固定角度增量吸附");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(78);
        ImGui::DragFloat("步角##as", &st.snapAngleStepDeg, 5.0f, 5.0f, 90.0f, "%.0f°");

        ImGui::Checkbox("拖拽对齐参考线", &st.showAlignGuides);
        ImGui::Separator();
        ImGui::TextDisabled("图层可见与锁定:");
        ImGui::Checkbox("显示单位", &st.layerShowUnits); ImGui::SameLine();
        ImGui::Checkbox("锁定单位", &st.layerLockUnits);
        ImGui::Checkbox("显示装饰", &st.layerShowDoodads); ImGui::SameLine();
        ImGui::Checkbox("锁定装饰", &st.layerLockDoodads);
        ImGui::Checkbox("显示区域", &st.renderOpts.showRegions); ImGui::SameLine();
        ImGui::Checkbox("锁定区域", &st.layerLockRegions);
        ImGui::Checkbox("显示交互物", &st.layerShowInteractables); ImGui::SameLine();
        ImGui::Checkbox("锁定交互物", &st.layerLockInteractables);
        ImGui::Checkbox("显示物品", &st.layerShowItems); ImGui::SameLine();
        ImGui::Checkbox("锁定物品", &st.layerLockItems);
        ImGui::Checkbox("显示点光源", &st.layerShowPointLights); ImGui::SameLine();
        ImGui::Checkbox("显示水体", &st.layerShowWaterBodies);
        ImGui::Checkbox("显示环境声源", &st.layerShowAmbientEmitters);
        ImGui::SameLine();
        ImGui::TextDisabled("（快捷键纹理层为点选徽标，1-7/- 对应高度与悬崖）");
    }

    // 4. Unit Placement Palette (Thumbnails + Search + Category)
    if (st.activeTool == ViewportTool::PlaceUnit) {
        if (ImGui::CollapsingHeader("单位摆放面板 (缩略图/分类)", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##UnitPalSearch", "搜索单位名称或 ID...", st.unitPaletteSearchBuf, sizeof(st.unitPaletteSearchBuf));
            static const char* kCats[] = {"全部", "英雄", "建筑", "作战", "NPC", "Boss", "召唤物"};
            for (int c = 0; c < 7; ++c) {
                if (c > 0 && c != 5) ImGui::SameLine();
                bool act = (st.unitPaletteCategory == c);
                if (act) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.52f, 0.85f, 1.0f));
                if (ImGui::SmallButton(kCats[c])) st.unitPaletteCategory = c;
                if (act) ImGui::PopStyleColor();
            }
            ImGui::InputInt("所属阵营(0中立/7野怪)", &st.placeUnitOwner);
            st.placeUnitOwner = std::clamp(st.placeUnitOwner, 0, 7);
            ImGui::SliderAngle("初始朝向(R键+45°)", &st.placementYaw, -180.0f, 180.0f);
            ImGui::Checkbox("随机朝向##unitrandyaw", &st.unitRandomYaw);
            ImGui::SameLine();
            ImGui::Checkbox("随机缩放##unitrandscale", &st.unitRandomScale);
            if (st.unitRandomScale) {
                ImGui::SliderFloat("最小缩放##usmin", &st.unitScaleMin, 0.5f, 2.0f, "%.2f");
                ImGui::SliderFloat("最大缩放##usmax", &st.unitScaleMax, std::max(st.unitScaleMin, 0.55f), 3.0f, "%.2f");
            }

            ImGui::BeginChild("UnitPaletteList", ImVec2(0, 175), true);
            auto units = st.project.objectDb.listByKind("unit");
            for (const auto* u : units) {
                auto isHeroV = st.project.objectDb.resolveField(u->id, "is_hero");
                auto isStructV = st.project.objectDb.resolveField(u->id, "is_structure");
                auto isShopV = st.project.objectDb.resolveField(u->id, "is_shop");
                auto rankV = st.project.objectDb.resolveField(u->id, "unit_rank");
                auto mkCheckV = st.project.objectDb.resolveField(u->id, "model_kind");
                bool isHero = std::get_if<bool>(&isHeroV) && *std::get_if<bool>(&isHeroV);
                bool isStruct = std::get_if<bool>(&isStructV) && *std::get_if<bool>(&isStructV);
                bool isShop = std::get_if<bool>(&isShopV) && *std::get_if<bool>(&isShopV);
                std::string rankStr = std::get_if<std::string>(&rankV) ? *std::get_if<std::string>(&rankV) : "";
                std::string mkCheck = std::get_if<std::string>(&mkCheckV) ? *std::get_if<std::string>(&mkCheckV) : "";
                bool isBoss = (rankStr == "boss") || (u->id.find("boss") != std::string::npos) ||
                              (st.renderer.hdArtPack().modelCategory(mkCheck) == "bosses");
                bool isSummon = (u->id.find("summon") != std::string::npos) || (u->id.find("pet") != std::string::npos) ||
                                (u->id.find("treant") != std::string::npos) || (u->id.find("spirit_wolf") != std::string::npos) ||
                                (st.renderer.hdArtPack().modelCategory(mkCheck) == "summons");
                if (st.unitPaletteCategory == 1 && !isHero) continue;
                if (st.unitPaletteCategory == 2 && !isStruct) continue;
                if (st.unitPaletteCategory == 3 && (isHero || isStruct || isShop || isBoss || isSummon)) continue;
                if (st.unitPaletteCategory == 4 && !isShop && u->id.find("npc") == std::string::npos && u->id.find("neutral") == std::string::npos) continue;
                if (st.unitPaletteCategory == 5 && !isBoss) continue;
                if (st.unitPaletteCategory == 6 && !isSummon) continue;

                auto nkV = st.project.objectDb.resolveField(u->id, "name_key");
                std::string disp = std::get_if<std::string>(&nkV) ? st.project.objectDb.stringTable().lookup(*std::get_if<std::string>(&nkV)) : u->id;
                if (!ContainsCaseInsensitive(disp, st.unitPaletteSearchBuf) && !ContainsCaseInsensitive(u->id, st.unitPaletteSearchBuf)) continue;

                auto mkV = st.project.objectDb.resolveField(u->id, "model_kind");
                std::string mk = std::get_if<std::string>(&mkV) ? *std::get_if<std::string>(&mkV) : "footman";
                auto iconV = st.project.objectDb.resolveField(u->id, "art_icon");
                std::string iconPath = std::get_if<std::string>(&iconV) ? *std::get_if<std::string>(&iconV) : "";
                auto tex = iconPath.empty() ? 0 : st.renderer.getHdUiTexture(iconPath);
                if (!tex) tex = st.renderer.getHdPortraitTexture(mk);

                ImGui::PushID(u->id.c_str());
                if (tex) {
                    ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(24, 24));
                    ImGui::SameLine();
                }
                bool sel = (st.placeUnitProto == u->id);
                if (ImGui::Selectable(std::format("{} ({})", disp, u->id).c_str(), sel, 0, ImVec2(0, 24))) {
                    st.placeUnitProto = u->id;
                }
                if (ImGui::IsItemHovered()) {
                    auto num = [&](const char* key) -> double {
                        const auto v = st.project.objectDb.resolveField(u->id, key);
                        return std::get_if<double>(&v) ? *std::get_if<double>(&v) : 0.0;
                    };
                    ImGui::SetTooltip("%s\nID: %s\nHP %.0f  护甲 %.0f  攻击 %.0f\n移速 %.2f  金 %.0f  木 %.0f",
                                      disp.c_str(), u->id.c_str(), num("max_hp"), num("armor"), num("attack_damage"),
                                      num("move_speed"), num("gold_cost"), num("lumber_cost"));
                }
                ImGui::PopID();
            }
            ImGui::EndChild();
        }
    }

    // 5. Doodad Library (Synced directly with ObjectDB "doodad" prototypes & custom derived doodads!)
    if (st.activeTool == ViewportTool::PlaceDoodad) {
        if (ImGui::CollapsingHeader("装饰物库与批量刷 (联动 ObjectDB)", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##DoodSearch", "搜索装饰物名称/模型/ID...", st.doodadPaletteSearchBuf, sizeof(st.doodadPaletteSearchBuf));
            {
                std::vector<std::string> cats;
                for (const auto* rec : st.project.objectDb.listByKind("doodad")) {
                    auto cv = st.project.objectDb.resolveField(rec->id, "category_tag");
                    std::string c = std::get_if<std::string>(&cv) ? *std::get_if<std::string>(&cv) : "prop";
                    if (std::find(cats.begin(), cats.end(), c) == cats.end()) cats.push_back(c);
                }
                std::sort(cats.begin(), cats.end());
                ImGui::SetNextItemWidth(-1);
                const char* preview = st.doodadPaletteCategory.empty() ? "全部分类" : st.doodadPaletteCategory.c_str();
                if (ImGui::BeginCombo("##DoodCat", preview)) {
                    if (ImGui::Selectable("全部分类", st.doodadPaletteCategory.empty())) st.doodadPaletteCategory.clear();
                    for (const auto& c : cats) {
                        if (ImGui::Selectable(c.c_str(), st.doodadPaletteCategory == c)) st.doodadPaletteCategory = c;
                    }
                    ImGui::EndCombo();
                }
            }
            if (ImGui::SmallButton("打开物编[装饰物]页签派生新装饰物")) {
                st.objFilterKind = "doodad";
                auto dList = st.project.objectDb.listByKind("doodad");
                if (!dList.empty()) st.selectedObjId = dList.front()->id;
                ImGui::SetWindowFocus(kWinObjectDB);
            }
            HelpTooltip("跳转到物编数据编辑器的[装饰物]页签，派生自定义装饰物（缩放区间/模型/随机朝向自动同步至此）");

            ImGui::BeginChild("DoodadPaletteList", ImVec2(0, 155), true);
            auto doodProtos = st.project.objectDb.listByKind("doodad");
            int shown = 0;
            auto drawDoodadRow = [&](const ObjectRecord* rec) {
                auto nkV = st.project.objectDb.resolveField(rec->id, "name_key");
                std::string disp = std::get_if<std::string>(&nkV)
                    ? st.project.objectDb.stringTable().lookup(*std::get_if<std::string>(&nkV)) : rec->id;
                auto mkV = st.project.objectDb.resolveField(rec->id, "model_kind");
                std::string mk = std::get_if<std::string>(&mkV) ? *std::get_if<std::string>(&mkV) : "pine_tree";
                auto catV = st.project.objectDb.resolveField(rec->id, "category_tag");
                std::string catTag = std::get_if<std::string>(&catV) ? *std::get_if<std::string>(&catV) : "prop";
                if (!st.doodadPaletteCategory.empty() && catTag != st.doodadPaletteCategory) return;

                if (!ContainsCaseInsensitive(disp, st.doodadPaletteSearchBuf) &&
                    !ContainsCaseInsensitive(rec->id, st.doodadPaletteSearchBuf) &&
                    !ContainsCaseInsensitive(mk, st.doodadPaletteSearchBuf)) return;
                ++shown;

                auto thumb = st.renderer.getHdUiTexture("previews/thumbs/" + mk + ".png");
                if (!thumb) thumb = st.renderer.getHdPortraitTexture(mk);
                ImGui::PushID(rec->id.c_str());
                if (thumb) {
                    ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(thumb)), ImVec2(24, 24));
                    ImGui::SameLine();
                }
                bool sel = (st.placeDoodadProto == rec->id);
                std::string lbl = std::format("{}{} [{}]", rec->readOnly ? "" : "[自定义] ", disp, mk);
                if (ImGui::Selectable(lbl.c_str(), sel, 0, ImVec2(0, 24))) {
                    st.placeDoodadProto = rec->id;
                    st.placeDoodadKind = mk;
                    auto scDef = st.project.objectDb.resolveField(rec->id, "default_scale");
                    auto scMin = st.project.objectDb.resolveField(rec->id, "min_scale");
                    auto scMax = st.project.objectDb.resolveField(rec->id, "max_scale");
                    auto rYaw  = st.project.objectDb.resolveField(rec->id, "random_yaw");
                    if (auto* d = std::get_if<double>(&scDef)) st.doodadDefaultScale = static_cast<float>(*d);
                    if (auto* d = std::get_if<double>(&scMin)) st.doodadScaleMin = static_cast<float>(*d);
                    if (auto* d = std::get_if<double>(&scMax)) st.doodadScaleMax = static_cast<float>(*d);
                    if (auto* b = std::get_if<bool>(&rYaw)) st.doodadRandomYaw = *b;
                }
                HelpTooltip(std::format("物编 ID: {}\n模型键: {}\n分类: {}", rec->id, mk, catTag).c_str());
                ImGui::PopID();
            };
            // Tree view grouped by category_tag (flat list when a category filter is active)
            std::vector<std::string> catOrder;
            std::vector<std::vector<const ObjectRecord*>> catGroups;
            for (const auto* rec : doodProtos) {
                auto catV = st.project.objectDb.resolveField(rec->id, "category_tag");
                std::string catTag = std::get_if<std::string>(&catV) ? *std::get_if<std::string>(&catV) : "prop";
                auto it = std::find(catOrder.begin(), catOrder.end(), catTag);
                if (it == catOrder.end()) {
                    catOrder.push_back(catTag);
                    catGroups.push_back({rec});
                } else {
                    catGroups[static_cast<std::size_t>(it - catOrder.begin())].push_back(rec);
                }
            }
            if (st.doodadPaletteCategory.empty()) {
                for (std::size_t gi = 0; gi < catOrder.size(); ++gi) {
                    const std::string nodeLbl = std::format("{} ({})###ddcat{}", catOrder[gi], catGroups[gi].size(), gi);
                    if (!ImGui::TreeNodeEx(nodeLbl.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) continue;
                    for (const auto* rec : catGroups[gi]) drawDoodadRow(rec);
                    ImGui::TreePop();
                }
            } else {
                for (const auto* rec : doodProtos) drawDoodadRow(rec);
            }

            // Built-in mixed tree shorthand + imported custom glTF meshes
            if (ContainsCaseInsensitive("随机混合树 tree", st.doodadPaletteSearchBuf)) {
                auto thumb = st.renderer.getHdUiTexture("previews/thumbs/pine_tree.png");
                if (thumb) { ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(thumb)), ImVec2(24, 24)); ImGui::SameLine(); }
                if (ImGui::Selectable("随机混合树 [tree]##dd_tree", st.placeDoodadProto.empty() && st.placeDoodadKind == "tree", 0, ImVec2(0, 24))) {
                    st.placeDoodadProto.clear();
                    st.placeDoodadKind = "tree";
                }
                ++shown;
            }
            for (const auto& [mid, _] : st.assets.meshes()) {
                if (!ContainsCaseInsensitive(mid, st.doodadPaletteSearchBuf)) continue;
                if (ImGui::Selectable(("[glTF] " + mid).c_str(), st.placeDoodadProto.empty() && st.placeDoodadKind == mid)) {
                    st.placeDoodadProto.clear();
                    st.placeDoodadKind = mid;
                }
                ++shown;
            }
            if (shown == 0) ImGui::TextDisabled("无匹配装饰物");
            ImGui::EndChild();

            ImGui::Separator();
            ImGui::Checkbox("随机旋转角度", &st.doodadRandomYaw);
            ImGui::Checkbox("随机缩放范围", &st.doodadRandomScale);
            if (st.doodadRandomScale) {
                ImGui::SliderFloat("最小缩放", &st.doodadScaleMin, 0.3f, 2.0f, "%.2f");
                ImGui::SliderFloat("最大缩放", &st.doodadScaleMax, std::max(st.doodadScaleMin, 0.4f), 3.0f, "%.2f");
            } else {
                ImGui::SliderFloat("默认缩放", &st.doodadDefaultScale, 0.3f, 3.0f, "%.2f");
                ImGui::SliderAngle("固定旋转", &st.placementYaw, -180.0f, 180.0f);
            }
            ImGui::Checkbox("按住左键批量刷装饰物", &st.doodadBatchBrush);
            HelpTooltip("开启后按住鼠标左键拖动即可按间隔连续批量刷出树木/岩石");
            if (st.doodadBatchBrush) {
                ImGui::SliderFloat("批量最小间距", &st.doodadBatchSpacing, 0.8f, 6.0f, "%.1f m");
            }
        }
    }

    // 5b. Destructible Placement Palette (Synced directly with ObjectDB "destructible" prototypes!)
    if (st.activeTool == ViewportTool::PlaceDestructible) {
        if (ImGui::CollapsingHeader("可破坏物库 (联动 ObjectDB)", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##DestSearch", "搜索城门/宝箱/古树/ID...", st.destructiblePaletteSearchBuf, sizeof(st.destructiblePaletteSearchBuf));
            {
                static const char* kDestCats[] = {"树木", "岩石矿物", "冰霜", "工事建筑", "容器", "杂物"};
                ImGui::SetNextItemWidth(-1);
                const char* preview = st.destructiblePaletteCategory.empty() ? "全部分类" : st.destructiblePaletteCategory.c_str();
                if (ImGui::BeginCombo("##DestCat", preview)) {
                    if (ImGui::Selectable("全部分类", st.destructiblePaletteCategory.empty())) st.destructiblePaletteCategory.clear();
                    for (const char* c : kDestCats) {
                        if (ImGui::Selectable(c, st.destructiblePaletteCategory == c)) st.destructiblePaletteCategory = c;
                    }
                    ImGui::EndCombo();
                }
            }
            if (ImGui::SmallButton("打开物编[可破坏物]页签派生新可破坏物")) {
                st.objFilterKind = "destructible";
                auto dList = st.project.objectDb.listByKind("destructible");
                if (!dList.empty()) st.selectedObjId = dList.front()->id;
                ImGui::SetWindowFocus(kWinObjectDB);
            }
            HelpTooltip("跳转到物编数据编辑器的[可破坏物]页签，派生自定义城门/宝箱/可采伐树木并在此直接摆放");

            ImGui::BeginChild("DestructiblePaletteList", ImVec2(0, 155), true);
            auto destProtos = st.project.objectDb.listByKind("destructible");
            int shown = 0;
            for (const auto* rec : destProtos) {
                auto nkV = st.project.objectDb.resolveField(rec->id, "name_key");
                std::string disp = std::get_if<std::string>(&nkV)
                    ? st.project.objectDb.stringTable().lookup(*std::get_if<std::string>(&nkV)) : rec->id;
                auto mkV = st.project.objectDb.resolveField(rec->id, "model_kind");
                std::string mk = std::get_if<std::string>(&mkV) ? *std::get_if<std::string>(&mkV) : "rock";
                if (!st.destructiblePaletteCategory.empty() &&
                    ClassifyDestructibleModel(mk) != st.destructiblePaletteCategory) continue;
                auto hpV = st.project.objectDb.resolveField(rec->id, "max_hp");
                auto armV = st.project.objectDb.resolveField(rec->id, "armor");
                auto lumV = st.project.objectDb.resolveField(rec->id, "lumber_yield");
                auto lootV = st.project.objectDb.resolveField(rec->id, "loot_table");
                auto expRV = st.project.objectDb.resolveField(rec->id, "explosion_radius");
                auto expDV = st.project.objectDb.resolveField(rec->id, "explosion_damage");
                double hp = std::get_if<double>(&hpV) ? *std::get_if<double>(&hpV) : 200.0;
                double arm = std::get_if<double>(&armV) ? *std::get_if<double>(&armV) : 0.0;
                int64_t lum = std::get_if<int64_t>(&lumV) ? *std::get_if<int64_t>(&lumV) : 0;
                std::string loot = std::get_if<std::string>(&lootV) ? *std::get_if<std::string>(&lootV) : "";
                double expR = std::get_if<double>(&expRV) ? *std::get_if<double>(&expRV) : 0.0;
                double expD = std::get_if<double>(&expDV) ? *std::get_if<double>(&expDV) : 0.0;

                if (!ContainsCaseInsensitive(disp, st.destructiblePaletteSearchBuf) &&
                    !ContainsCaseInsensitive(rec->id, st.destructiblePaletteSearchBuf) &&
                    !ContainsCaseInsensitive(mk, st.destructiblePaletteSearchBuf)) continue;
                ++shown;

                auto thumb = st.renderer.getHdUiTexture("previews/thumbs/" + mk + ".png");
                if (!thumb) thumb = st.renderer.getHdPortraitTexture(mk);
                ImGui::PushID(rec->id.c_str());
                if (thumb) {
                    ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(thumb)), ImVec2(24, 24));
                    ImGui::SameLine();
                }
                bool sel = (st.placeDestructibleProto == rec->id);
                std::string lbl = std::format("{}{} (HP:{:.0f})", rec->readOnly ? "" : "[自定义] ", disp, hp);
                if (ImGui::Selectable(lbl.c_str(), sel, 0, ImVec2(0, 24))) {
                    st.placeDestructibleProto = rec->id;
                }
                std::string tip = std::format("物编 ID: {}\n生命: {:.0f} | 护甲: {:.1f}\n木材产出: {} | 掉落表: {}",
                                              rec->id, hp, arm, lum, loot.empty() ? "无" : loot);
                if (expR > 0.1 && expD > 0.0) {
                    tip += std::format("\n爆炸效果: 半径 {:.1f}m | 火焰伤害 {:.0f} (支持连锁引爆)", expR, expD);
                }
                HelpTooltip(tip.c_str());
                ImGui::PopID();
            }
            if (shown == 0) ImGui::TextDisabled("无匹配可破坏物原型");
            ImGui::EndChild();

            ImGui::TextDisabled("在 3D 视口左键点击地面即可摆放（支持网格吸附与 Ctrl+Z 撤销）");
            if (!st.project.interactables.empty()) {
                ImGui::Separator();
                ImGui::TextDisabled("已摆放的可破坏物/交互物 (%zu):", st.project.interactables.size());
                ImGui::BeginChild("PlacedDestList", ImVec2(0, 110), true);
                for (int ii = 0; ii < static_cast<int>(st.project.interactables.size()); ++ii) {
                    const auto& in = st.project.interactables[static_cast<std::size_t>(ii)];
                    ImGui::PushID(7200 + ii);
                    bool selected = st.selectedInteractables.contains(ii) || st.selectedInteractableIdx == ii;
                    if (ImGui::Selectable(std::format("{} ({:.0f},{:.0f})", in.name, in.pos.x, in.pos.y).c_str(), selected)) {
                        if (ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeyShift) {
                            if (st.selectedInteractables.contains(ii)) st.selectedInteractables.erase(ii);
                            else st.selectedInteractables.insert(ii);
                            st.selectedInteractableIdx = st.selectedInteractables.empty() ? -1 : *st.selectedInteractables.begin();
                        } else {
                            st.selectSingleInteractable(ii);
                        }
                        st.focusCameraOnWorld(in.pos, 16.0f);
                    }
                    ImGui::PopID();
                }
                ImGui::EndChild();
            }
        }
    }

    // 5c. Ground Item Placement Palette (Synced directly with ObjectDB "item" prototypes)
    if (st.activeTool == ViewportTool::PlaceItem) {
        if (ImGui::CollapsingHeader("地面物品库 (联动 ObjectDB)", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##ItemSearch", "搜索装备/药水/ID...", st.itemPaletteSearchBuf, sizeof(st.itemPaletteSearchBuf));
            if (ImGui::SmallButton("打开物编[物品]页签派生新物品")) {
                st.objFilterKind = "item";
                auto iList = st.project.objectDb.listByKind("item");
                if (!iList.empty()) st.selectedObjId = iList.front()->id;
                ImGui::SetWindowFocus(kWinObjectDB);
            }
            ImGui::BeginChild("ItemPaletteList", ImVec2(0, 165), true);
            auto itemProtos = st.project.objectDb.listByKind("item");
            static const ImVec4 kRarityCol[] = {
                {0.62f, 0.62f, 0.62f, 1.0f}, {0.95f, 0.95f, 0.95f, 1.0f},
                {0.20f, 0.90f, 0.25f, 1.0f}, {0.25f, 0.58f, 1.00f, 1.0f},
                {0.72f, 0.35f, 0.98f, 1.0f}, {1.00f, 0.55f, 0.12f, 1.0f}
            };
            int shown = 0;
            for (const auto* rec : itemProtos) {
                auto nkV = st.project.objectDb.resolveField(rec->id, "name_key");
                std::string disp = std::get_if<std::string>(&nkV)
                    ? st.project.objectDb.stringTable().lookup(*std::get_if<std::string>(&nkV)) : rec->id;
                if (!ContainsCaseInsensitive(disp, st.itemPaletteSearchBuf) &&
                    !ContainsCaseInsensitive(rec->id, st.itemPaletteSearchBuf)) continue;
                ++shown;
                auto rarV = st.project.objectDb.resolveField(rec->id, "rarity");
                int rar = std::clamp(std::get_if<int64_t>(&rarV) ? static_cast<int>(*std::get_if<int64_t>(&rarV)) : 1, 0, 5);
                ImGui::PushID(rec->id.c_str());
                ImGui::PushStyleColor(ImGuiCol_Text, kRarityCol[rar]);
                bool sel = (st.placeItemProto == rec->id);
                if (ImGui::Selectable(std::format("{}{}", rec->readOnly ? "" : "[自定义] ", disp).c_str(), sel)) {
                    st.placeItemProto = rec->id;
                }
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("物品 ID: %s", rec->id.c_str());
                ImGui::PopID();
            }
            if (shown == 0) ImGui::TextDisabled("无匹配物品原型");
            ImGui::EndChild();
            ImGui::TextDisabled("在 3D 视口左键点击地面摆放物品（支持网格吸附与 Ctrl+Z 撤销）");
            auto& placedItems = st.project.terrain.items();
            if (!placedItems.empty()) {
                ImGui::Separator();
                ImGui::TextDisabled("已摆放地面物品 (%zu):", placedItems.size());
                ImGui::SameLine();
                if (ImGui::SmallButton("清空##clritems")) {
                    auto before = placedItems;
                    placedItems.clear();
                    st.selectedItemIdx = -1;
                    st.projectDirty = true;
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "清空地面摆放物品",
                        [&st]() { st.project.terrain.items().clear(); st.selectedItemIdx = -1; st.projectDirty = true; },
                        [&st, before]() { st.project.terrain.items() = before; st.projectDirty = true; }
                    ));
                }
                ImGui::BeginChild("PlacedItemsList", ImVec2(0, 115), true);
                for (int ii = 0; ii < static_cast<int>(placedItems.size()); ++ii) {
                    const auto& it = placedItems[static_cast<std::size_t>(ii)];
                    ImGui::PushID(7600 + ii);
                    if (ImGui::Selectable(std::format("{} ({:.1f},{:.1f})", it.protoId, it.x, it.y).c_str(),
                                          st.selectedItemIdx == ii, 0, ImVec2(ImGui::GetContentRegionAvail().x - 36.0f, 0))) {
                        st.selectedItemIdx = ii;
                        st.focusCameraOnWorld({it.x, it.y}, 14.0f);
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("删")) {
                        auto before = placedItems;
                        placedItems.erase(placedItems.begin() + ii);
                        if (st.selectedItemIdx == ii) st.selectedItemIdx = -1;
                        else if (st.selectedItemIdx > ii) --st.selectedItemIdx;
                        st.projectDirty = true;
                        st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                            "删除地面物品 " + it.protoId,
                            [&st, ii]() {
                                auto& v = st.project.terrain.items();
                                if (ii >= 0 && ii < static_cast<int>(v.size())) v.erase(v.begin() + ii);
                                st.selectedItemIdx = -1;
                                st.projectDirty = true;
                            },
                            [&st, before]() { st.project.terrain.items() = before; st.projectDirty = true; }
                        ));
                        ImGui::PopID(); break;
                    }
                    ImGui::PopID();
                }
                ImGui::EndChild();
            }
        }
    }

    // 6. Selected Object(s) Inspector — Single & Multi-Selection Batch Editing (ALL with Undo!)
    if (!st.pieRunning && st.hasAnySelection()) {
        std::size_t totalSel = st.selectedUnits.size() + st.selectedDoodads.size() +
                               st.selectedInteractables.size() +
                               ((st.selectedInteractableIdx >= 0 && st.selectedInteractableIdx < static_cast<int>(st.project.interactables.size()) && st.selectedInteractables.empty()) ? 1u : 0u);
        if (ImGui::CollapsingHeader(std::format("已选中对象属性 ({} 个)", totalSel).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ImGui::SmallButton("复制")) st.copySelection();
            ImGui::SameLine();
            if (ImGui::SmallButton("克隆")) st.duplicateSelection();
            ImGui::SameLine();
            if (ImGui::SmallButton("聚焦(F)")) st.focusCameraOnSelection();
            ImGui::SameLine();
            if (ImGui::SmallButton("删除")) st.deleteSelection();

            if (totalSel > 1) {
                ImGui::TextColored({0.45f, 0.92f, 1.0f, 1.0f}, "多选批量操作 (%zu 单位, %zu 装饰, %zu 交互物):",
                                   st.selectedUnits.size(), st.selectedDoodads.size(), st.selectedInteractables.size());
                if (!st.selectedUnits.empty() || !st.selectedDoodads.empty() || !st.selectedInteractables.empty()) {
                    if (ImGui::SmallButton("X对齐")) st.alignSelection(0);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Y对齐")) st.alignSelection(1);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("吸附网格")) st.alignSelection(2);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("均匀分布")) st.alignSelection(3);
                }

                if (!st.selectedUnits.empty()) {
                    static int batchOwner = 1;
                    static int batchLevel = 1;
                    static float batchUnitYawDeg = 0.0f;
                    ImGui::SetNextItemWidth(90); ImGui::InputInt("批量阵营", &batchOwner); batchOwner = std::clamp(batchOwner, 0, 7);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("应用阵营")) {
                        auto before = st.project.terrain.unitPlacements();
                        auto after = before;
                        for (int idx : st.selectedUnits) if (idx >= 0 && idx < static_cast<int>(after.size())) after[static_cast<std::size_t>(idx)].owner = batchOwner;
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "批量修改单位阵营",
                            [&st, after]() { st.project.terrain.unitPlacements() = after; st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.unitPlacements() = before; st.projectDirty = true; }
                        ));
                    }
                    ImGui::SetNextItemWidth(90); ImGui::InputInt("批量等级", &batchLevel); batchLevel = std::clamp(batchLevel, 1, st.project.heroMaxLevel);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("应用等级")) {
                        auto before = st.project.terrain.unitPlacements();
                        auto after = before;
                        for (int idx : st.selectedUnits) if (idx >= 0 && idx < static_cast<int>(after.size())) after[static_cast<std::size_t>(idx)].startLevel = batchLevel;
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "批量修改单位等级",
                            [&st, after]() { st.project.terrain.unitPlacements() = after; st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.unitPlacements() = before; st.projectDirty = true; }
                        ));
                    }
                    ImGui::SetNextItemWidth(110); ImGui::SliderFloat("批量朝向", &batchUnitYawDeg, -180.0f, 180.0f, "%.0f°");
                    ImGui::SameLine();
                    static float batchUnitPitchDeg = 0.0f;
                    static float batchUnitRollDeg = 0.0f;
                    ImGui::SetNextItemWidth(100); ImGui::SliderFloat("批量俯仰", &batchUnitPitchDeg, -89.0f, 89.0f, "%.0f°");
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(100); ImGui::SliderFloat("批量滚转", &batchUnitRollDeg, -180.0f, 180.0f, "%.0f°");
                    ImGui::SameLine();
                    if (ImGui::SmallButton("应用朝向/俯仰/滚转##units")) {
                        auto before = st.project.terrain.unitPlacements();
                        auto after = before;
                        const float yaw = batchUnitYawDeg * kPiLocal / 180.0f;
                        const float pitch = batchUnitPitchDeg * kPiLocal / 180.0f;
                        const float roll = batchUnitRollDeg * kPiLocal / 180.0f;
                        for (int idx : st.selectedUnits) {
                            if (idx < 0 || idx >= static_cast<int>(after.size())) continue;
                            after[static_cast<std::size_t>(idx)].facing = yaw;
                            after[static_cast<std::size_t>(idx)].pitch = pitch;
                            after[static_cast<std::size_t>(idx)].roll = roll;
                        }
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "批量修改单位朝向/俯仰/滚转",
                            [&st, after]() { st.project.terrain.unitPlacements() = after; st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.unitPlacements() = before; st.projectDirty = true; }
                        ));
                    }
                }
                if (!st.selectedDoodads.empty()) {
                    static float batchScale = 1.0f;
                    static float batchDoodYawDeg = 0.0f;
                    static bool batchBlocksPath = true;
                    static bool batchCastsShadow = true;
                    ImGui::SetNextItemWidth(100); ImGui::SliderFloat("批量缩放", &batchScale, 0.3f, 3.0f);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("应用缩放")) {
                        auto before = st.project.terrain.doodads();
                        auto after = before;
                        for (int idx : st.selectedDoodads) if (idx >= 0 && idx < static_cast<int>(after.size())) after[static_cast<std::size_t>(idx)].scale = batchScale;
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "批量修改装饰物缩放",
                            [&st, after]() { st.project.terrain.doodads() = after; st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.doodads() = before; st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; }
                        ));
                    }
                    ImGui::SetNextItemWidth(110); ImGui::SliderFloat("批量朝向##dood", &batchDoodYawDeg, -180.0f, 180.0f, "%.0f°");
                    ImGui::SameLine();
                    static float batchDoodPitchDeg = 0.0f;
                    static float batchDoodRollDeg = 0.0f;
                    ImGui::SetNextItemWidth(100); ImGui::SliderFloat("批量俯仰##dood", &batchDoodPitchDeg, -89.0f, 89.0f, "%.0f°");
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(100); ImGui::SliderFloat("批量滚转##dood", &batchDoodRollDeg, -180.0f, 180.0f, "%.0f°");
                    ImGui::SameLine();
                    if (ImGui::SmallButton("应用朝向/俯仰/滚转##dood")) {
                        auto before = st.project.terrain.doodads();
                        auto after = before;
                        const float yaw = batchDoodYawDeg * kPiLocal / 180.0f;
                        const float pitch = batchDoodPitchDeg * kPiLocal / 180.0f;
                        const float roll = batchDoodRollDeg * kPiLocal / 180.0f;
                        for (int idx : st.selectedDoodads) {
                            if (idx < 0 || idx >= static_cast<int>(after.size())) continue;
                            after[static_cast<std::size_t>(idx)].yaw = yaw;
                            after[static_cast<std::size_t>(idx)].pitch = pitch;
                            after[static_cast<std::size_t>(idx)].roll = roll;
                        }
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "批量修改装饰物朝向/俯仰/滚转",
                            [&st, after]() { st.project.terrain.doodads() = after; st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.doodads() = before; st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; }
                        ));
                    }
                    ImGui::Checkbox("批量阻挡寻路", &batchBlocksPath); ImGui::SameLine();
                    ImGui::Checkbox("批量投射阴影", &batchCastsShadow); ImGui::SameLine();
                    if (ImGui::SmallButton("应用寻路/阴影")) {
                        auto before = st.project.terrain.doodads();
                        auto after = before;
                        for (int idx : st.selectedDoodads) {
                            if (idx < 0 || idx >= static_cast<int>(after.size())) continue;
                            after[static_cast<std::size_t>(idx)].blocksPath = batchBlocksPath;
                            after[static_cast<std::size_t>(idx)].castsShadow = batchCastsShadow;
                        }
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "批量修改装饰物寻路/阴影",
                            [&st, after]() { st.project.terrain.doodads() = after; st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.doodads() = before; st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; }
                        ));
                    }
                }
                if (!st.selectedInteractables.empty()) {
                    static float batchInterRadius = 1.2f;
                    static float batchInterMaxHp = 200.0f;
                    static bool batchInterActive = true;
                    static bool batchInterBlocks = true;
                    ImGui::SetNextItemWidth(100); ImGui::SliderFloat("批量半径##inter", &batchInterRadius, 0.35f, 5.0f);
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(110); ImGui::DragFloat("批量最大HP##inter", &batchInterMaxHp, 10.0f, 1.0f, 100000.0f, "%.0f");
                    ImGui::SameLine();
                    ImGui::Checkbox("激活##inter", &batchInterActive);
                    ImGui::SameLine();
                    ImGui::Checkbox("阻挡寻路##inter", &batchInterBlocks);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("应用到交互物##inter")) {
                        auto before = st.project.interactables;
                        auto after = before;
                        for (int idx : st.selectedInteractables) {
                            if (idx < 0 || idx >= static_cast<int>(after.size())) continue;
                            auto& e = after[static_cast<std::size_t>(idx)];
                            e.radius = std::clamp(batchInterRadius, 0.35f, 5.0f);
                            e.maxHp = std::max(1.0f, batchInterMaxHp);
                            e.hp = std::min(e.hp, e.maxHp);
                            e.active = batchInterActive;
                            e.blocksPath = batchInterBlocks;
                        }
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            std::format("批量修改 {} 个交互物", st.selectedInteractables.size()),
                            [&st, after]() { st.project.interactables = after; st.projectDirty = true; },
                            [&st, before]() { st.project.interactables = before; st.projectDirty = true; }
                        ));
                    }
                    static float batchInterYawDeg = 0.0f;
                    static float batchInterScale = 0.0f;
                    ImGui::SetNextItemWidth(100); ImGui::SliderFloat("批量朝向##inter", &batchInterYawDeg, -180.0f, 180.0f, "%.0f°");
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(100); ImGui::SliderFloat("批量缩放##inter", &batchInterScale, 0.0f, 3.5f, batchInterScale <= 0.01f ? "继承" : "%.2fx");
                    ImGui::SameLine();
                    if (ImGui::SmallButton("应用朝向/缩放##inter")) {
                        auto before = st.project.interactables;
                        auto after = before;
                        const float yaw = batchInterYawDeg * kPiLocal / 180.0f;
                        for (int idx : st.selectedInteractables) {
                            if (idx < 0 || idx >= static_cast<int>(after.size())) continue;
                            after[static_cast<std::size_t>(idx)].yaw = yaw;
                            after[static_cast<std::size_t>(idx)].scale = batchInterScale <= 0.01f ? 0.0f : std::clamp(batchInterScale, 0.3f, 3.5f);
                        }
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            std::format("批量修改 {} 个交互物朝向/缩放", st.selectedInteractables.size()),
                            [&st, after]() { st.project.interactables = after; st.projectDirty = true; },
                            [&st, before]() { st.project.interactables = before; st.projectDirty = true; }
                        ));
                    }
                }
            } else if (st.selectedPlacedUnitIdx >= 0 && st.selectedPlacedUnitIdx < static_cast<int>(st.project.terrain.unitPlacements().size())) {
                int uIdx = st.selectedPlacedUnitIdx;
                auto& up = st.project.terrain.unitPlacements()[static_cast<std::size_t>(uIdx)];
                UnitPlacement snapBefore = up;
                auto commitUnitEdit = [&](const UnitPlacement& before, const UnitPlacement& after) {
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "修改单位实例属性 " + after.protoId,
                        [&st, uIdx, after]() { if (uIdx < static_cast<int>(st.project.terrain.unitPlacements().size())) st.project.terrain.unitPlacements()[static_cast<std::size_t>(uIdx)] = after; st.projectDirty = true; },
                        [&st, uIdx, before]() { if (uIdx < static_cast<int>(st.project.terrain.unitPlacements().size())) st.project.terrain.unitPlacements()[static_cast<std::size_t>(uIdx)] = before; st.projectDirty = true; }
                    ));
                    st.projectDirty = true;
                };
                auto track = [&]() {
                    if (ImGui::IsItemEdited()) st.projectDirty = true;
                    TrackImGuiWidgetEdit(st.unitEditItem, st.unitEditBefore, snapBefore, up, commitUnitEdit);
                };

                ImGui::TextColored({1.0f, 0.9f, 0.25f, 1.0f}, "单位原型: %s", up.protoId.c_str());
                ImGui::DragFloat2("位置 (X,Y)", &up.x, 0.1f); track();
                ImGui::InputInt("所属阵营(0中立/7野怪)", &up.owner); up.owner = std::clamp(up.owner, 0, 7); track();
                ImGui::SliderFloat("朝向弧度", &up.facing, -kPiLocal, kPiLocal); track();
                ImGui::SliderAngle("俯仰 Pitch##upitch", &up.pitch, -89.0f, 89.0f, "%.0f°"); track();
                ImGui::SliderAngle("滚转 Roll##uroll", &up.roll, -180.0f, 180.0f, "%.0f°"); track();
                ImGui::InputInt("初始等级", &up.startLevel); up.startLevel = std::clamp(up.startLevel, 1, st.project.heroMaxLevel); track();
                ImGui::InputFloat("死亡重生(秒)", &up.respawnSec, 1.0f, 5.0f, "%.1f"); if (up.respawnSec < 0.0f) up.respawnSec = 0.0f; track();
                char ibuf[128]{}; std::strncpy(ibuf, up.startItemsCsv.c_str(), sizeof(ibuf) - 1);
                if (ImGui::InputText("初始物品CSV", ibuf, sizeof(ibuf))) up.startItemsCsv = ibuf; track();
                char lbuf[64]{}; std::strncpy(lbuf, up.overrideLootTable.c_str(), sizeof(lbuf) - 1);
                if (ImGui::InputText("专属掉落表", lbuf, sizeof(lbuf))) up.overrideLootTable = lbuf; track();
                char dbuf[64]{}; std::strncpy(dbuf, up.dialogueId.c_str(), sizeof(dbuf) - 1);
                if (ImGui::InputText("绑定对话ID", dbuf, sizeof(dbuf))) up.dialogueId = dbuf; track();
                char qbuf[64]{}; std::strncpy(qbuf, up.questGiverId.c_str(), sizeof(qbuf) - 1);
                if (ImGui::InputText("绑定任务NPC", qbuf, sizeof(qbuf))) up.questGiverId = qbuf; track();
                char aibuf[64]{}; std::strncpy(aibuf, up.aiScript.c_str(), sizeof(aibuf) - 1);
                if (ImGui::InputTextWithHint("绑定AI脚本", "留空=继承原型/默认; 匹配 Engine.RegisterAI", aibuf, sizeof(aibuf))) up.aiScript = aibuf; track();
                if (EditorInputStdString("实例标签 instanceTag##utag", up.instanceTag)) track();
                HelpTooltip("可在触发器 表达式「标签为...的单位」中引用该标签");
                if (!up.instanceTag.empty()) {
                    int sameTag = 0;
                    for (const auto& other : st.project.terrain.unitPlacements()) if (other.instanceTag == up.instanceTag) ++sameTag;
                    if (sameTag > 1) ImGui::TextColored({1.0f, 0.55f, 0.25f, 1.0f}, "存在 %d 个同名标签，建议改为唯一值", sameTag);
                    else ImGui::TextDisabled("标签唯一性: 正常 (1 个)");
                }
                if (ImGui::SmallButton("生成此单位的 AI 脚本模板")) {
                    const std::string tag = !up.aiScript.empty() ? up.aiScript : up.protoId;
                    std::string cur = st.mapScriptBuf;
                    if (!cur.empty() && cur.back() != '\n') cur += "\n";
                    if (!cur.empty()) cur += "\n";
                    cur += "-- 自定义 AI: " + tag + "\n"
                           "Engine.RegisterAI(\"" + tag + "\", function(unit, kind)\n"
                           "    local foe = Engine.FindNearestEnemy(unit, 14)\n"
                           "    if foe == 0 then return false end\n"
                           "    Engine.AutoCastAbilities(unit, foe)\n"
                           "    return false -- 返回 true 可完全接管默认 AI\n"
                           "end)\n";
                    std::strncpy(st.mapScriptBuf, cur.c_str(), sizeof(st.mapScriptBuf) - 1);
                    st.mapScriptBuf[sizeof(st.mapScriptBuf) - 1] = '\0';
                    st.project.customLua = st.mapScriptBuf;
                    st.projectDirty = true;
                    LuaSandboxVM::CheckSyntax(st.project.customLua, "custom.lua", &st.luaSyntaxErrLine, &st.luaSyntaxErrMsg);
                    ImGui::SetWindowFocus(kWinTrigger);
                    st.statusBanner = "已在 custom.lua 生成 AI 模板: " + tag;
                }
                ImGui::InputFloat("实例缩放(0=原型)", &up.scale, 0.05f, 0.25f, "%.2f");
                if (up.scale < 0.0f) up.scale = 0.0f;
                track();
                char skinBuf[64]{}; std::strncpy(skinBuf, up.skinModelKind.c_str(), sizeof(skinBuf) - 1);
                if (ImGui::InputText("皮肤模型(model_kind)", skinBuf, sizeof(skinBuf))) up.skinModelKind = skinBuf;
                track();
                char teamBuf[32]{}; std::strncpy(teamBuf, up.teamColorHex.c_str(), sizeof(teamBuf) - 1);
                if (ImGui::InputText("队伍色(#rrggbb/team)", teamBuf, sizeof(teamBuf))) up.teamColorHex = teamBuf;
                track();
                ImGui::InputFloat("碰撞半径(0=原型)", &up.collisionRadius, 0.05f, 0.2f, "%.2f");
                if (up.collisionRadius < 0.0f) up.collisionRadius = 0.0f;
                track();

                ImGui::Text("巡逻路径点: %zu 个", up.patrolWaypoints.size());
                if (ImGui::SmallButton("点画巡逻点")) st.activeTool = ViewportTool::AddPatrolWaypoint;
                ImGui::SameLine();
                if (ImGui::SmallButton("清空巡逻点") && !up.patrolWaypoints.empty()) {
                    auto oldWps = up.patrolWaypoints;
                    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                        "清空单位巡逻路径",
                        [&st, uIdx]() { if (uIdx < static_cast<int>(st.project.terrain.unitPlacements().size())) st.project.terrain.unitPlacements()[static_cast<std::size_t>(uIdx)].patrolWaypoints.clear(); st.projectDirty = true; },
                        [&st, uIdx, oldWps]() { if (uIdx < static_cast<int>(st.project.terrain.unitPlacements().size())) st.project.terrain.unitPlacements()[static_cast<std::size_t>(uIdx)].patrolWaypoints = oldWps; st.projectDirty = true; }
                    ));
                }
                for (int wi = 0; wi < static_cast<int>(up.patrolWaypoints.size()); ++wi) {
                    ImGui::PushID(9100 + wi);
                    ImGui::SetNextItemWidth(64);
                    if (ImGui::DragFloat("##wpx", &up.patrolWaypoints[static_cast<std::size_t>(wi)].x, 0.1f)) track();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(64);
                    if (ImGui::DragFloat("##wpy", &up.patrolWaypoints[static_cast<std::size_t>(wi)].y, 0.1f)) track();
                    ImGui::SameLine();
                    if (ImGui::SmallButton("删##wpdel")) {
                        auto oldWps = up.patrolWaypoints;
                        const int wIdx = wi;
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "删除巡逻路径点",
                            [&st, uIdx, wIdx]() {
                                auto& v = st.project.terrain.unitPlacements();
                                if (uIdx < static_cast<int>(v.size()) && wIdx < static_cast<int>(v[static_cast<std::size_t>(uIdx)].patrolWaypoints.size()))
                                    v[static_cast<std::size_t>(uIdx)].patrolWaypoints.erase(v[static_cast<std::size_t>(uIdx)].patrolWaypoints.begin() + wIdx);
                                st.projectDirty = true;
                            },
                            [&st, uIdx, oldWps]() {
                                auto& v = st.project.terrain.unitPlacements();
                                if (uIdx < static_cast<int>(v.size())) v[static_cast<std::size_t>(uIdx)].patrolWaypoints = oldWps;
                                st.projectDirty = true;
                            }
                        ));
                        ImGui::PopID();
                        break;
                    }
                    ImGui::SameLine();
                    ImGui::TextDisabled("点 %d", wi + 1);
                    ImGui::PopID();
                }
            } else if (st.selectedDoodadIdx >= 0 && st.selectedDoodadIdx < static_cast<int>(st.project.terrain.doodads().size())) {
                int dIdx = st.selectedDoodadIdx;
                auto& dp = st.project.terrain.doodads()[static_cast<std::size_t>(dIdx)];
                DoodadPlacement snapBefore = dp;
                auto commitDoodadEdit = [&](const DoodadPlacement& before, const DoodadPlacement& after) {
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "修改装饰物属性 " + after.kind,
                        [&st, dIdx, after]() { if (dIdx < static_cast<int>(st.project.terrain.doodads().size())) st.project.terrain.doodads()[static_cast<std::size_t>(dIdx)] = after; st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; },
                        [&st, dIdx, before]() { if (dIdx < static_cast<int>(st.project.terrain.doodads().size())) st.project.terrain.doodads()[static_cast<std::size_t>(dIdx)] = before; st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; }
                    ));
                    st.project.terrain.rebuildWalkabilityFromCliffs();
                    st.projectDirty = true;
                };
                auto trackD = [&]() {
                    if (ImGui::IsItemEdited()) st.projectDirty = true;
                    TrackImGuiWidgetEdit(st.doodadEditItem, st.doodadEditBefore, snapBefore, dp, commitDoodadEdit);
                };
                ImGui::TextColored({1.0f, 0.9f, 0.25f, 1.0f}, "装饰物种类: %s", dp.kind.c_str());
                ImGui::DragFloat2("位置##ddpos", &dp.x, 0.1f); trackD();
                ImGui::SliderFloat("缩放##dood", &dp.scale, 0.3f, 3.5f); trackD();
                ImGui::SliderFloat("旋转##dood", &dp.yaw, -kPiLocal, kPiLocal); trackD();
                ImGui::Checkbox("阻挡寻路##dood", &dp.blocksPath); trackD();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("关闭后 A* 与碰撞会忽略该装饰物（纯装饰）");
                ImGui::Checkbox("可行走顶面##dood", &dp.walkableTop); trackD();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("开启后单位可从其上方通过（如低矮灌木/桥面）");
                ImGui::Checkbox("投射阴影##dood", &dp.castsShadow); trackD();
                ImGui::SliderFloat("碰撞半径##dood", &dp.collisionRadius, 0.05f, 2.0f, "%.2f"); trackD();
                {
                    Color4 col = ParseHexColorLocal(dp.colorHex);
                    if (ImGui::ColorEdit4("颜色变体##dcol", &col.r, ImGuiColorEditFlags_NoAlpha)) dp.colorHex = ToHexColorLocal(col);
                    trackD();
                    if (ImGui::SmallButton("清除颜色变体##dcolclear")) { dp.colorHex.clear(); trackD(); }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("设为当前笔刷##dsetbrush")) {
                        st.placeDoodadKind = dp.kind;
                        st.placeDoodadProto = dp.protoId;
                    }
                }
                ImGui::DragFloat("高度偏移##dhoff", &dp.heightOffset, 0.05f, -5.0f, 10.0f, "%.2f m"); trackD();
                ImGui::Checkbox("贴合坡面##dslope", &dp.alignToSlope); trackD();
            } else if (st.selectedInteractableIdx >= 0 &&
                       st.selectedInteractableIdx < static_cast<int>(st.project.interactables.size())) {
                int iIdx = st.selectedInteractableIdx;
                auto& in = st.project.interactables[static_cast<std::size_t>(iIdx)];
                const InteractableDef interFrameBefore = in;
                auto commitInterEdit = [&](const InteractableDef& before, const InteractableDef& after) {
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "修改交互物实例 " + after.id,
                        [&st, iIdx, after]() {
                            if (iIdx >= 0 && iIdx < static_cast<int>(st.project.interactables.size()))
                                st.project.interactables[static_cast<std::size_t>(iIdx)] = after;
                            st.projectDirty = true;
                        },
                        [&st, iIdx, before]() {
                            if (iIdx >= 0 && iIdx < static_cast<int>(st.project.interactables.size()))
                                st.project.interactables[static_cast<std::size_t>(iIdx)] = before;
                            st.projectDirty = true;
                        }
                    ));
                    st.projectDirty = true;
                };
                auto trackI = [&]() {
                    if (ImGui::IsItemEdited()) st.projectDirty = true;
                    TrackImGuiWidgetEdit(st.interEditItem, st.interEditBefore, interFrameBefore, in, commitInterEdit);
                };
                ImGui::TextColored({1.0f, 0.85f, 0.28f, 1.0f}, "可破坏物/交互物: %s",
                                   in.destructibleProtoId.empty() ? in.id.c_str() : in.destructibleProtoId.c_str());
                char nmB[128]{}; std::strncpy(nmB, in.name.c_str(), sizeof(nmB) - 1);
                if (ImGui::InputText("显示名称##inm", nmB, sizeof(nmB))) { in.name = nmB; st.projectDirty = true; } trackI();
                static std::string interIdEditOld;
                auto* inIdItem = &in;
                (void)inIdItem;
                char idB[128]{}; std::strncpy(idB, in.id.c_str(), sizeof(idB) - 1);
                if (ImGui::InputText("实例ID##iid", idB, sizeof(idB))) { in.id = idB; st.projectDirty = true; }
                if (ImGui::IsItemActivated()) interIdEditOld = in.id;
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    bool empty = in.id.empty();
                    bool dup = false;
                    for (int k = 0; k < static_cast<int>(st.project.interactables.size()); ++k) {
                        if (k != iIdx && st.project.interactables[static_cast<std::size_t>(k)].id == in.id) { dup = true; break; }
                    }
                    if (empty || dup) {
                        in.id = interIdEditOld;
                        st.statusBanner = empty ? "交互物实例 ID 不能为空，已恢复原值"
                                                : "交互物实例 ID 重复，已恢复原值: " + in.id;
                        st.projectDirty = true;
                    }
                }
                trackI();
                static const char* kInterKindLabels[] = {
                    "传送阵 (Waygate)", "可破坏宝箱 (Chest)", "可破坏城门 (Gate)",
                    "治疗泉水 (Fountain)", "踩踏陷阱/开关 (SwitchTrap)",
                    "决斗旗帜 (DuelFlag)", "暗影之眼 (ShadowSightCrystal)"
                };
                int kindInt = std::clamp(static_cast<int>(in.kind), 0, 6);
                if (ImGui::Combo("交互类型##ikind", &kindInt, kInterKindLabels, 7)) {
                    in.kind = static_cast<InteractableKind>(kindInt);
                    st.projectDirty = true;
                } trackI();
                if (ImGui::Checkbox("初始启用##iact", &in.active)) st.projectDirty = true; trackI();
                if (ImGui::DragFloat2("位置##ipos", &in.pos.x, 0.1f)) st.projectDirty = true; trackI();
                if (in.kind == InteractableKind::Waygate) {
                    if (ImGui::DragFloat2("传送目标##itpos", &in.targetPos.x, 0.25f)) st.projectDirty = true; trackI();
                    ImGui::SameLine();
                    if (ImGui::SmallButton("取镜头##itcam")) {
                        in.targetPos = {st.camera.target.x, st.camera.target.z};
                        commitInterEdit(interFrameBefore, in);
                    }
                    if (ImGui::Button("在视口点选终点##itpick")) {
                        StartViewportWorldPick(st, "左键点击传送终点", [&st, iIdx, id = in.id](const std::string&, float x, float y) {
                            int idx = (iIdx >= 0 && iIdx < static_cast<int>(st.project.interactables.size()) &&
                                       st.project.interactables[static_cast<std::size_t>(iIdx)].id == id) ? iIdx : -1;
                            if (idx < 0) {
                                for (int k = 0; k < static_cast<int>(st.project.interactables.size()); ++k)
                                    if (st.project.interactables[static_cast<std::size_t>(k)].id == id) { idx = k; break; }
                            }
                            if (idx < 0) return;
                            auto& v = st.project.interactables;
                            const InteractableDef beforeOne = v[static_cast<std::size_t>(idx)];
                            InteractableDef afterOne = beforeOne;
                            afterOne.targetPos = {x, y};
                            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                "点选传送阵终点",
                                [&st, idx, afterOne]() { if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) st.project.interactables[static_cast<std::size_t>(idx)] = afterOne; st.projectDirty = true; },
                                [&st, idx, beforeOne]() { if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) st.project.interactables[static_cast<std::size_t>(idx)] = beforeOne; st.projectDirty = true; }
                            ));
                            st.projectDirty = true;
                        });
                    }
                    ImGui::SameLine();
                    HelpTooltip("在 3D 视口中点击地面设置传送落点（Esc 或右键取消）");
                }
                if (in.kind == InteractableKind::SwitchTrap || in.kind == InteractableKind::DestructibleGate) {
                    std::vector<std::string> linkCands;
                    for (const auto& other : st.project.interactables)
                        if (other.id != in.id && !other.id.empty()) linkCands.push_back(other.id);
                    if (DrawRefCombo(st, "联动目标ID##ilnk", in.linkedId, linkCands, 220.0f))
                        commitInterEdit(interFrameBefore, in);
                }
                if (in.kind == InteractableKind::HealingFountain || in.kind == InteractableKind::SwitchTrap) {
                    const char* effLabel = (in.kind == InteractableKind::HealingFountain)
                        ? "每秒回复量##ieval" : "陷阱伤害值##ieval";
                    if (ImGui::InputFloat(effLabel, &in.effectValue, 5.0f, 25.0f, "%.1f")) {
                        in.effectValue = std::max(0.0f, in.effectValue);
                        st.projectDirty = true;
                    } trackI();
                }
                if (in.kind == InteractableKind::Waygate || in.kind == InteractableKind::SwitchTrap) {
                    if (ImGui::InputInt("触发冷却(ticks, 0=默认)##icd", &in.triggerCooldownTicks)) {
                        in.triggerCooldownTicks = std::max(0, in.triggerCooldownTicks);
                        st.projectDirty = true;
                    } trackI();
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("触发后进入的冷却时长（30 ticks = 1 秒）；0 = 使用默认值（传送阵 45 / 机关 90）");
                    }
                }
                if (ImGui::SliderAngle("朝向##iyaw", &in.yaw, -180.0f, 180.0f, "%.0f°")) st.projectDirty = true; trackI();
                if (ImGui::SliderFloat("缩放##iscale", &in.scale, 0.0f, 3.5f, in.scale <= 0.01f ? "继承原型" : "%.2fx")) st.projectDirty = true; trackI();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("0 = 继承可破坏物原型缩放；拖动可覆盖单实例缩放");
                if (ImGui::SliderFloat(in.kind == InteractableKind::DuelFlag ? "决斗圈半径##irad" : "碰撞半径##irad",
                                       &in.radius, 0.35f, in.kind == InteractableKind::DuelFlag ? 48.0f : 5.0f)) st.projectDirty = true; trackI();
                if (ImGui::InputFloat("最大生命##ihp", &in.maxHp, 25.0f, 100.0f, "%.0f")) {
                    in.maxHp = std::max(1.0f, in.maxHp);
                    in.hp = in.maxHp;
                    st.projectDirty = true;
                } trackI();
                if (ImGui::Checkbox("初始已摧毁（地图开场即为废墟）##idestroyed", &in.destroyed)) {
                    if (in.destroyed) in.hp = 0.0f; else if (in.hp <= 0.0f) in.hp = in.maxHp;
                    st.projectDirty = true;
                } trackI();
                HelpTooltip("仅编辑态可见标记，游戏开场不激活；勾选时生命值归零，取消勾选恢复满血");
                if (ImGui::SliderFloat("初始生命值##iinithp", &in.hp, 0.0f, std::max(1.0f, in.maxHp), "%.0f")) {
                    in.hp = std::clamp(in.hp, 0.0f, std::max(1.0f, in.maxHp));
                    if (in.hp <= 0.0f) in.destroyed = true; else if (in.destroyed) in.destroyed = false;
                    st.projectDirty = true;
                } trackI();
                if (ImGui::InputFloat("护甲值##iarm", &in.armor, 1.0f, 5.0f, "%.1f")) {
                    in.armor = std::max(0.0f, in.armor);
                    st.projectDirty = true;
                } trackI();
                if (ImGui::InputInt("伐木木材产出##ilum", &in.lumberYield)) {
                    in.lumberYield = std::max(0, in.lumberYield);
                    st.projectDirty = true;
                } trackI();
                std::vector<std::string> lootCands;
                for (const auto* r : st.project.objectDb.listByKind("loot_table")) lootCands.push_back(r->id);
                std::string picked = in.lootTableId;
                if (DrawRefCombo(st, "掉落表ID##ilt", picked, lootCands, 220.0f, "(无掉落表)")) {
                    const InteractableDef before = in;
                    in.lootTableId = picked;
                    commitInterEdit(before, in);
                }
                std::vector<std::string> sfxCands;
                for (const auto* r : st.project.objectDb.listByKind("sound")) sfxCands.push_back(r->id);
                std::string hitSfx = in.sfxHit;
                if (DrawRefCombo(st, "受击音效##ish", hitSfx, sfxCands, 220.0f, "(默认受击音效)")) {
                    const InteractableDef before = in;
                    in.sfxHit = hitSfx;
                    commitInterEdit(before, in);
                }
                std::string deathSfx = in.sfxDeath;
                if (DrawRefCombo(st, "摧毁音效##isd", deathSfx, sfxCands, 220.0f, "(默认摧毁音效)")) {
                    const InteractableDef before = in;
                    in.sfxDeath = deathSfx;
                    commitInterEdit(before, in);
                }
                if (ImGui::SliderFloat("爆炸半径(m)##iexpr", &in.explosionRadius, 0.0f, 15.0f, "%.1f")) st.projectDirty = true; trackI();
                if (ImGui::InputFloat("爆炸火焰伤害##iexpd", &in.explosionDamage, 10.0f, 50.0f, "%.0f")) {
                    in.explosionDamage = std::max(0.0f, in.explosionDamage);
                    st.projectDirty = true;
                } trackI();
                if (ImGui::Checkbox("阻挡寻路##iblk", &in.blocksPath)) st.projectDirty = true; trackI();
                ImGui::SameLine();
                if (ImGui::Checkbox("阻挡视野##isgt", &in.blocksSight)) st.projectDirty = true; trackI();
                {
                    std::vector<std::string> destrCands;
                    for (const auto* r : st.project.objectDb.listByKind("destructible")) destrCands.push_back(r->id);
                    std::string proto = in.destructibleProtoId;
                    if (DrawRefCombo(st, "可破坏物原型##idproto", proto, destrCands, 220.0f, "(无原型)")) {
                        const InteractableDef before = in;
                        in.destructibleProtoId = proto;
                        commitInterEdit(before, in);
                    }
                }
                ImGui::TextDisabled("独立掉落 (%d 条):", static_cast<int>(in.inlineDrops.size()));
                ImGui::SameLine();
                if (ImGui::SmallButton("+ 添加##idropadd")) {
                    in.inlineDrops.push_back({"item.base.potion_hp", 0.5f});
                    commitInterEdit(interFrameBefore, in);
                }
                for (int di = 0; di < static_cast<int>(in.inlineDrops.size()); ++di) {
                    ImGui::PushID(7300 + di);
                    char db[96]{};
                    std::strncpy(db, in.inlineDrops[static_cast<std::size_t>(di)].first.c_str(), sizeof(db) - 1);
                    ImGui::SetNextItemWidth(180);
                    if (ImGui::InputText("##ditem", db, sizeof(db))) {
                        in.inlineDrops[static_cast<std::size_t>(di)].first = db;
                        st.projectDirty = true;
                    } trackI();
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(70);
                    if (ImGui::DragFloat("##dchance", &in.inlineDrops[static_cast<std::size_t>(di)].second, 0.02f, 0.0f, 1.0f, "%.2f")) {
                        st.projectDirty = true;
                    } trackI();
                    ImGui::SameLine();
                    if (ImGui::SmallButton("删##ddel")) {
                        in.inlineDrops.erase(in.inlineDrops.begin() + di);
                        commitInterEdit(interFrameBefore, in);
                        ImGui::PopID();
                        break;
                    }
                    ImGui::PopID();
                }
                ImGui::TextDisabled("左键拖拽移动 / R 旋转 / K 缩放 / 按 Del 删除");
            } else if (st.selectedItemIdx >= 0 && st.selectedItemIdx < static_cast<int>(st.project.terrain.items().size())) {
                int itIdx = st.selectedItemIdx;
                auto& it = st.project.terrain.items()[static_cast<std::size_t>(itIdx)];
                ItemPlacement itBefore = it;
                auto commitItemEdit = [&](const ItemPlacement& before, const ItemPlacement& after) {
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "修改地面物品 " + after.protoId,
                        [&st, itIdx, after]() { if (itIdx < static_cast<int>(st.project.terrain.items().size())) st.project.terrain.items()[static_cast<std::size_t>(itIdx)] = after; st.projectDirty = true; },
                        [&st, itIdx, before]() { if (itIdx < static_cast<int>(st.project.terrain.items().size())) st.project.terrain.items()[static_cast<std::size_t>(itIdx)] = before; st.projectDirty = true; }
                    ));
                    st.projectDirty = true;
                };
                auto trackItem = [&]() {
                    if (ImGui::IsItemEdited()) st.projectDirty = true;
                    TrackImGuiWidgetEdit(st.itemEditItem, st.itemEditBefore, itBefore, it, commitItemEdit);
                };
                ImGui::TextColored({1.0f, 0.9f, 0.25f, 1.0f}, "地面物品 #%d", itIdx);
                auto itemCands = st.project.objectDb.listByKind("item");
                std::vector<std::string> itemIds;
                itemIds.reserve(itemCands.size());
                for (const auto* r : itemCands) itemIds.push_back(r->id);
                if (DrawRefCombo(st, "物品原型##itproto", it.protoId, itemIds, 240.0f)) {
                    const ItemPlacement before = itBefore;
                    commitItemEdit(before, it);
                }
                ImGui::DragFloat2("位置 (X,Y)##itpos", &it.x, 0.1f); trackItem();
                if (ImGui::SmallButton("定位##itfocus")) st.focusCameraOnWorld({it.x, it.y}, 14.0f);
                ImGui::SameLine();
                if (ImGui::SmallButton("删除物品##itdel")) {
                    auto beforeItems = st.project.terrain.items();
                    auto afterItems = beforeItems;
                    afterItems.erase(afterItems.begin() + itIdx);
                    st.selectedItems.erase(itIdx);
                    st.selectedItemIdx = st.selectedItems.empty() ? -1 : *st.selectedItems.begin();
                    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                        "删除地面物品 " + beforeItems[static_cast<std::size_t>(itIdx)].protoId,
                        [&st, afterItems]() { st.project.terrain.items() = afterItems; st.selectedItemIdx = -1; st.selectedItems.clear(); st.projectDirty = true; },
                        [&st, beforeItems]() { st.project.terrain.items() = beforeItems; st.projectDirty = true; }
                    ));
                }
                ImGui::TextDisabled("左键拖拽移动 / 按 Del 删除");
            }
        }
    }

    // 7. Full Environment, Sky, Fog, Sun & Weather Panel (ALL with Undo!)
    if (ImGui::CollapsingHeader("大气、光照、水面与昼夜天气")) {
        auto& env = st.project.terrain.environment();
        const TerrainEnvironment envFrameBefore = env;
        static const char* kEnvP[] = {"艾尔文晴昼", "暮色黄昏", "冬泉雪夜", "熔火裂谷", "迷雾雨林"};
        ImGui::SetNextItemWidth(-68);
        ImGui::Combo("##EnvP", &st.envPresetIdx, kEnvP, 5);
        ImGui::SameLine();
        if (ImGui::Button("应用##ep", ImVec2(-1, 0))) {
            TerrainEnvironment before = env;
            st.project.terrain.applyEnvironmentPreset(st.envPresetIdx);
            TerrainEnvironment after = st.project.terrain.environment();
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                std::string("应用环境预设: ") + kEnvP[st.envPresetIdx],
                [&st, after]() { st.project.terrain.environment() = after; st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; },
                [&st, before]() { st.project.terrain.environment() = before; st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; }
            ));
            st.renderer.uploadTerrain(st.project.terrain);
            st.projectDirty = true;
        }

        auto trackE = [&]() {
            if (ImGui::IsItemEdited()) st.projectDirty = true;
            TrackImGuiWidgetEdit(st.envEditItem, st.envEditBefore, envFrameBefore, env,
                                 [&](const TerrainEnvironment& before, const TerrainEnvironment& after) {
                                     CommitEnvUndo(st, before, after);
                                 });
        };
        auto setPreviewTime = [&](float t, const char* label) {
            TerrainEnvironment before = env;
            env.previewTimeOfDay = t;
            TerrainEnvironment after = env;
            if (std::fabs(after.previewTimeOfDay - before.previewTimeOfDay) < 0.001f) return;
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                label,
                [&st, after]() { st.project.terrain.environment() = after; st.projectDirty = true; },
                [&st, before]() { st.project.terrain.environment() = before; st.projectDirty = true; }
            ));
            st.projectDirty = true;
        };

        ImGui::SliderFloat("昼夜时间(h)", &env.previewTimeOfDay, 0.0f, 24.0f, "%.1f 时"); trackE();
        if (ImGui::SmallButton("黎明6h")) setPreviewTime(6.5f, "快速设置昼夜时间为黎明");
        ImGui::SameLine();
        if (ImGui::SmallButton("正午12h")) setPreviewTime(12.0f, "快速设置昼夜时间为正午");
        ImGui::SameLine();
        if (ImGui::SmallButton("黄昏18h")) setPreviewTime(17.8f, "快速设置昼夜时间为黄昏");
        ImGui::SameLine();
        if (ImGui::SmallButton("深夜22h")) setPreviewTime(22.0f, "快速设置昼夜时间为深夜");

        int wIdx = static_cast<int>(env.previewWeather);
        static const char* kWeathers[] = {"晴朗 (Clear)", "降雨 (Rain)", "降雪 (Snow)", "浓雾 (Fog)"};
        if (ImGui::Combo("天气效果", &wIdx, kWeathers, 4)) {
            TerrainEnvironment before = env;
            env.previewWeather = static_cast<uint8_t>(wIdx);
            TerrainEnvironment after = env;
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                "切换天气效果",
                [&st, after]() { st.project.terrain.environment() = after; st.projectDirty = true; },
                [&st, before]() { st.project.terrain.environment() = before; st.projectDirty = true; }
            ));
            st.projectDirty = true;
        }

        static const char* kTilesets[] = {"洛丹伦 (Lordaeron)", "灰谷 (Ashenvale)", "诺森德 (Northrend)", "外域 (Outland)"};
        static const char* kCliffTypes[] = {"岩石 (Rock)", "冰层 (Ice)", "火山 (Volcanic)", "砂岩 (Sandstone)"};
        auto applyEnvCombo = [&](const char* label, uint8_t& field, const char* const* items, int count, const char* undoName) {
            int idx = std::clamp(static_cast<int>(field), 0, count - 1);
            if (ImGui::Combo(label, &idx, items, count)) {
                TerrainEnvironment before = env;
                field = static_cast<uint8_t>(idx);
                TerrainEnvironment after = env;
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    undoName,
                    [&st, after]() { st.project.terrain.environment() = after; st.projectDirty = true; },
                    [&st, before]() { st.project.terrain.environment() = before; st.projectDirty = true; }
                ));
                st.renderer.uploadTerrain(st.project.terrain);
                st.projectDirty = true;
            }
        };
        applyEnvCombo("Tileset 地表风格", env.tileset, kTilesets, 4, "切换 Tileset");
        applyEnvCombo("悬崖类型", env.cliffType, kCliffTypes, 4, "切换悬崖类型");

        ImGui::SeparatorText("Tileset 自定义材质包 (albedo + normal)");
        ImGui::TextDisabled("将 PNG 导入后把打包路径改为 textures/terrain/<包名>/<材质>.png；空 = 内置材质。");
        ImGui::TextDisabled("材质: grass/dirt/stone/snow/autumn_grass/glacial_ice/lava_rock/sand，法线加 _normal；可选 cliff/water。");
        for (int ti = 0; ti < 4; ++ti) {
            ImGui::PushID(ti);
            ImGui::Text("Tileset %d 材质包", ti);
            ImGui::SameLine();
            char buf[256]{};
            std::strncpy(buf, env.tilesetTextureSets[static_cast<std::size_t>(ti)].c_str(), sizeof(buf) - 1);
            ImGui::SetNextItemWidth(260);
            if (ImGui::InputText("##tset", buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue)) {
                TerrainEnvironment before = env;
                env.tilesetTextureSets[static_cast<std::size_t>(ti)] = buf;
                TerrainEnvironment after = env;
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "设置 Tileset 自定义材质包",
                    [&st, after]() { st.project.terrain.environment() = after; st.projectDirty = true; },
                    [&st, before]() { st.project.terrain.environment() = before; st.projectDirty = true; }
                ));
                st.projectDirty = true;
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", kTilesets[ti]);
            ImGui::PopID();
        }
        if (ImGui::Button("重新加载自定义地形贴图")) {
            st.reloadImportedTerrainTextures();
            st.statusBanner = "已重新加载 textures/terrain/ 自定义材质";
        }
        ImGui::SameLine();
        if (ImGui::Button("清空全部材质包")) {
            TerrainEnvironment before = env;
            for (auto& set : env.tilesetTextureSets) set.clear();
            TerrainEnvironment after = env;
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                "清空 Tileset 自定义材质包",
                [&st, after]() { st.project.terrain.environment() = after; st.projectDirty = true; },
                [&st, before]() { st.project.terrain.environment() = before; st.projectDirty = true; }
            ));
            st.projectDirty = true;
        }

        if (ImGui::Checkbox("启用水面", &env.enableWater)) {
            TerrainEnvironment before = envFrameBefore;
            TerrainEnvironment after = env;
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                "切换水面开关",
                [&st, after]() {
                    st.project.terrain.environment() = after;
                    st.project.terrain.rebuildWalkabilityFromCliffs();
                    st.renderer.uploadTerrain(st.project.terrain);
                    st.projectDirty = true;
                },
                [&st, before]() {
                    st.project.terrain.environment() = before;
                    st.project.terrain.rebuildWalkabilityFromCliffs();
                    st.renderer.uploadTerrain(st.project.terrain);
                    st.projectDirty = true;
                }
            ));
            st.project.terrain.rebuildWalkabilityFromCliffs();
            st.renderer.uploadTerrain(st.project.terrain);
            st.projectDirty = true;
        }
        if (ImGui::SliderFloat("水位高度", &env.waterLevel, -2.0f, 3.0f)) {
            st.project.terrain.rebuildWalkabilityFromCliffs();
            st.renderer.uploadTerrain(st.project.terrain);
        }
        trackE();
        ImGui::ColorEdit4("水面颜色", &env.waterColor.r); trackE();

        ImGui::DragFloat3("太阳方向 XYZ", &env.sunDirection.x, 0.02f, -1.0f, 1.0f); trackE();
        ImGui::SliderFloat("太阳光强", &env.sunIntensity, 0.1f, 2.5f); trackE();
        ImGui::ColorEdit3("太阳光色", &env.sunColor.r); trackE();
        ImGui::SliderFloat("环境光强", &env.ambientIntensity, 0.05f, 1.5f); trackE();
        ImGui::ColorEdit3("环境光色", &env.ambientColor.r); trackE();
        ImGui::ColorEdit3("天空顶色", &env.skyTopColor.r); trackE();
        ImGui::ColorEdit3("天际线色", &env.skyHorizonColor.r); trackE();
        ImGui::ColorEdit3("大气雾色", &env.fogColor.r); trackE();
        ImGui::SliderFloat("大气雾浓度", &env.fogDensity, 0.0f, 0.04f, "%.4f"); trackE();
    }

    // 8. Independent Region Manager (Search + Rename + Move/Resize + ColorEdit4 + Undoable Delete)
    if (ImGui::CollapsingHeader(std::format("区域管理器 ({})", st.project.terrain.regions().size()).c_str())) {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##RegSearch", "搜索区域名称或 ID...", st.regionSearchBuf, sizeof(st.regionSearchBuf));
        ImGui::Checkbox("视口拾取区域", &st.regionPickMode);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("勾选后可在视口点击区域内部选中（仅当未点中单位/装饰物/交互物时）；Shift/Ctrl+点击可多选");
        ImGui::SameLine();
        ImGui::TextDisabled("已选 %zu 个", st.selectedRegions.size());
        if (ImGui::SmallButton("+ 在镜头中心新建区域")) {
            auto before = st.project.terrain.regions();
            auto after = before;
            RegionDef rd;
            // Unique id: size()+1 repeats after a region is deleted.
            int suffix = static_cast<int>(after.size()) + 1;
            for (;; ++suffix) {
                std::string candidate = "region.custom_" + std::to_string(suffix);
                bool taken = false;
                for (const auto& r : after) {
                    if (r.id == candidate) { taken = true; break; }
                }
                if (!taken) { rd.id = candidate; break; }
            }
            rd.name = "区域 " + std::to_string(after.size() + 1);
            rd.bounds = {st.camera.target.x - 2.5f, st.camera.target.z - 2.5f, st.camera.target.x + 2.5f, st.camera.target.z + 2.5f};
            after.push_back(rd);
            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                "新建区域 " + rd.id,
                [&st, after]() { st.project.terrain.regions() = after; st.selectedRegionIdx = static_cast<int>(after.size()) - 1; st.selectedRegions.clear(); if (st.selectedRegionIdx >= 0) st.selectedRegions.insert(st.selectedRegionIdx); st.projectDirty = true; },
                [&st, before]() { st.project.terrain.regions() = before; st.selectedRegionIdx = -1; st.selectedRegions.clear(); st.projectDirty = true; }
            ));
        }
        auto& regs = st.project.terrain.regions();
        if (regs.empty()) {
            ImGui::TextDisabled("暂无区域，可用 B 键工具拖拽框画");
        }
        for (int ri = 0; ri < static_cast<int>(regs.size()); ++ri) {
            auto& r = regs[static_cast<std::size_t>(ri)];
            if (!ContainsCaseInsensitive(r.id, st.regionSearchBuf) && !ContainsCaseInsensitive(r.name, st.regionSearchBuf)) continue;
            ImGui::PushID(8000 + ri);
            ImGui::ColorButton("##rcol", ImVec4(r.color.r, r.color.g, r.color.b, 1.0f), ImGuiColorEditFlags_NoTooltip, ImVec2(14, 14));
            ImGui::SameLine();
            if (ImGui::Selectable(std::format("{} ({})", r.name, r.id).c_str(), st.selectedRegions.contains(ri))) {
                const bool additive = ImGui::GetIO().KeyShift || ImGui::GetIO().KeyCtrl;
                if (additive) {
                    if (st.selectedRegions.contains(ri)) st.selectedRegions.erase(ri);
                    else st.selectedRegions.insert(ri);
                    st.selectedRegionIdx = st.selectedRegions.empty() ? -1 : *st.selectedRegions.begin();
                } else {
                    st.selectedRegions.clear();
                    st.selectedRegions.insert(ri);
                    st.selectedRegionIdx = ri;
                }
                st.focusCameraOnWorld(r.bounds.center(), 20.0f);
            }
            ImGui::PopID();
        }
        if (st.regionPropEditItem != 0 &&
            (st.selectedRegionIdx < 0 || st.selectedRegionIdx != st.regionPropEditIdx)) {
            int prevIdx = st.regionPropEditIdx;
            auto prevBefore = st.regionPropEditBefore;
            st.regionPropEditItem = 0;
            st.regionPropEditActive = false;
            if (prevIdx >= 0 && prevIdx < static_cast<int>(regs.size())) {
                auto prevAfter = regs;
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "修改区域 " + regs[static_cast<std::size_t>(prevIdx)].id,
                    [&st, prevAfter]() { st.project.terrain.regions() = prevAfter; st.projectDirty = true; },
                    [&st, prevBefore]() { st.project.terrain.regions() = prevBefore; st.projectDirty = true; }
                ));
                st.projectDirty = true;
            }
        }
        if (st.selectedRegionIdx >= 0 && st.selectedRegionIdx < static_cast<int>(regs.size())) {
            int ri = st.selectedRegionIdx;
            auto& r = regs[static_cast<std::size_t>(ri)];
            // If a gesture on a different region never received its deactivate event (selection switched), commit it now.
            if (st.regionPropEditItem != 0 && st.regionPropEditIdx != ri) {
                int prevIdx = st.regionPropEditIdx;
                auto prevBefore = st.regionPropEditBefore;
                st.regionPropEditItem = 0;
                st.regionPropEditActive = false;
                if (prevIdx >= 0 && prevIdx < static_cast<int>(regs.size())) {
                    auto prevAfter = regs;
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "修改区域 " + regs[static_cast<std::size_t>(prevIdx)].id,
                        [&st, prevAfter]() { st.project.terrain.regions() = prevAfter; st.projectDirty = true; },
                        [&st, prevBefore]() { st.project.terrain.regions() = prevBefore; st.projectDirty = true; }
                    ));
                }
            }
            // Frame-start snapshot of the whole region list: activation stores it, deactivation diffs against it.
            const std::vector<RegionDef> regFrameBefore = regs;
            auto commitRegEdit = [&](const std::vector<RegionDef>& before, const std::vector<RegionDef>& after) {
                std::string label = ri < static_cast<int>(after.size()) ? after[static_cast<std::size_t>(ri)].id : "?";
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "修改区域 " + label,
                    [&st, after]() { st.project.terrain.regions() = after; st.projectDirty = true; },
                    [&st, before]() { st.project.terrain.regions() = before; st.projectDirty = true; }
                ));
                st.projectDirty = true;
            };
            auto flushRegPending = [&]() {
                if (st.regionPropEditItem != 0) {
                    commitRegEdit(st.regionPropEditBefore, regs);
                    st.regionPropEditItem = 0;
                    st.regionPropEditActive = false;
                }
            };
            auto trackReg = [&]() {
                if (ImGui::IsItemEdited()) st.projectDirty = true;
                TrackImGuiWidgetEdit(st.regionPropEditItem, st.regionPropEditBefore, regFrameBefore, regs, commitRegEdit);
                st.regionPropEditActive = (st.regionPropEditItem != 0);
                if (st.regionPropEditActive) st.regionPropEditIdx = ri;
            };
            ImGui::Separator();
            static std::string regionIdEditOld;
            static std::vector<RegionDef> regionIdRegionsBefore;
            static std::string regionIdTriggersBefore;
            static std::vector<BgmZoneDef> regionIdBgmBefore;
            char idB[64]{}; std::strncpy(idB, r.id.c_str(), sizeof(idB) - 1);
            if (ImGui::InputText("区域ID", idB, sizeof(idB))) { r.id = idB; st.projectDirty = true; }
            if (ImGui::IsItemActivated()) {
                regionIdEditOld = r.id;
                regionIdRegionsBefore = regs;
                regionIdTriggersBefore = st.project.triggers.toJson();
                regionIdBgmBefore = st.project.bgmZones;
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                bool empty = r.id.empty();
                bool dup = false;
                for (int k = 0; k < static_cast<int>(regs.size()); ++k) {
                    if (k != ri && regs[static_cast<std::size_t>(k)].id == r.id) { dup = true; break; }
                }
                if (empty || dup) {
                    r.id = regionIdEditOld;
                    st.statusBanner = empty ? "区域 ID 不能为空，已恢复原值" : "区域 ID 重复，已恢复原值: " + r.id;
                    st.projectDirty = true;
                } else if (r.id != regionIdEditOld) {
                    const std::string oldId = regionIdEditOld;
                    const std::string newId = r.id;
                    RenameRegionReferences(st, oldId, newId);
                    auto afterRegions = regs;
                    auto beforeRegions = regionIdRegionsBefore;
                    auto beforeBgm = regionIdBgmBefore;
                    auto afterBgm = st.project.bgmZones;
                    std::string beforeTriggers = regionIdTriggersBefore;
                    std::string afterTriggers = st.project.triggers.toJson();
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "重命名区域 " + oldId + " -> " + newId,
                        [&st, ri, afterRegions, afterTriggers, afterBgm]() {
                            st.project.terrain.regions() = afterRegions;
                            st.project.triggers.fromJson(afterTriggers);
                            st.project.bgmZones = afterBgm;
                            st.editingExprSlot = nullptr;
                            st.recompileEcaPreview();
                            st.selectedRegionIdx = ri;
                            st.selectedRegions.clear(); st.selectedRegions.insert(ri);
                            st.projectDirty = true;
                        },
                        [&st, ri, beforeRegions, beforeTriggers, beforeBgm]() {
                            st.project.terrain.regions() = beforeRegions;
                            st.project.triggers.fromJson(beforeTriggers);
                            st.project.bgmZones = beforeBgm;
                            st.editingExprSlot = nullptr;
                            st.recompileEcaPreview();
                            st.selectedRegionIdx = ri;
                            st.selectedRegions.clear(); st.selectedRegions.insert(ri);
                            st.projectDirty = true;
                        }
                    ));
                    st.projectDirty = true;
                }
            }
            char nmB[64]{}; std::strncpy(nmB, r.name.c_str(), sizeof(nmB) - 1);
            if (ImGui::InputText("区域名称", nmB, sizeof(nmB))) { r.name = nmB; st.projectDirty = true; } trackReg();
            ImGui::DragFloat2("最小角 (X,Y)", &r.bounds.minX, 0.25f); trackReg();
            ImGui::DragFloat2("最大角 (X,Y)", &r.bounds.maxX, 0.25f);
            if (r.bounds.maxX < r.bounds.minX + 0.5f) r.bounds.maxX = r.bounds.minX + 0.5f;
            if (r.bounds.maxY < r.bounds.minY + 0.5f) r.bounds.maxY = r.bounds.minY + 0.5f;
            trackReg();
            ImGui::ColorEdit4("区域颜色", &r.color.r); trackReg();
            static const char* kRegionWeather[] = {"跟随地图", "晴朗", "降雨", "降雪", "浓雾"};
            int weatherIdx = std::clamp(r.weather + 1, 0, 4);
            ImGui::SetNextItemWidth(140);
            if (ImGui::Combo("区域天气", &weatherIdx, kRegionWeather, 5)) {
                r.weather = weatherIdx - 1;
                st.projectDirty = true;
            } trackReg();
            char ambB[128]{}; std::strncpy(ambB, r.ambientSound.c_str(), sizeof(ambB) - 1);
            {
                std::vector<std::string> ambCands;
                ambCands.push_back("");
                for (const auto* srec : st.project.objectDb.listByKind("sound")) {
                    if (!srec) continue;
                    auto cv = st.project.objectDb.resolveField(srec->id, "clip_id");
                    if (auto* cs = std::get_if<std::string>(&cv); cs && !cs->empty()) ambCands.push_back(*cs);
                }
                std::string cur = r.ambientSound;
                if (DrawRefCombo(st, "环境音##regamb", cur, ambCands, 220.0f, "(无环境音)")) {
                    r.ambientSound = cur;
                    st.projectDirty = true;
                }
                trackReg();
            }
            static const char* kRegionReverb[] = {"无混响", "洞穴", "森林", "大厅"};
            int reverbIdx = std::clamp(r.reverb, 0, 3);
            ImGui::SetNextItemWidth(140);
            if (ImGui::Combo("区域声学", &reverbIdx, kRegionReverb, 4)) {
                r.reverb = reverbIdx;
                st.projectDirty = true;
            } trackReg();
            ImGui::SetNextItemWidth(180);
            if (ImGui::SliderFloat("混响湿度", &r.reverbWet, -1.0f, 2.0f, r.reverbWet < 0.0f ? "预设" : "%.2f")) st.projectDirty = true;
            trackReg();
            ImGui::SetNextItemWidth(180);
            if (ImGui::SliderFloat("混响尾巴", &r.reverbDecay, -1.0f, 1.8f, r.reverbDecay < 0.0f ? "预设" : "%.2f")) st.projectDirty = true;
            trackReg();
            if (ImGui::SmallButton("重置声学微调")) {
                flushRegPending();
                auto before = regs;
                r.reverbWet = -1.0f; r.reverbDecay = -1.0f;
                auto after = regs;
                st.projectDirty = true;
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "重置区域声学微调 " + r.id,
                    [&st, after]() { st.project.terrain.regions() = after; st.projectDirty = true; },
                    [&st, before]() { st.project.terrain.regions() = before; st.projectDirty = true; }
                ));
            }
            if (ImGui::SmallButton("定位区域")) st.focusCameraOnWorld(r.bounds.center(), 18.0f);
            ImGui::SameLine();
            if (ImGui::SmallButton("删除区域")) {
                flushRegPending();
                auto before = regs;
                auto after = before;
                after.erase(after.begin() + ri);
                st.regionPropEditItem = 0;
                st.regionPropEditActive = false;
                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                    "删除区域 " + r.id,
                    [&st, after]() { st.project.terrain.regions() = after; st.selectedRegionIdx = -1; st.selectedRegions.clear(); st.projectDirty = true; },
                    [&st, before]() { st.project.terrain.regions() = before; st.projectDirty = true; }
                ));
            }
        }
    }

    // 9. Independent Camera Preset Manager (Save / Overwrite / TransitionSec / Hotkey Alt+1..9 / Undoable Delete)
    if (ImGui::CollapsingHeader(std::format("镜头预设管理器 ({})", st.project.terrain.cameraPresets().size()).c_str())) {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##CamNameMgr", st.newCamNameBuf, sizeof(st.newCamNameBuf));
        ImGui::Checkbox("视口拾取镜头", &st.cameraPickMode);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("镜头预设工具下默认即可点击拾取（勾选此项可在选择工具下也点选镜头标记）");
        ImGui::SameLine();
        ImGui::TextDisabled("已选 %zu 个", st.selectedCameras.size());
        if (ImGui::Button("+ 保存当前视角为新预设", ImVec2(-1, 0))) {
            auto before = st.project.terrain.cameraPresets();
            auto after = before;
            CameraPreset cp;
            // Unique preset id: size()+1 repeats after a preset is deleted and breaks trigger references.
            for (int suffix = static_cast<int>(after.size()) + 1;; ++suffix) {
                std::string candidate = "cam_" + std::to_string(suffix);
                bool taken = false;
                for (const auto& existing : after) {
                    if (existing.id == candidate) { taken = true; break; }
                }
                if (!taken) { cp.id = candidate; break; }
            }
            cp.name = st.newCamNameBuf;
            cp.target = st.camera.target;
            cp.distance = st.camera.distance;
            cp.yaw = st.camera.yawRad;
            cp.pitch = st.camera.pitchRad;
            cp.transitionSec = 0.6f;
            cp.fovDeg = std::clamp(st.camera.fovRad * 180.0f / 3.14159265358979323846f, 20.0f, 100.0f);
            cp.rollDeg = std::clamp(st.camera.rollRad * 180.0f / 3.14159265358979323846f, -45.0f, 45.0f);
            cp.nearZ = std::clamp(st.camera.nearZ, 0.05f, 5.0f);
            cp.farZ = std::max(cp.nearZ + 10.0f, std::clamp(st.camera.farZ, 50.0f, 2000.0f));
            after.push_back(std::move(cp));
            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                "新增镜头预设",
                [&st, after]() { st.project.terrain.cameraPresets() = after; st.selectedCameraIdx = static_cast<int>(after.size()) - 1; st.selectedCameras.clear(); if (st.selectedCameraIdx >= 0) st.selectedCameras.insert(st.selectedCameraIdx); st.projectDirty = true; },
                [&st, before]() { st.project.terrain.cameraPresets() = before; st.selectedCameraIdx = -1; st.selectedCameras.clear(); st.projectDirty = true; }
            ));
        }
        auto& cams = st.project.terrain.cameraPresets();
        const std::vector<CameraPreset> camsFrameBefore = cams;
        for (int ci = 0; ci < static_cast<int>(cams.size()); ++ci) {
            auto& cp = cams[static_cast<std::size_t>(ci)];
            ImGui::PushID(9000 + ci);
            ImGuiTreeNodeFlags camFlags = ImGuiTreeNodeFlags_OpenOnArrow;
            if (st.selectedCameras.contains(ci)) camFlags |= ImGuiTreeNodeFlags_Selected;
            const bool camOpen = ImGui::TreeNodeEx(std::format("{} {}", cp.name, cp.hotkeySlot > 0 ? std::format("[Alt+{}]", cp.hotkeySlot) : "").c_str(), camFlags);
            if (ImGui::IsItemClicked()) {
                const bool additive = ImGui::GetIO().KeyShift || ImGui::GetIO().KeyCtrl;
                if (additive) {
                    if (st.selectedCameras.contains(ci)) st.selectedCameras.erase(ci);
                    else st.selectedCameras.insert(ci);
                    st.selectedCameraIdx = st.selectedCameras.empty() ? -1 : *st.selectedCameras.begin();
                } else {
                    st.selectedCameras.clear();
                    st.selectedCameras.insert(ci);
                    st.selectedCameraIdx = ci;
                }
            }
            if (camOpen) {
                auto commitCamEdit = [&](int idx, const CameraPreset& before, const CameraPreset& after) {
                    if (before.name == after.name && before.target.x == after.target.x && before.target.y == after.target.y &&
                        before.target.z == after.target.z && before.distance == after.distance && before.yaw == after.yaw &&
                        before.pitch == after.pitch && before.transitionSec == after.transitionSec && before.fovDeg == after.fovDeg &&
                        before.rollDeg == after.rollDeg && before.nearZ == after.nearZ && before.farZ == after.farZ &&
                        before.hotkeySlot == after.hotkeySlot) {
                        return;
                    }
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "修改镜头预设 " + after.name,
                        [&st, idx, after]() { if (idx < static_cast<int>(st.project.terrain.cameraPresets().size())) st.project.terrain.cameraPresets()[static_cast<std::size_t>(idx)] = after; st.projectDirty = true; },
                        [&st, idx, before]() { if (idx < static_cast<int>(st.project.terrain.cameraPresets().size())) st.project.terrain.cameraPresets()[static_cast<std::size_t>(idx)] = before; st.projectDirty = true; }
                    ));
                    st.projectDirty = true;
                };
                // Pending edit on another preset (selection switched mid-gesture): commit it first.
                if (st.camPresetEditItem != 0 && st.camPresetEditIdx != ci) {
                    int prevIdx = st.camPresetEditIdx;
                    CameraPreset prevBefore = st.camPresetEditBefore;
                    st.camPresetEditItem = 0;
                    st.camPresetEditActive = false;
                    if (prevIdx >= 0 && prevIdx < static_cast<int>(camsFrameBefore.size())) {
                        commitCamEdit(prevIdx, prevBefore, camsFrameBefore[static_cast<std::size_t>(prevIdx)]);
                    }
                }
                char cn[64]{}; std::strncpy(cn, cp.name.c_str(), sizeof(cn) - 1);
                const CameraPreset camFrameBefore = cp;
                auto trackCam = [&]() {
                    if (ImGui::IsItemEdited()) st.projectDirty = true;
                    const ImGuiID iid = ImGui::GetItemID();
                    if (ImGui::IsItemActivated()) {
                        if (st.camPresetEditItem != 0 && st.camPresetEditItem != iid) {
                            int prevIdx = st.camPresetEditIdx;
                            CameraPreset prevBefore = st.camPresetEditBefore;
                            if (prevIdx == ci) commitCamEdit(ci, prevBefore, camFrameBefore);
                            else if (prevIdx >= 0 && prevIdx < static_cast<int>(camsFrameBefore.size()))
                                commitCamEdit(prevIdx, prevBefore, camsFrameBefore[static_cast<std::size_t>(prevIdx)]);
                        }
                        st.camPresetEditItem = iid;
                        st.camPresetEditIdx = ci;
                        st.camPresetEditBefore = camFrameBefore;
                        st.camPresetEditActive = true;
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit() && st.camPresetEditItem == iid) {
                        commitCamEdit(ci, st.camPresetEditBefore, cp);
                        st.camPresetEditItem = 0;
                        st.camPresetEditActive = false;
                    }
                };
                if (ImGui::InputText("名称##cn", cn, sizeof(cn))) { cp.name = cn; st.projectDirty = true; } trackCam();
                ImGui::SliderFloat("过渡时长(s)", &cp.transitionSec, 0.0f, 3.0f, "%.2fs"); trackCam();
                ImGui::SliderFloat("视场角 FOV(°)", &cp.fovDeg, 20.0f, 100.0f, "%.1f°"); trackCam();
                ImGui::SliderFloat("滚转 Roll(°)", &cp.rollDeg, -45.0f, 45.0f, "%.1f°"); trackCam();
                ImGui::InputFloat("近裁剪面", &cp.nearZ, 0.05f, 1.0f, "%.2f");
                cp.nearZ = std::clamp(cp.nearZ, 0.05f, 5.0f);
                trackCam();
                ImGui::InputFloat("远裁剪面", &cp.farZ, 10.0f, 50.0f, "%.0f");
                cp.farZ = std::max(cp.nearZ + 10.0f, std::clamp(cp.farZ, 50.0f, 2000.0f));
                trackCam();
                {
                    const int hotkeyBeforeEdit = cp.hotkeySlot;
                    ImGui::SliderInt("热键 Alt+1..9", &cp.hotkeySlot, 0, 9, cp.hotkeySlot == 0 ? "无" : "Alt+%d");
                    if (cp.hotkeySlot != hotkeyBeforeEdit && cp.hotkeySlot > 0) {
                        bool duplicate = false;
                        std::string owner;
                        for (int cj = 0; cj < static_cast<int>(cams.size()); ++cj) {
                            if (cj != ci && cams[static_cast<std::size_t>(cj)].hotkeySlot == cp.hotkeySlot) {
                                duplicate = true;
                                owner = cams[static_cast<std::size_t>(cj)].name;
                                break;
                            }
                        }
                        if (duplicate) {
                            const int requestedSlot = cp.hotkeySlot;
                            cp.hotkeySlot = hotkeyBeforeEdit;
                            st.statusBanner = std::format("热键 Alt+{} 已被预设「{}」占用，未修改", requestedSlot, owner);
                        }
                    }
                    trackCam();
                }
                ImGui::DragFloat3("目标点 XYZ##camtarget", &cp.target.x, 0.25f); trackCam();
                ImGui::DragFloat("距离##camdist", &cp.distance, 0.25f, 2.0f, 200.0f, "%.1f"); trackCam();
                ImGui::DragFloat("偏航(rad)##camyaw", &cp.yaw, 0.02f, -3.1416f, 3.1416f, "%.2f"); trackCam();
                ImGui::DragFloat("俯仰(rad)##campitch", &cp.pitch, 0.02f, 0.05f, 1.55f, "%.2f"); trackCam();
                const int camRefs = CountTriggerLiteralReferences(st.project.triggers, cp.id);
                ImGui::TextDisabled("触发器参数引用: %d 处", camRefs);
                if (camRefs > 0) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("定位引用##camrefs")) {
                        std::strncpy(st.trigSearchBuf, cp.id.c_str(), sizeof(st.trigSearchBuf) - 1);
                        ImGui::SetWindowFocus(kWinTrigger);
                    }
                }
                if (ImGui::SmallButton("平滑跳转")) st.smoothJumpToCamera(cp);
                ImGui::SameLine();
                if (ImGui::SmallButton("覆盖更新")) {
                    if (st.camPresetEditItem != 0) {
                        commitCamEdit(ci, st.camPresetEditBefore, cp);
                        st.camPresetEditItem = 0;
                        st.camPresetEditActive = false;
                    }
                    auto before = cams;
                    auto after = before;
                    after[static_cast<std::size_t>(ci)].target = st.camera.target;
                    after[static_cast<std::size_t>(ci)].distance = st.camera.distance;
                    after[static_cast<std::size_t>(ci)].yaw = st.camera.yawRad;
                    after[static_cast<std::size_t>(ci)].pitch = st.camera.pitchRad;
                    after[static_cast<std::size_t>(ci)].fovDeg = std::clamp(st.camera.fovRad * 180.0f / 3.14159265358979323846f, 20.0f, 100.0f);
                    after[static_cast<std::size_t>(ci)].rollDeg = std::clamp(st.camera.rollRad * 180.0f / 3.14159265358979323846f, -45.0f, 45.0f);
                    after[static_cast<std::size_t>(ci)].nearZ = std::clamp(st.camera.nearZ, 0.05f, 5.0f);
                    after[static_cast<std::size_t>(ci)].farZ = std::max(after[static_cast<std::size_t>(ci)].nearZ + 10.0f, std::clamp(st.camera.farZ, 50.0f, 2000.0f));
                    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                        "覆盖更新镜头预设 " + cp.name,
                        [&st, after]() { st.project.terrain.cameraPresets() = after; st.projectDirty = true; },
                        [&st, before]() { st.project.terrain.cameraPresets() = before; st.projectDirty = true; }
                    ));
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("删除")) {
                    if (st.camPresetEditItem != 0) {
                        commitCamEdit(ci, st.camPresetEditBefore, cp);
                        st.camPresetEditItem = 0;
                        st.camPresetEditActive = false;
                    }
                    auto before = cams;
                    auto after = before;
                    after.erase(after.begin() + ci);
                    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                        "删除镜头预设 " + cp.name,
                        [&st, after]() { st.project.terrain.cameraPresets() = after; st.selectedCameraIdx = -1; st.selectedCameras.clear(); st.projectDirty = true; },
                        [&st, before]() { st.project.terrain.cameraPresets() = before; st.projectDirty = true; }
                    ));
                    ImGui::TreePop();
                    ImGui::PopID();
                    break;
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
    }

    // 9.5 Player Slots / Start Locations / Teams (Warcraft Player & Force properties)
    {
        std::vector<PlayerSlotDef> slots = st.project.effectivePlayerSlots();
        if (ImGui::CollapsingHeader(std::format("玩家与势力 ({} 个槽位)", slots.size()).c_str())) {
            ImGui::TextDisabled("左键点选玩家行 → 用 H 出生点工具在视口点地；或点“取镜头中心”");
            const auto beforeSlots = slots;
            bool slotsChanged = false;
            auto commitSlots = [&](const char* label) {
                auto after = slots;
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    label,
                    [&st, after]() { st.project.playerSlots = after; st.projectDirty = true; },
                    [&st, beforeSlots]() { st.project.playerSlots = beforeSlots; st.projectDirty = true; }
                ));
                st.project.playerSlots = after;
                st.projectDirty = true;
            };
            auto hexToColor = [](const std::string& hex, float out[3]) {
                unsigned long v = 0;
                try { v = std::stoul(hex, nullptr, 16); } catch (...) { v = 0xFF3B30; }
                out[0] = static_cast<float>((v >> 16) & 0xFF) / 255.0f;
                out[1] = static_cast<float>((v >> 8) & 0xFF) / 255.0f;
                out[2] = static_cast<float>(v & 0xFF) / 255.0f;
            };
            auto colorToHex = [](const float c[3]) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "%02X%02X%02X",
                              static_cast<int>(std::clamp(c[0], 0.0f, 1.0f) * 255.0f + 0.5f),
                              static_cast<int>(std::clamp(c[1], 0.0f, 1.0f) * 255.0f + 0.5f),
                              static_cast<int>(std::clamp(c[2], 0.0f, 1.0f) * 255.0f + 0.5f));
                return std::string(buf);
            };
            for (int i = 0; i < static_cast<int>(slots.size()); ++i) {
                auto& ps = slots[static_cast<std::size_t>(i)];
                float rgb[3];
                hexToColor(ps.colorHex, rgb);
                ImGui::PushID(11000 + i);
                ImGui::ColorButton("##pcol", ImVec4(rgb[0], rgb[1], rgb[2], 1.0f), ImGuiColorEditFlags_NoTooltip, ImVec2(14, 14));
                ImGui::SameLine();
                const bool sel = (st.selectedPlayerSlot == i);
                std::string row = std::format("P{}  {}   队伍{}   {}{}{}", ps.id, ps.name, ps.team,
                                              ps.race, ps.computer ? "   [电脑]" : "",
                                              ps.active ? "" : "   [未启用]");
                if (ImGui::Selectable(row.c_str(), sel)) st.selectedPlayerSlot = i;
                ImGui::PopID();
            }
            if (ImGui::SmallButton("+ 新增玩家槽")) {
                PlayerSlotDef ps;
                ps.id = static_cast<int>(slots.size()) + 1;
                ps.name = "玩家 " + std::to_string(ps.id);
                ps.team = std::min(std::max(1, st.project.teamCount), 1 + (ps.id - 1) % 2);
                const float w = st.project.terrain.worldWidth(), h = st.project.terrain.worldHeight();
                ps.startPos = {w * (0.2f + 0.1f * (ps.id % 4)), h * (0.8f - 0.1f * (ps.id % 3))};
                slots.push_back(ps);
                commitSlots("新增玩家槽位");
                st.selectedPlayerSlot = static_cast<int>(slots.size()) - 1;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("删除当前槽") && slots.size() > 1 &&
                st.selectedPlayerSlot >= 0 && st.selectedPlayerSlot < static_cast<int>(slots.size())) {
                slots.erase(slots.begin() + st.selectedPlayerSlot);
                for (int i = 0; i < static_cast<int>(slots.size()); ++i) slots[static_cast<std::size_t>(i)].id = i + 1;
                commitSlots("删除玩家槽位");
                st.selectedPlayerSlot = std::max(0, std::min(st.selectedPlayerSlot, static_cast<int>(slots.size()) - 1));
            }
            if (!slots.empty()) {
                st.selectedPlayerSlot = std::clamp(st.selectedPlayerSlot, 0, static_cast<int>(slots.size()) - 1);
                auto& ps = slots[static_cast<std::size_t>(st.selectedPlayerSlot)];
                ImGui::Separator();
                ImGui::TextColored({1.0f, 0.85f, 0.35f, 1.0f}, "P%d 属性", ps.id);
                char nameBuf[64]{};
                std::strncpy(nameBuf, ps.name.c_str(), sizeof(nameBuf) - 1);
                if (ImGui::InputText("名称", nameBuf, sizeof(nameBuf))) { ps.name = nameBuf; slotsChanged = true; }
                if (ImGui::IsItemDeactivatedAfterEdit()) commitSlots("修改玩家名称");
                float rgb[3];
                hexToColor(ps.colorHex, rgb);
                if (ImGui::ColorEdit3("颜色", rgb, ImGuiColorEditFlags_NoInputs)) {
                    ps.colorHex = colorToHex(rgb);
                    slotsChanged = true;
                }
                if (ImGui::IsItemDeactivatedAfterEdit()) commitSlots("修改玩家颜色");
                static const char* kRaces[] = {"human", "orc", "undead", "nightelf", "random"};
                static const char* kRaceZh[] = {"人类", "兽人", "亡灵", "暗夜精灵", "随机"};
                int raceIdx = 0;
                for (int i = 0; i < 5; ++i) if (ps.race == kRaces[i]) raceIdx = i;
                ImGui::SetNextItemWidth(140);
                if (ImGui::Combo("种族", &raceIdx, kRaceZh, 5)) {
                    ps.race = kRaces[raceIdx];
                    commitSlots("修改玩家种族");
                }
                int team = ps.team;
                ImGui::SetNextItemWidth(140);
                if (ImGui::SliderInt("队伍", &team, 1, std::max(1, st.project.teamCount))) {
                    ps.team = team;
                }
                if (ImGui::IsItemDeactivatedAfterEdit()) commitSlots("修改玩家队伍");
                int handicap = ps.handicapPct;
                ImGui::SetNextItemWidth(140);
                if (ImGui::SliderInt("难度 %", &handicap, 50, 100)) ps.handicapPct = handicap;
                if (ImGui::IsItemDeactivatedAfterEdit()) commitSlots("修改玩家难度");
                if (ImGui::Checkbox("电脑玩家", &ps.computer)) commitSlots("切换电脑玩家");
                ImGui::SameLine();
                if (ImGui::Checkbox("启用", &ps.active)) commitSlots("切换玩家启用");
                float sp[2] = {ps.startPos.x, ps.startPos.y};
                ImGui::SetNextItemWidth(200);
                if (ImGui::DragFloat2("出生点 X/Y", sp, 0.25f, 0.0f, std::max(st.project.terrain.worldWidth(), st.project.terrain.worldHeight()))) {
                    ps.startPos = {sp[0], sp[1]};
                }
                if (ImGui::IsItemDeactivatedAfterEdit()) commitSlots("修改出生点坐标");
                if (ImGui::SmallButton("取镜头中心")) {
                    ps.startPos = {st.camera.target.x, st.camera.target.z};
                    commitSlots("出生点取镜头中心");
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("定位出生点")) st.focusCameraOnWorld(ps.startPos, 16.0f);
                ImGui::SameLine();
                if (ImGui::SmallButton("在视口点选(H)")) st.activeTool = ViewportTool::PlaceStartLocation;
                if (slotsChanged && !ImGui::IsAnyItemActive()) {
                    st.project.playerSlots = slots;
                    st.projectDirty = true;
                }
            }

            // Fine-grained Alliance Matrix (Ally/Enemy/Neutral + Shared Vision / Exp & Gold)
            ImGui::Separator();
            if (ImGui::TreeNode("细粒度外交矩阵 (同盟 / 共享视野 / 共享经验金币)")) {
                struct AllianceSnap {
                    bool enabled = false;
                    AllianceMatrix mat;
                };
                auto commitAlliance = [&](const char* label, const AllianceSnap& before, const AllianceSnap& after) {
                    st.project.hasCustomAlliances = after.enabled;
                    st.project.alliances = after.mat;
                    st.projectDirty = true;
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        label,
                        [&st, after]() { st.project.hasCustomAlliances = after.enabled; st.project.alliances = after.mat; st.projectDirty = true; },
                        [&st, before]() { st.project.hasCustomAlliances = before.enabled; st.project.alliances = before.mat; st.projectDirty = true; }
                    ));
                };
                AllianceSnap beforeSnap{st.project.hasCustomAlliances, st.project.alliances};
                bool customOn = st.project.hasCustomAlliances;
                if (ImGui::Checkbox("启用自定义外交矩阵##allyen", &customOn)) {
                    AllianceSnap afterSnap = beforeSnap;
                    afterSnap.enabled = customOn;
                    commitAlliance("切换自定义外交矩阵", beforeSnap, afterSnap);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("按队伍生成##allyteam")) {
                    AllianceSnap afterSnap{true, AllianceMatrix{}};
                    afterSnap.mat.resetDefault();
                    for (const auto& sa : slots) {
                        for (const auto& sb : slots) {
                            if (sa.id == sb.id || sa.id < 1 || sa.id >= 7 || sb.id < 1 || sb.id >= 7) continue;
                            bool sameTeam = (sa.team == sb.team);
                            afterSnap.mat.setRelation(sa.id, sb.id,
                                sameTeam ? AllianceState::Ally : AllianceState::Enemy,
                                false, sameTeam, sameTeam);
                        }
                    }
                    commitAlliance("按队伍初始化外交矩阵", beforeSnap, afterSnap);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("重置默认##allyrst")) {
                    AllianceSnap afterSnap{false, AllianceMatrix{}};
                    afterSnap.mat.resetDefault();
                    commitAlliance("重置默认外交矩阵", beforeSnap, afterSnap);
                }
                if (!st.project.hasCustomAlliances) {
                    ImGui::TextDisabled("未启用时运行时将按玩家队伍编号自动推导同盟关系。");
                } else {
                    std::vector<int> pids;
                    pids.push_back(0);
                    for (const auto& s : slots) {
                        if (s.id >= 1 && s.id <= 12 && s.active) pids.push_back(s.id);
                    }
                    pids.push_back(7);
                    auto pidLabel = [](int p) -> const char* {
                        switch (p) {
                            case 0: return "中立";
                            case 1: return "P1";
                            case 2: return "P2";
                            case 3: return "P3";
                            case 4: return "P4";
                            case 5: return "P5";
                            case 6: return "P6";
                            case 7: return "野怪";
                            case 8: return "P8";
                            case 9: return "P9";
                            case 10: return "P10";
                            case 11: return "P11";
                            case 12: return "P12";
                            default: return "?";
                        }
                    };
                    static const char* kRelShort[] = {"友", "敌", "中友", "中敌"};
                    static const ImVec4 kRelCol[] = {
                        {0.25f, 0.85f, 0.40f, 1.0f},
                        {0.92f, 0.30f, 0.28f, 1.0f},
                        {0.70f, 0.78f, 0.85f, 1.0f},
                        {0.95f, 0.65f, 0.25f, 1.0f}
                    };
                    ImGui::TextDisabled("点击格子循环切换关系(友/敌/中友/中敌)；右键切换共享视野，Shift+点击切换共享经验金币");
                    if (ImGui::BeginTable("##ally_tbl", static_cast<int>(pids.size()) + 1,
                                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
                        ImGui::TableSetupColumn("A \\ B");
                        for (int b : pids) ImGui::TableSetupColumn(pidLabel(b));
                        ImGui::TableHeadersRow();
                        for (int a : pids) {
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            ImGui::TextUnformatted(pidLabel(a));
                            for (int ci = 0; ci < static_cast<int>(pids.size()); ++ci) {
                                int b = pids[static_cast<std::size_t>(ci)];
                                ImGui::TableSetColumnIndex(ci + 1);
                                if (a == b) {
                                    ImGui::TextDisabled("-");
                                    continue;
                                }
                                ImGui::PushID(a * 16 + b);
                                auto state = st.project.alliances.rel[a][b];
                                int si = std::clamp(static_cast<int>(state), 0, 3);
                                bool vis = st.project.alliances.sharedVision[a][b];
                                bool exp = st.project.alliances.sharedExpGold[a][b];
                                std::string cell = kRelShort[si];
                                if (vis) cell += "+视";
                                if (exp) cell += "+经";
                                ImGui::PushStyleColor(ImGuiCol_Text, kRelCol[si]);
                                if (ImGui::SmallButton(cell.c_str())) {
                                    AllianceSnap afterSnap = beforeSnap;
                                    if (ImGui::GetIO().KeyShift) {
                                        afterSnap.mat.sharedExpGold[a][b] = !exp;
                                        afterSnap.mat.sharedExpGold[b][a] = afterSnap.mat.sharedExpGold[a][b];
                                        commitAlliance("切换共享经验金币", beforeSnap, afterSnap);
                                    } else {
                                        AllianceState nextSt = static_cast<AllianceState>((si + 1) % 4);
                                        afterSnap.mat.setRelation(a, b, nextSt, true,
                                                                  nextSt == AllianceState::Ally ? vis : false,
                                                                  nextSt == AllianceState::Ally ? exp : false);
                                        commitAlliance("修改外交关系", beforeSnap, afterSnap);
                                    }
                                }
                                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                                    AllianceSnap afterSnap = beforeSnap;
                                    afterSnap.mat.sharedVision[a][b] = !vis;
                                    afterSnap.mat.sharedVision[b][a] = afterSnap.mat.sharedVision[a][b];
                                    commitAlliance("切换共享视野", beforeSnap, afterSnap);
                                }
                                ImGui::PopStyleColor();
                                if (ImGui::IsItemHovered()) {
                                    ImGui::SetTooltip("%s -> %s: %s\n共享视野: %s (右键切换)\n共享经验金币: %s (Shift+左键切换)",
                                                      pidLabel(a), pidLabel(b), kRelShort[si],
                                                      vis ? "是" : "否", exp ? "是" : "否");
                                }
                                ImGui::PopID();
                            }
                        }
                        ImGui::EndTable();
                    }
                }
                ImGui::TreePop();
            }
        }
    }

    // 9.6 Hero Hall class cards (name / role / resource / armor / description / accent color)
    {
        std::vector<HeroClassCardDef> cards = st.project.heroClassCards.empty()
                                                  ? DefaultHeroClassCards()
                                                  : st.project.heroClassCards;
        if (ImGui::CollapsingHeader(std::format("英雄职业卡片 ({} 个职业)", cards.size()).c_str())) {
            const auto beforeCards = cards;
            bool cardsChanged = false;
            auto commitCards = [&](const char* label) {
                auto after = cards;
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    label,
                    [&st, after]() { st.project.heroClassCards = after; st.projectDirty = true; },
                    [&st, beforeCards]() { st.project.heroClassCards = beforeCards; st.projectDirty = true; }
                ));
                st.project.heroClassCards = after;
                st.projectDirty = true;
            };
            auto hexToRgb = [](const std::string& hex, float out[3]) {
                unsigned long v = 0;
                try { v = std::stoul(hex, nullptr, 16); } catch (...) { v = 0x40C7FF; }
                out[0] = static_cast<float>((v >> 16) & 0xFF) / 255.0f;
                out[1] = static_cast<float>((v >> 8) & 0xFF) / 255.0f;
                out[2] = static_cast<float>(v & 0xFF) / 255.0f;
            };
            auto rgbToHex = [](const float c[3]) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "%02X%02X%02X",
                              static_cast<int>(std::clamp(c[0], 0.0f, 1.0f) * 255.0f + 0.5f),
                              static_cast<int>(std::clamp(c[1], 0.0f, 1.0f) * 255.0f + 0.5f),
                              static_cast<int>(std::clamp(c[2], 0.0f, 1.0f) * 255.0f + 0.5f));
                return std::string(buf);
            };
            if (ImGui::SmallButton("重置为内置 9 职业")) {
                cards = DefaultHeroClassCards();
                commitCards("重置英雄职业卡片");
            }
            ImGui::SameLine();
            ImGui::TextDisabled("主英雄/辅助英雄大厅卡片：名称、定位、护甲、资源、描述与主题色");
            static const char* kClassKeys[9] = {"mage", "priest", "warrior", "rogue", "warlock",
                                                "paladin", "druid", "shaman", "hunter"};
            static const char* kClassKeysZh[9] = {"法师", "牧师", "战士", "盗贼", "术士",
                                                  "圣骑士", "德鲁伊", "萨满", "猎人"};
            for (int i = 0; i < static_cast<int>(cards.size()); ++i) {
                auto& c = cards[static_cast<std::size_t>(i)];
                ImGui::PushID(12000 + i);
                float rgb[3];
                hexToRgb(c.colorHex, rgb);
                ImGui::ColorButton("##ccol", ImVec4(rgb[0], rgb[1], rgb[2], 1.0f),
                                   ImGuiColorEditFlags_NoTooltip, ImVec2(14, 14));
                ImGui::SameLine();
                if (ImGui::TreeNode(std::format("{} [{}] — {}", c.nameZh, c.id, c.roleTag).c_str())) {
                    int clsIdx = 0;
                    for (int k = 0; k < 9; ++k) if (c.id == kClassKeys[k]) clsIdx = k;
                    ImGui::SetNextItemWidth(160);
                    if (ImGui::Combo("职业", &clsIdx, kClassKeysZh, 9)) {
                        c.id = kClassKeys[clsIdx];
                        commitCards("修改英雄职业");
                    }
                    char buf[256]{};
                    std::strncpy(buf, c.nameZh.c_str(), sizeof(buf) - 1);
                    if (ImGui::InputText("名称", buf, sizeof(buf))) { c.nameZh = buf; cardsChanged = true; }
                    if (ImGui::IsItemDeactivatedAfterEdit()) commitCards("修改职业卡片名称");
                    std::strncpy(buf, c.roleTag.c_str(), sizeof(buf) - 1);
                    if (ImGui::InputText("定位", buf, sizeof(buf))) { c.roleTag = buf; cardsChanged = true; }
                    if (ImGui::IsItemDeactivatedAfterEdit()) commitCards("修改职业卡片定位");
                    std::strncpy(buf, c.resourceTag.c_str(), sizeof(buf) - 1);
                    if (ImGui::InputText("资源", buf, sizeof(buf))) { c.resourceTag = buf; cardsChanged = true; }
                    if (ImGui::IsItemDeactivatedAfterEdit()) commitCards("修改职业卡片资源");
                    std::strncpy(buf, c.armorTag.c_str(), sizeof(buf) - 1);
                    if (ImGui::InputText("护甲", buf, sizeof(buf))) { c.armorTag = buf; cardsChanged = true; }
                    if (ImGui::IsItemDeactivatedAfterEdit()) commitCards("修改职业卡片护甲");
                    std::strncpy(buf, c.modelKind.c_str(), sizeof(buf) - 1);
                    if (ImGui::InputText("模型键 (model_kind)", buf, sizeof(buf))) { c.modelKind = buf; cardsChanged = true; }
                    if (ImGui::IsItemDeactivatedAfterEdit()) commitCards("修改职业卡片模型键");
                    std::strncpy(buf, c.desc.c_str(), sizeof(buf) - 1);
                    if (ImGui::InputTextMultiline("描述", buf, sizeof(buf), ImVec2(420, 48))) { c.desc = buf; cardsChanged = true; }
                    if (ImGui::IsItemDeactivatedAfterEdit()) commitCards("修改职业卡片描述");
                    float rgbEdit[3];
                    hexToRgb(c.colorHex, rgbEdit);
                    if (ImGui::ColorEdit3("主题色", rgbEdit, ImGuiColorEditFlags_NoInputs)) {
                        c.colorHex = rgbToHex(rgbEdit);
                        cardsChanged = true;
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit()) commitCards("修改职业卡片主题色");
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            if (cardsChanged && !ImGui::IsAnyItemActive()) {
                st.project.heroClassCards = cards;
                st.projectDirty = true;
            }
        }
    }

    // 9.7 Hero class starting kits (abilities / gear / enchants / school resists)
    {
        std::vector<HeroClassKitDef> kits = st.project.heroClassKits.empty()
                                                ? DefaultHeroClassKits()
                                                : st.project.heroClassKits;
        if (ImGui::CollapsingHeader(std::format("职业初始技能与装备 ({} 个职业)", kits.size()).c_str())) {
            const auto beforeKits = kits;
            bool kitsChanged = false;
            auto commitKits = [&](const char* label) {
                auto after = kits;
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    label,
                    [&st, after]() { st.project.heroClassKits = after; st.projectDirty = true; },
                    [&st, beforeKits]() { st.project.heroClassKits = beforeKits; st.projectDirty = true; }
                ));
                st.project.heroClassKits = after;
                st.projectDirty = true;
            };
            auto joinList = [](const std::vector<std::string>& v) {
                std::string out;
                for (std::size_t i = 0; i < v.size(); ++i) {
                    if (i) out += ",";
                    out += v[i];
                }
                return out;
            };
            auto splitList = [](const std::string& text) {
                std::vector<std::string> out;
                std::size_t p = 0;
                while (p <= text.size()) {
                    std::size_t comma = text.find(',', p);
                    std::string tok = (comma == std::string::npos) ? text.substr(p) : text.substr(p, comma - p);
                    while (!tok.empty() && (tok.front() == ' ' || tok.front() == '\t')) tok.erase(tok.begin());
                    while (!tok.empty() && (tok.back() == ' ' || tok.back() == '\t')) tok.pop_back();
                    if (!tok.empty()) out.push_back(tok);
                    if (comma == std::string::npos) break;
                    p = comma + 1;
                }
                return out;
            };
            auto joinResists = [](const std::vector<std::pair<std::string, float>>& v) {
                std::string out;
                for (std::size_t i = 0; i < v.size(); ++i) {
                    if (i) out += ",";
                    out += std::format("{}:{:.2f}", v[i].first, v[i].second);
                }
                return out;
            };
            auto splitResists = [&](const std::string& text) {
                std::vector<std::pair<std::string, float>> out;
                for (const auto& tok : splitList(text)) {
                    const std::size_t sep = tok.find(':');
                    if (sep == std::string::npos) continue;
                    std::string school = tok.substr(0, sep);
                    float value = 0.0f;
                    try { value = std::stof(tok.substr(sep + 1)); } catch (...) { continue; }
                    out.emplace_back(school, value);
                }
                return out;
            };
            if (ImGui::SmallButton("重置为内置 9 职业初始配置")) {
                kits = DefaultHeroClassKits();
                commitKits("重置职业初始配置");
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("+ 新增职业套件")) {
                HeroClassKitDef nk;
                nk.classId = "custom_" + std::to_string(kits.size() + 1);
                kits.push_back(std::move(nk));
                commitKits("新增职业初始套件");
            }
            ImGui::SameLine();
            ImGui::TextDisabled("职业技能用逗号分隔；附魔格式 槽位:附魔ID；抗性格式 学派:数值");
            for (int i = 0; i < static_cast<int>(kits.size()); ++i) {
                auto& k = kits[static_cast<std::size_t>(i)];
                ImGui::PushID(13000 + i);
                if (ImGui::TreeNode(std::format("{}  ({} 技能 / {} 装备)", k.classId, k.abilities.size(), k.items.size()).c_str())) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("删除套件##kitdel")) {
                        kits.erase(kits.begin() + i);
                        commitKits("删除职业初始套件");
                        ImGui::TreePop();
                        ImGui::PopID();
                        break;
                    }
                    char idBuf[64]{};
                    std::strncpy(idBuf, k.classId.c_str(), sizeof(idBuf) - 1);
                    if (ImGui::InputText("职业 ID", idBuf, sizeof(idBuf))) { k.classId = idBuf; kitsChanged = true; }
                    if (ImGui::IsItemDeactivatedAfterEdit()) commitKits("修改职业套件 ID");
                    char buf[1024]{};
                    std::strncpy(buf, joinList(k.abilities).c_str(), sizeof(buf) - 1);
                    if (ImGui::InputTextMultiline("初始技能 (CSV)", buf, sizeof(buf), ImVec2(560, 48))) {
                        k.abilities = splitList(buf);
                        kitsChanged = true;
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit()) commitKits("修改职业初始技能");
                    std::strncpy(buf, joinList(k.items).c_str(), sizeof(buf) - 1);
                    if (ImGui::InputTextMultiline("初始装备 (CSV)", buf, sizeof(buf), ImVec2(560, 48))) {
                        k.items = splitList(buf);
                        kitsChanged = true;
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit()) commitKits("修改职业初始装备");
                    std::strncpy(buf, joinList(k.enchants).c_str(), sizeof(buf) - 1);
                    if (ImGui::InputText("附魔 (CSV)", buf, sizeof(buf))) {
                        k.enchants = splitList(buf);
                        kitsChanged = true;
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit()) commitKits("修改职业初始附魔");
                    std::strncpy(buf, joinResists(k.schoolResists).c_str(), sizeof(buf) - 1);
                    if (ImGui::InputText("法术抗性 (CSV)", buf, sizeof(buf))) {
                        k.schoolResists = splitResists(buf);
                        kitsChanged = true;
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit()) commitKits("修改职业法术抗性");
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            if (kitsChanged && !ImGui::IsAnyItemActive()) {
                st.project.heroClassKits = kits;
                st.projectDirty = true;
            }
        }
    }

    // 10. Viewport Display & Camera Settings
    if (ImGui::CollapsingHeader("视口显示与相机设置")) {
        ImGui::Checkbox("显示地形网格", &st.renderOpts.showGrid);
        ImGui::Checkbox("显示寻路阻挡层", &st.renderOpts.showWalkability);
        ImGui::Checkbox("地图边界覆盖 (可玩/相机)", &st.showMapBoundsOverlay);
        ImGui::Checkbox("玩法路线覆盖 (波次/营地/桥接/机关)", &st.showGameplayRoutesOverlay);
        ImGui::Checkbox("显示 NavMesh 多边形叠加", &st.showNavMeshPolysOverlay);
        HelpTooltip("在视口中绘制 NavMesh 分层多边形（按导航层着色，缓存仅在网格/桥接变化时重建）");
        ImGui::Checkbox("腐蚀地表叠加 (Blight)", &st.showBlightOverlay);
        ImGui::Checkbox("地形等高线叠加", &st.showContourOverlay);
        if (st.showContourOverlay) {
            ImGui::SliderFloat("等高线间距 (m)", &st.contourInterval, 0.25f, 4.0f, "%.2f m");
        }
        ImGui::Checkbox("战争迷雾 (试玩)", &st.renderOpts.enableFogOfWar);
        ImGui::Checkbox("显示碰撞体 (圆/AABB)", &st.renderOpts.showColliders);
        ImGui::Checkbox("显示 12 骨骼关节点", &st.renderOpts.showSkeletonJoints);
        ImGui::SliderFloat("WASD 移速", &st.cameraPanSpeed, 6.0f, 50.0f, "%.0f m/s");
        ImGui::Checkbox("正交俯视 (O)", &st.camera.orthographicTopDown);
        ImGui::SameLine();
        ImGui::Checkbox("自由飞行", &st.cameraFreeFly);
        if (ImGui::SmallButton("鸟瞰全图(Home)")) st.setBirdEyeOverview();
        ImGui::SameLine();
        if (ImGui::SmallButton("聚焦选中(F)")) st.focusCameraOnSelection();
        if (!st.pieRunning) {
            const char* animLabels[] = {"待机", "行走", "挥砍攻击", "暴击挥砍", "施法吟唱",
                                       "起跳 Jump", "滞空 Fall", "落地 Land", "左移 Strafe_L", "右移 Strafe_R", "后退 Backpedal"};
            ImGui::Combo("编辑态动作", &st.previewAnimIdx, animLabels, 11);
        }
    }

    ImGui::End();
}

bool SampleCinematicCamera(const CinematicTrackDef& track, float timeSec, RtsCamera& outCamera) {
    if (track.keyframes.empty()) return false;
    std::vector<const CinematicKeyframe*> kfs;
    kfs.reserve(track.keyframes.size());
    for (const auto& kf : track.keyframes) kfs.push_back(&kf);
    std::stable_sort(kfs.begin(), kfs.end(), [](const CinematicKeyframe* a, const CinematicKeyframe* b) {
        return a->timeSec < b->timeSec;
    });
    if (timeSec <= kfs.front()->timeSec) {
        outCamera.target = kfs.front()->cameraTarget;
        outCamera.distance = kfs.front()->distance;
        outCamera.yawRad = kfs.front()->yaw;
        outCamera.pitchRad = kfs.front()->pitch;
        return true;
    }
    if (timeSec >= kfs.back()->timeSec) {
        outCamera.target = kfs.back()->cameraTarget;
        outCamera.distance = kfs.back()->distance;
        outCamera.yawRad = kfs.back()->yaw;
        outCamera.pitchRad = kfs.back()->pitch;
        return true;
    }
    const CinematicKeyframe* a = kfs.front();
    const CinematicKeyframe* b = kfs.back();
    for (std::size_t i = 1; i < kfs.size(); ++i) {
        if (kfs[i]->timeSec >= timeSec) { a = kfs[i - 1]; b = kfs[i]; break; }
    }
    const float span = std::max(0.001f, b->timeSec - a->timeSec);
    const float t = std::clamp((timeSec - a->timeSec) / span, 0.0f, 1.0f);
    const float s = t * t * (3.0f - 2.0f * t);
    outCamera.target = a->cameraTarget + (b->cameraTarget - a->cameraTarget) * s;
    outCamera.distance = a->distance + (b->distance - a->distance) * s;
    outCamera.yawRad = a->yaw + (b->yaw - a->yaw) * s;
    outCamera.pitchRad = a->pitch + (b->pitch - a->pitch) * s;
    return true;
}

void DrawViewportWindow(EditorState& st, float dt) {
    if (!ImGui::Begin(kWinViewport)) {
        ImGui::End();
        return;
    }
    ImGuiIO& io = ImGui::GetIO();

    // Cinematic preview: drive the editor camera along the selected track and letterbox the viewport.
    if (st.cinematicPreviewActive && !st.pieRunning) {
        const CinematicTrackDef* track = nullptr;
        for (const auto& c : st.project.cinematics) {
            if (c.id == st.cinematicPreviewTrackId) { track = &c; break; }
        }
        if (!track || track->keyframes.empty()) {
            st.cinematicPreviewActive = false;
        } else {
            const auto& kfs = track->keyframes;
            if (!st.cinematicPreviewScrubbing) {
                st.cinematicPreviewTime += dt;
                if (st.cinematicPreviewTime >= kfs.back().timeSec) {
                    st.cinematicPreviewTime = kfs.back().timeSec;
                    st.cinematicPreviewActive = false;
                }
            } else {
                st.cinematicPreviewTime = std::clamp(st.cinematicPreviewTime, kfs.front().timeSec, kfs.back().timeSec);
            }
            SampleCinematicCamera(*track, st.cinematicPreviewTime, st.camera);
        }
    }

    // Compact Viewport Top Micro-Toolbar
    if (!st.pieRunning) {
        auto gBtn = [&](const char* lbl, GizmoMode m, const char* tip) {
            bool act = (st.activeTool == ViewportTool::Select && st.gizmoMode == m);
            if (act) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.55f, 0.88f, 1.0f));
            if (ImGui::SmallButton(lbl)) { st.activeTool = ViewportTool::Select; st.gizmoMode = m; }
            if (act) ImGui::PopStyleColor();
            HelpTooltip(tip);
        };
        gBtn("移动(G)", GizmoMode::Translate, "选择并拖拽移动对象");
        ImGui::SameLine();
        gBtn("旋转(R)", GizmoMode::Rotate, "水平拖拽=偏航；Alt+拖拽=俯仰；Ctrl+拖拽=滚转；三色环对应 Yaw/Pitch/Roll");
        ImGui::SameLine();
        gBtn("缩放(K)", GizmoMode::Scale, "选择并水平拖拽缩放单位与装饰物");
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::Checkbox("网格吸附", &st.snapGridEnabled);
        ImGui::SameLine();
        ImGui::Checkbox("正交(O)", &st.camera.orthographicTopDown);
        ImGui::SameLine();
        ImGui::Checkbox("边界", &st.showMapBoundsOverlay);
        HelpTooltip("在 3D 视口中显示可玩边界(绿)与相机边界(金)框线");
        ImGui::SameLine();
        ImGui::Checkbox("玩法路线", &st.showGameplayRoutesOverlay);
        HelpTooltip("在 3D 视口中显示刷怪波次、野怪营地、导航桥接与交互物连线/光环");
        ImGui::SameLine();
        if (ImGui::SmallButton("鸟瞰")) st.setBirdEyeOverview();
        ImGui::SameLine();
        if (ImGui::SmallButton("聚焦(F)")) st.focusCameraOnSelection();
        ImGui::SameLine();
        if (ImGui::SmallButton("校验")) {
            st.runValidation();
            st.requestedDebuggerTab = 1;
            ImGui::SetWindowFocus(kWinDebugger);
        }
        HelpTooltip("运行全图完整性与依赖校验");
    }

    ImVec2 avail = ImGui::GetContentRegionAvail();
    int vpW = std::max(64, static_cast<int>(avail.x));
    int vpH = std::max(64, static_cast<int>(avail.y));
    st.renderer.ensureFramebuffer(vpW, vpH);

    RenderSnapshot authoringSnap;
    const RenderSnapshot* prevSnapPtr = &authoringSnap;
    const RenderSnapshot* currSnapPtr = &authoringSnap;
    float alpha = 1.0f;
    if (st.pieRunning && st.pieSim) {
        if (st.pieSim->snapshotBuffer().version() != st.pieLastSnapVersion) {
            st.pieLastSnapVersion = st.pieSim->snapshotBuffer().readLatestShared(st.piePrevSnap, st.pieCurrSnap);
        }
        prevSnapPtr = st.piePrevSnap.get();
        currSnapPtr = st.pieCurrSnap.get();
        const RenderSnapshot& currSnap = *currSnapPtr;
        if (!currSnap.activeBgmTrack.empty()) st.audio.setBgmTrack(currSnap.activeBgmTrack);
        st.audio.setAmbientTrack(currSnap.activeAmbientTrack);
        st.audio.setReverbPreset(currSnap.activeRegionReverb);
        st.audio.setReverbTuning(currSnap.activeRegionReverbWet, currSnap.activeRegionReverbDecay);
        static const std::vector<VisualEvent> kEmptyPieEvents;
        const bool hasNewPieTick = (currSnap.tick != st.pieLastVisualEventTick);
        if (hasNewPieTick) st.pieLastVisualEventTick = currSnap.tick;
        st.renderer.consumeVisualEvents(hasNewPieTick ? currSnap.events : kEmptyPieEvents, dt);
        if (hasNewPieTick) {
            Vec3 eye = st.camera.eyePosition();
            Vec3 right{std::cos(st.camera.yawRad), 0.0f, -std::sin(st.camera.yawRad)};
            bool occludersReady = false;
            auto ensureOccluders = [&]() -> const std::vector<AudioOccluder>* {
                if (!occludersReady) {
                    st.pieSim->collectAudioOccludersNear({eye.x, eye.z}, 52.0f, st.pieAudioOccluders);
                    occludersReady = true;
                }
                return &st.pieAudioOccluders;
            };
            for (const auto& ev : currSnap.events) {
                if (ev.kind == VisualEventKind::SoundCue) {
                    if (ev.is3D) {
                        const Vec3 src{ev.pos.x, ev.height, ev.pos.y};
                        st.audio.playSfx3D(ev.textOrFx, src, eye, right, ev.maxDistance, ev.volume, ev.pitch,
                                           AudioOcclusionBetween(st.pieSim->terrain(), eye, src, ensureOccluders()));
                    } else {
                        st.audio.playSfx(ev.textOrFx, ev.volume, ev.pitch);
                    }
                } else if (ev.kind == VisualEventKind::EffectBurst) {
                    const bool isMeleeSpark = (ev.textOrFx == "melee_crit_spark" || ev.textOrFx == "melee_heavy_spark");
                    const char* clip = isMeleeSpark ? "sfx.hit"
                                     : ((ev.school == DamageSchool::Frost) ? "sfx.frost"
                                     : ((ev.school == DamageSchool::Fire)  ? "sfx.fire" : "sfx.spell"));
                    const float vol = isMeleeSpark ? ((ev.textOrFx == "melee_crit_spark") ? 0.85f : 0.65f) : 0.7f;
                    const float pitch = (ev.textOrFx == "melee_crit_spark") ? 1.22f
                                      : ((ev.textOrFx == "melee_heavy_spark") ? 1.08f : 1.0f);
                    const Vec3 src{ev.pos.x, ev.height, ev.pos.y};
                    st.audio.playSfx3D(clip, src, eye, right, 45.0f, vol, pitch,
                                       AudioOcclusionBetween(st.pieSim->terrain(), eye, src, ensureOccluders()));
                }
            }
        }
        if (st.pieSim->terrainRevision() != st.pieLastTerrainRev) {
            st.renderer.uploadTerrain(st.pieSim->terrain());
            st.pieLastTerrainRev = st.pieSim->terrainRevision();
            if (st.pieSim->dungeonState().active) {
                st.camera.setWorldBounds(0.0f, 0.0f, st.pieSim->terrain().worldWidth(), st.pieSim->terrain().worldHeight());
                const Vec2 sp = st.pieSim->dungeonState().startSpawnPos;
                st.camera.target = {sp.x, st.pieSim->terrain().sampleHeight(sp.x, sp.y), sp.y};
                st.camera.resetFollowState();
                st.pieSelectedUnits.clear();
                for (EntityHandle h : st.pieSim->allAliveUnits()) {
                    if (auto iv = st.pieSim->inspectUnit(h); iv && iv->isHero && iv->owner == 1) {
                        st.pieSelectedUnits.insert(h);
                        break;
                    }
                }
            } else if (st.pieSim->pvpMatchState().active) {
                st.camera.setWorldBounds(0.0f, 0.0f, st.pieSim->terrain().worldWidth(), st.pieSim->terrain().worldHeight());
                Vec2 focusPos{st.pieSim->terrain().worldWidth() * 0.5f, st.pieSim->terrain().worldHeight() * 0.5f};
                EntityHandle myHero = st.pieSim->getMainHero(1);
                if (myHero.valid()) {
                    if (auto iv = st.pieSim->inspectUnit(myHero); iv) focusPos = iv->pos;
                }
                st.camera.target = {focusPos.x, st.pieSim->terrain().sampleHeight(focusPos.x, focusPos.y), focusPos.y};
                st.camera.resetFollowState();
                st.pieSelectedUnits.clear();
                if (myHero.valid()) st.pieSelectedUnits.insert(myHero);
            } else {
                // Exiting dungeon back to PIE overworld (e.g. 720x720): restore full world bounds & snap to spawn point.
                st.camera.setWorldBounds(0.0f, 0.0f, st.pieSim->terrain().worldWidth(), st.pieSim->terrain().worldHeight());
                Vec2 focusPos = st.pieSim->resolvePlayerHomePos(1);
                EntityHandle mainH = st.pieSim->getMainHero(1);
                if (mainH.valid()) {
                    if (auto iv = st.pieSim->inspectUnit(mainH); iv) focusPos = iv->pos;
                }
                st.camera.target = {focusPos.x, st.pieSim->terrain().sampleHeight(focusPos.x, focusPos.y), focusPos.y};
                st.camera.resetFollowState();
            }
        }
        if (st.pieSim->activeCinematic().active) {
            const auto& ac = st.pieSim->activeCinematic();
            st.camera.target = ac.currentTarget;
            st.camera.distance = ac.currentDistance;
            st.camera.yawRad = ac.currentYaw;
            st.camera.pitchRad = ac.currentPitch;
        }
        alpha = static_cast<float>(std::clamp(st.pieAccum / kFixedDt, 0.0, 1.0));
    } else {
        static constexpr AnimState kMapAnim[] = {AnimState::Idle, AnimState::Move, AnimState::Attack, AnimState::AttackCrit, AnimState::Cast,
                                                 AnimState::Jump, AnimState::Fall, AnimState::Land, AnimState::Strafe_L, AnimState::Strafe_R, AnimState::Backpedal};
        const AnimState previewAnim = kMapAnim[std::clamp(st.previewAnimIdx, 0, 10)];
        authoringSnap = BuildAuthoringPreviewSnapshot(st.project, st.ensureBakedDb(), previewAnim, st.previewAnimTime);
        if (!st.layerShowUnits) authoringSnap.units.clear();
        if (!st.layerShowItems) authoringSnap.groundItems.clear();
        if (!st.layerShowInteractables) authoringSnap.interactables.clear();
        // Advance editor preview VFX before any visual event consumption; Wave 1's vfxTickedExternally_
        // flag prevents double-updating inside consumeVisualEvents.
        st.renderer.tickEditorEffects(dt);
        TickEditorAmbientEmitters(st, dt);
        prevSnapPtr = &authoringSnap;
        currSnapPtr = &authoringSnap;
    }
    // Layer visibility for doodad meshes and light/water overlay helpers (edit mode).
    st.renderOpts.hiddenDoodadIndices.clear();
    if (!st.pieRunning) {
        if (!st.layerShowDoodads) {
            st.renderOpts.hiddenDoodadIndices.reserve(st.project.terrain.doodads().size());
            for (int di = 0; di < static_cast<int>(st.project.terrain.doodads().size()); ++di)
                st.renderOpts.hiddenDoodadIndices.push_back(di);
        }
        st.renderOpts.showPointLights = st.layerShowPointLights;
        st.renderOpts.showWaterBodies = st.layerShowWaterBodies;
    } else {
        st.renderOpts.showPointLights = true;
        st.renderOpts.showWaterBodies = true;
    }
    const RenderSnapshot& prevSnap = *prevSnapPtr;
    const RenderSnapshot& currSnap = *currSnapPtr;

    ImVec2 vpOrigin = ImGui::GetCursorScreenPos();
    const TerrainMap& activeTerrain = (st.pieRunning && st.pieSim) ? st.pieSim->terrain() : st.project.terrain;

    // Populate interactive overlays
    bool isBrushTool = (st.activeTool >= ViewportTool::HeightRaise && st.activeTool <= ViewportTool::PathingAirOnly &&
                        st.activeTool != ViewportTool::HeightRamp);
    st.renderOpts.showBrushPreview = (!st.pieRunning && isBrushTool);
    st.renderOpts.brushRadius = st.brushRadius;
    st.renderOpts.brushShape = st.brushShape;
    st.renderOpts.tileset = activeTerrain.environment().tileset;
    st.renderOpts.cliffType = activeTerrain.environment().cliffType;
    st.renderOpts.terrainRoughness = activeTerrain.environment().terrainRoughness;
    st.renderOpts.terrainNormalStrength = activeTerrain.environment().terrainNormalStrength;
    st.renderOpts.tilesetTextureSets = activeTerrain.environment().tilesetTextureSets;
    if (!st.pieRunning) {
        st.project.terrain.setBrushShape(static_cast<BrushShape>(std::clamp(st.brushShape, 0, 2)));
    }
    st.renderOpts.gizmoMode = static_cast<int32_t>(st.gizmoMode);
    st.renderOpts.showGizmo = false;
    st.renderOpts.multiSelectionHighlights.clear();
    if (!st.pieRunning && st.hasAnySelection()) {
        Vec2 c = st.selectionCenterWorld();
        st.renderOpts.showGizmo = true;
        st.renderOpts.gizmoWorldPos = {c.x, activeTerrain.sampleHeight(c.x, c.y), c.y};
        for (int idx : st.selectedUnits) {
            if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size())) {
                const auto& u = st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)];
                st.renderOpts.multiSelectionHighlights.push_back({u.x, activeTerrain.sampleHeight(u.x, u.y), u.y});
            }
        }
        for (int idx : st.selectedDoodads) {
            if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size())) {
                const auto& d = st.project.terrain.doodads()[static_cast<std::size_t>(idx)];
                st.renderOpts.multiSelectionHighlights.push_back({d.x, activeTerrain.sampleHeight(d.x, d.y), d.y});
            }
        }
    }

    st.renderOpts.showHoverHighlight = false;
    if (!st.pieRunning && st.activeTool == ViewportTool::Select) {
        if (st.hoveredUnitIdx >= 0 && st.hoveredUnitIdx < static_cast<int>(st.project.terrain.unitPlacements().size())) {
            const auto& u = st.project.terrain.unitPlacements()[static_cast<std::size_t>(st.hoveredUnitIdx)];
            st.renderOpts.showHoverHighlight = true;
            st.renderOpts.hoverWorldPos = {u.x, activeTerrain.sampleHeight(u.x, u.y), u.y};
            st.renderOpts.hoverRadius = 0.72f;
        } else if (st.hoveredDoodadIdx >= 0 && st.hoveredDoodadIdx < static_cast<int>(st.project.terrain.doodads().size())) {
            const auto& d = st.project.terrain.doodads()[static_cast<std::size_t>(st.hoveredDoodadIdx)];
            st.renderOpts.showHoverHighlight = true;
            st.renderOpts.hoverWorldPos = {d.x, activeTerrain.sampleHeight(d.x, d.y), d.y};
            st.renderOpts.hoverRadius = 0.65f * d.scale;
        } else if (st.hoveredInteractableIdx >= 0 && st.hoveredInteractableIdx < static_cast<int>(st.project.interactables.size())) {
            const auto& in = st.project.interactables[static_cast<std::size_t>(st.hoveredInteractableIdx)];
            st.renderOpts.showHoverHighlight = true;
            st.renderOpts.hoverWorldPos = {in.pos.x, activeTerrain.sampleHeight(in.pos.x, in.pos.y), in.pos.y};
            st.renderOpts.hoverRadius = std::max(0.6f, in.radius);
        } else if (st.hoveredItemIdx >= 0 && st.hoveredItemIdx < static_cast<int>(st.project.terrain.items().size())) {
            const auto& it = st.project.terrain.items()[static_cast<std::size_t>(st.hoveredItemIdx)];
            st.renderOpts.showHoverHighlight = true;
            st.renderOpts.hoverWorldPos = {it.x, activeTerrain.sampleHeight(it.x, it.y), it.y};
            st.renderOpts.hoverRadius = 0.55f;
        }
    }

    st.renderOpts.showPlacementGhost = (!st.pieRunning && st.lastCursorHit &&
                                        (st.activeTool == ViewportTool::PlaceUnit ||
                                         st.activeTool == ViewportTool::PlaceDoodad ||
                                         st.activeTool == ViewportTool::PlaceDestructible ||
                                         st.activeTool == ViewportTool::PlaceItem));
    if (st.renderOpts.showPlacementGhost) {
        Vec2 gp = st.applyGridSnap(st.lastCursorWorld);
        st.renderOpts.placementGhostPos = gp;
        st.renderOpts.placementGhostYaw = st.applyAngleSnap(st.placementYaw);
        if (st.activeTool == ViewportTool::PlaceItem) {
            st.renderOpts.placementGhostIsDoodad = true;
            auto mkV = st.project.objectDb.resolveField(st.placeItemProto, "weapon_model");
            std::string gm = std::get_if<std::string>(&mkV) ? *std::get_if<std::string>(&mkV) : "";
            st.renderOpts.placementGhostKind = gm.empty() ? "chest" : gm;
            st.renderOpts.placementGhostScale = 0.55f;
            st.renderOpts.placementGhostRadius = 0.5f;
        } else if (st.activeTool == ViewportTool::PlaceDestructible) {
            st.renderOpts.placementGhostIsDoodad = true;
            auto mkV = st.project.objectDb.resolveField(st.placeDestructibleProto, "model_kind");
            auto scV = st.project.objectDb.resolveField(st.placeDestructibleProto, "scale");
            auto rv  = st.project.objectDb.resolveField(st.placeDestructibleProto, "collision_radius");
            st.renderOpts.placementGhostKind = std::get_if<std::string>(&mkV) ? *std::get_if<std::string>(&mkV) : "rock";
            st.renderOpts.placementGhostScale = std::get_if<double>(&scV) ? static_cast<float>(*std::get_if<double>(&scV)) : 1.0f;
            st.renderOpts.placementGhostRadius = std::get_if<double>(&rv) ? std::max(0.35f, static_cast<float>(*std::get_if<double>(&rv))) : 1.1f;
        } else {
            st.renderOpts.placementGhostIsDoodad = (st.activeTool == ViewportTool::PlaceDoodad);
            st.renderOpts.placementGhostKind = st.renderOpts.placementGhostIsDoodad ? st.placeDoodadKind : st.placeUnitProto;
            st.renderOpts.placementGhostScale = st.renderOpts.placementGhostIsDoodad ? (st.doodadRandomScale ? (st.doodadScaleMin + st.doodadScaleMax) * 0.5f : st.doodadDefaultScale) : 1.0f;
            st.renderOpts.placementGhostRadius = 0.55f;
            if (!st.renderOpts.placementGhostIsDoodad) {
                auto rv = st.project.objectDb.resolveField(st.placeUnitProto, "collision_radius");
                if (auto* d = std::get_if<double>(&rv)) st.renderOpts.placementGhostRadius = static_cast<float>(*d);
            } else if (!st.placeDoodadProto.empty() && st.project.objectDb.find(st.placeDoodadProto)) {
                auto rv = st.project.objectDb.resolveField(st.placeDoodadProto, "collision_radius");
                if (auto* d = std::get_if<double>(&rv)) st.renderOpts.placementGhostRadius = std::max(0.25f, static_cast<float>(*d));
            }
        }
        st.renderOpts.placementGhostValid = activeTerrain.isWorldWalkable(gp.x, gp.y);
    }

    st.renderOpts.showRampPreview = (!st.pieRunning && st.rampDragging);
    st.renderOpts.rampStart = st.rampDragStart;
    st.renderOpts.rampEnd = st.rampDragEnd;
    st.renderOpts.rampHalfWidth = st.rampHalfWidth;

    st.renderOpts.showAlignGuides = (!st.pieRunning && st.showAlignGuides && st.draggingPlacedObj && st.gizmoMode == GizmoMode::Translate);
    if (st.renderOpts.showAlignGuides) st.renderOpts.alignGuidePos = st.selectionCenterWorld();

    st.renderOpts.showDragRegion = (!st.pieRunning && st.regionDragging);
    st.renderOpts.dragRegionRect = {st.regionDragStart.x, st.regionDragStart.y, st.regionDragEnd.x, st.regionDragEnd.y};
    st.renderOpts.showBuildGhost = (st.pieRunning && st.pieSim && !st.piePendingBuildProto.empty());

    {
        static std::string s_mmKey;
        static std::vector<uint8_t> s_mmRgba128;
        static constexpr int32_t kMmRes = 128;
        const std::string cacheKey = st.projectDir.string() + "|" + st.project.minimapImage;
        if (cacheKey != s_mmKey) {
            s_mmKey = cacheKey;
            s_mmRgba128.clear();
            if (!st.project.minimapImage.empty()) {
                std::string hostPath;
                for (const auto& ia : st.project.importedAssets) {
                    if (ia.virtualPath == st.project.minimapImage) { hostPath = ia.hostPath; break; }
                }
                std::error_code fec;
                if (!hostPath.empty() && std::filesystem::exists(std::filesystem::path(hostPath), fec)) {
                    std::ifstream in(std::filesystem::path(hostPath), std::ios::binary | std::ios::ate);
                    const std::streamoff sz = in.good() ? static_cast<std::streamoff>(in.tellg()) : std::streamoff{0};
                    if (sz > 0 && sz < 64 * 1024 * 1024) {
                        std::vector<uint8_t> bytes(static_cast<std::size_t>(sz));
                        in.seekg(0, std::ios::beg);
                        RgbaImage img;
                        if (in.read(reinterpret_cast<char*>(bytes.data()), sz) &&
                            HdArtPack::DecodeImageFromMemory(bytes, img) && img.valid()) {
                            s_mmRgba128.assign(static_cast<std::size_t>(kMmRes * kMmRes * 4), 255);
                            for (int32_t y = 0; y < kMmRes; ++y) {
                                const int32_t sy = std::min(img.height - 1, static_cast<int32_t>((static_cast<int64_t>(y) * img.height) / kMmRes));
                                for (int32_t x = 0; x < kMmRes; ++x) {
                                    const int32_t sx = std::min(img.width - 1, static_cast<int32_t>((static_cast<int64_t>(x) * img.width) / kMmRes));
                                    const std::size_t si = (static_cast<std::size_t>(sy) * img.width + sx) * 4u;
                                    const std::size_t di = (static_cast<std::size_t>(y) * kMmRes + x) * 4u;
                                    for (int c = 0; c < 3; ++c) s_mmRgba128[di + c] = img.pixels[si + c];
                                    s_mmRgba128[di + 3] = 255;
                                }
                            }
                        }
                    }
                }
                st.renderer.setCustomMinimapBaseRgba(s_mmRgba128, kMmRes, kMmRes);
            } else {
                st.renderer.setCustomMinimapBaseRgba({}, 0, 0);
            }
        }
    }

    st.renderer.updateMinimap(activeTerrain, currSnap, st.camera, st.pieRunning && st.renderOpts.enableFogOfWar,
                              st.renderOpts.minimapShowUnits, st.renderOpts.minimapShowRegions, st.renderOpts.minimapShowCamera);
    st.renderer.renderScene(activeTerrain, prevSnap, currSnap, alpha, st.camera,
                            st.pieSelectedUnits, st.renderOpts, true, vpW, vpH);

    {
        const bool rtFlipV = st.renderer.uiRtFlipV();
        const float y0 = rtFlipV ? 1.0f : 0.0f;
        const float y1 = rtFlipV ? 0.0f : 1.0f;
        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(st.renderer.colorTextureId())),
                     ImVec2(static_cast<float>(vpW), static_cast<float>(vpH)),
                     ImVec2(0.0f, y0), ImVec2(1.0f, y1));
    }

    float aspect = static_cast<float>(vpW) / static_cast<float>(vpH);

    // Drag-and-Drop target from Asset Browser or ObjectDB directly onto 3D Viewport!
    if (!st.pieRunning && ImGui::BeginDragDropTarget()) {
        float nx = (io.MousePos.x - vpOrigin.x) / static_cast<float>(vpW);
        float ny = (io.MousePos.y - vpOrigin.y) / static_cast<float>(vpH);
        Vec2 dropW{st.camera.target.x, st.camera.target.z};
        st.renderer.screenToWorld(nx, ny, st.camera, aspect, activeTerrain, dropW);
        dropW = st.applyGridSnap(dropW);

        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("WCE_UNIT_PROTO")) {
            std::string protoId(static_cast<const char*>(payload->Data));
            UnitPlacement up{protoId, st.placeUnitOwner, dropW.x, dropW.y, st.placementYaw};
            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                "拖放摆放单位 " + protoId,
                [&st, up]() { st.project.terrain.unitPlacements().push_back(up); st.selectSingleUnit(static_cast<int>(st.project.terrain.unitPlacements().size()) - 1); st.projectDirty = true; },
                [&st]() { if (!st.project.terrain.unitPlacements().empty()) st.project.terrain.unitPlacements().pop_back(); st.clearSelection(); st.projectDirty = true; }
            ));
            st.statusBanner = "已拖放摆放单位: " + protoId;
        }
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("WCE_ASSET_DOODAD")) {
            std::string kind(static_cast<const char*>(payload->Data));
            DoodadPlacement dp = MakePaletteDoodadPlacement(st, kind, dropW);
            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                "拖放摆放装饰物 " + kind,
                [&st, dp]() { st.project.terrain.doodads().push_back(dp); st.project.terrain.rebuildWalkabilityFromCliffs(); st.selectSingleDoodad(static_cast<int>(st.project.terrain.doodads().size()) - 1); st.projectDirty = true; },
                [&st]() { if (!st.project.terrain.doodads().empty()) st.project.terrain.doodads().pop_back(); st.project.terrain.rebuildWalkabilityFromCliffs(); st.clearSelection(); st.projectDirty = true; }
            ));
            st.statusBanner = "已拖放摆放装饰物: " + kind;
        }
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("WCE_DESTRUCTIBLE_PROTO")) {
            std::string protoId(static_cast<const char*>(payload->Data));
            st.placeDestructibleProto = protoId;
            st.placeDestructibleAt(protoId, dropW, "拖放摆放可破坏物 " + protoId);
        }
        ImGui::EndDragDropTarget();
    }

    bool hovered = ImGui::IsItemHovered();
    st.hoveredUnitIdx = -1;
    st.hoveredDoodadIdx = -1;
    st.hoveredInteractableIdx = -1;
    st.hoveredItemIdx = -1;

    if (hovered) {
        if (io.MouseWheel != 0.0f) {
            st.camTransitionActive = false;
            st.camera.zoom(io.MouseWheel);
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
            st.camTransitionActive = false;
            st.camera.orbit(-io.MouseDelta.x * 0.006f, io.MouseDelta.y * 0.005f);
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right, 4.0f) && !st.pieRunning) {
            st.camTransitionActive = false;
            st.camera.pan(-io.MouseDelta.x * 0.04f, io.MouseDelta.y * 0.04f);
        }

        // Optional screen edge scrolling
        if (st.cameraEdgeScroll && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            constexpr float kEdge = 18.0f;
            float sp = st.cameraPanSpeed * dt;
            if (io.MousePos.x - vpOrigin.x < kEdge) st.camera.pan(-sp, 0.0f);
            if ((vpOrigin.x + vpW) - io.MousePos.x < kEdge) st.camera.pan(sp, 0.0f);
            if (io.MousePos.y - vpOrigin.y < kEdge) st.camera.pan(0.0f, sp);
            if ((vpOrigin.y + vpH) - io.MousePos.y < kEdge) st.camera.pan(0.0f, -sp);
        }

        float nx = (io.MousePos.x - vpOrigin.x) / static_cast<float>(vpW);
        float ny = (io.MousePos.y - vpOrigin.y) / static_cast<float>(vpH);
        Vec2 hitWorld;
        bool hit = st.renderer.screenToWorld(nx, ny, st.camera, aspect, activeTerrain, hitWorld);
        st.lastCursorHit = hit;
        if (hit) {
            st.lastCursorWorld = hitWorld;
            st.renderOpts.brushWorldPos = hitWorld;
            if (st.renderOpts.showBuildGhost && st.pieSim) {
                st.renderOpts.buildGhostPos = hitWorld;
                st.renderOpts.buildGhostValid = st.pieSim->unitRequirementsMet(1, st.piePendingBuildProto) &&
                                                   st.pieSim->canPlaceBuildingAt(hitWorld.x, hitWorld.y);
            }
        }

        // Generic viewport pick request (ECA coordinates / unit tags) and multi-point route drawing take
        // precedence over every normal tool and suppress the right-click context menu.
        bool interactionModeConsumed = false;
        bool suppressPopupThisFrame = false;
        if (!st.pieRunning && st.pickRequest.mode != 0) {
            TryConsumeViewportPickRequest(st, hit, hitWorld);
            interactionModeConsumed = true;
            if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) suppressPopupThisFrame = true;
        }
        if (!st.pieRunning && st.multiPointDrawActive) {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) suppressPopupThisFrame = true;
            if (hit && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                Vec2 p = st.applyGridSnap(hitWorld);
                if (st.multiPointDrawPoints.empty() || Vec2::distance(st.multiPointDrawPoints.back(), p) >= 0.1f)
                    st.multiPointDrawPoints.push_back(p);
            }
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
                FinishMultiPointDrawLocal(st, st.multiPointDrawPoints.size() >= 2);
            } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                FinishMultiPointDrawLocal(st, false);
            }
            interactionModeConsumed = true;
        }

        // Right-click context menu (short click without drag; suppressed during pick/polyline/route drags)
        if (!st.pieRunning && st.pickRequest.mode == 0 && !st.multiPointDrawActive &&
            st.routeDragType == 0 && st.activeGizmoAxis == 0 && !st.draggingPlacedObj && !st.waterBodyDragActive &&
            !suppressPopupThisFrame &&
            ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
            !ImGui::IsMouseDragging(ImGuiMouseButton_Right, 4.0f)) {
            // MeasureTool uses right-click to undo last point; PlacePointLight uses right-click to delete a light marker.
            if (st.activeTool != ViewportTool::MeasureTool && st.activeTool != ViewportTool::PlacePointLight)
                ImGui::OpenPopup("ViewportContextMenu");
        }

        if (st.pieRunning && st.pieSim) {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                if (!st.piePendingBuildProto.empty() && hit) {
                    auto workers = st.pieSim->allPlayerWorkers(1);
                    if (!workers.empty()) {
                        SimCommand cmd;
                        cmd.tick = st.pieSim->currentTick();
                        cmd.kind = SimCommandKind::ConstructBuilding;
                        cmd.units = {workers.front()};
                        cmd.protoOrAbilityId = st.piePendingBuildProto;
                        cmd.targetPos = hitWorld;
                        st.pieSim->enqueueCommand(std::move(cmd));
                        st.audio.playSfx("sfx.click", 0.8f);
                    }
                    st.piePendingBuildProto.clear();
                } else if (st.piePendingCastSlot >= 0 && hit && !st.pieSelectedUnits.empty()) {
                    SimCommand cmd;
                    cmd.tick = st.pieSim->currentTick();
                    cmd.kind = SimCommandKind::CastAbilitySlot;
                    cmd.units = {*st.pieSelectedUnits.begin()};
                    cmd.slotIndex = st.piePendingCastSlot;
                    cmd.targetPos = hitWorld;
                    st.pieSim->enqueueCommand(std::move(cmd));
                    st.piePendingCastSlot = -1;
                } else {
                    st.pieSelectedUnits.clear();
                    float bestD = 38.0f;
                    EntityHandle bestH = kInvalidEntity;
                    for (const auto& u : currSnap.units) {
                        Vec2 sn;
                        if (st.renderer.worldToScreen({u.pos.x, u.height + 0.6f, u.pos.y}, st.camera, aspect, sn)) {
                            float d = Vec2::distance({sn.x * vpW + vpOrigin.x, sn.y * vpH + vpOrigin.y}, {io.MousePos.x, io.MousePos.y});
                            if (d < bestD) { bestD = d; bestH = u.handle; }
                        }
                    }
                    if (bestH.valid()) st.pieSelectedUnits.insert(bestH);
                }
            }
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hit) {
                st.piePendingBuildProto.clear();
                st.piePendingCastSlot = -1;
                if (!st.pieSelectedUnits.empty()) {
                    // Check enemy unit first, then intact destructible, else AttackMove ground
                    EntityHandle clickedEnemy = kInvalidEntity;
                    float bestEnemyD = 42.0f;
                    for (const auto& u : currSnap.units) {
                        if (u.owner == 1 || u.owner == 0 || u.hp <= 0.0f) continue;
                        Vec2 sn;
                        if (!st.renderer.worldToScreen({u.pos.x, u.height + 0.7f, u.pos.y}, st.camera, aspect, sn)) continue;
                        float d = Vec2::distance({sn.x * vpW + vpOrigin.x, sn.y * vpH + vpOrigin.y}, {io.MousePos.x, io.MousePos.y});
                        if (d < bestEnemyD) { bestEnemyD = d; clickedEnemy = u.handle; }
                    }
                    std::string clickedDestId;
                    if (!clickedEnemy.valid()) {
                        float bestDestD = 48.0f;
                        for (const auto& in : currSnap.interactables) {
                            if (in.destroyed) continue;
                            bool isDest = (in.kind == 1 || in.kind == 2 || !in.destructibleProtoId.empty());
                            if (!isDest) continue;
                            Vec2 sn;
                            if (!st.renderer.worldToScreen({in.pos.x, in.height + 0.7f, in.pos.y}, st.camera, aspect, sn)) continue;
                            float d = Vec2::distance({sn.x * vpW + vpOrigin.x, sn.y * vpH + vpOrigin.y}, {io.MousePos.x, io.MousePos.y});
                            if (d < bestDestD) { bestDestD = d; clickedDestId = in.id; }
                        }
                    }

                    SimCommand cmd;
                    cmd.tick = st.pieSim->currentTick();
                    if (clickedEnemy.valid()) {
                        cmd.kind = SimCommandKind::AttackTarget;
                        cmd.units.push_back(clickedEnemy);
                        for (EntityHandle h : st.pieSelectedUnits) cmd.units.push_back(h);
                    } else if (!clickedDestId.empty()) {
                        cmd.kind = SimCommandKind::AttackInteractable;
                        cmd.protoOrAbilityId = clickedDestId;
                        cmd.units.assign(st.pieSelectedUnits.begin(), st.pieSelectedUnits.end());
                    } else {
                        cmd.kind = SimCommandKind::AttackMoveUnits;
                        cmd.units.assign(st.pieSelectedUnits.begin(), st.pieSelectedUnits.end());
                        cmd.targetPos = hitWorld;
                    }
                    st.pieSim->enqueueCommand(std::move(cmd));
                }
            }
        } else if (hit && !interactionModeConsumed) {
            // Pre-pass: gameplay route endpoint handles, camera rig handles and Gizmo axes/rings
            // are picked BEFORE normal object selection / marquee so overlapping objects never eat a drag.
            bool preConsumed = false;
            if (st.showGameplayRoutesOverlay && st.routeDragType == 0 && !st.draggingPlacedObj) {
                const auto rHandles = CollectRouteHandles(st);
                float bestPxD2 = 11.0f * 11.0f;
                int hType = 0, hIdx = -1, hSub = -1;
                for (const auto& rh : rHandles) {
                    ImVec2 hp{};
                    if (!ProjectScreen(st, {rh.world.x, activeTerrain.sampleHeight(rh.world.x, rh.world.y) + 0.55f, rh.world.y}, vpOrigin, vpW, vpH, aspect, hp)) continue;
                    const float d2 = (hp.x - io.MousePos.x) * (hp.x - io.MousePos.x) + (hp.y - io.MousePos.y) * (hp.y - io.MousePos.y);
                    if (d2 < bestPxD2) { bestPxD2 = d2; hType = rh.type; hIdx = rh.index; hSub = rh.subIndex; }
                }
                if (hType != 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    BeginRouteHandleDrag(st, hType, hIdx, hSub, hitWorld);
                    preConsumed = true;
                    st.statusBanner = "正在拖拽路线/范围手柄（松手生效，Ctrl+Z 撤销）";
                }
            }
            if (!preConsumed && st.routeDragType == 0 &&
                (st.activeTool == ViewportTool::CameraPresetTool || (st.cameraPickMode && st.activeTool == ViewportTool::Select))) {
                const auto& camList = st.project.terrain.cameraPresets();
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    int hitCam = -1;
                    float bestPx = 196.0f; // 14 px radius
                    for (int ci = 0; ci < static_cast<int>(camList.size()); ++ci) {
                        const auto& cp = camList[static_cast<std::size_t>(ci)];
                        const float horiz = cp.distance * std::cos(cp.pitch);
                        const Vec3 eye{cp.target.x + horiz * std::sin(cp.yaw), cp.target.y + cp.distance * std::sin(cp.pitch), cp.target.z + horiz * std::cos(cp.yaw)};
                        ImVec2 pEye{}, pTgt{};
                        if (ProjectScreen(st, eye, vpOrigin, vpW, vpH, aspect, pEye)) {
                            const float dx = io.MousePos.x - pEye.x, dy = io.MousePos.y - pEye.y;
                            const float d2 = dx * dx + dy * dy;
                            if (d2 <= bestPx) { bestPx = d2; hitCam = ci; }
                        }
                        if (ProjectScreen(st, cp.target, vpOrigin, vpW, vpH, aspect, pTgt)) {
                            const float dx = io.MousePos.x - pTgt.x, dy = io.MousePos.y - pTgt.y;
                            if (dx * dx + dy * dy <= 121.0f) { hitCam = ci; bestPx = 0.0f; }
                        }
                    }
                    if (hitCam >= 0) {
                        st.selectSingleCamera(hitCam, io.KeyShift || io.KeyCtrl);
                        BeginRouteHandleDrag(st, kRouteDragCameraTarget, hitCam, -1, hitWorld);
                        preConsumed = true;
                    } else if (st.activeTool == ViewportTool::CameraPresetTool && !io.KeyShift) {
                        auto before = camList;
                        auto after = before;
                        CameraPreset cp;
                        cp.id = UniqueIdFor(after, "cam_", [](const CameraPreset& c) { return c.id; });
                        cp.name = std::format("镜头预设 {}", after.size() + 1);
                        cp.target = {hitWorld.x, activeTerrain.sampleHeight(hitWorld.x, hitWorld.y), hitWorld.y};
                        cp.distance = st.camera.distance;
                        cp.yaw = st.camera.yawRad;
                        cp.pitch = st.camera.pitchRad;
                        cp.fovDeg = std::clamp(st.camera.fovRad * 180.0f / kPiLocal, 20.0f, 100.0f);
                        cp.transitionSec = 0.6f;
                        after.push_back(cp);
                        const int newIdx = static_cast<int>(after.size()) - 1;
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "视口放置镜头预设 " + cp.id,
                            [&st, after, newIdx]() { st.project.terrain.cameraPresets() = after; st.selectSingleCamera(newIdx); st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.cameraPresets() = before; st.clearSelection(); st.projectDirty = true; }
                        ));
                        st.statusBanner = "已放置镜头预设: " + cp.name + "（点击黄点/目标十字可拖动）";
                        preConsumed = true;
                    }
                }
            }
            st.hoveredGizmoAxis = 0;
            if (!preConsumed && st.routeDragType == 0 && !st.draggingPlacedObj &&
                st.activeTool == ViewportTool::Select && st.hasAnySelection()) {
                const Vec2 gc = st.selectionCenterWorld();
                const float gY = activeTerrain.sampleHeight(gc.x, gc.y);
                st.hoveredGizmoAxis = PickGizmoHandle(st, gc, gY, io.MousePos, vpOrigin, static_cast<float>(vpW), static_cast<float>(vpH), aspect);
                if (st.hoveredGizmoAxis != 0) {
                    ImGui::SetMouseCursor(st.gizmoMode == GizmoMode::Scale ? ImGuiMouseCursor_ResizeAll : ImGuiMouseCursor_Hand);
                    const char* tip = (st.gizmoMode == GizmoMode::Rotate)
                        ? (st.hoveredGizmoAxis == 4 ? "拖动 Yaw 环：旋转朝向" : (st.hoveredGizmoAxis == 5 ? "拖动 Pitch 环：调整俯仰角" : "拖动 Roll 环：调整滚转角"))
                        : (st.gizmoMode == GizmoMode::Scale)
                            ? (st.hoveredGizmoAxis == 7 ? "拖动黄环：整体均匀缩放" : "拖动轴向方块：沿轴向拉动统一缩放模型")
                            : (st.hoveredGizmoAxis == 1 ? "拖动 X 红轴：沿东西向(X)精确平移"
                              : st.hoveredGizmoAxis == 2 ? "拖动 Y 绿轴：装饰物升降高度 / 单位沿视线前后移动" : "拖动 Z 蓝轴：沿南北向(平面Y)精确平移");
                    ImGui::SetTooltip("%s", tip);
                    st.statusBanner = tip;
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        BeginGizmoAxisDrag(st, st.hoveredGizmoAxis, hitWorld, io.MousePos, vpOrigin, static_cast<float>(vpW), static_cast<float>(vpH), aspect);
                        preConsumed = true;
                    }
                }
            } else if (st.draggingPlacedObj && st.activeGizmoAxis != 0) {
                st.hoveredGizmoAxis = st.activeGizmoAxis;
            }

            if (st.activeTool == ViewportTool::Select) {
                float bestD = 1.35f;
                if (st.layerShowUnits && !st.layerLockUnits) {
                    for (int i = 0; i < static_cast<int>(st.project.terrain.unitPlacements().size()); ++i) {
                        const auto& u = st.project.terrain.unitPlacements()[static_cast<std::size_t>(i)];
                        float d = Vec2::distance({u.x, u.y}, hitWorld);
                        if (d < bestD) { bestD = d; st.hoveredUnitIdx = i; }
                    }
                }
                if (st.hoveredUnitIdx < 0 && st.layerShowDoodads && !st.layerLockDoodads) {
                    for (int i = 0; i < static_cast<int>(st.project.terrain.doodads().size()); ++i) {
                        const auto& dd = st.project.terrain.doodads()[static_cast<std::size_t>(i)];
                        float d = Vec2::distance({dd.x, dd.y}, hitWorld);
                        if (d < bestD) { bestD = d; st.hoveredDoodadIdx = i; }
                    }
                }
                if (st.hoveredUnitIdx < 0 && st.hoveredDoodadIdx < 0 && st.layerShowInteractables && !st.layerLockInteractables) {
                    // Pick the nearest interactable inside its grab radius; larger interactables must not shadow smaller ones.
                    float bestInterD = 1e9f;
                    for (int i = 0; i < static_cast<int>(st.project.interactables.size()); ++i) {
                        const auto& in = st.project.interactables[static_cast<std::size_t>(i)];
                        float d = Vec2::distance(in.pos, hitWorld);
                        if (d < std::max(1.65f, in.radius) && d < bestInterD) { bestInterD = d; st.hoveredInteractableIdx = i; }
                    }
                }
                if (st.hoveredUnitIdx < 0 && st.hoveredDoodadIdx < 0 && st.hoveredInteractableIdx < 0 &&
                    st.layerShowItems && !st.layerLockItems) {
                    float bestItemD = 1.1f;
                    for (int i = 0; i < static_cast<int>(st.project.terrain.items().size()); ++i) {
                        const auto& it = st.project.terrain.items()[static_cast<std::size_t>(i)];
                        float d = Vec2::distance({it.x, it.y}, hitWorld);
                        if (d < bestItemD) { bestItemD = d; st.hoveredItemIdx = i; }
                    }
                }

                // Region viewport handles also work in Select mode (WE-style region editing).
                bool regionConsumed = preConsumed;
                if (st.renderOpts.showRegions && !st.layerLockRegions &&
                    st.selectedRegionIdx >= 0 && st.selectedRegionIdx < static_cast<int>(st.project.terrain.regions().size())) {
                    auto& regs = st.project.terrain.regions();
                    auto& sel = regs[static_cast<std::size_t>(st.selectedRegionIdx)];
                    auto projRH = [&](float wx, float wy, ImVec2& o) -> bool {
                        Vec2 sn;
                        if (!st.renderer.worldToScreen({wx, activeTerrain.sampleHeight(wx, wy) + 0.3f, wy}, st.camera, aspect, sn)) return false;
                        o = {vpOrigin.x + sn.x * vpW, vpOrigin.y + sn.y * vpH};
                        return true;
                    };
                    auto handleWorld = [&](int hi, float& wx, float& wy) {
                        wx = (hi == 0 || hi == 6 || hi == 7) ? sel.bounds.minX
                           : (hi == 2 || hi == 3 || hi == 4) ? sel.bounds.maxX
                           : (sel.bounds.minX + sel.bounds.maxX) * 0.5f;
                        wy = (hi == 0 || hi == 1 || hi == 2) ? sel.bounds.minY
                           : (hi == 4 || hi == 5 || hi == 6) ? sel.bounds.maxY
                           : (sel.bounds.minY + sel.bounds.maxY) * 0.5f;
                    };
                    if (st.regionHandleDrag < 0 && !st.regionMoveDrag && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        int handle = -1;
                        for (int hi = 0; hi < 8 && handle < 0; ++hi) {
                            float wx = 0.0f, wy = 0.0f;
                            handleWorld(hi, wx, wy);
                            ImVec2 hp;
                            if (!projRH(wx, wy, hp)) continue;
                            const float dx = io.MousePos.x - hp.x, dy = io.MousePos.y - hp.y;
                            if (dx * dx + dy * dy <= 121.0f) handle = hi;
                        }
                        const bool objectNear = (st.hoveredUnitIdx >= 0 || st.hoveredDoodadIdx >= 0 || st.hoveredInteractableIdx >= 0);
                        if (handle >= 0) {
                            st.regionHandleDrag = handle;
                            st.regionEditBefore = sel.bounds;
                            regionConsumed = true;
                        } else if (!objectNear && !io.KeyShift && sel.bounds.contains(st.applyGridSnap(hitWorld))) {
                            st.regionMoveDrag = true;
                            st.regionEditBefore = sel.bounds;
                            st.regionDragStart = st.applyGridSnap(hitWorld);
                            st.regionMultiEditBefore.clear();
                            if (st.selectedRegions.size() > 1 && st.selectedRegions.contains(st.selectedRegionIdx)) {
                                for (int ri : st.selectedRegions) {
                                    if (ri >= 0 && ri < static_cast<int>(regs.size())) {
                                        st.regionMultiEditBefore.push_back({ri, regs[static_cast<std::size_t>(ri)].bounds});
                                    }
                                }
                            }
                            regionConsumed = true;
                        }
                    }
                    if (st.regionHandleDrag >= 0 || st.regionMoveDrag) {
                        regionConsumed = true;
                        if (st.regionHandleDrag >= 0) {
                            if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                                Rect r = st.regionEditBefore;
                                const Vec2 p = st.applyGridSnap(hitWorld);
                                const int hi = st.regionHandleDrag;
                                if (hi == 0 || hi == 6 || hi == 7) r.minX = std::min(p.x, r.maxX - 0.5f);
                                if (hi == 2 || hi == 3 || hi == 4) r.maxX = std::max(p.x, r.minX + 0.5f);
                                if (hi == 0 || hi == 1 || hi == 2) r.minY = std::min(p.y, r.maxY - 0.5f);
                                if (hi == 4 || hi == 5 || hi == 6) r.maxY = std::max(p.y, r.minY + 0.5f);
                                sel.bounds = r;
                                st.projectDirty = true;
                            } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                                const int idx = st.selectedRegionIdx;
                                const Rect before = st.regionEditBefore;
                                const Rect after = sel.bounds;
                                st.regionHandleDrag = -1;
                                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                                    "缩放区域边界 " + sel.id,
                                    [&st, idx, after]() { auto& v = st.project.terrain.regions(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)].bounds = after; st.projectDirty = true; },
                                    [&st, idx, before]() { auto& v = st.project.terrain.regions(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)].bounds = before; st.projectDirty = true; }
                                ));
                            }
                        } else {
                            if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                                const Vec2 d = st.applyGridSnap(hitWorld) - st.regionDragStart;
                                if (st.regionMultiEditBefore.size() > 1) {
                                    for (const auto& [ri, rb] : st.regionMultiEditBefore) {
                                        if (ri < 0 || ri >= static_cast<int>(regs.size())) continue;
                                        Rect r = rb;
                                        r.minX += d.x; r.maxX += d.x;
                                        r.minY += d.y; r.maxY += d.y;
                                        regs[static_cast<std::size_t>(ri)].bounds = r;
                                    }
                                } else {
                                    Rect r = st.regionEditBefore;
                                    r.minX += d.x; r.maxX += d.x;
                                    r.minY += d.y; r.maxY += d.y;
                                    sel.bounds = r;
                                }
                                st.projectDirty = true;
                            } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                                st.regionMoveDrag = false;
                                if (st.regionMultiEditBefore.size() > 1) {
                                    std::vector<std::pair<int, Rect>> beforeList = st.regionMultiEditBefore;
                                    std::vector<std::pair<int, Rect>> afterList;
                                    afterList.reserve(beforeList.size());
                                    for (const auto& [ri, rb] : beforeList) {
                                        Rect ra = rb;
                                        if (ri >= 0 && ri < static_cast<int>(regs.size())) ra = regs[static_cast<std::size_t>(ri)].bounds;
                                        afterList.push_back({ri, ra});
                                    }
                                    st.regionMultiEditBefore.clear();
                                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                                        std::format("移动 {} 个区域", beforeList.size()),
                                        [&st, afterList]() { auto& v = st.project.terrain.regions(); for (const auto& [ri, r] : afterList) if (ri >= 0 && ri < static_cast<int>(v.size())) v[static_cast<std::size_t>(ri)].bounds = r; st.projectDirty = true; },
                                        [&st, beforeList]() { auto& v = st.project.terrain.regions(); for (const auto& [ri, r] : beforeList) if (ri >= 0 && ri < static_cast<int>(v.size())) v[static_cast<std::size_t>(ri)].bounds = r; st.projectDirty = true; }));
                                } else {
                                    const int idx = st.selectedRegionIdx;
                                    const Rect before = st.regionEditBefore;
                                    const Rect after = sel.bounds;
                                    st.regionMultiEditBefore.clear();
                                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                                        "移动区域 " + sel.id,
                                        [&st, idx, after]() { auto& v = st.project.terrain.regions(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)].bounds = after; st.projectDirty = true; },
                                        [&st, idx, before]() { auto& v = st.project.terrain.regions(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)].bounds = before; st.projectDirty = true; }
                                    ));
                                }
                            }
                        }
                    }
                }

                // Map bounds corner handles: drag playableRect (green) / cameraBounds (gold) corners in the viewport.
                if (!st.pieRunning && st.showMapBoundsOverlay && st.activeTool == ViewportTool::Select &&
                    st.boundsDragTarget == 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    auto effBounds = [&](const Rect& rc) -> Rect {
                        if (rc.maxX - rc.minX > 0.05f && rc.maxY - rc.minY > 0.05f) return rc;
                        return {0.0f, 0.0f, activeTerrain.worldWidth(), activeTerrain.worldHeight()};
                    };
                    const Rect effPlay = effBounds(st.project.playableRect);
                    const Rect effCam = effBounds(st.project.cameraBounds);
                    int hitTarget = 0, hitCorner = -1;
                    float bestD2 = 144.0f; // 12 px grab radius
                    auto testRect = [&](const Rect& rc, int target) {
                        const Vec2 cs[4] = {{rc.minX, rc.minY}, {rc.maxX, rc.minY}, {rc.maxX, rc.maxY}, {rc.minX, rc.maxY}};
                        for (int c = 0; c < 4; ++c) {
                            Vec2 sn;
                            if (!st.renderer.worldToScreen({cs[c].x, activeTerrain.sampleHeight(cs[c].x, cs[c].y) + 0.4f, cs[c].y}, st.camera, aspect, sn)) continue;
                            const ImVec2 hp{vpOrigin.x + sn.x * vpW, vpOrigin.y + sn.y * vpH};
                            const float dx = io.MousePos.x - hp.x, dy = io.MousePos.y - hp.y;
                            const float d2 = dx * dx + dy * dy;
                            if (d2 < bestD2) { bestD2 = d2; hitTarget = target; hitCorner = c; }
                        }
                    };
                    testRect(effCam, 2);
                    testRect(effPlay, 1);
                    if (hitTarget != 0) {
                        st.boundsDragTarget = hitTarget;
                        st.boundsDragCorner = hitCorner;
                        st.boundsDragBefore = (hitTarget == 1) ? effPlay : effCam;
                        if (hitTarget == 1) st.project.playableRect = effPlay;
                        else st.project.cameraBounds = effCam;
                        regionConsumed = true;
                    }
                }
                if (st.boundsDragTarget != 0 && st.boundsDragCorner >= 0) {
                    regionConsumed = true;
                    Rect& target = (st.boundsDragTarget == 1) ? st.project.playableRect : st.project.cameraBounds;
                    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                        Rect r = st.boundsDragBefore;
                        const Vec2 p = st.applyGridSnap(hitWorld);
                        const int c = st.boundsDragCorner;
                        if (c == 0 || c == 3) r.minX = std::min(p.x, r.maxX - 1.0f);
                        if (c == 1 || c == 2) r.maxX = std::max(p.x, r.minX + 1.0f);
                        if (c == 0 || c == 1) r.minY = std::min(p.y, r.maxY - 1.0f);
                        if (c == 2 || c == 3) r.maxY = std::max(p.y, r.minY + 1.0f);
                        target = r;
                        st.projectDirty = true;
                    } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                        const int which = st.boundsDragTarget;
                        const Rect before = st.boundsDragBefore;
                        const Rect after = target;
                        st.boundsDragTarget = 0;
                        st.boundsDragCorner = -1;
                        st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                            which == 1 ? "调整可玩边界" : "调整相机边界",
                            [&st, which, after]() { (which == 1 ? st.project.playableRect : st.project.cameraBounds) = after; st.projectDirty = true; },
                            [&st, which, before]() { (which == 1 ? st.project.playableRect : st.project.cameraBounds) = before; st.projectDirty = true; }));
                    }
                }

                // Viewport region picking: topmost region under the cursor wins. Shift/Ctrl toggles.
                if (!regionConsumed && st.regionPickMode && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    int hitRegion = -1;
                    auto& regionList = st.project.terrain.regions();
                    for (int ri = static_cast<int>(regionList.size()) - 1; ri >= 0; --ri) {
                        if (regionList[static_cast<std::size_t>(ri)].bounds.contains(hitWorld)) { hitRegion = ri; break; }
                    }
                    if (hitRegion >= 0) {
                        const bool additive = io.KeyShift || io.KeyCtrl;
                        if (additive) {
                            if (st.selectedRegions.contains(hitRegion)) st.selectedRegions.erase(hitRegion);
                            else st.selectedRegions.insert(hitRegion);
                        } else {
                            st.clearSelection();
                            st.selectedRegions.insert(hitRegion);
                        }
                        st.selectedRegionIdx = st.selectedRegions.empty() ? -1 : *st.selectedRegions.begin();
                        st.showSelectionInspector = true;
                        regionConsumed = true;
                    }
                }

                // Select / Multi-Select / Marquee / Gizmo Transform
                if (!regionConsumed && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    bool hitObj = (st.hoveredUnitIdx >= 0 || st.hoveredDoodadIdx >= 0 || st.hoveredInteractableIdx >= 0 ||
                                   st.hoveredItemIdx >= 0);
                    if (hitObj) {
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                            st.showSelectionInspector = true;
                            ImGui::SetWindowFocus(kWinSelection);
                        }
                        if (st.hoveredInteractableIdx >= 0 && st.hoveredUnitIdx < 0 && st.hoveredDoodadIdx < 0) {
                            const int iIdx = st.hoveredInteractableIdx;
                            if (io.KeyShift || io.KeyCtrl) {
                                if (st.selectedInteractables.contains(iIdx)) st.selectedInteractables.erase(iIdx);
                                else st.selectedInteractables.insert(iIdx);
                                st.selectedInteractableIdx = st.selectedInteractables.empty() ? -1 : *st.selectedInteractables.begin();
                                st.draggingPlacedObj = false;
                                st.draggingInteractable = false;
                                st.dragStartInteractablePositions.clear();
                                st.dragStartInteractableYaws.clear();
                                st.dragStartInteractableScales.clear();
                            } else {
                                const bool alreadySel = st.selectedInteractables.contains(iIdx) && !st.selectedInteractables.empty();
                                if (!alreadySel) st.selectSingleInteractable(iIdx);
                                else st.selectedInteractableIdx = iIdx;
                                st.draggingPlacedObj = true;
                                st.draggingInteractable = true;
                                st.dragObjStartWorld = hitWorld;
                                st.dragStartMouseScreen = io.MousePos;
                                st.dragStartInteractablePos = st.project.interactables[static_cast<std::size_t>(iIdx)].pos;
                                st.dragStartInteractablePositions.clear();
                                st.dragStartInteractableYaws.clear();
                                st.dragStartInteractableScales.clear();
                                for (int idx : st.selectedInteractables) {
                                    if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) {
                                        const auto& inst = st.project.interactables[static_cast<std::size_t>(idx)];
                                        st.dragStartInteractablePositions.push_back({idx, inst.pos});
                                        st.dragStartInteractableYaws.push_back({idx, inst.yaw});
                                        st.dragStartInteractableScales.push_back({idx, inst.scale});
                                    }
                                }
                                st.dragStartUnitPositions.clear();
                                st.dragStartDoodadPositions.clear();
                                st.dragStartUnitFacings.clear();
                                st.dragStartUnitPitches.clear();
                                st.dragStartUnitRolls.clear();
                                st.dragStartDoodadYaws.clear();
                                st.dragStartDoodadPitches.clear();
                                st.dragStartDoodadRolls.clear();
                                st.dragStartDoodadScales.clear();
                                st.dragStartUnitScales.clear();
                            }
                        } else if (st.hoveredItemIdx >= 0 && st.hoveredUnitIdx < 0 && st.hoveredDoodadIdx < 0 && st.hoveredInteractableIdx < 0) {
                            const int itIdx = st.hoveredItemIdx;
                            if (io.KeyShift || io.KeyCtrl) {
                                if (st.selectedItems.contains(itIdx)) st.selectedItems.erase(itIdx);
                                else st.selectedItems.insert(itIdx);
                                st.selectedItemIdx = st.selectedItems.empty() ? -1 : *st.selectedItems.begin();
                                st.draggingPlacedObj = false;
                                st.draggingInteractable = false;
                            } else {
                                if (!st.selectedItems.contains(itIdx)) SelectSingleItemCleanLocal(st, itIdx);
                                else {
                                    st.selectedItemIdx = itIdx;
                                    st.selectedUnits.clear(); st.selectedPlacedUnitIdx = -1;
                                    st.selectedDoodads.clear(); st.selectedDoodadIdx = -1;
                                    st.selectedInteractables.clear(); st.selectedInteractableIdx = -1;
                                }
                                st.draggingPlacedObj = true;
                            }
                            st.draggingInteractable = false;
                            st.dragObjStartWorld = hitWorld;
                            st.dragStartMouseScreen = io.MousePos;
                            VDrags().itemPositionsBefore.clear();
                            if (st.draggingPlacedObj) {
                                if (itIdx >= 0 && itIdx < static_cast<int>(st.project.terrain.items().size()))
                                    st.dragStartItemPos = {st.project.terrain.items()[static_cast<std::size_t>(itIdx)].x, st.project.terrain.items()[static_cast<std::size_t>(itIdx)].y};
                                for (int si : st.selectedItems) {
                                    if (si >= 0 && si < static_cast<int>(st.project.terrain.items().size()))
                                        VDrags().itemPositionsBefore.push_back({si, {st.project.terrain.items()[static_cast<std::size_t>(si)].x, st.project.terrain.items()[static_cast<std::size_t>(si)].y}});
                                }
                            }
                            st.dragStartInteractablePositions.clear();
                            st.dragStartInteractableYaws.clear();
                            st.dragStartInteractableScales.clear();
                            st.dragStartUnitPositions.clear();
                            st.dragStartDoodadPositions.clear();
                            st.dragStartUnitFacings.clear();
                            st.dragStartUnitPitches.clear();
                            st.dragStartUnitRolls.clear();
                            st.dragStartDoodadYaws.clear();
                            st.dragStartDoodadPitches.clear();
                            st.dragStartDoodadRolls.clear();
                            st.dragStartDoodadScales.clear();
                            st.dragStartUnitScales.clear();
                        } else {
                            ClearItemSelectionLocal(st);
                            VDrags().itemPositionsBefore.clear();
                            st.draggingInteractable = false;
                            st.dragStartInteractablePositions.clear();
                            st.dragStartInteractableYaws.clear();
                            st.dragStartInteractableScales.clear();
                            if (io.KeyShift) {
                                if (st.hoveredUnitIdx >= 0) {
                                    if (st.selectedUnits.contains(st.hoveredUnitIdx)) st.selectedUnits.erase(st.hoveredUnitIdx);
                                    else st.selectedUnits.insert(st.hoveredUnitIdx);
                                    st.selectedPlacedUnitIdx = st.selectedUnits.empty() ? -1 : *st.selectedUnits.begin();
                                } else if (st.hoveredDoodadIdx >= 0) {
                                    if (st.selectedDoodads.contains(st.hoveredDoodadIdx)) st.selectedDoodads.erase(st.hoveredDoodadIdx);
                                    else st.selectedDoodads.insert(st.hoveredDoodadIdx);
                                    st.selectedDoodadIdx = st.selectedDoodads.empty() ? -1 : *st.selectedDoodads.begin();
                                }
                            } else {
                                bool alreadySel = (st.hoveredUnitIdx >= 0 && st.selectedUnits.contains(st.hoveredUnitIdx)) ||
                                                  (st.hoveredDoodadIdx >= 0 && st.selectedDoodads.contains(st.hoveredDoodadIdx));
                                if (!alreadySel) {
                                    if (st.hoveredUnitIdx >= 0) st.selectSingleUnit(st.hoveredUnitIdx);
                                    else st.selectSingleDoodad(st.hoveredDoodadIdx);
                                }
                                ClearItemSelectionLocal(st);
                            }
                            // Begin transform drag for all selected objects
                            st.draggingPlacedObj = true;
                            st.dragObjStartWorld = hitWorld;
                            st.dragStartMouseScreen = io.MousePos;
                            st.dragStartUnitPositions.clear();
                            st.dragStartDoodadPositions.clear();
                            st.dragStartUnitFacings.clear();
                            st.dragStartUnitPitches.clear();
                            st.dragStartUnitRolls.clear();
                            st.dragStartDoodadYaws.clear();
                            st.dragStartDoodadPitches.clear();
                            st.dragStartDoodadRolls.clear();
                            st.dragStartDoodadScales.clear();
                            st.dragStartUnitScales.clear();
                            for (int idx : st.selectedUnits) {
                                if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size())) {
                                    const auto& u = st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)];
                                    st.dragStartUnitPositions.push_back({idx, {u.x, u.y}});
                                    st.dragStartUnitFacings.push_back({idx, u.facing});
                                    st.dragStartUnitPitches.push_back({idx, u.pitch});
                                    st.dragStartUnitRolls.push_back({idx, u.roll});
                                    st.dragStartUnitScales.push_back({idx, u.scale});
                                }
                            }
                            for (int idx : st.selectedDoodads) {
                                if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size())) {
                                    const auto& d = st.project.terrain.doodads()[static_cast<std::size_t>(idx)];
                                    st.dragStartDoodadPositions.push_back({idx, {d.x, d.y}});
                                    st.dragStartDoodadYaws.push_back({idx, d.yaw});
                                    st.dragStartDoodadPitches.push_back({idx, d.pitch});
                                    st.dragStartDoodadRolls.push_back({idx, d.roll});
                                    st.dragStartDoodadScales.push_back({idx, d.scale});
                                }
                            }
                        }
                    } else {
                        if (!io.KeyShift) st.clearSelection();
                        st.marqueeActive = true;
                        st.marqueeStartScreen = io.MousePos;
                        st.marqueeEndScreen = io.MousePos;
                    }
                }
            } else if (st.activeTool == ViewportTool::AddPatrolWaypoint) {
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                    st.selectedPlacedUnitIdx >= 0 &&
                    st.selectedPlacedUnitIdx < static_cast<int>(st.project.terrain.unitPlacements().size())) {
                    int idx = st.selectedPlacedUnitIdx;
                    Vec2 wp = st.applyGridSnap(hitWorld);
                    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                        "添加巡逻路径点",
                        [&st, idx, wp]() {
                            auto& v = st.project.terrain.unitPlacements();
                            if (idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)].patrolWaypoints.push_back(wp);
                            st.projectDirty = true;
                        },
                        [&st, idx]() {
                            auto& v = st.project.terrain.unitPlacements();
                            if (idx < static_cast<int>(v.size()) && !v[static_cast<std::size_t>(idx)].patrolWaypoints.empty())
                                v[static_cast<std::size_t>(idx)].patrolWaypoints.pop_back();
                            st.projectDirty = true;
                        }
                    ));
                }
            } else if (st.activeTool == ViewportTool::DrawRegion && !st.layerLockRegions) {
                auto& regs = st.project.terrain.regions();
                auto projectHandle = [&](const RegionDef& r, int hi, ImVec2& out) -> bool {
                    float wx = r.bounds.minX, wy = r.bounds.minY;
                    switch (hi) {
                        case 0: wx = r.bounds.minX; wy = r.bounds.minY; break; // NW
                        case 1: wx = (r.bounds.minX + r.bounds.maxX) * 0.5f; wy = r.bounds.minY; break;
                        case 2: wx = r.bounds.maxX; wy = r.bounds.minY; break;
                        case 3: wx = r.bounds.maxX; wy = (r.bounds.minY + r.bounds.maxY) * 0.5f; break;
                        case 4: wx = r.bounds.maxX; wy = r.bounds.maxY; break;
                        case 5: wx = (r.bounds.minX + r.bounds.maxX) * 0.5f; wy = r.bounds.maxY; break;
                        case 6: wx = r.bounds.minX; wy = r.bounds.maxY; break;
                        default: wx = r.bounds.minX; wy = (r.bounds.minY + r.bounds.maxY) * 0.5f; break;
                    }
                    Vec2 sn;
                    if (!st.renderer.worldToScreen({wx, st.project.terrain.sampleHeight(wx, wy) + 0.3f, wy}, st.camera, aspect, sn)) return false;
                    out = {vpOrigin.x + sn.x * vpW, vpOrigin.y + sn.y * vpH};
                    return true;
                };
                auto hitRegionHandle = [&](const RegionDef& r) -> int {
                    for (int hi = 0; hi < 8; ++hi) {
                        ImVec2 hp;
                        if (!projectHandle(r, hi, hp)) continue;
                        const float dx = io.MousePos.x - hp.x, dy = io.MousePos.y - hp.y;
                        if (dx * dx + dy * dy <= 121.0f) return hi;
                    }
                    return -1;
                };
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    int handle = -1;
                    bool insideSelected = false;
                    if (st.selectedRegionIdx >= 0 && st.selectedRegionIdx < static_cast<int>(regs.size())) {
                        const auto& sel = regs[static_cast<std::size_t>(st.selectedRegionIdx)];
                        handle = hitRegionHandle(sel);
                        insideSelected = sel.bounds.contains(st.applyGridSnap(hitWorld));
                    }
                    if (handle >= 0) {
                        st.regionHandleDrag = handle;
                        st.regionEditBefore = regs[static_cast<std::size_t>(st.selectedRegionIdx)].bounds;
                    } else if (insideSelected && !io.KeyShift) {
                        st.regionMoveDrag = true;
                        st.regionEditBefore = regs[static_cast<std::size_t>(st.selectedRegionIdx)].bounds;
                        st.regionDragStart = st.applyGridSnap(hitWorld);
                    } else {
                        st.regionDragging = true;
                        st.regionDragStart = st.applyGridSnap(hitWorld);
                        st.regionDragEnd = st.regionDragStart;
                    }
                } else if (st.regionHandleDrag >= 0 && st.selectedRegionIdx >= 0 &&
                           st.selectedRegionIdx < static_cast<int>(regs.size())) {
                    auto& sel = regs[static_cast<std::size_t>(st.selectedRegionIdx)];
                    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                        Rect r = st.regionEditBefore;
                        const Vec2 p = st.applyGridSnap(hitWorld);
                        const int hi = st.regionHandleDrag;
                        if (hi == 0 || hi == 6 || hi == 7) r.minX = std::min(p.x, r.maxX - 0.5f);
                        if (hi == 2 || hi == 3 || hi == 4) r.maxX = std::max(p.x, r.minX + 0.5f);
                        if (hi == 0 || hi == 1 || hi == 2) r.minY = std::min(p.y, r.maxY - 0.5f);
                        if (hi == 4 || hi == 5 || hi == 6) r.maxY = std::max(p.y, r.minY + 0.5f);
                        sel.bounds = r;
                        st.projectDirty = true;
                    } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                        const int idx = st.selectedRegionIdx;
                        const Rect before = st.regionEditBefore;
                        const Rect after = sel.bounds;
                        st.regionHandleDrag = -1;
                        st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                            "缩放区域边界 " + sel.id,
                            [&st, idx, after]() { auto& v = st.project.terrain.regions(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)].bounds = after; st.projectDirty = true; },
                            [&st, idx, before]() { auto& v = st.project.terrain.regions(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)].bounds = before; st.projectDirty = true; }
                        ));
                    }
                } else if (st.regionMoveDrag && st.selectedRegionIdx >= 0 &&
                           st.selectedRegionIdx < static_cast<int>(regs.size())) {
                    auto& sel = regs[static_cast<std::size_t>(st.selectedRegionIdx)];
                    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                        const Vec2 d = st.applyGridSnap(hitWorld) - st.regionDragStart;
                        Rect r = st.regionEditBefore;
                        r.minX += d.x; r.maxX += d.x;
                        r.minY += d.y; r.maxY += d.y;
                        sel.bounds = r;
                        st.projectDirty = true;
                    } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                        const int idx = st.selectedRegionIdx;
                        const Rect before = st.regionEditBefore;
                        const Rect after = sel.bounds;
                        st.regionMoveDrag = false;
                        st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                            "移动区域 " + sel.id,
                            [&st, idx, after]() { auto& v = st.project.terrain.regions(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)].bounds = after; st.projectDirty = true; },
                            [&st, idx, before]() { auto& v = st.project.terrain.regions(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)].bounds = before; st.projectDirty = true; }
                        ));
                    }
                } else if (st.regionDragging && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    st.regionDragEnd = st.applyGridSnap(hitWorld);
                } else if (st.regionDragging && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    st.regionDragging = false;
                    Vec2 endP = st.applyGridSnap(hitWorld);
                    Rect r{std::min(st.regionDragStart.x, endP.x), std::min(st.regionDragStart.y, endP.y),
                           std::max(st.regionDragStart.x, endP.x), std::max(st.regionDragStart.y, endP.y)};
                    if (r.maxX - r.minX > 0.5f && r.maxY - r.minY > 0.5f) {
                        RegionDef rd;
                        int suffix = static_cast<int>(st.project.terrain.regions().size()) + 1;
                        for (;; ++suffix) {
                            std::string candidate = "region.custom_" + std::to_string(suffix);
                            bool taken = false;
                            for (const auto& er : st.project.terrain.regions()) {
                                if (er.id == candidate) { taken = true; break; }
                            }
                            if (!taken) { rd.id = candidate; break; }
                        }
                        rd.name = "自定义区域 " + std::to_string(st.project.terrain.regions().size() + 1);
                        rd.bounds = r;
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "绘制矩形区域 " + rd.id,
                            [&st, rd]() { st.project.terrain.regions().push_back(rd); st.selectedRegionIdx = static_cast<int>(st.project.terrain.regions().size()) - 1; st.projectDirty = true; },
                            [&st]() { if (!st.project.terrain.regions().empty()) st.project.terrain.regions().pop_back(); st.selectedRegionIdx = -1; st.projectDirty = true; }
                        ));
                    }
                }
            } else if (st.activeTool == ViewportTool::DrawWaterBody) {
                // Click inside an existing local water body selects + drags it; drag on empty ground draws a new rectangle.
                int hitWb = -1;
                for (int i = static_cast<int>(st.project.terrain.waterBodies().size()) - 1; i >= 0; --i) {
                    if (st.project.terrain.waterBodies()[static_cast<std::size_t>(i)].bounds.contains(hitWorld)) { hitWb = i; break; }
                }
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    if (hitWb >= 0 && st.routeDragType == 0) {
                        st.selectedWaterBodyIdx = hitWb;
                        BeginRouteHandleDrag(st, kRouteDragWaterBodyMove, hitWb, -1, hitWorld);
                    } else {
                        st.waterBodyDragActive = true;
                        st.waterBodyDragStart = st.applyGridSnap(hitWorld);
                        st.waterBodyDragEnd = st.waterBodyDragStart;
                    }
                } else if (st.waterBodyDragActive && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    st.waterBodyDragEnd = st.applyGridSnap(hitWorld);
                } else if (st.waterBodyDragActive && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    st.waterBodyDragActive = false;
                    Vec2 e = st.applyGridSnap(hitWorld);
                    Rect r{std::min(st.waterBodyDragStart.x, e.x), std::min(st.waterBodyDragStart.y, e.y),
                           std::max(st.waterBodyDragStart.x, e.x), std::max(st.waterBodyDragStart.y, e.y)};
                    if (r.maxX - r.minX > 0.5f && r.maxY - r.minY > 0.5f) {
                        const auto before = st.project.terrain.waterBodies();
                        auto after = before;
                        WaterBodyDef wb;
                        wb.id = UniqueIdFor(after, "wb.", [](const WaterBodyDef& w) { return w.id; });
                        wb.bounds = r;
                        const Vec2 ctr = r.center();
                        wb.surfaceLevel = st.project.terrain.sampleHeight(ctr.x, ctr.y) + st.waterBodyHeightOffset;
                        wb.kind = static_cast<uint8_t>(st.waterBodyDefaultKind == 1 ? 1 : 0);
                        wb.color = (wb.kind == 1) ? Color4{1.0f, 0.36f, 0.08f, 0.90f} : st.newWaterColor;
                        wb.blocksGroundWhenDeep = true;
                        after.push_back(wb);
                        const int newIdx = static_cast<int>(after.size()) - 1;
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "创建局部水体 " + wb.id,
                            [&st, after, newIdx]() { st.project.terrain.waterBodies() = after; st.selectedWaterBodyIdx = newIdx; st.project.terrain.rebuildWalkabilityFromCliffs(); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.waterBodies() = before; st.selectedWaterBodyIdx = -1; st.project.terrain.rebuildWalkabilityFromCliffs(); st.renderer.uploadTerrain(st.project.terrain); st.projectDirty = true; }
                        ));
                        st.project.terrain.rebuildWalkabilityFromCliffs();
                        st.renderer.uploadTerrain(st.project.terrain);
                        st.selectedWaterBodyIdx = newIdx;
                        st.projectDirty = true;
                        st.statusBanner = std::format("已创建局部{} {}（水面 {:.2f}m）", wb.kind == 1 ? "熔岩" : "水域", wb.id, wb.surfaceLevel);
                    }
                }
            } else if (st.activeTool == ViewportTool::PlacePointLight) {
                int hoverLight = -1;
                float bestPx2 = 14.0f * 14.0f;
                const auto& pls = st.project.terrain.pointLights();
                for (int i = 0; i < static_cast<int>(pls.size()); ++i) {
                    const auto& pl = pls[static_cast<std::size_t>(i)];
                    ImVec2 sp{};
                    if (ProjectScreen(st, {pl.pos.x, st.project.terrain.sampleHeight(pl.pos.x, pl.pos.y) + pl.heightOffset, pl.pos.y}, vpOrigin, vpW, vpH, aspect, sp)) {
                        const float d2 = (sp.x - io.MousePos.x) * (sp.x - io.MousePos.x) + (sp.y - io.MousePos.y) * (sp.y - io.MousePos.y);
                        if (d2 < bestPx2) { bestPx2 = d2; hoverLight = i; }
                    }
                }
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    if (hoverLight >= 0 && st.routeDragType == 0) {
                        st.selectedPointLightIdx = hoverLight;
                        BeginRouteHandleDrag(st, kRouteDragPointLightMove, hoverLight, -1, hitWorld);
                    } else if (st.routeDragType == 0) {
                        const auto before = pls;
                        auto after = before;
                        PointLightDef pl;
                        pl.id = UniqueIdFor(after, "pl.", [](const PointLightDef& p) { return p.id; });
                        pl.pos = st.applyGridSnap(hitWorld);
                        pl.heightOffset = st.newLightHeightOffset;
                        pl.color = st.newLightColor;
                        pl.radius = st.newLightRadius;
                        pl.intensity = st.newLightIntensity;
                        after.push_back(pl);
                        const int newIdx = static_cast<int>(after.size()) - 1;
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "放置点光源 " + pl.id,
                            [&st, after, newIdx]() { st.project.terrain.pointLights() = after; st.selectedPointLightIdx = newIdx; st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.pointLights() = before; st.selectedPointLightIdx = -1; st.projectDirty = true; }
                        ));
                        st.selectedPointLightIdx = newIdx;
                        st.projectDirty = true;
                        st.statusBanner = "已放置点光源 " + pl.id + "（点击光球标记可拖动位置）";
                    }
                } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hoverLight >= 0) {
                    const auto before = pls;
                    auto after = before;
                    const std::string deletedId = after[static_cast<std::size_t>(hoverLight)].id;
                    after.erase(after.begin() + hoverLight);
                    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                        "删除点光源 " + deletedId,
                        [&st, after]() { st.project.terrain.pointLights() = after; st.selectedPointLightIdx = -1; st.projectDirty = true; },
                        [&st, before]() { st.project.terrain.pointLights() = before; st.projectDirty = true; }
                    ));
                    st.selectedPointLightIdx = -1;
                    st.statusBanner = "已删除点光源 " + deletedId;
                }
            } else if (st.activeTool == ViewportTool::PlaceAmbientEmitter) {
                int hoverEm = -1;
                float bestPx2 = 16.0f * 16.0f;
                const auto& aes = st.project.terrain.ambientEmitters();
                for (int i = 0; i < static_cast<int>(aes.size()); ++i) {
                    const auto& em = aes[static_cast<std::size_t>(i)];
                    ImVec2 sp{};
                    if (ProjectScreen(st, {em.pos.x, st.project.terrain.sampleHeight(em.pos.x, em.pos.y) + em.heightOffset, em.pos.y}, vpOrigin, vpW, vpH, aspect, sp)) {
                        const float d2 = (sp.x - io.MousePos.x) * (sp.x - io.MousePos.x) + (sp.y - io.MousePos.y) * (sp.y - io.MousePos.y);
                        if (d2 < bestPx2) { bestPx2 = d2; hoverEm = i; }
                    }
                }
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    if (hoverEm >= 0 && st.routeDragType == 0) {
                        st.selectedAmbientEmitterIdx = hoverEm;
                        BeginRouteHandleDrag(st, kRouteDragAmbientMove, hoverEm, -1, hitWorld);
                    } else if (st.routeDragType == 0) {
                        const auto before = aes;
                        auto after = before;
                        const auto& tpl = VDrags().emitterTemplate;
                        AmbientEmitterDef em = tpl;
                        em.id = UniqueIdFor(after, "ae.", [](const AmbientEmitterDef& e) { return e.id; });
                        em.pos = st.applyGridSnap(hitWorld);
                        if (em.clipId.empty()) em.clipId = "amb.wind";
                        after.push_back(em);
                        const int newIdx = static_cast<int>(after.size()) - 1;
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "放置环境声源 " + em.id,
                            [&st, after, newIdx]() { st.project.terrain.ambientEmitters() = after; st.selectedAmbientEmitterIdx = newIdx; st.projectDirty = true; },
                            [&st, before]() { st.project.terrain.ambientEmitters() = before; st.selectedAmbientEmitterIdx = -1; st.projectDirty = true; }
                        ));
                        st.selectedAmbientEmitterIdx = newIdx;
                        st.projectDirty = true;
                        st.statusBanner = "已放置环境声源 " + em.id + " (" + em.clipId + ")";
                    }
                }
            } else if (st.activeTool == ViewportTool::MeasureTool) {
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    Vec2 p = st.applyGridSnap(hitWorld);
                    if (st.measurePoints.empty() || Vec2::distance(st.measurePoints.back(), p) >= 0.1f) {
                        st.measurePoints.push_back(p);
                        st.statusBanner = std::format("测量点 #{} ({:.1f}, {:.1f})", st.measurePoints.size(), p.x, p.y);
                    }
                }
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Right) && !ImGui::IsMouseDragging(ImGuiMouseButton_Right, 4.0f)) {
                    if (!st.measurePoints.empty()) st.measurePoints.pop_back();
                }
            } else if (st.activeTool == ViewportTool::PathTestTool) {
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    Vec2 p = st.applyGridSnap(hitWorld);
                    if (st.pathTestPoints.size() < 2) st.pathTestPoints.push_back(p);
                    else st.pathTestPoints = {p};
                    ComputePathTestNow(st);
                    st.statusBanner = st.pathTestPoints.size() < 2
                        ? std::format("已设寻路起点 ({:.1f}, {:.1f})，请点击终点", p.x, p.y)
                        : std::format("寻路实测完成：{}（路径点 {}）", st.pathTestReachable ? "可达" : "不可达", st.pathTestResult.size());
                }
            } else if (st.activeTool == ViewportTool::PickRouteTool) {
                if (!st.multiPointDrawActive && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    int uIdx = st.selectedPlacedUnitIdx;
                    // Prefer a unit clicked directly on the ground if any within 2m.
                    float bestD = 2.0f;
                    for (int i = 0; i < static_cast<int>(st.project.terrain.unitPlacements().size()); ++i) {
                        const auto& u = st.project.terrain.unitPlacements()[static_cast<std::size_t>(i)];
                        const float d = Vec2::distance({u.x, u.y}, hitWorld);
                        if (d < bestD) { bestD = d; uIdx = i; }
                    }
                    if (uIdx >= 0 && uIdx < static_cast<int>(st.project.terrain.unitPlacements().size()))
                        StartUnitPatrolRouteDraw(st, uIdx);
                    else
                        st.statusBanner = "请先选中一个单位（在 Select 下点击单位后切回画线工具）";
                }
            } else if (st.activeTool == ViewportTool::PlaceStartLocation) {
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    st.project.ensureDefaultPlayerSlots();
                    auto slots = st.project.playerSlots;
                    if (!slots.empty()) {
                        const int idx = std::clamp(st.selectedPlayerSlot, 0, static_cast<int>(slots.size()) - 1);
                        const auto before = slots;
                        slots[static_cast<std::size_t>(idx)].startPos = st.applyGridSnap(hitWorld);
                        auto after = slots;
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "设置玩家 " + std::to_string(slots[static_cast<std::size_t>(idx)].id) + " 出生点",
                            [&st, after]() { st.project.playerSlots = after; st.projectDirty = true; },
                            [&st, before]() { st.project.playerSlots = before; st.projectDirty = true; }
                        ));
                        st.statusBanner = std::format("玩家 P{} 出生点已设为 ({:.1f}, {:.1f})",
                                                      slots[static_cast<std::size_t>(idx)].id,
                                                      slots[static_cast<std::size_t>(idx)].startPos.x,
                                                      slots[static_cast<std::size_t>(idx)].startPos.y);
                    }
                }
            } else if (st.activeTool == ViewportTool::HeightRamp) {
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    st.rampDragging = true;
                    st.rampDragStart = hitWorld;
                    st.rampDragEnd = hitWorld;
                } else if (st.rampDragging && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    st.rampDragEnd = hitWorld;
                } else if (st.rampDragging && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    st.rampDragging = false;
                    auto before = st.project.terrain.captureGridSnapshot();
                    st.project.terrain.applyRampBrush(st.rampDragStart, hitWorld, st.rampHalfWidth);
                    auto delta = st.project.terrain.captureGridDelta(before);
                    if (!delta.empty()) {
                        st.renderer.uploadTerrainRegion(st.project.terrain, delta.minWorldX, delta.minWorldY, delta.maxWorldX, delta.maxWorldY);
                        st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                            "绘制地形斜坡",
                            [&st, delta]() { st.project.terrain.applyGridDelta(delta, true); st.renderer.uploadTerrainRegion(st.project.terrain, delta.minWorldX, delta.minWorldY, delta.maxWorldX, delta.maxWorldY); st.projectDirty = true; },
                            [&st, delta]() { st.project.terrain.applyGridDelta(delta, false); st.renderer.uploadTerrainRegion(st.project.terrain, delta.minWorldX, delta.minWorldY, delta.maxWorldX, delta.maxWorldY); st.projectDirty = true; }
                        ));
                        st.projectDirty = true;
                    }
                }
            } else if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                bool isBrush = (st.activeTool >= ViewportTool::HeightRaise && st.activeTool <= ViewportTool::PathingAirOnly);
                if (isBrush && !st.terrainStrokeActive) {
                    st.terrainStrokeActive = true;
                    st.terrainStrokeBefore = st.project.terrain.captureGridSnapshot();
                    st.noiseStrokeSeed = st.noiseStrokeSeed * 1664525u + 1013904223u;
                }
                bool terrainChanged = false;
                float strength = std::clamp(st.brushStrength, 0.05f, 1.0f);
                switch (st.activeTool) {
                    case ViewportTool::HeightRaise:
                        st.project.terrain.applyHeightBrushEx(hitWorld.x, hitWorld.y, st.brushRadius, 3.8f * strength * dt, st.brushHardness);
                        terrainChanged = true; break;
                    case ViewportTool::HeightLower:
                        st.project.terrain.applyHeightBrushEx(hitWorld.x, hitWorld.y, st.brushRadius, -3.8f * strength * dt, st.brushHardness);
                        terrainChanged = true; break;
                    case ViewportTool::HeightSmooth:
                        st.project.terrain.applySmoothBrush(hitWorld.x, hitWorld.y, st.brushRadius, std::clamp(strength * 0.85f, 0.05f, 1.0f));
                        terrainChanged = true; break;
                    case ViewportTool::HeightFlatten:
                        st.project.terrain.applyFlattenBrush(hitWorld.x, hitWorld.y, st.brushRadius, st.flattenTargetHeight, std::clamp(strength * 0.85f, 0.05f, 1.0f));
                        terrainChanged = true; break;
                    case ViewportTool::HeightNoise:
                        st.project.terrain.applyNoiseBrush(hitWorld.x, hitWorld.y, st.brushRadius, st.noiseAmplitude * strength * dt * 8.0f, st.noiseStrokeSeed);
                        terrainChanged = true; break;
                    case ViewportTool::CliffRaise:
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { st.project.terrain.applyCliffDeltaBrush(hitWorld.x, hitWorld.y, st.brushRadius, +1); terrainChanged = true; }
                        break;
                    case ViewportTool::CliffLower:
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { st.project.terrain.applyCliffDeltaBrush(hitWorld.x, hitWorld.y, st.brushRadius, -1); terrainChanged = true; }
                        break;
                    case ViewportTool::CliffLevel2:
                        st.project.terrain.applyCliffBrush(hitWorld.x, hitWorld.y, st.brushRadius,
                                                           static_cast<uint8_t>(std::clamp(st.cliffTargetLevel, 0, 4)));
                        terrainChanged = true; break;
                    case ViewportTool::CliffFlat:
                        st.project.terrain.applyCliffBrush(hitWorld.x, hitWorld.y, st.brushRadius, 0); terrainChanged = true; break;
                    case ViewportTool::SplatGrass:
                        st.project.terrain.applySplatBrush(hitWorld.x, hitWorld.y, st.brushRadius, 0, 4.5f * strength * dt); terrainChanged = true; break;
                    case ViewportTool::SplatDirt:
                        st.project.terrain.applySplatBrush(hitWorld.x, hitWorld.y, st.brushRadius, 1, 4.5f * strength * dt); terrainChanged = true; break;
                    case ViewportTool::SplatStone:
                        st.project.terrain.applySplatBrush(hitWorld.x, hitWorld.y, st.brushRadius, 2, 4.5f * strength * dt); terrainChanged = true; break;
                    case ViewportTool::SplatSnow:
                        st.project.terrain.applySplatBrush(hitWorld.x, hitWorld.y, st.brushRadius, 3, 4.5f * strength * dt); terrainChanged = true; break;
                    case ViewportTool::SplatAutumn:
                        st.project.terrain.applySplatBrush(hitWorld.x, hitWorld.y, st.brushRadius, 4, 4.5f * strength * dt); terrainChanged = true; break;
                    case ViewportTool::SplatMoss:
                        st.project.terrain.applySplatBrush(hitWorld.x, hitWorld.y, st.brushRadius, 5, 4.5f * strength * dt); terrainChanged = true; break;
                    case ViewportTool::SplatScorch:
                        st.project.terrain.applySplatBrush(hitWorld.x, hitWorld.y, st.brushRadius, 6, 4.5f * strength * dt); terrainChanged = true; break;
                    case ViewportTool::SplatIce:
                        st.project.terrain.applySplatBrush(hitWorld.x, hitWorld.y, st.brushRadius, 7, 4.5f * strength * dt); terrainChanged = true; break;
                    case ViewportTool::PaintBlight:
                        st.project.terrain.applyBlightBrush(hitWorld.x, hitWorld.y, st.brushRadius, true); terrainChanged = true; break;
                    case ViewportTool::ClearBlight:
                        st.project.terrain.applyBlightBrush(hitWorld.x, hitWorld.y, st.brushRadius, false); terrainChanged = true; break;
                    case ViewportTool::BlockPath:
                        st.project.terrain.applyBlockBrush(hitWorld.x, hitWorld.y, st.brushRadius, true); terrainChanged = true; break;
                    case ViewportTool::UnblockPath:
                        st.project.terrain.applyBlockBrush(hitWorld.x, hitWorld.y, st.brushRadius, false); terrainChanged = true; break;
                    case ViewportTool::PathingWater:
                        st.project.terrain.applyPathingBrush(hitWorld.x, hitWorld.y, st.brushRadius,
                                                             PathingFlags::Water, true);
                        terrainChanged = true; break;
                    case ViewportTool::PathingShallowWater:
                        st.project.terrain.applyPathingBrush(hitWorld.x, hitWorld.y, st.brushRadius,
                                                             PathingFlags::Water | PathingFlags::Ground, true);
                        terrainChanged = true; break;
                    case ViewportTool::PathingGround:
                        st.project.terrain.applyPathingBrush(hitWorld.x, hitWorld.y, st.brushRadius, PathingFlags::Ground, true);
                        terrainChanged = true; break;
                    case ViewportTool::PathingNoBuild:
                        st.project.terrain.applyPathingBrush(hitWorld.x, hitWorld.y, st.brushRadius,
                                                             PathingFlags::Ground | PathingFlags::NoBuild, true);
                        terrainChanged = true; break;
                    case ViewportTool::PathingAirOnly:
                        st.project.terrain.applyPathingBrush(hitWorld.x, hitWorld.y, st.brushRadius,
                                                             PathingFlags::AirOnly, true);
                        terrainChanged = true; break;
                    case ViewportTool::PlaceUnit:
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !st.layerLockUnits) {
                            Vec2 p = st.applyGridSnap(hitWorld);
                            const float yaw = st.unitRandomYaw
                                ? st.nextRandomFloat(-kPiLocal, kPiLocal)
                                : st.applyAngleSnap(st.placementYaw);
                            UnitPlacement up{st.placeUnitProto, st.placeUnitOwner, p.x, p.y, yaw};
                            if (st.unitRandomScale) {
                                up.scale = st.nextRandomFloat(std::min(st.unitScaleMin, st.unitScaleMax),
                                                              std::max(st.unitScaleMin, st.unitScaleMax));
                            }
                            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                "摆放单位 " + up.protoId,
                                [&st, up]() { st.project.terrain.unitPlacements().push_back(up); st.selectSingleUnit(static_cast<int>(st.project.terrain.unitPlacements().size()) - 1); st.projectDirty = true; },
                                [&st]() { if (!st.project.terrain.unitPlacements().empty()) st.project.terrain.unitPlacements().pop_back(); st.clearSelection(); st.projectDirty = true; }
                            ));
                        }
                        break;
                    case ViewportTool::PlaceDoodad:
                        if (!st.layerLockDoodads) {
                            bool shouldPlace = ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
                                               (st.doodadBatchBrush && Vec2::distance(hitWorld, st.lastBatchDoodadPos) >= st.doodadBatchSpacing);
                            if (shouldPlace) {
                                Vec2 p = st.applyGridSnap(hitWorld);
                                DoodadPlacement dp = MakePaletteDoodadPlacement(st, st.placeDoodadProto.empty() ? st.placeDoodadKind : st.placeDoodadProto, p);
                                st.lastBatchDoodadPos = hitWorld;
                                if (st.doodadBatchBrush) {
                                    // Batch brush: defer full-map walkability rebuild & coalesce into one undo step on mouse release.
                                    st.doodadBatchStrokeActive = true;
                                    st.project.terrain.doodads().push_back(dp);
                                    st.doodadBatchPlaced.push_back(std::move(dp));
                                    st.projectDirty = true;
                                } else {
                                    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                                        "摆放装饰物 " + dp.kind,
                                        [&st, dp]() { st.project.terrain.doodads().push_back(dp); st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; },
                                        [&st]() { if (!st.project.terrain.doodads().empty()) st.project.terrain.doodads().pop_back(); st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; }
                                    ));
                                }
                            }
                        }
                        break;
                    case ViewportTool::PlaceDestructible:
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                            st.placeDestructibleAt(st.placeDestructibleProto, hitWorld,
                                                   "摆放可破坏物 " + st.placeDestructibleProto);
                        }
                        break;
                    case ViewportTool::PlaceItem:
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !st.placeItemProto.empty()) {
                            Vec2 p = st.applyGridSnap(hitWorld);
                            ItemPlacement ip{st.placeItemProto, p.x, p.y};
                            st.project.terrain.items().push_back(ip);
                            st.selectedItemIdx = static_cast<int>(st.project.terrain.items().size()) - 1;
                            st.projectDirty = true;
                            st.statusBanner = std::format("已摆放地面物品 {} @ ({:.1f}, {:.1f})", ip.protoId, ip.x, ip.y);
                            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                                "摆放地面物品 " + ip.protoId,
                                [&st, ip]() { st.project.terrain.items().push_back(ip); st.projectDirty = true; },
                                [&st]() { if (!st.project.terrain.items().empty()) st.project.terrain.items().pop_back(); st.projectDirty = true; }
                            ));
                        }
                        break;
                    default: break;
                }
                if (terrainChanged) {
                    const float pad = st.brushRadius + st.project.terrain.tileSize() * 2.0f;
                    st.renderer.uploadTerrainRegion(st.project.terrain,
                                                    hitWorld.x - pad, hitWorld.y - pad,
                                                    hitWorld.x + pad, hitWorld.y + pad);
                }
            }
        }
    }

    // Complete / Update Drag Transform (works even if mouse briefly leaves viewport)
    if (!st.pieRunning && st.draggingPlacedObj) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            // A plain click (no real drag) must not snap the object to the grid: only write back
            // transforms once the cursor actually moved past the click threshold.
            const float dragPx = std::hypot(io.MousePos.x - st.dragStartMouseScreen.x, io.MousePos.y - st.dragStartMouseScreen.y);
            if (st.activeGizmoAxis != 0) {
                UpdateGizmoAxisDragLive(st, io.MousePos, vpOrigin, static_cast<float>(vpW), static_cast<float>(vpH), aspect);
            } else if (dragPx > 3.0f && st.gizmoMode == GizmoMode::Translate && st.lastCursorHit) {
                Vec2 delta = st.lastCursorWorld - st.dragObjStartWorld;
                for (const auto& [idx, p0] : st.dragStartUnitPositions) {
                    if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size())) {
                        Vec2 np = st.applyGridSnap(p0 + delta);
                        st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)].x = np.x;
                        st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)].y = np.y;
                    }
                }
                for (const auto& [idx, p0] : st.dragStartDoodadPositions) {
                    if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size())) {
                        Vec2 np = st.applyGridSnap(p0 + delta);
                        st.project.terrain.doodads()[static_cast<std::size_t>(idx)].x = np.x;
                        st.project.terrain.doodads()[static_cast<std::size_t>(idx)].y = np.y;
                    }
                }
                if (st.draggingInteractable) {
                    if (!st.dragStartInteractablePositions.empty()) {
                        for (const auto& [idx, p0] : st.dragStartInteractablePositions) {
                            if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) {
                                st.project.interactables[static_cast<std::size_t>(idx)].pos = st.applyGridSnap(p0 + delta);
                            }
                        }
                    } else if (st.selectedInteractableIdx >= 0 &&
                               st.selectedInteractableIdx < static_cast<int>(st.project.interactables.size())) {
                        st.project.interactables[static_cast<std::size_t>(st.selectedInteractableIdx)].pos =
                            st.applyGridSnap(st.dragStartInteractablePos + delta);
                    }
                }
                if (!VDrags().itemPositionsBefore.empty() && st.dragStartUnitPositions.empty() && st.dragStartDoodadPositions.empty() &&
                    st.dragStartInteractablePositions.empty() && !st.draggingInteractable) {
                    for (const auto& [ii, p0] : VDrags().itemPositionsBefore) {
                        if (ii >= 0 && ii < static_cast<int>(st.project.terrain.items().size())) {
                            Vec2 np = st.applyGridSnap(p0 + delta);
                            st.project.terrain.items()[static_cast<std::size_t>(ii)].x = np.x;
                            st.project.terrain.items()[static_cast<std::size_t>(ii)].y = np.y;
                        }
                    }
                }
            } else if (st.gizmoMode == GizmoMode::Rotate) {
                // Yaw by default; Alt = pitch (vertical drag), Ctrl = roll (horizontal drag).
                const bool editPitch = io.KeyAlt;
                const bool editRoll = io.KeyCtrl && !io.KeyAlt;
                const float dYaw = (io.MousePos.x - st.dragStartMouseScreen.x) * 0.015f;
                const float dPitch = (io.MousePos.y - st.dragStartMouseScreen.y) * 0.010f;
                const float dRoll = (io.MousePos.x - st.dragStartMouseScreen.x) * 0.015f;
                if (!editPitch && !editRoll) {
                    for (const auto& [idx, f0] : st.dragStartUnitFacings) {
                        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size()))
                            st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)].facing = st.applyAngleSnap(f0 + dYaw);
                    }
                    for (const auto& [idx, y0] : st.dragStartDoodadYaws) {
                        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size()))
                            st.project.terrain.doodads()[static_cast<std::size_t>(idx)].yaw = st.applyAngleSnap(y0 + dYaw);
                    }
                    if (st.draggingInteractable) {
                        for (const auto& [idx, y0] : st.dragStartInteractableYaws) {
                            if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size()))
                                st.project.interactables[static_cast<std::size_t>(idx)].yaw = st.applyAngleSnap(y0 + dYaw);
                        }
                    }
                } else if (editPitch) {
                    constexpr float kLimit = 1.5533431f; // 89 degrees
                    for (const auto& [idx, p0] : st.dragStartUnitPitches) {
                        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size()))
                            st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)].pitch = std::clamp(p0 + dPitch, -kLimit, kLimit);
                    }
                    for (const auto& [idx, p0] : st.dragStartDoodadPitches) {
                        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size()))
                            st.project.terrain.doodads()[static_cast<std::size_t>(idx)].pitch = std::clamp(p0 + dPitch, -kLimit, kLimit);
                    }
                } else {
                    for (const auto& [idx, r0] : st.dragStartUnitRolls) {
                        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size()))
                            st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)].roll = std::clamp(r0 + dRoll, -3.1415926f, 3.1415926f);
                    }
                    for (const auto& [idx, r0] : st.dragStartDoodadRolls) {
                        if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size()))
                            st.project.terrain.doodads()[static_cast<std::size_t>(idx)].roll = std::clamp(r0 + dRoll, -3.1415926f, 3.1415926f);
                    }
                }
            } else if (st.gizmoMode == GizmoMode::Scale) {
                float factor = std::clamp(1.0f + (io.MousePos.x - st.dragStartMouseScreen.x) * 0.008f, 0.25f, 3.5f);
                for (const auto& [idx, s0] : st.dragStartUnitScales) {
                    if (idx >= 0 && idx < static_cast<int>(st.project.terrain.unitPlacements().size()))
                        st.project.terrain.unitPlacements()[static_cast<std::size_t>(idx)].scale = std::clamp(s0 * factor, 0.3f, 3.5f);
                }
                for (const auto& [idx, s0] : st.dragStartDoodadScales) {
                    if (idx >= 0 && idx < static_cast<int>(st.project.terrain.doodads().size()))
                        st.project.terrain.doodads()[static_cast<std::size_t>(idx)].scale = std::clamp(s0 * factor, 0.3f, 3.5f);
                }
                if (st.draggingInteractable) {
                    for (const auto& [idx, s0] : st.dragStartInteractableScales) {
                        if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) {
                            const float base = s0 > 0.01f ? s0 : 1.0f; // 0 means "inherit prototype scale"
                            st.project.interactables[static_cast<std::size_t>(idx)].scale = std::clamp(base * factor, 0.3f, 3.5f);
                        }
                    }
                }
            }
        } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            const bool wasGizmoAxisDrag = (st.activeGizmoAxis != 0);
            if (wasGizmoAxisDrag) {
                FinishGizmoAxisDragUndo(st);
                st.draggingPlacedObj = false;
                st.draggingInteractable = false;
                st.dragStartInteractablePositions.clear();
                st.dragStartInteractableYaws.clear();
                st.dragStartInteractableScales.clear();
                st.dragStartUnitPositions.clear();
                st.dragStartDoodadPositions.clear();
                VDrags().itemPositionsBefore.clear();
            }
            if (!wasGizmoAxisDrag) {
            st.draggingPlacedObj = false;
            bool wasInterDrag = st.draggingInteractable;
            st.draggingInteractable = false;
            float movedPx = std::hypot(io.MousePos.x - st.dragStartMouseScreen.x, io.MousePos.y - st.dragStartMouseScreen.y);
            if (movedPx > 3.0f && wasInterDrag) {
                auto afterInters = st.project.interactables;
                auto beforeInters = afterInters;
                int movedCount = 0;
                if (!st.dragStartInteractablePositions.empty()) {
                    for (const auto& [idx, p0] : st.dragStartInteractablePositions) {
                        if (idx >= 0 && idx < static_cast<int>(beforeInters.size())) {
                            beforeInters[static_cast<std::size_t>(idx)].pos = p0;
                            ++movedCount;
                        }
                    }
                    for (const auto& [idx, y0] : st.dragStartInteractableYaws) {
                        if (idx >= 0 && idx < static_cast<int>(beforeInters.size()))
                            beforeInters[static_cast<std::size_t>(idx)].yaw = y0;
                    }
                    for (const auto& [idx, s0] : st.dragStartInteractableScales) {
                        if (idx >= 0 && idx < static_cast<int>(beforeInters.size()))
                            beforeInters[static_cast<std::size_t>(idx)].scale = s0;
                    }
                } else if (st.selectedInteractableIdx >= 0 &&
                           st.selectedInteractableIdx < static_cast<int>(beforeInters.size())) {
                    beforeInters[static_cast<std::size_t>(st.selectedInteractableIdx)].pos = st.dragStartInteractablePos;
                    movedCount = 1;
                }
                const char* iActName = (st.gizmoMode == GizmoMode::Rotate) ? "旋转可破坏物/交互物" :
                                       (st.gizmoMode == GizmoMode::Scale) ? "缩放可破坏物/交互物" : "移动可破坏物/交互物";
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    std::format("{} ({})", iActName, movedCount),
                    [&st, afterInters]() { st.project.interactables = afterInters; st.projectDirty = true; },
                    [&st, beforeInters]() { st.project.interactables = beforeInters; st.projectDirty = true; }
                ));
                st.dragStartInteractablePositions.clear();
                st.dragStartInteractableYaws.clear();
                st.dragStartInteractableScales.clear();
                st.projectDirty = true;
            } else if (st.selectedItemIdx >= 0 && st.selectedItemIdx < static_cast<int>(st.project.terrain.items().size()) &&
                       st.dragStartInteractablePositions.empty() && !st.draggingInteractable &&
                       st.dragStartUnitPositions.empty() && st.dragStartDoodadPositions.empty() && movedPx > 3.0f) {
                auto afterItems = st.project.terrain.items();
                auto beforeItems = afterItems;
                if (!VDrags().itemPositionsBefore.empty()) {
                    for (const auto& [ii, p0] : VDrags().itemPositionsBefore) {
                        if (ii >= 0 && ii < static_cast<int>(beforeItems.size())) {
                            beforeItems[static_cast<std::size_t>(ii)].x = p0.x;
                            beforeItems[static_cast<std::size_t>(ii)].y = p0.y;
                        }
                    }
                } else {
                    beforeItems[static_cast<std::size_t>(st.selectedItemIdx)].x = st.dragStartItemPos.x;
                    beforeItems[static_cast<std::size_t>(st.selectedItemIdx)].y = st.dragStartItemPos.y;
                }
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    VDrags().itemPositionsBefore.size() > 1 ? "移动多个地面物品" : "移动地面物品",
                    [&st, afterItems]() { st.project.terrain.items() = afterItems; st.projectDirty = true; },
                    [&st, beforeItems]() { st.project.terrain.items() = beforeItems; st.projectDirty = true; }
                ));
                VDrags().itemPositionsBefore.clear();
                st.projectDirty = true;
            } else if (movedPx > 3.0f) {
                auto afterUnits = st.project.terrain.unitPlacements();
                auto afterDoods = st.project.terrain.doodads();
                auto beforeUnits = afterUnits;
                auto beforeDoods = afterDoods;
                for (const auto& [idx, p0] : st.dragStartUnitPositions) {
                    if (idx < static_cast<int>(beforeUnits.size())) { beforeUnits[static_cast<std::size_t>(idx)].x = p0.x; beforeUnits[static_cast<std::size_t>(idx)].y = p0.y; }
                }
                for (const auto& [idx, f0] : st.dragStartUnitFacings) {
                    if (idx < static_cast<int>(beforeUnits.size())) beforeUnits[static_cast<std::size_t>(idx)].facing = f0;
                }
                for (const auto& [idx, p0] : st.dragStartUnitPitches) {
                    if (idx < static_cast<int>(beforeUnits.size())) beforeUnits[static_cast<std::size_t>(idx)].pitch = p0;
                }
                for (const auto& [idx, r0] : st.dragStartUnitRolls) {
                    if (idx < static_cast<int>(beforeUnits.size())) beforeUnits[static_cast<std::size_t>(idx)].roll = r0;
                }
                for (const auto& [idx, s0] : st.dragStartUnitScales) {
                    if (idx < static_cast<int>(beforeUnits.size())) beforeUnits[static_cast<std::size_t>(idx)].scale = s0;
                }
                for (const auto& [idx, p0] : st.dragStartDoodadPositions) {
                    if (idx < static_cast<int>(beforeDoods.size())) { beforeDoods[static_cast<std::size_t>(idx)].x = p0.x; beforeDoods[static_cast<std::size_t>(idx)].y = p0.y; }
                }
                for (const auto& [idx, y0] : st.dragStartDoodadYaws) {
                    if (idx < static_cast<int>(beforeDoods.size())) beforeDoods[static_cast<std::size_t>(idx)].yaw = y0;
                }
                for (const auto& [idx, p0] : st.dragStartDoodadPitches) {
                    if (idx < static_cast<int>(beforeDoods.size())) beforeDoods[static_cast<std::size_t>(idx)].pitch = p0;
                }
                for (const auto& [idx, r0] : st.dragStartDoodadRolls) {
                    if (idx < static_cast<int>(beforeDoods.size())) beforeDoods[static_cast<std::size_t>(idx)].roll = r0;
                }
                for (const auto& [idx, s0] : st.dragStartDoodadScales) {
                    if (idx < static_cast<int>(beforeDoods.size())) beforeDoods[static_cast<std::size_t>(idx)].scale = s0;
                }
                st.project.terrain.rebuildWalkabilityFromCliffs();
                const char* actName = (st.gizmoMode == GizmoMode::Rotate) ? "旋转选中对象" : (st.gizmoMode == GizmoMode::Scale) ? "缩放选中对象" : "移动选中对象";
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    actName,
                    [&st, afterUnits, afterDoods]() { st.project.terrain.unitPlacements() = afterUnits; st.project.terrain.doodads() = afterDoods; st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; },
                    [&st, beforeUnits, beforeDoods]() { st.project.terrain.unitPlacements() = beforeUnits; st.project.terrain.doodads() = beforeDoods; st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; }
                ));
                st.projectDirty = true;
            }
            st.dragStartInteractablePositions.clear();
            st.dragStartInteractableYaws.clear();
            st.dragStartInteractableScales.clear();
            st.dragStartUnitPitches.clear();
            st.dragStartUnitRolls.clear();
            st.dragStartDoodadPitches.clear();
            st.dragStartDoodadRolls.clear();
            }
            st.activeGizmoAxis = 0;
            st.gizmoDragSuppressClick = false;
        }
    }
    // Continue route handle / camera rig drags even when cursor leaves viewport bounds.
    if (!st.pieRunning && st.routeDragType != 0) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const Vec2 curW = st.lastCursorHit ? st.lastCursorWorld : Vec2{st.lastCursorWorld.x, st.lastCursorWorld.y};
            UpdateRouteHandleDragLive(st, curW, io.MousePos, vpOrigin, static_cast<float>(vpW), static_cast<float>(vpH), aspect);
        } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            FinishRouteHandleDragUndo(st);
            st.project.terrain.rebuildWalkabilityFromCliffs();
        }
    }
    // Esc / Enter also finish or cancel multi-point draw even when cursor leaves viewport.
    if (!st.pieRunning && st.multiPointDrawActive) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) FinishMultiPointDrawLocal(st, false);
        else if (ImGui::IsKeyPressed(ImGuiKey_Enter, false)) FinishMultiPointDrawLocal(st, st.multiPointDrawPoints.size() >= 2);
    }
    if (!st.pieRunning && st.activeTool == ViewportTool::MeasureTool && st.measurePoints.size() > 0 &&
        ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        st.measurePoints.clear();
        st.statusBanner = "已清空测量点";
    }
    // Auto-arm patrol route drawing when PickRouteTool is activated with a selected unit (once per tool entry).
    if (!st.pieRunning) {
        static bool s_pickRouteWasActive = false;
        const bool nowActive = (st.activeTool == ViewportTool::PickRouteTool);
        if (nowActive && !s_pickRouteWasActive && !st.multiPointDrawActive && st.pickRequest.mode == 0) {
            int uIdx = st.selectedPlacedUnitIdx;
            if (uIdx < 0 && !st.selectedUnits.empty()) uIdx = *st.selectedUnits.begin();
            if (uIdx >= 0 && uIdx < static_cast<int>(st.project.terrain.unitPlacements().size())) {
                StartUnitPatrolRouteDraw(st, uIdx);
            }
        }
        s_pickRouteWasActive = nowActive;
    }

    // Complete Marquee Box Selection
    if (!st.pieRunning && st.marqueeActive) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            st.marqueeEndScreen = io.MousePos;
        } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            st.marqueeActive = false;
            float x0 = std::min(st.marqueeStartScreen.x, st.marqueeEndScreen.x);
            float x1 = std::max(st.marqueeStartScreen.x, st.marqueeEndScreen.x);
            float y0 = std::min(st.marqueeStartScreen.y, st.marqueeEndScreen.y);
            float y1 = std::max(st.marqueeStartScreen.y, st.marqueeEndScreen.y);
            if (x1 - x0 > 6.0f && y1 - y0 > 6.0f) {
                if (st.layerShowUnits && !st.layerLockUnits) {
                    for (int i = 0; i < static_cast<int>(st.project.terrain.unitPlacements().size()); ++i) {
                        const auto& u = st.project.terrain.unitPlacements()[static_cast<std::size_t>(i)];
                        Vec2 sn;
                        if (st.renderer.worldToScreen({u.x, activeTerrain.sampleHeight(u.x, u.y) + 0.5f, u.y}, st.camera, aspect, sn)) {
                            float sx = vpOrigin.x + sn.x * vpW, sy = vpOrigin.y + sn.y * vpH;
                            if (sx >= x0 && sx <= x1 && sy >= y0 && sy <= y1) st.selectedUnits.insert(i);
                        }
                    }
                }
                if (st.layerShowDoodads && !st.layerLockDoodads) {
                    for (int i = 0; i < static_cast<int>(st.project.terrain.doodads().size()); ++i) {
                        const auto& d = st.project.terrain.doodads()[static_cast<std::size_t>(i)];
                        Vec2 sn;
                        if (st.renderer.worldToScreen({d.x, activeTerrain.sampleHeight(d.x, d.y) + 0.5f, d.y}, st.camera, aspect, sn)) {
                            float sx = vpOrigin.x + sn.x * vpW, sy = vpOrigin.y + sn.y * vpH;
                            if (sx >= x0 && sx <= x1 && sy >= y0 && sy <= y1) st.selectedDoodads.insert(i);
                        }
                    }
                }
                st.selectedPlacedUnitIdx = st.selectedUnits.empty() ? -1 : *st.selectedUnits.begin();
                st.selectedDoodadIdx = st.selectedDoodads.empty() ? -1 : *st.selectedDoodads.begin();
                // Interactables/destructibles are logical objects rather than terrain placements;
                // include them in marquee selection so box-select behaves like WE's object selection.
                int interactableHit = -1;
                int interactableBoxHits = 0;
                if (st.layerShowInteractables && !st.layerLockInteractables) {
                for (int i = 0; i < static_cast<int>(st.project.interactables.size()); ++i) {
                    const auto& it = st.project.interactables[static_cast<std::size_t>(i)];
                    Vec2 sn;
                    if (!st.renderer.worldToScreen({it.pos.x, activeTerrain.sampleHeight(it.pos.x, it.pos.y) + 0.6f, it.pos.y},
                                                   st.camera, aspect, sn)) {
                        continue;
                    }
                    float sx = vpOrigin.x + sn.x * vpW, sy = vpOrigin.y + sn.y * vpH;
                    if (sx >= x0 && sx <= x1 && sy >= y0 && sy <= y1) {
                        st.selectedInteractables.insert(i);
                        ++interactableBoxHits;
                        if (interactableHit < 0) interactableHit = i;
                    }
                }
                }
                st.selectedInteractableIdx = interactableHit;
                int itemBoxFirst = -1;
                int itemBoxHits = 0;
                if (st.layerShowItems && !st.layerLockItems) {
                    for (int i = 0; i < static_cast<int>(st.project.terrain.items().size()); ++i) {
                        const auto& it = st.project.terrain.items()[static_cast<std::size_t>(i)];
                        Vec2 sn;
                        if (!st.renderer.worldToScreen({it.x, activeTerrain.sampleHeight(it.x, it.y) + 0.5f, it.y}, st.camera, aspect, sn)) continue;
                        const float sx = vpOrigin.x + sn.x * vpW, sy = vpOrigin.y + sn.y * vpH;
                        if (sx >= x0 && sx <= x1 && sy >= y0 && sy <= y1) {
                            st.selectedItems.insert(i);
                            if (itemBoxFirst < 0) itemBoxFirst = i;
                            ++itemBoxHits;
                        }
                    }
                }
                st.selectedItemIdx = itemBoxFirst;
                if (itemBoxHits > 0 && st.selectedUnits.empty() && st.selectedDoodads.empty() && interactableBoxHits == 0) {
                    st.showSelectionInspector = true;
                }
                st.statusBanner = std::format("框选完成: {} 个单位、{} 个装饰物、{} 个交互物、{} 个物品", st.selectedUnits.size(),
                                              st.selectedDoodads.size(), interactableBoxHits, itemBoxHits);
            }
        }
    }

    if (st.terrainStrokeActive && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        st.terrainStrokeActive = false;
        auto delta = st.project.terrain.captureGridDelta(st.terrainStrokeBefore);
        st.terrainStrokeBefore = TerrainGridSnapshot{};
        if (!delta.empty()) {
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                "地形笔刷绘制",
                [&st, delta]() { st.project.terrain.applyGridDelta(delta, true); st.renderer.uploadTerrainRegion(st.project.terrain, delta.minWorldX, delta.minWorldY, delta.maxWorldX, delta.maxWorldY); st.projectDirty = true; },
                [&st, delta]() { st.project.terrain.applyGridDelta(delta, false); st.renderer.uploadTerrainRegion(st.project.terrain, delta.minWorldX, delta.minWorldY, delta.maxWorldX, delta.maxWorldY); st.projectDirty = true; }
            ));
            st.projectDirty = true;
        }
    }

    if (st.doodadBatchStrokeActive && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        st.doodadBatchStrokeActive = false;
        auto placed = std::move(st.doodadBatchPlaced);
        st.doodadBatchPlaced.clear();
        if (!placed.empty()) {
            st.project.terrain.rebuildWalkabilityFromCliffs();
            const std::size_t count = placed.size();
            st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                std::format("批量摆放 {} 个装饰物", count),
                [&st, placed]() {
                    auto& d = st.project.terrain.doodads();
                    d.insert(d.end(), placed.begin(), placed.end());
                    st.project.terrain.rebuildWalkabilityFromCliffs();
                    st.projectDirty = true;
                },
                [&st, count]() {
                    auto& d = st.project.terrain.doodads();
                    if (d.size() >= count) d.resize(d.size() - count);
                    else d.clear();
                    st.project.terrain.rebuildWalkabilityFromCliffs();
                    st.projectDirty = true;
                }
            ));
            st.projectDirty = true;
        }
    }

    // Region / ramp drag gestures can lose hover before mouse-up; finish or cancel them outside the viewport hover block.
    if (!st.pieRunning && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        auto& regions = st.project.terrain.regions();
        if (st.regionHandleDrag >= 0) {
            if (st.selectedRegionIdx >= 0 && st.selectedRegionIdx < static_cast<int>(regions.size())) {
                const int idx = st.selectedRegionIdx;
                const Rect before = st.regionEditBefore;
                const Rect after = regions[static_cast<std::size_t>(idx)].bounds;
                if (before.minX != after.minX || before.minY != after.minY || before.maxX != after.maxX || before.maxY != after.maxY) {
                    std::string rid = regions[static_cast<std::size_t>(idx)].id;
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "缩放区域边界 " + rid,
                        [&st, idx, after]() { auto& v = st.project.terrain.regions(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)].bounds = after; st.projectDirty = true; },
                        [&st, idx, before]() { auto& v = st.project.terrain.regions(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)].bounds = before; st.projectDirty = true; }
                    ));
                }
            }
            st.regionHandleDrag = -1;
        }
        if (st.regionMoveDrag) {
            if (st.selectedRegionIdx >= 0 && st.selectedRegionIdx < static_cast<int>(regions.size())) {
                const int idx = st.selectedRegionIdx;
                const Rect before = st.regionEditBefore;
                const Rect after = regions[static_cast<std::size_t>(idx)].bounds;
                if (before.minX != after.minX || before.minY != after.minY || before.maxX != after.maxX || before.maxY != after.maxY) {
                    std::string rid = regions[static_cast<std::size_t>(idx)].id;
                    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                        "移动区域 " + rid,
                        [&st, idx, after]() { auto& v = st.project.terrain.regions(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)].bounds = after; st.projectDirty = true; },
                        [&st, idx, before]() { auto& v = st.project.terrain.regions(); if (idx >= 0 && idx < static_cast<int>(v.size())) v[static_cast<std::size_t>(idx)].bounds = before; st.projectDirty = true; }
                    ));
                }
            }
            st.regionMoveDrag = false;
        }
        if (st.regionDragging) {
            st.regionDragging = false;
            const Vec2 endP = st.regionDragEnd;
            Rect r{std::min(st.regionDragStart.x, endP.x), std::min(st.regionDragStart.y, endP.y),
                   std::max(st.regionDragStart.x, endP.x), std::max(st.regionDragStart.y, endP.y)};
            if (r.maxX - r.minX > 0.5f && r.maxY - r.minY > 0.5f) {
                RegionDef rd;
                int suffix = static_cast<int>(regions.size()) + 1;
                for (;; ++suffix) {
                    std::string candidate = "region.custom_" + std::to_string(suffix);
                    bool taken = false;
                    for (const auto& er : regions) {
                        if (er.id == candidate) { taken = true; break; }
                    }
                    if (!taken) { rd.id = candidate; break; }
                }
                rd.name = "自定义区域 " + std::to_string(regions.size() + 1);
                rd.bounds = r;
                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                    "绘制矩形区域 " + rd.id,
                    [&st, rd]() {
                        st.project.terrain.regions().push_back(rd);
                        st.selectedRegionIdx = static_cast<int>(st.project.terrain.regions().size()) - 1;
                        st.selectedRegions.clear(); st.selectedRegions.insert(st.selectedRegionIdx);
                        st.projectDirty = true;
                    },
                    [&st]() {
                        if (!st.project.terrain.regions().empty()) st.project.terrain.regions().pop_back();
                        st.selectedRegionIdx = -1; st.selectedRegions.clear(); st.projectDirty = true;
                    }
                ));
            }
        }
        if (st.rampDragging) {
            st.rampDragging = false;
            auto before = st.project.terrain.captureGridSnapshot();
            st.project.terrain.applyRampBrush(st.rampDragStart, st.rampDragEnd, st.rampHalfWidth);
            auto delta = st.project.terrain.captureGridDelta(before);
            if (!delta.empty()) {
                st.renderer.uploadTerrainRegion(st.project.terrain, delta.minWorldX, delta.minWorldY, delta.maxWorldX, delta.maxWorldY);
                st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                    "绘制地形斜坡",
                    [&st, delta]() { st.project.terrain.applyGridDelta(delta, true); st.renderer.uploadTerrainRegion(st.project.terrain, delta.minWorldX, delta.minWorldY, delta.maxWorldX, delta.maxWorldY); st.projectDirty = true; },
                    [&st, delta]() { st.project.terrain.applyGridDelta(delta, false); st.renderer.uploadTerrainRegion(st.project.terrain, delta.minWorldX, delta.minWorldY, delta.maxWorldX, delta.maxWorldY); st.projectDirty = true; }
                ));
                st.projectDirty = true;
            }
        }
    }

    // Viewport Right-Click Context Menu
    if (ImGui::BeginPopup("ViewportContextMenu")) {
        Vec2 ctxPos = st.applyGridSnap(st.lastCursorHit ? st.lastCursorWorld : Vec2{st.camera.target.x, st.camera.target.z});
        ImGui::TextDisabled("视口操作 @ (%.1f, %.1f)", ctxPos.x, ctxPos.y);
        ImGui::Separator();
        if (ImGui::MenuItem("在此摆放当前单位")) {
            UnitPlacement up{st.placeUnitProto, st.placeUnitOwner, ctxPos.x, ctxPos.y, st.placementYaw};
            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                "右键摆放单位 " + up.protoId,
                [&st, up]() { st.project.terrain.unitPlacements().push_back(up); st.selectSingleUnit(static_cast<int>(st.project.terrain.unitPlacements().size()) - 1); st.projectDirty = true; },
                [&st]() { if (!st.project.terrain.unitPlacements().empty()) st.project.terrain.unitPlacements().pop_back(); st.clearSelection(); st.projectDirty = true; }
            ));
        }
        if (ImGui::MenuItem("在此摆放当前装饰物")) {
            DoodadPlacement dp = MakePaletteDoodadPlacement(st, st.placeDoodadProto.empty() ? st.placeDoodadKind : st.placeDoodadProto, ctxPos);
            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                "右键摆放装饰物 " + dp.kind,
                [&st, dp]() { st.project.terrain.doodads().push_back(dp); st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; },
                [&st]() { if (!st.project.terrain.doodads().empty()) st.project.terrain.doodads().pop_back(); st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; }
            ));
        }
        if (ImGui::MenuItem("在此摆放当前可破坏物")) {
            st.placeDestructibleAt(st.placeDestructibleProto, ctxPos,
                                   "右键摆放可破坏物 " + st.placeDestructibleProto);
        }
        if (ImGui::MenuItem("在此粘贴剪贴板对象", "Ctrl+V", false, !st.clipboardUnits.empty() || !st.clipboardDoodads.empty() || !st.clipboardInteractables.empty())) {
            st.pasteSelection(ctxPos);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("复制选中对象", "Ctrl+C", false, st.hasAnySelection())) st.copySelection();
        if (ImGui::MenuItem("克隆选中对象", "Ctrl+D", false, st.hasAnySelection())) st.duplicateSelection();
        if (ImGui::MenuItem("删除选中对象", "Delete", false, st.hasAnySelection())) st.deleteSelection();
        if (ImGui::BeginMenu("选择操作")) {
            const bool hasUnitSel = st.selectedPlacedUnitIdx >= 0 &&
                                    st.selectedPlacedUnitIdx < static_cast<int>(st.project.terrain.unitPlacements().size());
            if (ImGui::MenuItem("选中同类单位", nullptr, false, hasUnitSel)) {
                const std::string proto = st.project.terrain.unitPlacements()[static_cast<std::size_t>(st.selectedPlacedUnitIdx)].protoId;
                st.selectedUnits.clear();
                for (int i = 0; i < static_cast<int>(st.project.terrain.unitPlacements().size()); ++i) {
                    if (st.project.terrain.unitPlacements()[static_cast<std::size_t>(i)].protoId == proto) st.selectedUnits.insert(i);
                }
            }
            const bool hasDoodadSel = st.selectedDoodadIdx >= 0 &&
                                      st.selectedDoodadIdx < static_cast<int>(st.project.terrain.doodads().size());
            if (ImGui::MenuItem("选中同类装饰物", nullptr, false, hasDoodadSel)) {
                const std::string kind = st.project.terrain.doodads()[static_cast<std::size_t>(st.selectedDoodadIdx)].kind;
                st.selectedDoodads.clear();
                for (int i = 0; i < static_cast<int>(st.project.terrain.doodads().size()); ++i) {
                    if (st.project.terrain.doodads()[static_cast<std::size_t>(i)].kind == kind) st.selectedDoodads.insert(i);
                }
            }
            if (ImGui::MenuItem("反选所有场景对象")) {
                std::set<int> invUnits, invDoodads, invInters;
                for (int i = 0; i < static_cast<int>(st.project.terrain.unitPlacements().size()); ++i) {
                    if (!st.selectedUnits.contains(i)) invUnits.insert(i);
                }
                for (int i = 0; i < static_cast<int>(st.project.terrain.doodads().size()); ++i) {
                    if (!st.selectedDoodads.contains(i)) invDoodads.insert(i);
                }
                for (int i = 0; i < static_cast<int>(st.project.interactables.size()); ++i) {
                    if (!st.selectedInteractables.contains(i)) invInters.insert(i);
                }
                st.selectedUnits = std::move(invUnits);
                st.selectedDoodads = std::move(invDoodads);
                st.selectedInteractables = std::move(invInters);
                st.selectedPlacedUnitIdx = st.selectedUnits.empty() ? -1 : *st.selectedUnits.begin();
                st.selectedDoodadIdx = st.selectedDoodads.empty() ? -1 : *st.selectedDoodads.begin();
                st.selectedInteractableIdx = st.selectedInteractables.empty() ? -1 : *st.selectedInteractables.begin();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("对齐选中对象", st.hasAnySelection())) {
            if (ImGui::MenuItem("X 轴对齐")) st.alignSelection(0);
            if (ImGui::MenuItem("Y 轴对齐")) st.alignSelection(1);
            if (ImGui::MenuItem("吸附到网格")) st.alignSelection(2);
            if (ImGui::MenuItem("水平均匀分布")) st.alignSelection(3);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("显示寻路贴图叠加", "F4", &st.showPathingOverlay)) {}
        if (ImGui::MenuItem("聚焦选中对象", "F")) st.focusCameraOnSelection();
        if (ImGui::MenuItem("鸟瞰全局地图", "Home")) st.setBirdEyeOverview();
        ImGui::EndPopup();
    }

    // 2D Overlays: HP/MP Bars, Patrol Paths, Marquee Box, Region Labels, Floating Texts, Perf HUD
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // Pathing-texture overlay (F4): blocked / water / cliff / ground tiles.
    if (st.showPathingOverlay && !st.pieRunning) {
        const TerrainMap& terr = st.project.terrain;
        const int tw = terr.width(), th = terr.height();
        if (tw > 0 && th > 0) {
            const float tileWorld = terr.worldWidth() > 0.0f ? terr.worldWidth() / static_cast<float>(tw) : 1.0f;
            const float invTileWorld = 1.0f / std::max(tileWorld, 0.0001f);
            // Conservative world-space footprint around the camera target: avoids scanning the whole 1024x720 map each frame.
            const float viewRadiusWorld = st.camera.distance * 2.2f + 16.0f;
            const float cxTile = st.camera.target.x * invTileWorld;
            const float cyTile = st.camera.target.z * invTileWorld;
            const float halfTiles = viewRadiusWorld * invTileWorld;
            const int tx0 = std::clamp(static_cast<int>(std::floor(cxTile - halfTiles)), 0, tw - 1);
            const int tx1 = std::clamp(static_cast<int>(std::ceil(cxTile + halfTiles)), 0, tw - 1);
            const int ty0 = std::clamp(static_cast<int>(std::floor(cyTile - halfTiles)), 0, th - 1);
            const int ty1 = std::clamp(static_cast<int>(std::ceil(cyTile + halfTiles)), 0, th - 1);
            const int spanMax = std::max(tx1 - tx0 + 1, ty1 - ty0 + 1);
            const int step = std::max(1, static_cast<int>(std::ceil(static_cast<float>(spanMax) / 220.0f)));
            auto pathingColor = [](uint8_t flags) -> ImU32 {
                if (flags & PathingFlags::Blocked) return IM_COL32(235, 64, 64, 96);
                if (flags & PathingFlags::Cliff) return IM_COL32(168, 88, 232, 88);
                if (flags & PathingFlags::AirOnly) return IM_COL32(240, 226, 96, 92);
                if (flags & PathingFlags::Water) {
                    return (flags & PathingFlags::Ground) ? IM_COL32(72, 220, 220, 96)
                                                          : IM_COL32(28, 82, 220, 110);
                }
                if (flags & PathingFlags::NoBuild) return IM_COL32(255, 160, 48, 96);
                return 0;
            };
            const Mat4 overlayVp = st.camera.projMatrix(aspect) * st.camera.viewMatrix();
            for (int32_t ty = ty0; ty <= ty1; ty += step) {
                for (int32_t tx = tx0; tx <= tx1; tx += step) {
                    const int32_t sxTile = std::min(tx + step / 2, tx1);
                    const int32_t syTile = std::min(ty + step / 2, ty1);
                    const ImU32 col = pathingColor(terr.pathingAt(sxTile, syTile));
                    if (col == 0) continue;
                    const float x0 = static_cast<float>(tx);
                    const float y0 = static_cast<float>(ty);
                    const float x1 = static_cast<float>(std::min(tx + step, tw));
                    const float y1 = static_cast<float>(std::min(ty + step, th));
                    const float h0 = terr.sampleHeight(x0, y0) + 0.06f;
                    const float h1 = terr.sampleHeight(x1, y0) + 0.06f;
                    const float h2 = terr.sampleHeight(x1, y1) + 0.06f;
                    const float h3 = terr.sampleHeight(x0, y1) + 0.06f;
                    Vec2 s0, s1, s2, s3;
                    if (!SceneRenderer::ProjectWorldToScreen(overlayVp, {x0, h0, y0}, s0) ||
                        !SceneRenderer::ProjectWorldToScreen(overlayVp, {x1, h1, y0}, s1) ||
                        !SceneRenderer::ProjectWorldToScreen(overlayVp, {x1, h2, y1}, s2) ||
                        !SceneRenderer::ProjectWorldToScreen(overlayVp, {x0, h3, y1}, s3)) continue;
                    const float minSX = std::min({s0.x, s1.x, s2.x, s3.x});
                    const float maxSX = std::max({s0.x, s1.x, s2.x, s3.x});
                    const float minSY = std::min({s0.y, s1.y, s2.y, s3.y});
                    const float maxSY = std::max({s0.y, s1.y, s2.y, s3.y});
                    if (maxSX < 0.0f || minSX > 1.0f || maxSY < 0.0f || minSY > 1.0f) continue;
                    auto toPx = [&](Vec2 s) { return ImVec2(vpOrigin.x + s.x * vpW, vpOrigin.y + s.y * vpH); };
                    dl->AddQuadFilled(toPx(s0), toPx(s1), toPx(s2), toPx(s3), col);
                }
            }
            {
                struct LegendItem { ImU32 col; const char* label; };
                const LegendItem items[] = {
                    {IM_COL32(235, 64, 64, 210), "阻挡"},
                    {IM_COL32(168, 88, 232, 210), "悬崖"},
                    {IM_COL32(28, 82, 220, 230), "深水"},
                    {IM_COL32(72, 220, 220, 230), "浅水"},
                    {IM_COL32(255, 160, 48, 230), "不可建造"},
                    {IM_COL32(240, 226, 96, 230), "仅空中"},
                };
                float lx = vpOrigin.x + 12.0f;
                const float ly = vpOrigin.y + 10.0f;
                for (const auto& it : items) {
                    dl->AddRectFilled({lx, ly}, {lx + 12.0f, ly + 12.0f}, it.col);
                    dl->AddRect({lx, ly}, {lx + 12.0f, ly + 12.0f}, IM_COL32(0, 0, 0, 190));
                    dl->AddText({lx + 16.0f, ly - 1.0f}, IM_COL32(230, 235, 245, 255), it.label);
                    lx += 16.0f + ImGui::CalcTextSize(it.label).x + 12.0f;
                }
            }
        }
    }
    // Blight overlay (purple tiles) & height contour lines
    if ((st.showBlightOverlay || st.showContourOverlay) && !st.pieRunning) {
        const TerrainMap& terr = st.project.terrain;
        const int tw = terr.width(), th = terr.height();
        if (tw > 0 && th > 0) {
            const float tileWorld = terr.tileSize();
            const float viewRadiusWorld = st.camera.distance * 2.2f + 16.0f;
            const float invTile = 1.0f / std::max(tileWorld, 0.0001f);
            const float halfTiles = viewRadiusWorld * invTile;
            const int tx0 = std::clamp(static_cast<int>(std::floor(st.camera.target.x * invTile - halfTiles)), 0, tw - 1);
            const int tx1 = std::clamp(static_cast<int>(std::ceil(st.camera.target.x * invTile + halfTiles)), 0, tw - 1);
            const int ty0 = std::clamp(static_cast<int>(std::floor(st.camera.target.z * invTile - halfTiles)), 0, th - 1);
            const int ty1 = std::clamp(static_cast<int>(std::ceil(st.camera.target.z * invTile + halfTiles)), 0, th - 1);
            const int spanMax = std::max(tx1 - tx0 + 1, ty1 - ty0 + 1);
            const int step = std::max(1, static_cast<int>(std::ceil(static_cast<float>(spanMax) / 200.0f)));
            const Mat4 overlayVp = st.camera.projMatrix(aspect) * st.camera.viewMatrix();
            auto projW = [&](float wx, float wy, float h, ImVec2& out) -> bool {
                Vec2 sn;
                if (!SceneRenderer::ProjectWorldToScreen(overlayVp, {wx, h, wy}, sn)) return false;
                out = {vpOrigin.x + sn.x * vpW, vpOrigin.y + sn.y * vpH};
                return true;
            };
            if (st.showBlightOverlay) {
                for (int32_t ty = ty0; ty <= ty1; ty += step) {
                    for (int32_t tx = tx0; tx <= tx1; tx += step) {
                        const int32_t sxTile = std::min(tx + step / 2, tx1);
                        const int32_t syTile = std::min(ty + step / 2, ty1);
                        if (!terr.blightAt(sxTile, syTile)) continue;
                        const float x0 = tx * tileWorld, y0 = ty * tileWorld;
                        const float x1 = std::min(tx + step, tw) * tileWorld;
                        const float y1 = std::min(ty + step, th) * tileWorld;
                        ImVec2 a, b, c, d;
                        if (!projW(x0, y0, terr.sampleHeight(x0, y0) + 0.07f, a) ||
                            !projW(x1, y0, terr.sampleHeight(x1, y0) + 0.07f, b) ||
                            !projW(x1, y1, terr.sampleHeight(x1, y1) + 0.07f, c) ||
                            !projW(x0, y1, terr.sampleHeight(x0, y1) + 0.07f, d)) continue;
                        dl->AddQuadFilled(a, b, c, d, IM_COL32(150, 60, 200, 96));
                    }
                }
            }
            if (st.showContourOverlay) {
                const float interval = std::max(0.05f, st.contourInterval);
                for (int32_t ty = ty0; ty <= ty1; ty += step) {
                    for (int32_t tx = tx0; tx <= tx1; tx += step) {
                        const float wx = (tx + 0.5f) * tileWorld;
                        const float wy = (ty + 0.5f) * tileWorld;
                        const int lvl = static_cast<int>(std::floor(terr.sampleHeight(wx, wy) / interval));
                        if (tx + step <= tx1) {
                            const float hR = terr.sampleHeight((tx + step + 0.5f) * tileWorld, wy);
                            const int lvlR = static_cast<int>(std::floor(hR / interval));
                            if (lvlR != lvl) {
                                const float edgeX = (tx + step * 0.5f + 0.5f) * tileWorld;
                                const float contourH = static_cast<float>(std::max(lvl, lvlR)) * interval;
                                ImVec2 a, b;
                                if (projW(edgeX, wy - step * tileWorld * 0.5f, contourH, a) &&
                                    projW(edgeX, wy + step * tileWorld * 0.5f, contourH, b)) {
                                    dl->AddLine(a, b, IM_COL32(255, 232, 150, 160), 1.5f);
                                }
                            }
                        }
                        if (ty + step <= ty1) {
                            const float hD = terr.sampleHeight(wx, (ty + step + 0.5f) * tileWorld);
                            const int lvlD = static_cast<int>(std::floor(hD / interval));
                            if (lvlD != lvl) {
                                const float edgeY = (ty + step * 0.5f + 0.5f) * tileWorld;
                                const float contourH = static_cast<float>(std::max(lvl, lvlD)) * interval;
                                ImVec2 a, b;
                                if (projW(wx - step * tileWorld * 0.5f, edgeY, contourH, a) &&
                                    projW(wx + step * tileWorld * 0.5f, edgeY, contourH, b)) {
                                    dl->AddLine(a, b, IM_COL32(255, 232, 150, 160), 1.5f);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    if (st.marqueeActive) {
        dl->AddRectFilled(st.marqueeStartScreen, st.marqueeEndScreen, IM_COL32(60, 180, 255, 48));
        dl->AddRect(st.marqueeStartScreen, st.marqueeEndScreen, IM_COL32(80, 220, 255, 220), 0.0f, 0, 1.5f);
    }
    // Cinematic letterbox + current subtitle (WE-style "cinematic mode" preview)
    if (st.cinematicPreviewActive) {
        const float barH = vpH * 0.11f;
        dl->AddRectFilled(vpOrigin, ImVec2(vpOrigin.x + vpW, vpOrigin.y + barH), IM_COL32(0, 0, 0, 235));
        dl->AddRectFilled(ImVec2(vpOrigin.x, vpOrigin.y + vpH - barH),
                          ImVec2(vpOrigin.x + vpW, vpOrigin.y + vpH), IM_COL32(0, 0, 0, 235));
        for (const auto& c : st.project.cinematics) {
            if (c.id != st.cinematicPreviewTrackId || c.keyframes.empty()) continue;
            const CinematicKeyframe* cur = &c.keyframes.front();
            for (const auto& kf : c.keyframes) {
                if (kf.timeSec <= st.cinematicPreviewTime) cur = &kf;
            }
            const std::string line = cur->speaker.empty() ? cur->subtitle : (cur->speaker + ": " + cur->subtitle);
            if (!line.empty()) {
                ImVec2 ts = ImGui::CalcTextSize(line.c_str());
                ImVec2 tp{vpOrigin.x + (vpW - ts.x) * 0.5f, vpOrigin.y + vpH - barH - ts.y - 10.0f};
                dl->AddText(ImVec2(tp.x + 1.0f, tp.y + 1.0f), IM_COL32(0, 0, 0, 220), line.c_str());
                dl->AddText(tp, IM_COL32(255, 245, 210, 255), line.c_str());
            }
            break;
        }
    }

    for (const auto& u : currSnap.units) {
        Vec2 sn;
        if (!st.renderer.worldToScreen({u.pos.x, u.height + (u.isStructure ? 3.2f : 1.9f), u.pos.y}, st.camera, aspect, sn)) continue;
        float sx = vpOrigin.x + sn.x * vpW;
        float sy = vpOrigin.y + sn.y * vpH;
        float barW = u.isHero ? 48.0f : 36.0f;
        float hpR = std::clamp(u.hp / std::max(u.maxHp, 1.0f), 0.0f, 1.0f);
        dl->AddRectFilled({sx - barW * 0.5f - 1, sy - 4}, {sx + barW * 0.5f + 1, sy + 3}, IM_COL32(0, 0, 0, 210));
        dl->AddRectFilled({sx - barW * 0.5f, sy - 3}, {sx - barW * 0.5f + barW * hpR, sy + 2},
                          u.owner == 1 ? IM_COL32(55, 225, 95, 255) : IM_COL32(235, 65, 65, 255));
        if (u.maxMana > 1.0f) {
            float mpR = std::clamp(u.mana / u.maxMana, 0.0f, 1.0f);
            dl->AddRectFilled({sx - barW * 0.5f - 1, sy + 3}, {sx + barW * 0.5f + 1, sy + 7}, IM_COL32(0, 0, 0, 200));
            dl->AddRectFilled({sx - barW * 0.5f, sy + 4}, {sx - barW * 0.5f + barW * mpR, sy + 6}, IM_COL32(50, 155, 255, 255));
        }
        if (u.castProgress > 0.01f) {
            dl->AddRectFilled({sx - barW * 0.5f, sy - 11}, {sx - barW * 0.5f + barW * u.castProgress, sy - 7}, IM_COL32(250, 200, 45, 240));
        }
        if (!u.nameplateBuffs.empty()) {
            DrawWowNameplateBuffIcons(dl, u.nameplateBuffs, sx, sy - 44.0f, st.renderer, 5);
        }
        if (u.questMarker == 1) dl->AddText({sx - 4.0f, sy - 26.0f}, IM_COL32(255, 230, 40, 255), "!");
        else if (u.questMarker == 2) dl->AddText({sx - 4.0f, sy - 26.0f}, IM_COL32(255, 210, 30, 255), "?");
    }

    if (st.pieRunning) {
        for (const auto& in : currSnap.interactables) {
            if (in.destroyed) continue;
            bool isDest = (in.kind == 1 || in.kind == 2 || !in.destructibleProtoId.empty());
            if (!isDest) continue;
            Vec2 sn;
            if (!st.renderer.worldToScreen({in.pos.x, in.height + 1.85f, in.pos.y}, st.camera, aspect, sn)) continue;
            float sx = vpOrigin.x + sn.x * vpW, sy = vpOrigin.y + sn.y * vpH;
            float barW = 42.0f;
            float hpR = std::clamp(in.hp / std::max(in.maxHp, 1.0f), 0.0f, 1.0f);
            dl->AddRectFilled({sx - barW * 0.5f - 1, sy - 4}, {sx + barW * 0.5f + 1, sy + 3}, IM_COL32(0, 0, 0, 210));
            dl->AddRectFilled({sx - barW * 0.5f, sy - 3}, {sx - barW * 0.5f + barW * hpR, sy + 2}, IM_COL32(235, 175, 45, 255));
        }
    } else {
        for (int ii = 0; ii < static_cast<int>(st.project.interactables.size()); ++ii) {
            const auto& in = st.project.interactables[static_cast<std::size_t>(ii)];
            Vec2 sn;
            if (!st.renderer.worldToScreen({in.pos.x, activeTerrain.sampleHeight(in.pos.x, in.pos.y) + 1.65f, in.pos.y}, st.camera, aspect, sn)) continue;
            ImVec2 pos{vpOrigin.x + sn.x * vpW - 24.0f, vpOrigin.y + sn.y * vpH};
            std::string tag = in.destructibleProtoId.empty()
                              ? in.name
                              : std::format("{} [{:.0f}HP]", in.name, in.maxHp);
            if (in.destroyed) tag += " [已摧毁]";
            ImU32 col = (st.selectedInteractables.contains(ii) || st.selectedInteractableIdx == ii)
                                ? IM_COL32(255, 240, 80, 255)
                                : IM_COL32(255, 200, 120, 230);
            if (st.selectedInteractables.contains(ii)) {
                dl->AddCircle({pos.x + ImGui::CalcTextSize(tag.c_str()).x * 0.5f, pos.y + 7.0f}, 9.0f,
                              IM_COL32(255, 240, 80, 220), 12, 1.5f);
            }
            dl->AddText({pos.x + 1, pos.y + 1}, IM_COL32(0, 0, 0, 210), tag.c_str());
            dl->AddText(pos, col, tag.c_str());
        }
    }

    if (!st.pieRunning && st.renderOpts.showRegions) {
        for (int ri = 0; ri < static_cast<int>(st.project.terrain.regions().size()); ++ri) {
            const auto& r = st.project.terrain.regions()[static_cast<std::size_t>(ri)];
            const bool regionSelected = st.selectedRegions.contains(ri);
            Vec2 c = r.bounds.center();
            auto projCorner = [&](float wx, float wy, ImVec2& o) -> bool {
                Vec2 sn;
                if (!st.renderer.worldToScreen({wx, activeTerrain.sampleHeight(wx, wy) + 0.3f, wy}, st.camera, aspect, sn)) return false;
                o = {vpOrigin.x + sn.x * vpW, vpOrigin.y + sn.y * vpH};
                return true;
            };
            ImVec2 q0, q1, q2, q3;
            if (projCorner(r.bounds.minX, r.bounds.minY, q0) && projCorner(r.bounds.maxX, r.bounds.minY, q1) &&
                projCorner(r.bounds.maxX, r.bounds.maxY, q2) && projCorner(r.bounds.minX, r.bounds.maxY, q3)) {
                const ImU32 fill = ImGui::ColorConvertFloat4ToU32(ImVec4(r.color.r, r.color.g, r.color.b, 0.10f));
                const ImU32 edge = ImGui::ColorConvertFloat4ToU32(ImVec4(r.color.r, r.color.g, r.color.b, regionSelected ? 0.95f : 0.55f));
                dl->AddQuadFilled(q0, q1, q2, q3, fill);
                dl->AddQuad(q0, q1, q2, q3, edge, regionSelected ? 2.4f : 1.0f);
            }
            Vec2 sn;
            if (st.renderer.worldToScreen({c.x, activeTerrain.sampleHeight(c.x, c.y) + 0.35f, c.y}, st.camera, aspect, sn)) {
                ImVec2 pos{vpOrigin.x + sn.x * vpW, vpOrigin.y + sn.y * vpH};
                dl->AddText({pos.x + 1, pos.y + 1}, IM_COL32(0, 0, 0, 200), r.name.c_str());
                dl->AddText(pos, IM_COL32(215, 245, 255, 235), r.name.c_str());
            }
        }
        if (st.selectedRegionIdx >= 0 && st.selectedRegionIdx < static_cast<int>(st.project.terrain.regions().size()) &&
            (st.activeTool == ViewportTool::DrawRegion ||
             st.activeTool == ViewportTool::Select)) {
            const auto& r = st.project.terrain.regions()[static_cast<std::size_t>(st.selectedRegionIdx)];
            auto projR = [&](float wx, float wy, ImVec2& o) -> bool {
                Vec2 sn;
                if (!st.renderer.worldToScreen({wx, activeTerrain.sampleHeight(wx, wy) + 0.3f, wy}, st.camera, aspect, sn)) return false;
                o = {vpOrigin.x + sn.x * vpW, vpOrigin.y + sn.y * vpH};
                return true;
            };
            ImVec2 c0, c1, c2, c3;
            if (projR(r.bounds.minX, r.bounds.minY, c0) && projR(r.bounds.maxX, r.bounds.minY, c1) &&
                projR(r.bounds.maxX, r.bounds.maxY, c2) && projR(r.bounds.minX, r.bounds.maxY, c3)) {
                dl->AddQuad(c0, c1, c2, c3, IM_COL32(120, 235, 255, 235), 2.0f);
            }
            for (int hi = 0; hi < 8; ++hi) {
                float wx = (hi == 0 || hi == 6 || hi == 7) ? r.bounds.minX
                          : (hi == 2 || hi == 3 || hi == 4) ? r.bounds.maxX
                          : (r.bounds.minX + r.bounds.maxX) * 0.5f;
                float wy = (hi == 0 || hi == 1 || hi == 2) ? r.bounds.minY
                          : (hi == 4 || hi == 5 || hi == 6) ? r.bounds.maxY
                          : (r.bounds.minY + r.bounds.maxY) * 0.5f;
                ImVec2 hp;
                if (!projR(wx, wy, hp)) continue;
                const bool active = (st.regionHandleDrag == hi);
                dl->AddRectFilled({hp.x - 5, hp.y - 5}, {hp.x + 5, hp.y + 5},
                                  active ? IM_COL32(255, 220, 60, 255) : IM_COL32(30, 50, 70, 235));
                dl->AddRect({hp.x - 5, hp.y - 5}, {hp.x + 5, hp.y + 5}, IM_COL32(120, 235, 255, 245), 0.0f, 0, 1.5f);
            }
        }
    }

    if (!st.pieRunning) {
        const auto slots = st.project.effectivePlayerSlots();
        for (int i = 0; i < static_cast<int>(slots.size()); ++i) {
            const auto& ps = slots[static_cast<std::size_t>(i)];
            Vec2 sn;
            if (!st.renderer.worldToScreen({ps.startPos.x, st.project.terrain.sampleHeight(ps.startPos.x, ps.startPos.y) + 0.3f, ps.startPos.y},
                                           st.camera, aspect, sn)) continue;
            ImVec2 p{vpOrigin.x + sn.x * vpW, vpOrigin.y + sn.y * vpH};
            unsigned long hex = 0;
            try { hex = std::stoul(ps.colorHex, nullptr, 16); } catch (...) { hex = 0xFF3B30; }
            ImU32 col = IM_COL32((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF, 255);
            const bool sel = (st.selectedPlayerSlot == i);
            dl->AddCircleFilled(p, sel ? 9.0f : 7.0f, col);
            dl->AddCircle(p, sel ? 11.0f : 9.0f, IM_COL32(255, 255, 255, 230), 0, 2.0f);
            dl->AddLine({p.x, p.y - 8.0f}, {p.x, p.y - 26.0f}, IM_COL32(240, 240, 240, 240), 2.0f);
            dl->AddTriangleFilled({p.x, p.y - 26.0f}, {p.x + 12.0f, p.y - 22.0f}, {p.x, p.y - 18.0f}, col);
            std::string tag = std::format("P{} {}", ps.id, ps.name);
            dl->AddText({p.x + 13.0f + 1.0f, p.y - 30.0f + 1.0f}, IM_COL32(0, 0, 0, 200), tag.c_str());
            dl->AddText({p.x + 13.0f, p.y - 30.0f}, IM_COL32(240, 248, 255, 240), tag.c_str());
        }
    }

    if (!st.pieRunning) {
        // Camera-preset frustum preview: eye position + FOV frame, so authors can see every
        // shot without switching tools; the active CameraPresetTool highlights them brighter.
        const float previewAspect = 16.0f / 9.0f;
        for (int ci = 0; ci < static_cast<int>(st.project.terrain.cameraPresets().size()); ++ci) {
            const auto& cp = st.project.terrain.cameraPresets()[static_cast<std::size_t>(ci)];
            const bool camSelected = st.selectedCameras.contains(ci);
            const ImU32 lineCol = camSelected ? IM_COL32(255, 236, 120, 245) : IM_COL32(90, 220, 255, 150);
            const ImU32 frameCol = camSelected ? IM_COL32(255, 246, 180, 250) : IM_COL32(90, 220, 255, 190);
            const float horiz = cp.distance * std::cos(cp.pitch);
            Vec3 eye{cp.target.x + horiz * std::sin(cp.yaw),
                     cp.target.y + cp.distance * std::sin(cp.pitch),
                     cp.target.z + horiz * std::cos(cp.yaw)};
            Vec3 fwd = (cp.target - eye).normalized();
            Vec3 right = Vec3::cross(fwd, Vec3{0.0f, 1.0f, 0.0f}).normalized();
            Vec3 up = Vec3::cross(right, fwd);
            // Apply camera roll so the preview frame matches the actual shot.
            const float rollRad = cp.rollDeg * 3.14159265358979323846f / 180.0f;
            if (std::abs(rollRad) > 1e-5f) {
                const float cr = std::cos(rollRad), sr = std::sin(rollRad);
                Vec3 rolledRight = right * cr + up * sr;
                Vec3 rolledUp = up * cr - right * sr;
                right = rolledRight;
                up = rolledUp;
            }
            const float coneDist = std::min(10.0f, std::max(2.0f, cp.distance * 0.45f));
            const float vHalf = std::tan(std::clamp(cp.fovDeg, 20.0f, 100.0f) * 0.5f * 3.14159265358979323846f / 180.0f);
            const float hHalf = vHalf * previewAspect;
            Vec3 center = eye + fwd * coneDist;
            Vec3 corners[4] = {
                center + right * (hHalf * coneDist) + up * (vHalf * coneDist),
                center - right * (hHalf * coneDist) + up * (vHalf * coneDist),
                center - right * (hHalf * coneDist) - up * (vHalf * coneDist),
                center + right * (hHalf * coneDist) - up * (vHalf * coneDist)};
            Vec2 sEye, sCorners[4];
            if (!st.renderer.worldToScreen(eye, st.camera, aspect, sEye)) continue;
            bool ok = true;
            for (int ci = 0; ci < 4; ++ci) {
                ok &= st.renderer.worldToScreen(corners[ci], st.camera, aspect, sCorners[ci]);
            }
            if (!ok) continue;
            const ImVec2 pEye{vpOrigin.x + sEye.x * vpW, vpOrigin.y + sEye.y * vpH};
            ImVec2 pC[4];
            for (int ci = 0; ci < 4; ++ci) {
                pC[ci] = {vpOrigin.x + sCorners[ci].x * vpW, vpOrigin.y + sCorners[ci].y * vpH};
                dl->AddLine(pEye, pC[ci], lineCol, camSelected ? 2.0f : 1.2f);
            }
            for (int ci = 0; ci < 4; ++ci) {
                dl->AddLine(pC[ci], pC[(ci + 1) % 4], frameCol, camSelected ? 2.2f : 1.3f);
            }
            dl->AddCircleFilled(pEye, camSelected ? 7.5f : 5.0f, IM_COL32(255, 220, 80, 245));
            dl->AddCircle(pEye, 7.0f, IM_COL32(40, 34, 20, 240), 0, 1.5f);
            // Target handle cross + line to eye so authors can grab either end of the camera rig.
            ImVec2 pTgt{};
            if (ProjectScreen(st, cp.target, vpOrigin, vpW, vpH, aspect, pTgt)) {
                const ImU32 tCol = camSelected ? IM_COL32(255, 236, 130, 245) : IM_COL32(120, 230, 255, 190);
                dl->AddLine(pEye, pTgt, IM_COL32(255, 220, 100, 110), 1.0f);
                dl->AddLine({pTgt.x - 6.0f, pTgt.y}, {pTgt.x + 6.0f, pTgt.y}, tCol, 2.0f);
                dl->AddLine({pTgt.x, pTgt.y - 6.0f}, {pTgt.x, pTgt.y + 6.0f}, tCol, 2.0f);
                dl->AddCircle(pTgt, 5.0f, tCol, 12, 1.2f);
            }
            std::string tag = cp.hotkeySlot > 0 ? std::format("[Alt+{}] {}", cp.hotkeySlot, cp.name) : cp.name;
            dl->AddText({pEye.x + 8.0f, pEye.y - 8.0f}, IM_COL32(255, 244, 190, 240), tag.c_str());
        }
    }

    if (!st.pieRunning) {
        for (const auto& up : st.project.terrain.unitPlacements()) {
            if (up.patrolWaypoints.empty()) continue;
            Vec2 prevSn;
            bool hasPrev = st.renderer.worldToScreen({up.x, st.project.terrain.sampleHeight(up.x, up.y) + 0.35f, up.y}, st.camera, aspect, prevSn);
            for (std::size_t wi = 0; wi < up.patrolWaypoints.size(); ++wi) {
                const auto& wp = up.patrolWaypoints[wi];
                Vec2 curSn;
                if (st.renderer.worldToScreen({wp.x, st.project.terrain.sampleHeight(wp.x, wp.y) + 0.35f, wp.y}, st.camera, aspect, curSn)) {
                    ImVec2 pCur{vpOrigin.x + curSn.x * vpW, vpOrigin.y + curSn.y * vpH};
                    if (hasPrev) dl->AddLine({vpOrigin.x + prevSn.x * vpW, vpOrigin.y + prevSn.y * vpH}, pCur, IM_COL32(60, 235, 255, 220), 2.0f);
                    dl->AddCircleFilled(pCur, 5.0f, IM_COL32(255, 220, 40, 240));
                    dl->AddText({pCur.x + 6, pCur.y - 8}, IM_COL32(255, 245, 180, 255), std::to_string(wi + 1).c_str());
                    prevSn = curSn;
                    hasPrev = true;
                }
            }
        }
    }

    // Spatial Overlays: Map Bounds (playableRect / cameraBounds), Gameplay Routes & Custom PvP Arena Markers
    if (!st.pieRunning && (st.showMapBoundsOverlay || st.showGameplayRoutesOverlay ||
                           (st.showPvpArenaOverlay && st.project.pvpCustomArena.enabled))) {
        auto projWorld = [&](float wx, float wy, float yOff, ImVec2& out) -> bool {
            Vec2 sn;
            if (!st.renderer.worldToScreen({wx, activeTerrain.sampleHeight(wx, wy) + yOff, wy}, st.camera, aspect, sn)) return false;
            out = {vpOrigin.x + sn.x * vpW, vpOrigin.y + sn.y * vpH};
            return true;
        };
        auto drawOutlinedText = [&](ImVec2 pos, ImU32 col, const std::string& text) {
            dl->AddText({pos.x + 1.0f, pos.y + 1.0f}, IM_COL32(0, 0, 0, 215), text.c_str());
            dl->AddText(pos, col, text.c_str());
        };
        auto drawArrowHead = [&](ImVec2 from, ImVec2 to, ImU32 col, float size = 9.0f) {
            float dx = to.x - from.x;
            float dy = to.y - from.y;
            float len = std::hypot(dx, dy);
            if (len < 1e-3f) return;
            float ux = dx / len, uy = dy / len;
            float px = -uy, py = ux;
            ImVec2 base{to.x - ux * size, to.y - uy * size};
            dl->AddTriangleFilled(to,
                                  {base.x + px * size * 0.52f, base.y + py * size * 0.52f},
                                  {base.x - px * size * 0.52f, base.y - py * size * 0.52f},
                                  col);
        };
        auto drawTerrainCircle = [&](Vec2 center, float radius, ImU32 col, float thickness, int segs = 36) {
            if (radius <= 0.05f) return;
            constexpr float kTwoPi = 6.28318530718f;
            ImVec2 prev{};
            bool hasPrev = false;
            for (int si = 0; si <= segs; ++si) {
                float ang = kTwoPi * (static_cast<float>(si) / static_cast<float>(segs));
                float wx = center.x + std::cos(ang) * radius;
                float wy = center.y + std::sin(ang) * radius;
                ImVec2 cur{};
                if (projWorld(wx, wy, 0.30f, cur)) {
                    if (hasPrev) dl->AddLine(prev, cur, col, thickness);
                    prev = cur;
                    hasPrev = true;
                } else {
                    hasPrev = false;
                }
            }
        };
        auto drawTerrainRect = [&](const Rect& rc, ImU32 col, float thickness, float yOff, const char* tag, float tagOffsetY) {
            const Vec2 corners[4] = {
                {rc.minX, rc.minY}, {rc.maxX, rc.minY}, {rc.maxX, rc.maxY}, {rc.minX, rc.maxY}
            };
            constexpr int kEdgeSegs = 12;
            for (int e = 0; e < 4; ++e) {
                const Vec2 a = corners[e];
                const Vec2 b = corners[(e + 1) % 4];
                ImVec2 prev{};
                bool hasPrev = false;
                for (int s = 0; s <= kEdgeSegs; ++s) {
                    float t = static_cast<float>(s) / static_cast<float>(kEdgeSegs);
                    ImVec2 cur{};
                    if (projWorld(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, yOff, cur)) {
                        if (hasPrev) dl->AddLine(prev, cur, col, thickness);
                        prev = cur;
                        hasPrev = true;
                    } else {
                        hasPrev = false;
                    }
                }
            }
            ImVec2 labelPt{};
            if (projWorld(rc.minX + 0.5f, rc.minY + 0.5f, yOff + 0.2f, labelPt)) {
                drawOutlinedText({labelPt.x + 4.0f, labelPt.y + tagOffsetY}, col, tag);
            }
        };

        // 1) Map Bounds Overlay (playableRect = Green, cameraBounds = Gold)
        if (st.showMapBoundsOverlay) {
            const float tw = static_cast<float>(activeTerrain.width());
            const float th = static_cast<float>(activeTerrain.height());
            Rect effPlay = st.project.playableRect;
            const bool playExplicit = (effPlay.maxX - effPlay.minX > 0.05f && effPlay.maxY - effPlay.minY > 0.05f);
            if (!playExplicit) effPlay = {0.0f, 0.0f, tw, th};

            Rect effCam = st.project.cameraBounds;
            const bool camExplicit = (effCam.maxX - effCam.minX > 0.05f && effCam.maxY - effCam.minY > 0.05f);
            if (!camExplicit) {
                // Slightly inset when falling back to playableRect so both Green & Gold outlines stay legible
                const float inset = std::min(0.25f, std::min(effPlay.maxX - effPlay.minX, effPlay.maxY - effPlay.minY) * 0.05f);
                effCam = {effPlay.minX + inset, effPlay.minY + inset, effPlay.maxX - inset, effPlay.maxY - inset};
            }
            drawTerrainRect(effPlay, IM_COL32(72, 238, 128, 235), 2.4f, 0.38f,
                            playExplicit ? "可玩边界 (playableRect)" : "可玩边界 (默认全图)", -16.0f);
            drawTerrainRect(effCam, IM_COL32(255, 212, 76, 240), 2.0f, 0.48f,
                            camExplicit ? "相机边界 (cameraBounds)" : "相机边界 (默认跟随可玩)", 2.0f);
            // Corner drag handles (click & drag to resize the bounds in the viewport)
            if (!st.pieRunning) {
                auto drawHandles = [&](const Rect& rc, ImU32 col) {
                    const Vec2 cs[4] = {{rc.minX, rc.minY}, {rc.maxX, rc.minY}, {rc.maxX, rc.maxY}, {rc.minX, rc.maxY}};
                    for (const auto& c : cs) {
                        ImVec2 p;
                        if (projWorld(c.x, c.y, 0.44f, p)) {
                            dl->AddRectFilled({p.x - 5.0f, p.y - 5.0f}, {p.x + 5.0f, p.y + 5.0f}, col);
                            dl->AddRect({p.x - 5.0f, p.y - 5.0f}, {p.x + 5.0f, p.y + 5.0f}, IM_COL32(0, 0, 0, 210));
                        }
                    }
                };
                drawHandles(effPlay, IM_COL32(72, 238, 128, 255));
                drawHandles(effCam, IM_COL32(255, 212, 76, 255));
            }
        }

        // 2) Gameplay Routes Overlay (waves, creepCamps, navBridges, interactables)
        if (st.showGameplayRoutesOverlay) {
            // 2a) Spawn Waves: red spawn marker -> target point with arrow & label
            for (const auto& w : st.project.waves) {
                ImVec2 pSpawn{}, pTarget{};
                const bool okS = projWorld(w.spawnPos.x, w.spawnPos.y, 0.50f, pSpawn);
                const bool okT = projWorld(w.targetPos.x, w.targetPos.y, 0.50f, pTarget);
                constexpr int kSegs = 10;
                ImVec2 prev{};
                bool hasPrev = false;
                ImVec2 lastSegFrom = pSpawn;
                for (int s = 0; s <= kSegs; ++s) {
                    float t = static_cast<float>(s) / static_cast<float>(kSegs);
                    ImVec2 cur{};
                    if (projWorld(w.spawnPos.x + (w.targetPos.x - w.spawnPos.x) * t,
                                  w.spawnPos.y + (w.targetPos.y - w.spawnPos.y) * t, 0.50f, cur)) {
                        if (hasPrev) {
                            dl->AddLine(prev, cur, IM_COL32(255, 86, 68, 225), 2.4f);
                            lastSegFrom = prev;
                        }
                        prev = cur;
                        hasPrev = true;
                    } else {
                        hasPrev = false;
                    }
                }
                if (okS) {
                    dl->AddCircleFilled(pSpawn, 6.5f, IM_COL32(245, 58, 52, 245));
                    dl->AddCircle(pSpawn, 8.5f, IM_COL32(255, 235, 220, 230), 0, 1.6f);
                    const std::string wLbl = std::format("{} ×{}", w.name.empty() ? w.id : w.name, w.count);
                    drawOutlinedText({pSpawn.x + 10.0f, pSpawn.y - 16.0f}, IM_COL32(255, 160, 130, 250), wLbl);
                }
                if (okT) {
                    drawArrowHead(lastSegFrom, pTarget, IM_COL32(255, 96, 72, 245), 11.0f);
                    dl->AddCircle(pTarget, 7.0f, IM_COL32(255, 118, 86, 225), 16, 1.6f);
                }
            }

            // 2b) Creep Camps: camp diamond marker + triggerProximity ring + patrol path
            for (const auto& c : st.project.creepCamps) {
                ImVec2 pCamp{};
                if (projWorld(c.pos.x, c.pos.y, 0.55f, pCamp)) {
                    constexpr float d = 7.0f;
                    dl->AddQuadFilled({pCamp.x, pCamp.y - d}, {pCamp.x + d, pCamp.y},
                                      {pCamp.x, pCamp.y + d}, {pCamp.x - d, pCamp.y}, IM_COL32(238, 152, 52, 235));
                    dl->AddQuad({pCamp.x, pCamp.y - d}, {pCamp.x + d, pCamp.y},
                                {pCamp.x, pCamp.y + d}, {pCamp.x - d, pCamp.y}, IM_COL32(255, 245, 210, 240), 1.4f);
                    const std::string cLbl = std::format("营地: {} (≤{})", c.name.empty() ? c.id : c.name, c.maxAlive);
                    drawOutlinedText({pCamp.x + 10.0f, pCamp.y - 8.0f}, IM_COL32(255, 212, 128, 245), cLbl);
                }
                if (c.triggerProximity > 0.05f) {
                    drawTerrainCircle(c.pos, c.triggerProximity, IM_COL32(255, 172, 64, 185), 1.6f, 36);
                }
                if (!c.patrolWaypoints.empty()) {
                    ImVec2 prev{};
                    bool hasPrev = projWorld(c.pos.x, c.pos.y, 0.40f, prev);
                    for (std::size_t wi = 0; wi < c.patrolWaypoints.size(); ++wi) {
                        ImVec2 cur{};
                        if (projWorld(c.patrolWaypoints[wi].x, c.patrolWaypoints[wi].y, 0.40f, cur)) {
                            if (hasPrev) {
                                dl->AddLine(prev, cur, IM_COL32(215, 145, 255, 215), 2.0f);
                                drawArrowHead(prev, cur, IM_COL32(215, 145, 255, 235), 8.0f);
                            }
                            dl->AddCircleFilled(cur, 4.2f, IM_COL32(235, 180, 255, 240));
                            drawOutlinedText({cur.x + 6.0f, cur.y - 7.0f}, IM_COL32(238, 200, 255, 240), std::to_string(wi + 1));
                            prev = cur;
                            hasPrev = true;
                        } else {
                            hasPrev = false;
                        }
                    }
                }
            }

            // 2c) Navigation Bridges: width corridor quad + uni/bi-directional arrows + layer label
            for (const auto& b : st.project.navBridges) {
                Vec2 delta = b.toPos - b.fromPos;
                float len = std::hypot(delta.x, delta.y);
                if (len < 0.05f) continue;
                Vec2 dir{delta.x / len, delta.y / len};
                Vec2 perp{-dir.y, dir.x};
                const float halfW = std::max(0.25f, b.width * 0.5f);

                ImVec2 q0{}, q1{}, q2{}, q3{};
                if (projWorld(b.fromPos.x + perp.x * halfW, b.fromPos.y + perp.y * halfW, 0.42f, q0) &&
                    projWorld(b.toPos.x   + perp.x * halfW, b.toPos.y   + perp.y * halfW, 0.42f, q1) &&
                    projWorld(b.toPos.x   - perp.x * halfW, b.toPos.y   - perp.y * halfW, 0.42f, q2) &&
                    projWorld(b.fromPos.x - perp.x * halfW, b.fromPos.y - perp.y * halfW, 0.42f, q3)) {
                    dl->AddQuadFilled(q0, q1, q2, q3, IM_COL32(58, 198, 245, 58));
                    dl->AddLine(q0, q1, IM_COL32(92, 224, 255, 235), 2.2f);
                    dl->AddLine(q3, q2, IM_COL32(92, 224, 255, 235), 2.2f);
                    dl->AddLine(q0, q3, IM_COL32(92, 224, 255, 160), 1.4f);
                    dl->AddLine(q1, q2, IM_COL32(92, 224, 255, 160), 1.4f);
                }
                ImVec2 pA{}, pB{}, pMid{};
                if (projWorld(b.fromPos.x, b.fromPos.y, 0.48f, pA) && projWorld(b.toPos.x, b.toPos.y, 0.48f, pB)) {
                    dl->AddLine(pA, pB, IM_COL32(145, 240, 255, 230), 2.0f);
                    drawArrowHead(pA, pB, IM_COL32(145, 240, 255, 250), 10.0f);
                    if (b.bidirectional) drawArrowHead(pB, pA, IM_COL32(145, 240, 255, 250), 10.0f);
                }
                Vec2 mid = (b.fromPos + b.toPos) * 0.5f;
                if (projWorld(mid.x, mid.y, 0.65f, pMid)) {
                    const std::string tag = std::format("L{}{}{}", b.fromLayer, b.bidirectional ? "↔" : "→", b.toLayer);
                    drawOutlinedText({pMid.x - 16.0f, pMid.y - 10.0f}, IM_COL32(170, 248, 255, 255), tag);
                }
            }

            // 2d) Interactables: Waygate teleport arcs, SwitchTrap->linkedId arrows, and selected aura radii
            for (int ii = 0; ii < static_cast<int>(st.project.interactables.size()); ++ii) {
                const auto& in = st.project.interactables[static_cast<std::size_t>(ii)];
                const bool isSel = (st.selectedInteractableIdx == ii || st.selectedInteractables.contains(ii));

                if (in.kind == InteractableKind::Waygate) {
                    const float dist = std::hypot(in.targetPos.x - in.pos.x, in.targetPos.y - in.pos.y);
                    const float arcH = std::clamp(dist * 0.22f, 1.2f, 6.0f);
                    constexpr int kArcSegs = 16;
                    ImVec2 prev{}, lastFrom{};
                    bool hasPrev = false;
                    for (int s = 0; s <= kArcSegs; ++s) {
                        float t = static_cast<float>(s) / static_cast<float>(kArcSegs);
                        float wx = in.pos.x + (in.targetPos.x - in.pos.x) * t;
                        float wy = in.pos.y + (in.targetPos.y - in.pos.y) * t;
                        float lift = 0.6f + std::sin(t * 3.14159265f) * arcH;
                        ImVec2 cur{};
                        if (projWorld(wx, wy, lift, cur)) {
                            if (hasPrev) {
                                dl->AddLine(prev, cur, IM_COL32(110, 210, 255, isSel ? 255 : 210), isSel ? 2.8f : 2.0f);
                                lastFrom = prev;
                            }
                            prev = cur;
                            hasPrev = true;
                        } else {
                            hasPrev = false;
                        }
                    }
                    ImVec2 pDst{};
                    if (projWorld(in.targetPos.x, in.targetPos.y, 0.55f, pDst)) {
                        if (hasPrev) drawArrowHead(lastFrom, pDst, IM_COL32(130, 232, 255, 250), 10.0f);
                        drawOutlinedText({pDst.x + 8.0f, pDst.y - 10.0f}, IM_COL32(148, 235, 255, 240), "传送落点");
                    }
                    drawTerrainCircle(in.targetPos, std::max(0.75f, in.radius * 0.65f), IM_COL32(115, 215, 255, 215), 1.8f, 24);
                }

                if (in.kind == InteractableKind::SwitchTrap && !in.linkedId.empty()) {
                    for (const auto& target : st.project.interactables) {
                        if (target.id != in.linkedId) continue;
                        ImVec2 pA{}, pB{};
                        if (projWorld(in.pos.x, in.pos.y, 0.75f, pA) && projWorld(target.pos.x, target.pos.y, 0.95f, pB)) {
                            dl->AddLine(pA, pB, IM_COL32(255, 198, 68, isSel ? 255 : 215), isSel ? 2.8f : 2.0f);
                            drawArrowHead(pA, pB, IM_COL32(255, 214, 92, 255), 11.0f);
                            ImVec2 mid{(pA.x + pB.x) * 0.5f, (pA.y + pB.y) * 0.5f};
                            drawOutlinedText({mid.x + 4.0f, mid.y - 12.0f}, IM_COL32(255, 224, 120, 245), "联动");
                        }
                        break;
                    }
                }

                if (in.radius > 0.05f &&
                    ((isSel && (in.kind == InteractableKind::HealingFountain || in.kind == InteractableKind::SwitchTrap)) ||
                     in.kind == InteractableKind::DuelFlag ||
                     (isSel && in.kind == InteractableKind::ShadowSightCrystal))) {
                    ImU32 auraCol = IM_COL32(72, 248, 162, 235);
                    if (in.kind == InteractableKind::SwitchTrap) auraCol = IM_COL32(255, 128, 64, 235);
                    else if (in.kind == InteractableKind::DuelFlag) auraCol = IM_COL32(248, 198, 64, isSel ? 245 : 185);
                    else if (in.kind == InteractableKind::ShadowSightCrystal) auraCol = IM_COL32(196, 112, 255, 240);
                    drawTerrainCircle(in.pos, in.radius, auraCol, isSel ? 2.4f : 1.8f, in.kind == InteractableKind::DuelFlag ? 48 : 36);
                    ImVec2 pR{};
                    if (projWorld(in.pos.x + in.radius, in.pos.y, 0.45f, pR)) {
                        const std::string rTag = (in.kind == InteractableKind::DuelFlag)
                            ? std::format("决斗圈 R={:.1f}m", in.radius)
                            : std::format("R={:.1f}m", in.radius);
                        drawOutlinedText({pR.x + 4.0f, pR.y - 8.0f}, auraCol, rTag);
                    }
                }
            }

            // 2e) Selected Unit AI Radius Rings: Attack Range (Red), Sight/Aggro Range (Blue), Leash Range (Gold)
            {
                const auto& ups = st.project.terrain.unitPlacements();
                auto resolveFloat = [&](const std::string& pid, const std::string& fk, float fb) -> float {
                    auto v = st.project.objectDb.resolveField(pid, fk);
                    if (const auto* d = std::get_if<double>(&v)) return static_cast<float>(*d);
                    if (const auto* i = std::get_if<int64_t>(&v)) return static_cast<float>(*i);
                    return fb;
                };
                auto resolveStr = [&](const std::string& pid, const std::string& fk) -> std::string {
                    auto v = st.project.objectDb.resolveField(pid, fk);
                    if (const auto* s = std::get_if<std::string>(&v)) return *s;
                    return "";
                };
                for (int uIdx : st.selectedUnits) {
                    if (uIdx < 0 || uIdx >= static_cast<int>(ups.size())) continue;
                    const auto& up = ups[static_cast<std::size_t>(uIdx)];
                    const Vec2 uPos{up.x, up.y};
                    const float atkRng = resolveFloat(up.protoId, "attack_range", 2.0f);
                    const float sightRng = resolveFloat(up.protoId, "sight_range", 12.0f);
                    const float leashRng = resolveFloat(up.protoId, "leash_range", 11.0f);
                    const std::string prof = resolveStr(up.protoId, "ai_profile");
                    if (atkRng > 0.2f) {
                        drawTerrainCircle(uPos, atkRng, IM_COL32(255, 86, 78, 225), 1.8f, 32);
                        ImVec2 pt{};
                        if (projWorld(uPos.x + atkRng, uPos.y, 0.35f, pt)) {
                            drawOutlinedText({pt.x + 3.0f, pt.y - 8.0f}, IM_COL32(255, 130, 120, 240), std::format("射程 {:.1f}m", atkRng));
                        }
                    }
                    if (sightRng > atkRng + 0.5f) {
                        drawTerrainCircle(uPos, sightRng, IM_COL32(82, 186, 255, 175), 1.5f, 40);
                        ImVec2 pt{};
                        if (projWorld(uPos.x, uPos.y + sightRng, 0.35f, pt)) {
                            drawOutlinedText({pt.x + 3.0f, pt.y - 8.0f}, IM_COL32(130, 212, 255, 235), std::format("警戒 {:.0f}m", sightRng));
                        }
                    }
                    if (leashRng > 0.5f && (prof == "guard_leash" || prof == "boss_caster" || prof == "skirmisher_flee")) {
                        drawTerrainCircle(uPos, leashRng, IM_COL32(255, 216, 72, 200), 1.8f, 40);
                        ImVec2 pt{};
                        if (projWorld(uPos.x - leashRng, uPos.y, 0.35f, pt)) {
                            drawOutlinedText({pt.x + 3.0f, pt.y - 8.0f}, IM_COL32(255, 228, 115, 240), std::format("拉脱 {:.0f}m", leashRng));
                        }
                    }
                }
            }

            // 2f) Computer Player RTS AI Attack Rally Lines (StartPos -> attackTargetPos)
            {
                const auto slots = st.project.effectivePlayerSlots();
                for (const auto& ai : st.project.aiPlayers) {
                    if (!ai.enabled) continue;
                    Vec2 origin = ai.attackTargetPos;
                    bool hasOrigin = false;
                    for (const auto& ps : slots) {
                        if (ps.id == ai.player) { origin = ps.startPos; hasOrigin = true; break; }
                    }
                    ImVec2 pDst{};
                    if (projWorld(ai.attackTargetPos.x, ai.attackTargetPos.y, 0.60f, pDst)) {
                        if (hasOrigin) {
                            ImVec2 pSrc{};
                            if (projWorld(origin.x, origin.y, 0.60f, pSrc)) {
                                dl->AddLine(pSrc, pDst, IM_COL32(188, 112, 255, 215), 2.2f);
                                drawArrowHead(pSrc, pDst, IM_COL32(205, 138, 255, 250), 11.0f);
                            }
                        }
                        dl->AddCircle(pDst, 8.0f, IM_COL32(205, 138, 255, 240), 16, 2.0f);
                        drawOutlinedText({pDst.x + 10.0f, pDst.y - 10.0f}, IM_COL32(224, 178, 255, 250),
                                         std::format("AI P{} 进攻目标", ai.player));
                    }
                }
            }
        }

        // 3) Custom PvP Arena Overlay (Blue/Red spawns, Shadow Sight crystals, Prep-room gates)
        if (st.showPvpArenaOverlay && st.project.pvpCustomArena.enabled) {
            const auto& pa = st.project.pvpCustomArena;
            auto drawPvpMarker = [&](Vec2 pos, float ringR, ImU32 fillCol, ImU32 lineCol, const std::string& tag) {
                drawTerrainCircle(pos, ringR, lineCol, 2.0f, 24);
                ImVec2 sp{};
                if (projWorld(pos.x, pos.y, 0.65f, sp)) {
                    dl->AddCircleFilled(sp, 7.0f, fillCol);
                    dl->AddCircle(sp, 9.0f, IM_COL32(255, 255, 255, 230), 16, 1.6f);
                    drawOutlinedText({sp.x + 11.0f, sp.y - 8.0f}, lineCol, tag);
                }
            };
            for (int i = 0; i < 3; ++i) {
                drawPvpMarker(pa.team1Spawns[static_cast<std::size_t>(i)], 1.25f,
                              IM_COL32(56, 148, 255, 240), IM_COL32(110, 198, 255, 250),
                              std::format("蓝队出生 #{}", i + 1));
                drawPvpMarker(pa.team2Spawns[static_cast<std::size_t>(i)], 1.25f,
                              IM_COL32(238, 68, 62, 240), IM_COL32(255, 132, 118, 250),
                              std::format("红队出生 #{}", i + 1));
            }
            for (int i = 0; i < 2; ++i) {
                drawPvpMarker(pa.shadowSightPositions[static_cast<std::size_t>(i)], 1.6f,
                              IM_COL32(182, 86, 255, 240), IM_COL32(218, 152, 255, 250),
                              std::format("暗影之眼 #{}", i + 1));
            }
            for (const auto& gid : pa.gateIds) {
                for (const auto& in : st.project.interactables) {
                    if (in.id != gid) continue;
                    drawTerrainCircle(in.pos, std::max(1.2f, in.radius), IM_COL32(255, 210, 68, 245), 2.6f, 28);
                    ImVec2 sp{};
                    if (projWorld(in.pos.x, in.pos.y, 1.45f, sp)) {
                        drawOutlinedText({sp.x + 10.0f, sp.y - 10.0f}, IM_COL32(255, 224, 110, 255),
                                         std::format("准备室大门: {}", in.name));
                    }
                    break;
                }
            }
        }
    }

    for (const auto& ft : st.renderer.floatingTexts()) {
        Vec2 sn;
        if (!st.renderer.worldToScreen(ft.worldPos, st.camera, aspect, sn)) continue;
        float aFt = 1.0f - std::clamp(ft.age / ft.lifetime, 0.0f, 1.0f);
        ImU32 col = IM_COL32(static_cast<int>(ft.color.r * 255), static_cast<int>(ft.color.g * 255),
                             static_cast<int>(ft.color.b * 255), static_cast<int>(aFt * 255));
        dl->AddText({vpOrigin.x + sn.x * vpW - 14.0f, vpOrigin.y + sn.y * vpH}, col, ft.text.c_str());
    }

    if (st.showViewportPerfHud) {
        auto fs = st.renderer.lastFrameStats();
        std::string hud = std::format("FPS: {:.0f} ({:.1f}ms) | DC: {} | 三角形: {:.1f}K",
                                      io.Framerate, st.lastFrameMs, fs.drawCalls, fs.triangles / 1000.0f);
        ImVec2 sz = ImGui::CalcTextSize(hud.c_str());
        ImVec2 p0{vpOrigin.x + vpW - sz.x - 18.0f, vpOrigin.y + 8.0f};
        dl->AddRectFilled(p0, {p0.x + sz.x + 12.0f, p0.y + sz.y + 8.0f}, IM_COL32(10, 14, 22, 185), 4.0f);
        dl->AddText({p0.x + 6.0f, p0.y + 4.0f}, IM_COL32(165, 230, 255, 245), hud.c_str());
    }

    if (st.piePendingCastSlot >= 0) {
        dl->AddText({vpOrigin.x + 14.0f, vpOrigin.y + 12.0f}, IM_COL32(80, 235, 255, 255),
                    "[技能选点中] 左键点击地面释放，右键取消");
    }

    const auto& uiWidgets = (st.pieRunning && st.pieSim) ? st.pieSim->customUiWidgets() : st.project.customUiWidgets;
    auto resolveUiIcon = [&st](const std::string& p) -> uint64_t {
        return st.renderer.getHdUiTexture(p);
    };
    std::function<float(const std::string&, const CustomUiWidgetDef&)> dynamicUiBar = {};
    if (st.pieRunning && st.pieSim) {
        dynamicUiBar = [&st](const std::string& bind, const CustomUiWidgetDef&) -> float {
            if (bind.empty() || bind == "none") return -1.0f;
            auto heroH = st.pieSim->getMainHero(1);
            if (!heroH.valid()) return -1.0f;
            auto view = st.pieSim->inspectUnit(heroH);
            if (!view) return -1.0f;
            if (bind == "hero_hp") return view->maxHp > 0.0f ? std::clamp(view->hp / view->maxHp, 0.0f, 1.0f) : -1.0f;
            if (bind == "hero_mana") return view->maxMana > 0.0f ? std::clamp(view->mana / view->maxMana, 0.0f, 1.0f) : -1.0f;
            return -1.0f;
        };
    }
    wce::DrawCustomUiWidgets(dl, vpOrigin, ImVec2(static_cast<float>(vpW), static_cast<float>(vpH)), uiWidgets, resolveUiIcon, dynamicUiBar);

    if (!st.pieRunning) {
        DrawExtendedEditorOverlays(st, dl, vpOrigin, static_cast<float>(vpW), static_cast<float>(vpH), aspect, activeTerrain);
    }

    if (st.pieRunning && st.pieSim && st.pieSim->activeCinematic().active) {
        const auto& ac = st.pieSim->activeCinematic();
        dl->AddRectFilled(vpOrigin, {vpOrigin.x + vpW, vpOrigin.y + 42.0f}, IM_COL32(0, 0, 0, 215));
        dl->AddRectFilled({vpOrigin.x, vpOrigin.y + vpH - 64.0f}, {vpOrigin.x + vpW, vpOrigin.y + vpH}, IM_COL32(0, 0, 0, 225));
        std::string sub = std::format("【{}】 {}", ac.speaker, ac.subtitle);
        dl->AddText({vpOrigin.x + 24.0f, vpOrigin.y + vpH - 44.0f}, IM_COL32(255, 235, 160, 255), sub.c_str());
    }

    ImGui::End();

    // PIE 实时 Buff/Debuff 图标条：与 GameClient 共用 WowUi 组件，直接画在 3D 视口上方
    if (st.pieRunning && st.pieSim) {
        EntityHandle pieHeroH = st.pieSim->getMainHero(1);
        if (!pieHeroH.valid() || !st.pieSim->isUnitAlive(pieHeroH)) {
            for (EntityHandle h : st.pieSim->allAliveUnits()) {
                if (st.pieSim->getUnitOwner(h) == 1) { pieHeroH = h; break; }
            }
        }
        WowBuffStripOptions pOpts;
        pOpts.iconSize = 28.0f;
        pOpts.maxPerRow = 8;
        auto drawOverlayLabel = [&](const char* text, ImVec2 p) {
            ImDrawList* fg = ImGui::GetForegroundDrawList();
            const ImVec2 ts = ImGui::CalcTextSize(text);
            fg->AddRectFilled({p.x - 4.0f, p.y - 2.0f}, {p.x + ts.x + 4.0f, p.y + ts.y + 2.0f}, IM_COL32(10, 12, 18, 210), 3.0f);
            fg->AddText(p, IM_COL32(255, 224, 140, 255), text);
        };

        if (pieHeroH.valid()) {
            if (auto pv = st.pieSim->inspectUnit(pieHeroH); pv && !pv->buffViews.empty()) {
                const ImVec2 bp{vpOrigin.x + 12.0f, vpOrigin.y + 32.0f};
                std::vector<uint64_t> cancelIds;
                DrawWowBuffGroups("##PiePlayerBuffBar", bp, pv->buffViews, st.renderer, pOpts, true, cancelIds);
                drawOverlayLabel("玩家 Buff/减益", {bp.x, bp.y - 18.0f});
                for (uint64_t instId : cancelIds) {
                    SimCommand cmd;
                    cmd.tick = st.pieSim->currentTick();
                    cmd.player = 1;
                    cmd.kind = SimCommandKind::CancelBuff;
                    cmd.units = {pv->handle};
                    cmd.slotIndex = static_cast<int32_t>(static_cast<uint32_t>(instId));
                    cmd.level = static_cast<int32_t>(static_cast<uint32_t>(instId >> 32));
                    st.pieSim->enqueueCommand(std::move(cmd));
                }
            }
        }
        EntityHandle pieTargetH = kInvalidEntity;
        for (EntityHandle h : st.pieSelectedUnits) {
            if (h != pieHeroH && st.pieSim->isUnitAlive(h)) { pieTargetH = h; break; }
        }
        if (pieTargetH.valid()) {
            if (auto tv = st.pieSim->inspectUnit(pieTargetH); tv && !tv->buffViews.empty()) {
                const ImVec2 bp{vpOrigin.x + vpW - 8.0f * (pOpts.iconSize + pOpts.gap) - 12.0f, vpOrigin.y + 32.0f};
                std::vector<uint64_t> unusedCancel;
                DrawWowBuffGroups("##PieTargetBuffBar", bp, tv->buffViews, st.renderer, pOpts, false, unusedCancel);
                drawOverlayLabel(std::format("选中目标: {}", tv->displayName).c_str(), {bp.x, bp.y - 18.0f});
            }
        }
    }
}

void DrawSelectionInspectorWindow(EditorState& st) {
    if (!st.showSelectionInspector) return;
    if (!ImGui::Begin(kWinSelection, &st.showSelectionInspector)) {
        ImGui::End();
        return;
    }

    const int uIdx = st.selectedPlacedUnitIdx;
    const int dIdx = st.selectedDoodadIdx;
    if (uIdx >= 0 && uIdx < static_cast<int>(st.project.terrain.unitPlacements().size())) {
        auto& up = st.project.terrain.unitPlacements()[static_cast<std::size_t>(uIdx)];
        const UnitPlacement before = up;
        static ImGuiID selUnitEditItem = 0;
        static UnitPlacement selUnitEditBefore;
        auto track = [&]() {
            if (ImGui::IsItemEdited()) st.projectDirty = true;
            TrackImGuiWidgetEdit(selUnitEditItem, selUnitEditBefore, before, up,
                                 [&](const UnitPlacement& b, const UnitPlacement& a) {
                                     st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                                         "修改单位实例属性 " + a.protoId,
                                         [&st, uIdx, a]() { if (uIdx < static_cast<int>(st.project.terrain.unitPlacements().size())) st.project.terrain.unitPlacements()[static_cast<std::size_t>(uIdx)] = a; st.projectDirty = true; },
                                         [&st, uIdx, b]() { if (uIdx < static_cast<int>(st.project.terrain.unitPlacements().size())) st.project.terrain.unitPlacements()[static_cast<std::size_t>(uIdx)] = b; st.projectDirty = true; }));
                                     st.projectDirty = true;
                                 });
        };
        ImGui::TextColored({1.0f, 0.86f, 0.3f, 1.0f}, "单位实例 #%d", uIdx);
        ImGui::TextDisabled("原型: %s", up.protoId.c_str());
        if (ImGui::InputInt("所属玩家", &up.owner)) up.owner = std::clamp(up.owner, 0, 7);
        track();
        ImGui::DragFloat2("位置##selpos", &up.x, 0.1f); track();
        float facingDeg = up.facing * 180.0f / kPiLocal;
        if (ImGui::DragFloat("朝向(度)##selfacing", &facingDeg, 1.0f, -360.0f, 360.0f)) up.facing = facingDeg * kPiLocal / 180.0f;
        track();
        ImGui::SliderAngle("俯仰 Pitch##selpitch", &up.pitch, -89.0f, 89.0f, "%.0f°"); track();
        ImGui::SliderAngle("滚转 Roll##selroll", &up.roll, -180.0f, 180.0f, "%.0f°"); track();
        ImGui::SliderFloat("缩放(0=原型)##selscale", &up.scale, 0.0f, 3.0f, "%.2f"); track();
        ImGui::InputFloat("碰撞半径(0=原型)##selrad", &up.collisionRadius, 0.05f, 0.2f, "%.2f");
        if (up.collisionRadius < 0.0f) up.collisionRadius = 0.0f;
        track();
        if (ImGui::InputInt("初始等级##sellevel", &up.startLevel)) up.startLevel = std::clamp(up.startLevel, 1, 60);
        track();
        if (ImGui::DragFloat("重生秒(0=不重生)##selrespawn", &up.respawnSec, 1.0f, 0.0f, 600.0f)) track();
        {
            char sb[128]{};
            std::strncpy(sb, up.skinModelKind.c_str(), sizeof(sb) - 1);
            if (ImGui::InputText("皮肤模型(model_kind)##selskin", sb, sizeof(sb))) { up.skinModelKind = sb; track(); }
            char tb[32]{};
            std::strncpy(tb, up.teamColorHex.c_str(), sizeof(tb) - 1);
            if (ImGui::InputText("队伍色(#rrggbb/team)##selteamcol", tb, sizeof(tb))) { up.teamColorHex = tb; track(); }
            char ib[128]{};
            std::strncpy(ib, up.startItemsCsv.c_str(), sizeof(ib) - 1);
            if (ImGui::InputText("初始物品CSV##selitems", ib, sizeof(ib))) { up.startItemsCsv = ib; track(); }
            char lb[64]{};
            std::strncpy(lb, up.overrideLootTable.c_str(), sizeof(lb) - 1);
            if (ImGui::InputText("专属掉落表##selloot", lb, sizeof(lb))) { up.overrideLootTable = lb; track(); }
            char db[64]{};
            std::strncpy(db, up.dialogueId.c_str(), sizeof(db) - 1);
            if (ImGui::InputText("绑定对话ID##seldlg", db, sizeof(db))) { up.dialogueId = db; track(); }
            char qb[64]{};
            std::strncpy(qb, up.questGiverId.c_str(), sizeof(qb) - 1);
            if (ImGui::InputText("绑定任务NPC##selqg", qb, sizeof(qb))) { up.questGiverId = qb; track(); }
            char ab[64]{};
            std::strncpy(ab, up.aiScript.c_str(), sizeof(ab) - 1);
            if (ImGui::InputTextWithHint("绑定AI脚本##selai", "留空=继承原型/默认", ab, sizeof(ab))) { up.aiScript = ab; track(); }
            if (EditorInputStdString("实例标签 instanceTag##selutag", up.instanceTag)) track();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("可在触发器 表达式「标签为...的单位」中引用");
            if (!up.instanceTag.empty()) {
                int sameTag = 0;
                for (const auto& other : st.project.terrain.unitPlacements()) if (other.instanceTag == up.instanceTag) ++sameTag;
                if (sameTag > 1) ImGui::TextColored({1.0f, 0.55f, 0.25f, 1.0f}, "存在 %d 个同名标签", sameTag);
            }
        }
        ImGui::TextDisabled("巡逻点: %zu 个 | 对话: %s | 任务: %s", up.patrolWaypoints.size(),
                            up.dialogueId.empty() ? "-" : up.dialogueId.c_str(),
                            up.questGiverId.empty() ? "-" : up.questGiverId.c_str());
        if (ImGui::SmallButton("在视口重画路线##seldrawroute")) {
            StartUnitPatrolRouteDraw(st, uIdx);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("点画巡逻点##seladdwp")) st.activeTool = ViewportTool::AddPatrolWaypoint;
        if (st.multiPointDrawActive) ImGui::TextColored({0.4f, 1.0f, 0.6f, 1.0f}, "路线绘制中：左键加点，右键/Enter 完成，Esc 取消");
        for (int wi = 0; wi < static_cast<int>(up.patrolWaypoints.size()); ++wi) {
            ImGui::PushID(9200 + wi);
            ImGui::SetNextItemWidth(64);
            if (ImGui::DragFloat("##selwpx", &up.patrolWaypoints[static_cast<std::size_t>(wi)].x, 0.1f)) track();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(64);
            if (ImGui::DragFloat("##selwpy", &up.patrolWaypoints[static_cast<std::size_t>(wi)].y, 0.1f)) track();
            ImGui::SameLine();
            if (ImGui::SmallButton("删##selwpdel")) {
                auto oldWps = up.patrolWaypoints;
                const int wIdx = wi;
                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                    "删除巡逻路径点",
                    [&st, uIdx, wIdx]() {
                        auto& v = st.project.terrain.unitPlacements();
                        if (uIdx < static_cast<int>(v.size()) && wIdx < static_cast<int>(v[static_cast<std::size_t>(uIdx)].patrolWaypoints.size()))
                            v[static_cast<std::size_t>(uIdx)].patrolWaypoints.erase(v[static_cast<std::size_t>(uIdx)].patrolWaypoints.begin() + wIdx);
                        st.projectDirty = true;
                    },
                    [&st, uIdx, oldWps]() {
                        auto& v = st.project.terrain.unitPlacements();
                        if (uIdx < static_cast<int>(v.size())) v[static_cast<std::size_t>(uIdx)].patrolWaypoints = oldWps;
                        st.projectDirty = true;
                    }
                ));
                ImGui::PopID();
                break;
            }
            ImGui::SameLine();
            ImGui::TextDisabled("点 %d", wi + 1);
            ImGui::PopID();
        }
    } else if (dIdx >= 0 && dIdx < static_cast<int>(st.project.terrain.doodads().size())) {
        auto& dp = st.project.terrain.doodads()[static_cast<std::size_t>(dIdx)];
        const DoodadPlacement before = dp;
        static ImGuiID selDoodadEditItem = 0;
        static DoodadPlacement selDoodadEditBefore;
        auto track = [&]() {
            if (ImGui::IsItemEdited()) st.projectDirty = true;
            TrackImGuiWidgetEdit(selDoodadEditItem, selDoodadEditBefore, before, dp,
                                 [&](const DoodadPlacement& b, const DoodadPlacement& a) {
                                     st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                                         "修改装饰物属性",
                                         [&st, dIdx, a]() { if (dIdx >= 0 && dIdx < static_cast<int>(st.project.terrain.doodads().size())) st.project.terrain.doodads()[static_cast<std::size_t>(dIdx)] = a; st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; },
                                         [&st, dIdx, b]() { if (dIdx >= 0 && dIdx < static_cast<int>(st.project.terrain.doodads().size())) st.project.terrain.doodads()[static_cast<std::size_t>(dIdx)] = b; st.project.terrain.rebuildWalkabilityFromCliffs(); st.projectDirty = true; }));
                                     st.project.terrain.rebuildWalkabilityFromCliffs();
                                     st.projectDirty = true;
                                 });
        };
        ImGui::TextColored({1.0f, 0.86f, 0.3f, 1.0f}, "装饰物实例 #%d", dIdx);
        ImGui::TextDisabled("种类: %s", dp.kind.c_str());
        ImGui::DragFloat2("位置##seldpos", &dp.x, 0.1f); track();
        ImGui::SliderFloat("缩放##seldscale", &dp.scale, 0.3f, 3.5f); track();
        float yawDeg = dp.yaw * 180.0f / kPiLocal;
        if (ImGui::DragFloat("朝向(度)##seldyaw", &yawDeg, 1.0f, -360.0f, 360.0f)) dp.yaw = yawDeg * kPiLocal / 180.0f;
        track();
        ImGui::SliderAngle("俯仰 Pitch##seldpitch", &dp.pitch, -89.0f, 89.0f, "%.0f°"); track();
        ImGui::SliderAngle("滚转 Roll##seldroll", &dp.roll, -180.0f, 180.0f, "%.0f°"); track();
        if (ImGui::Checkbox("阻挡寻路##seldblock", &dp.blocksPath)) track();
        ImGui::SameLine();
        if (ImGui::Checkbox("顶部可走##seldwalk", &dp.walkableTop)) track();
        if (ImGui::Checkbox("投射阴影##seldshadow", &dp.castsShadow)) track();
        if (ImGui::DragFloat("碰撞半径##seldrad", &dp.collisionRadius, 0.02f, 0.0f, 3.0f)) track();
        {
            Color4 col = ParseHexColorLocal(dp.colorHex);
            if (ImGui::ColorEdit4("颜色变体##seldcol", &col.r, ImGuiColorEditFlags_NoAlpha)) dp.colorHex = ToHexColorLocal(col);
            track();
            if (ImGui::SmallButton("清除颜色##seldcolclr")) { dp.colorHex.clear(); track(); }
            ImGui::SameLine();
            if (ImGui::SmallButton("设为当前笔刷##seldbrush")) {
                st.placeDoodadKind = dp.kind;
                st.placeDoodadProto = dp.protoId;
            }
        }
        ImGui::DragFloat("高度偏移##seldhoff", &dp.heightOffset, 0.05f, -5.0f, 10.0f, "%.2f m"); track();
        ImGui::Checkbox("贴合坡面##seldslope", &dp.alignToSlope); track();
    } else if (st.selectedInteractables.size() <= 1 && st.selectedInteractableIdx >= 0 &&
               st.selectedInteractableIdx < static_cast<int>(st.project.interactables.size())) {
        auto& inter = st.project.interactables[static_cast<std::size_t>(st.selectedInteractableIdx)];
        const InteractableDef before = inter;
        static ImGuiID selInterEditItem = 0;
        static InteractableDef selInterEditBefore;
        auto track = [&]() {
            if (ImGui::IsItemEdited()) st.projectDirty = true;
            TrackImGuiWidgetEdit(selInterEditItem, selInterEditBefore, before, inter,
                                 [&](const InteractableDef& b, const InteractableDef& a) {
                                     const int ii = st.selectedInteractableIdx;
                                     st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                                         "修改交互物属性 " + a.id,
                                         [&st, ii, a]() { if (ii >= 0 && ii < static_cast<int>(st.project.interactables.size())) st.project.interactables[static_cast<std::size_t>(ii)] = a; st.projectDirty = true; },
                                         [&st, ii, b]() { if (ii >= 0 && ii < static_cast<int>(st.project.interactables.size())) st.project.interactables[static_cast<std::size_t>(ii)] = b; st.projectDirty = true; }));
                                     st.projectDirty = true;
                                 });
        };
        ImGui::TextColored({1.0f, 0.86f, 0.3f, 1.0f}, "交互物: %s", inter.id.c_str());
        ImGui::TextDisabled("原型: %s", inter.destructibleProtoId.c_str());
        ImGui::DragFloat2("位置##selipos", &inter.pos.x, 0.1f); track();
        ImGui::Checkbox("启用##seliact", &inter.active); track();
        ImGui::DragFloat("碰撞半径##selirad", &inter.radius, 0.05f, 0.35f, 5.0f); track();
        ImGui::DragFloat("缩放(0=继承)##seliscale", &inter.scale, 0.05f, 0.0f, 3.5f); track();
        ImGui::DragFloat("最大HP##selihp", &inter.maxHp, 10.0f, 1.0f, 100000.0f, "%.0f"); track();
        if (ImGui::SliderFloat("初始生命值##seliinithp", &inter.hp, 0.0f, std::max(1.0f, inter.maxHp), "%.0f")) {
            inter.hp = std::clamp(inter.hp, 0.0f, std::max(1.0f, inter.maxHp));
        } track();
        if (ImGui::Checkbox("初始已摧毁##selidestroyed", &inter.destroyed)) {
            if (inter.destroyed) inter.hp = 0.0f; else if (inter.hp <= 0.0f) inter.hp = inter.maxHp;
        } track();
        HelpTooltip("仅编辑态可见标记，游戏开场不激活");
        if (inter.kind == InteractableKind::Waygate) {
            ImGui::DragFloat2("传送目标##selitpos", &inter.targetPos.x, 0.25f); track();
            const int iIdx = st.selectedInteractableIdx;
            const std::string idCopy = inter.id;
            if (ImGui::SmallButton("在视口点选终点##selitpick")) {
                StartViewportWorldPick(st, "左键点击传送终点", [&st, iIdx, idCopy](const std::string&, float x, float y) {
                    auto& v = st.project.interactables;
                    int idx = (iIdx >= 0 && iIdx < static_cast<int>(v.size()) && v[static_cast<std::size_t>(iIdx)].id == idCopy) ? iIdx : -1;
                    if (idx < 0) for (int k = 0; k < static_cast<int>(v.size()); ++k) if (v[static_cast<std::size_t>(k)].id == idCopy) { idx = k; break; }
                    if (idx < 0) return;
                    const auto beforeOne = v[static_cast<std::size_t>(idx)];
                    auto afterOne = beforeOne;
                    afterOne.targetPos = {x, y};
                    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                        "点选传送阵终点",
                        [&st, idx, afterOne]() { if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) st.project.interactables[static_cast<std::size_t>(idx)] = afterOne; st.projectDirty = true; },
                        [&st, idx, beforeOne]() { if (idx >= 0 && idx < static_cast<int>(st.project.interactables.size())) st.project.interactables[static_cast<std::size_t>(idx)] = beforeOne; st.projectDirty = true; }
                    ));
                });
            }
        }
        ImGui::Checkbox("阻挡寻路##seliblk", &inter.blocksPath); track();
        ImGui::SameLine();
        ImGui::Checkbox("阻挡视野##selisgt", &inter.blocksSight); track();
    } else if (st.selectedRegionIdx >= 0 &&
               st.selectedRegionIdx < static_cast<int>(st.project.terrain.regions().size())) {
        auto& region = st.project.terrain.regions()[static_cast<std::size_t>(st.selectedRegionIdx)];
        const RegionDef before = region;
        static ImGuiID selRegEditItem = 0;
        static RegionDef selRegEditBefore;
        auto track = [&]() {
            if (ImGui::IsItemEdited()) st.projectDirty = true;
            TrackImGuiWidgetEdit(selRegEditItem, selRegEditBefore, before, region,
                                 [&](const RegionDef& b, const RegionDef& a) {
                                     const int ri = st.selectedRegionIdx;
                                     st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                                         "修改区域属性 " + a.name,
                                         [&st, ri, a]() { if (ri >= 0 && ri < static_cast<int>(st.project.terrain.regions().size())) st.project.terrain.regions()[static_cast<std::size_t>(ri)] = a; st.projectDirty = true; },
                                         [&st, ri, b]() { if (ri >= 0 && ri < static_cast<int>(st.project.terrain.regions().size())) st.project.terrain.regions()[static_cast<std::size_t>(ri)] = b; st.projectDirty = true; }));
                                     st.projectDirty = true;
                                 });
        };
        ImGui::TextColored({1.0f, 0.86f, 0.3f, 1.0f}, "区域: %s", region.name.c_str());
        ImGui::TextDisabled("ID: %s", region.id.c_str());
        ImGui::DragFloat2("最小角##selrmin", &region.bounds.minX, 0.25f); track();
        ImGui::DragFloat2("最大角##selrmax", &region.bounds.maxX, 0.25f); track();
        ImGui::ColorEdit4("区域颜色##selrcol", &region.color.r); track();
        static const char* kSelRegWeather[5] = {"继承地图", "晴朗", "下雨", "下雪", "雾"};
        int wIdx = std::clamp(region.weather + 1, 0, 4);
        if (ImGui::Combo("区域天气##selrw", &wIdx, kSelRegWeather, 5)) {
            region.weather = wIdx - 1;
            st.projectDirty = true;
        } track();
        const int regionRefs = CountTriggerLiteralReferences(st.project.triggers, region.id);
        ImGui::TextDisabled("触发器参数引用: %d 处", regionRefs);
        if (regionRefs > 0) {
            ImGui::SameLine();
            if (ImGui::SmallButton("定位引用##regrefs")) {
                std::strncpy(st.trigSearchBuf, region.id.c_str(), sizeof(st.trigSearchBuf) - 1);
                ImGui::SetWindowFocus(kWinTrigger);
            }
        }
    } else if (st.hasSelectedItems() && (st.selectedItems.size() > 1 ||
               (st.selectedItemIdx >= 0 && st.selectedItemIdx < static_cast<int>(st.project.terrain.items().size())))) {
        auto& itemVec = st.project.terrain.items();
        std::vector<int> itemSel(st.selectedItems.begin(), st.selectedItems.end());
        itemSel.erase(std::remove_if(itemSel.begin(), itemSel.end(), [&](int i) { return i < 0 || i >= static_cast<int>(itemVec.size()); }), itemSel.end());
        if (st.selectedItemIdx < 0 || st.selectedItemIdx >= static_cast<int>(itemVec.size())) {
            st.selectedItemIdx = itemSel.empty() ? -1 : itemSel.front();
        }
        if (itemSel.empty() && st.selectedItemIdx >= 0 && st.selectedItemIdx < static_cast<int>(itemVec.size()))
            itemSel.push_back(st.selectedItemIdx);
        const bool multiItem = itemSel.size() > 1;
        const int ii0 = st.selectedItemIdx;
        if (ii0 < 0 || ii0 >= static_cast<int>(itemVec.size())) {
            ImGui::TextDisabled("物品选择索引已失效");
            ImGui::End();
            return;
        }
        auto& it = itemVec[static_cast<std::size_t>(ii0)];
        const ItemPlacement before = it;
        static ImGuiID selItemEditItem = 0;
        static ItemPlacement selItemEditBefore;
        auto track = [&]() {
            if (ImGui::IsItemEdited()) st.projectDirty = true;
            TrackImGuiWidgetEdit(selItemEditItem, selItemEditBefore, before, it,
                                 [&](const ItemPlacement& b, const ItemPlacement& a) {
                                     st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
                                         "修改地面物品 " + a.protoId,
                                         [&st, ii0, a]() { if (ii0 >= 0 && ii0 < static_cast<int>(st.project.terrain.items().size())) st.project.terrain.items()[static_cast<std::size_t>(ii0)] = a; st.projectDirty = true; },
                                         [&st, ii0, b]() { if (ii0 >= 0 && ii0 < static_cast<int>(st.project.terrain.items().size())) st.project.terrain.items()[static_cast<std::size_t>(ii0)] = b; st.projectDirty = true; }));
                                     st.projectDirty = true;
                                 });
        };
        if (multiItem) ImGui::TextColored({1.0f, 0.86f, 0.3f, 1.0f}, "地面物品 多选 %zu 个", itemSel.size());
        else ImGui::TextColored({1.0f, 0.86f, 0.3f, 1.0f}, "地面物品 #%d", ii0);
        if (multiItem) {
            static float s_batchItemDx = 1.0f, s_batchItemDy = 1.0f;
            ImGui::SetNextItemWidth(70); ImGui::InputFloat("ΔX##bitdx", &s_batchItemDx, 0.5f, 2.0f);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(70); ImGui::InputFloat("ΔY##bitdy", &s_batchItemDy, 0.5f, 2.0f);
            ImGui::SameLine();
            if (ImGui::SmallButton("批量平移##bitmove")) {
                auto bItems = st.project.terrain.items();
                auto aItems = bItems;
                for (int idx : itemSel) {
                    aItems[static_cast<std::size_t>(idx)].x += s_batchItemDx;
                    aItems[static_cast<std::size_t>(idx)].y += s_batchItemDy;
                }
                st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                    "批量平移地面物品",
                    [&st, aItems]() { st.project.terrain.items() = aItems; st.projectDirty = true; },
                    [&st, bItems]() { st.project.terrain.items() = bItems; st.projectDirty = true; }
                ));
            }
        } else {
            ImGui::TextDisabled("原型: %s", it.protoId.c_str());
            ImGui::DragFloat2("位置##selitpos", &it.x, 0.1f); track();
        }
        auto itemCands = st.project.objectDb.listByKind("item");
        std::vector<std::string> itemIds;
        itemIds.reserve(itemCands.size());
        for (const auto* r : itemCands) itemIds.push_back(r->id);
        std::string protoPick = it.protoId;
        if (DrawRefCombo(st, "物品原型##selitproto", protoPick, itemIds, 240.0f)) {
            const auto bItems = st.project.terrain.items();
            auto aItems = bItems;
            for (int idx : itemSel) aItems[static_cast<std::size_t>(idx)].protoId = protoPick;
            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                multiItem ? "批量修改地面物品原型" : "修改地面物品原型",
                [&st, aItems]() { st.project.terrain.items() = aItems; st.projectDirty = true; },
                [&st, bItems]() { st.project.terrain.items() = bItems; st.projectDirty = true; }
            ));
        }
        if (ImGui::Button(multiItem ? "删除全部选中物品##selitdel" : "删除物品##selitdel", ImVec2(-1, 0))) {
            const auto beforeItems = st.project.terrain.items();
            auto afterItems = beforeItems;
            std::sort(itemSel.rbegin(), itemSel.rend());
            for (int idx : itemSel) if (idx >= 0 && idx < static_cast<int>(afterItems.size()))
                afterItems.erase(afterItems.begin() + idx);
            st.selectedItems.clear();
            st.selectedItemIdx = -1;
            st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                "删除选中地面物品",
                [&st, afterItems]() { st.project.terrain.items() = afterItems; st.selectedItems.clear(); st.selectedItemIdx = -1; st.projectDirty = true; },
                [&st, beforeItems]() { st.project.terrain.items() = beforeItems; st.projectDirty = true; }
            ));
        }
    } else if (st.hasAnySelection()) {
        ImGui::Text("已选中 %zu 个单位 / %zu 个装饰物 / %zu 个交互物 / %zu 个物品",
                    st.selectedUnits.size(), st.selectedDoodads.size(), st.selectedInteractables.size(), st.selectedItems.size());
        if (!st.selectedDoodads.empty() || !st.selectedInteractables.empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton("只保留单位")) {
                st.selectedDoodads.clear();
                st.selectedInteractables.clear();
                st.selectedItems.clear();
                st.selectedDoodadIdx = -1;
                st.selectedInteractableIdx = -1;
                st.selectedItemIdx = -1;
                if (st.selectedPlacedUnitIdx < 0 && !st.selectedUnits.empty()) st.selectedPlacedUnitIdx = *st.selectedUnits.begin();
            }
        }
        if (!st.selectedUnits.empty() || !st.selectedInteractables.empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton("只保留装饰物")) {
                st.selectedUnits.clear();
                st.selectedInteractables.clear();
                st.selectedItems.clear();
                st.selectedPlacedUnitIdx = -1;
                st.selectedInteractableIdx = -1;
                st.selectedItemIdx = -1;
                if (st.selectedDoodadIdx < 0 && !st.selectedDoodads.empty()) st.selectedDoodadIdx = *st.selectedDoodads.begin();
            }
        }
        if (!st.selectedUnits.empty() || !st.selectedDoodads.empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton("只保留交互物")) {
                st.selectedUnits.clear();
                st.selectedDoodads.clear();
                st.selectedItems.clear();
                st.selectedPlacedUnitIdx = -1;
                st.selectedDoodadIdx = -1;
                st.selectedItemIdx = -1;
                if (st.selectedInteractableIdx < 0 && !st.selectedInteractables.empty()) {
                    st.selectedInteractableIdx = *st.selectedInteractables.begin();
                }
            }
        }
        ImGui::TextDisabled("多选时请使用工具面板的批量编辑，或在视口右键使用“选择操作”。");
    } else {
        ImGui::TextDisabled("未选中对象。左键单击单位/装饰物/交互物/区域，或框选多个单位。");
    }

    const bool hasCameraOnlySel = !st.selectedCameras.empty() || st.selectedCameraIdx >= 0;
    if (st.hasAnySelection() || st.selectedInteractableIdx >= 0 || st.selectedRegionIdx >= 0 || hasCameraOnlySel) {
        ImGui::Separator();
        if (ImGui::Button("聚焦(F)")) st.focusCameraOnSelection();
        ImGui::SameLine();
        ImGui::BeginDisabled(!st.hasAnySelection());
        if (ImGui::Button("复制")) st.copySelection();
        ImGui::SameLine();
        if (ImGui::Button("克隆")) st.duplicateSelection();
        ImGui::EndDisabled();
        ImGui::SameLine();
        // EditorState::deleteSelection() supports entities, items, regions and camera presets.
        if (ImGui::Button("删除")) st.deleteSelection();
    }
    ImGui::End();
}

} // namespace wce::editor
